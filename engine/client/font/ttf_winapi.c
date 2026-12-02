/*
ttf_winapi.c - Win32 GDI TrueType font backend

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

#if defined( _WIN32 ) && !defined( XASH_ENGINE_FONT_STB ) && !defined( XASH_ENGINE_FONT_FREETYPE )

struct ttf_backend_s
{
	HFONT    hFont;
	HDC      hDC;
	qboolean found;
};

static int CALLBACK TTF_WinAPI_EnumProc( const LOGFONTA *lpelfe, const TEXTMETRICA *lpntme, DWORD fontType, LPARAM lParam )
{
	ttf_backend_t *be = (ttf_backend_t *)lParam;
	(void)lpelfe;
	(void)lpntme;
	(void)fontType;

	be->found = true;
	return 0;
}

void TTF_Backend_Init( void )
{
}

void TTF_Backend_Shutdown( void )
{
}

qboolean TTF_Backend_Create( ttfont_t *f, const char *name )
{
	ttf_backend_t *be = (ttf_backend_t *)Mem_Calloc( g_ttf_mempool, sizeof( ttf_backend_t ) );
	LOGFONTA       lf = { 0 };
	TEXTMETRICW    tm = { 0 };

	f->backend = be;
	f->tall += 6; // match GDI height adjustment

	be->hDC = CreateCompatibleDC( NULL );
	if( !be->hDC )
		return false;

	lf.lfCharSet = DEFAULT_CHARSET;
	Q_strncpy( lf.lfFaceName, f->name, sizeof( lf.lfFaceName ) );
	EnumFontFamiliesExA( be->hDC, &lf, TTF_WinAPI_EnumProc, (LPARAM)be, 0 );
	if( !be->found )
	{
		Con_Printf( "Couldn't create windows font %s: no font found\n", name );
		return false;
	}

	be->hFont = CreateFontA( f->tall, 0, 0, 0, f->weight, 0, 0, 0,
		DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
		( f->flags & TTF_MONO ) ? NONANTIALIASED_QUALITY : PROOF_QUALITY,
		DEFAULT_PITCH | FF_DONTCARE, lf.lfFaceName );

	if( !be->hFont )
	{
		Con_Printf( "Couldn't create windows font %s: CreateFont failed\n", name );
		return false;
	}

	SetMapMode( be->hDC, MM_TEXT );
	SelectObject( be->hDC, be->hFont );

	if( !GetTextMetricsW( be->hDC, &tm ) )
	{
		Con_Printf( "Couldn't create windows font %s: GetTextMetrics failed\n", name );
		return false;
	}

	f->height       = tm.tmHeight + 2 * f->outlineSize;
	f->maxCharWidth = tm.tmMaxCharWidth;
	f->ascent       = tm.tmAscent;

	return true;
}

void TTF_Backend_Destroy( ttfont_t *f )
{
	ttf_backend_t *be = f->backend;

	if( !be )
		return;
	if( be->hDC )
		DeleteDC( be->hDC );
	if( be->hFont )
		DeleteObject( be->hFont );

	Mem_Free( be );
	f->backend = NULL;
}

qboolean TTF_Backend_GetCharRGBA( ttfont_t *f, int ch, int w, int h, byte *rgba, int *drawW )
{
	ttf_backend_t    *be     = f->backend;
	UINT              format = ( f->flags & TTF_MONO ) ? GGO_BITMAP : GGO_GRAY8_BITMAP;
	static const MAT2 mat2   = { { 0, 1 }, { 0, 0 }, { 0, 0 }, { 0, 1 } };
	GLYPHMETRICS      gm;
	DWORD             bytesNeeded, i;
	byte             *lpbuf;
	int               a, b, c, stride, xstart = 0;

	TTF_GetCharABC( f, ch, &a, &b, &c );
	SelectObject( be->hDC, be->hFont );
	bytesNeeded = GetGlyphOutlineW( be->hDC, (UINT)ch, format, &gm, 0, NULL, &mat2 );
	if( bytesNeeded == GDI_ERROR || bytesNeeded == 0 )
		return false;

	lpbuf = (byte *)Mem_Malloc( g_ttf_mempool, bytesNeeded );
	if( GetGlyphOutlineW( be->hDC, (UINT)ch, format, &gm, bytesNeeded, lpbuf, &mat2 ) == GDI_ERROR )
	{
		Mem_Free( lpbuf );
		return false;
	}

	stride = ( format == GGO_BITMAP )
		? ( ( ( (int)gm.gmBlackBoxX + 31 ) >> 5 ) << 2 )
		: ( ( (int)gm.gmBlackBoxX + 3 ) & ~3 );

	if( format == GGO_GRAY8_BITMAP )
	{
		for( i = 0; i < bytesNeeded; i++ )
		{
			if( lpbuf[i] )
				lpbuf[i] = (byte)Q_min( ( (int)lpbuf[i] * 255 + 32 ) / 64, 255 );
		}
	}

	if( (int)gm.gmBlackBoxX >= b + 2 )
		xstart = ( (int)gm.gmBlackBoxX - b ) / 2;

	TTF_BlitBitmap( f, lpbuf, stride, (int)gm.gmBlackBoxX, (int)gm.gmBlackBoxY,
		-xstart, f->ascent - gm.gmptGlyphOrigin.y,
		w, h, ( format == GGO_BITMAP ) ? TTF_BM_MONO : TTF_BM_GRAY, rgba, drawW );

	Mem_Free( lpbuf );
	return true;
}

void TTF_Backend_GetCharABC( ttfont_t *f, int ch, int *a, int *b, int *c )
{
	ttf_backend_t *be = f->backend;
	ABC            abc;

	// not in the cache, get from windows (this call is a little slow)
	SelectObject( be->hDC, be->hFont );
	if( GetCharABCWidthsW( be->hDC, (UINT)ch, (UINT)ch, &abc ) || GetCharABCWidthsA( be->hDC, (UINT)ch, (UINT)ch, &abc ) )
	{
		*a = abc.abcA;
		*b = (int)abc.abcB;
		*c = abc.abcC;
	}
	else
	{
		// failed to get width, just use the max width
		*a = 0;
		*b = f->maxCharWidth;
		*c = 0;
	}
}

qboolean TTF_Backend_HasChar( const ttfont_t *f, int ch )
{
	const ttf_backend_t *be = f->backend;
	wchar_t              wch;
	WORD                 gi = 0xFFFF;

	if( ch < 0 || ch > 0xFFFF || !be || !be->hDC || !be->hFont )
		return false;

	SelectObject( be->hDC, be->hFont );
	wch = (wchar_t)ch;
	if( GetGlyphIndicesW( be->hDC, &wch, 1, &gi, GGI_MARK_NONEXISTING_GLYPHS ) == GDI_ERROR )
		return true;

	return gi != 0xFFFF;
}

const char *TTF_Backend_Name( void )
{
	return "win32";
}

#endif // _WIN32 && !XASH_ENGINE_FONT_STB && !XASH_ENGINE_FONT_FREETYPE
