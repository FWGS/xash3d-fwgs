/*
gl_alias.c - alias model renderer
Copyright (C) 2017 Uncle Mike

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.
*/
#include "gl_local.h"
#include "xash3d_mathlib.h"
#include "const.h"
#include "r_studioint.h"
#include "triangleapi.h"
#include "alias.h"
#include "pm_local.h"

typedef struct
{
	double		time;
	double		frametime;
	int		framecount;	// alias framecount
	qboolean		interpolate;

	float		ambientlight;
	float		shadelight;
	vec3_t		lightvec;		// averaging light direction
	vec3_t		lightvec_local;	// light direction in local space
	vec3_t		lightspot;	// shadow spot
	vec3_t		lightcolor;	// averaging lightcolor
	int		oldpose;		// shadow used
	int		newpose;		// shadow used
	float		lerpfrac;		// lerp frames
} alias_draw_state_t;

static alias_draw_state_t	g_alias;		// global alias state

/*
=================================================================

ALIAS MODEL DISPLAY LIST GENERATION

=================================================================
*/
static qboolean	m_fDoRemap;
static aliashdr_t	*m_pAliasHeader;

/*
====================
R_StudioInit

====================
*/
void R_AliasInit( void )
{
	g_alias.interpolate = true;
	m_fDoRemap = false;
}

typedef struct aliasedge_s
{
	int v[2];
	int facesfront;
	int tri;
	int opposite; // the third vertex of the triangle
} aliasedge_t;

typedef struct aliasmesh_s
{
	int numtris;
	int stripcount;
	size_t numedges;
	stvert_t *stverts;
	dtriangle_t *triangles;
	int *stripverts;
	int *bestverts;
	int *striptris;
	int *besttris;
	int *commands;
	int *backverts; // back side copy of every seam vertex, 0 if there is none
	byte *used;
	aliasedge_t edges[]; // every directed edge of every triangle, sorted for binary search
} aliasmesh_t;

typedef struct aliasarrays_s
{
	int numverts; // pose vertexes, then the back side copies of the seam vertexes
	int numelems;
	int *posevert; // pose vertex of every vertex
	vec2_t *texcoords;
	vec3_t *verts; // updated every frame
	vec4_t *colors; // updated every frame
	unsigned short *elems;
} aliasarrays_t;

/*
================
R_AliasCompareEdges

Edges that compare equal belong to the same triangle with all vertexes equal
================
*/
static int R_AliasCompareEdges( const void *_a, const void *_b )
{
	const aliasedge_t *a = _a, *b = _b;

	if( a->v[0] != b->v[0] )
		return a->v[0] < b->v[0] ? -1 : 1;

	if( a->v[1] != b->v[1] )
		return a->v[1] < b->v[1] ? -1 : 1;

	if( a->facesfront != b->facesfront )
		return a->facesfront < b->facesfront ? -1 : 1;

	if( a->tri != b->tri )
		return a->tri < b->tri ? -1 : 1;

	return 0;
}

/*
================
R_AliasFindEdge

Finds the first triangle after starttri that has the edge going from v0 to v1
================
*/
static const aliasedge_t *R_AliasFindEdge( const aliasmesh_t *mesh, int v0, int v1, int facesfront, int starttri )
{
	const aliasedge_t key = { .v = { v0, v1 }, .facesfront = facesfront, .tri = starttri + 1 };
	size_t lo = 0, hi = mesh->numedges;

	while( lo < hi )
	{
		size_t mid = lo + ( hi - lo ) / 2;

		if( R_AliasCompareEdges( &mesh->edges[mid], &key ) < 0 )
			lo = mid + 1;
		else hi = mid;
	}

	if( lo == mesh->numedges )
		return NULL;

	const aliasedge_t *edge = &mesh->edges[lo];

	if( edge->v[0] != v0 || edge->v[1] != v1 || edge->facesfront != facesfront )
		return NULL;

	return edge;
}

/*
================
R_AliasStripLength

================
*/
static int R_AliasStripLength( aliasmesh_t *mesh, int starttri, int startv, qboolean fan )
{
	const dtriangle_t *last = &mesh->triangles[starttri];

	mesh->used[starttri] = 2;

	mesh->stripverts[0] = last->vertindex[( startv + 0 ) % 3];
	mesh->stripverts[1] = last->vertindex[( startv + 1 ) % 3];
	mesh->stripverts[2] = last->vertindex[( startv + 2 ) % 3];

	mesh->striptris[0] = starttri;
	mesh->stripcount = 1;

	int m1, m2;

	if( fan )
	{
		m1 = last->vertindex[( startv + 0 ) % 3];
		m2 = last->vertindex[( startv + 2 ) % 3];
	}
	else
	{
		m1 = last->vertindex[( startv + 2 ) % 3];
		m2 = last->vertindex[( startv + 1 ) % 3];
	}

	const aliasedge_t *edge;

	// look for a matching triangle
	while(( edge = R_AliasFindEdge( mesh, m1, m2, last->facesfront, starttri )) != NULL )
	{
		// if we can't use this triangle, this tristrip is done
		if( mesh->used[edge->tri] )
			break;

		// the new edge
		if( fan || FBitSet( mesh->stripcount, 1 ))
			m2 = edge->opposite;
		else m1 = edge->opposite;

		mesh->stripverts[mesh->stripcount + 2] = edge->opposite;
		mesh->striptris[mesh->stripcount] = edge->tri;
		mesh->stripcount++;

		mesh->used[edge->tri] = 2;
	}

	// clear the temp used flags
	for( int i = 1; i < mesh->stripcount; i++ )
		mesh->used[mesh->striptris[i]] = 0;

	return mesh->stripcount;
}

/*
================
R_AliasBuildCommands

Generate a list of trifans or strips for the model, which holds for all frames.
Each vertex has s/t and its index in the pose.
================
*/
static int R_AliasBuildCommands( aliasmesh_t *mesh, const aliashdr_t *hdr )
{
	int numcommands = 0;

	for( int i = 0; i < mesh->numtris; i++ )
	{
		// pick an unused triangle and start the trifan
		if( mesh->used[i] )
			continue;

		int bestlen = 0;
		qboolean bestfan = false;

		for( int type = 0; type < 2; type++ )
		{
			for( int startv = 0; startv < 3; startv++ )
			{
				int len = R_AliasStripLength( mesh, i, startv, type == 0 );

				if( len > bestlen )
				{
					bestfan = type == 0;
					bestlen = len;

					memcpy( mesh->bestverts, mesh->stripverts, ( bestlen + 2 ) * sizeof( *mesh->bestverts ));
					memcpy( mesh->besttris, mesh->striptris, bestlen * sizeof( *mesh->besttris ));
				}
			}
		}

		// mark the tris on the best strip as used
		for( int j = 0; j < bestlen; j++ )
			mesh->used[mesh->besttris[j]] = 1;

		mesh->commands[numcommands++] = bestfan ? -( bestlen + 2 ) : ( bestlen + 2 );

		for( int j = 0; j < bestlen + 2; j++ )
		{
			int k = mesh->bestverts[j];
			float s = mesh->stverts[k].s;
			float t = mesh->stverts[k].t;

			if( !mesh->triangles[mesh->besttris[0]].facesfront && mesh->stverts[k].onseam )
				s += hdr->skinwidth / 2; // on back side

			s = ( s + 0.5f ) / hdr->skinwidth;
			t = ( t + 0.5f ) / hdr->skinheight;

			// Carmack use floats and Valve use shorts here...
			mesh->commands[numcommands++] = FloatAsInt( s );
			mesh->commands[numcommands++] = FloatAsInt( t );
			mesh->commands[numcommands++] = k;
		}
	}

	mesh->commands[numcommands++] = 0; // end of list marker

	return numcommands;
}

/*
================
R_AliasMeshReserve

overflow is never cleared, so check it once after the last reservation
================
*/
static size_t R_AliasMeshReserve( size_t *size, qboolean *overflow, size_t count, size_t elemsize )
{
	// the alignment of a type divides its size, so the lowest set bit of the size is aligned enough
	const size_t align = elemsize & ( ~elemsize + 1 );
	const size_t pad = ( align - *size % align ) % align;

	if( pad > SIZE_MAX - *size || count > ( SIZE_MAX - *size - pad ) / elemsize )
	{
		*overflow = true;
		return 0;
	}

	const size_t offset = *size + pad;

	*size = offset + count * elemsize;

	return offset;
}

/*
================
R_AliasMeshArray

================
*/
static void *R_AliasMeshArray( void *mesh, size_t offset )
{
	byte *base = mesh;

	return base + offset;
}

/*
================
R_AliasAllocMesh

================
*/
static aliasmesh_t *R_AliasAllocMesh( const char *name, size_t numverts, size_t numtris )
{
	size_t size = sizeof( aliasmesh_t );
	qboolean overflow = false;

	R_AliasMeshReserve( &size, &overflow, numtris * 3, sizeof( aliasedge_t ));
	const size_t stverts = R_AliasMeshReserve( &size, &overflow, numverts, sizeof( stvert_t ));
	const size_t triangles = R_AliasMeshReserve( &size, &overflow, numtris, sizeof( dtriangle_t ));
	const size_t stripverts = R_AliasMeshReserve( &size, &overflow, numtris + 2, sizeof( int ));
	const size_t bestverts = R_AliasMeshReserve( &size, &overflow, numtris + 2, sizeof( int ));
	const size_t striptris = R_AliasMeshReserve( &size, &overflow, numtris, sizeof( int ));
	const size_t besttris = R_AliasMeshReserve( &size, &overflow, numtris, sizeof( int ));
	const size_t backverts = R_AliasMeshReserve( &size, &overflow, numverts, sizeof( int ));

	// worst case is a strip per triangle and the end of list marker
	const size_t commands = R_AliasMeshReserve( &size, &overflow, numtris * 10 + 1, sizeof( int ));
	const size_t used = R_AliasMeshReserve( &size, &overflow, numtris, sizeof( byte ));

	if( overflow )
	{
		gEngfuncs.Con_Printf( S_ERROR "%s: %s is corrupted or too big\n", __func__, name );
		return NULL;
	}

	aliasmesh_t *mesh = Mem_Malloc( r_temppool, size );

	mesh->numtris = numtris;
	mesh->stripcount = 0;
	mesh->numedges = numtris * 3;
	mesh->stverts = R_AliasMeshArray( mesh, stverts );
	mesh->triangles = R_AliasMeshArray( mesh, triangles );
	mesh->stripverts = R_AliasMeshArray( mesh, stripverts );
	mesh->bestverts = R_AliasMeshArray( mesh, bestverts );
	mesh->striptris = R_AliasMeshArray( mesh, striptris );
	mesh->besttris = R_AliasMeshArray( mesh, besttris );
	mesh->backverts = R_AliasMeshArray( mesh, backverts );
	mesh->commands = R_AliasMeshArray( mesh, commands );
	mesh->used = R_AliasMeshArray( mesh, used );

	memset( mesh->backverts, 0, numverts * sizeof( *mesh->backverts ));
	memset( mesh->used, 0, numtris );

	return mesh;
}

/*
================
R_AliasBuildArrays

================
*/
static void R_AliasBuildArrays( model_t *m, aliashdr_t *hdr, aliasmesh_t *mesh )
{
	int numverts = hdr->numverts;

	// the back side of the seam has other texture coordinates, so it needs a copy of the vertex
	for( int i = 0; i < hdr->numtris && numverts <= USHRT_MAX + 1; i++ )
	{
		if( mesh->triangles[i].facesfront )
			continue;

		for( int k = 0; k < 3; k++ )
		{
			int v = mesh->triangles[i].vertindex[k];

			if( mesh->stverts[v].onseam && !mesh->backverts[v] )
				mesh->backverts[v] = numverts++;
		}
	}

	if( numverts > USHRT_MAX + 1 || hdr->numtris > INT_MAX / 3 )
	{
		gEngfuncs.Con_DPrintf( S_WARN "%s: %s is too big for glDrawElements\n", __func__, m->name );
		return;
	}

	size_t size = sizeof( aliasarrays_t );
	qboolean overflow = false;

	const size_t posevert = R_AliasMeshReserve( &size, &overflow, numverts, sizeof( int ));
	const size_t texcoords = R_AliasMeshReserve( &size, &overflow, numverts, sizeof( vec2_t ));
	const size_t verts = R_AliasMeshReserve( &size, &overflow, numverts, sizeof( vec3_t ));
	const size_t colors = R_AliasMeshReserve( &size, &overflow, numverts, sizeof( vec4_t ));
	const size_t elems = R_AliasMeshReserve( &size, &overflow, (size_t)hdr->numtris * 3, sizeof( unsigned short ));

	if( overflow )
	{
		gEngfuncs.Con_Printf( S_ERROR "%s: %s is corrupted or too big\n", __func__, m->name );
		return;
	}

	aliasarrays_t *arrays = Mem_Malloc( m->mempool, size );

	arrays->numverts = numverts;
	arrays->numelems = hdr->numtris * 3;
	arrays->posevert = R_AliasMeshArray( arrays, posevert );
	arrays->texcoords = R_AliasMeshArray( arrays, texcoords );
	arrays->verts = R_AliasMeshArray( arrays, verts );
	arrays->colors = R_AliasMeshArray( arrays, colors );
	arrays->elems = R_AliasMeshArray( arrays, elems );

	for( int v = 0; v < hdr->numverts; v++ )
	{
		arrays->posevert[v] = v;
		arrays->texcoords[v][0] = ( mesh->stverts[v].s + 0.5f ) / hdr->skinwidth;
		arrays->texcoords[v][1] = ( mesh->stverts[v].t + 0.5f ) / hdr->skinheight;

		int back = mesh->backverts[v];

		if( !back )
			continue;

		arrays->posevert[back] = v;
		arrays->texcoords[back][0] = ( mesh->stverts[v].s + hdr->skinwidth / 2 + 0.5f ) / hdr->skinwidth;
		arrays->texcoords[back][1] = arrays->texcoords[v][1];
	}

	for( int i = 0; i < hdr->numtris; i++ )
	{
		for( int k = 0; k < 3; k++ )
		{
			int v = mesh->triangles[i].vertindex[k];

			if( !mesh->triangles[i].facesfront && mesh->backverts[v] )
				v = mesh->backverts[v];

			arrays->elems[(size_t)i * 3 + k] = v;
		}
	}

	hdr->arrays = arrays;
}

/*
================
GL_MakeAliasModelDisplayLists

================
*/
static qboolean GL_MakeAliasModelDisplayLists( model_t *m, aliashdr_t *hdr, const stvert_t *pinstverts )
{
	aliasmesh_t *mesh = R_AliasAllocMesh( m->name, hdr->numverts, hdr->numtris );

	if( !mesh )
		return false;

	// the engine checked the mesh, but it doesn't keep it
	memcpy( mesh->stverts, pinstverts, hdr->numverts * sizeof( *mesh->stverts ));
	memcpy( mesh->triangles, &pinstverts[hdr->numverts], hdr->numtris * sizeof( *mesh->triangles ));

	for( int i = 0; i < hdr->numtris; i++ )
	{
		for( int k = 0; k < 3; k++ )
		{
			aliasedge_t *edge = &mesh->edges[(size_t)i * 3 + k];

			edge->v[0] = mesh->triangles[i].vertindex[k];
			edge->v[1] = mesh->triangles[i].vertindex[( k + 1 ) % 3];
			edge->facesfront = mesh->triangles[i].facesfront;
			edge->tri = i;
			edge->opposite = mesh->triangles[i].vertindex[( k + 2 ) % 3];
		}
	}

	qsort( mesh->edges, mesh->numedges, sizeof( *mesh->edges ), R_AliasCompareEdges );

	int numcommands = R_AliasBuildCommands( mesh, hdr );

	hdr->commands = Mem_Malloc( m->mempool, numcommands * sizeof( *hdr->commands ));
	memcpy( hdr->commands, mesh->commands, numcommands * sizeof( *hdr->commands ));

	R_AliasBuildArrays( m, hdr, mesh );

	Mem_Free( mesh );

	// poses are stored as is, the command list picks vertexes from them
	hdr->poseverts = hdr->numverts;
	hdr->posedata = Mem_Malloc( m->mempool, (size_t)hdr->numposes * hdr->poseverts * sizeof( *hdr->posedata ));

	for( int i = 0; i < hdr->numposes; i++ )
	{
		trivertex_t *verts = &hdr->posedata[(size_t)i * hdr->poseverts];

		memcpy( verts, hdr->pposeverts[i], hdr->poseverts * sizeof( *verts ));

		for( int j = 0; j < hdr->poseverts; j++ )
		{
			if( verts[j].lightnormalindex >= NUMVERTEXNORMALS )
				verts[j].lightnormalindex = 0;
		}
	}

	return true;
}

/*
==============================================================================

ALIAS MODELS

==============================================================================
*/


/*
===============
Mod_CreateSkinData
===============
*/
static rgbdata_t *Mod_CreateSkinData( model_t *mod, const byte *data, int width, int height )
{
	rgbdata_t skin = { 0 };

	skin.width = width;
	skin.height = height;
	skin.depth = 1;
	skin.type = PF_INDEXED_24;
	skin.flags = IMAGE_HAS_COLOR|IMAGE_QUAKEPAL;
	skin.encode = DXT_ENCODE_DEFAULT;
	skin.numMips = 1;
	skin.buffer = (byte *)data;
	skin.palette = (byte *)tr.palette;
	skin.size = width * height;

	if( !gEngfuncs.Image_CustomPalette() )
	{
		for( int i = 0; i < skin.width * skin.height; i++ )
		{
			if( data[i] > 224 && data[i] != 255 )
			{
				SetBits( skin.flags, IMAGE_HAS_LUMA );
				break;
			}
		}
	}

	// for alias models only player can have remap textures
	if( mod != NULL && !Q_stricmp( mod->name, "player" ))
	{
		int i = mod->numtextures;
		mod->textures = (texture_t **)Mem_Realloc( mod->mempool, mod->textures, ( i + 1 ) * sizeof( texture_t* ));
		int size = width * height + 768;
		texture_t *tx = Mem_Calloc( mod->mempool, sizeof( *tx ) + size );
		mod->textures[i] = tx;

		Q_strncpy( tx->name, "DM_Skin", sizeof( tx->name ));
		tx->anim_min = SHIRT_HUE_START; // topcolor start
		tx->anim_max = SHIRT_HUE_END; // topcolor end
		// bottomcolor start always equal is (topcolor end + 1)
		tx->anim_total = PANTS_HUE_END;// bottomcolor end

		tx->width = width;
		tx->height = height;

		// the pixels immediately follow the structures
		memcpy( (tx+1), data, width * height );
		memcpy( ((byte *)(tx+1)+(width * height)), skin.palette, 768 );
		mod->numtextures++;	// done
	}

	// make an copy
	return gEngfuncs.FS_CopyImage( &skin );
}

static const void *Mod_LoadSingleSkin( model_t *loadmodel, const daliasskintype_t *pskintype, int skinnum, int size )
{
	const byte *ptexture = (const byte *)&pskintype[1];

	string name, checkname;
	Q_snprintf( name, sizeof( name ), "%s:frame%i", loadmodel->name, skinnum );
	Q_snprintf( checkname, sizeof( checkname ), "%s_%i.tga", loadmodel->name, skinnum );

	rgbdata_t *pic;
	if( !gEngfuncs.fsapi->FileExists( checkname, false ) || ( pic = gEngfuncs.FS_LoadImage( checkname, NULL, 0 )) == NULL )
		pic = Mod_CreateSkinData( loadmodel, ptexture, m_pAliasHeader->skinwidth, m_pAliasHeader->skinheight );

	m_pAliasHeader->gl_texturenum[skinnum][0] =
		m_pAliasHeader->gl_texturenum[skinnum][1] =
		m_pAliasHeader->gl_texturenum[skinnum][2] =
		m_pAliasHeader->gl_texturenum[skinnum][3] = GL_LoadTextureInternal( name, pic, 0 );
	gEngfuncs.FS_FreeImage( pic );

	if( FBitSet( R_GetTexture( m_pAliasHeader->gl_texturenum[skinnum][0] )->flags, TF_HAS_LUMA ))
	{
		string lumaname;
		Q_snprintf( lumaname, sizeof( lumaname ), "%s:luma%i", loadmodel->name, skinnum );

		pic = Mod_CreateSkinData( NULL,	ptexture, m_pAliasHeader->skinwidth, m_pAliasHeader->skinheight );
		m_pAliasHeader->fb_texturenum[skinnum][0] =
			m_pAliasHeader->fb_texturenum[skinnum][1] =
			m_pAliasHeader->fb_texturenum[skinnum][2] =
			m_pAliasHeader->fb_texturenum[skinnum][3] = GL_LoadTextureInternal( lumaname, pic, TF_MAKELUMA );
		gEngfuncs.FS_FreeImage( pic );
	}

	return ptexture + size;
}

static const void *Mod_LoadGroupSkin( model_t *loadmodel, const daliasskintype_t *pskintype, int skinnum, int size )
{
	// animating skin group.  yuck.
	const daliasskingroup_t *pinskingroup = (const daliasskingroup_t *)&pskintype[1];
	const daliasskininterval_t *pinskinintervals = (const daliasskininterval_t *)(&pinskingroup[1]);
	const byte *ptexture = (const byte *)&pinskinintervals[pinskingroup->numskins];

	int i;
	for( i = 0; i < pinskingroup->numskins; i++ )
	{
		string name;
		Q_snprintf( name, sizeof( name ), "%s_%i_%i", loadmodel->name, skinnum, i );
		rgbdata_t *pic = Mod_CreateSkinData( loadmodel, ptexture, m_pAliasHeader->skinwidth, m_pAliasHeader->skinheight );
		m_pAliasHeader->gl_texturenum[skinnum][i & 3] = GL_LoadTextureInternal( name, pic, 0 );
		gEngfuncs.FS_FreeImage( pic );

		if( FBitSet( R_GetTexture( m_pAliasHeader->gl_texturenum[skinnum][i & 3] )->flags, TF_HAS_LUMA ))
		{
			string lumaname;
			Q_snprintf( lumaname, sizeof( lumaname ), "%s_%i_%i_luma", loadmodel->name, skinnum, i );
			pic = Mod_CreateSkinData( NULL, ptexture, m_pAliasHeader->skinwidth, m_pAliasHeader->skinheight );
			m_pAliasHeader->fb_texturenum[skinnum][i & 3] = GL_LoadTextureInternal( lumaname, pic, TF_MAKELUMA );
			gEngfuncs.FS_FreeImage( pic );
		}

		ptexture += size;
	}

	for( int j = i; i < 4; i++ )
	{
		m_pAliasHeader->gl_texturenum[skinnum][i & 3] = m_pAliasHeader->gl_texturenum[skinnum][i - j];
		m_pAliasHeader->fb_texturenum[skinnum][i & 3] = m_pAliasHeader->fb_texturenum[skinnum][i - j];
	}

	return ptexture;
}

/*
===============
Mod_LoadAllSkins
===============
*/
static const void *Mod_LoadAllSkins( model_t *mod, int numskins, const daliasskintype_t *pskintype )
{
	int size = m_pAliasHeader->skinwidth * m_pAliasHeader->skinheight;

	// TODO: texture replacement support here
	for( int i = 0; i < numskins; i++ )
	{
		if( pskintype->type == ALIAS_SKIN_SINGLE )
			pskintype = Mod_LoadSingleSkin( mod, pskintype, i, size );
		else
			pskintype = Mod_LoadGroupSkin( mod, pskintype, i, size );
	}

	return pskintype;
}

//=========================================================================

/*
=================
Mod_LoadAliasModel
=================
*/
void Mod_LoadAliasModel( model_t *mod, const void *buffer, qboolean *loaded )
{
	if( loaded ) *loaded = false;
	const daliashdr_t *pinmodel = (const daliashdr_t *)buffer;
	m_pAliasHeader = mod->cache.data;
	if( !m_pAliasHeader ) return;

	// load the skins
	const daliasskintype_t *pskintype = (const daliasskintype_t *)&pinmodel[1];
	const stvert_t *pinstverts = Mod_LoadAllSkins( mod, m_pAliasHeader->numskins, pskintype );

	// build the draw lists from base s and t vertices and triangles
	const qboolean success = GL_MakeAliasModelDisplayLists( mod, m_pAliasHeader, pinstverts );

	m_pAliasHeader = NULL;

	if( loaded )
		*loaded = success;
}

void Mod_AliasUnloadTextures( void *data )
{
	aliashdr_t *palias = data;
	if( !palias ) return; // already freed

	for( int i = 0; i < MAX_SKINS; i++ )
	{
		if( !palias->gl_texturenum[i][0] )
			break;

		for( int j = 0; j < 4; j++ )
		{
			GL_FreeTexture( palias->gl_texturenum[i][j] );
			GL_FreeTexture( palias->fb_texturenum[i][j] );
		}
	}
}

/*
=============================================================

  ALIAS MODELS

=============================================================
*/

/*
===============
R_AliasSetupLighting

===============
*/
static void R_AliasSetupLighting( alight_t *plight )
{
	if( !m_pAliasHeader || !plight )
		return;

	g_alias.ambientlight = plight->ambientlight;
	g_alias.shadelight = plight->shadelight;
	VectorCopy( plight->plightvec, g_alias.lightvec );
	VectorCopy( plight->color, g_alias.lightcolor );

	// transform back to local space
	Matrix4x4_VectorIRotate( RI.objectMatrix, g_alias.lightvec, g_alias.lightvec_local );
	VectorNormalize( g_alias.lightvec_local );
}

/*
===============
R_AliasLighting

===============
*/
static void R_AliasLighting( float *lv, const vec3_t normal )
{
	float illum = g_alias.ambientlight;

	float lightcos = DotProduct( normal, g_alias.lightvec_local ); // -1 colinear, 1 opposite
	if( lightcos > 1.0f ) lightcos = 1.0f;

	illum += g_alias.shadelight;

	float r = SHADE_LAMBERT;

	// do modified hemispherical lighting
	if( r <= 1.0f )
	{
		r += 1.0f;
		lightcos = (( r - 1.0f ) - lightcos) / r;
		if( lightcos > 0.0f )
			illum += g_alias.shadelight * lightcos;
	}
	else
	{
		lightcos = (lightcos + ( r - 1.0f )) / r;
		if( lightcos > 0.0f )
			illum -= g_alias.shadelight * lightcos;
	}

	illum = bound( 0.0f, illum, 255.0f );

	*lv = LightToTexGamma( illum * 4 ) / 1023.0f;
}

/*
===============
R_AliasSetRemapColors

===============
*/
static void R_AliasSetRemapColors( int newTop, int newBottom )
{
	if( gEngfuncs.CL_EntitySetRemapColors( RI.currententity, RI.currentmodel, newTop, newBottom ))
		m_fDoRemap = true;
}

/*
=============
GL_DrawAliasFrame
=============
*/
static void GL_DrawAliasFrame( aliashdr_t *paliashdr )
{
	const trivertex_t *pose0 = &paliashdr->posedata[(size_t)g_alias.oldpose * paliashdr->poseverts];
	const trivertex_t *pose1 = &paliashdr->posedata[(size_t)g_alias.newpose * paliashdr->poseverts];
	int *order = paliashdr->commands;

	while( 1 )
	{
		// get the vertex count and primitive type
		int count = *order++;
		if( !count ) break; // done

		if( count < 0 )
		{
			pglBegin( GL_TRIANGLE_FAN );
			count = -count;
		}
		else
		{
			pglBegin( GL_TRIANGLE_STRIP );
		}

		do
		{
			// texture coordinates come from the draw list
			if( GL_Support( GL_ARB_MULTITEXTURE ) && glState.activeTMU > 0 )
			{
				GL_MultiTexCoord2f( XASH_TEXTURE0, ((float *)order)[0], ((float *)order)[1] );
				GL_MultiTexCoord2f( XASH_TEXTURE1, ((float *)order)[0], ((float *)order)[1] );
			}
			else
			{
				pglTexCoord2f( ((float *)order)[0], ((float *)order)[1] );
			}

			// normals and vertexes come from the frame list
			const trivertex_t *verts0 = &pose0[order[2]];
			const trivertex_t *verts1 = &pose1[order[2]];
			order += 3;

			vec3_t norm;
			VectorLerp( m_bytenormals[verts0->lightnormalindex], g_alias.lerpfrac, m_bytenormals[verts1->lightnormalindex], norm );
			VectorNormalize( norm );
			float lv_tmp;
			R_AliasLighting( &lv_tmp, norm );
			pglColor4f( g_alias.lightcolor[0] * lv_tmp, g_alias.lightcolor[1] * lv_tmp, g_alias.lightcolor[2] * lv_tmp, tr.blend );
			vec3_t vert;
			VectorLerp( verts0->v, g_alias.lerpfrac, verts1->v, vert );
			pglVertex3fv( vert );
		} while( --count );

		pglEnd();
	}
}

/*
=============
GL_DrawAliasArrays

=============
*/
static void GL_DrawAliasArrays( aliashdr_t *paliashdr )
{
	const trivertex_t *pose0 = &paliashdr->posedata[(size_t)g_alias.oldpose * paliashdr->poseverts];
	const trivertex_t *pose1 = &paliashdr->posedata[(size_t)g_alias.newpose * paliashdr->poseverts];
	aliasarrays_t *arrays = paliashdr->arrays;

	for( int i = 0; i < arrays->numverts; i++ )
	{
		const trivertex_t *verts0 = &pose0[arrays->posevert[i]];
		const trivertex_t *verts1 = &pose1[arrays->posevert[i]];

		vec3_t norm;
		VectorLerp( m_bytenormals[verts0->lightnormalindex], g_alias.lerpfrac, m_bytenormals[verts1->lightnormalindex], norm );
		VectorNormalize( norm );

		float lv;
		R_AliasLighting( &lv, norm );

		Vector4Set( arrays->colors[i], g_alias.lightcolor[0] * lv, g_alias.lightcolor[1] * lv, g_alias.lightcolor[2] * lv, tr.blend );
		VectorLerp( verts0->v, g_alias.lerpfrac, verts1->v, arrays->verts[i] );
	}

	pglEnableClientState( GL_VERTEX_ARRAY );
	pglVertexPointer( 3, GL_FLOAT, 0, arrays->verts );

	pglEnableClientState( GL_COLOR_ARRAY );
	pglColorPointer( 4, GL_FLOAT, 0, arrays->colors );

	const qboolean luma = GL_Support( GL_ARB_MULTITEXTURE ) && glState.activeTMU > 0;

	if( luma )
	{
		GL_SelectTexture( XASH_TEXTURE1 );
		pglEnableClientState( GL_TEXTURE_COORD_ARRAY );
		pglTexCoordPointer( 2, GL_FLOAT, 0, arrays->texcoords );
		GL_SelectTexture( XASH_TEXTURE0 );
	}

	pglEnableClientState( GL_TEXTURE_COORD_ARRAY );
	pglTexCoordPointer( 2, GL_FLOAT, 0, arrays->texcoords );

	GL_DrawRangeElements( GL_TRIANGLES, 0, arrays->numverts - 1, arrays->numelems, GL_UNSIGNED_SHORT, arrays->elems );

	pglDisableClientState( GL_TEXTURE_COORD_ARRAY );

	if( luma )
	{
		GL_SelectTexture( XASH_TEXTURE1 );
		pglDisableClientState( GL_TEXTURE_COORD_ARRAY );
	}

	pglDisableClientState( GL_COLOR_ARRAY );
	pglDisableClientState( GL_VERTEX_ARRAY );
}

/*
=============
GL_DrawAliasShadow
=============
*/
static void GL_DrawAliasShadow( aliashdr_t *paliashdr )
{
	if( FBitSet( RI.currententity->curstate.effects, EF_NOSHADOW ))
		return;

	if( glState.stencilEnabled )
		pglEnable( GL_STENCIL_TEST );

	float vec_x = -g_alias.lightvec[0] * 8.0f;
	float vec_y = -g_alias.lightvec[1] * 8.0f;

	r_stats.c_alias_polys += paliashdr->numtris;

	const trivertex_t *pose0 = &paliashdr->posedata[(size_t)g_alias.oldpose * paliashdr->poseverts];
	const trivertex_t *pose1 = &paliashdr->posedata[(size_t)g_alias.newpose * paliashdr->poseverts];
	int *order = paliashdr->commands;

	while( 1 )
	{
		// get the vertex count and primitive type
		int count = *order++;
		if( !count ) break; // done

		if( count < 0 )
		{
			pglBegin( GL_TRIANGLE_FAN );
			count = -count;
		}
		else
		{
			pglBegin( GL_TRIANGLE_STRIP );
		}

		do
		{
			// texture coordinates come from the draw list
			// (skipped for shadows) pglTexCoord2fv ((float *)order);

			// normals and vertexes come from the frame list
			const trivertex_t *verts0 = &pose0[order[2]];
			const trivertex_t *verts1 = &pose1[order[2]];
			order += 3;

			vec3_t av, point;
			VectorLerp( verts0->v, g_alias.lerpfrac, verts1->v, av );
			point[0] = av[0] * paliashdr->scale[0] + paliashdr->scale_origin[0];
			point[1] = av[1] * paliashdr->scale[1] + paliashdr->scale_origin[1];
			point[2] = av[2] * paliashdr->scale[2] + paliashdr->scale_origin[2];
			Matrix3x4_VectorTransform( RI.objectMatrix, point, av );

			point[0] = av[0] - (vec_x * ( av[2] - g_alias.lightspot[2] ));
			point[1] = av[1] - (vec_y * ( av[2] - g_alias.lightspot[2] ));
			point[2] = g_alias.lightspot[2] + 1.0f;

			pglVertex3fv( point );
		} while( --count );

		pglEnd();
	}

	if( glState.stencilEnabled )
		pglDisable( GL_STENCIL_TEST );
}

/*
====================
R_AliasLerpMovement

====================
*/
static void R_AliasLerpMovement( cl_entity_t *e )
{
	float	f = 1.0f;

	// don't do it if the goalstarttime hasn't updated in a while.
	// NOTE: Because we need to interpolate multiplayer characters, the interpolation time limit
	// was increased to 1.0 s., which is 2x the max lag we are accounting for.
	if( g_alias.interpolate && ( g_alias.time < e->curstate.animtime + 1.0f ) && ( e->curstate.animtime != e->latched.prevanimtime ))
		f = ( g_alias.time - e->curstate.animtime ) / ( e->curstate.animtime - e->latched.prevanimtime );

	if( ENGINE_GET_PARM( PARM_PLAYING_DEMO ) == DEMO_QUAKE1 )
		f = f + 1.0f;

	g_alias.lerpfrac = bound( 0.0f, f, 1.0f );

	if( e->player || e->curstate.movetype != MOVETYPE_STEP )
		return; // monsters only

	// Con_Printf( "%4.2f %.2f %.2f\n", f, e->curstate.animtime, g_alias.time );
	VectorLerp( e->latched.prevorigin, f, e->curstate.origin, e->origin );

	if( !VectorCompareEpsilon( e->curstate.angles, e->latched.prevangles, ON_EPSILON ))
	{
		vec4_t	q, q1, q2;

		AngleQuaternion( e->curstate.angles, q1, false );
		AngleQuaternion( e->latched.prevangles, q2, false );
		QuaternionSlerp( q2, q1, f, q );
		QuaternionAngle( q, e->angles );
	}
	else VectorCopy( e->curstate.angles, e->angles );

	// NOTE: this completely over control about angles and don't broke interpolation
	if( FBitSet( e->model->flags, ALIAS_ROTATE ))
		e->angles[1] = anglemod( 100.0f * g_alias.time );
}

/*
=================
R_SetupAliasFrame

=================
*/
static void R_SetupAliasFrame( cl_entity_t *e, aliashdr_t *paliashdr )
{
	int oldframe = e->latched.prevframe;
	int newframe = e->curstate.frame;

	if( newframe < 0 )
	{
		newframe = 0;
	}
	else if( newframe >= paliashdr->numframes )
	{
		if( newframe > paliashdr->numframes )
			gEngfuncs.Con_Reportf( S_WARN "%s: no such frame %d (%s)\n", __func__, newframe, e->model->name );
		newframe = paliashdr->numframes - 1;
	}

	if(( oldframe >= paliashdr->numframes ) || ( oldframe < 0 ))
		oldframe = newframe;

	int numposes = paliashdr->frames[newframe].numposes;

	int oldpose, newpose;
	if( numposes > 1 )
	{
		oldpose = newpose = paliashdr->frames[newframe].firstpose;
		float interval = 1.0f / paliashdr->frames[newframe].interval;
		double cycle = fmod( g_alias.time * interval, numposes );

		if( !( cycle >= 0.0 ))
			cycle = 0.0;

		int pose = (int)cycle;
		oldpose += pose; // lerpframe from
		newpose += ( pose + 1 ) % numposes; // lerpframe to
		g_alias.lerpfrac = cycle - pose;
	}
	else
	{
		oldpose = paliashdr->frames[oldframe].firstpose;
		newpose = paliashdr->frames[newframe].firstpose;
	}

	g_alias.oldpose = oldpose;
	g_alias.newpose = newpose;

	if( r_studio_drawelements.value && paliashdr->arrays )
		GL_DrawAliasArrays( paliashdr );
	else GL_DrawAliasFrame( paliashdr );
}

/*
===============
R_StudioDrawAbsBBox

===============
*/
static void R_AliasDrawAbsBBox( cl_entity_t *e, const vec3_t absmin, const vec3_t absmax )
{
	// looks ugly, skip
	if( r_drawentities->value != 5 || e == tr.viewent )
		return;

	// compute a full bounding box
	vec3_t p[8];
	for( int i = 0; i < 8; i++ )
	{
		p[i][0] = ( i & 1 ) ? absmin[0] : absmax[0];
		p[i][1] = ( i & 2 ) ? absmin[1] : absmax[1];
		p[i][2] = ( i & 4 ) ? absmin[2] : absmax[2];
	}

	GL_Bind( XASH_TEXTURE0, tr.whiteTexture );
	TriColor4f( 0.5f, 0.5f, 1.0f, 0.5f );
	TriRenderMode( kRenderTransAdd );
	pglTexEnvf( GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE );

	TriBegin( TRI_QUADS );
	for( int i = 0; i < 6; i++ )
	{
		TriBrightness( g_alias.shadelight / 255.0f );
		TriVertex3fv( p[boxpnt[i][0]] );
		TriVertex3fv( p[boxpnt[i][1]] );
		TriVertex3fv( p[boxpnt[i][2]] );
		TriVertex3fv( p[boxpnt[i][3]] );
	}
	TriEnd();

	TriRenderMode( kRenderNormal );
}

static void R_AliasDrawLightTrace( cl_entity_t *e )
{
	if( r_drawentities->value == 7 )
	{
		vec3_t	origin;

		pglDisable( GL_TEXTURE_2D );
		pglDisable( GL_DEPTH_TEST );

		pglBegin( GL_LINES );
		pglColor3f( 1, 0.5, 0 );
		pglVertex3fv( e->origin );
		pglVertex3fv( g_alias.lightspot );
		pglEnd();

		pglBegin( GL_LINES );
		pglColor3f( 0, 0.5, 1 );
		VectorMA( g_alias.lightspot, -64.0f, g_alias.lightvec, origin );
		pglVertex3fv( g_alias.lightspot );
		pglVertex3fv( origin );
		pglEnd();

		pglPointSize( 5.0f );
		pglColor3f( 1, 0, 0 );
		pglBegin( GL_POINTS );
		pglVertex3fv( g_alias.lightspot );
		pglEnd();
		pglPointSize( 1.0f );

		pglEnable( GL_DEPTH_TEST );
		pglEnable( GL_TEXTURE_2D );
	}
}

/*
================
R_AliasSetupTimings

init current time for a given model
================
*/
static void R_AliasSetupTimings( void )
{
	if( FBitSet( RI.rvp.flags, RF_DRAW_WORLD ))
	{
		// synchronize with server time
		g_alias.time = gp_cl->time;
	}
	else
	{
		// menu stuff
		g_alias.time = gp_host->realtime;
	}

	m_fDoRemap = false;
}

/*
=================
R_DrawAliasModel

=================
*/
void R_DrawAliasModel( cl_entity_t *e )
{
	model_t *clmodel = RI.currententity->model;

	vec3_t absmin, absmax;
	VectorAdd( e->origin, clmodel->mins, absmin );
	VectorAdd( e->origin, clmodel->maxs, absmax );

	if( R_CullModel( e, absmin, absmax ))
		return;

	//
	// locate the proper data
	//
	m_pAliasHeader = (aliashdr_t *)gEngfuncs.Mod_Extradata( mod_alias, RI.currententity->model );
	if( !m_pAliasHeader ) return;

	// init time
	R_AliasSetupTimings();

	// angles will be modify below keep original
	vec3_t angles = Vec3( e->angles );

	R_AliasLerpMovement( e );

	if( !FBitSet( gp_host->features, ENGINE_COMPENSATE_QUAKE_BUG ))
		e->angles[PITCH] = -e->angles[PITCH]; // stupid quake bug

	// don't rotate clients, only aim
	if( e->player ) e->angles[PITCH] = 0.0f;

	//
	// get lighting information
	//
	vec3_t dir;
	alight_t lighting =
	{
		.plightvec = dir,
	};
	R_EntityDynamicLight( e, &lighting, FBitSet( RI.rvp.flags, RF_DRAW_WORLD ), g_alias.time, g_alias.lightspot, g_alias.lightvec );

	r_stats.c_alias_polys += m_pAliasHeader->numtris;
	r_stats.c_alias_models_drawn++;

	//
	// draw all the triangles
	//

	R_RotateForEntity( e );

	// model and frame independant
	R_AliasSetupLighting( &lighting );
	GL_SetRenderMode( e->curstate.rendermode );

	// setup remapping only for players
	player_info_t *playerinfo;
	if( e->player && ( playerinfo = pfnPlayerInfo( e->curstate.number - 1 )) != NULL )
	{
		// get remap colors
		int topcolor = bound( 0, playerinfo->topcolor, 13 );
		int bottomcolor = bound( 0, playerinfo->bottomcolor, 13 );
		R_AliasSetRemapColors( topcolor, bottomcolor );
	}

	if( tr.fFlipViewModel )
	{
		pglTranslatef( m_pAliasHeader->scale_origin[0], -m_pAliasHeader->scale_origin[1], m_pAliasHeader->scale_origin[2] );
		pglScalef( m_pAliasHeader->scale[0], -m_pAliasHeader->scale[1], m_pAliasHeader->scale[2] );
	}
	else
	{
		pglTranslatef( m_pAliasHeader->scale_origin[0], m_pAliasHeader->scale_origin[1], m_pAliasHeader->scale_origin[2] );
		pglScalef( m_pAliasHeader->scale[0], m_pAliasHeader->scale[1], m_pAliasHeader->scale[2] );
	}

	int anim = (int)(g_alias.time * 10) & 3;
	int skin = bound( 0, RI.currententity->curstate.skin, m_pAliasHeader->numskins - 1 );
	remap_info_t *pinfo = NULL;
	if( m_fDoRemap ) pinfo = gEngfuncs.CL_GetRemapInfoForEntity( e );

	if( r_lightmap->value && !r_fullbright->value )
		GL_Bind( XASH_TEXTURE0, tr.whiteTexture );
	else if( pinfo != NULL && pinfo->textures[skin] != 0 )
		GL_Bind( XASH_TEXTURE0, pinfo->textures[skin] );	// FIXME: allow remapping for skingroups someday
	else
	{
		GL_Bind( XASH_TEXTURE0, m_pAliasHeader->gl_texturenum[skin][anim] );

		if( FBitSet( R_GetTexture( m_pAliasHeader->gl_texturenum[skin][anim] )->flags, TF_HAS_ALPHA ))
		{
			pglEnable( GL_ALPHA_TEST );
			pglAlphaFunc( GL_GREATER, 0.0f );
			tr.blend = 1.0f;
		}
	}

	pglTexEnvf( GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE );

	if( GL_Support( GL_ARB_MULTITEXTURE ) && m_pAliasHeader->fb_texturenum[skin][anim] )
	{
		GL_Bind( XASH_TEXTURE1, m_pAliasHeader->fb_texturenum[skin][anim] );
		pglTexEnvf( GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_ADD );
	}

	pglShadeModel( GL_SMOOTH );
	R_SetupAliasFrame( e, m_pAliasHeader );

	if( GL_Support( GL_ARB_MULTITEXTURE ) && m_pAliasHeader->fb_texturenum[skin][anim] )
		GL_CleanUpTextureUnits( 1 );

	pglShadeModel( GL_FLAT );
	R_LoadIdentity();

	// get lerped origin
	VectorAdd( e->origin, clmodel->mins, absmin );
	VectorAdd( e->origin, clmodel->maxs, absmax );

	R_AliasDrawAbsBBox( e, absmin, absmax );
	R_AliasDrawLightTrace( e );

	pglTexEnvf( GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE );
	pglAlphaFunc( GL_GREATER, DEFAULT_ALPHATEST );
	pglDisable( GL_ALPHA_TEST );

	if( r_shadows.value )
	{
		// need to compute transformation matrix
		Matrix4x4_CreateFromEntity( RI.objectMatrix, e->angles, e->origin, 1.0f );
		pglDisable( GL_TEXTURE_2D );
		pglBlendFunc( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA );
		pglEnable( GL_BLEND );
		pglColor4f( 0.0f, 0.0f, 0.0f, 0.5f );
		pglDepthFunc( GL_LESS );

		GL_DrawAliasShadow( m_pAliasHeader );

		pglDepthFunc( GL_LEQUAL );
		pglEnable( GL_TEXTURE_2D );
		pglDisable( GL_BLEND );
		pglColor4f( 1.0f, 1.0f, 1.0f, 1.0f );
		R_LoadIdentity();
	}

	// restore original angles
	VectorCopy( angles, e->angles );
}

//==================================================================================
