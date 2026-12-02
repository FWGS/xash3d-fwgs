/*
ttf_freetype.c - FreeType2 TrueType font backend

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

#if defined( XASH_ENGINE_FONT_FREETYPE )

#include <ft2build.h>
#include FT_FREETYPE_H

/* round a 26.6 pixel coordinate to the nearest larger integer */
#define PIXEL( x ) ( ( ( ( x ) + 63 ) & -64 ) >> 6 )

struct ttf_backend_s
{
	FT_Face  face;
	byte    *fontData;
	qboolean fontDataCached;
};

static FT_Library g_ft_lib;

void TTF_Backend_Init( void )
{
	FT_Init_FreeType( &g_ft_lib );
}

void TTF_Backend_Shutdown( void )
{
	if( g_ft_lib )
	{
		FT_Done_FreeType( g_ft_lib );
		g_ft_lib = NULL;
	}
}

qboolean TTF_Backend_Create( ttfont_t *f, const char *name )
{
	ttf_backend_t *be = (ttf_backend_t *)Mem_Calloc( g_ttf_mempool, sizeof( ttf_backend_t ) );
	int            fontLen = 0;

	f->backend = be;

	if( !g_ft_lib )
	{
		Con_Printf( "FreeType library is not initialized\n" );
		return false;
	}

	be->fontData = TTF_LoadFontData( name, &fontLen, &be->fontDataCached );
	if( !be->fontData )
	{
		Con_Printf( "Unable to load font %s\n", name );
		return false;
	}

	if( FT_New_Memory_Face( g_ft_lib, be->fontData, fontLen, 0, &be->face ) )
	{
		Con_Printf( "Unable to create font %s\n", name );
		return false;
	}

	FT_Set_Pixel_Sizes( be->face, 0, (FT_UInt)f->tall );
	f->ascent       = PIXEL( be->face->size->metrics.ascender );
	f->height       = PIXEL( be->face->size->metrics.ascender - be->face->size->metrics.descender );
	f->maxCharWidth = PIXEL( be->face->size->metrics.max_advance );

	return true;
}

void TTF_Backend_Destroy( ttfont_t *f )
{
	ttf_backend_t *be = f->backend;

	if( !be )
		return;
	if( be->face )
		FT_Done_Face( be->face );
	if( be->fontData && !be->fontDataCached )
		Mem_Free( be->fontData );
	Mem_Free( be );
	f->backend = NULL;
}

qboolean TTF_Backend_GetCharRGBA( ttfont_t *f, int ch, int w, int h, byte *rgba, int *drawW )
{
	ttf_backend_t    *be  = f->backend;
	FT_UInt           idx = FT_Get_Char_Index( be->face, (FT_ULong)ch );
	FT_Error          err;
	FT_GlyphSlot      slot;
	int               bitmapPitch;
	ttf_bitmap_mode_t mode;

	FT_Int32          loadFlags = FT_LOAD_RENDER | ( ( f->flags & TTF_MONO ) ? FT_LOAD_TARGET_MONO : FT_LOAD_TARGET_LIGHT );

	if( ( err = FT_Load_Glyph( be->face, idx, loadFlags ) ) != 0 )
	{
		Con_Printf( "Error in FT_Load_Glyph: %x\n", err );
		return false;
	}

	slot        = be->face->glyph;
	bitmapPitch = slot->bitmap.pitch < 0 ? -slot->bitmap.pitch : slot->bitmap.pitch;

	if( slot->bitmap.pixel_mode == FT_PIXEL_MODE_MONO )
		mode = TTF_BM_MONO;
	else if( slot->bitmap.pixel_mode == FT_PIXEL_MODE_GRAY )
		mode = TTF_BM_GRAY;
	else
		return false;

	TTF_BlitBitmap( f, slot->bitmap.buffer, bitmapPitch,
		(int)slot->bitmap.width, (int)slot->bitmap.rows,
		slot->bitmap_left, f->ascent - slot->bitmap_top,
		w, h, mode, rgba, drawW );
	return true;
}

void TTF_Backend_GetCharABC( ttfont_t *f, int ch, int *a, int *b, int *c )
{
	ttf_backend_t *be = f->backend;

	if( FT_Load_Char( be->face, (FT_ULong)ch, FT_LOAD_DEFAULT ) )
	{
		*a = 0;
		*b = PIXEL( be->face->bbox.xMax );
		*c = 0;
	}
	else
	{
		*a = PIXEL( be->face->glyph->metrics.horiBearingX );
		*b = PIXEL( be->face->glyph->metrics.width );
		*c = PIXEL( be->face->glyph->metrics.horiAdvance -
			be->face->glyph->metrics.horiBearingX -
			be->face->glyph->metrics.width );
	}
}

qboolean TTF_Backend_HasChar( const ttfont_t *f, int ch )
{
	return ( f->backend && f->backend->face ) ? ( FT_Get_Char_Index( f->backend->face, (FT_ULong)ch ) != 0 ) : false;
}

const char *TTF_Backend_Name( void )
{
	return "ft2";
}

#endif // XASH_ENGINE_FONT_FREETYPE
