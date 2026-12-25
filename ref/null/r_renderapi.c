/*
r_renderapi.c -- null renderer RenderAPI
Copyright (C) 2026 a1batross

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.
*/

#include "r_local.h"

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

void R_FillRenderAPI( render_api_t *api )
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
