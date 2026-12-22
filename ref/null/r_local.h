/*
r_local.h -- null renderer shared declarations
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

#ifndef R_LOCAL_H
#define R_LOCAL_H

#include "xash3d_types.h"
#include "const.h"
#include "xash3d_mathlib.h"
#include "ref_api.h"
#include "crtlib.h"

typedef struct nulltex_s
{
	int  width;
	int  height;
	char name[256];
} nulltex_t;

extern ref_api_t gEngfuncs;

//
// r_context.c
//
int R_AllocNullTexture( const char *name, int width, int height );
nulltex_t *R_TextureForID( unsigned int texnum );
int GL_CreateTexture( const char *name, int width, int height, const void *buffer, texFlags_t flags );

//
// r_renderapi.c
//
void R_FillRenderAPI( render_api_t *api );

//
// r_studio.c
//
qboolean R_StudioFillAPI( struct engine_studio_api_s *api, struct r_studio_interface_s *pDefaultDraw );

//
// r_triapi.c
//
void R_FillTriAPI( triangleapi_t *api );

#endif // R_LOCAL_H
