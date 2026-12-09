/*
mtl_shim.m - fixed function OpenGL over Metal for ref_gl on macOS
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

// Implements the OpenGL 1.1 calls ref_gl makes, as gnm_shim does, with Metal and no OpenGL below.
// ref_gl's state goes into a few Metal pipeline and depth states and two small uniform blocks for
// the shaders in mtl_shaders.metal.
//
// Draws are collected: glBegin/glEnd and vertex arrays are copied into per-frame buffers as
// triangle, line or point lists, and draws in a row with the same state become one Metal draw.
// ref_gl sorts the world by texture, so a frame needs far fewer draws than glBegin/glEnd pairs.
//
// Textures are kept as RGBA and updated from the CPU. A texture that draws not yet finished still
// sample gets a new copy for the update, see orphan_texture.

#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#include <simd/simd.h>
#include <limits.h>
#include <dlfcn.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <mach/mach_time.h>
#include <sys/event.h>

#include "xash3d_types.h"
#include "xash3d_mathlib.h"
#include "crtlib.h"
#include "com_strings.h"
#include "gl_export.h"
#include "mtl_shim.h"

// mtl_shaders.metal, made into a string by wscript
extern const char mtl_shader_source[];

#ifndef GL_MIRRORED_REPEAT
#define GL_MIRRORED_REPEAT 0x8370
#endif
#ifndef GL_INCR_WRAP
#define GL_INCR_WRAP 0x8507
#endif
#ifndef GL_DECR_WRAP
#define GL_DECR_WRAP 0x8508
#endif
#ifndef GL_VIEWPORT
#define GL_VIEWPORT 0x0BA2
#endif
#ifndef GL_INVERT
#define GL_INVERT 0x150A
#endif

// the frame's autorelease pool spans begin_frame to MTL_ShimEndFrame, which @autoreleasepool can't:
// the calls it is made of, in the runtime support Clang's ARC specification documents
extern void *objc_autoreleasePoolPush( void );
extern void objc_autoreleasePoolPop( void *pool );

#define MAX_UNITS      2
#define MAX_LEVELS     15
#define FRAMES         3            // frames the CPU may be ahead of the GPU
#define DRAWABLES      3            // the layer's maximumDrawableCount, CAMetalLayer allows 2 or 3
#define LOST_AFTER     0.25         // s a frame given to the screen may go unreported, see pace_waiting
#define GIVEN_RING     8            // the times frames were given to the screen, see pace_waiting
#define VCHUNK         ( 1 << 17 )  // vertices in one buffer of the frame
#define ICHUNK         ( 1 << 19 )  // indices in one buffer of the frame
#define DEPTH_FORMAT   MTLPixelFormatDepth32Float_Stencil8
#define COLOR_FORMAT   MTLPixelFormatBGRA8Unorm
#define PIXEL_ALIGN    4            // GL_PACK_ALIGNMENT and GL_UNPACK_ALIGNMENT, ref_gl keeps OpenGL's default
#define MAX_REPORTED   32
#define MAX_TEXTURE_SIZE 16384     // Metal's limit on every Mac GPU it runs on
#define MAX_ANISOTROPY 16.0f       // MTLSamplerDescriptor's limit
#define GROW_BY        1024         // elements a growing array gets at least
#define DEFAULT_PERIOD ( 1.0 / 60 ) // of the refresh, when the window is on no screen
#define CLEAR_DEPTH    1.0f         // glClearDepth and glClearStencil aren't used by ref_gl: OpenGL's defaults
#define CLEAR_STENCIL  0

static void log_nothing( const char *fmt, ... )
{
}

static void (*shim_log)( const char *fmt, ... ) = log_nothing;
#define LOG( ... ) shim_log( __VA_ARGS__ )

// what a message on a per-frame path was printed for already, so it's printed once
typedef struct
{
	uint64_t keys[MAX_REPORTED];
	int count;
} reported_t;

// whether key is new to r, which then remembers it; a full table prints nothing more
static bool first_report( reported_t *r, uint64_t key )
{
	for( int i = 0; i < r->count; i++ )
	{
		if( r->keys[i] == key )
			return false;
	}
	if( r->count >= MAX_REPORTED )
		return false;
	r->keys[r->count++] = key;
	return true;
}

static void alloc_failed( const char *func, size_t size )
{
	static reported_t reported;

	if( first_report( &reported, (uintptr_t)func ))
		LOG( S_ERROR "%s: out of memory for %zu bytes\n", func, size );
}

/*
==============================================================================

Types shared with the shaders, see mtl_shaders.metal

==============================================================================
*/
typedef struct
{
	float pos[3];
	float color[4];
	float tc[MAX_UNITS][2];
} vert_t;

typedef struct
{
	simd_float4x4 mvp;
	simd_float4 eyez;
	simd_float4x4 tex[MAX_UNITS];
	float point_size;
	uint32_t flags;
} vs_uniforms_t;

typedef struct
{
	int32_t mode;
	int32_t format;
} tex_unit_t;

typedef struct
{
	tex_unit_t unit[MAX_UNITS];
	simd_float4 fog_color;
	float fog_start;
	float fog_end;
	float fog_density;
	int32_t fog_mode;
	int32_t alpha_func;
	float alpha_ref;
} fs_uniforms_t;

// what a texture's own format gives, see texenv() in the shader
enum
{
	TEXF_COLOR = 1,
	TEXF_ALPHA = 2,
	TEXF_INTENSITY = 4,
	TEXF_LUMINANCE = 8, // only for the upload, the shader doesn't look at it
};

/*
==============================================================================

State

==============================================================================
*/
typedef struct
{
	id<MTLTexture> tex;          // nil until the texture is first needed
	id<MTLSamplerState> sampler; // nil after a parameter changed
	int width, height, levels;   // of tex
	int format;                  // TEXF_ bits
	uint8_t *data[MAX_LEVELS];   // levels given before the texture was made, as RGBA
	int dw[MAX_LEVELS], dh[MAX_LEVELS];
	GLenum min_filter, mag_filter, wrap_s, wrap_t;
	float aniso;
	uint64_t used;               // cmd_serial of the newest command buffer that samples tex
} mtex_t;

// everything that changes how a draw comes out: a change starts a new Metal draw
typedef struct
{
	bool blend, alpha_test, depth_test, cull, fog, poly_offset, scissor_test, stencil_test;
	bool tex1d[MAX_UNITS], tex2d[MAX_UNITS];
	GLenum blend_src, blend_dst;
	GLenum depth_func;
	bool depth_mask;
	float depth_near, depth_far;
	bool color_mask[4];
	GLenum cull_face, front_face;
	GLenum polygon_mode;
	float offset_factor, offset_units;
	int viewport[4], scissor[4];
	GLenum alpha_func;
	float alpha_ref;
	GLenum fog_mode;
	float fog_density, fog_start, fog_end, fog_color[4];
	GLenum stencil_func;
	int stencil_ref;
	GLuint stencil_vmask, stencil_wmask;
	GLenum stencil_fail, stencil_zfail, stencil_zpass;
	GLenum env_mode[MAX_UNITS];
	GLuint bound[MAX_UNITS];
	float point_size;
	float mv[16], proj[16], texm[MAX_UNITS][16];
	bool tex_ident[MAX_UNITS];
} draw_state_t;

typedef struct
{
	bool enabled;
	GLint size;
	GLenum type;
	GLsizei stride;
	const uint8_t *ptr;
} array_t;

typedef struct
{
	NSMutableArray<id<MTLBuffer>> *bufs; // reused frame after frame
	int cur;                             // buffer in use
	size_t used;                         // elements used in it
	size_t elem;                         // element size
	size_t per;                          // elements in a buffer
} arena_t;

static draw_state_t gs;   // the current state
static bool dirty = true; // gs changed since the last Metal draw started

// state that doesn't change a draw by itself
static GLenum matrix_mode = GL_MODELVIEW;
static int active_unit, client_unit;
static float clear_color[4];
static float cur_color[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
static float cur_tc[MAX_UNITS][2];
static array_t va_vertex, va_color, va_tc[MAX_UNITS];
static bool viewport_set;

// glBegin .. glEnd
static vert_t *imm;
static int imm_count, imm_cap;
static GLenum imm_mode;

static double frame_begin;  // when this frame's drawing started
static double frame_let_go; // with a drawable taken ahead: when it came (let_go), else 0

// frame delay (gl_frame_delay), see frame_delay()
#define FD_FRAMES      60      // the frames the delay follows, a second at 60 Hz
#define FD_RESERVE     0.0015  // the least time left free before a refresh, in s
#define FD_HOLD        3.0     // s without a late frame before the reserve shrinks
#define FD_RECENT      16      // frames whose work the presented handler can look up
#define FD_START       ( FD_FRAMES / 4 ) // frames measured before the delay starts
#define FD_MAX_DELAY   0.75    // the most of a refresh the delay takes
#define FD_SHRINK      0.00025 // s a second the reserve shrinks by
#define FD_LATE        1.5     // refreshes after the one before, a frame is shown late
#define FD_STEP        0.001   // s a late frame adds to the reserve
#define FD_MAX_RESERVE 0.5     // of a refresh, the most reserve

static bool frame_delay_on = true; // gl_frame_delay
static double frame_delayed;       // how long the game was held after the refresh, for this frame
static double frame_start = -1.0;  // when it was let go, from that refresh; -1: not known

// written by the drawables' presented handlers and the command buffers' completed handlers, which
// run on Metal's threads. Nothing waits on them, as a presented handler can come late
static pthread_mutex_t pace_lock = PTHREAD_MUTEX_INITIALIZER;
static struct
{
	uint64_t presented;              // frames given to the screen
	uint64_t shown;                  // the newest of them the screen has shown or dropped
	double given_at[GIVEN_RING];     // when frame n was given to the screen, at n % GIVEN_RING
	double refresh;                  // the newest presentedTime: a refresh of the screen
	double fd_period;                // the screen's period when the last frame ended
	double fd_work[FD_FRAMES];       // from letting the game go to the GPU's end, of the last frames
	uint64_t fd_works;               // frames written into fd_work
	uint64_t fd_recent_n[FD_RECENT]; // of the frame n: n, and its time as in fd_work
	double fd_recent_work[FD_RECENT];
	double fd_reserve;               // FD_RESERVE and what late frames added
	double fd_late_at;               // when the last frame shown late with the delay on was shown
} pace;

// textures by OpenGL name
static mtex_t **textures;
static int num_textures;

// Metal
static id<MTLDevice> device;
static MTLStorageMode tex_storage; // of textures: Intel and AMD GPUs have no shared ones
static int timer_kq = -1; // what wait_until waits on, made by MTL_ShimInit
static mach_timebase_info_data_t timebase;
static id<MTLCommandQueue> queue;
static CAMetalLayer *layer;
static void *sdl_view;
static id<MTLFunction> ff_vs, ff_fs, clear_vs, clear_fs;
static MTLVertexDescriptor *vdesc;
static id<MTLTexture> white;
static id<MTLSamplerState> white_sampler;
static NSMutableDictionary<NSNumber *, id<MTLRenderPipelineState>> *pipelines;
static NSMutableDictionary<NSNumber *, id<MTLDepthStencilState>> *depth_states;
static NSMutableDictionary<NSNumber *, id<MTLSamplerState>> *samplers;
static dispatch_semaphore_t frame_sem;
static char renderer_name[128];
static bool vsync_on = true;
static id<CAMetalDrawable> ahead; // with vsync: the drawable for the next frame, taken ahead
static bool ahead_taken;          //   (taken, and nil: the window gave none)
static double let_go;             //   and when it came, which let the frame go
static bool closing;              // MTL_ShimShutdown is running
static bool was_visible;          // the window has been on a screen, see window_shows

// the frame
static id<CAMetalDrawable> drawable;
static id<MTLTexture> color_rt;  // what the frame draws into: the drawable's texture or offscreen
static id<MTLTexture> offscreen; // for frames that aren't shown
static id<MTLCommandBuffer> cmd;
static id<MTLRenderCommandEncoder> enc;
static id<MTLTexture> depth_tex;
static void *frame_pool;
static bool in_frame;      // a drawable and a frame slot are taken
static bool restart_load;  // the next encoder keeps what was drawn (after a commit mid-frame)
static int slot;
static int fb_width, fb_height;
static arena_t varena[FRAMES], iarena[FRAMES];
// serials of command buffers: of cmd, counted up when it's committed, and of the newest one the GPU
// has finished, which a completed handler that comes late sets back: that only costs a texture copy
static uint64_t cmd_serial = 1;
static _Atomic uint64_t done_serial;

// clears asked before the first draw of the frame, done as the encoder's load actions
static GLbitfield pending_clear;
static float pending_color[4];

// the draw being collected
static uint32_t *bidx;
static size_t bidx_count, bidx_cap;
static MTLPrimitiveType bprim;
static bool vbuf_bound;
static bool scissor_empty; // the scissor leaves nothing of the target: draws are dropped

// what the encoder has, so unchanged state isn't set again
static __unsafe_unretained id<MTLRenderPipelineState> last_pipeline;
static __unsafe_unretained id<MTLDepthStencilState> last_depth;
static __unsafe_unretained id<MTLTexture> last_tex[MAX_UNITS];
static __unsafe_unretained id<MTLSamplerState> last_sampler[MAX_UNITS];

#define SET( field, value ) do { if( gs.field != ( value )) { gs.field = ( value ); dirty = true; } } while( 0 )

/*
==============================================================================

Matrices

==============================================================================
*/
static const float identity[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };

static float *cur_matrix( void )
{
	switch( matrix_mode )
	{
	case GL_PROJECTION: return gs.proj;
	case GL_TEXTURE: return gs.texm[active_unit];
	default: return gs.mv;
	}
}

static void matrix_changed( void )
{
	if( matrix_mode == GL_TEXTURE )
		gs.tex_ident[active_unit] = !memcmp( gs.texm[active_unit], identity, sizeof( identity ));
	dirty = true;
}

// m = m * b, column-major as OpenGL
static void mat_mul( float *m, const float *b )
{
	float r[16];

	for( int c = 0; c < 4; c++ )
	{
		for( int row = 0; row < 4; row++ )
		{
			r[c * 4 + row] = m[0 * 4 + row] * b[c * 4 + 0] + m[1 * 4 + row] * b[c * 4 + 1]
				+ m[2 * 4 + row] * b[c * 4 + 2] + m[3 * 4 + row] * b[c * 4 + 3];
		}
	}
	memcpy( m, r, sizeof( r ));
}

static void gl_MatrixMode( GLenum mode )
{
	matrix_mode = mode;
}

static void gl_LoadIdentity( void )
{
	memcpy( cur_matrix(), identity, sizeof( identity ));
	matrix_changed();
}

static void gl_LoadMatrixf( const GLfloat *m )
{
	memcpy( cur_matrix(), m, sizeof( float ) * 16 );
	matrix_changed();
}

static void gl_Translatef( GLfloat x, GLfloat y, GLfloat z )
{
	float t[16];

	memcpy( t, identity, sizeof( t ));
	t[12] = x;
	t[13] = y;
	t[14] = z;
	mat_mul( cur_matrix(), t );
	matrix_changed();
}

static void gl_Scalef( GLfloat x, GLfloat y, GLfloat z )
{
	float s[16];

	memcpy( s, identity, sizeof( s ));
	s[0] = x;
	s[5] = y;
	s[10] = z;
	mat_mul( cur_matrix(), s );
	matrix_changed();
}

/*
==============================================================================

Simple state

==============================================================================
*/
static bool *cap_ptr( GLenum cap )
{
	switch( cap )
	{
	case GL_BLEND: return &gs.blend;
	case GL_ALPHA_TEST: return &gs.alpha_test;
	case GL_DEPTH_TEST: return &gs.depth_test;
	case GL_CULL_FACE: return &gs.cull;
	case GL_FOG: return &gs.fog;
	case GL_POLYGON_OFFSET_FILL: return &gs.poly_offset;
	case GL_SCISSOR_TEST: return &gs.scissor_test;
	case GL_STENCIL_TEST: return &gs.stencil_test;
	case GL_TEXTURE_1D: return &gs.tex1d[active_unit];
	case GL_TEXTURE_2D: return &gs.tex2d[active_unit];
	}
	return NULL; // the rest makes no difference here
}

static void set_cap( GLenum cap, bool on )
{
	bool *p = cap_ptr( cap );

	if( p && *p != on )
	{
		*p = on;
		dirty = true;
	}
}

static void gl_Enable( GLenum cap )
{
	set_cap( cap, true );
}

static void gl_Disable( GLenum cap )
{
	set_cap( cap, false );
}

static GLboolean gl_IsEnabled( GLenum cap )
{
	bool *p = cap_ptr( cap );
	return p && *p;
}

static void gl_BlendFunc( GLenum src, GLenum dst )
{
	SET( blend_src, src );
	SET( blend_dst, dst );
}

static void gl_DepthFunc( GLenum func )
{
	SET( depth_func, func );
}

static void gl_DepthMask( GLboolean flag )
{
	SET( depth_mask, flag != 0 );
}

static void gl_DepthRange( GLclampd n, GLclampd f )
{
	SET( depth_near, (float)n );
	SET( depth_far, (float)f );
}

static void gl_ColorMask( GLboolean r, GLboolean g, GLboolean b, GLboolean a )
{
	SET( color_mask[0], r != 0 );
	SET( color_mask[1], g != 0 );
	SET( color_mask[2], b != 0 );
	SET( color_mask[3], a != 0 );
}

static void gl_CullFace( GLenum mode )
{
	SET( cull_face, mode );
}

static void gl_FrontFace( GLenum mode )
{
	SET( front_face, mode );
}

static void gl_PolygonMode( GLenum face, GLenum mode )
{
	SET( polygon_mode, mode );
}

static void gl_PolygonOffset( GLfloat factor, GLfloat units )
{
	SET( offset_factor, factor );
	SET( offset_units, units );
}

static void gl_Viewport( GLint x, GLint y, GLsizei w, GLsizei h )
{
	SET( viewport[0], x );
	SET( viewport[1], y );
	SET( viewport[2], w );
	SET( viewport[3], h );
	viewport_set = true;
}

static void gl_Scissor( GLint x, GLint y, GLsizei w, GLsizei h )
{
	SET( scissor[0], x );
	SET( scissor[1], y );
	SET( scissor[2], w );
	SET( scissor[3], h );
}

static void gl_AlphaFunc( GLenum func, GLclampf ref )
{
	SET( alpha_func, func );
	SET( alpha_ref, ref );
}

static void gl_ClearColor( GLclampf r, GLclampf g, GLclampf b, GLclampf a )
{
	clear_color[0] = r;
	clear_color[1] = g;
	clear_color[2] = b;
	clear_color[3] = a;
}

static void gl_StencilFunc( GLenum func, GLint ref, GLuint mask )
{
	SET( stencil_func, func );
	SET( stencil_ref, ref );
	SET( stencil_vmask, mask );
}

static void gl_StencilOp( GLenum fail, GLenum zfail, GLenum zpass )
{
	SET( stencil_fail, fail );
	SET( stencil_zfail, zfail );
	SET( stencil_zpass, zpass );
}

static void gl_StencilMask( GLuint mask )
{
	SET( stencil_wmask, mask );
}

static void fog_param( GLenum pname, const float *v )
{
	switch( pname )
	{
	case GL_FOG_MODE: SET( fog_mode, (GLenum)v[0] ); break;
	case GL_FOG_DENSITY: SET( fog_density, v[0] ); break;
	case GL_FOG_START: SET( fog_start, v[0] ); break;
	case GL_FOG_END: SET( fog_end, v[0] ); break;
	case GL_FOG_COLOR:
		for( int i = 0; i < 4; i++ )
			SET( fog_color[i], v[i] );
		break;
	}
}

static void gl_Fogf( GLenum pname, GLfloat param )
{
	fog_param( pname, &param );
}

static void gl_Fogfv( GLenum pname, const GLfloat *params )
{
	fog_param( pname, params );
}

static void gl_Fogi( GLenum pname, GLint param )
{
	float f = (float)param;
	fog_param( pname, &f );
}

// GL_COMBINE_ARB draws as GL_MODULATE and its parameters are ignored: ref_gl uses it only when it
// draws with GL_ARB_vertex_buffer_object, which isn't offered
static void tex_env( GLenum target, GLenum pname, const float *v )
{
	if( target == GL_TEXTURE_ENV && pname == GL_TEXTURE_ENV_MODE )
		SET( env_mode[active_unit], (GLenum)v[0] );
}

static void gl_TexEnvf( GLenum target, GLenum pname, GLfloat param )
{
	tex_env( target, pname, &param );
}

static void gl_TexEnvfv( GLenum target, GLenum pname, const GLfloat *params )
{
	tex_env( target, pname, params );
}

static void gl_TexEnvi( GLenum target, GLenum pname, GLint param )
{
	float f = (float)param;
	tex_env( target, pname, &f );
}

static void gl_PointSize( GLfloat size )
{
	SET( point_size, size );
}

static void gl_ActiveTexture( GLenum unit )
{
	int u = (int)unit - GL_TEXTURE0_ARB;

	if( u >= 0 && u < MAX_UNITS )
		active_unit = u;
}

static void gl_ClientActiveTexture( GLenum unit )
{
	int u = (int)unit - GL_TEXTURE0_ARB;

	if( u >= 0 && u < MAX_UNITS )
		client_unit = u;
}

// nothing to do for these
static void gl_Hint( GLenum target, GLenum mode )
{
}

static void gl_ShadeModel( GLenum mode )
{
}

static void gl_LineWidth( GLfloat width )
{
}

static void gl_DrawBuffer( GLenum mode )
{
}

static void gl_TexGeni( GLenum coord, GLenum pname, GLint param )
{
}

static void gl_Normal3fv( const GLfloat *v )
{
}

static GLenum gl_GetError( void )
{
	return GL_NO_ERROR;
}

static const GLubyte *gl_GetString( GLenum name )
{
	switch( name )
	{
	case GL_VENDOR: return (const GLubyte *)"Xash3D FWGS";
	case GL_RENDERER: return (const GLubyte *)renderer_name;
	case GL_VERSION: return (const GLubyte *)"1.1 Metal";
	case GL_EXTENSIONS: return (const GLubyte *)"GL_ARB_multitexture GL_ARB_texture_non_power_of_two "
		"GL_EXT_texture_edge_clamp GL_EXT_texture_filter_anisotropic";
	}
	return (const GLubyte *)"";
}

static void gl_GetIntegerv( GLenum pname, GLint *v )
{
	static reported_t reported;

	switch( pname )
	{
	case GL_MAX_TEXTURE_SIZE: *v = MAX_TEXTURE_SIZE; return;
	case GL_MAX_TEXTURE_UNITS_ARB:
	case GL_MAX_TEXTURE_IMAGE_UNITS_ARB:
	case GL_MAX_TEXTURE_COORDS_ARB: *v = MAX_UNITS; return;
	case GL_MAJOR_VERSION:
	case GL_MINOR_VERSION:
	case GL_NUM_EXTENSIONS: *v = 0; return; // not in OpenGL 1.1, ref_gl reads GL_VERSION
	case GL_VIEWPORT: memcpy( v, gs.viewport, sizeof( gs.viewport )); return;
	case GL_MAX_SAMPLES: *v = 0; return;
	}

	// OpenGL leaves the caller's value as it was on a name it doesn't know
	if( first_report( &reported, pname ))
		LOG( S_ERROR "%s: unknown 0x%x\n", __func__, pname );
}

static void gl_GetFloatv( GLenum pname, GLfloat *v )
{
	switch( pname )
	{
	case GL_MODELVIEW_MATRIX: memcpy( v, gs.mv, sizeof( gs.mv )); return;
	case GL_PROJECTION_MATRIX: memcpy( v, gs.proj, sizeof( gs.proj )); return;
	case GL_TEXTURE_MATRIX: memcpy( v, gs.texm[active_unit], sizeof( gs.texm[0] )); return;
	case GL_FOG_COLOR: memcpy( v, gs.fog_color, sizeof( gs.fog_color )); return;
	case GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT: *v = MAX_ANISOTROPY; return;
	case GL_VIEWPORT:
		for( int k = 0; k < 4; k++ )
			v[k] = (float)gs.viewport[k];
		return;
	}

	GLint i[4] = { INT_MIN };

	gl_GetIntegerv( pname, i );
	if( i[0] != INT_MIN )
		*v = (float)i[0];
}

/*
==============================================================================

Textures

==============================================================================
*/
static mtex_t *get_texture( GLuint name, bool create )
{
	if( name >= (GLuint)num_textures )
	{
		if( !create )
			return NULL;

		int n = num_textures ? num_textures : GROW_BY;
		while( n <= (int)name )
			n *= 2;

		mtex_t **p = realloc( textures, sizeof( *textures ) * n );

		if( !p )
		{
			alloc_failed( __func__, sizeof( *textures ) * n );
			return NULL;
		}
		textures = p;
		memset( textures + num_textures, 0, sizeof( *textures ) * ( n - num_textures ));
		num_textures = n;
	}

	if( !textures[name] && create )
	{
		mtex_t *t = calloc( 1, sizeof( *t ));

		if( !t )
		{
			alloc_failed( __func__, sizeof( *t ));
			return NULL;
		}
		t->min_filter = GL_NEAREST_MIPMAP_LINEAR;
		t->mag_filter = GL_LINEAR;
		t->wrap_s = t->wrap_t = GL_REPEAT;
		t->aniso = 1.0f;
		t->format = TEXF_COLOR | TEXF_ALPHA;
		textures[name] = t;
	}

	return textures[name];
}

static mtex_t *bound_texture( void )
{
	return get_texture( gs.bound[active_unit], true );
}

// a texture bound to a unit changed in a way the encoder has to see
static void texture_changed( mtex_t *t )
{
	for( int u = 0; u < MAX_UNITS; u++ )
	{
		if( get_texture( gs.bound[u], false ) == t )
			dirty = true;
	}
}

static void free_texture_data( mtex_t *t )
{
	for( int i = 0; i < MAX_LEVELS; i++ )
	{
		free( t->data[i] );
		t->data[i] = NULL;
	}
}

static void gl_GenTextures( GLsizei n, GLuint *names )
{
	GLuint next = 1;

	for( GLsizei i = 0; i < n; i++ )
	{
		while( get_texture( next, false ))
			next++;
		get_texture( next, true );
		names[i] = next++;
	}
}

static void gl_DeleteTextures( GLsizei n, const GLuint *names )
{
	for( GLsizei i = 0; i < n; i++ )
	{
		mtex_t *t = get_texture( names[i], false );

		if( !t )
			continue;

		texture_changed( t );
		for( int u = 0; u < MAX_UNITS; u++ )
		{
			if( gs.bound[u] == names[i] )
				gs.bound[u] = 0;
		}
		free_texture_data( t );
		t->tex = nil;
		t->sampler = nil;
		free( t );
		textures[names[i]] = NULL;
	}
}

static GLboolean gl_IsTexture( GLuint name )
{
	return get_texture( name, false ) != NULL;
}

// 1D textures are 2D textures one texel high, a texture unit has one binding for both
static bool texture_target( GLenum target )
{
	return target == GL_TEXTURE_2D || target == GL_TEXTURE_1D;
}

static void gl_BindTexture( GLenum target, GLuint name )
{
	if( !texture_target( target ))
		return; // other kinds aren't offered

	get_texture( name, true );
	SET( bound[active_unit], name );
}

static void tex_parameter( GLenum target, GLenum pname, float v )
{
	if( !texture_target( target ))
		return;

	mtex_t *t = bound_texture();

	if( !t )
		return;

	switch( pname )
	{
	case GL_TEXTURE_MIN_FILTER: t->min_filter = (GLenum)v; break;
	case GL_TEXTURE_MAG_FILTER: t->mag_filter = (GLenum)v; break;
	case GL_TEXTURE_WRAP_S: t->wrap_s = (GLenum)v; break;
	case GL_TEXTURE_WRAP_T: t->wrap_t = (GLenum)v; break;
	case GL_TEXTURE_MAX_ANISOTROPY_EXT: t->aniso = v; break;
	default: return;
	}
	t->sampler = nil;
	texture_changed( t );
}

static void gl_TexParameteri( GLenum target, GLenum pname, GLint param )
{
	tex_parameter( target, pname, (float)param );
}

static void gl_TexParameterf( GLenum target, GLenum pname, GLfloat param )
{
	tex_parameter( target, pname, param );
}

static void gl_TexParameterfv( GLenum target, GLenum pname, const GLfloat *params )
{
	tex_parameter( target, pname, params[0] );
}

// the TEXF_ bits of an internal format
static int base_format( GLint internalformat )
{
	switch( internalformat )
	{
	case 1:
	case GL_LUMINANCE:
	case GL_LUMINANCE8: return TEXF_COLOR | TEXF_LUMINANCE;
	case 2:
	case GL_LUMINANCE_ALPHA:
	case GL_LUMINANCE8_ALPHA8: return TEXF_COLOR | TEXF_ALPHA | TEXF_LUMINANCE;
	case GL_INTENSITY:
	case GL_INTENSITY8: return TEXF_COLOR | TEXF_ALPHA | TEXF_INTENSITY | TEXF_LUMINANCE;
	case GL_ALPHA:
	case GL_ALPHA8: return TEXF_ALPHA;
	case 3:
	case GL_RGB:
	case GL_RGB5:
	case GL_RGB8: return TEXF_COLOR;
	}
	return TEXF_COLOR | TEXF_ALPHA;
}

// copies OpenGL pixel data into RGBA for a texture of the given TEXF_ format, see texenv() in
// the shader; returns false for data it can't read
static bool convert_pixels( uint8_t *dst, const void *src, int w, int h, GLenum format, GLenum type, int texf )
{
	if( type != GL_UNSIGNED_BYTE )
		return false;

	int bpp;
	switch( format )
	{
	case GL_RGBA:
	case GL_BGRA: bpp = 4; break;
	case GL_RGB:
	case GL_BGR: bpp = 3; break;
	case GL_LUMINANCE_ALPHA: bpp = 2; break;
	case GL_LUMINANCE:
	case GL_ALPHA: bpp = 1; break;
	default: return false;
	}

	size_t stride = (size_t)w * bpp;
	stride = ( stride + PIXEL_ALIGN - 1 ) / PIXEL_ALIGN * PIXEL_ALIGN;

	for( int y = 0; y < h; y++ )
	{
		const uint8_t *srow = (const uint8_t *)src + stride * y;
		uint8_t *drow = dst + (size_t)w * 4 * y;

		for( int x = 0; x < w; x++ )
		{
			const uint8_t *s = &srow[x * bpp];
			uint8_t *d = &drow[x * 4];
			uint8_t r, g, b, a;

			switch( format )
			{
			case GL_RGBA:
				r = s[0];
				g = s[1];
				b = s[2];
				a = s[3];
				break;
			case GL_BGRA:
				r = s[2];
				g = s[1];
				b = s[0];
				a = s[3];
				break;
			case GL_RGB:
				r = s[0];
				g = s[1];
				b = s[2];
				a = 255;
				break;
			case GL_BGR:
				r = s[2];
				g = s[1];
				b = s[0];
				a = 255;
				break;
			case GL_LUMINANCE_ALPHA:
				r = g = b = s[0];
				a = s[1];
				break;
			case GL_LUMINANCE:
				r = g = b = s[0];
				a = 255;
				break;
			default: // GL_ALPHA
				r = g = b = 0;
				a = s[0];
				break;
			}

			if( texf & TEXF_INTENSITY )
				d[0] = d[1] = d[2] = d[3] = r;
			else if( !( texf & TEXF_COLOR ))
			{
				d[0] = d[1] = d[2] = 255;
				d[3] = a;
			}
			else
			{
				// OpenGL makes the luminance of a color from its red
				d[0] = r;
				d[1] = ( texf & TEXF_LUMINANCE ) ? r : g;
				d[2] = ( texf & TEXF_LUMINANCE ) ? r : b;
				d[3] = ( texf & TEXF_ALPHA ) ? a : 255;
			}
		}
	}
	return true;
}

static void upload_level( mtex_t *t, int level, int x, int y, int w, int h, const uint8_t *rgba )
{
	[t->tex replaceRegion:MTLRegionMake2D( x, y, w, h ) mipmapLevel:level withBytes:rgba bytesPerRow:(NSUInteger)w * 4];
}

static id<MTLTexture> new_texture( int width, int height, int levels )
{
	id<MTLTexture> tex;

	@autoreleasepool
	{
		MTLTextureDescriptor *desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
			width:width height:height mipmapped:levels > 1];

		desc.mipmapLevelCount = levels;
		desc.usage = MTLTextureUsageShaderRead;
		desc.storageMode = tex_storage;
		tex = [device newTextureWithDescriptor:desc];
	}
	if( !tex )
		alloc_failed( __func__, (size_t)width * height * 4 );
	return tex;
}

// makes the Metal texture from the levels given so far
static void realize_texture( mtex_t *t )
{
	if( t->tex || !t->data[0] )
		return;

	int levels;
	for( levels = 1; levels < MAX_LEVELS && t->data[levels]; levels++ )
	{
		if( t->dw[levels] != Q_max( 1, t->dw[0] >> levels ) || t->dh[levels] != Q_max( 1, t->dh[0] >> levels ))
			break;
	}

	t->tex = new_texture( t->dw[0], t->dh[0], levels );
	if( !t->tex )
		return; // the levels wait for the next try
	t->width = t->dw[0];
	t->height = t->dh[0];
	t->levels = levels;
	t->sampler = nil;
	t->used = 0;

	for( int i = 0; i < levels; i++ )
		upload_level( t, i, 0, 0, t->dw[i], t->dh[i], t->data[i] );
	free_texture_data( t );
}

/*
====================
orphan_texture

call before an update of t: when a draw that may not have run yet (collected, encoded or on the GPU)
samples t, t gets a new Metal texture with the same contents, so the update doesn't reach that draw:
it keeps the old one, bound on its encoder and retained by its command buffer. skip: a level the
update replaces whole, which isn't copied
====================
*/
static void orphan_texture( mtex_t *t, int skip )
{
	if( t->used <= atomic_load( &done_serial ))
		return;

	id<MTLTexture> tex = new_texture( t->width, t->height, t->levels );

	if( !tex )
		return;

	size_t size = (size_t)t->width * t->height * 4;
	uint8_t *buf = malloc( size );

	if( !buf )
	{
		alloc_failed( __func__, size );
		return;
	}

	for( int i = 0; i < t->levels; i++ )
	{
		int w = Q_max( 1, t->width >> i ), h = Q_max( 1, t->height >> i );

		if( i == skip )
			continue;
		[t->tex getBytes:buf bytesPerRow:(NSUInteger)w * 4 fromRegion:MTLRegionMake2D( 0, 0, w, h ) mipmapLevel:i];
		[tex replaceRegion:MTLRegionMake2D( 0, 0, w, h ) mipmapLevel:i withBytes:buf bytesPerRow:(NSUInteger)w * 4];
	}
	free( buf );

	t->tex = tex;
	t->used = 0;
	texture_changed( t );
}

// a realized texture gets more levels: the old ones are copied over
static void grow_levels( mtex_t *t )
{
	id<MTLTexture> old = t->tex;

	for( int i = 0; i < t->levels && i < MAX_LEVELS; i++ )
	{
		int w = Q_max( 1, t->width >> i ), h = Q_max( 1, t->height >> i );

		if( t->data[i] )
			continue; // a newer copy is waiting
		t->data[i] = malloc( (size_t)w * h * 4 );
		if( !t->data[i] )
		{
			alloc_failed( __func__, (size_t)w * h * 4 );
			free_texture_data( t ); // the texture keeps the levels it had
			return;
		}
		t->dw[i] = w;
		t->dh[i] = h;
		[old getBytes:t->data[i] bytesPerRow:(NSUInteger)w * 4 fromRegion:MTLRegionMake2D( 0, 0, w, h ) mipmapLevel:i];
	}
	t->tex = nil;
	realize_texture( t );
	texture_changed( t );
}

static void gl_TexImage2D( GLenum target, GLint level, GLint internalformat, GLsizei w, GLsizei h, GLint border,
	GLenum format, GLenum type, const GLvoid *pixels )
{
	static reported_t reported;

	if( target != GL_TEXTURE_2D || level < 0 || level >= MAX_LEVELS || w <= 0 || h <= 0 )
		return;

	mtex_t *t = bound_texture();

	if( !t )
		return;

	int texf = base_format( internalformat );
	uint8_t *rgba = calloc( 1, (size_t)w * h * 4 );

	if( !rgba )
	{
		alloc_failed( __func__, (size_t)w * h * 4 );
		return;
	}

	if( pixels && !convert_pixels( rgba, pixels, w, h, format, type, texf ))
	{
		if( first_report( &reported, ((uint64_t)format << 32 ) | type ))
			LOG( S_ERROR "%s: can't read format 0x%x type 0x%x\n", __func__, format, type );
		free( rgba );
		return;
	}

	if( t->tex )
	{
		int lw = Q_max( 1, t->width >> level ), lh = Q_max( 1, t->height >> level );

		if( texf == t->format && level < t->levels && w == lw && h == lh )
		{
			// the same texture again: updated in place, or in a copy, see orphan_texture
			orphan_texture( t, level );
			upload_level( t, level, 0, 0, w, h, rgba );
			free( rgba );
			return;
		}

		if( level == 0 )
		{
			// a new texture under the old name
			t->tex = nil;
			free_texture_data( t );
			texture_changed( t );
		}
		else if( texf == t->format && w == lw && h == lh )
		{
			// one more level of the same texture
			free( t->data[level] );
			t->data[level] = rgba;
			t->dw[level] = w;
			t->dh[level] = h;
			grow_levels( t );
			return;
		}
		else
		{
			free( rgba );
			return;
		}
	}

	t->format = texf;
	free( t->data[level] );
	t->data[level] = rgba;
	t->dw[level] = w;
	t->dh[level] = h;
	texture_changed( t );
}

static void gl_TexSubImage2D( GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h,
	GLenum format, GLenum type, const GLvoid *pixels )
{
	static reported_t reported;

	if( target != GL_TEXTURE_2D || !pixels || w <= 0 || h <= 0 )
		return;

	mtex_t *t = bound_texture();

	if( !t )
		return;
	if( !t->tex )
	{
		realize_texture( t );
		texture_changed( t );
	}
	if( !t->tex || level < 0 || level >= t->levels )
		return;

	int lw = Q_max( 1, t->width >> level ), lh = Q_max( 1, t->height >> level );

	// outside the level: GL_INVALID_VALUE
	if( x < 0 || y < 0 || x > lw - w || y > lh - h )
		return;

	uint8_t *rgba = malloc( (size_t)w * h * 4 );

	if( !rgba )
	{
		alloc_failed( __func__, (size_t)w * h * 4 );
		return;
	}

	if( convert_pixels( rgba, pixels, w, h, format, type, t->format ))
	{
		orphan_texture( t, x == 0 && y == 0 && w == lw && h == lh ? level : -1 );
		upload_level( t, level, x, y, w, h, rgba );
	}
	else if( first_report( &reported, ((uint64_t)format << 32 ) | type ))
		LOG( S_ERROR "%s: can't read format 0x%x type 0x%x\n", __func__, format, type );
	free( rgba );
}

// ref_gl makes a texture one texel high a 1D texture: it's a 2D texture here, as in gnm_shim
static void gl_TexImage1D( GLenum target, GLint level, GLint internalformat, GLsizei w, GLint border,
	GLenum format, GLenum type, const GLvoid *pixels )
{
	if( target == GL_TEXTURE_1D )
		gl_TexImage2D( GL_TEXTURE_2D, level, internalformat, w, 1, border, format, type, pixels );
}

static void gl_TexSubImage1D( GLenum target, GLint level, GLint x, GLsizei w, GLenum format, GLenum type,
	const GLvoid *pixels )
{
	if( target == GL_TEXTURE_1D )
		gl_TexSubImage2D( GL_TEXTURE_2D, level, x, 0, w, 1, format, type, pixels );
}

static MTLSamplerAddressMode address_mode( GLenum wrap )
{
	switch( wrap )
	{
	case GL_CLAMP:
	case GL_CLAMP_TO_EDGE: return MTLSamplerAddressModeClampToEdge;
	case GL_CLAMP_TO_BORDER: return MTLSamplerAddressModeClampToZero;
	case GL_MIRRORED_REPEAT: return MTLSamplerAddressModeMirrorRepeat;
	}
	return MTLSamplerAddressModeRepeat;
}

static id<MTLSamplerState> texture_sampler( mtex_t *t )
{
	bool mips = t->levels > 1;
	int min = t->min_filter, mag = t->mag_filter;
	int aniso = Q_min( 16, Q_max( 1, (int)t->aniso ));

	if( t->sampler )
		return t->sampler;

	// the OpenGL values fit in 16 bits: 0x2600 .. 0x2703 for filters, 0x2900 .. 0x8370 for wraps
	NSNumber *key = @((uint64_t)( min & 0xffff ) | ((uint64_t)( mag & 0xffff ) << 16 ) | ((uint64_t)address_mode( t->wrap_s ) << 32 )
		| ((uint64_t)address_mode( t->wrap_t ) << 36 ) | ((uint64_t)aniso << 40 ) | ((uint64_t)mips << 48 ));
	id<MTLSamplerState> s = samplers[key];

	if( !s )
	{
		@autoreleasepool
		{
			MTLSamplerDescriptor *d = [MTLSamplerDescriptor new];

			d.magFilter = mag == GL_NEAREST ? MTLSamplerMinMagFilterNearest : MTLSamplerMinMagFilterLinear;
			d.minFilter = ( min == GL_NEAREST || min == GL_NEAREST_MIPMAP_NEAREST || min == GL_NEAREST_MIPMAP_LINEAR )
				? MTLSamplerMinMagFilterNearest : MTLSamplerMinMagFilterLinear;
			if( !mips || min == GL_NEAREST || min == GL_LINEAR )
				d.mipFilter = MTLSamplerMipFilterNotMipmapped;
			else if( min == GL_NEAREST_MIPMAP_NEAREST || min == GL_LINEAR_MIPMAP_NEAREST )
				d.mipFilter = MTLSamplerMipFilterNearest;
			else
				d.mipFilter = MTLSamplerMipFilterLinear;
			d.sAddressMode = address_mode( t->wrap_s );
			d.tAddressMode = address_mode( t->wrap_t );
			d.maxAnisotropy = aniso;
			s = [device newSamplerStateWithDescriptor:d];
		}
		samplers[key] = s;
	}
	t->sampler = s;
	return s;
}

/*
==============================================================================

Metal states

==============================================================================
*/
static int blend_index( GLenum f )
{
	switch( f )
	{
	case GL_ZERO: return 0;
	case GL_ONE: return 1;
	case GL_SRC_COLOR: return 2;
	case GL_ONE_MINUS_SRC_COLOR: return 3;
	case GL_SRC_ALPHA: return 4;
	case GL_ONE_MINUS_SRC_ALPHA: return 5;
	case GL_DST_ALPHA: return 6;
	case GL_ONE_MINUS_DST_ALPHA: return 7;
	case GL_DST_COLOR: return 8;
	case GL_ONE_MINUS_DST_COLOR: return 9;
	case GL_SRC_ALPHA_SATURATE: return 10;
	}
	return 1;
}

static const MTLBlendFactor blend_factors[] =
{
	MTLBlendFactorZero, MTLBlendFactorOne, MTLBlendFactorSourceColor, MTLBlendFactorOneMinusSourceColor,
	MTLBlendFactorSourceAlpha, MTLBlendFactorOneMinusSourceAlpha, MTLBlendFactorDestinationAlpha,
	MTLBlendFactorOneMinusDestinationAlpha, MTLBlendFactorDestinationColor, MTLBlendFactorOneMinusDestinationColor,
	MTLBlendFactorSourceAlphaSaturated,
};

static MTLColorWriteMask write_mask( const bool *m )
{
	return ( m[0] ? MTLColorWriteMaskRed : 0 ) | ( m[1] ? MTLColorWriteMaskGreen : 0 )
		| ( m[2] ? MTLColorWriteMaskBlue : 0 ) | ( m[3] ? MTLColorWriteMaskAlpha : 0 );
}

// clear: the pipeline of the clear rectangle instead of the fixed function one
static id<MTLRenderPipelineState> pipeline_for( bool blend, int src, int dst, MTLColorWriteMask mask, bool clear )
{
	static reported_t reported;
	int key = ( clear << 13 ) | ( mask << 9 ) | ( blend ? ( 1 + src * 11 + dst ) : 0 );
	id<MTLRenderPipelineState> p = pipelines[@( key )];

	if( p )
		return p;

	@autoreleasepool
	{
		MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
		NSError *err = nil;

		d.vertexFunction = clear ? clear_vs : ff_vs;
		d.fragmentFunction = clear ? clear_fs : ff_fs;
		if( !clear )
			d.vertexDescriptor = vdesc;
		d.colorAttachments[0].pixelFormat = COLOR_FORMAT;
		d.colorAttachments[0].writeMask = mask;
		if( blend )
		{
			d.colorAttachments[0].blendingEnabled = YES;
			d.colorAttachments[0].sourceRGBBlendFactor = d.colorAttachments[0].sourceAlphaBlendFactor = blend_factors[src];
			d.colorAttachments[0].destinationRGBBlendFactor = d.colorAttachments[0].destinationAlphaBlendFactor = blend_factors[dst];
		}
		d.depthAttachmentPixelFormat = DEPTH_FORMAT;
		d.stencilAttachmentPixelFormat = DEPTH_FORMAT;
		p = [device newRenderPipelineStateWithDescriptor:d error:&err];
		if( !p && first_report( &reported, key ))
			LOG( S_ERROR "%s: can't make a pipeline: %s\n", __func__, err.localizedDescription.UTF8String );
	}

	if( p )
		pipelines[@( key )] = p;
	return p;
}

static MTLStencilOperation stencil_op( GLenum op )
{
	switch( op )
	{
	case GL_ZERO: return MTLStencilOperationZero;
	case GL_REPLACE: return MTLStencilOperationReplace;
	case GL_INCR: return MTLStencilOperationIncrementClamp;
	case GL_DECR: return MTLStencilOperationDecrementClamp;
	case GL_INVERT: return MTLStencilOperationInvert;
	case GL_INCR_WRAP: return MTLStencilOperationIncrementWrap;
	case GL_DECR_WRAP: return MTLStencilOperationDecrementWrap;
	}
	return MTLStencilOperationKeep;
}

static MTLCompareFunction compare_func( GLenum f )
{
	if( f < GL_NEVER || f > GL_ALWAYS )
		return MTLCompareFunctionAlways;
	return (MTLCompareFunction)( f - GL_NEVER ); // the same order in both
}

static id<MTLDepthStencilState> depth_state_for( bool test, GLenum func, bool write, bool stencil, GLenum sfunc,
	GLuint vmask, GLuint wmask, GLenum sfail, GLenum zfail, GLenum zpass )
{
	uint64_t key = (uint64_t)test | ((uint64_t)write << 1 ) | ((uint64_t)( func & 7 ) << 2 ) | ((uint64_t)stencil << 5 );

	if( stencil )
	{
		key |= ((uint64_t)( sfunc & 7 ) << 6 ) | ((uint64_t)( vmask & 0xff ) << 9 ) | ((uint64_t)( wmask & 0xff ) << 17 )
			| ((uint64_t)stencil_op( sfail ) << 25 ) | ((uint64_t)stencil_op( zfail ) << 29 ) | ((uint64_t)stencil_op( zpass ) << 33 );
	}

	id<MTLDepthStencilState> s = depth_states[@( key )];

	if( s )
		return s;

	@autoreleasepool
	{
		MTLDepthStencilDescriptor *d = [MTLDepthStencilDescriptor new];

		// with the test off OpenGL doesn't write the depth either
		d.depthCompareFunction = test ? compare_func( func ) : MTLCompareFunctionAlways;
		d.depthWriteEnabled = test && write;
		if( stencil )
		{
			MTLStencilDescriptor *sd = [MTLStencilDescriptor new];

			sd.stencilCompareFunction = compare_func( sfunc );
			sd.stencilFailureOperation = stencil_op( sfail );
			sd.depthFailureOperation = stencil_op( zfail );
			sd.depthStencilPassOperation = stencil_op( zpass );
			sd.readMask = vmask & 0xff;
			sd.writeMask = wmask & 0xff;
			d.frontFaceStencil = sd;
			d.backFaceStencil = sd;
		}
		s = [device newDepthStencilStateWithDescriptor:d];
	}

	depth_states[@( key )] = s;
	return s;
}

/*
==============================================================================

Frame

==============================================================================
*/
static void arena_reset( arena_t *a )
{
	a->cur = 0;
	a->used = 0;
}

// whether n more elements fit in the current buffer. When they don't, arena_alloc takes another
// one, so a draw that uses the current buffer has to be finished first
static bool arena_fits( arena_t *a, size_t n )
{
	return a->cur < (int)a->bufs.count && a->used + n <= a->bufs[a->cur].length / a->elem;
}

static void *arena_alloc( arena_t *a, size_t n, id<MTLBuffer> __strong *buf, size_t *first )
{
	if( !arena_fits( a, n ))
	{
		if( a->cur < (int)a->bufs.count && a->used )
			a->cur++;
		a->used = 0;
		while( a->cur < (int)a->bufs.count && a->bufs[a->cur].length / a->elem < n )
			a->cur++;
		if( a->cur >= (int)a->bufs.count )
		{
			size_t count = a->per > n ? a->per : n;
			id<MTLBuffer> b = [device newBufferWithLength:count * a->elem options:MTLResourceStorageModeShared | MTLResourceCPUCacheModeWriteCombined];

			if( !b )
			{
				alloc_failed( __func__, count * a->elem );
				return NULL;
			}
			[a->bufs addObject:b];
			a->cur = (int)a->bufs.count - 1;
		}
	}

	*buf = a->bufs[a->cur];
	*first = a->used;
	a->used += n;
	return (uint8_t *)( *buf ).contents + *first * a->elem;
}

/*
==============================================================================

Pacing

==============================================================================
*/
// frames given to the screen that it hasn't shown yet. The screen reports each frame, shown or
// dropped, but not the ones it held when the window's Space was dragged to another screen in
// Mission Control: two of those would keep every frame after them off the screen for good. So a
// frame it hasn't reported LOST_AFTER after it was given counts as gone, with those after it
static int pace_waiting( void )
{
	pthread_mutex_lock( &pace_lock );
	if( pace.shown < pace.presented && CACurrentMediaTime() - pace.given_at[( pace.shown + 1 ) % GIVEN_RING] > LOST_AFTER )
		pace.shown = pace.presented;
	int n = (int)( pace.presented - pace.shown );
	pthread_mutex_unlock( &pace_lock );
	return n;
}

// whether the window takes frames now. Once it has been on a screen, a window no part of which is
// on one takes none: nextDrawable would stall a second and then stop pacing the game
static bool window_shows( void )
{
	if( MTL_WindowVisible( sdl_view ))
		was_visible = true;
	else if( was_visible )
		return false;
	return true;
}

// takes a frame slot and the target the frame draws into
static bool begin_frame( void )
{
	if( in_frame )
		return true;

	frame_pool = objc_autoreleasePoolPush();
	frame_begin = CACurrentMediaTime();
	dispatch_semaphore_wait( frame_sem, DISPATCH_TIME_FOREVER );
	in_frame = true;
	slot = ( slot + 1 ) % FRAMES;
	arena_reset( &varena[slot] );
	arena_reset( &iarena[slot] );

	// With vsync the drawable was taken when the frame before was given to the screen, see
	// MTL_ShimEndFrame. Without vsync a frame the screen can't take yet isn't shown, as with
	// OpenGL: when two shown frames still wait for the screen, this one goes offscreen instead of
	// waiting for a drawable. So does a frame that gets no drawable (nextDrawable gives up after a
	// second), and with vsync every frame while no part of the window is on a screen.
	bool take = true;

	drawable = nil;
	frame_let_go = 0.0;
	if( ahead_taken )
	{
		CGSize size = layer.drawableSize;

		drawable = ahead;
		ahead = nil;
		ahead_taken = false;
		// a drawable keeps the size it was taken with, and SDL resizes the layer when the engine
		// reads the events, after MTL_ShimEndFrame: then this frame takes a new one
		if( drawable && ( drawable.texture.width != (NSUInteger)size.width || drawable.texture.height != (NSUInteger)size.height ))
			drawable = nil;
		else
		{
			frame_let_go = let_go;
			take = false; // also when the window gave none
		}
	}
	if( take && ( vsync_on ? window_shows() : pace_waiting() < 2 ))
		drawable = [layer nextDrawable];
	if( drawable )
		color_rt = drawable.texture;
	else
	{
		CGSize size = layer.drawableSize;

		if( !offscreen || offscreen.width != (NSUInteger)size.width || offscreen.height != (NSUInteger)size.height )
		{
			MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:COLOR_FORMAT
				width:Q_max( 1, (int)size.width ) height:Q_max( 1, (int)size.height ) mipmapped:NO];

			d.usage = MTLTextureUsageRenderTarget;
			d.storageMode = MTLStorageModePrivate;
			offscreen = [device newTextureWithDescriptor:d];
		}
		color_rt = offscreen;
	}

	fb_width = (int)color_rt.width;
	fb_height = (int)color_rt.height;
	if( !depth_tex || (int)depth_tex.width != fb_width || (int)depth_tex.height != fb_height )
	{
		MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:DEPTH_FORMAT
			width:fb_width height:fb_height mipmapped:NO];

		d.usage = MTLTextureUsageRenderTarget;
		d.storageMode = MTLStorageModePrivate;
		depth_tex = [device newTextureWithDescriptor:d];
	}

	if( !viewport_set )
	{
		gs.viewport[2] = gs.scissor[2] = fb_width;
		gs.viewport[3] = gs.scissor[3] = fb_height;
		viewport_set = true;
	}

	return true;
}

static bool begin_encoder( void )
{
	if( enc )
		return true;
	if( !begin_frame( ))
		return false;

	if( !cmd )
		cmd = [queue commandBuffer];

	MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];

	rp.colorAttachments[0].texture = color_rt;
	rp.colorAttachments[0].storeAction = MTLStoreActionStore;
	if( pending_clear & GL_COLOR_BUFFER_BIT )
	{
		rp.colorAttachments[0].loadAction = MTLLoadActionClear;
		rp.colorAttachments[0].clearColor = MTLClearColorMake( pending_color[0], pending_color[1], pending_color[2], pending_color[3] );
	}
	else if( restart_load )
		rp.colorAttachments[0].loadAction = MTLLoadActionLoad;
	else
	{
		// black where the frame draws nothing: ref_gl clears only with gl_clear 1, and with
		// DontCare those pixels show what the GPU's tile memory held
		rp.colorAttachments[0].loadAction = MTLLoadActionClear;
		rp.colorAttachments[0].clearColor = MTLClearColorMake( 0.0, 0.0, 0.0, 1.0 );
	}

	rp.depthAttachment.texture = depth_tex;
	rp.depthAttachment.storeAction = MTLStoreActionUnknown;
	rp.depthAttachment.loadAction = ( restart_load && !( pending_clear & GL_DEPTH_BUFFER_BIT )) ? MTLLoadActionLoad : MTLLoadActionClear;
	rp.depthAttachment.clearDepth = CLEAR_DEPTH;
	rp.stencilAttachment.texture = depth_tex;
	rp.stencilAttachment.storeAction = MTLStoreActionUnknown;
	rp.stencilAttachment.loadAction = ( restart_load && !( pending_clear & GL_STENCIL_BUFFER_BIT )) ? MTLLoadActionLoad : MTLLoadActionClear;
	rp.stencilAttachment.clearStencil = CLEAR_STENCIL;

	enc = [cmd renderCommandEncoderWithDescriptor:rp];
	pending_clear = 0;
	restart_load = false;
	dirty = true;
	vbuf_bound = false;
	last_pipeline = nil;
	last_depth = nil;
	for( int u = 0; u < MAX_UNITS; u++ )
	{
		last_tex[u] = nil;
		last_sampler[u] = nil;
	}
	return true;
}

static void flush_batch( void )
{
	if( !bidx_count || !enc )
	{
		bidx_count = 0;
		return;
	}

	id<MTLBuffer> ib;
	size_t first;
	uint32_t *dst = arena_alloc( &iarena[slot], bidx_count, &ib, &first );

	if( !dst )
	{
		bidx_count = 0; // the draws are lost, alloc_failed said so
		return;
	}
	memcpy( dst, bidx, bidx_count * sizeof( *bidx ));
	[enc drawIndexedPrimitives:bprim indexCount:bidx_count indexType:MTLIndexTypeUInt32 indexBuffer:ib indexBufferOffset:first * sizeof( *bidx )];
	bidx_count = 0;
}

// keep: the depth and stencil are needed after this (a commit in the middle of a frame)
static void end_encoder( bool keep )
{
	if( !enc )
		return;

	flush_batch();
	[enc setDepthStoreAction:keep ? MTLStoreActionStore : MTLStoreActionDontCare];
	[enc setStencilStoreAction:keep ? MTLStoreActionStore : MTLStoreActionDontCare];
	[enc endEncoding];
	enc = nil;
}

// runs what was drawn so far and waits for it, the frame goes on afterwards
static void commit_and_wait( void )
{
	if( pending_clear )
		begin_encoder();
	end_encoder( true );
	if( cmd )
	{
		uint64_t serial = cmd_serial++;

		[cmd commit];
		[cmd waitUntilCompleted];
		atomic_store( &done_serial, serial );
		cmd = nil;
		restart_load = true;
	}
}

/*
==============================================================================

Drawing

==============================================================================
*/
static int env_code( int u )
{
	switch( gs.env_mode[u] )
	{
	case GL_REPLACE: return 2;
	case GL_DECAL: return 3;
	case GL_ADD: return 4;
	}
	return 1;
}

// the scissor within the target, in Metal's rows that count from the top; false when it leaves
// nothing of the target, which Metal can't be given
static bool scissor_rect( MTLScissorRect *sr )
{
	*sr = (MTLScissorRect){ 0, 0, (NSUInteger)fb_width, (NSUInteger)fb_height };
	if( !gs.scissor_test )
		return true;

	int x0 = Q_max( 0, gs.scissor[0] ), y0 = Q_max( 0, fb_height - ( gs.scissor[1] + gs.scissor[3] ));
	int x1 = Q_min( fb_width, gs.scissor[0] + gs.scissor[2] ), y1 = Q_min( fb_height, fb_height - gs.scissor[1] );

	if( x1 <= x0 || y1 <= y0 )
		return false;
	*sr = (MTLScissorRect){ (NSUInteger)x0, (NSUInteger)y0, (NSUInteger)( x1 - x0 ), (NSUInteger)( y1 - y0 ) };
	return true;
}

static void apply_state( void )
{
	dirty = false;

	id<MTLRenderPipelineState> pipe = pipeline_for( gs.blend, blend_index( gs.blend_src ), blend_index( gs.blend_dst ), write_mask( gs.color_mask ), false );
	if( pipe && pipe != last_pipeline )
	{
		[enc setRenderPipelineState:pipe];
		last_pipeline = pipe;
	}

	id<MTLDepthStencilState> ds = depth_state_for( gs.depth_test, gs.depth_func, gs.depth_mask, gs.stencil_test, gs.stencil_func,
		gs.stencil_vmask, gs.stencil_wmask, gs.stencil_fail, gs.stencil_zfail, gs.stencil_zpass );
	if( ds != last_depth )
	{
		[enc setDepthStencilState:ds];
		last_depth = ds;
	}
	if( gs.stencil_test )
		[enc setStencilReferenceValue:(uint32_t)gs.stencil_ref & 0xff];

	if( !gs.cull )
		[enc setCullMode:MTLCullModeNone];
	else
		[enc setCullMode:gs.cull_face == GL_FRONT ? MTLCullModeFront : MTLCullModeBack];
	[enc setFrontFacingWinding:gs.front_face == GL_CW ? MTLWindingClockwise : MTLWindingCounterClockwise];
	[enc setTriangleFillMode:gs.polygon_mode == GL_LINE ? MTLTriangleFillModeLines : MTLTriangleFillModeFill];
	if( gs.poly_offset )
		[enc setDepthBias:gs.offset_units slopeScale:gs.offset_factor clamp:0.0f];
	else
		[enc setDepthBias:0.0f slopeScale:0.0f clamp:0.0f];

	// OpenGL counts from the bottom of the window, Metal from the top
	MTLViewport vp;

	vp.originX = gs.viewport[0];
	vp.originY = fb_height - ( gs.viewport[1] + gs.viewport[3] );
	vp.width = gs.viewport[2];
	vp.height = gs.viewport[3];
	vp.znear = gs.depth_near;
	vp.zfar = gs.depth_far;
	[enc setViewport:vp];

	MTLScissorRect sr;

	scissor_empty = !scissor_rect( &sr );
	if( !scissor_empty )
		[enc setScissorRect:sr];

	simd_float4x4 mv, proj;
	vs_uniforms_t vu;

	memcpy( &mv, gs.mv, sizeof( mv ));
	memcpy( &proj, gs.proj, sizeof( proj ));
	memset( &vu, 0, sizeof( vu ));
	vu.mvp = simd_mul( proj, mv );
	vu.eyez = simd_make_float4( gs.mv[2], gs.mv[6], gs.mv[10], gs.mv[14] );
	vu.point_size = gs.point_size;
	for( int u = 0; u < MAX_UNITS; u++ )
	{
		memcpy( &vu.tex[u], gs.texm[u], sizeof( vu.tex[u] ));
		if( !gs.tex_ident[u] )
			vu.flags |= 1u << u;
	}
	[enc setVertexBytes:&vu length:sizeof( vu ) atIndex:1];

	fs_uniforms_t fu;

	memset( &fu, 0, sizeof( fu ));
	for( int u = 0; u < MAX_UNITS; u++ )
	{
		mtex_t *t = gs.tex2d[u] || gs.tex1d[u] ? get_texture( gs.bound[u], false ) : NULL;
		id<MTLTexture> tex = white;
		id<MTLSamplerState> smp = white_sampler;

		if( t )
			realize_texture( t );

		if( t && t->tex )
		{
			tex = t->tex;
			t->used = cmd_serial;
			smp = texture_sampler( t );
			fu.unit[u].mode = env_code( u );
			fu.unit[u].format = t->format;
		}

		if( tex != last_tex[u] )
		{
			[enc setFragmentTexture:tex atIndex:u];
			last_tex[u] = tex;
		}
		if( smp != last_sampler[u] )
		{
			[enc setFragmentSamplerState:smp atIndex:u];
			last_sampler[u] = smp;
		}
	}

	if( gs.fog )
	{
		fu.fog_mode = gs.fog_mode == GL_LINEAR ? 1 : gs.fog_mode == GL_EXP2 ? 3 : 2;
		fu.fog_color = simd_make_float4( gs.fog_color[0], gs.fog_color[1], gs.fog_color[2], gs.fog_color[3] );
		fu.fog_start = gs.fog_start;
		fu.fog_end = gs.fog_end;
		fu.fog_density = gs.fog_density;
	}
	if( gs.alpha_test )
	{
		fu.alpha_func = (int)( gs.alpha_func - GL_NEVER ) + 1;
		fu.alpha_ref = gs.alpha_ref;
	}
	[enc setFragmentBytes:&fu length:sizeof( fu ) atIndex:0];
}

// how many indices a primitive of n vertices gives, and its Metal type
static size_t prim_indices( GLenum mode, size_t n, MTLPrimitiveType *type )
{
	switch( mode )
	{
	case GL_POINTS: *type = MTLPrimitiveTypePoint; return n;
	case GL_LINES: *type = MTLPrimitiveTypeLine; return n / 2 * 2;
	case GL_LINE_STRIP: *type = MTLPrimitiveTypeLine; return n >= 2 ? ( n - 1 ) * 2 : 0;
	case GL_LINE_LOOP: *type = MTLPrimitiveTypeLine; return n >= 2 ? n * 2 : 0;
	case GL_TRIANGLES: *type = MTLPrimitiveTypeTriangle; return n / 3 * 3;
	case GL_TRIANGLE_STRIP:
	case GL_TRIANGLE_FAN:
	case GL_POLYGON: *type = MTLPrimitiveTypeTriangle; return n >= 3 ? ( n - 2 ) * 3 : 0;
	case GL_QUADS: *type = MTLPrimitiveTypeTriangle; return n / 4 * 6;
	case GL_QUAD_STRIP: *type = MTLPrimitiveTypeTriangle; return n >= 4 ? ( n - 2 ) / 2 * 6 : 0;
	}
	*type = MTLPrimitiveTypeTriangle;
	return 0;
}

// writes the list indices of a primitive; vertex k of it is base + ( map ? map[k] : k )
static void write_indices( uint32_t *out, GLenum mode, size_t n, uint32_t base, const uint32_t *map )
{
#define V( k ) ( base + ( map ? map[k] : (uint32_t)( k )))
	size_t i, o = 0;

	switch( mode )
	{
	case GL_POINTS:
	case GL_LINES:
	case GL_TRIANGLES:
	{
		MTLPrimitiveType t;
		size_t count = prim_indices( mode, n, &t );
		for( i = 0; i < count; i++ )
			out[o++] = V( i );
		break;
	}
	case GL_LINE_STRIP:
	case GL_LINE_LOOP:
		for( i = 1; i < n; i++ )
		{
			out[o++] = V( i - 1 );
			out[o++] = V( i );
		}
		if( mode == GL_LINE_LOOP && n >= 2 )
		{
			out[o++] = V( n - 1 );
			out[o++] = V( 0 );
		}
		break;
	case GL_TRIANGLE_STRIP:
		for( i = 2; i < n; i++ )
		{
			// every other triangle turned around, so they all face the same way
			if( i & 1 )
			{
				out[o++] = V( i - 1 );
				out[o++] = V( i - 2 );
			}
			else
			{
				out[o++] = V( i - 2 );
				out[o++] = V( i - 1 );
			}
			out[o++] = V( i );
		}
		break;
	case GL_TRIANGLE_FAN:
	case GL_POLYGON:
		for( i = 2; i < n; i++ )
		{
			out[o++] = V( 0 );
			out[o++] = V( i - 1 );
			out[o++] = V( i );
		}
		break;
	case GL_QUADS:
		for( i = 0; i + 3 < n; i += 4 )
		{
			out[o++] = V( i );
			out[o++] = V( i + 1 );
			out[o++] = V( i + 2 );
			out[o++] = V( i );
			out[o++] = V( i + 2 );
			out[o++] = V( i + 3 );
		}
		break;
	case GL_QUAD_STRIP:
		for( i = 0; i + 3 < n; i += 2 )
		{
			out[o++] = V( i );
			out[o++] = V( i + 1 );
			out[o++] = V( i + 3 );
			out[o++] = V( i );
			out[o++] = V( i + 3 );
			out[o++] = V( i + 2 );
		}
		break;
	}
#undef V
}

// adds a primitive to the draw being collected; with map, its vertex k is verts[map[k]]
static void emit( const vert_t *verts, size_t nverts, GLenum mode, const uint32_t *map, size_t nmap )
{
	MTLPrimitiveType type;
	size_t n = map ? nmap : nverts;
	size_t count = prim_indices( mode, n, &type );

	if( !count || !nverts || ( gs.cull && gs.cull_face == GL_FRONT_AND_BACK && type == MTLPrimitiveTypeTriangle ))
		return;
	if( !begin_encoder( ))
		return;

	if( dirty || type != bprim )
	{
		flush_batch();
		if( dirty )
			apply_state();
		bprim = type;
	}
	if( scissor_empty )
		return;

	id<MTLBuffer> vb;
	size_t first;
	vert_t *dst;

	if( !vbuf_bound || !arena_fits( &varena[slot], nverts ))
	{
		flush_batch();
		dst = arena_alloc( &varena[slot], nverts, &vb, &first );
		if( !dst )
			return;
		[enc setVertexBuffer:vb offset:0 atIndex:0];
		vbuf_bound = true;
	}
	else
		dst = arena_alloc( &varena[slot], nverts, &vb, &first );
	if( !dst )
		return;
	memcpy( dst, verts, nverts * sizeof( *verts ));

	if( bidx_count + count > bidx_cap )
	{
		size_t cap = Q_max( bidx_cap * 2, bidx_count + count + GROW_BY );
		uint32_t *p = realloc( bidx, cap * sizeof( *bidx ));

		if( !p )
		{
			alloc_failed( __func__, cap * sizeof( *bidx ));
			return;
		}
		bidx = p;
		bidx_cap = cap;
	}
	write_indices( bidx + bidx_count, mode, n, (uint32_t)first, map );
	bidx_count += count;
}

/*
==============================================================================

glBegin .. glEnd

==============================================================================
*/
static void gl_Begin( GLenum mode )
{
	imm_mode = mode;
	imm_count = 0;
}

static void imm_vertex( float x, float y, float z )
{
	if( imm_count >= imm_cap )
	{
		int cap = imm_cap ? imm_cap * 2 : GROW_BY;
		vert_t *p = realloc( imm, sizeof( *imm ) * cap );

		if( !p )
		{
			alloc_failed( __func__, sizeof( *imm ) * cap );
			return;
		}
		imm = p;
		imm_cap = cap;
	}

	vert_t *v = &imm[imm_count++];

	v->pos[0] = x;
	v->pos[1] = y;
	v->pos[2] = z;
	memcpy( v->color, cur_color, sizeof( cur_color ));
	memcpy( v->tc, cur_tc, sizeof( cur_tc ));
}

static void gl_Vertex2f( GLfloat x, GLfloat y )
{
	imm_vertex( x, y, 0.0f );
}

static void gl_Vertex3f( GLfloat x, GLfloat y, GLfloat z )
{
	imm_vertex( x, y, z );
}

static void gl_Vertex3fv( const GLfloat *v )
{
	imm_vertex( v[0], v[1], v[2] );
}

static void gl_End( void )
{
	if( imm_count )
		emit( imm, imm_count, imm_mode, NULL, 0 );
	imm_count = 0;
}

static void set_color( float r, float g, float b, float a )
{
	cur_color[0] = r;
	cur_color[1] = g;
	cur_color[2] = b;
	cur_color[3] = a;
}

static void gl_Color3f( GLfloat r, GLfloat g, GLfloat b )
{
	set_color( r, g, b, 1.0f );
}

static void gl_Color4f( GLfloat r, GLfloat g, GLfloat b, GLfloat a )
{
	set_color( r, g, b, a );
}

static void gl_Color4ub( GLubyte r, GLubyte g, GLubyte b, GLubyte a )
{
	set_color( r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f );
}

static void gl_Color4ubv( const GLubyte *v )
{
	gl_Color4ub( v[0], v[1], v[2], v[3] );
}

static void set_tc( int u, float s, float t )
{
	if( u < 0 || u >= MAX_UNITS )
		return;
	cur_tc[u][0] = s;
	cur_tc[u][1] = t;
}

static void gl_TexCoord2f( GLfloat s, GLfloat t )
{
	set_tc( 0, s, t );
}

static void gl_TexCoord2fv( const GLfloat *v )
{
	set_tc( 0, v[0], v[1] );
}

static void gl_TexCoord3f( GLfloat s, GLfloat t, GLfloat r )
{
	set_tc( 0, s, t );
}

// ref_gl calls only glMultiTexCoord2f, but turns GL_ARB_multitexture off without 1f, 3f and 4f
static void gl_MultiTexCoord1f( GLenum unit, GLfloat s )
{
	set_tc( (int)unit - GL_TEXTURE0_ARB, s, 0.0f );
}

static void gl_MultiTexCoord2f( GLenum unit, GLfloat s, GLfloat t )
{
	set_tc( (int)unit - GL_TEXTURE0_ARB, s, t );
}

static void gl_MultiTexCoord3f( GLenum unit, GLfloat s, GLfloat t, GLfloat r )
{
	set_tc( (int)unit - GL_TEXTURE0_ARB, s, t );
}

static void gl_MultiTexCoord4f( GLenum unit, GLfloat s, GLfloat t, GLfloat r, GLfloat q )
{
	if( q == 0.0f )
		q = 1.0f; // OpenGL's result is undefined there
	set_tc( (int)unit - GL_TEXTURE0_ARB, s / q, t / q );
}

/*
==============================================================================

Vertex arrays

==============================================================================
*/
static array_t *client_array( GLenum array )
{
	switch( array )
	{
	case GL_VERTEX_ARRAY: return &va_vertex;
	case GL_COLOR_ARRAY: return &va_color;
	case GL_TEXTURE_COORD_ARRAY: return &va_tc[client_unit];
	}
	return NULL;
}

static void set_pointer( array_t *a, GLint size, GLenum type, GLsizei stride, const GLvoid *ptr )
{
	a->size = size;
	a->type = type;
	a->stride = stride;
	a->ptr = ptr;
}

static void gl_VertexPointer( GLint size, GLenum type, GLsizei stride, const GLvoid *ptr )
{
	set_pointer( &va_vertex, size, type, stride, ptr );
}

static void gl_ColorPointer( GLint size, GLenum type, GLsizei stride, const GLvoid *ptr )
{
	set_pointer( &va_color, size, type, stride, ptr );
}

static void gl_TexCoordPointer( GLint size, GLenum type, GLsizei stride, const GLvoid *ptr )
{
	set_pointer( &va_tc[client_unit], size, type, stride, ptr );
}

static void gl_EnableClientState( GLenum array )
{
	array_t *a = client_array( array );

	if( a )
		a->enabled = true;
}

static void gl_DisableClientState( GLenum array )
{
	array_t *a = client_array( array );

	if( a )
		a->enabled = false;
}

static size_t type_size( GLenum type )
{
	switch( type )
	{
	case GL_UNSIGNED_BYTE:
	case GL_BYTE: return 1;
	case GL_SHORT:
	case GL_UNSIGNED_SHORT: return 2;
	case GL_DOUBLE: return 8;
	}
	return 4;
}

static const uint8_t *array_at( const array_t *a, size_t i )
{
	size_t stride = a->stride ? (size_t)a->stride : (size_t)a->size * type_size( a->type );
	return a->ptr + stride * i;
}

static void read_floats( const array_t *a, size_t i, float *out, int n, float fill_last )
{
	const uint8_t *p = array_at( a, i );

	for( int k = 0; k < n; k++ )
	{
		if( k >= a->size )
			out[k] = ( k == n - 1 ) ? fill_last : 0.0f;
		else if( a->type == GL_UNSIGNED_BYTE )
			out[k] = p[k] / 255.0f;
		else if( a->type == GL_SHORT )
			out[k] = ((const int16_t *)p )[k];
		else if( a->type == GL_DOUBLE )
			out[k] = (float)((const double *)p )[k];
		else
			out[k] = ((const float *)p )[k];
	}
}

static vert_t *gather_buf;
static size_t gather_cap;

// the vertices first .. first + count - 1 of the enabled arrays
static vert_t *gather( size_t first, size_t count )
{
	if( count > gather_cap )
	{
		size_t cap = count + GROW_BY;
		vert_t *p = realloc( gather_buf, cap * sizeof( *gather_buf ));

		if( !p )
		{
			alloc_failed( __func__, cap * sizeof( *gather_buf ));
			return NULL;
		}
		gather_buf = p;
		gather_cap = cap;
	}

	for( size_t i = 0; i < count; i++ )
	{
		vert_t *v = &gather_buf[i];

		if( va_vertex.enabled )
			read_floats( &va_vertex, first + i, v->pos, 3, 0.0f );
		else
			memset( v->pos, 0, sizeof( v->pos ));

		if( va_color.enabled )
			read_floats( &va_color, first + i, v->color, 4, 1.0f );
		else
			memcpy( v->color, cur_color, sizeof( cur_color ));

		for( int u = 0; u < MAX_UNITS; u++ )
		{
			if( va_tc[u].enabled )
				read_floats( &va_tc[u], first + i, v->tc[u], 2, 0.0f );
			else
				memcpy( v->tc[u], cur_tc[u], sizeof( cur_tc[u] ));
		}
	}
	return gather_buf;
}

static void gl_DrawArrays( GLenum mode, GLint first, GLsizei count )
{
	if( !va_vertex.enabled || count <= 0 || first < 0 )
		return;

	vert_t *verts = gather( first, count );

	if( verts )
		emit( verts, count, mode, NULL, 0 );
}

static uint32_t read_index( const void *indices, GLenum type, size_t i )
{
	switch( type )
	{
	case GL_UNSIGNED_BYTE: return ((const uint8_t *)indices )[i];
	case GL_UNSIGNED_SHORT: return ((const uint16_t *)indices )[i];
	}
	return ((const uint32_t *)indices )[i];
}

static uint32_t *map_buf;
static size_t map_cap;

static void draw_elements( GLenum mode, GLsizei count, GLenum type, const GLvoid *indices )
{
	if( !va_vertex.enabled || count <= 0 || !indices )
		return;

	if( (size_t)count > map_cap )
	{
		size_t cap = count + GROW_BY;
		uint32_t *p = realloc( map_buf, cap * sizeof( *map_buf ));

		if( !p )
		{
			alloc_failed( __func__, cap * sizeof( *map_buf ));
			return;
		}
		map_buf = p;
		map_cap = cap;
	}

	uint32_t lo = UINT32_MAX, hi = 0;
	for( GLsizei i = 0; i < count; i++ )
	{
		uint32_t k = read_index( indices, type, i );

		map_buf[i] = k;
		if( k < lo )
			lo = k;
		if( k > hi )
			hi = k;
	}
	for( GLsizei i = 0; i < count; i++ )
		map_buf[i] -= lo;

	vert_t *verts = gather( lo, hi - lo + 1 );

	if( verts )
		emit( verts, hi - lo + 1, mode, map_buf, count );
}

static void gl_DrawElements( GLenum mode, GLsizei count, GLenum type, const GLvoid *indices )
{
	draw_elements( mode, count, type, indices );
}

static void gl_DrawRangeElements( GLenum mode, GLuint start, GLuint end, GLsizei count, GLenum type, const GLvoid *indices )
{
	draw_elements( mode, count, type, indices );
}

/*
==============================================================================

Clear, read, finish

==============================================================================
*/
static void clear_rect( GLbitfield mask )
{
	MTLViewport vp = { 0, 0, fb_width, fb_height, 0.0, 1.0 };
	MTLScissorRect sr;
	MTLColorWriteMask cm = ( mask & GL_COLOR_BUFFER_BIT ) ? write_mask( gs.color_mask ) : MTLColorWriteMaskNone;
	bool stencil = ( mask & GL_STENCIL_BUFFER_BIT ) != 0;
	float depth[4] = { CLEAR_DEPTH, 0, 0, 0 };

	flush_batch();

	id<MTLRenderPipelineState> pipe = pipeline_for( false, 0, 0, cm, true );
	id<MTLDepthStencilState> ds = depth_state_for( ( mask & GL_DEPTH_BUFFER_BIT ) != 0, GL_ALWAYS, gs.depth_mask, stencil, GL_ALWAYS,
		0xff, gs.stencil_wmask, GL_REPLACE, GL_REPLACE, GL_REPLACE );
	if( !pipe || !scissor_rect( &sr ))
		return;

	[enc setRenderPipelineState:pipe];
	[enc setDepthStencilState:ds];
	if( stencil )
		[enc setStencilReferenceValue:CLEAR_STENCIL];
	[enc setViewport:vp];
	[enc setScissorRect:sr];
	[enc setCullMode:MTLCullModeNone];
	[enc setTriangleFillMode:MTLTriangleFillModeFill];
	[enc setDepthBias:0.0f slopeScale:0.0f clamp:0.0f];
	[enc setVertexBytes:depth length:sizeof( depth ) atIndex:0];
	[enc setFragmentBytes:clear_color length:sizeof( clear_color ) atIndex:0];
	[enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];

	// the fixed function state goes back on at the next draw
	dirty = true;
	vbuf_bound = false;
	last_pipeline = nil;
	last_depth = nil;
}

static void gl_Clear( GLbitfield mask )
{
	bool full_color = gs.color_mask[0] && gs.color_mask[1] && gs.color_mask[2] && gs.color_mask[3];
	bool simple = !gs.scissor_test && ( !( mask & GL_COLOR_BUFFER_BIT ) || full_color )
		&& ( !( mask & GL_DEPTH_BUFFER_BIT ) || gs.depth_mask )
		&& ( !( mask & GL_STENCIL_BUFFER_BIT ) || ( gs.stencil_wmask & 0xff ) == 0xff );

	mask &= GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT;
	if( !mask || !begin_frame( ))
		return;

	// before the first draw of the frame it's the encoder's load action, which costs nothing
	if( !enc && simple )
	{
		pending_clear |= mask;
		if( mask & GL_COLOR_BUFFER_BIT )
			memcpy( pending_color, clear_color, sizeof( clear_color ));
		return;
	}

	if( begin_encoder( ))
		clear_rect( mask );
}

static void gl_Finish( void )
{
	if( in_frame && ( enc || cmd ))
		commit_and_wait();
}

static void gl_ReadPixels( GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, GLvoid *pixels )
{
	int bpp;

	switch( format )
	{
	case GL_RGB:
	case GL_BGR: bpp = 3; break;
	case GL_RGBA:
	case GL_BGRA: bpp = 4; break;
	default: return;
	}
	if( type != GL_UNSIGNED_BYTE || w <= 0 || h <= 0 || !pixels )
		return;

	size_t stride = ((size_t)w * bpp + PIXEL_ALIGN - 1 ) / PIXEL_ALIGN * PIXEL_ALIGN;

	// the last row ends with its last pixel, the caller's buffer may end there
	memset( pixels, 0, stride * ( h - 1 ) + (size_t)w * bpp );
	if( !in_frame )
		return;

	commit_and_wait();
	if( x < 0 || y < 0 || x + w > fb_width || y + h > fb_height )
		return;

	id<MTLBuffer> buf;

	@autoreleasepool
	{
		buf = [device newBufferWithLength:(size_t)w * h * 4 options:MTLResourceStorageModeShared];
		if( !buf )
		{
			alloc_failed( __func__, (size_t)w * h * 4 );
			return;
		}
		id<MTLCommandBuffer> rb = [queue commandBuffer];
		id<MTLBlitCommandEncoder> blit = [rb blitCommandEncoder];

		[blit copyFromTexture:color_rt sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake( x, fb_height - ( y + h ), 0 )
			sourceSize:MTLSizeMake( w, h, 1 ) toBuffer:buf destinationOffset:0 destinationBytesPerRow:(NSUInteger)w * 4
			destinationBytesPerImage:(NSUInteger)w * h * 4];
		[blit endEncoding];
		[rb commit];
		[rb waitUntilCompleted];
	}

	// Metal's rows run from the top, OpenGL's from the bottom; the target is BGRA
	const uint8_t *src = buf.contents;

	for( int row = 0; row < h; row++ )
	{
		const uint8_t *srow = src + (size_t)( h - 1 - row ) * w * 4;
		uint8_t *drow = (uint8_t *)pixels + stride * row;

		for( int i = 0; i < w; i++ )
		{
			const uint8_t *s = &srow[i * 4];
			uint8_t *d = &drow[i * bpp];
			bool bgr = format == GL_BGR || format == GL_BGRA;

			d[0] = bgr ? s[0] : s[2];
			d[1] = s[1];
			d[2] = bgr ? s[2] : s[0];
			if( bpp == 4 )
				d[3] = s[3];
		}
	}
}

/*
==============================================================================

Exports

==============================================================================
*/
#define PROC( name, func ) { name, (void *)( func ) }

static const struct
{
	const char *name;
	void *func;
} procs[] =
{
	PROC( "glActiveTexture", gl_ActiveTexture ),
	PROC( "glActiveTextureARB", gl_ActiveTexture ),
	PROC( "glAlphaFunc", gl_AlphaFunc ),
	PROC( "glBegin", gl_Begin ),
	PROC( "glBindTexture", gl_BindTexture ),
	PROC( "glBlendFunc", gl_BlendFunc ),
	PROC( "glClear", gl_Clear ),
	PROC( "glClearColor", gl_ClearColor ),
	PROC( "glClientActiveTexture", gl_ClientActiveTexture ),
	PROC( "glClientActiveTextureARB", gl_ClientActiveTexture ),
	PROC( "glColor3f", gl_Color3f ),
	PROC( "glColor4f", gl_Color4f ),
	PROC( "glColor4ub", gl_Color4ub ),
	PROC( "glColor4ubv", gl_Color4ubv ),
	PROC( "glColorMask", gl_ColorMask ),
	PROC( "glColorPointer", gl_ColorPointer ),
	PROC( "glCullFace", gl_CullFace ),
	PROC( "glDeleteTextures", gl_DeleteTextures ),
	PROC( "glDepthFunc", gl_DepthFunc ),
	PROC( "glDepthMask", gl_DepthMask ),
	PROC( "glDepthRange", gl_DepthRange ),
	PROC( "glDisable", gl_Disable ),
	PROC( "glDisableClientState", gl_DisableClientState ),
	PROC( "glDrawArrays", gl_DrawArrays ),
	PROC( "glDrawBuffer", gl_DrawBuffer ),
	PROC( "glDrawElements", gl_DrawElements ),
	PROC( "glDrawRangeElements", gl_DrawRangeElements ),
	PROC( "glDrawRangeElementsEXT", gl_DrawRangeElements ),
	PROC( "glEnable", gl_Enable ),
	PROC( "glEnableClientState", gl_EnableClientState ),
	PROC( "glEnd", gl_End ),
	PROC( "glFinish", gl_Finish ),
	PROC( "glFogf", gl_Fogf ),
	PROC( "glFogfv", gl_Fogfv ),
	PROC( "glFogi", gl_Fogi ),
	PROC( "glFrontFace", gl_FrontFace ),
	PROC( "glGenTextures", gl_GenTextures ),
	PROC( "glGetError", gl_GetError ),
	PROC( "glGetFloatv", gl_GetFloatv ),
	PROC( "glGetIntegerv", gl_GetIntegerv ),
	PROC( "glGetString", gl_GetString ),
	PROC( "glHint", gl_Hint ),
	PROC( "glIsEnabled", gl_IsEnabled ),
	PROC( "glIsTexture", gl_IsTexture ),
	PROC( "glLineWidth", gl_LineWidth ),
	PROC( "glLoadIdentity", gl_LoadIdentity ),
	PROC( "glLoadMatrixf", gl_LoadMatrixf ),
	PROC( "glMatrixMode", gl_MatrixMode ),
	PROC( "glMultiTexCoord1f", gl_MultiTexCoord1f ),
	PROC( "glMultiTexCoord2f", gl_MultiTexCoord2f ),
	PROC( "glMultiTexCoord3f", gl_MultiTexCoord3f ),
	PROC( "glMultiTexCoord4f", gl_MultiTexCoord4f ),
	PROC( "glNormal3fv", gl_Normal3fv ),
	PROC( "glPointSize", gl_PointSize ),
	PROC( "glPolygonMode", gl_PolygonMode ),
	PROC( "glPolygonOffset", gl_PolygonOffset ),
	PROC( "glReadPixels", gl_ReadPixels ),
	PROC( "glScalef", gl_Scalef ),
	PROC( "glScissor", gl_Scissor ),
	PROC( "glShadeModel", gl_ShadeModel ),
	PROC( "glStencilFunc", gl_StencilFunc ),
	PROC( "glStencilMask", gl_StencilMask ),
	PROC( "glStencilOp", gl_StencilOp ),
	PROC( "glTexCoord2f", gl_TexCoord2f ),
	PROC( "glTexCoord2fv", gl_TexCoord2fv ),
	PROC( "glTexCoord3f", gl_TexCoord3f ),
	PROC( "glTexCoordPointer", gl_TexCoordPointer ),
	PROC( "glTexEnvf", gl_TexEnvf ),
	PROC( "glTexEnvfv", gl_TexEnvfv ),
	PROC( "glTexEnvi", gl_TexEnvi ),
	PROC( "glTexGeni", gl_TexGeni ),
	PROC( "glTexImage1D", gl_TexImage1D ),
	PROC( "glTexImage2D", gl_TexImage2D ),
	PROC( "glTexParameterf", gl_TexParameterf ),
	PROC( "glTexParameterfv", gl_TexParameterfv ),
	PROC( "glTexParameteri", gl_TexParameteri ),
	PROC( "glTexSubImage1D", gl_TexSubImage1D ),
	PROC( "glTexSubImage2D", gl_TexSubImage2D ),
	PROC( "glTranslatef", gl_Translatef ),
	PROC( "glVertex2f", gl_Vertex2f ),
	PROC( "glVertex3f", gl_Vertex3f ),
	PROC( "glVertex3fv", gl_Vertex3fv ),
	PROC( "glVertexPointer", gl_VertexPointer ),
	PROC( "glViewport", gl_Viewport ),
};

void *MTL_ShimGetProcAddress( const char *name )
{
	for( size_t i = 0; i < ARRAYSIZE( procs ); i++ )
	{
		if( !Q_strcmp( procs[i].name, name ))
			return procs[i].func;
	}
	return NULL;
}

/*
==============================================================================

Start and end

==============================================================================
*/
static void reset_state( void )
{
	memset( &gs, 0, sizeof( gs ));
	gs.blend_src = GL_ONE;
	gs.blend_dst = GL_ZERO;
	gs.depth_func = GL_LESS;
	gs.depth_mask = true;
	gs.depth_far = 1.0f;
	gs.color_mask[0] = gs.color_mask[1] = gs.color_mask[2] = gs.color_mask[3] = true;
	gs.cull_face = GL_BACK;
	gs.front_face = GL_CCW;
	gs.polygon_mode = GL_FILL;
	gs.alpha_func = GL_ALWAYS;
	gs.fog_mode = GL_EXP;
	gs.fog_density = 1.0f;
	gs.fog_end = 1.0f;
	gs.stencil_func = GL_ALWAYS;
	gs.stencil_vmask = gs.stencil_wmask = ~0u;
	gs.stencil_fail = gs.stencil_zfail = gs.stencil_zpass = GL_KEEP;
	gs.point_size = 1.0f;
	memcpy( gs.mv, identity, sizeof( identity ));
	memcpy( gs.proj, identity, sizeof( identity ));
	for( int u = 0; u < MAX_UNITS; u++ )
	{
		gs.env_mode[u] = GL_MODULATE;
		memcpy( gs.texm[u], identity, sizeof( identity ));
		gs.tex_ident[u] = true;
	}
	dirty = true;

	matrix_mode = GL_MODELVIEW;
	active_unit = client_unit = 0;
	memset( clear_color, 0, sizeof( clear_color ));
	cur_color[0] = cur_color[1] = cur_color[2] = cur_color[3] = 1.0f;
	memset( cur_tc, 0, sizeof( cur_tc ));
	memset( &va_vertex, 0, sizeof( va_vertex ));
	memset( &va_color, 0, sizeof( va_color ));
	memset( va_tc, 0, sizeof( va_tc ));
	viewport_set = false;
	imm_count = 0;
	bidx_count = 0;
	pending_clear = 0;
}

static bool make_shaders( void )
{
	MTLCompileOptions *opts = [MTLCompileOptions new];

	// as close to OpenGL's results as it gets
#if __MAC_OS_X_VERSION_MIN_REQUIRED >= 150000
	opts.mathMode = MTLMathModeSafe;
#else
	if( @available( macOS 15.0, * ))
		opts.mathMode = MTLMathModeSafe;
	else
		opts.fastMathEnabled = NO;
#endif

	NSError *err = nil;
	id<MTLLibrary> lib = [device newLibraryWithSource:@( mtl_shader_source ) options:opts error:&err];

	if( !lib )
	{
		LOG( S_ERROR "%s: can't compile the shaders: %s\n", __func__, err.localizedDescription.UTF8String );
		return false;
	}

	ff_vs = [lib newFunctionWithName:@"ff_vertex"];
	ff_fs = [lib newFunctionWithName:@"ff_fragment"];
	clear_vs = [lib newFunctionWithName:@"clear_vertex"];
	clear_fs = [lib newFunctionWithName:@"clear_fragment"];
	if( !ff_vs || !ff_fs || !clear_vs || !clear_fs )
	{
		LOG( S_ERROR "%s: the shaders lack a function\n", __func__ );
		return false;
	}

	vdesc = [MTLVertexDescriptor vertexDescriptor];
	vdesc.attributes[0].format = MTLVertexFormatFloat3;
	vdesc.attributes[0].offset = offsetof( vert_t, pos );
	vdesc.attributes[1].format = MTLVertexFormatFloat4;
	vdesc.attributes[1].offset = offsetof( vert_t, color );
	vdesc.attributes[2].format = MTLVertexFormatFloat2;
	vdesc.attributes[2].offset = offsetof( vert_t, tc[0] );
	vdesc.attributes[3].format = MTLVertexFormatFloat2;
	vdesc.attributes[3].offset = offsetof( vert_t, tc[1] );
	for( int i = 0; i < 4; i++ )
		vdesc.attributes[i].bufferIndex = 0;
	vdesc.layouts[0].stride = sizeof( vert_t );
	return true;
}

// lets go of the Metal objects and the SDL view, also when MTL_ShimInit failed half way
static void release_device( void )
{
	void (*destroy_view)( void * ) = (void (*)( void * ))dlsym( RTLD_DEFAULT, "SDL_Metal_DestroyView" );

	if( timer_kq >= 0 )
		close( timer_kq );
	timer_kq = -1;
	for( int i = 0; i < FRAMES; i++ )
	{
		varena[i].bufs = nil;
		iarena[i].bufs = nil;
	}
	pipelines = nil;
	depth_states = nil;
	samplers = nil;
	white = nil;
	white_sampler = nil;
	depth_tex = nil;
	offscreen = nil;
	color_rt = nil;
	ff_vs = ff_fs = clear_vs = clear_fs = nil;
	vdesc = nil;
	queue = nil;
	layer = nil;
	if( sdl_view && destroy_view )
		destroy_view( sdl_view );
	sdl_view = NULL;
	device = nil;
	frame_sem = nil;
}

int MTL_ShimInit( void *window, void (*log)( const char *fmt, ... ))
{
	void *(*create_view)( void * ) = (void *(*)( void * ))dlsym( RTLD_DEFAULT, "SDL_Metal_CreateView" );
	void *(*get_layer)( void * ) = (void *(*)( void * ))dlsym( RTLD_DEFAULT, "SDL_Metal_GetLayer" );

	shim_log = log ? log : log_nothing;

	@autoreleasepool
	{
		if( !create_view || !get_layer )
		{
			LOG( S_ERROR "%s: SDL has no Metal views\n", __func__ );
			return 0;
		}

		device = MTLCreateSystemDefaultDevice();
		if( !device )
		{
			LOG( S_ERROR "%s: no Metal device\n", __func__ );
			return 0;
		}
		tex_storage = [device supportsFamily:MTLGPUFamilyApple1] ? MTLStorageModeShared : MTLStorageModeManaged;
		mach_timebase_info( &timebase );
		timer_kq = kqueue(); // usleep stands in when it fails, see wait_until

		sdl_view = create_view( window );
		if( !sdl_view )
		{
			LOG( S_ERROR "%s: can't make a Metal view in the window\n", __func__ );
			release_device();
			return 0;
		}

		layer = (__bridge CAMetalLayer *)get_layer( sdl_view );
		layer.device = device;
		layer.pixelFormat = COLOR_FORMAT;
		layer.framebufferOnly = NO; // glReadPixels copies from it
		layer.opaque = YES;
		layer.maximumDrawableCount = DRAWABLES;
		layer.displaySyncEnabled = vsync_on;

		queue = [device newCommandQueue];
		if( !make_shaders( ))
		{
			release_device();
			return 0;
		}

		pipelines = [NSMutableDictionary new];
		depth_states = [NSMutableDictionary new];
		samplers = [NSMutableDictionary new];
		for( int i = 0; i < FRAMES; i++ )
		{
			varena[i] = (arena_t){ [NSMutableArray new], 0, 0, sizeof( vert_t ), VCHUNK };
			iarena[i] = (arena_t){ [NSMutableArray new], 0, 0, sizeof( uint32_t ), ICHUNK };
		}
		frame_sem = dispatch_semaphore_create( FRAMES );

		uint32_t px = 0xffffffff;
		MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:1 height:1 mipmapped:NO];
		MTLSamplerDescriptor *sd = [MTLSamplerDescriptor new];

		d.usage = MTLTextureUsageShaderRead;
		white = [device newTextureWithDescriptor:d];
		[white replaceRegion:MTLRegionMake2D( 0, 0, 1, 1 ) mipmapLevel:0 withBytes:&px bytesPerRow:4];
		white_sampler = [device newSamplerStateWithDescriptor:sd];

		Q_snprintf( renderer_name, sizeof( renderer_name ), "Metal: %s", device.name.UTF8String );
	}

	reset_state();
	in_frame = restart_load = false;
	ahead = nil;
	ahead_taken = closing = was_visible = false;
	frame_delayed = 0.0;
	frame_start = -1.0;

	// pace.presented and pace.shown keep counting over a restart of the renderer: a handler of
	// the renderer before may still come
	pthread_mutex_lock( &pace_lock );
	pace.refresh = 0.0;
	pace.fd_works = 0;
	pthread_mutex_unlock( &pace_lock );

	return 1;
}

/*
====================
wait_until

waits until t on the clock of CACurrentMediaTime, mach_absolute_time in seconds. A kqueue timer
marked NOTE_CRITICAL, like the engine's frame limiter on macOS: usleep may end a few ms late,
past the reserve frame delay keeps before a refresh
====================
*/
static void wait_until( double t )
{
	double now = CACurrentMediaTime();

	if( t <= now )
		return;

	if( timer_kq >= 0 )
	{
		uint64_t deadline = (uint64_t)( t * 1e9 ) * timebase.denom / timebase.numer;
		struct timespec limit = { (time_t)( t - now ) + 1, 0 }; // in case the timer never fires
		struct kevent64_s ev, out;

		EV_SET64( &ev, 1, EVFILT_TIMER, EV_ADD | EV_ONESHOT | EV_ENABLE, NOTE_CRITICAL | NOTE_LEEWAY | NOTE_MACHTIME | NOTE_ABSOLUTE, deadline, 0, 0, 0 );
		int n = kevent64( timer_kq, &ev, 1, &out, 1, 0, &limit );

		// a timer the kernel couldn't set up returns at once with EV_ERROR
		if( n == 0 || ( n > 0 && !( out.flags & EV_ERROR )) || ( n < 0 && errno == EINTR ))
			return;
	}

	usleep( (useconds_t)(( t - now ) * 1e6 ));
}

// with vsync, once the drawable for the next frame came, holds the game until as late in the
// refresh as the last frames allow, so the input it reads is newer: the longest any of the last
// FD_FRAMES frames took from being let go to the GPU's end, and a reserve that grows when frames
// are shown late, must fit before the next refresh. Returns how long it held the game
static double frame_delay( void )
{
	double period = MTL_ScreenPeriod( sdl_view ), now = CACurrentMediaTime();

	pthread_mutex_lock( &pace_lock );
	pace.fd_period = period;
	double refresh = pace.refresh;
	uint64_t works = pace.fd_works;
	double work = 0.0;
	for( int i = 0; i < FD_FRAMES && i < (int)works; i++ )
		work = fmax( work, pace.fd_work[i] );
	// shrinks back by 0.25 ms a second
	if( pace.fd_reserve < FD_RESERVE )
		pace.fd_reserve = FD_RESERVE;
	else if( now - pace.fd_late_at > FD_HOLD )
		pace.fd_reserve = fmax( FD_RESERVE, pace.fd_reserve - FD_SHRINK * period );
	double reserve = pace.fd_reserve;
	pthread_mutex_unlock( &pace_lock );

	frame_start = -1.0;
	if( period <= 0.0 || refresh <= 0.0 || now < refresh )
		return 0.0;
	// the refresh that began last, counted on from the newest one the handlers saw
	double last = refresh + floor(( now - refresh ) / period ) * period;
	frame_start = now - last;
	if( works < FD_START )
		return 0.0;
	double delay = fmin( period - reserve - work, FD_MAX_DELAY * period );
	double wake = last + delay;
	if( delay <= 0.0 || wake <= now )
		return 0.0;
	wait_until( wake );
	frame_start = delay;
	return wake - now;
}

void MTL_ShimEndFrame( int vsync, int frame_delay_cvar )
{
	frame_delay_on = frame_delay_cvar != 0;

	if(( vsync != 0 ) != vsync_on )
	{
		vsync_on = vsync != 0;
		layer.displaySyncEnabled = vsync_on;
	}

	if( !in_frame )
		return;

	// what the handlers below need of this frame: from when the game was let go for it, and how
	// long frame delay held it before
	double went = frame_let_go > 0.0 ? frame_let_go : frame_begin, delayed = frame_delayed, start = frame_start;
	uint64_t n = 0;

	if( pending_clear )
		begin_encoder();
	end_encoder( false );
	if( !cmd )
		cmd = [queue commandBuffer];

	if( drawable )
	{
		pthread_mutex_lock( &pace_lock );
		n = ++pace.presented;
		pace.given_at[n % GIVEN_RING] = CACurrentMediaTime();
		pthread_mutex_unlock( &pace_lock );
		[drawable addPresentedHandler:^( id<MTLDrawable> d )
		{
			// on the clock of CACurrentMediaTime; 0 when the screen never showed the frame
			double t = d.presentedTime;

			pthread_mutex_lock( &pace_lock );
			if( n > pace.shown )
				pace.shown = n;
			if( t > 0.0 )
			{
				// shown a refresh late with the game held for it, and done within the reserve or
				// after it: more reserve. A frame done earlier was late for another reason, macOS
				// shows some frames late without frame delay too. Not known when it was done: counted
				bool known = pace.fd_recent_n[n % FD_RECENT] == n;
				double done_at = known ? start + pace.fd_recent_work[n % FD_RECENT] : 1e9;

				if( delayed > 0.0 && pace.refresh > 0.0 && pace.fd_period > 0.0 && t - pace.refresh > FD_LATE * pace.fd_period
					&& done_at > pace.fd_period - pace.fd_reserve )
				{
					pace.fd_reserve = fmin( pace.fd_reserve + FD_STEP, FD_MAX_RESERVE * pace.fd_period );
					pace.fd_late_at = t;
				}
				if( t > pace.refresh )
					pace.refresh = t;
			}
			pthread_mutex_unlock( &pace_lock );
		}];
		[cmd presentDrawable:drawable];
	}

	dispatch_semaphore_t sem = frame_sem;
	uint64_t serial = cmd_serial++;
	[cmd addCompletedHandler:^( id<MTLCommandBuffer> b )
	{
		if( b.GPUEndTime > went )
		{
			pthread_mutex_lock( &pace_lock );
			pace.fd_work[pace.fd_works++ % FD_FRAMES] = b.GPUEndTime - went;
			pace.fd_recent_n[n % FD_RECENT] = n;
			pace.fd_recent_work[n % FD_RECENT] = b.GPUEndTime - went;
			pthread_mutex_unlock( &pace_lock );
		}
		atomic_store( &done_serial, serial );
		dispatch_semaphore_signal( sem );
	}];
	[cmd commit];

	cmd = nil;
	drawable = nil;
	color_rt = nil;
	in_frame = restart_load = false;
	pending_clear = 0;
	bidx_count = 0;
	objc_autoreleasePoolPop( frame_pool );
	frame_pool = NULL;

	// With vsync the drawable for the next frame is taken now. nextDrawable waits while every
	// drawable is queued for the screen, which holds the game to its rate, and the engine reads
	// the player's input right after this: the wait comes before the input, not between it and
	// the picture. Frame delay then holds the game some more
	frame_delayed = 0.0;
	frame_start = -1.0;
	if( vsync_on && !closing )
	{
		@autoreleasepool
		{
			if( window_shows( ))
			{
				ahead = [layer nextDrawable];
				ahead_taken = true;

				if( frame_delay_on )
					frame_delayed = frame_delay();
			}
			else
			{
				// there is no drawable to wait for, and the game keeps about the rate it had
				double period = MTL_ScreenPeriod( sdl_view );

				wait_until( CACurrentMediaTime() + ( period > 0.0 ? period : DEFAULT_PERIOD ));
			}
		}
		let_go = CACurrentMediaTime();
	}
}

void MTL_ShimShutdown( void )
{
	if( !device )
		return;

	closing = true; // no drawable is taken for a frame after this one
	if( in_frame )
	{
		// a frame cut short isn't shown: what it drew runs, and its slot is given back
		pending_clear = 0;
		commit_and_wait();
		drawable = nil;
		color_rt = nil;
		in_frame = restart_load = false;
		dispatch_semaphore_signal( frame_sem );
		objc_autoreleasePoolPop( frame_pool );
		frame_pool = NULL;
	}
	ahead = nil;
	ahead_taken = false;

	// wait for the GPU to finish every frame
	for( int i = 0; i < FRAMES; i++ )
		dispatch_semaphore_wait( frame_sem, DISPATCH_TIME_FOREVER );
	for( int i = 0; i < FRAMES; i++ )
		dispatch_semaphore_signal( frame_sem );

	for( int i = 0; i < num_textures; i++ )
	{
		if( !textures[i] )
			continue;
		free_texture_data( textures[i] );
		textures[i]->tex = nil;
		textures[i]->sampler = nil;
		free( textures[i] );
	}
	free( textures );
	textures = NULL;
	num_textures = 0;

	free( imm );
	imm = NULL;
	imm_cap = 0;
	free( bidx );
	bidx = NULL;
	bidx_cap = 0;
	free( gather_buf );
	gather_buf = NULL;
	gather_cap = 0;
	free( map_buf );
	map_buf = NULL;
	map_cap = 0;

	release_device();

	// frames the screen still holds are none of the next renderer's
	pthread_mutex_lock( &pace_lock );
	pace.shown = pace.presented;
	pthread_mutex_unlock( &pace_lock );
}
