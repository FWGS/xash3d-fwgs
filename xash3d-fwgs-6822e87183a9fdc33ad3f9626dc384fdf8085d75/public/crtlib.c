/*
crtlib.c - internal stdlib
Copyright (C) 2011 Uncle Mike
Copyright (c) QuakeSpasm contributors

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.
*/
#include <math.h>
#include <stdarg.h>
#include <time.h>
#include <stdio.h>
#include "port.h"
#include "xash3d_types.h"
#include "xash3d_mathlib.h"
#include "crtlib.h"

char *GAME_EXPORT Q_memfgets( byte *data, int data_len, int *data_offset, char *dst, int dst_size )
{
	// sanity check
	if( !data || !data_offset || !dst || *data_offset >= data_len )
		return NULL;

	const char *start = (const char *)data + *data_offset;
	int remaining = data_len - *data_offset;

	// do not assume the data is null terminated, as we have data_len anyway :)
	const char *end = memchr( start, '\n', remaining );

	if( end )
		remaining = end - start + 1;

	// include null terminator
	Q_strncpy( dst, start, Q_min( remaining + 1, dst_size ));

	*data_offset += remaining;

	return dst;
}

void Q_strnlwr( const char *in, char *out, size_t size_out )
{
	if( !Q_strncpy( out, in, size_out ))
		return;

	for( size_t i = 0; out[i]; i++ )
		out[i] = Q_tolower( out[i] );
}

int Q_atoi_hex( int sign, const char *str )
{
	int val = 0;

	if( str[0] == '0' && ( str[1] == 'x' || str[1] == 'X' ))
		str += 2;

	while( 1 )
	{
		int c = *str++;
		if( c >= '0' && c <= '9' ) val = ( val << 4 ) + c - '0';
		else if( c >= 'a' && c <= 'f' ) val = ( val << 4 ) + c - 'a' + 10;
		else if( c >= 'A' && c <= 'F' ) val = ( val << 4 ) + c - 'A' + 10;
		else return val * sign;
	}
}

static int Q_atoi_character( int sign, const char *str )
{
	return sign * str[1];
}

static const char *Q_atoi_strip_whitespace( const char *str )
{
	while( str && *str == ' ' )
		str++;

	return str;
}

int Q_atoi( const char *str )
{
	if( COM_StringEmptyOrNULL( str ))
		return 0;

	str = Q_atoi_strip_whitespace( str );

	if( COM_StringEmptyOrNULL( str ))
		return 0;

	int sign;
	if( *str == '-' )
	{
		sign = -1;
		str++;
	}
	else sign = 1;

	// check for hex
	if( str[0] == '0' && ( str[1] == 'x' || str[1] == 'X' ))
		return Q_atoi_hex( sign, str );

	// check for character
	if( str[0] == '\'' )
		return Q_atoi_character( sign, str );

	// assume decimal
	int val = 0;
	while( 1 )
	{
		int c = *str++;
		if( c < '0' || c > '9' )
			return val * sign;
		val = val * 10 + c - '0';
	}
	return 0;
}

float Q_atof( const char *str )
{
	if( COM_StringEmptyOrNULL( str ))
		return 0;

	str = Q_atoi_strip_whitespace( str );

	if( COM_StringEmptyOrNULL( str ))
		return 0;

	int sign;
	if( *str == '-' )
	{
		sign = -1;
		str++;
	}
	else sign = 1;

	// check for hex
	if( str[0] == '0' && ( str[1] == 'x' || str[1] == 'X' ))
		return Q_atoi_hex( sign, str );

	// check for character
	if( str[0] == '\'' )
		return Q_atoi_character( sign, str );

	// assume decimal
	double val = 0;
	int decimal = -1;
	int total = 0;

	while( 1 )
	{
		int c = *str++;
		if( c == '.' )
		{
			decimal = total;
			continue;
		}

		if( c < '0' || c > '9' )
			break;
		val = val * 10 + c - '0';
		total++;
	}

	if( decimal == -1 )
		return val * sign;

	while( total > decimal )
	{
		val /= 10;
		total--;
	}

	return val * sign;
}

void Q_atov( float *vec, const char *str, size_t siz )
{
	memset( vec, 0, sizeof( *vec ) * siz );

	const char *pstr = str;
	const char *pfront = str;

	for( size_t j = 0; j < siz; j++ )
	{
		vec[j] = Q_atof( pfront );

		// valid separator is space
		while( *pstr && *pstr != ' ' )
			pstr++;

		if( !*pstr ) break;
		pstr++;
		pfront = pstr;
	}
}

static qboolean Q_starcmp( const char *pattern, const char *text )
{
	char c;
	const char *p = pattern, *t = text;

	while(( c = *p++ ) == '?' || c == '*' )
	{
		if( c == '?' && *t++ == '\0' )
			return false;
	}

	if( c == '\0' ) return true;

	for( char c1 = (( c == '\\' ) ? *p : c );; )
	{
		if( Q_tolower( *t ) == c1 && Q_stricmpext( p - 1, t ))
			return true;
		if( *t++ == '\0' ) return false;
	}
}

qboolean Q_strnicmpext( const char *pattern, const char *text, size_t minimumlength )
{
	size_t i = 0;
	char c;

	while(( c = *pattern++ ) != '\0' )
	{
		i++;

		switch( c )
		{
		case '?':
			if( *text++ == '\0' )
				return false;
			break;
		case '\\':
			if( Q_tolower( *pattern++ ) != Q_tolower( *text++ ))
				return false;
			break;
		case '*':
			return Q_starcmp( pattern, text );
		default:
			if( Q_tolower( c ) != Q_tolower( *text++ ))
				return false;
		}
	}
	return ( *text == '\0' ) || i == minimumlength;
}

qboolean Q_stricmpext( const char *pattern, const char *text )
{
	return Q_strnicmpext( pattern, text, ~((size_t)0 ));
}

int Q_strcmp_constant_time( const char *s1, const char *s2 )
{
	if( !s1 || !s2 )
		return ( s1 ? 1 : 0 ) - ( s2 ? 1 : 0 );

	size_t l1 = strlen( s1 );
	size_t l2 = strlen( s2 );
	size_t diff = l1 ^ l2;

	for( size_t i = 0; i < l1 && i < l2; i++ )
		diff |= s1[i] ^ s2[i];

	return diff != 0;
}

const byte *Q_memmem( const byte *haystack, size_t haystacklen, const byte *needle, size_t needlelen )
{
	const byte *i;

	if( !needlelen )
		return haystack;

	// quickly find first matching symbol
	while( haystacklen >= needlelen && ( i = memchr( haystack, needle[0], haystacklen - needlelen + 1 )))
	{
		if( !memcmp( i, needle, needlelen ))
			return i;

		// skip one byte
		i++;

		haystacklen -= i - haystack;
		haystack = i;
	}

	return NULL;
}

void Q_memor( byte *XASH_RESTRICT dst, const byte *XASH_RESTRICT src, size_t len )
{
	for( size_t i = 0; i < len; i++ ) // msvc likes to optimize this loop form
		dst[i] |= src[i];
}

const char *Q_timestamp( int format )
{
	static string timestamp;
	time_t crt_time;

	time( &crt_time );
	const struct tm *crt_tm = localtime( &crt_time );

	switch( format )
	{
	case TIME_FULL:
		// Build the full timestamp (ex: "Apr03 2007 [23:31.55]");
		strftime( timestamp, sizeof( timestamp ), "%b%d %Y [%H:%M.%S]", crt_tm );
		break;
	case TIME_DATE_ONLY:
		// Build the date stamp only (ex: "Apr03 2007");
		strftime( timestamp, sizeof( timestamp ), "%b%d %Y", crt_tm );
		break;
	case TIME_TIME_ONLY:
		// Build the time stamp only (ex: "23:31.55");
		strftime( timestamp, sizeof( timestamp ), "%H:%M.%S", crt_tm );
		break;
	case TIME_NO_SECONDS:
		// Build the time stamp exclude seconds (ex: "13:46");
		strftime( timestamp, sizeof( timestamp ), "%H:%M", crt_tm );
		break;
	case TIME_YEAR_ONLY:
		// Build the date stamp year only (ex: "2006");
		strftime( timestamp, sizeof( timestamp ), "%Y", crt_tm );
		break;
	case TIME_FILENAME:
		// Build a timestamp that can use for filename (ex: "Nov2006-26 (19.14.28)");
		// a1ba: reordered to make it sortable -> 2006-10-26_19.24.28
		strftime( timestamp, sizeof( timestamp ), "%Y-%m-%d_%H.%M.%S", crt_tm );
		break;
	default:
		Q_snprintf( timestamp, sizeof( timestamp ), "%s: unknown format %d", __func__, format );
		break;
	}

	return timestamp;
}

#if !HAVE_STRCASESTR
char *Q_stristr( const char *string, const char *string2 )
{
	if( !string || !string2 ) return NULL;

	int c = Q_tolower( *string2 );
	size_t len = Q_strlen( string2 );

	while( string )
	{
		for( ; *string && Q_tolower( *string ) != c; string++ );

		if( *string )
		{
			if( !Q_strnicmp( string, string2, len ))
				break;
			string++;
		}
		else return NULL;
	}
	return (char *)string;
}
#endif // !defined( HAVE_STRCASESTR )

int Q_vsnprintf( char *buffer, size_t buffersize, const char *format, va_list args )
{
	if( unlikely( buffersize == 0 ))
		return -1; // report as overflow

	int result;
#ifndef _MSC_VER
	result = vsnprintf( buffer, buffersize, format, args );
#else
	__try
	{
		result = _vsnprintf( buffer, buffersize, format, args );
	}

	// to prevent crash while output
	__except( EXCEPTION_EXECUTE_HANDLER )
	{
		Q_strncpy( buffer, "^1sprintf throw exception^7\n", buffersize );
		result = buffersize;
	}
#endif

	if( result >= buffersize )
	{
		buffer[buffersize - 1] = '\0';
		return -1;
	}

	return result;
}

int Q_snprintf( char *buffer, size_t buffersize, const char *format, ... )
{
	va_list args;

	va_start( args, format );
	int result = Q_vsnprintf( buffer, buffersize, format, args );
	va_end( args );

	return result;
}

void COM_StripColors( const char *in, char *out )
{
	while( *in )
	{
		if( IsColorString( in ))
			in += 2;
		else *out++ = *in++;
	}
	*out = '\0';
}

void COM_StripControlChars( char *dst, const char *src, size_t size )
{
	size_t len = 0;

	if( !dst || !src || !size )
		return;

	for( size_t i = 0; src[i] && len < size - 1; i++ )
	{
		byte c = src[i];

		if(( c < ' ' && c != '\t' && c != '\n' ) || c == 0x7f )
			continue;

		// U+0080..U+009F, CSI and OSC among them
		if( c == 0xc2 && (byte)src[i + 1] >= 0x80 && (byte)src[i + 1] <= 0x9f )
		{
			i++;
			continue;
		}

		dst[len++] = c;
	}

	dst[len] = '\0';
}

void COM_SanitizeFileName( char *name )
{
	for( size_t i = 0; name[i]; i++ )
	{
		byte c = name[i];

		if( c >= 0x80 || c == '-' || c == '_' )
			continue;

		if(( c >= '0' && c <= '9' ) || ( c >= 'a' && c <= 'z' ) || ( c >= 'A' && c <= 'Z' ))
			continue;

		name[i] = '_';
	}
}

char *Q_pretifymem( float value, int digitsafterdecimal )
{
	static char output[8][32];
	static int current;
	const float onekb = 1024.0f;
	const float onemb = onekb * onekb;
	char *out = output[current];

	current = ( current + 1 ) & ( 8 - 1 );

	// first figure out which bin to use
	const char *suffix;
	if( value > onemb )
	{
		value /= onemb;
		suffix = "Mb";
	}
	else if( value > onekb )
	{
		value /= onekb;
		suffix = "Kb";
	}
	else
	{
		suffix = "bytes";
	}

	// if it's basically integral, don't do any decimals
	char val[32];
	if( fabs( value - (int)value ) < 0.00001f || digitsafterdecimal <= 0 )
		Q_snprintf( val, sizeof( val ), "%i %s", (int)Q_rint( value ), suffix );
	else if( digitsafterdecimal >= 1 )
		Q_snprintf( val, sizeof( val ), "%.*f %s", digitsafterdecimal, (double)value, suffix );

	// copy from in to out
	char *i = val;
	char *o = out;

	// search for decimal or if it was integral, find the space after the raw number
	char *dot = Q_strchr( i, '.' );
	if( !dot ) dot = Q_strchr( i, ' ' );

	int pos = dot - i; // compute position of dot
	pos -= 3;  // don't put a comma if it's <= 3 long

	while( *i )
	{
		// if pos is still valid then insert a comma every third digit, except if we would be
		// putting one in the first spot
		if( pos >= 0 && !( pos % 3 ))
		{
			// never in first spot
			if( o != out ) *o++ = ',';
		}

		pos--;  // count down comma position
		*o++ = *i++; // copy rest of data as normal
	}
	*o = 0; // terminate

	return out;
}

/*
============
COM_FileBase

Extracts the base name of a file (no path, no extension, assumes '/' as path separator)
a1ba: adapted and simplified version from QuakeSpasm
============
*/
void COM_FileBase( const char *in, char *out, size_t size )
{
	if( unlikely( COM_StringEmptyOrNULL( in ) || size <= 1 ))
	{
		out[0] = 0;
		return;
	}

	const char *slash = in;
	const char *dot = NULL;
	const char *s;

	for( s = in; *s; s++ )
	{
		if( *s == '/' || *s == '\\' )
			slash = s + 1;

		if( *s == '.' )
			dot = s;
	}

	if( dot == NULL || dot < slash )
		dot = s;

	size_t len = Q_min( size - 1, dot - slash );

	memcpy( out, slash, len );
	out[len] = 0;
}

/*
============
COM_FileExtension
============
*/
const char *COM_FileExtension( const char *in )
{
	const char *dot = Q_strrchr( in, '.' );

	// quickly exit if there is no dot at all
	if( dot == NULL )
		return "";

	// if there are any of these special symbols after the dot, the file has no extension
	if( Q_strpbrk( dot + 1, "\\/:" ))
		return "";

	return dot + 1;
}

/*
============
COM_FileWithoutPath
============
*/
const char *COM_FileWithoutPath( const char *in )
{
	const char *separator = Q_strrchr( in, '/' );
	const char *backslash = Q_strrchr( in, '\\' );

	if( !separator || separator < backslash )
		separator = backslash;

	const char *colon = Q_strrchr( in, ':' );

	if( !separator || separator < colon )
		separator = colon;

	return separator ? separator + 1 : in;
}

/*
============
COM_ExtractFilePath
============
*/
void COM_ExtractFilePath( const char *path, char *dest )
{
	const char *src = path + Q_strlen( path ) - 1;

	// back up until a \ or the start
	while( src > path && !( *( src - 1 ) == '\\' || *( src - 1 ) == '/' ))
		src--;

	if( src > path )
	{
		memcpy( dest, path, src - path );
		dest[src - path - 1] = 0; // cutoff backslash
	}
	else dest[0] = 0; // file without path
}

/*
============
COM_StripExtension
============
*/
void COM_StripExtension( char *path )
{
	const char *ext = COM_FileExtension( path );

	if( COM_StringEmptyOrNULL( ext ))
		return; // no extension

	// ext points one past the dot
	path[ext - path - 1] = 0;
}

/*
==================
COM_DefaultExtension
==================
*/
void COM_DefaultExtension( char *path, const char *extension, size_t size )
{
	// if path doesn't have a .EXT, append extension
	// (extension should include the .)
	if( !COM_StringEmptyOrNULL( COM_FileExtension( path )))
		return;

	size_t len = Q_strlen( path );
	Q_strncpy( &path[len], extension, size - len );
}

/*
==================
COM_ReplaceExtension
==================
*/
void COM_ReplaceExtension( char *path, const char *extension, size_t size )
{
	COM_StripExtension( path );
	COM_DefaultExtension( path, extension, size );
}

/*
============
COM_RemoveLineFeed
============
*/
void COM_RemoveLineFeed( char *str, size_t bufsize )
{
	for( size_t i = 0; i < bufsize && *str != '\0'; i++, str++ )
	{
		if( *str == '\r' || *str == '\n' )
			*str = '\0';
	}
}

/*
============
COM_PathSlashFix

ensure directory path always ends on forward slash
============
*/
void COM_PathSlashFix( char *path )
{
	size_t len = Q_strlen( path );

	if( path[len - 1] == '\\' )
	{
		path[len - 1] = '/';
	}
	else if( path[len - 1] != '/' )
	{
		path[len] = '/';
		path[len + 1] = '\0';
	}
}

/*
====================
COM_CheckNastyPath
Return true if the path should be rejected due to one of the following:
1: path elements that are non-portable
2: path elements that would allow access to files outside the game directory,
	or are just not a good idea for a mod to be using.
====================
*/
int COM_CheckNastyPath( const char *path )
{
	// all: never allow an empty path, as for gamedir it would access the parent directory and a non-gamedir path it is just useless
	if( COM_StringEmptyOrNULL( path )) return 2;

	// Mac: don't allow Mac-only filenames - : is a directory separator
	// instead of /, but we rely on / working already, so there's no reason to
	// support a Mac-only path
	// Amiga and Windows: : tries to go to root of drive
	if( Q_strchr( path, ':' )) return 1; // non-portable attempt to go to root of drive

#if 0
	// Amiga: // is parent directory
	if( Q_strstr( path, "//")) return 1; // non-portable attempt to go to parent directory
#endif

	// all: don't allow going to parent directory (../ or /../)
	if( Q_strstr( path, ".." )) return 2; // attempt to go outside the game directory

	// Windows and UNIXes: don't allow absolute paths
	if( path[0] == '/' ) return 2; // attempt to go outside the game directory

#if 0
	// all: forbid trailing slash on gamedir
	if( isgamedir && path[Q_strlen(path)-1] == '/' ) return 2;
#endif

	// all: forbid leading dot on any filename for any reason
	if( Q_strstr( path, "/." )) return 2; // attempt to go outside the game directory

	// after all these checks we're pretty sure it's a / separated filename
	// and won't do much if any harm
	return false;
}

/*
==============
COM_IsSingleChar

interpert this character as single
==============
*/
static int COM_IsSingleChar( unsigned int flags, char c )
{
	switch( c )
	{
	case '}':
	case '{':
		return true;
	case ',':
		return !FBitSet( flags, PFILE_NO_COMMA_AS_TOKEN );
	case '\'':
		return !FBitSet( flags, PFILE_NO_SINGLE_QUOTE_AS_TOKEN );
	case '(':
	case ')':
		return !FBitSet( flags, PFILE_NO_BRACKETS_AS_TOKEN );
	case ':':
		return FBitSet( flags, PFILE_COLON_AS_TOKEN );
	case '\n':
		return FBitSet( flags, PFILE_NEWLINE_AS_TOKEN );
	}

	return false;
}

/*
==============
COM_ParseFile

text parser
==============
*/
char *COM_ParseFileSafe( char *data, char *token, const int size, unsigned int flags, int *plen, qboolean *quoted )
{
	int c, len = 0;
	qboolean overflow = false;

	if( quoted )
		*quoted = false;

	if( !token || !size )
	{
		if( plen ) *plen = 0;
		return NULL;
	}

	token[0] = 0;

	if( !data )
		return NULL;
// skip whitespace
skipwhite:
	while(( c = ((byte)*data )) <= ' ' )
	{
		if( FBitSet( flags, PFILE_NEWLINE_AS_TOKEN ) && c == '\n' )
			break;

		if( c == 0 )
		{
			if( plen ) *plen = overflow ? -1 : len;
			return NULL; // end of file;
		}
		data++;
	}

	// skip // or #, if requested, comments
	if(( c == '/' && data[1] == '/' ) || ( c == '#' && FBitSet( flags, PFILE_HASH_AS_COMMENT )))
	{
		while( *data && *data != '\n' )
			data++;
		goto skipwhite;
	}

	// handle quoted strings specially
	if( c == '\"' && !FBitSet( flags, PFILE_NO_QUOTED_TOKENS ))
	{
		if( quoted )
			*quoted = true;

		data++;
		while( 1 )
		{
			c = (byte)*data;

			// unexpected line end
			if( !c )
			{
				token[len] = 0;
				if( plen ) *plen = overflow ? -1 : len;
				return data;
			}
			data++;

			if( c == '\\' && *data == '"' )
			{
				if( len + 1 < size )
				{
					token[len] = (byte)*data;
					len++;
				}
				else overflow = true;

				data++;
				continue;
			}

			if( c == '\"' )
			{
				token[len] = 0;
				if( plen ) *plen = overflow ? -1 : len;
				return data;
			}

			if( len + 1 < size )
			{
				token[len] = c;
				len++;
			}
			else overflow = true;
		}
	}

	// parse single characters
	if( COM_IsSingleChar( flags, c ))
	{
		if( size >= 2 ) // char and \0
		{
			token[len] = c;
			len++;
			token[len] = 0;
			if( plen ) *plen = overflow ? -1 : len;
			return data + 1;
		}
		else
		{
			// couldn't pass anything
			token[0] = 0;
			if( plen ) *plen = overflow ? -1 : len;
			return data;
		}
	}

	// parse a regular word
	do
	{
		if( len + 1 < size )
		{
			token[len] = c;
			len++;
		}
		else overflow = true;

		data++;
		c = ((byte)*data );

		if( COM_IsSingleChar( flags, c ))
			break;
	} while( c > 32 );

	token[len] = 0;

	if( plen ) *plen = overflow ? -1 : len;

	return data;
}

int matchpattern( const char *in, const char *pattern, qboolean caseinsensitive )
{
	const char *separators = "/\\:";

	if( !Q_strcmp( pattern, "*" ))
		separators = "";

	return matchpattern_with_separator( in, pattern, caseinsensitive, separators, false );
}

// wildcard_least_one: if true * matches 1 or more characters
//                     if false * matches 0 or more characters
int matchpattern_with_separator( const char *in, const char *pattern, qboolean caseinsensitive, const char *separators, qboolean wildcard_least_one )
{
	while( *pattern )
	{
		switch( *pattern )
		{
		case 0:
			return 1; // end of pattern
		case '?': // match any single character
			if( *in == 0 || Q_strchr( separators, *in ))
				return 0; // no match
			in++;
			pattern++;
			break;
		case '*': // match anything until following string
			if( wildcard_least_one )
			{
				if( *in == 0 || Q_strchr( separators, *in ))
					return 0; // no match
				in++;
			}
			pattern++;
			while( *in )
			{
				if( Q_strchr( separators, *in ))
					break;
				// see if pattern matches at this offset
				if( matchpattern_with_separator( in, pattern, caseinsensitive, separators, wildcard_least_one ))
					return 1;
				// nope, advance to next offset
				in++;
			}
			break;
		default:
			if( *in != *pattern )
			{
				if( !caseinsensitive )
					return 0; // no match
				int c1 = *in;
				if( c1 >= 'A' && c1 <= 'Z' )
					c1 += 'a' - 'A';
				int c2 = *pattern;
				if( c2 >= 'A' && c2 <= 'Z' )
					c2 += 'a' - 'A';
				if( c1 != c2 )
					return 0; // no match
			}
			in++;
			pattern++;
			break;
		}
	}
	if( *in )
		return 0; // reached end of pattern but not end of input
	return 1; // success
}

void COM_TrimSpace( char *dst, const char *src, size_t size )
{
	if( !dst || !src || !size )
		return;

	// remove spaces from the start
	for( ; *src && isspace((byte)*src ); src++ );

	int len = Q_strlen( src );

	// remove spaces from the end
	for( ; len > 0 && isspace((byte)src[len - 1] ); len-- );

	if( len > 0 )
	{
		// + 1 to fit null terminator in strlcpy
		Q_strncpy( dst, src, Q_min( size, len + 1 ));
	}
	else
		dst[0] = 0;
}
