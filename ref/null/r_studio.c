/*
r_studio.c -- null renderer studio API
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
#include "r_studioint.h"

static float bonetransform[MAXSTUDIOBONES][3][4];
static float lighttransform[MAXSTUDIOBONES][3][4];
static float rotationmatrix[3][4];
static int studiomodelcount;
static int modelsdrawn;

static cl_entity_t *R_StudioGetCurrentEntity( void )
{
	return NULL;
}

static player_info_t *R_StudioPlayerInfo( int index )
{
	return NULL;
}

static entity_state_t *R_StudioGetPlayerState( int index )
{
	return NULL;
}

static void R_StudioGetTimes( int *framecount, double *current, double *old )
{
	;
}

static void R_StudioGetViewInfo( float *origin, float *upv, float *rightv, float *vpnv )
{
	;
}

static void R_StudioGetModelCounters( int **s, int **a )
{
	*s = &studiomodelcount;
	*a = &modelsdrawn;
}

static float ****R_StudioGetBoneTransform( void )
{
	return (float ****)bonetransform;
}

static float ****R_StudioGetLightTransform( void )
{
	return (float ****)lighttransform;
}

static float ***R_StudioGetRotationMatrix( void )
{
	return (float ***)rotationmatrix;
}

static void R_StudioSetupModel( int bodypart, void **ppbodypart, void **ppsubmodel )
{
	;
}

static int R_StudioCheckBBox( void )
{
	return 0;
}

static void R_StudioDynamicLight( cl_entity_t *ent, alight_t *plight )
{
	;
}

static void R_StudioEntityLight( alight_t *plight )
{
	;
}

static void R_StudioSetupLighting( alight_t *plighting )
{
	;
}

static void R_StudioDrawPoints( void )
{
	;
}

static void R_StudioDrawHulls( void )
{
	;
}

static void R_StudioDrawAbsBBox( void )
{
	;
}

static void R_StudioDrawBones( void )
{
	;
}

static void R_StudioSetupSkin( void *ptexturehdr, int index )
{
	;
}

static void R_StudioSetRemapColors( int top, int bottom )
{
	;
}

static model_t *R_StudioSetupPlayerModel( int index )
{
	return NULL;
}

static void R_StudioClientEvents( void )
{
	;
}

static int R_StudioGetForceFaceFlags( void )
{
	return 0;
}

static void R_StudioSetForceFaceFlags( int flags )
{
	;
}

static void R_StudioSetHeader( void *header )
{
	;
}

static void R_StudioSetRenderModel( model_t *model )
{
	;
}

static void R_StudioSetupRenderer( int rendermode )
{
	;
}

static void R_StudioRestoreRenderer( void )
{
	;
}

static void R_StudioSetChromeOrigin( void )
{
	;
}

static void GL_StudioDrawShadow( void )
{
	;
}

static void GL_StudioSetRenderMode( int mode )
{
	;
}

static void R_StudioSetRenderamt( int iRenderamt )
{
	;
}

static void R_StudioSetCullState( int iCull )
{
	;
}

static void R_StudioRenderShadow( int iSprite, float *p1, float *p2, float *p3, float *p4 )
{
	;
}

static int R_StudioDrawModel( int flags )
{
	return 0;
}

static int R_StudioDrawPlayer( int flags, entity_state_t *pplayer )
{
	return 0;
}

qboolean R_StudioFillAPI( engine_studio_api_t *api, r_studio_interface_t *pDefaultDraw )
{
	api->GetCurrentEntity        = R_StudioGetCurrentEntity;
	api->PlayerInfo              = R_StudioPlayerInfo;
	api->GetPlayerState          = R_StudioGetPlayerState;
	api->GetTimes                = R_StudioGetTimes;
	api->GetViewInfo             = R_StudioGetViewInfo;
	api->GetModelCounters        = R_StudioGetModelCounters;
	api->StudioGetBoneTransform  = R_StudioGetBoneTransform;
	api->StudioGetLightTransform = R_StudioGetLightTransform;
	api->StudioGetRotationMatrix = R_StudioGetRotationMatrix;
	api->StudioSetupModel        = R_StudioSetupModel;
	api->StudioCheckBBox         = R_StudioCheckBBox;
	api->StudioDynamicLight      = R_StudioDynamicLight;
	api->StudioEntityLight       = R_StudioEntityLight;
	api->StudioSetupLighting     = R_StudioSetupLighting;
	api->StudioDrawPoints        = R_StudioDrawPoints;
	api->StudioDrawHulls         = R_StudioDrawHulls;
	api->StudioDrawAbsBBox       = R_StudioDrawAbsBBox;
	api->StudioDrawBones         = R_StudioDrawBones;
	api->StudioSetupSkin         = R_StudioSetupSkin;
	api->StudioSetRemapColors    = R_StudioSetRemapColors;
	api->SetupPlayerModel        = R_StudioSetupPlayerModel;
	api->StudioClientEvents      = R_StudioClientEvents;
	api->GetForceFaceFlags       = R_StudioGetForceFaceFlags;
	api->SetForceFaceFlags       = R_StudioSetForceFaceFlags;
	api->StudioSetHeader         = R_StudioSetHeader;
	api->SetRenderModel          = R_StudioSetRenderModel;
	api->SetupRenderer           = R_StudioSetupRenderer;
	api->RestoreRenderer         = R_StudioRestoreRenderer;
	api->SetChromeOrigin         = R_StudioSetChromeOrigin;
	api->GL_StudioDrawShadow     = GL_StudioDrawShadow;
	api->GL_SetRenderMode        = GL_StudioSetRenderMode;
	api->StudioSetRenderamt      = R_StudioSetRenderamt;
	api->StudioSetCullState      = R_StudioSetCullState;
	api->StudioRenderShadow      = R_StudioRenderShadow;

	pDefaultDraw->version          = STUDIO_INTERFACE_VERSION;
	pDefaultDraw->StudioDrawModel  = R_StudioDrawModel;
	pDefaultDraw->StudioDrawPlayer = R_StudioDrawPlayer;

	return true;
}
