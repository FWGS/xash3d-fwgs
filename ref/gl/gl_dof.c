#include "gl_local.h"

CVAR_DEFINE_AUTO( r_dof, "0", FCVAR_ARCHIVE, "enable post-process depth of field" );
CVAR_DEFINE_AUTO( r_dof_focus, "0", FCVAR_ARCHIVE, "depth of field focus distance in world units (0 = auto)" );
CVAR_DEFINE_AUTO( r_dof_range, "240", FCVAR_ARCHIVE, "depth of field transition range in world units" );
CVAR_DEFINE_AUTO( r_dof_blur, "2.5", FCVAR_ARCHIVE, "depth of field maximum blur radius" );
static cvar_t *p_r_dof, *p_r_dof_focus, *p_r_dof_range, *p_r_dof_blur;

static struct
{
	GLuint		src_fbo;
	GLuint		color_tex;
	GLuint		depth_tex;
	GLuint		vao;
	GLuint		vbo;
	int		tex_w;
	int		tex_h;
	GLhandleARB	prog;
	GLhandleARB	vs;
	GLhandleARB	fs;
	GLint		u_color;
	GLint		u_depth;
	GLint		u_texel_x;
	GLint		u_texel_y;
	GLint		u_focus;
	GLint		u_range;
	GLint		u_blur;
	GLint		u_zfar;
	float		smooth_focus;
	qboolean	failed;
} g_dof;

static const char *dof_vs_150 =
"#version 120\n"
"attribute vec2 a_pos;\n"
"attribute vec2 a_uv;\n"
"varying vec2 v_uv;\n"
"void main(void)\n"
"{\n"
"	v_uv = a_uv;\n"
"	gl_Position = vec4(a_pos, 0.0, 1.0);\n"
"}\n";

static const char *dof_fs_150 =
"#version 120\n"
"uniform sampler2D u_color;\n"
"uniform sampler2D u_depth;\n"
"uniform float u_texel_x;\n"
"uniform float u_texel_y;\n"
"uniform float u_focus;\n"
"uniform float u_range;\n"
"uniform float u_blur;\n"
"uniform float u_zfar;\n"
"varying vec2 v_uv;\n"
"float linearDepth(float d)\n"
"{\n"
"	float znear = 4.0;\n"
"	float zndc = d * 2.0 - 1.0;\n"
"	return (2.0 * znear * u_zfar) / max(u_zfar + znear - zndc * (u_zfar - znear), 0.0001);\n"
"}\n"
"void main(void)\n"
"{\n"
"	vec4 base = texture2D(u_color, v_uv);\n"
"	float dist = linearDepth(texture2D(u_depth, v_uv).r);\n"
"	float coc = clamp((dist - u_focus) / max(u_range, 1.0), 0.0, 1.0);\n"
"	if(dist >= u_zfar * 0.99) coc = 1.0;\n"
"	if(coc <= 0.001 || u_blur <= 0.001)\n"
"	{\n"
"		gl_FragColor = base;\n"
"		return;\n"
"	}\n"
"\tvec2 rad = vec2(u_texel_x, u_texel_y) * (u_blur * 3.0 * coc);\n"
"	vec2 taps[12];\n"
"	taps[0] = vec2(-0.326, -0.406); taps[1] = vec2(-0.840, -0.074); taps[2] = vec2(-0.696,  0.457);\n"
"	taps[3] = vec2(-0.203,  0.621); taps[4] = vec2( 0.962, -0.195); taps[5] = vec2( 0.473, -0.480);\n"
"	taps[6] = vec2( 0.519,  0.767); taps[7] = vec2( 0.185, -0.893); taps[8] = vec2( 0.507,  0.064);\n"
"	taps[9] = vec2( 0.896,  0.412); taps[10] = vec2(-0.322, -0.933); taps[11] = vec2(-0.792, -0.598);\n"
"	vec4 acc = base;\n"
"	float wsum = 1.0;\n"
"	for(int i = 0; i < 12; i++)\n"
"	{\n"
"		vec2 suv = clamp(v_uv + taps[i] * rad, vec2(0.001), vec2(0.999));\n"
"		float sdist = linearDepth(texture2D(u_depth, suv).r);\n"
"		float scoc = clamp((sdist - u_focus) / max(u_range, 1.0), 0.0, 1.0);\n"
"		float w = mix(0.15, 1.0, scoc);\n"
"		acc += texture2D(u_color, suv) * w;\n"
"		wsum += w;\n"
"	}\n"
"	gl_FragColor = mix(base, acc / wsum, coc);\n"
"}\n";
static qboolean R_DOF_InitResources( void )
{
	static const float quad_verts[] =
	{
		-1.0f, -1.0f,  0.0f, 0.0f,
		 1.0f, -1.0f,  1.0f, 0.0f,
		-1.0f,  1.0f,  0.0f, 1.0f,
		 1.0f,  1.0f,  1.0f, 1.0f,
	};
	GLint status = 0;

	if( g_dof.prog )
		return true;

	if( g_dof.failed ) return false;
	if( !pglCreateShaderObjectARB || !pglGenFramebuffers || !pglBlitFramebuffer )
		return false;

	g_dof.vs = pglCreateShaderObjectARB( GL_VERTEX_SHADER_ARB );
	pglShaderSourceARB( g_dof.vs, 1, &dof_vs_150, NULL );
	pglCompileShaderARB( g_dof.vs );
	pglGetObjectParameterivARB( g_dof.vs, GL_OBJECT_COMPILE_STATUS_ARB, &status );
	if( !status ) { g_dof.failed = true; return false; }

	g_dof.fs = pglCreateShaderObjectARB( GL_FRAGMENT_SHADER_ARB );
	pglShaderSourceARB( g_dof.fs, 1, &dof_fs_150, NULL );
	pglCompileShaderARB( g_dof.fs );
	pglGetObjectParameterivARB( g_dof.fs, GL_OBJECT_COMPILE_STATUS_ARB, &status );
	if( !status ) { g_dof.failed = true; return false; }

	g_dof.prog = pglCreateProgramObjectARB();
	pglAttachObjectARB( g_dof.prog, g_dof.vs );
	pglAttachObjectARB( g_dof.prog, g_dof.fs );
	pglBindAttribLocationARB( g_dof.prog, 0, "a_pos" );
	pglBindAttribLocationARB( g_dof.prog, 1, "a_uv" );
	pglLinkProgramARB( g_dof.prog );
	pglGetObjectParameterivARB( g_dof.prog, GL_OBJECT_LINK_STATUS_ARB, &status );
	if( !status ) { g_dof.failed = true; return false; }

	g_dof.u_color = pglGetUniformLocationARB( g_dof.prog, "u_color" );
	g_dof.u_depth = pglGetUniformLocationARB( g_dof.prog, "u_depth" );
	g_dof.u_texel_x = pglGetUniformLocationARB( g_dof.prog, "u_texel_x" );
	g_dof.u_texel_y = pglGetUniformLocationARB( g_dof.prog, "u_texel_y" );
	g_dof.u_focus = pglGetUniformLocationARB( g_dof.prog, "u_focus" );
	g_dof.u_range = pglGetUniformLocationARB( g_dof.prog, "u_range" );
	g_dof.u_blur = pglGetUniformLocationARB( g_dof.prog, "u_blur" );
	g_dof.u_zfar = pglGetUniformLocationARB( g_dof.prog, "u_zfar" );

	if( pglGenVertexArrays )
	{
		pglGenVertexArrays( 1, &g_dof.vao );
		pglBindVertexArray( g_dof.vao );
	}
	pglGenBuffersARB( 1, &g_dof.vbo );
	pglBindBufferARB( GL_ARRAY_BUFFER_ARB, g_dof.vbo );
	pglBufferDataARB( GL_ARRAY_BUFFER_ARB, sizeof( quad_verts ), quad_verts, GL_STATIC_DRAW_ARB );
	pglEnableVertexAttribArrayARB( 0 );
	pglVertexAttribPointerARB( 0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof( float ), (void *)0 );
	pglEnableVertexAttribArrayARB( 1 );
	pglVertexAttribPointerARB( 1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof( float ), (void *)( 2 * sizeof( float )));
	if( pglBindVertexArray )
		pglBindVertexArray( 0 );
	pglBindBufferARB( GL_ARRAY_BUFFER_ARB, 0 );
	return true;
}

static void R_DOF_EnsureTarget( int w, int h, GLint prev_fbo )
{
	if( g_dof.src_fbo && g_dof.tex_w == w && g_dof.tex_h == h )
		return;
	if( !g_dof.src_fbo ) pglGenFramebuffers( 1, &g_dof.src_fbo );
	if( !g_dof.color_tex ) pglGenTextures( 1, &g_dof.color_tex );
	if( !g_dof.depth_tex ) pglGenTextures( 1, &g_dof.depth_tex );

	pglBindTexture( GL_TEXTURE_2D, g_dof.color_tex );
	pglTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
	pglTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
	pglTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
	pglTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
	pglTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL );

	pglBindTexture( GL_TEXTURE_2D, g_dof.depth_tex );
	pglTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
	pglTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
	pglTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
	pglTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
	pglTexImage2D( GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, w, h, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL );

	pglBindFramebuffer( GL_FRAMEBUFFER, g_dof.src_fbo );
	pglFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_dof.color_tex, 0 );
	pglFramebufferTexture2D( GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, g_dof.depth_tex, 0 );
	pglBindFramebuffer( GL_FRAMEBUFFER, prev_fbo );
	g_dof.tex_w = w;
	g_dof.tex_h = h;
}

void R_InitDOF( void )
{
	memset( &g_dof, 0, sizeof( g_dof ));
	g_dof.smooth_focus = 130.0f;
	gEngfuncs.Cvar_RegisterVariable( &r_dof );
	gEngfuncs.Cvar_RegisterVariable( &r_dof_focus );
	gEngfuncs.Cvar_RegisterVariable( &r_dof_range );
	gEngfuncs.Cvar_RegisterVariable( &r_dof_blur );
	p_r_dof = gEngfuncs.pfnGetCvarPointer( "r_dof" );
	p_r_dof_focus = gEngfuncs.pfnGetCvarPointer( "r_dof_focus" );
	p_r_dof_range = gEngfuncs.pfnGetCvarPointer( "r_dof_range" );
	p_r_dof_blur = gEngfuncs.pfnGetCvarPointer( "r_dof_blur" );
}

void R_ShutdownDOF( void )
{
	if( g_dof.src_fbo ) pglDeleteFramebuffers( 1, &g_dof.src_fbo );
	if( g_dof.color_tex ) pglDeleteTextures( 1, &g_dof.color_tex );
	if( g_dof.depth_tex ) pglDeleteTextures( 1, &g_dof.depth_tex );
	if( g_dof.vbo ) pglDeleteBuffersARB( 1, &g_dof.vbo );
	if( g_dof.vao && pglDeleteVertexArrays ) pglDeleteVertexArrays( 1, &g_dof.vao );
	if( g_dof.prog && pglDeleteObjectARB ) pglDeleteObjectARB( g_dof.prog );
	if( g_dof.vs && pglDeleteObjectARB ) pglDeleteObjectARB( g_dof.vs );
	if( g_dof.fs && pglDeleteObjectARB ) pglDeleteObjectARB( g_dof.fs );
}

void R_RenderDOF( void )
{
	GLint prev_fbo = 0;
	int x, y, w, h;
	float zfar, focus, target_focus;

	if( !p_r_dof || !p_r_dof->value || !p_r_dof_blur || p_r_dof_blur->value <= 0.01f ) return;
	if( !FBitSet( RI.rvp.flags, RF_DRAW_WORLD ) || FBitSet( RI.rvp.flags, RF_DRAW_CUBEMAP | RF_ONLY_CLIENTDRAW )) return;
	if( !R_DOF_InitResources()) return;

	x = RI.rvp.viewport[0]; y = RI.rvp.viewport[1];
	w = RI.rvp.viewport[2]; h = RI.rvp.viewport[3];
	if( w <= 0 || h <= 0 ) return;

	pglGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &prev_fbo );
	R_DOF_EnsureTarget( w, h, prev_fbo );
	pglBindFramebuffer( GL_FRAMEBUFFER, prev_fbo );

	pglBindFramebuffer( GL_READ_FRAMEBUFFER, prev_fbo );
	pglBindFramebuffer( GL_DRAW_FRAMEBUFFER, g_dof.src_fbo );
	pglBlitFramebuffer( x, y, x + w, y + h, 0, 0, w, h, GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT, GL_NEAREST );

	zfar = RI.farClip > 8.0f ? RI.farClip : 4096.0f;
	if( p_r_dof_focus->value > 0.0f )
		focus = p_r_dof_focus->value;
	else
	{
		float center_d = 1.0f;
		pglBindFramebuffer( GL_READ_FRAMEBUFFER, g_dof.src_fbo );
		pglReadPixels( w / 2, h / 2, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &center_d );
		float zndc = center_d * 2.0f - 1.0f;
		float denom = zfar + 4.0f - zndc * ( zfar - 4.0f );
		target_focus = ( denom > 0.0001f ) ? ( 2.0f * 4.0f * zfar ) / denom : 130.0f;
		if( target_focus > 150.0f ) target_focus = 150.0f;
		if( !( target_focus >= 80.0f )) target_focus = 80.0f;
		g_dof.smooth_focus += ( target_focus - g_dof.smooth_focus ) * 0.15f;
		focus = g_dof.smooth_focus;
	}

	pglBindFramebuffer( GL_FRAMEBUFFER, prev_fbo );
	pglDisable( GL_DEPTH_TEST );
	pglDepthMask( GL_FALSE );
	pglDisable( GL_BLEND );
	pglDisable( GL_ALPHA_TEST );
	pglDisable( GL_CULL_FACE );

	pglUseProgramObjectARB( g_dof.prog );
	pglUniform1iARB( g_dof.u_color, 0 );
	pglUniform1iARB( g_dof.u_depth, 1 );
	pglUniform1fARB( g_dof.u_texel_x, 1.0f / (float)w );
	pglUniform1fARB( g_dof.u_texel_y, 1.0f / (float)h );
	pglUniform1fARB( g_dof.u_focus, focus );
	pglUniform1fARB( g_dof.u_range, p_r_dof_range->value > 1.0f ? p_r_dof_range->value : 240.0f );
	pglUniform1fARB( g_dof.u_blur, p_r_dof_blur->value );
	pglUniform1fARB( g_dof.u_zfar, zfar );

	pglActiveTextureARB( GL_TEXTURE0_ARB );
	pglBindTexture( GL_TEXTURE_2D, g_dof.color_tex );
	pglActiveTextureARB( GL_TEXTURE1_ARB );
	pglBindTexture( GL_TEXTURE_2D, g_dof.depth_tex );

	if( g_dof.vao && pglBindVertexArray )
		pglBindVertexArray( g_dof.vao );
	else
	{
		pglBindBufferARB( GL_ARRAY_BUFFER_ARB, g_dof.vbo );
		pglEnableVertexAttribArrayARB( 0 );
		pglVertexAttribPointerARB( 0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof( float ), (void *)0 );
		pglEnableVertexAttribArrayARB( 1 );
		pglVertexAttribPointerARB( 1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof( float ), (void *)( 2 * sizeof( float )));
	}

	pglDrawArrays( GL_TRIANGLE_STRIP, 0, 4 );

	if( g_dof.vao && pglBindVertexArray )
		pglBindVertexArray( 0 );
	pglBindBufferARB( GL_ARRAY_BUFFER_ARB, 0 );
	pglUseProgramObjectARB( 0 );
	pglActiveTextureARB( GL_TEXTURE1_ARB );
	pglBindTexture( GL_TEXTURE_2D, 0 );
	pglActiveTextureARB( GL_TEXTURE0_ARB );
	pglDepthMask( GL_TRUE );
	pglEnable( GL_DEPTH_TEST );
}
