/*
ttf_main.c - engine truetype font manager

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
#include "filesystem.h"
#include "utflib.h"
#include <math.h>

#define PAGE_IDX( ch ) ( ( ch ) >> 8 )
#define SLOT_IDX( ch ) ( ( ch ) & 0xFF )

typedef struct ttf_range_s
{
	int chMin;
	int chMax;
} ttf_range_t;

typedef struct ttf_fontfile_s
{
	char  path[256];
	byte *data;
	int   len;
} ttf_fontfile_t;

typedef struct ttf_mgr_s
{
	ttfont_t      *fonts[MAX_LOADED_FONTS];
	int            numFonts;
	ttf_fontfile_t fontFiles[MAX_CACHED_FONT_FILES];
	int            numFontFiles;
	qboolean       initialized;
} ttf_mgr_t;

poolhandle_t     g_ttf_mempool;
static ttf_mgr_t g_ttf_mgr;
static byte      g_gamma_lut[256];
static qboolean  g_gamma_init;

static void TTF_InitGammaLUT( void )
{
	int i;

	if( g_gamma_init )
		return;
	g_gamma_lut[0] = 0;
	for( i = 1; i < 256; i++ )
		g_gamma_lut[i] = (byte)( powf( i / 255.0f, 1.0f / 2.2f ) * 255.0f + 0.5f );
	g_gamma_init = true;
}

void TTF_BlitBitmap( const ttfont_t *f, const byte *buf, int pitch, int bmWidth, int bmRows, int pushLeft, int pushDown, int w, int h, ttf_bitmap_mode_t mode, byte *rgba, int *drawW )
{
	int efx    = f->blur + f->outlineSize;
	int ystart = pushDown < 0 ? -pushDown : 0;
	int xstart = pushLeft < 0 ? -pushLeft : 0;
	int yend   = bmRows;
	int xend   = bmWidth;
	int i, j;

	if( pushDown + yend > h )
		yend = h - pushDown;
	if( efx + ( xend - xstart ) > w )
		xend = xstart + w - efx;

	if( buf && xstart < xend && ystart < yend )
	{
		const byte *src = &buf[ystart * pitch];
		byte       *dst = rgba + 4 * w * ( ystart + pushDown );

		for( j = ystart; j < yend; j++, dst += 4 * w, src += pitch )
		{
			byte *xdst = dst + 4 * efx;
			for( i = xstart; i < xend; i++, xdst += 4 )
			{
				if( mode == TTF_BM_MONO )
				{
					byte val = ( src[i >> 3] & ( 0x80 >> ( i & 7 ) ) ) ? 0xFF : 0x00;
					xdst[0] = xdst[1] = xdst[2] = xdst[3] = val;
				}
				else if( f->flags & TTF_MONO )
				{
					byte val = ( src[i] >= 128 ) ? 0xFF : 0x00;
					xdst[0] = xdst[1] = xdst[2] = xdst[3] = val;
				}
				else if( src[i] > 0 )
				{
					xdst[0] = xdst[1] = xdst[2] = 0xFF;
					xdst[3] = g_gamma_lut[src[i]];
				}
			}
		}
	}

	*drawW = Q_min( w, Q_max( 0, xend - xstart ) + efx * 2 );
}

static ttf_glyph_t *TTF_GetSlot( ttfont_t *f, int ch, qboolean alloc )
{
	if( ch < 0 || ch > 0xFFFF )
		return NULL;
	if( !f->glyphPages[PAGE_IDX( ch )] )
	{
		if( !alloc )
			return NULL;
		f->glyphPages[PAGE_IDX( ch )] = (ttf_glyph_t *)Mem_Calloc( g_ttf_mempool, sizeof( ttf_glyph_t ) * 256 );
	}
	return &f->glyphPages[PAGE_IDX( ch )][SLOT_IDX( ch )];
}

void TTF_GetCharABC( ttfont_t *f, int ch, int *a, int *b, int *c )
{
	ttf_glyph_t *slot = TTF_GetSlot( f, ch, true );
	int          ca, cb, cc;

	if( slot && slot->hasABC )
	{
		*a = slot->a;
		*b = slot->b;
		*c = slot->c;
		return;
	}

	TTF_Backend_GetCharABC( f, ch, &ca, &cb, &cc );
	ca -= f->blur;
	cb += f->blur + f->outlineSize;

	if( slot )
	{
		slot->a      = ca;
		slot->b      = cb;
		slot->c      = cc;
		slot->hasABC = true;
	}

	*a = ca;
	*b = cb;
	*c = cc;
}

static void TTF_ApplyBlur( const ttfont_t *f, int w, int h, byte *rgba )
{
	int     x, y, sx, sy;
	double  sigma2;
	double *dist, *tmp;

	if( f->blur <= 0 )
		return;

	tmp    = (double *)Mem_Malloc( g_ttf_mempool, sizeof( double ) * w * h );
	sigma2 = 0.5 * f->blur;
	sigma2 *= sigma2;
	dist   = (double *)Mem_Malloc( g_ttf_mempool, sizeof( double ) * ( f->blur * 2 + 1 ) );
	for( x = 0; x <= f->blur * 2; x++ )
	{
		int val = x - f->blur;
		// apply brighten in each 1D pass so separable result matches 2D brighten^2
		dist[x] = ( 1.0 / sqrt( 2.0 * M_PI * sigma2 ) ) * exp( -0.5 * ( val * val ) / sigma2 ) * f->brighten;
	}

	// separable horizontal pass
	for( y = 0; y < h; y++ )
	{
		for( x = 0; x < w; x++ )
		{
			int    minX  = Q_max( x - f->blur, 0 );
			int    maxX  = Q_min( x + f->blur + 1, w );
			double accum = 0.0;

			for( sx = minX; sx < maxX; sx++ )
				accum += rgba[( sx + y * w ) * 4 + 3] * dist[sx - x + f->blur];

			tmp[x + y * w] = accum;
		}
	}

	// separable vertical pass
	for( y = 0; y < h; y++ )
	{
		int minY = Q_max( y - f->blur, 0 );
		int maxY = Q_min( y + f->blur + 1, h );

		for( x = 0; x < w; x++, rgba += 4 )
		{
			double accum = 0.0;

			for( sy = minY; sy < maxY; sy++ )
				accum += tmp[x + sy * w] * dist[sy - y + f->blur];

			rgba[0] = rgba[1] = rgba[2] = 255;
			rgba[3] = (byte)Q_min( (int)( accum + 0.5 ), 255 );
		}
	}

	Mem_Free( dist );
	Mem_Free( tmp );
}

static void TTF_ApplyOutline( const ttfont_t *f, int w, int h, byte *rgba )
{
	uint *tmp;
	int   total, x, y, ox, oy;

	if( !f->outlineSize )
		return;

	tmp = (uint *)Mem_Calloc( g_ttf_mempool, sizeof( uint ) * w * h );

	for( y = 0; y < h; y++ )
	{
		for( x = 0; x < w; x++ )
		{
			byte a = rgba[( x + y * w ) * 4 + 3];
			if( !a )
				continue;

			for( ox = -f->outlineSize; ox <= f->outlineSize; ox++ )
			{
				for( oy = -f->outlineSize; oy <= f->outlineSize; oy++ )
				{
					int tx = x + ox, ty = y + oy;
					if( tx >= 0 && tx < w && ty >= 0 && ty < h )
						tmp[tx + ty * w] += a;
				}
			}
		}
	}

	total = ( f->outlineSize * 2 + 1 ) * ( f->outlineSize * 2 + 1 );

	for( y = 0; y < h; y++ )
	{
		for( x = 0; x < w; x++ )
		{
			byte *dst = &rgba[( x + y * w ) * 4];
			uint  acc = tmp[x + y * w];
			uint  val;

			if( !acc )
				continue;

			if( f->flags & TTF_MONO )
			{
				if( !dst[3] )
				{
					dst[0] = dst[1] = dst[2] = 0;
					dst[3] = 255;
				}
				continue;
			}

			val = (uint)( ( (double)acc / (double)total ) * ( f->outlineSize + 1 ) );
			if( dst[3] > 0 )
			{
				// unpremultiply glyph color over black outline so alpha blend stays crisp
				int  outA = Q_min( (int)dst[3] + (int)val, 255 );
				byte rgb  = (byte)Q_min( (int)dst[3] * 255 / outA, 255 );
				dst[0] = dst[1] = dst[2] = rgb;
				dst[3] = (byte)outA;
			}
			else
			{
				dst[0] = dst[1] = dst[2] = 0;
				dst[3] = (byte)Q_min( val, 255 );
			}
		}
	}

	Mem_Free( tmp );
}

static void TTF_ApplyScanline( const ttfont_t *f, int w, int h, byte *rgba )
{
	int x, y;

	if( f->scanlineOffset < 2 )
		return;

	for( y = 0; y < h; y++ )
	{
		byte *src;
		if( y % f->scanlineOffset == 0 )
			continue;

		src = &rgba[( y * w ) * 4];
		for( x = 0; x < w; x++, src += 4 )
		{
			src[0] = (byte)( src[0] * f->scanlineScale );
			src[1] = (byte)( src[1] * f->scanlineScale );
			src[2] = (byte)( src[2] * f->scanlineScale );
		}
	}
}

static void TTF_ApplyStrikeout( const ttfont_t *f, int w, int drawW, int h, byte *rgba )
{
	int   y, x, cols;
	byte *src;

	if( !( f->flags & TTF_STRIKEOUT ))
		return;

	y    = (int)( h * 0.5f );
	cols = Q_min( drawW, w );
	src  = &rgba[( y * w ) * 4];

	for( x = 0; x < cols; x++, src += 4 )
	{
		src[0] = src[1] = src[2] = 127;
		src[3] = 255;
	}
}

static byte *TTF_GrowAtlas( byte *atlas, int *curW, int *curH, int newW, int newH )
{
	byte *next = (byte *)Mem_Calloc( g_ttf_mempool, (size_t)newW * newH * 4 );
	int   y;

	for( y = 0; y < *curH; y++ )
		memcpy( &next[(size_t)y * newW * 4], &atlas[(size_t)y * ( *curW ) * 4], (size_t)( *curW ) * 4 );

	Mem_Free( atlas );
	*curW = newW;
	*curH = newH;
	return next;
}

static void TTF_UploadGlyphsForRanges( ttfont_t *f, const ttf_range_t *range, size_t rangeSize )
{
	const int efx      = f->blur + f->outlineSize;
	const int maxWidth = f->maxCharWidth + efx * 2;
	const int height   = f->height + efx;
	const int tempSize = maxWidth * height * 4;
	char      texName[256];
	byte     *atlas, *temp;
	int       atlasW = ATLAS_INIT_SIZE, atlasH = ATLAS_INIT_SIZE;
	uint      lines[MAX_ATLAS_ROWS];
	int       numLines = 0, line = 0;
	int       xstart = 0, ystart = 0, ch;
	size_t    iRange;
	int       texFlags, dotA, dotB, dotC;

	if( maxWidth <= 0 || height <= 0 )
		return;

	while( atlasW < maxWidth )
		atlasW *= 2;
	while( atlasH < height + 1 )
		atlasH *= 2;

	atlas = (byte *)Mem_Calloc( g_ttf_mempool, (size_t)atlasW * atlasH * 4 );
	temp  = (byte *)Mem_Malloc( g_ttf_mempool, tempSize );
	memset( lines, 0, sizeof( lines ) );

	// extra pass packs CP1251 0x80..0xBF symbols and extended Cyrillic
	for( iRange = 0; iRange <= rangeSize; iRange++ )
	{
		int chMin = ( iRange < rangeSize ) ? range[iRange].chMin : 0x80;
		int chMax = ( iRange < rangeSize ) ? range[iRange].chMax : 0xC0;
		int idx;

		for( idx = chMin; idx < chMax; idx++ )
		{
			int          drawW = 0, y;
			ttf_glyph_t *slot;

			ch = ( iRange < rangeSize ) ? idx : (int)Q_CP1251ToUnicode( (uint32_t)idx );
			if( ch < 0x20 || ch == 0x7F ) // skip control codes
				continue;

			slot = TTF_GetSlot( f, ch, true );
			if( !slot || slot->hasGlyph )
				continue;

			memset( temp, 0, tempSize );
			if( TTF_Backend_GetCharRGBA( f, ch, maxWidth, height, temp, &drawW ) )
			{
				TTF_ApplyBlur( f, maxWidth, height, temp );
				TTF_ApplyOutline( f, maxWidth, height, temp );
				TTF_ApplyScanline( f, maxWidth, height, temp );
				TTF_ApplyStrikeout( f, maxWidth, drawW, height, temp );
			}

			if( xstart + drawW > atlasW )
			{
				if( line < numLines )
				{
					lines[line++] = (uint)xstart;
					xstart        = ( line < numLines ) ? (int)lines[line] : 0;
				}
				else
				{
					if( numLines < MAX_ATLAS_ROWS )
						lines[numLines++] = (uint)xstart;
					else
						Con_Printf( S_WARN "Font atlas exceeded MAX_ATLAS_ROWS (%d) for %s\n", MAX_ATLAS_ROWS, f->name );
					line++;
					xstart = 0;
				}
				ystart += height + 1;

				if( ystart + height + 1 > atlasH )
				{
					if( atlasH <= atlasW )
						atlas = TTF_GrowAtlas( atlas, &atlasW, &atlasH, atlasW, atlasH * 2 );
					else
					{
						atlas  = TTF_GrowAtlas( atlas, &atlasW, &atlasH, atlasW * 2, atlasH );
						line   = 0;
						xstart = (int)lines[0];
						ystart = 0;
					}
				}
			}

			for( y = 0; y < height; y++ )
			{
				if( drawW > 0 )
					memcpy( &atlas[( ( ystart + y ) * atlasW + xstart ) * 4], &temp[y * maxWidth * 4], (size_t)drawW * 4 );
			}

			slot->rect.top    = ystart;
			slot->rect.bottom = ystart + height;
			slot->rect.left   = xstart;
			slot->rect.right  = xstart + drawW;
			slot->hasGlyph    = true;

			xstart += drawW + 1;
		}
	}

	Q_snprintf( texName, sizeof( texName ), "#%s_%i_%i_%x_%i_%i_%.2f_%i_%.2f_%s",
		f->name, f->tall, f->weight, f->flags & ( TTF_ITALIC | TTF_UNDERLINE | TTF_STRIKEOUT | TTF_NEAREST | TTF_MONO ),
		f->outlineSize, f->blur, f->brighten, f->scanlineOffset, f->scanlineScale, TTF_Backend_Name() );

	texFlags    = TF_FONT | TF_HAS_ALPHA | ( ( f->flags & TTF_NEAREST ) ? TF_NEAREST : 0 );
	f->hTexture = ref.dllFuncs.GL_CreateTexture( texName, atlasW, atlasH, atlas, texFlags );
	if( f->hTexture )
		R_GetTextureParms( &f->texW, &f->texH, f->hTexture );

	Mem_Free( temp );
	Mem_Free( atlas );

	TTF_GetCharABC( f, '.', &dotA, &dotB, &dotC );
	f->ellipsisWide = ( dotA + dotB + dotC ) * 3;
}

static void TTF_FreeFont( ttfont_t *f )
{
	int      i;
	qboolean texShared = false;

	if( !f )
		return;

	TTF_Backend_Destroy( f );

	if( f->hTexture )
	{
		for( i = 0; i < g_ttf_mgr.numFonts; i++ )
		{
			if( g_ttf_mgr.fonts[i] && g_ttf_mgr.fonts[i] != f && g_ttf_mgr.fonts[i]->hTexture == f->hTexture )
			{
				texShared = true;
				break;
			}
		}
		if( !texShared )
			ref.dllFuncs.GL_FreeTexture( f->hTexture );
	}

	for( i = 0; i < 256; i++ )
	{
		if( f->glyphPages[i] )
			Mem_Free( f->glyphPages[i] );
	}

	Mem_Free( f );
}

byte *TTF_LoadFontData( const char *name, int *plen, qboolean *cached )
{
	const char *vfspath = name;
	int         i;
	fs_offset_t len = 0;
	byte       *p;

	if( COM_StringEmptyOrNULL( name ) )
		return NULL;

	if( !Q_strcmp( name, "Trebuchet MS" ) )
		vfspath = "gfx/fonts/FiraSans-Regular.ttf";
	else if( !Q_strcmp( name, "Tahoma" ) )
		vfspath = "gfx/fonts/tahoma.ttf";
	else if( !g_fsapi.FileExists( name, false ) )
		return NULL;

	for( i = 0; i < g_ttf_mgr.numFontFiles; i++ )
	{
		if( !Q_strcmp( g_ttf_mgr.fontFiles[i].path, vfspath ) )
		{
			if( plen )
				*plen = g_ttf_mgr.fontFiles[i].len;
			if( cached )
				*cached = true;
			return g_ttf_mgr.fontFiles[i].data;
		}
	}

	p = g_fsapi.LoadFile( vfspath, &len, false );
	if( !p )
		return NULL;

	if( g_ttf_mgr.numFontFiles >= MAX_CACHED_FONT_FILES )
	{
		Con_Printf( S_WARN "TTF: font file cache full (%d), %s will not be cached\n", MAX_CACHED_FONT_FILES, vfspath );
		if( plen )
			*plen = (int)len;
		if( cached )
			*cached = false;
		return p;
	}

	Q_strncpy( g_ttf_mgr.fontFiles[g_ttf_mgr.numFontFiles].path, vfspath, sizeof( g_ttf_mgr.fontFiles[0].path ) );
	g_ttf_mgr.fontFiles[g_ttf_mgr.numFontFiles].data = p;
	g_ttf_mgr.fontFiles[g_ttf_mgr.numFontFiles].len  = (int)len;
	g_ttf_mgr.numFontFiles++;

	if( plen )
		*plen = (int)len;
	if( cached )
		*cached = true;
	return p;
}

static void *TTF_CreateEx( const char *name, int tall, int weight, int flags, int blur, float brighten, int outlineSize, int scanlineOffset, float scanlineScale )
{
	static const ttf_range_t ranges[] = {
		{ 0x0021, 0x007F },
		{ 0x00C0, 0x0180 },
		{ 0x0400, 0x0460 },
	};
	ttfont_t *f;
	int i;

	if( !g_ttf_mgr.initialized || COM_StringEmptyOrNULL( name ) )
		return NULL;

	for( i = 0; i < g_ttf_mgr.numFonts; i++ )
	{
		f = g_ttf_mgr.fonts[i];
		if( f
			&& !Q_stricmp( f->name, name )
			&& f->tall == tall
			&& f->weight == weight
			&& f->flags == flags
			&& f->blur == blur
			&& f->brighten == brighten
			&& f->outlineSize == outlineSize
			&& f->scanlineOffset == scanlineOffset
			&& f->scanlineScale == scanlineScale )
		{
			// reuse identical font atlas across engine and UI callers
			f->refcount++;
			return f;
		}
	}

	if( g_ttf_mgr.numFonts >= MAX_LOADED_FONTS )
	{
		Con_Printf( "TTF_Create: font limit reached (%d)\n", MAX_LOADED_FONTS );
		return NULL;
	}

	f = (ttfont_t *)Mem_Calloc( g_ttf_mempool, sizeof( ttfont_t ) );
	Q_strncpy( f->name, name, sizeof( f->name ) );
	f->tall           = tall;
	f->weight         = weight;
	f->flags          = flags;
	f->blur           = blur;
	f->brighten       = brighten;
	f->outlineSize    = outlineSize;
	f->scanlineOffset = scanlineOffset;
	f->scanlineScale  = scanlineScale;
	f->refcount       = 1;

	if( !TTF_Backend_Create( f, name ) )
	{
		TTF_FreeFont( f );
		return NULL;
	}

	g_ttf_mgr.fonts[g_ttf_mgr.numFonts++] = f;
	TTF_UploadGlyphsForRanges( f, ranges, ARRAYSIZE( ranges ) );
	Con_DPrintf( "Loaded truetype font: %s %ipx weight %i (%s)\n", name, tall, weight, TTF_Backend_Name() );

	return f;
}

void *TTF_Create( const char *name, int tall, int weight, int flags, int outlineSize )
{
	return TTF_CreateEx( name, tall, weight, flags, 0, 1.0f, outlineSize, 0, 1.0f );
}

void TTF_Destroy( void *font )
{
	int i;

	if( !g_ttf_mgr.initialized || !font )
		return;

	for( i = 0; i < g_ttf_mgr.numFonts; i++ )
	{
		if( g_ttf_mgr.fonts[i] == (ttfont_t *)font )
		{
			ttfont_t *f = g_ttf_mgr.fonts[i];
			if( --f->refcount > 0 )
				return;
			g_ttf_mgr.fonts[i] = g_ttf_mgr.fonts[--g_ttf_mgr.numFonts];
			TTF_FreeFont( f );
			return;
		}
	}
}

static int TTF_DrawCharScaledInternal( ttfont_t *f, int x, int y, int ch, float factor, int r, int g, int b, int a, const scissor_state_t *scissor, qboolean applyColor )
{
	int          ca, cb, cc, width;
	ttf_glyph_t *slot;

	if( !f )
		return 0;

	TTF_GetCharABC( f, ch, &ca, &cb, &cc );
	width = ca + cb + cc;

	if( ch == ' ' )
		return ( factor == 1.0f ) ? width : (int)( width * factor + 0.5f );

	slot = TTF_GetSlot( f, ch, false );
	if( slot && slot->hasGlyph && f->hTexture && f->texW > 0 && f->texH > 0 )
	{
		float s1 = (float)slot->rect.left / f->texW;
		float t1 = (float)slot->rect.top / f->texH;
		float s2 = (float)slot->rect.right / f->texW;
		float t2 = (float)slot->rect.bottom / f->texH;
		float fx, fy = (float)y, fw, fh;

		if( factor != 1.0f )
		{
			fw = (int)( ( slot->rect.right - slot->rect.left ) * factor + 0.5f );
			fh = (int)( ( slot->rect.bottom - slot->rect.top ) * factor + 0.5f );
			fx = (float)( x + (int)floorf( ca * factor + 0.5f ) );
		}
		else
		{
			fw = (float)( slot->rect.right - slot->rect.left );
			fh = (float)( slot->rect.bottom - slot->rect.top );
			fx = (float)( x + ca );
		}

		if( fw > 0 && fh > 0 && ( !scissor || CL_Scissor( scissor, &fx, &fy, &fw, &fh, &s1, &t1, &s2, &t2 )))
		{
			if( applyColor )
				ref.dllFuncs.Color4ub( (byte)r, (byte)g, (byte)b, (byte)a );
			ref.dllFuncs.R_DrawStretchPic( fx, fy, fw, fh, s1, t1, s2, t2, f->hTexture );
			if( applyColor )
				ref.dllFuncs.Color4ub( 255, 255, 255, 255 );
		}
	}

	return ( factor == 1.0f ) ? width : (int)( width * factor + 0.5f );
}

int TTF_DrawCharScissored( void *font, int x, int y, int ch, int charH, int r, int g, int b, int a, const scissor_state_t *scissor )
{
	ttfont_t *f = (ttfont_t *)font;
	float     factor;

	if( !f )
		return 0;

	factor = ( charH > 0 && f->tall > 0 ) ? (float)charH / (float)f->tall : 1.0f;
	return TTF_DrawCharScaledInternal( f, x, y, ch, factor, r, g, b, a, scissor, true );
}

int TTF_DrawCharScaled( void *font, int x, int y, int ch, float scale, int r, int g, int b, int a )
{
	return TTF_DrawCharScaledInternal( (ttfont_t *)font, x, y, ch, scale > 0.0f ? scale : 1.0f, r, g, b, a, NULL, true );
}

int TTF_DrawCharScaledNoColor( void *font, int x, int y, int ch, float scale )
{
	return TTF_DrawCharScaledInternal( (ttfont_t *)font, x, y, ch, scale > 0.0f ? scale : 1.0f, 255, 255, 255, 255, NULL, false );
}

int TTF_DrawCharEx( void *font, int x, int y, int ch, int charH, int r, int g, int b, int a )
{
	return TTF_DrawCharScissored( font, x, y, ch, charH, r, g, b, a, NULL );
}

int TTF_DrawChar( void *font, int x, int y, int ch, int r, int g, int b, int a )
{
	return TTF_DrawCharScaledInternal( (ttfont_t *)font, x, y, ch, 1.0f, r, g, b, a, NULL, true );
}

int TTF_GetHeight( void *font )
{
	const ttfont_t *f = (const ttfont_t *)font;
	return f ? ( f->height + f->blur + f->outlineSize ) : 0;
}

static int TTF_GetAscent( void *font )
{
	return font ? ( (const ttfont_t *)font )->ascent : 0;
}

static int TTF_GetMaxCharWidth( void *font )
{
	return font ? ( (const ttfont_t *)font )->maxCharWidth : 0;
}

static int TTF_GetEllipsisWide( void *font )
{
	return font ? ( (const ttfont_t *)font )->ellipsisWide : 0;
}

int TTF_GetCharWidth( void *font, int ch )
{
	int a, b, c;

	if( !font )
		return 0;
	TTF_GetCharABC( (ttfont_t *)font, ch, &a, &b, &c );
	return a + b + c;
}

static void TTF_GetCharABCWidths( void *font, int ch, int *a, int *b, int *c )
{
	if( !font || !a || !b || !c )
	{
		if( a ) *a = 0;
		if( b ) *b = 0;
		if( c ) *c = 0;
		return;
	}
	TTF_GetCharABC( (ttfont_t *)font, ch, a, b, c );
}

static int TTF_HasChar( void *font, int ch )
{
	return font ? ( TTF_Backend_HasChar( (const ttfont_t *)font, ch ) ? 1 : 0 ) : 0;
}

static void TTF_SetRenderMode( int additive )
{
	ref.dllFuncs.GL_SetRenderMode( additive ? kRenderTransAdd : kRenderTransTexture );
}

void TTF_Init( void )
{
	memset( &g_ttf_mgr, 0, sizeof( g_ttf_mgr ) );
	g_ttf_mempool = Mem_AllocPool( "TrueTypeFont Pool" );
	TTF_InitGammaLUT();
	TTF_Backend_Init();
	g_ttf_mgr.initialized = true;
}

void TTF_Shutdown( void )
{
	int i;

	if( !g_ttf_mgr.initialized )
		return;

	for( i = 0; i < g_ttf_mgr.numFonts; i++ )
	{
		ttfont_t *f = g_ttf_mgr.fonts[i];
		g_ttf_mgr.fonts[i] = NULL;
		TTF_FreeFont( f );
	}
	g_ttf_mgr.numFonts = 0;

	TTF_Backend_Shutdown();

	for( i = 0; i < g_ttf_mgr.numFontFiles; i++ )
		Mem_Free( g_ttf_mgr.fontFiles[i].data );
	g_ttf_mgr.numFontFiles = 0;

	if( g_ttf_mempool )
		Mem_FreePool( &g_ttf_mempool );
	g_ttf_mgr.initialized = false;
}

static ttf_funcs_t g_ttf_funcs =
{
	sizeof( ttf_funcs_t ),
	TTF_CreateEx,
	TTF_Destroy,
	TTF_DrawCharEx,
	TTF_GetHeight,
	TTF_GetAscent,
	TTF_GetMaxCharWidth,
	TTF_GetEllipsisWide,
	TTF_GetCharWidth,
	TTF_GetCharABCWidths,
	TTF_HasChar,
	TTF_SetRenderMode,
};

ttf_funcs_t *TTF_GetFuncs( void )
{
	return g_ttf_mgr.initialized ? &g_ttf_funcs : NULL;
}
