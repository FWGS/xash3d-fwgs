/*
TrueTypeFont.cpp - engine truetype font
Copyright (C) 2017 a1batross

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.
*/
extern "C" {
#include "common.h"
#include "filesystem.h"
#include "client.h"
}
#include "TrueTypeFont.h"
#include <math.h>
#include <new>

#if defined( XASH_ENGINE_FONT_STB )
#include "StbFont.h"
#elif defined( XASH_ENGINE_FONT_FREETYPE )
#include "FreeTypeFont.h"
#elif defined( _WIN32 )
#include "WinAPIFont.h"
#endif

// ============================================================
// CTrueTypeFont
// ============================================================

CTrueTypeFont::CTrueTypeFont()
	: m_iTall(), m_iWeight(), m_iFlags(),
	m_iHeight(), m_iMaxCharWidth(), m_iAscent(),
	m_iBlur(), m_fBrighten(),
	m_iEllipsisWide( 0 )
{
	m_szTextureName[0] = m_szName[0] = 0;
	memset( m_glyphPages, 0, sizeof( m_glyphPages ) );
	memset( m_abcPages, 0, sizeof( m_abcPages ) );
}

// top byte selects page, low byte selects slot
#define PAGE_IDX(ch) ((ch) >> 8)
#define SLOT_IDX(ch) ((ch) & 0xFF)

CTrueTypeFont::glyph_t *CTrueTypeFont::GetGlyph( int ch ) const
{
	if( ch < 0 || ch > 0xFFFF || !m_glyphPages[PAGE_IDX( ch )] )
		return NULL;
	glyph_t *g = &m_glyphPages[PAGE_IDX( ch )][SLOT_IDX( ch )];
	return g->valid ? g : NULL;
}

void CTrueTypeFont::PutGlyph( const CTrueTypeFont::glyph_t &g )
{
	if( g.ch < 0 || g.ch > 0xFFFF )
		return;
	if( !m_glyphPages[PAGE_IDX( g.ch )] )
		m_glyphPages[PAGE_IDX( g.ch )] = new glyph_t[256];
	glyph_t &slot = m_glyphPages[PAGE_IDX( g.ch )][SLOT_IDX( g.ch )];
	slot = g;
	slot.valid = true;
}

CTrueTypeFont::abc_t *CTrueTypeFont::GetABC( int ch ) const
{
	if( ch < 0 || ch > 0xFFFF || !m_abcPages[PAGE_IDX( ch )] )
		return NULL;
	abc_t *a = &m_abcPages[PAGE_IDX( ch )][SLOT_IDX( ch )];
	return a->valid ? a : NULL;
}

void CTrueTypeFont::PutABC( const CTrueTypeFont::abc_t &a )
{
	if( a.ch < 0 || a.ch > 0xFFFF )
		return;
	if( !m_abcPages[PAGE_IDX( a.ch )] )
		m_abcPages[PAGE_IDX( a.ch )] = new abc_t[256];
	abc_t &slot = m_abcPages[PAGE_IDX( a.ch )][SLOT_IDX( a.ch )];
	slot = a;
	slot.valid = true;
}


/*
=========================
CTrueTypeFont::GetTextureName

Mangle texture name, so using same font names with different attributes will not confuse engine or font renderer
=========================
+*/
void CTrueTypeFont::GetTextureName( char *dst, size_t len ) const
{
	char attribs[256];
	int i = 0;
	if( GetFlags() & TTF_ITALIC ) attribs[i++] = 'i'; // 1 parameter
	if( GetFlags() & TTF_UNDERLINE ) attribs[i++] = 'u'; // 1 parameter
	if( GetFlags( ) & TTF_NEAREST ) attribs[i++] = 'n'; // 1 parameter
	if( m_iBlur )
	{
		int chars = snprintf( attribs + i, sizeof( attribs ) - 1 - i, "g%i%.2f", m_iBlur, m_fBrighten );
		i += chars;
	}
	if( m_iOutlineSize )
	{
		int chars = snprintf( attribs + i, sizeof( attribs ) - 1 - i, "o%i", m_iOutlineSize );
		i += chars;
	}
	if( m_iScanlineOffset )
	{
		int chars = snprintf( attribs + i, sizeof( attribs ) - 1 - i, "s%i%.2f", m_iScanlineOffset, m_fScanlineScale );
		i += chars;
	}
	attribs[i] = 0;

	// faster loading: don't query filesystem, tell engine to skip everything and load only from buffer
	if( i == 0 )
	{
		snprintf( dst, len - 1, "#%s_%i_%i_%s_font.bmp", GetName(), GetTall(), GetWeight(), GetBackendName( ));
		dst[len - 1] = 0;
	}
	else
	{
		attribs[i] = 0;
		snprintf( dst, len - 1, "#%s_%i_%i_%s_%s_font.bmp", GetName(), GetTall(), GetWeight(), attribs, GetBackendName( ));
		dst[len - 1] = 0;
	}
}

void CTrueTypeFont::UploadGlyphsForRanges(charRange_t *range, int rangeSize)
{
	const int maxWidth = GetMaxCharWidth();
	const int height = GetHeight();
	const int tempSize = maxWidth * height * 4; // allocate temporary buffer for max possible glyph size
	const Point nullPt( 0, 0 );

	GetTextureName( m_szTextureName, sizeof( m_szTextureName ));

	if( ReadFromCache( m_szTextureName, range, rangeSize ))
	{
		int dotWideA, dotWideB, dotWideC;
		GetCharABCWidths( '.', dotWideA, dotWideB, dotWideC );
		m_iEllipsisWide = ( dotWideA + dotWideB + dotWideC ) * 3;

		return;
	}

	CBMP bmp( MAX_PAGE_SIZE, MAX_PAGE_SIZE );
	byte *rgbdata = bmp.GetTextureData();
	bmp_t *hdr = bmp.GetBitmapHdr();

	Size tempDrawSize( maxWidth, height );
	byte *temp = new byte[tempSize];

	// abscissa atlas optimization
	uint lines[MAX_ATLAS_ROWS];
	int numLines = 0;
	int line = 0;
	memset( lines, 0, sizeof( lines ) );

	// texture is reversed by Y coordinates
	int xstart = 0, ystart = hdr->height-1;
	for( int iRange = 0; iRange < rangeSize; iRange++ )
	{
		size_t size = range[iRange].Length();

		for( size_t i = 0; i < size; i++ )
		{
			int ch = range[iRange].Character( i );

			// clear temporary buffer
			memset( temp, 0, tempSize );

			// draw it to temp buffer
			Size drawSize;
			GetCharRGBA( ch, nullPt, tempDrawSize, temp, drawSize );

			// see if we need to go down or create a new page
			if( xstart + drawSize.w > (int)hdr->width )
			{
				// update or push
				if( line < numLines )
				{
					lines[line] = xstart;
					line++;
					// do we have next or don't have it yet?
					if( line < numLines )
						xstart = lines[line];
					else
						xstart = 0;
				}
				else
				{
					if( numLines < MAX_ATLAS_ROWS )
						lines[numLines++] = xstart;
					else
						Con_Printf( S_WARN "Font atlas exceeded MAX_ATLAS_ROWS (%d) for %s\n", MAX_ATLAS_ROWS, m_szName );
					line++;
					// obviously we don't have next
					xstart = 0;
				}
				ystart -= height + 1; // HACKHACK: Add more space between rows, this removes ugly 1 height pixel rubbish

				// No free space now
				if( ystart - height - 1 <= 0 )
				{
					if( hdr->height <= (int)hdr->width ) // prioritize height grow
					{
						int oldheight = hdr->height - ystart;
						bmp.Increase( hdr->width, hdr->height * 2 );
						hdr = bmp.GetBitmapHdr();
						ystart = hdr->height - oldheight - 1;
					}
					else
					{
						bmp.Increase( hdr->width * 2, hdr->height );
						hdr = bmp.GetBitmapHdr();
						line = 0;
						xstart = lines[line];
						ystart = hdr->height - 1;
					}

					// update pointers
					rgbdata = bmp.GetTextureData();
				}
			}

			// set rgbdata rect
			wrect_t rect;
			rect.top    = hdr->height - ystart;
			rect.bottom = hdr->height - ystart + height;
			rect.left   = xstart;
			rect.right  = xstart + drawSize.w;

			// copy glyph to rgbdata

			for( int y = 0; y < height - 1; y++ )
			{
				byte *dst = &rgbdata[(ystart - y) * hdr->width * 4];
				byte *src = &temp[y * maxWidth * 4];
				for( int x = 0; x < drawSize.w; x++ )
				{
					byte *xdst = &dst[ ( xstart + x ) * 4 ];
					byte *xsrc = &src[ x * 4 ];

					// copy 4 bytes: R, G, B and A
					memcpy( xdst, xsrc, 4 );
				}
			}

		// move xstart
		xstart += drawSize.w + 1;

			glyph_t glyph;
			glyph.ch = ch;
			glyph.rect = rect;
			glyph.texture = 0; // will be acquired later
			glyph.offX = m_iBlur + m_iOutlineSize;
			glyph.offY = m_iBlur + m_iOutlineSize;

			PutGlyph( glyph );
		}
	}

	SaveToCache( m_szTextureName, range, rangeSize, &bmp );

	int texFlags = ( m_iFlags & TTF_NEAREST ) ? TF_NEAREST : 0;
	int hImage = bmp.Upload( m_szTextureName, texFlags );

	delete[] temp;

	for( int i = 0; i < 256; i++ )
	{
		if( m_glyphPages[i] )
		{
			for( int j = 0; j < 256; j++ )
				if( m_glyphPages[i][j].valid )
					m_glyphPages[i][j].texture = hImage;
		}
	}

	int dotWideA, dotWideB, dotWideC;
	GetCharABCWidths( '.', dotWideA, dotWideB, dotWideC );
	m_iEllipsisWide = ( dotWideA + dotWideB + dotWideC ) * 3;
}


CTrueTypeFont::~CTrueTypeFont()
{
	if( m_szTextureName[0] != 0 )
	{
		int handle = ref.dllFuncs.GL_FindTexture( m_szTextureName );
		if( handle )
			ref.dllFuncs.GL_FreeTexture( handle );
	}
	for( int i = 0; i < 256; i++ )
	{
		delete[] m_glyphPages[i];
		delete[] m_abcPages[i];
	}
}

void CTrueTypeFont::GetCharABCWidths( int ch, int &a, int &b, int &c )
{
	abc_t *pabc = GetABC( ch );
	if( pabc )
	{
		a = pabc->a;
		b = pabc->b;
		c = pabc->c;
		return;
	}

	// not found in cache
	abc_t find;
	find.ch = ch;
	GetCharABCWidthsNoCache( ch, find.a, find.b, find.c );

	find.a -= m_iBlur;
	find.b += m_iBlur + m_iOutlineSize;

	a = find.a;
	b = find.b;
	c = find.c;

	PutABC( find );
}

void CTrueTypeFont::ApplyBlur(Size rgbaSz, byte *rgba)
{
	if( !m_iBlur )
		return;

	const int size = rgbaSz.w * rgbaSz.h * 4;
	byte *src = new byte[size];
	double sigma2;
	memcpy( src, rgba, size );

	sigma2 = 0.5 * m_iBlur;
	sigma2 *= sigma2;
	double *distribution = new double[m_iBlur * 2 + 1];
	for( int x = 0; x <= m_iBlur * 2; x++ )
	{
		int val = x - m_iBlur;

		distribution[x] = (1.0 / sqrt(2 * 3.14 * sigma2)) * pow(2.7, -1 * (val * val) / (2 * sigma2));

		// brightening factor
		distribution[x] *= m_fBrighten;
	}


	for( int y = 0; y < rgbaSz.h; y++ )
	{
		for( int x = 0; x < rgbaSz.w; x++ )
		{
			GetBlurValueForPixel( distribution, src, Point(x, y), rgbaSz, rgba );

			rgba += 4;
		}
	}

	delete[] distribution;
	delete[] src;
}

void CTrueTypeFont::GetBlurValueForPixel( double *distribution, const byte *src, Point srcPt, Size srcSz, byte *dest )
{
	double accum = 0.0f;

	// scan the positive x direction
	int maxX = Q_min( srcPt.x + m_iBlur, srcSz.w );
	int minX = Q_max( srcPt.x - m_iBlur, 0 );
	for( int x = minX; x < maxX; x++ )
	{
		int maxY = Q_min( srcPt.y + m_iBlur, srcSz.h );
		int minY = Q_max( srcPt.y - m_iBlur, 0);
		for (int y = minY; y < maxY; y++)
		{
			const byte *srcPos = src + ((x + (y * srcSz.w)) * 4);

			// muliply by the value matrix
			double weight = distribution[(x - srcPt.x) + m_iBlur];
			double weight2 = distribution[(y - srcPt.y) + m_iBlur];
			accum += ( srcPos[3] ) * (weight * weight2);
		}
	}

	// all the values are the same for fonts, just use the calculated alpha
	dest[0] = dest[1] = dest[2] = 255;
	dest[3] = Q_min( (int)(accum + 0.5), 255);
}

void CTrueTypeFont::ApplyOutline(Point pt, Size rgbaSz, byte *rgba)
{
	if( !m_iOutlineSize )
		return;

	uint *tmp = new uint[rgbaSz.w * rgbaSz.h]; // matrix where we accumulate alpha values
	memset( tmp, 0, sizeof( *tmp ) * rgbaSz.w * rgbaSz.h );

	for( int y = pt.y; y < rgbaSz.h; y++ )
	{
		for( int x = pt.x; x < rgbaSz.w; x++ )
		{
			byte *src = &rgba[(x + (y * rgbaSz.w)) * 4];

			for( int shadowX = -m_iOutlineSize; shadowX <= m_iOutlineSize; shadowX++ )
			{
				for( int shadowY = -m_iOutlineSize; shadowY <= m_iOutlineSize; shadowY++ )
				{
					int testX = shadowX + x, testY = shadowY + y;
					if( testX < 0 || testX >= rgbaSz.w || testY < 0 || testY >= rgbaSz.h )
						continue;

					uint *dst = &tmp[(testX + (testY * rgbaSz.w))];
					*dst += src[3];
				}
			}
		}
	}

	// find total amount of adjacent pixels
	int total = ( m_iOutlineSize * 2 + 1 ) * ( m_iOutlineSize * 2 + 1 );

	for( int y = pt.y; y < rgbaSz.h; y++ )
	{
		for( int x = pt.x; x < rgbaSz.w; x++ )
		{
			byte *src = &rgba[(x + (y * rgbaSz.w)) * 4];
			uint *dst = &tmp[(x + (y * rgbaSz.w))];

			if( *dst == 0 )
				continue;

			uint val = (uint)( ( (double)*dst / (double)total ) * ( m_iOutlineSize + 1 ) ); // make it darker

			// is this pixel painted by font renderer
			if( src[3] > 0 )
			{
				// blend white glyph over black outline
				int outA = Q_min( (int)src[3] + (int)val, 255 );
				byte rgb = (byte)Q_min( (int)src[3] * 255 / outA, 255 );
				src[0] = src[1] = src[2] = rgb;
				src[3] = (byte)outA;
			}
			else
			{
				src[0] = src[1] = src[2] = 0; // black outline
				src[3] = Q_min( val, 255 );
			}
		}
	}

	delete[] tmp;
}

void CTrueTypeFont::ApplyScanline(Size rgbaSz, byte *rgba)
{
	if( m_iScanlineOffset < 2 )
		return;

	for( int y = 0; y < rgbaSz.h; y++ )
	{
		if( y % m_iScanlineOffset == 0 )
			continue;

		byte *src = &rgba[(y * rgbaSz.w) * 4];
		for( int x = 0; x < rgbaSz.w; x++, src += 4 )
		{
			src[0] *= m_fScanlineScale;
			src[1] *= m_fScanlineScale;
			src[2] *= m_fScanlineScale;
		}
	}
}

void CTrueTypeFont::ApplyStrikeout(Size rgbaSz, byte *rgba)
{
	if( !(m_iFlags & TTF_STRIKEOUT) )
		return;

	const int y = rgbaSz.h * 0.5f;

	byte *src = &rgba[(y*rgbaSz.w) * 4];

	for( int x = 0; x < rgbaSz.w; x++, src += 4 )
	{
		src[0] = src[1] = src[2] = 127;
		src[3] = 255;
	}
}

int CTrueTypeFont::DrawCharacter(int ch, Point pt, int charH, const unsigned int color, bool forceAdditive)
{
	Size charSize;
	int a, b, c, width;
	float factor = ( charH > 0 && GetTall() > 0 ) ? (float)charH / (float)GetTall() : 1.0f;

	GetCharABCWidths( ch, a, b, c );
	width = a + b + c;

	// skip whitespace
	if( ch == ' ' )
		return ( charH > 0 ) ? (int)( width * factor + 0.5f ) : width;

	CTrueTypeFont::glyph_t *pglyph = GetGlyph( ch );

	if( pglyph )
	{
		CTrueTypeFont::glyph_t &glyph = *pglyph;

		int r, g, b, alpha;

		TTF_UnpackRGBA(r, g, b, alpha, color );

		if( charH > 0 )
		{
			charSize.w = (glyph.rect.right - glyph.rect.left) * factor + 0.5f;
			charSize.h = (glyph.rect.bottom - glyph.rect.top) * factor + 0.5f;
			pt.x += (int)( ( a - glyph.offX ) * factor );
			pt.y -= (int)( glyph.offY * factor );
		}
		else
		{
			charSize.w = glyph.rect.right - glyph.rect.left;
			charSize.h = glyph.rect.bottom - glyph.rect.top;
			pt.x += a - glyph.offX;
			pt.y -= glyph.offY;
		}

		int texW, texH;
		R_GetTextureParms( &texW, &texH, glyph.texture );
		if( texW > 0 && texH > 0 )
		{
			float s1 = (float)glyph.rect.left   / texW;
			float t1 = (float)glyph.rect.top    / texH;
			float s2 = (float)glyph.rect.right  / texW;
			float t2 = (float)glyph.rect.bottom / texH;

			if( forceAdditive )
				ref.dllFuncs.GL_SetRenderMode( kRenderTransAdd );
			ref.dllFuncs.Color4ub( r, g, b, alpha );
			ref.dllFuncs.R_DrawStretchPic( pt.x, pt.y, charSize.w, charSize.h, s1, t1, s2, t2, glyph.texture );
		}
	}

	return ( charH > 0 ) ? (int)( width * factor + 0.5f ) : width;
}

#define CACHED_FONT_IDENT \
	(('T'<<24)+('F'<<16)+('I'<<8)+'U') // little-endian "UIFT"

// Version 3. Ported to engine from mainui, force font regeneration
#define CACHED_FONT_VERSION 3

struct char_data_t
{
	uint32_t ch;
	int32_t a, b, c;
	uint32_t left, right, top, bottom;
	int32_t offX, offY;
};

struct cached_font_t
{
	uint32_t ident;
	uint32_t version;
	uint32_t charsCount;
};

bool CTrueTypeFont::ReadFromCache( const char *filename, charRange_t *range, size_t rangeSize )
{
	char path[512];
	fs_offset_t size;
	int i, j, charsCount = 0;
	byte *data;
	cached_font_t *hdr;
	char_data_t *ch;
	bmp_t *bmp;

	// skip special symbol used for engine
	Q_snprintf( path, sizeof( path ), ".fontcache/%s", filename[0] == '#' ? filename + 1 : filename );

	if( !g_fsapi.FileExists( path, false ))
		return false;

	data = g_fsapi.LoadFile( path, &size, false );

	if( !data )
	{
		Con_Printf( "Failed to load font cache file\n" );
		return false;
	}

	for( i = 0; i < rangeSize; i++ )
		charsCount += range[i].Length();

	hdr = reinterpret_cast<cached_font_t *>( data );

	if( size < sizeof( cached_font_t ) )
	{
		Con_Printf( "Font cache file is too short\n" );
		Mem_Free( data );
		g_fsapi.Delete( path );
		return false;
	}

	if( hdr->ident != CACHED_FONT_IDENT )
	{
		Con_Printf( "Wrong font cache file format\n" );
		Mem_Free( data );
		g_fsapi.Delete( path );
		return false;
	}

	if( hdr->version != CACHED_FONT_VERSION )
	{
		Con_Printf( "Wrong font cache file version. Expected %d, got %d\n", CACHED_FONT_VERSION, hdr->version );
		Mem_Free( data );
		g_fsapi.Delete( path );
		return false;
	}

	if( hdr->charsCount != charsCount )
	{
		Con_Printf( "Font cache file has different character set. Expected %d characters in set, got %d\n", charsCount, hdr->charsCount );
		Mem_Free( data );
		g_fsapi.Delete( path );
		return false;
	}

	if( size < sizeof( cached_font_t ) + hdr->charsCount * sizeof( char_data_t ))
	{
		Con_Printf( "Font cache file is too short (2nd check)\n" );
		Mem_Free( data );
		g_fsapi.Delete( path );
		return false;
	}

	bmp = reinterpret_cast<bmp_t *>(data + sizeof( cached_font_t ) + hdr->charsCount * sizeof( char_data_t ));

	if( bmp->id[0] != 'B' || bmp->id[1] != 'M' )
	{
		Con_Printf( "Font cache BMP file id check failed\n" );
		Mem_Free( data );
		g_fsapi.Delete( path );
		return false;
	}

	if( size != sizeof( cached_font_t ) + hdr->charsCount * sizeof( char_data_t ) + bmp->fileSize )
	{
		Con_Printf( "Font cache file is too short or too long (3rd check)\n" );
		Mem_Free( data );
		g_fsapi.Delete( path );
		return false;
	}

	uint bmpFileSize = bmp->fileSize;
	CBMP::SwapBmpHdrToLE( bmp );
	int texFlags = TF_FONT | ( ( m_iFlags & TTF_NEAREST ) ? TF_NEAREST : 0 );
	int hImage = ref.dllFuncs.GL_LoadTexture( filename, (const byte *)bmp, bmpFileSize, texFlags );

	if( !hImage )
	{
		Con_Printf( "Failed to load font cache BMP\n" );
		Mem_Free( data );
		g_fsapi.Delete( path );
		return false;
	}

	ch = reinterpret_cast<char_data_t *>(data + sizeof( cached_font_t ));

	for( i = 0; i < rangeSize; i++ )
	{
		charsCount = range[i].Length();

		for( j = 0; j < charsCount; j++ )
		{
			if( ch->ch != range[i].Character( j ))
			{
				Con_Printf( "Font cache file has different character set. Expected %d, got %d", range[i].Character( j ), ch->ch );
				Mem_Free( data );
				ref.dllFuncs.GL_FreeTexture( hImage );
				g_fsapi.Delete( path );
				return false;
			}

			glyph_t glyph( ch->ch );
			abc_t abc;

			glyph.rect.left = ch->left;
			glyph.rect.bottom = ch->bottom;
			glyph.rect.right = ch->right;
			glyph.rect.top = ch->top;
			glyph.texture = hImage;
			glyph.offX = ch->offX;
			glyph.offY = ch->offY;

			PutGlyph( glyph );

			abc.ch = ch->ch;
			abc.a = ch->a;
			abc.b = ch->b;
			abc.c = ch->c;

			PutABC( abc );

			ch++;
		}
	}

	Mem_Free( data );
	return true;
}

void CTrueTypeFont::SaveToCache( const char *filename, charRange_t *range, size_t rangeSize, CBMP *bmp )
{
	char path[512];
	int i, j;
	uint32_t charsCount = 0;
	byte *data, *buf_p;
	size_t size = 0, bmpSize = bmp->GetBitmapHdr()->fileSize;

	// skip special symbol used for engine
	if( filename[0] == '#' )
		filename++;

	for( i = 0; i < rangeSize; i++ )
		charsCount += range[i].Length();

	size = sizeof( cached_font_t ) +
			charsCount * sizeof( char_data_t ) +
			bmpSize;

	buf_p = data = new byte[size];

	((cached_font_t *)buf_p)->ident = CACHED_FONT_IDENT;
	((cached_font_t *)buf_p)->version = CACHED_FONT_VERSION;
	((cached_font_t *)buf_p)->charsCount = charsCount;

	buf_p += sizeof( cached_font_t );

	for( i = 0; i < rangeSize; i++ )
	{
		charsCount = range[i].Length();

		for( j = 0; j < charsCount; j++ )
		{
			char_data_t ch;


			ch.ch = range[i].Character( j );
			GetCharABCWidths( ch.ch, ch.a, ch.b, ch.c );

			glyph_t *pglyph = GetGlyph( ch.ch );

			if( pglyph )
			{
				ch.left = pglyph->rect.left;
				ch.right = pglyph->rect.right;
				ch.bottom = pglyph->rect.bottom;
				ch.top = pglyph->rect.top;
				ch.offX = pglyph->offX;
				ch.offY = pglyph->offY;
			}
			else
			{
				ch.left = ch.right = ch.bottom = ch.top = ch.offX = ch.offY = 0;
			}

			memcpy( buf_p, &ch, sizeof( ch ));
			buf_p += sizeof( ch );
		}
	}

	memcpy( buf_p, bmp->GetBitmapHdr(), bmpSize );

	if( buf_p + bmpSize - data != size )
		Host_Error( "%s: %i: buf_p + bmpSize - data != size", __FILE__, __LINE__ );

	Q_snprintf( path, sizeof( path ), ".fontcache/%s", filename );
	if( !COM_SaveFile( path, data, size ) )
		Con_Printf( S_WARN "Failed to write font cache to %s\n", path );

	delete[] data;
}

CTrueTypeFontManager *g_TTFontMgr;

// ============================================================
// CTrueTypeFontManager
// ============================================================

CTrueTypeFontManager::CTrueTypeFontManager( ) : m_nFonts( 0 ), m_nFontFiles( 0 )
{
#if defined( XASH_ENGINE_FONT_FREETYPE )
	CFreeTypeFont::InitLibrary();
#endif
}

CTrueTypeFontManager::~CTrueTypeFontManager()
{
	DeleteAllFonts();
#if defined( XASH_ENGINE_FONT_FREETYPE )
	CFreeTypeFont::DoneLibrary();
#endif

	for( int i = 0; i < m_nFontFiles; i++ )
		Mem_Free( m_FontFiles[i].data );
	m_nFontFiles = 0;
}

void CTrueTypeFontManager::DeleteAllFonts()
{
	for( int i = 0; i < m_nFonts; i++ )
	{
		delete m_Fonts[i];
	}
	m_nFonts = 0;
}

void CTrueTypeFontManager::DeleteFont( CTrueTypeFont *font )
{
	for( int i = 0; i < m_nFonts; i++ )
	{
		if( m_Fonts[i] == font )
		{
			delete font;
			m_Fonts[i] = m_Fonts[--m_nFonts];
			return;
		}
	}
}

CTrueTypeFont *CTrueTypeFontManager::CreateFont( const char *name, int tall, int weight, int flags, int blur, float brighten, int outlineSize, int scanlineOffset, float scanlineScale )
{
	if( m_nFonts >= MAX_LOADED_FONTS )
	{
		Con_Printf( "CTrueTypeFontManager::CreateFont: font limit reached (%d)\n", MAX_LOADED_FONTS );
		return NULL;
	}

#if defined( XASH_ENGINE_FONT_STB )
	CStbFont *font = new CStbFont();
#elif defined( XASH_ENGINE_FONT_FREETYPE )
	CFreeTypeFont *font = new CFreeTypeFont();
#elif defined( _WIN32 )
	CWinAPIFont *font = new CWinAPIFont();
#else
	return NULL;
#endif

	if( !font->Create( name, tall, weight, blur, brighten, outlineSize, scanlineOffset, scanlineScale, flags ))
	{
		delete font;
		return NULL;
	}

	m_Fonts[m_nFonts++] = font;
	return font;
}

void CTrueTypeFontManager::UploadTextureForFont( CTrueTypeFont *font )
{
	static const charRange_t ranges[] = {
		{ 0x0021, 0x007F, NULL, 0 },
		{ 0x00C0, 0x0180, NULL, 0 },
		{ 0x0400, 0x0460, NULL, 0 },
	};
	font->UploadGlyphsForRanges( (charRange_t *)ranges, ARRAYSIZE( ranges ));
}

bool CTrueTypeFontManager::FindFontDataFile( const char *name, int tall, int weight, int flags, char *dataFile, size_t dataFileChars )
{
	if( !Q_strcmp( name, "Trebuchet MS" ))
	{
		Q_strncpy( dataFile, "gfx/fonts/FiraSans-Regular.ttf", dataFileChars );
		return true;
	}
	else if( !Q_strcmp( name, "Tahoma" ))
	{
		Q_strncpy( dataFile, "gfx/fonts/tahoma.ttf", dataFileChars );
		return true;
	}

	return false;
}

byte *CTrueTypeFontManager::LoadFontDataFile( const char *vfspath, int *plen )
{
	// return cached copy if we already loaded this .ttf
	for( int i = 0; i < m_nFontFiles; i++ )
	{
		if( !Q_strcmp( m_FontFiles[i].path, vfspath ))
		{
			if( plen ) *plen = m_FontFiles[i].len;
			return m_FontFiles[i].data;
		}
	}

	fs_offset_t len = 0;
	byte *p = g_fsapi.LoadFile( vfspath, &len, false );
	if( !p ) return NULL;

	if( m_nFontFiles >= MAX_CACHED_FONT_FILES )
	{
		Con_Printf( S_WARN "CTrueTypeFontManager: font file cache full (%d), %s will not be cached\n", MAX_CACHED_FONT_FILES, vfspath );
		if( plen ) *plen = (int)len;
		return p;
	}

	fontfile_t ff;
	Q_strncpy( ff.path, vfspath, sizeof( ff.path ));
	ff.data = p;
	ff.len  = (int)len;
	m_FontFiles[m_nFontFiles++] = ff;

	if( plen ) *plen = (int)len;
	return p;
}

// ============================================================
// C-visible API
// ============================================================

extern "C"
{

void *TTF_CreateEx( const char *name, int tall, int weight, int flags, int blur, float brighten, int outlineSize, int scanlineOffset, float scanlineScale )
{
	if( !g_TTFontMgr )
		return NULL;

	CTrueTypeFont *font = g_TTFontMgr->CreateFont( name, tall, weight, flags, blur, brighten, outlineSize, scanlineOffset, scanlineScale );

	if( font )
	{
		g_TTFontMgr->UploadTextureForFont( font );
		Con_DPrintf( "Loaded truetype font: %s %ipx weight %i (%s)\n", name, tall, weight, font->GetBackendName() );
	}

	return (void *)font;
}

void *TTF_Create( const char *name, int tall, int weight, int flags, int outlineSize )
{
	return TTF_CreateEx( name, tall, weight, flags, 0, 1.0f, outlineSize, 0, 1.0f );
}

void TTF_Destroy( void *font )
{
	if( !g_TTFontMgr || !font )
		return;
	g_TTFontMgr->DeleteFont( (CTrueTypeFont *)font );
}

int TTF_DrawCharEx( void *font, int x, int y, int ch, int charH, int r, int g, int b, int a )
{
	if( !font ) return 0;
	Point pt( x, y );
	unsigned int color = TTF_PackRGBA( r, g, b, a );
	return ((CTrueTypeFont *)font)->DrawCharacter( ch, pt, charH, color );
}

int TTF_DrawChar( void *font, int x, int y, int ch, int r, int g, int b, int a )
{
	return TTF_DrawCharEx( font, x, y, ch, 0, r, g, b, a );
}

int TTF_GetHeight( void *font )
{
	if( !font ) return 0;
	return ((CTrueTypeFont *)font)->GetHeight();
}

int TTF_GetAscent( void *font )
{
	if( !font ) return 0;
	return ( (CTrueTypeFont *)font )->GetAscent( );
}

int TTF_GetMaxCharWidth( void *font )
{
	if( !font ) return 0;
	return ( (CTrueTypeFont *)font )->GetMaxCharWidth( );
}

int TTF_GetEllipsisWide( void *font )
{
	if( !font ) return 0;
	return ( (CTrueTypeFont *)font )->GetEllipsisWide( );
}

int TTF_GetCharWidth( void *font, int ch )
{
	if( !font ) return 0;
	int a, b, c;
	((CTrueTypeFont *)font)->GetCharABCWidths( ch, a, b, c );
	return a + b + c;
}

void TTF_GetCharABCWidths( void *font, int ch, int *a, int *b, int *c )
{
	if( !font || !a || !b || !c )
	{
		if( a ) *a = 0;
		if( b ) *b = 0;
		if( c ) *c = 0;
		return;
	}
	( (CTrueTypeFont *)font )->GetCharABCWidths( ch, *a, *b, *c );
}

int TTF_HasChar( void *font, int ch )
{
	if( !font ) return 0;
	return ( (CTrueTypeFont *)font )->HasChar( ch ) ? 1 : 0;
}

void TTF_SetRenderMode( int additive )
{
	ref.dllFuncs.GL_SetRenderMode( additive ? kRenderTransAdd : kRenderTransTexture );
}

void TTF_Init( void )
{
	g_TTFontMgr = new CTrueTypeFontManager();
}

void TTF_Shutdown( void )
{
	delete g_TTFontMgr;
	g_TTFontMgr = NULL;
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
	return g_TTFontMgr ? &g_ttf_funcs : NULL;
}

} // extern "C"
