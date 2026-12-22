/*
test_refapi.c -- check that renderers never give NULL function pointers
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

#include <stdio.h>
#include <stddef.h>
#include <string.h>
#include "port.h"
#include "build.h"
#include "xash3d_types.h"
#include "const.h"
#include "cvardef.h"
#include "crtlib.h"
#include "ref_api.h"
#include "triangleapi.h"
#include "render_api.h"
#include "r_studioint.h"

#if XASH_POSIX
#include <dlfcn.h>
#define LoadLibrary( x ) dlopen( x, RTLD_NOW )
#define GetProcAddress( x, y ) dlsym( x, y )
#define FreeLibrary( x ) dlclose( x )
typedef void *HMODULE;
#elif XASH_WIN32
#include <windows.h>
#endif

STATIC_ASSERT( REF_API_VERSION == 20, "ref_interface_t changed, review this test" );

typedef void (*pfn_t)( void );

typedef struct apifield_s
{
	size_t offset;
	const char *name;
} apifield_t;

#define API_FIELD( type, field ) { offsetof( type, field ), #field }

// only fields filled by the renderer, as the rest is filled by the engine
static const apifield_t triapi_fields[] =
{
	API_FIELD( triangleapi_t, TexCoord2f ),
	API_FIELD( triangleapi_t, Fog ),
	API_FIELD( triangleapi_t, ScreenToWorld ),
	API_FIELD( triangleapi_t, GetMatrix ),
	API_FIELD( triangleapi_t, FogParams ),
};

static const apifield_t renderapi_fields[] =
{
	API_FIELD( render_api_t, GetExtraParmsForTexture ),
	API_FIELD( render_api_t, GetFrameTime ),
	API_FIELD( render_api_t, R_SetCurrentEntity ),
	API_FIELD( render_api_t, R_SetCurrentModel ),
	API_FIELD( render_api_t, GL_CreateTexture ),
	API_FIELD( render_api_t, GL_LoadTextureArray ),
	API_FIELD( render_api_t, GL_CreateTextureArray ),
	API_FIELD( render_api_t, DrawSingleDecal ),
	API_FIELD( render_api_t, R_DecalSetupVerts ),
	API_FIELD( render_api_t, R_EntityRemoveDecals ),
	API_FIELD( render_api_t, GL_SelectTexture ),
	API_FIELD( render_api_t, GL_LoadTextureMatrix ),
	API_FIELD( render_api_t, GL_TexMatrixIdentity ),
	API_FIELD( render_api_t, GL_CleanUpTextureUnits ),
	API_FIELD( render_api_t, GL_TexGen ),
	API_FIELD( render_api_t, GL_TextureTarget ),
	API_FIELD( render_api_t, GL_TexCoordArrayMode ),
	API_FIELD( render_api_t, GL_UpdateTexSize ),
	API_FIELD( render_api_t, GL_DrawParticles ),
	API_FIELD( render_api_t, LightVec ),
	API_FIELD( render_api_t, StudioGetTexture ),
	API_FIELD( render_api_t, GL_GetProcAddress ),
};

static const apifield_t studioapi_fields[] =
{
	API_FIELD( engine_studio_api_t, GetCurrentEntity ),
	API_FIELD( engine_studio_api_t, PlayerInfo ),
	API_FIELD( engine_studio_api_t, GetPlayerState ),
	API_FIELD( engine_studio_api_t, GetTimes ),
	API_FIELD( engine_studio_api_t, GetViewInfo ),
	API_FIELD( engine_studio_api_t, GetModelCounters ),
	API_FIELD( engine_studio_api_t, StudioGetBoneTransform ),
	API_FIELD( engine_studio_api_t, StudioGetLightTransform ),
	API_FIELD( engine_studio_api_t, StudioGetRotationMatrix ),
	API_FIELD( engine_studio_api_t, StudioSetupModel ),
	API_FIELD( engine_studio_api_t, StudioCheckBBox ),
	API_FIELD( engine_studio_api_t, StudioDynamicLight ),
	API_FIELD( engine_studio_api_t, StudioEntityLight ),
	API_FIELD( engine_studio_api_t, StudioSetupLighting ),
	API_FIELD( engine_studio_api_t, StudioDrawPoints ),
	API_FIELD( engine_studio_api_t, StudioDrawHulls ),
	API_FIELD( engine_studio_api_t, StudioDrawAbsBBox ),
	API_FIELD( engine_studio_api_t, StudioDrawBones ),
	API_FIELD( engine_studio_api_t, StudioSetupSkin ),
	API_FIELD( engine_studio_api_t, StudioSetRemapColors ),
	API_FIELD( engine_studio_api_t, SetupPlayerModel ),
	API_FIELD( engine_studio_api_t, StudioClientEvents ),
	API_FIELD( engine_studio_api_t, GetForceFaceFlags ),
	API_FIELD( engine_studio_api_t, SetForceFaceFlags ),
	API_FIELD( engine_studio_api_t, StudioSetHeader ),
	API_FIELD( engine_studio_api_t, SetRenderModel ),
	API_FIELD( engine_studio_api_t, SetupRenderer ),
	API_FIELD( engine_studio_api_t, RestoreRenderer ),
	API_FIELD( engine_studio_api_t, SetChromeOrigin ),
	API_FIELD( engine_studio_api_t, GL_StudioDrawShadow ),
	API_FIELD( engine_studio_api_t, GL_SetRenderMode ),
	API_FIELD( engine_studio_api_t, StudioSetRenderamt ),
	API_FIELD( engine_studio_api_t, StudioSetCullState ),
	API_FIELD( engine_studio_api_t, StudioRenderShadow ),
};

static const apifield_t studiodraw_fields[] =
{
	API_FIELD( r_studio_interface_t, StudioDrawModel ),
	API_FIELD( r_studio_interface_t, StudioDrawPlayer ),
};

static const char *renderers[] = { XASH_REF_SHORT_NAMES NULL };

static cvar_t dummy_cvar;

static intptr_t EngineGetParm( int parm, int arg )
{
	return 0;
}

static cvar_t *GetCvarPointer( const char *name )
{
	return &dummy_cvar;
}

static void Cvar_RegisterVariable( convar_t *var )
{
	;
}

static pfn_t ReadPointer( const void *api, size_t offset )
{
	pfn_t pfn;

	memcpy( &pfn, (const byte *)api + offset, sizeof( pfn ));

	return pfn;
}

static int Test_RefInterface( const char *refname, const ref_interface_t *funcs )
{
	for( size_t i = 0; i < sizeof( *funcs ) / sizeof( pfn_t ); i++ )
	{
		if( !ReadPointer( funcs, i * sizeof( pfn_t )))
		{
			printf( "%s: ref_interface_t pointer #%d is NULL\n", refname, (int)i );
			return 1;
		}
	}

	return 0;
}

static int Test_Fields( const char *refname, const char *apiname, const void *api, const apifield_t *fields, size_t numfields )
{
	for( size_t i = 0; i < numfields; i++ )
	{
		if( !ReadPointer( api, fields[i].offset ))
		{
			printf( "%s: %s::%s is NULL\n", refname, apiname, fields[i].name );
			return i + 1;
		}
	}

	return 0;
}

static int Test_TriAPI( const char *refname, const ref_interface_t *funcs )
{
	triangleapi_t api = { 0 };

	funcs->R_FillTriAPI( &api );

	return Test_Fields( refname, "triangleapi_t", &api, triapi_fields, ARRAYSIZE( triapi_fields ));
}

static int Test_RenderAPI( const char *refname, const ref_interface_t *funcs )
{
	render_api_t api = { 0 };

	funcs->R_FillRenderAPI( &api );

	return Test_Fields( refname, "render_api_t", &api, renderapi_fields, ARRAYSIZE( renderapi_fields ));
}

static int Test_StudioAPI( const char *refname, const ref_interface_t *funcs )
{
	engine_studio_api_t api = { 0 };
	r_studio_interface_t draw = { 0 };

	if( !funcs->R_StudioFillAPI( &api, &draw ))
	{
		printf( "%s: R_StudioFillAPI failed\n", refname );
		return 1;
	}

	int ret = Test_Fields( refname, "engine_studio_api_t", &api, studioapi_fields, ARRAYSIZE( studioapi_fields ));

	if( ret > 0 )
		return ret + 1;

	ret = Test_Fields( refname, "r_studio_interface_t", &draw, studiodraw_fields, ARRAYSIZE( studiodraw_fields ));

	if( ret > 0 )
		return ret + 1 + ARRAYSIZE( studioapi_fields );

	return 0;
}

static int Test_Renderer( const char *refname )
{
	static ref_api_t engfuncs;
	static ref_globals_t globals;
	ref_interface_t funcs = { 0 };
	string libname;

	Q_snprintf( libname, sizeof( libname ), OS_LIB_PREFIX "ref_%s." OS_LIB_EXT, refname );

	HMODULE hInstance = LoadLibrary( libname );

	if( !hInstance )
	{
		printf( "%s: can't load %s\n", refname, libname );
		return 1;
	}

	REFAPI GetRefAPI = (REFAPI)GetProcAddress( hInstance, GET_REF_API );

	if( !GetRefAPI )
	{
		printf( "%s: can't find " GET_REF_API "\n", refname );
		return 2;
	}

	engfuncs.EngineGetParm = EngineGetParm;
	engfuncs.pfnGetCvarPointer = GetCvarPointer;
	engfuncs.Cvar_RegisterVariable = Cvar_RegisterVariable;

	int version = GetRefAPI( REF_API_VERSION, &funcs, &engfuncs, &globals );

	if( version != REF_API_VERSION )
	{
		printf( "%s: " GET_REF_API " returned version %d, expected %d\n", refname, version, REF_API_VERSION );
		return 3;
	}

	int ret = Test_RefInterface( refname, &funcs );

	if( ret > 0 )
		return ret + 16;

	ret = Test_TriAPI( refname, &funcs );

	if( ret > 0 )
		return ret + 32;

	ret = Test_RenderAPI( refname, &funcs );

	if( ret > 0 )
		return ret + 48;

	ret = Test_StudioAPI( refname, &funcs );

	if( ret > 0 )
		return ret + 80;

	FreeLibrary( hInstance );

	return 0;
}

int main( void )
{
	for( size_t i = 0; renderers[i]; i++ )
	{
		int ret = Test_Renderer( renderers[i] );

		if( ret > 0 )
			return ret;
	}

	return 0;
}
