/*
ttf_stb.c - stb_truetype font backend

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.
*/
#include "ttf.h"

#if defined( XASH_ENGINE_FONT_STB )

#include <math.h>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#define STBTT_malloc( x, u ) ( (void)( u ), Mem_Malloc( g_ttf_mempool, ( x ) ) )
#define STBTT_free( x, u )   ( (void)( u ), Mem_Free( x ) )

#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif

#include "stb_truetype.h"

#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif

struct ttf_backend_s
{
	byte          *fontData;
	qboolean       fontDataCached;
	stbtt_fontinfo fontInfo;
	double         scale;
};

void TTF_Backend_Init( void )
{
}

void TTF_Backend_Shutdown( void )
{
}

qboolean TTF_Backend_Create( ttfont_t *f, const char *name )
{
	ttf_backend_t *be = (ttf_backend_t *)Mem_Calloc( g_ttf_mempool, sizeof( ttf_backend_t ) );
	int            x0, y0, x1, y1, ascent;

	f->backend   = be;
	be->fontData = TTF_LoadFontData( name, NULL, &be->fontDataCached );
	if( !be->fontData )
	{
		Con_Printf( "Unable to load font %s\n", name );
		return false;
	}

	if( !stbtt_InitFont( &be->fontInfo, be->fontData, 0 ) )
	{
		Con_Printf( "Unable to create font %s\n", name );
		return false;
	}

	// HACKHACK: for some reason size scales between ft2 and stbtt are different
	be->scale = stbtt_ScaleForPixelHeightPrecision( &be->fontInfo, f->tall + 4 );

	stbtt_GetFontVMetrics( &be->fontInfo, &ascent, NULL, NULL );
	f->ascent = (int)round( ascent * be->scale );

	stbtt_GetFontBoundingBox( &be->fontInfo, &x0, &y0, &x1, &y1 );
	f->height       = (int)round( ( y1 - y0 ) * be->scale ); // maybe wrong!
	f->maxCharWidth = (int)round( ( x1 - x0 ) * be->scale ); // maybe wrong!

	return true;
}

void TTF_Backend_Destroy( ttfont_t *f )
{
	ttf_backend_t *be = f->backend;

	if( !be )
		return;
	if( be->fontData && !be->fontDataCached )
		Mem_Free( be->fontData );
	Mem_Free( be );
	f->backend = NULL;
}

qboolean TTF_Backend_GetCharRGBA( ttfont_t *f, int ch, int w, int h, byte *rgba, int *drawW )
{
	ttf_backend_t *be     = f->backend;
	int            bmTop  = 0, bmLeft = 0, bmRows = 0, bmWidth = 0;
	byte          *bitmap;

	bitmap = stbtt_GetCodepointBitmap( &be->fontInfo, (float)be->scale, (float)be->scale, ch, &bmWidth, &bmRows, &bmLeft, &bmTop );

	TTF_BlitBitmap( f, bitmap, bmWidth, bmWidth, bmRows, bmLeft, f->ascent + bmTop, w, h, TTF_BM_GRAY, rgba, drawW );

	if( bitmap )
		stbtt_FreeBitmap( bitmap, be->fontInfo.userdata );

	return true;
}

void TTF_Backend_GetCharABC( ttfont_t *f, int ch, int *a, int *b, int *c )
{
	ttf_backend_t *be      = f->backend;
	int            glyphId = stbtt_FindGlyphIndex( &be->fontInfo, ch );
	int            x0 = 0, x1 = 0, width, horiBearingX, horiAdvance;

	stbtt_GetGlyphBox( &be->fontInfo, glyphId, &x0, NULL, &x1, NULL );
	stbtt_GetCodepointHMetrics( &be->fontInfo, ch, &horiAdvance, &horiBearingX );
	width = x1 - x0;

	*a = (int)round( horiBearingX * be->scale );
	*b = (int)round( width * be->scale );
	*c = (int)round( ( horiAdvance - horiBearingX - width ) * be->scale );
}

qboolean TTF_Backend_HasChar( const ttfont_t *f, int ch )
{
	return f->backend ? ( stbtt_FindGlyphIndex( &f->backend->fontInfo, ch ) != 0 ) : false;
}

const char *TTF_Backend_Name( void )
{
	return "stb";
}

#endif // XASH_ENGINE_FONT_STB
