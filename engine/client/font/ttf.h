/*
ttf.h - engine truetype font internal header

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.
*/
#ifndef FONT_TTF_H
#define FONT_TTF_H

#include "common.h"
#include "client.h"
#include "menu_int.h"

#define ATLAS_INIT_SIZE       256
#define MAX_ATLAS_ROWS        1024
#define MAX_LOADED_FONTS      64
#define MAX_CACHED_FONT_FILES 32

typedef struct ttf_glyph_s
{
	wrect_t  rect;
	int      a, b, c;
	qboolean hasGlyph;
	qboolean hasABC;
} ttf_glyph_t;

typedef enum ttf_bitmap_mode_e
{
	TTF_BM_GRAY = 0,
	TTF_BM_MONO,
} ttf_bitmap_mode_t;

typedef struct ttf_backend_s ttf_backend_t;

typedef struct ttfont_s
{
	char name[128];
	int  hTexture;
	int  texW;
	int  texH;
	int  tall;
	int  weight;
	int  flags;
	int  height;
	int  maxCharWidth;
	int  ascent;
	int  ellipsisWide;
	int  blur;
	float brighten;
	int  outlineSize;
	int  scanlineOffset;
	float scanlineScale;
	int  refcount;

	ttf_glyph_t   *glyphPages[256];
	ttf_backend_t *backend;
} ttfont_t;

extern poolhandle_t g_ttf_mempool;

void  TTF_GetCharABC( ttfont_t *f, int ch, int *a, int *b, int *c );
byte *TTF_LoadFontData( const char *name, int *plen, qboolean *cached );
void  TTF_BlitBitmap( const ttfont_t *f, const byte *buf, int pitch, int bmWidth, int bmRows, int pushLeft, int pushDown, int w, int h, ttf_bitmap_mode_t mode, byte *rgba, int *drawW );

void        TTF_Backend_Init( void );
void        TTF_Backend_Shutdown( void );
qboolean    TTF_Backend_Create( ttfont_t *f, const char *name );
void        TTF_Backend_Destroy( ttfont_t *f );
qboolean    TTF_Backend_GetCharRGBA( ttfont_t *f, int ch, int w, int h, byte *rgba, int *drawW );
void        TTF_Backend_GetCharABC( ttfont_t *f, int ch, int *a, int *b, int *c );
qboolean    TTF_Backend_HasChar( const ttfont_t *f, int ch );
const char *TTF_Backend_Name( void );

#endif // FONT_TTF_H
