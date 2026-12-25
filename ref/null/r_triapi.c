/*
r_triapi.c -- null renderer TriAPI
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

void R_FillTriAPI( triangleapi_t *api )
{
	api->TexCoord2f    = TexCoord2f;
	api->Fog           = Fog;
	api->ScreenToWorld = ScreenToWorld;
	api->GetMatrix     = GetMatrix;
	api->FogParams     = FogParams;
}
