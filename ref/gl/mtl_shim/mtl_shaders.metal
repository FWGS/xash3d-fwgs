/*
mtl_shaders.metal - the fixed function pipeline of OpenGL 1.x that ref_gl uses, for mtl_shim.m
Copyright (C) 2026 Xash3D FWGS Contributors

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.
*/

// Compiled when the renderer starts, wscript embeds this file as a string. The structures must
// match the ones in mtl_shim.m.
#include <metal_stdlib>
using namespace metal;

struct VertexIn
{
	float3 pos   [[attribute(0)]];
	float4 color [[attribute(1)]];
	float2 tc0   [[attribute(2)]];
	float2 tc1   [[attribute(3)]];
};

struct VSUniforms
{
	float4x4 mvp;
	float4 eyez;      // the modelview row that gives the eye space z, for fog
	float4x4 tex[2];  // texture matrices
	float point_size;
	uint flags;       // bit 0, 1: texture matrix 0, 1 is not the identity
};

struct VertexOut
{
	float4 position [[position]];
	float4 color;
	float2 tc0;
	float2 tc1;
	float fogz;
	float point_size [[point_size]];
};

vertex VertexOut ff_vertex( VertexIn in [[stage_in]], constant VSUniforms &u [[buffer(1)]] )
{
	VertexOut out;
	float4 p = float4( in.pos, 1.0 );

	out.position = u.mvp * p;
	// OpenGL's depth runs from -1 to 1 after the projection, Metal's from 0 to 1
	out.position.z = ( out.position.z + out.position.w ) * 0.5;
	out.color = in.color;
	out.tc0 = ( u.flags & 1 ) ? ( u.tex[0] * float4( in.tc0, 0.0, 1.0 )).xy : in.tc0;
	out.tc1 = ( u.flags & 2 ) ? ( u.tex[1] * float4( in.tc1, 0.0, 1.0 )).xy : in.tc1;
	// signed, the fragment shader takes the absolute value: a polygon that reaches behind the
	// camera has corners on both sides, and unsigned distances would interpolate wrongly between them
	out.fogz = dot( u.eyez, p );
	out.point_size = u.point_size;
	return out;
}

struct TexUnit
{
	int mode;    // 0 off, 1 GL_MODULATE, 2 GL_REPLACE, 3 GL_DECAL, 4 GL_ADD
	int format;  // bit 0: the texture has color, bit 1: alpha, bit 2: it's an intensity texture
};

struct FSUniforms
{
	TexUnit unit[2];
	float4 fog_color;
	float fog_start;
	float fog_end;
	float fog_density;
	int fog_mode;    // 0 off, 1 GL_LINEAR, 2 GL_EXP, 3 GL_EXP2
	int alpha_func;  // 0 off, else the OpenGL comparison - GL_NEVER + 1
	float alpha_ref;
};

// a texture is stored as RGBA whatever its format, filled so that GL_MODULATE needs no special case:
// luminance L as (L, L, L, 1), alpha A as (1, 1, 1, A), intensity I as (I, I, I, I)
static float4 texenv( float4 c, float4 t, constant TexUnit &u )
{
	bool has_color = u.format & 1;
	bool has_alpha = u.format & 2;
	bool intensity = u.format & 4;

	switch( u.mode )
	{
	case 1:
		return c * t;
	case 2:
		return float4( has_color ? t.rgb : c.rgb, has_alpha ? t.a : c.a );
	case 3:
		return float4( mix( c.rgb, t.rgb, has_alpha ? t.a : 1.0 ), c.a );
	case 4:
		return float4( has_color ? min( c.rgb + t.rgb, 1.0 ) : c.rgb, intensity ? min( c.a + t.a, 1.0 ) : c.a * t.a );
	}
	return c;
}

fragment float4 ff_fragment( VertexOut in [[stage_in]], constant FSUniforms &u [[buffer(0)]],
	texture2d<float> t0 [[texture(0)]], texture2d<float> t1 [[texture(1)]],
	sampler s0 [[sampler(0)]], sampler s1 [[sampler(1)]] )
{
	float4 c = in.color;

	if( u.unit[0].mode )
		c = texenv( c, t0.sample( s0, in.tc0 ), u.unit[0] );
	if( u.unit[1].mode )
		c = texenv( c, t1.sample( s1, in.tc1 ), u.unit[1] );

	if( u.fog_mode )
	{
		float f, z = abs( in.fogz );

		if( u.fog_mode == 1 )
			f = ( u.fog_end - z ) / ( u.fog_end - u.fog_start );
		else if( u.fog_mode == 2 )
			f = exp( -u.fog_density * z );
		else
		{
			float d = u.fog_density * z;
			f = exp( -d * d );
		}
		c.rgb = mix( u.fog_color.rgb, c.rgb, saturate( f ));
	}

	if( u.alpha_func )
	{
		bool pass;

		switch( u.alpha_func )
		{
		case 1: pass = false; break;
		case 2: pass = c.a < u.alpha_ref; break;
		case 3: pass = c.a == u.alpha_ref; break;
		case 4: pass = c.a <= u.alpha_ref; break;
		case 5: pass = c.a > u.alpha_ref; break;
		case 6: pass = c.a != u.alpha_ref; break;
		case 7: pass = c.a >= u.alpha_ref; break;
		default: pass = true; break;
		}
		if( !pass )
			discard_fragment();
	}

	return c;
}

// glClear inside a frame: a rectangle over the whole target at the clear depth, the scissor
// limits it as OpenGL's scissor limits a clear
struct ClearOut
{
	float4 position [[position]];
};

vertex ClearOut clear_vertex( uint vid [[vertex_id]], constant float4 &u [[buffer(0)]] )
{
	ClearOut out;
	out.position = float4(( vid & 1 ) ? 1.0 : -1.0, ( vid & 2 ) ? 1.0 : -1.0, u.x, 1.0 );
	return out;
}

fragment float4 clear_fragment( constant float4 &color [[buffer(0)]] )
{
	return color;
}
