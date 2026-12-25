/*
img_dds.c - dds format load
Copyright (C) 2015 Uncle Mike

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.
*/

#include "imagelib.h"
#include "xash3d_mathlib.h"
#include "img_dds.h"
#include "swaplib.h"

le_struct_begin( dds_pixf_swap )
	le_struct_field( dds_pixf_t, dwSize )
	le_struct_field( dds_pixf_t, dwFlags )
	le_struct_field( dds_pixf_t, dwFourCC )
	le_struct_field( dds_pixf_t, dwRGBBitCount )
	le_struct_field( dds_pixf_t, dwRBitMask )
	le_struct_field( dds_pixf_t, dwGBitMask )
	le_struct_field( dds_pixf_t, dwBBitMask )
	le_struct_field( dds_pixf_t, dwABitMask )
le_struct_end();

le_struct_begin( dds_caps_swap )
	le_struct_field( dds_caps_t, dwCaps1 )
	le_struct_field( dds_caps_t, dwCaps2 )
	le_struct_field( dds_caps_t, dwCaps3 )
	le_struct_field( dds_caps_t, dwCaps4 )
le_struct_end();

le_struct_begin( dds_swap )
	le_struct_field( dds_t, dwIdent )
	le_struct_field( dds_t, dwSize )
	le_struct_field( dds_t, dwFlags )
	le_struct_field( dds_t, dwHeight )
	le_struct_field( dds_t, dwWidth )
	le_struct_field( dds_t, dwLinearSize )
	le_struct_field( dds_t, dwDepth )
	le_struct_field( dds_t, dwMipMapCount )
	le_struct_field( dds_t, dwAlphaBitDepth )
	le_struct_array( dds_t, dwReserved1, 10 )
	le_struct_child( dds_t, dsPixelFormat, dds_pixf_swap )
	le_struct_child( dds_t, dsCaps, dds_caps_swap )
	le_struct_field( dds_t, dwTextureStage )
le_struct_end();

le_struct_begin( dds_dxt10_swap )
	le_struct_field( dds_header_dxt10_t, dxgiFormat )
	le_struct_field( dds_header_dxt10_t, resourceDimension )
	le_struct_field( dds_header_dxt10_t, miscFlag )
	le_struct_field( dds_header_dxt10_t, arraySize )
	le_struct_field( dds_header_dxt10_t, miscFlags2 )
le_struct_end();

// IMAGE_MAXWIDTH has 14 mip levels, anything past that is a 1x1 image
#define DDS_MAX_MIPS 16

static qboolean Image_CheckDXT3Alpha( dds_t *hdr, byte *fin )
{
	for( int y = 0; y < hdr->dwHeight; y += 4 )
	{
		for( int x = 0; x < hdr->dwWidth; x += 4 )
		{
			byte *alpha = fin + 8;
			fin += 16;

			for( int j = 0; j < 4; j++ )
			{
				word sAlpha = alpha[2*j] + 256 * alpha[2*j+1];

				for( int i = 0; i < 4; i++ )
				{
					if((( x + i ) < hdr->dwWidth ) && (( y + j ) < hdr->dwHeight ))
					{
						if( sAlpha == 0 )
							return true;
					}
					sAlpha >>= 4;
				}
			}
		}
	}

	return false;
}

static qboolean Image_CheckDXT5Alpha( dds_t *hdr, byte *fin )
{
	for( int y = 0; y < hdr->dwHeight; y += 4 )
	{
		for( int x = 0; x < hdr->dwWidth; x += 4 )
		{
			if( y >= hdr->dwHeight || x >= hdr->dwWidth )
				break;

			byte *alphamask = fin + 2;
			fin += 8;
			fin += 8;

			// last three bytes
			uint bits = (alphamask[3]) | (alphamask[4] << 8) | (alphamask[5] << 16);

			for( int j = 2; j < 4; j++ )
			{
				for( int i = 0; i < 4; i++ )
				{
					// only put pixels out < width or height
					if((( x + i ) < hdr->dwWidth ) && (( y + j ) < hdr->dwHeight ))
					{
						if( bits & 0x07 )
							return true;
					}
					bits >>= 3;
				}
			}
		}
	}

	return false;
}

static void Image_DXTGetPixelFormat( dds_t *hdr, dds_header_dxt10_t *headerExt )
{
	uint bits = hdr->dsPixelFormat.dwRGBBitCount;

	if( !FBitSet( hdr->dsCaps.dwCaps2, DDS_VOLUME ))
		hdr->dwDepth = 1;

	if( FBitSet( hdr->dsPixelFormat.dwFlags, DDS_FOURCC ))
	{
		if( hdr->dsPixelFormat.dwFourCC == TYPE_DX10 )
		{
			switch( headerExt->dxgiFormat )
			{
			case DXGI_FORMAT_BC4_TYPELESS:
			case DXGI_FORMAT_BC4_UNORM:
				image.type = PF_BC4_UNSIGNED;
				break;
			case DXGI_FORMAT_BC4_SNORM:
				image.type = PF_BC4_SIGNED;
				break;
			case DXGI_FORMAT_BC6H_SF16:
				image.type = PF_BC6H_SIGNED;
				break;
			case DXGI_FORMAT_BC6H_UF16:
			case DXGI_FORMAT_BC6H_TYPELESS:
				image.type = PF_BC6H_UNSIGNED;
				break;
			case DXGI_FORMAT_BC7_UNORM:
			case DXGI_FORMAT_BC7_TYPELESS:
				image.type = PF_BC7_UNORM;
				break;
			case DXGI_FORMAT_BC7_UNORM_SRGB:
				image.type = PF_BC7_SRGB;
				break;
			case DXGI_FORMAT_BC5_TYPELESS:
				image.type = PF_ATI2;
				break;
			case DXGI_FORMAT_BC5_UNORM:
				image.type = PF_BC5_UNSIGNED;
				break;
			case DXGI_FORMAT_BC5_SNORM:
				image.type = PF_BC5_SIGNED;
				break;
			default:
				image.type = PF_UNKNOWN;
				break;
			}
		}
		else
		{
			switch( hdr->dsPixelFormat.dwFourCC )
			{
			case TYPE_DXT1:
				image.type = PF_DXT1;
				break;
			case TYPE_DXT2:
				image.flags &= ~IMAGE_HAS_ALPHA; // alpha is already premultiplied by color
				// intentionally fallthrough
			case TYPE_DXT3:
				image.type = PF_DXT3;
				break;
			case TYPE_DXT4:
				image.flags &= ~IMAGE_HAS_ALPHA; // alpha is already premultiplied by color
				// intentionally fallthrough
			case TYPE_DXT5:
				image.type = PF_DXT5;
				break;
			case TYPE_ATI2:
				image.type = PF_ATI2;
				break;
			case TYPE_BC5S:
				image.type = PF_BC5_SIGNED;
				break;
			case TYPE_BC4S:
				image.type = PF_BC4_SIGNED;
				break;
			case TYPE_BC4U:
				image.type = PF_BC4_UNSIGNED;
				break;
			default:
				image.type = PF_UNKNOWN; // assume error
				break;
			}
		}
	}
	else
	{
		// this dds texture isn't compressed so write out ARGB or luminance format
		if( hdr->dsPixelFormat.dwFlags & DDS_DUDV )
		{
			image.type = PF_UNKNOWN; // assume error
		}
		else if( hdr->dsPixelFormat.dwFlags & DDS_LUMINANCE )
		{
			image.type = PF_UNKNOWN; // assume error
		}
		else
		{
			switch( bits )
			{
			case 32:
				image.type = PF_BGRA_32;
				break;
			case 24:
				image.type = PF_BGR_24;
				break;
			case 8:
				image.type = PF_LUMINANCE;
				break;
			default:
				image.type = PF_UNKNOWN;
				break;
			}
		}
	}

	// setup additional flags
	if( hdr->dsCaps.dwCaps1 & DDS_COMPLEX && hdr->dsCaps.dwCaps2 & DDS_CUBEMAP )
		image.flags |= IMAGE_CUBEMAP;

	if( hdr->dwFlags & DDS_MIPMAPCOUNT )
		image.num_mips = hdr->dwMipMapCount; // get actual mip count
}

static size_t Image_DXTCalcMipmapSize( dds_t *hdr )
{
	size_t	buffsize = 0;

	int mips = bound( 1, hdr->dwMipMapCount, DDS_MAX_MIPS );

	// now correct buffer size
	for( int i = 0; i < mips; i++ )
	{
		int width = Q_max( 1, ( hdr->dwWidth >> i ));
		int height = Q_max( 1, ( hdr->dwHeight >> i ));
		int depth = Q_max( 1, ( image.depth >> i ));
		buffsize += Image_ComputeSize( image.type, width, height, depth );
	}

	return buffsize;
}

static uint Image_DXTCalcSize( const char *name, dds_t *hdr, size_t filesize )
{
	size_t buffsize = 0;

	if( hdr->dsCaps.dwCaps2 & DDS_CUBEMAP )
	{
		// cubemap w*h always match for all sides
		buffsize = Image_DXTCalcMipmapSize( hdr ) * 6;
	}
	else if( hdr->dwFlags & DDS_MIPMAPCOUNT )
	{
		// if mipcount > 1
		buffsize = Image_DXTCalcMipmapSize( hdr );
	}
	else if( hdr->dwFlags & ( DDS_LINEARSIZE|DDS_PITCH ))
	{
		size_t minsize = Image_ComputeSize( image.type, hdr->dwWidth, hdr->dwHeight, image.depth );

		// just in case (no need, really)
		buffsize = Q_max( hdr->dwLinearSize, minsize );
	}
	else
	{
		// pretty solution for microsoft bug
		buffsize = Image_DXTCalcMipmapSize( hdr );
	}

	if( filesize != buffsize ) // main check
	{
		Con_DPrintf( S_WARN "%s: (%s) probably corrupted (%zu should be %zu)\n", __func__, name, buffsize, filesize );
		if( buffsize > filesize )
			return false;
	}

	return buffsize;
}

static void Image_DXTAdjustVolume( dds_t *hdr )
{
	if( hdr->dwDepth <= 1 )
		return;

	hdr->dwLinearSize = Image_ComputeSize( image.type, hdr->dwWidth, hdr->dwHeight, hdr->dwDepth );
	hdr->dwFlags |= DDS_LINEARSIZE;
}

/*
=============
Image_LoadDDS
=============
*/
qboolean Image_LoadDDS( const char *name, const byte *buffer, fs_offset_t filesize )
{
	dds_t	header;
	dds_header_dxt10_t header2;

	if( filesize < sizeof( header ))
		return false;

	memcpy( &header, buffer, sizeof( header ));
	le_struct_swap( dds_swap, &header );

	if( header.dwIdent != DDSHEADER )
		return false; // it's not a dds file, just skip it

	if( header.dwSize != sizeof( header ) - sizeof( uint )) // size of the structure (minus MagicNum)
	{
		Con_DPrintf( S_ERROR "%s: (%s) have corrupted header\n", __func__, name );
		return false;
	}

	if( header.dsPixelFormat.dwSize != sizeof( dds_pixf_t )) // size of the structure
	{
		Con_DPrintf( S_ERROR "%s: (%s) have corrupt pixelformat header\n", __func__, name );
		return false;
	}

	int headersOffset = sizeof( header );
	if( header.dsPixelFormat.dwFourCC == TYPE_DX10 )
	{
		if( filesize < sizeof( header ) + sizeof( header2 ))
			return false;

		memcpy( &header2, buffer + sizeof( header ), sizeof( header2 ));
		le_struct_swap( dds_dxt10_swap, &header2 );
		headersOffset += sizeof( header2 );
	}

	uint depth = FBitSet( header.dwFlags, DDS_DEPTH ) ? header.dwDepth : 1;

	// image state keeps dimensions in 16 bits, and volume shouldn't overflow size calculations
	if( header.dwWidth > IMAGE_MAXWIDTH || header.dwHeight > IMAGE_MAXHEIGHT || depth > IMAGE_MAXWIDTH || (uint64_t)header.dwWidth * header.dwHeight * depth > IMAGE_MAXWIDTH * IMAGE_MAXHEIGHT )
	{
		Con_DPrintf( S_ERROR "%s: (%s) dims out of range [%ux%ux%u]\n", __func__, name, header.dwWidth, header.dwHeight, depth );
		return false;
	}

	if( FBitSet( header.dwFlags, DDS_MIPMAPCOUNT ) && header.dwMipMapCount > DDS_MAX_MIPS )
	{
		Con_DPrintf( S_ERROR "%s: (%s) have too many mipmaps (%u)\n", __func__, name, header.dwMipMapCount );
		return false;
	}

	image.width = header.dwWidth;
	image.height = header.dwHeight;
	image.depth = depth;

	if( !Image_ValidSize( name )) return false;

	Image_DXTGetPixelFormat( &header, &header2 ); // and image type too :)
	Image_DXTAdjustVolume( &header );

	if( !Image_CheckFlag( IL_DDS_HARDWARE ) && ImageCompressed( image.type ))
		return false; // silently rejected

	if( image.type == PF_UNKNOWN )
	{
		Con_DPrintf( S_ERROR "%s: (%s) has unrecognized type\n", __func__, name );
		return false;
	}

	image.size = Image_DXTCalcSize( name, &header, filesize - headersOffset );
	if( image.size == 0 ) return false; // just in case
	byte *fin = (byte *)( buffer + headersOffset );

	// copy an encode method
	image.encode = (word)header.dwReserved1[0];

	switch( image.encode )
	{
	case DXT_ENCODE_COLOR_YCoCg:
		SetBits( image.flags, IMAGE_HAS_COLOR );
		break;
	case DXT_ENCODE_NORMAL_AG_ORTHO:
	case DXT_ENCODE_NORMAL_AG_STEREO:
	case DXT_ENCODE_NORMAL_AG_PARABOLOID:
	case DXT_ENCODE_NORMAL_AG_QUARTIC:
	case DXT_ENCODE_NORMAL_AG_AZIMUTHAL:
		SetBits( image.flags, IMAGE_HAS_COLOR );
		break;
	default:	// check for real alpha-pixels
		if( image.type == PF_DXT3 && Image_CheckDXT3Alpha( &header, fin ))
			SetBits( image.flags, IMAGE_HAS_ALPHA );
		else if( image.type == PF_DXT5 && Image_CheckDXT5Alpha( &header, fin ))
			SetBits( image.flags, IMAGE_HAS_ALPHA );
		else if( image.type == PF_BC5_SIGNED || image.type == PF_BC5_UNSIGNED )
			SetBits( image.flags, IMAGE_HAS_ALPHA );
		else if( image.type == PF_BC7_UNORM || image.type == PF_BC7_SRGB )
			SetBits( image.flags, IMAGE_HAS_ALPHA );
		if( !FBitSet( header.dsPixelFormat.dwFlags, DDS_LUMINANCE ))
			SetBits( image.flags, IMAGE_HAS_COLOR );
		if (image.type == PF_BGRA_32 || image.type == PF_RGBA_32)
			SetBits( image.flags, IMAGE_HAS_ALPHA );
		
		break;
	}

	if( image.type == PF_LUMINANCE )
		ClearBits( image.flags, IMAGE_HAS_COLOR|IMAGE_HAS_ALPHA );

	if( header.dwReserved1[1] != 0 )
	{
		// store texture reflectivity
		image.fogParams[0] = ((header.dwReserved1[1] & 0x000000FF) >> 0 );
		image.fogParams[1] = ((header.dwReserved1[1] & 0x0000FF00) >> 8 );
		image.fogParams[2] = ((header.dwReserved1[1] & 0x00FF0000) >> 16);
		image.fogParams[3] = ((header.dwReserved1[1] & 0xFF000000) >> 24);
	}

	// dds files will be uncompressed on a render. requires minimal of info for set this
	image.rgba = Mem_Malloc( host.imagepool, image.size );
	memcpy( image.rgba, fin, image.size );
	SetBits( image.flags, IMAGE_DDS_FORMAT );

	return true;
}
