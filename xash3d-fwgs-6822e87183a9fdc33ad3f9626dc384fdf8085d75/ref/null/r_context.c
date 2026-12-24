/*
r_context.c -- null renderer context
Copyright (C) 2023-2024 a1batross

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.
*/

#include <string.h>
#include "xash3d_types.h"
#include "const.h"
#include "cvardef.h"
#include "xash3d_mathlib.h"
#include "ref_api.h"
#include "crtlib.h"

/*
 * this initially was made to be able to run full client
 * in hazardous^Wheadless environments
 * but might be a starting point for new renderers as well
 */

static ref_api_t      gEngfuncs;
static ref_globals_t *gpGlobals;

#define NULLTEX_MAX 8192

typedef struct nulltex_s
{
	int  width;
	int  height;
	char name[256];
} nulltex_t;
static nulltex_t nulltex[NULLTEX_MAX];

static int R_AllocNullTexture( const char *name, int width, int height )
{
	for( int i = 0; i < ARRAYSIZE( nulltex ); i++ )
	{
		if( !COM_StringEmpty( nulltex[i].name ))
			continue;

		nulltex[i].width = width;
		nulltex[i].height = height;
		Q_strncpy( nulltex[i].name, name, sizeof( nulltex[i].name ));
		return i + 1;
	}

	return 0;
}

static nulltex_t *R_TextureForID( unsigned int texnum )
{
	if( texnum == 0 || texnum > ARRAYSIZE( nulltex ))
		return NULL;

	return &nulltex[texnum - 1];
}

static void R_SimpleStub( void )
{
	;
}

static void R_SimpleStubInt( int unused )
{
	;
}

static void R_SimpleStubBool( qboolean unused )
{
	;
}

static qboolean R_StudioFillAPI( struct engine_studio_api_s *api, struct r_studio_interface_s *pDefaultDraw )
{
	return false;
}

static void R_StudioSetDrawInterface( struct r_studio_interface_s *pDraw )
{
	;
}

static void R_GetDetailScaleForTexture( int texture, float *xScale, float *yScale )
{
	if( xScale ) *xScale = 1.0f;
	if( yScale ) *yScale = 1.0f;
}

static void R_SetDetailScaleForTexture( int texture, float xScale, float yScale )
{
	;
}

static void TexCoord2f( float u, float v )
{
	;
}

static void Fog( float flFogColor[3], float flStart, float flEnd, int bOn )
{
	;
}

static void ScreenToWorld( const float *screen, float *world )
{
	VectorClear( world );
}

static void GetMatrix( const int pname, float *matrix )
{
	;
}

static void FogParams( float flDensity, int iFogSkybox )
{
	;
}

static void R_FillTriAPI( triangleapi_t *api )
{
	api->TexCoord2f    = TexCoord2f;
	api->Fog           = Fog;
	api->ScreenToWorld = ScreenToWorld;
	api->GetMatrix     = GetMatrix;
	api->FogParams     = FogParams;
}

static qboolean R_Init( void )
{
	gEngfuncs.R_Init_Video( REF_SOFTWARE );
	return true;
}

static const char *R_GetConfigName( void )
{
	return NULL;
}

static qboolean R_SetDisplayTransform( ref_screen_rotation_t rotate, int x, int y, float unused1_default_at_1, float unused2_default_at_1 )
{
	return true;
}

static void GL_SetupAttributes( int safegl )
{
	;
}

static qboolean R_AddEntity( struct cl_entity_s *clent, int type )
{
	return true;
}

static void R_ProcessEntData( qboolean allocate, cl_entity_t *entities, unsigned int max_entities )
{
	;
}

static const byte *R_GetTextureOriginalBuffer( unsigned int idx )
{
	return NULL;
}

static int GL_LoadTextureFromBuffer( const char *name, rgbdata_t *pic, texFlags_t flags, qboolean update )
{
	// the image is already decoded, so just register it
	if( !pic )
		return 0;

	return R_AllocNullTexture( name, pic->width, pic->height );
}

static void GL_ProcessTexture( int texnum, float gamma, int topColor, int bottomColor )
{
	;
}

static void R_SetupSky( int *skytextures )
{
	;
}

static void R_Set2DOffset( float x, float y )
{
	;
}

static void R_DrawStretchPic( float x, float y, float w, float h, float s1, float t1, float s2, float t2, int texnum )
{
	;
}

static void FillRGBA( int rendermode, float x, float y, float w, float h, byte r, byte g, byte b, byte a )
{
	;
}

static int  WorldToScreen( const vec3_t world, vec3_t screen )
{
	VectorClear( screen );
	return 0;
}

static qboolean VID_ScreenShot( const char *filename, int shot_type )
{
	return false;
}

static qboolean VID_CubemapShot( const char *base, uint size, const float *vieworg, qboolean skyshot )
{
	return false;
}

static colorVec R_LightPoint( const float *p )
{
	colorVec c = { 0 };
	return c;
}

static void R_DecalShoot( int textureIndex, int entityIndex, int modelIndex, vec3_t pos, int flags, float scale )
{
	;
}

static int R_CreateDecalList( struct decallist_s *pList )
{
	return 0;
}

static float R_StudioEstimateFrame( cl_entity_t *e, mstudioseqdesc_t *pseqdesc, double time )
{
	return 0.0f;
}

static void R_StudioLerpMovement( cl_entity_t *e, double time, vec3_t origin, vec3_t angles )
{
	;
}

static void R_SetSkyCloudsTextures( int solidskyTexture, int alphaskyTexture )
{
	;
}

static void GL_SubdivideSurface( model_t *mod, msurface_t *fa )
{
	;
}

static void CL_RunLightStyles( lightstyle_t *ls )
{

}

static qboolean Mod_ProcessRenderData( model_t *mod, qboolean create, const byte *buffer, size_t buffersize )
{
	return true;
}

static void Mod_StudioLoadTextures( model_t *mod, void *data )
{
	;
}

static void CL_DrawParticles( double frametime, particle_t *particles, float partsize )
{
	;
}

static void CL_DrawTracers( double frametime, particle_t *tracers )
{
	;
}

static void CL_DrawBeams( int fTrans, BEAM *beams )
{
	;
}

static intptr_t RefGetParm( int parm, int arg )
{
	if( parm == PARM_GL_CONTEXT_TYPE )
		return CONTEXT_TYPE_SOFTWARE;

	if( parm == PARM_TEX_WIDTH || parm == PARM_TEX_HEIGHT )
	{
		nulltex_t *tex = R_TextureForID( (unsigned int)arg );

		if( tex && !COM_StringEmpty( tex->name ))
			return parm == PARM_TEX_WIDTH ? tex->width : tex->height;
	}

	return 0;
}

static int GL_FindTexture( const char *name )
{
	for( int i = 0; i < ARRAYSIZE( nulltex ); i++ )
	{
		if( !COM_StringEmpty( nulltex[i].name ) && !strcmp( nulltex[i].name, name ))
			return i + 1;
	}

	return 0;
}

static const char *GL_TextureName( unsigned int texnum )
{
	nulltex_t *tex = R_TextureForID( texnum );

	return ( tex && !COM_StringEmpty( tex->name )) ? tex->name : NULL;
}

static const byte *GL_TextureData( unsigned int texnum )
{
	return NULL;
}

static int GL_LoadTexture( const char *name, const byte *buf, size_t size, int flags )
{
	rgbdata_t *pic;
	int texnum;

	texnum = GL_FindTexture( name );
	if( texnum )
		return texnum;

	// decode via imagelib, exactly like the real renderers do; this is renderer
	// independent, so "imagelib accepts it" is our definition of "it loaded"
	pic = gEngfuncs.FS_LoadImage( name, buf, size );
	if( !pic )
		return 0;

	texnum = R_AllocNullTexture( name, pic->width, pic->height );
	gEngfuncs.FS_FreeImage( pic );

	return texnum;
}

static int GL_CreateTexture( const char *name, int width, int height, const void *buffer, texFlags_t flags )
{
	// no encoded image to decode here; the caller supplies the dimensions
	return R_AllocNullTexture( name, width, height );
}

static void GL_FreeTexture( unsigned int texnum )
{
	nulltex_t *tex = R_TextureForID( texnum );

	if( tex )
		tex->name[0] = 0;
}

static void R_OverrideTextureSourceSize( unsigned int textnum, unsigned int srcWidth, unsigned int srcHeight )
{

}

static void GL_UpdateTexture( int texnum, int cols, int rows, int width, int height, const byte *buffer, pixformat_t fmt )
{
	;
}

static void GL_Bind( int tmu, unsigned int texnum )
{
	;
}

static void GL_RenderFrame( const struct ref_viewpass_s *rvp )
{
	;
}

static void GL_OrthoBounds( const float *mins, const float *maxs )
{
	;
}

static qboolean R_SpeedsMessage( char *out, size_t size )
{
	return false;
}

static byte *Mod_GetCurrentVis( void )
{
	return NULL;
}

static void Color4f( float r, float g, float b, float a )
{
	;
}

static void Color4ub( unsigned char r, unsigned char g, unsigned char b, unsigned char a )
{
	;
}

static void Vertex3fv( const float *worldPnt )
{
	;
}

static void Vertex3f( float x, float y, float z )
{
	;
}

static void CullFace( TRICULLSTYLE mode )
{
	;
}

static void VGUI_SetupDrawing( qboolean rect )
{
	;
}

static void R_GetExtraParmsForTexture( int texture, byte *red, byte *green, byte *blue, byte *alpha )
{
	if( red )
		*red = 0;
	if( green )
		*green = 0;
	if( blue )
		*blue = 0;
	if( alpha )
		*alpha = 0;
}

static float R_GetFrameTime( void )
{
	return 0.0f;
}

static void R_SetCurrentEntity( cl_entity_t *ent )
{
	;
}

static void R_SetCurrentModel( model_t *mod )
{
	;
}

static int GL_LoadTextureArray( const char **names, int flags )
{
	return 0;
}

static int GL_CreateTextureArray( const char *name, int width, int height, int depth, const void *buffer, texFlags_t flags )
{
	return R_AllocNullTexture( name, width, height );
}

static void DrawSingleDecal( decal_t *pDecal, msurface_t *fa )
{
	;
}

static float *R_DecalSetupVerts( decal_t *pDecal, msurface_t *surf, int texture, int *outCount )
{
	if( outCount )
		*outCount = 0;

	return NULL;
}

static void R_EntityRemoveDecals( model_t *mod )
{
	;
}

static void GL_SelectTexture( int tmu )
{
	;
}

static void GL_LoadTextureMatrix( const float *glmatrix )
{
	;
}

static void GL_TexMatrixIdentity( void )
{
	;
}

static void GL_CleanUpTextureUnits( int last )
{
	;
}

static void GL_TexGen( unsigned int coord, unsigned int mode )
{
	;
}

static void GL_TextureTarget( unsigned int target )
{
	;
}

static void GL_TexCoordArrayMode( unsigned int texmode )
{
	;
}

static void GL_UpdateTexSize( int texnum, int width, int height, int depth )
{
	nulltex_t *tex = R_TextureForID( (unsigned int)texnum );

	if( tex )
	{
		tex->width = width;
		tex->height = height;
	}
}

static void GL_DrawParticles( const struct ref_viewpass_s *rvp, qboolean trans_pass, float frametime )
{
	;
}

static colorVec R_LightVec( const float *start, const float *end, float *lightspot, float *lightvec )
{
	colorVec c = { 0 };

	if( lightspot )
		VectorClear( lightspot );

	if( lightvec )
		VectorClear( lightvec );

	return c;
}

static struct mstudiotex_s *R_StudioGetTexture( cl_entity_t *e )
{
	return NULL;
}

static void *GL_GetProcAddress( const char *name )
{
	return NULL;
}

static void R_FillRenderAPI( render_api_t *api )
{
	api->GetExtraParmsForTexture = R_GetExtraParmsForTexture;
	api->GetFrameTime            = R_GetFrameTime;
	api->R_SetCurrentEntity      = R_SetCurrentEntity;
	api->R_SetCurrentModel       = R_SetCurrentModel;
	api->GL_CreateTexture        = GL_CreateTexture;
	api->GL_LoadTextureArray     = GL_LoadTextureArray;
	api->GL_CreateTextureArray   = GL_CreateTextureArray;
	api->DrawSingleDecal         = DrawSingleDecal;
	api->R_DecalSetupVerts       = R_DecalSetupVerts;
	api->R_EntityRemoveDecals    = R_EntityRemoveDecals;
	api->GL_SelectTexture        = GL_SelectTexture;
	api->GL_LoadTextureMatrix    = GL_LoadTextureMatrix;
	api->GL_TexMatrixIdentity    = GL_TexMatrixIdentity;
	api->GL_CleanUpTextureUnits  = GL_CleanUpTextureUnits;
	api->GL_TexGen               = GL_TexGen;
	api->GL_TextureTarget        = GL_TextureTarget;
	api->GL_TexCoordArrayMode    = GL_TexCoordArrayMode;
	api->GL_UpdateTexSize        = GL_UpdateTexSize;
	api->GL_DrawParticles        = GL_DrawParticles;
	api->LightVec                = R_LightVec;
	api->StudioGetTexture        = R_StudioGetTexture;
	api->GL_GetProcAddress       = GL_GetProcAddress;
}

static const ref_interface_t gReffuncs =
{
	.R_Init                = R_Init,
	.R_Shutdown            = R_SimpleStub,
	.R_GetConfigName       = R_GetConfigName,
	.R_SetDisplayTransform = R_SetDisplayTransform,

	.GL_SetupAttributes = GL_SetupAttributes,
	.GL_InitExtensions  = R_SimpleStub,
	.GL_ClearExtensions = R_SimpleStub,

	.R_GammaChanged       = R_SimpleStubBool,
	.R_BeginFrame         = R_SimpleStubBool,
	.R_RenderScene        = R_SimpleStub,
	.R_EndFrame           = R_SimpleStub,
	.R_PushScene          = R_SimpleStub,
	.R_PopScene           = R_SimpleStub,
	.GL_BackendStartFrame = R_SimpleStub,
	.GL_BackendEndFrame   = R_SimpleStub,

	.R_ClearScreen    = R_SimpleStub,
	.R_AllowFog       = R_SimpleStubBool,
	.GL_SetRenderMode = R_SimpleStubInt,

	.R_AddEntity      = R_AddEntity,
	.R_ProcessEntData = R_ProcessEntData,

	.R_ShowTextures = R_SimpleStub,

	.R_GetTextureOriginalBuffer = R_GetTextureOriginalBuffer,
	.GL_LoadTextureFromBuffer   = GL_LoadTextureFromBuffer,
	.GL_ProcessTexture          = GL_ProcessTexture,
	.R_SetupSky                 = R_SetupSky,

	.R_Set2DMode      = R_SimpleStubBool,
	.R_Set2DOffset    = R_Set2DOffset,
	.R_DrawStretchPic = R_DrawStretchPic,
	.FillRGBA         = FillRGBA,
	.WorldToScreen    = WorldToScreen,

	.VID_ScreenShot  = VID_ScreenShot,
	.VID_CubemapShot = VID_CubemapShot,

	.R_LightPoint = R_LightPoint,

	.R_DecalShoot      = R_DecalShoot,
	.R_DecalRemoveAll  = R_SimpleStubInt,
	.R_CreateDecalList = R_CreateDecalList,
	.R_ClearAllDecals  = R_SimpleStubBool,

	.R_StudioEstimateFrame = R_StudioEstimateFrame,
	.R_StudioLerpMovement  = R_StudioLerpMovement,
	.R_StudioFillAPI          = R_StudioFillAPI,
	.R_StudioSetDrawInterface = R_StudioSetDrawInterface,

	.R_SetSkyCloudsTextures     = R_SetSkyCloudsTextures,
	.GL_SubdivideSurface = GL_SubdivideSurface,
	.CL_RunLightStyles   = CL_RunLightStyles,


	.Mod_ProcessRenderData  = Mod_ProcessRenderData,
	.Mod_StudioLoadTextures = Mod_StudioLoadTextures,

	.CL_DrawParticles = CL_DrawParticles,
	.CL_DrawTracers   = CL_DrawTracers,
	.CL_DrawBeams     = CL_DrawBeams,

	.RefGetParm = RefGetParm,

	.R_GetDetailScaleForTexture = R_GetDetailScaleForTexture,
	.R_SetDetailScaleForTexture = R_SetDetailScaleForTexture,

	.GL_CreateTexture = GL_CreateTexture,
	.GL_FindTexture  = GL_FindTexture,
	.GL_TextureName  = GL_TextureName,
	.GL_TextureData  = GL_TextureData,
	.GL_LoadTexture  = GL_LoadTexture,
	.GL_FreeTexture  = GL_FreeTexture,
	.R_OverrideTextureSourceSize = R_OverrideTextureSourceSize,

	.GL_UpdateTexture = GL_UpdateTexture,

	.GL_Bind = GL_Bind,

	.GL_RenderFrame    = GL_RenderFrame,
	.GL_OrthoBounds    = GL_OrthoBounds,
	.R_SpeedsMessage   = R_SpeedsMessage,
	.Mod_GetCurrentVis = Mod_GetCurrentVis,
	.R_NewMap          = R_SimpleStub,
	.R_ClearScene      = R_SimpleStub,

	.TriRenderMode = R_SimpleStubInt,
	.Begin         = R_SimpleStubInt,
	.End           = R_SimpleStub,
	.Color4f       = Color4f,
	.Color4ub      = Color4ub,
	.Vertex3fv     = Vertex3fv,
	.Vertex3f      = Vertex3f,
	.CullFace      = CullFace,

	.R_FillRenderAPI = R_FillRenderAPI,
	.R_FillTriAPI    = R_FillTriAPI,

	.VGUI_SetupDrawing   = VGUI_SetupDrawing,
};

int EXPORT GetRefAPI( int version, ref_interface_t *funcs, ref_api_t *engfuncs, ref_globals_t *globals );
int EXPORT GetRefAPI( int version, ref_interface_t *funcs, ref_api_t *engfuncs, ref_globals_t *globals )
{
	if( version != REF_API_VERSION )
		return 0;

	// fill in our callbacks
	*funcs = gReffuncs;
	gEngfuncs = *engfuncs;
	gpGlobals = globals;

	return REF_API_VERSION;
}
