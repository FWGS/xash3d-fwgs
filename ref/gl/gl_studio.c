/*
gl_studio.c - studio model renderer
Copyright (C) 2010 Uncle Mike

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.
*/

#include "gl_local.h"
#include "xash3d_mathlib.h"
#include "const.h"
#include "r_studioint.h"
#include "triangleapi.h"
#include "studio.h"
#include "pm_local.h"

#define EVENT_CLIENT	5000	// less than this value it's a server-side studio events
#define MAX_LOCALLIGHTS	4

typedef struct
{
	char		name[MAX_OSPATH];
	char		modelname[MAX_OSPATH];
	model_t		*model;
} player_model_t;

// never gonna change, just shut up const warning
CVAR_DEFINE_AUTO( r_shadows, "0", 0, "draw ugly shadows" );
CVAR_DEFINE_AUTO( r_studio_lambert, "1", FCVAR_GLCONFIG, "enable modified Lambert shading on studio models (0-1)" );
CVAR_DEFINE_AUTO( r_studio_elights, "1", FCVAR_GLCONFIG, "enable dynamic entity lights on studio models (0-1)" );
CVAR_DEFINE_AUTO( r_studio_lighting_environment, "0", FCVAR_GLCONFIG, "apply map ambient lighting as an ambient floor on studio models (0-1)" );

static const vec3_t hullcolor[8] =
{
{ 1.0f, 1.0f, 1.0f },
{ 1.0f, 0.5f, 0.5f },
{ 0.5f, 1.0f, 0.5f },
{ 1.0f, 1.0f, 0.5f },
{ 0.5f, 0.5f, 1.0f },
{ 1.0f, 0.5f, 1.0f },
{ 0.5f, 1.0f, 1.0f },
{ 1.0f, 1.0f, 1.0f },
};

typedef struct sortedmesh_s
{
	mstudiomesh_t	*mesh;
	int		flags;			// face flags
} sortedmesh_t;

enum
{
    STUDIO_MATERIAL_PBR,
    STUDIO_MATERIAL_ROUGHNESS,
    STUDIO_MATERIAL_SPECULAR,
    STUDIO_MATERIAL_GLOSS,
    STUDIO_MATERIAL_COUNT
};
typedef struct
{
	double		time;
	double		frametime;
	int		framecount;		// studio framecount
	qboolean		interpolate;
	int		rendermode;
	float		blend;			// blend value

	// bones
	matrix3x4		rotationmatrix;
	matrix3x4		bonestransform[MAXSTUDIOBONES];
	matrix3x4		lighttransform[MAXSTUDIOBONES];

	// boneweighting stuff
	matrix3x4		worldtransform[MAXSTUDIOBONES];

	// cached bones
	matrix3x4		cached_bonestransform[MAXSTUDIOBONES];
	matrix3x4		cached_lighttransform[MAXSTUDIOBONES];
	char		cached_bonenames[MAXSTUDIOBONES][32];
	int		cached_numbones;		// number of bones in cache

	sortedmesh_t	meshes[MAXSTUDIOMESHES];	// sorted meshes
	vec3_t		verts[MAXSTUDIOVERTS];
	vec3_t		norms[MAXSTUDIOVERTS];
	vec3_t		tangents[MAXSTUDIOVERTS];
	vec3_t		bitangents[MAXSTUDIOVERTS];
	rgbdata_t		*normalmap;
	rgbdata_t		*materialmaps[STUDIO_MATERIAL_COUNT];
	int		texturewidth;
	int		textureheight;
	qboolean		pbrReflectionPass;
	qboolean		fresnelReflectionPass;

	// lighting state
	float		ambientlight;
	float		shadelight;
	vec3_t		lightvec;			// averaging light direction
	vec3_t		lightspot;		// shadow spot
	vec3_t		lightcolor;		// averaging lightcolor
	vec3_t		blightvec[MAXSTUDIOBONES];	// bone light vecs
	vec3_t		lightvalues[MAXSTUDIOVERTS];	// precomputed lightvalues per each shared vertex of submodel

	// chrome stuff
	vec3_t		chrome_origin;
	vec2_t		chrome[MAXSTUDIOVERTS];	// texture coords for surface normals
	vec3_t		chromeright[MAXSTUDIOBONES];	// chrome vector "right" in bone reference frames
	vec3_t		chromeup[MAXSTUDIOBONES];	// chrome vector "up" in bone reference frames
	int		chromeage[MAXSTUDIOBONES];	// last time chrome vectors were updated
	float		chromeRoughness;

	// glowshell stuff
	int		normaltable[MAXSTUDIOVERTS];	// glowshell uses this

	// elights cache
	int		numlocallights;
	int		lightage[MAXSTUDIOBONES];
	dlight_t		*locallight[MAX_LOCALLIGHTS];
	int		locallightcolor[MAX_LOCALLIGHTS][3];
	vec4_t		lightpos[MAXSTUDIOVERTS][MAX_LOCALLIGHTS];
	vec3_t		lightbonepos[MAXSTUDIOBONES][MAX_LOCALLIGHTS];
	float		locallightR2[MAX_LOCALLIGHTS];

	// playermodels
	player_model_t  player_models[MAX_CLIENTS];

	// drawelements renderer
	vec3_t			arrayverts[MAXSTUDIOVERTS];
	vec3_t			arraynormals[MAXSTUDIOVERTS];
	vec4_t			arraytangents[MAXSTUDIOVERTS];
	vec2_t			arraycoord[MAXSTUDIOVERTS];
	unsigned short	arrayelems[MAXSTUDIOVERTS*6];
	GLubyte			arraycolor[MAXSTUDIOVERTS][4];
	uint			numverts;
	uint			numelems;
	qboolean		array_overflow;
} studio_draw_state_t;

// studio-related cvars
CVAR_DEFINE_AUTO( r_studio_sort_textures, "0", FCVAR_GLCONFIG, "change draw order for additive meshes" );
CVAR_DEFINE_AUTO( r_studio_drawelements, "1", FCVAR_GLCONFIG, "use glDrawElements for studiomodels" );
CVAR_DEFINE_AUTO( r_studio_shader, "0", FCVAR_GLCONFIG, "use GLSL for Studio compatibility draw path; Core Profile requires GLSL" );
CVAR_DEFINE_AUTO( r_studio_builtin_renderer, "0", 0, "use built-in studio model renderer instead of the one provided by client library (debugging)" );
static cvar_t			*cl_righthand = NULL;

static r_studio_interface_t	*pStudioDraw;
static studio_draw_state_t	g_studio;		// global studio state
static rgbdata_t			*r_studio_normalmaps[MAX_TEXTURES];
static qboolean			r_studio_normalmaps_checked[MAX_TEXTURES];
static rgbdata_t			*r_studio_materialmaps[STUDIO_MATERIAL_COUNT][MAX_TEXTURES];
static qboolean			r_studio_materialmaps_checked[STUDIO_MATERIAL_COUNT][MAX_TEXTURES];
static const char *r_studio_materialmap_names[STUDIO_MATERIAL_COUNT] =
{
    "pbr",
    "roughness",
    "specular",
    "gloss"
};
// global variables

/*
 * Studio GLSL program lifecycle.
 * The program is created only while a valid GL context is current.
 * Rendering integration is intentionally separate from this lifecycle.
 */
#if !XASH_GL_STATIC
typedef struct studio_shader_state_s
{
	GLhandleARB program;
	GLhandleARB vertex_shader;
	GLhandleARB fragment_shader;
	GLint model_location;
	GLint view_location;
	GLint projection_location;
	GLint normal_location;
	GLint diffuse_location;
	GLint vertex_color_location;
	GLint normal_lighting_location;
	GLint alpha_test_location;
	GLint alpha_ref_location;
	GLint color_scale_location;
	qboolean initialized;
	GLuint vao, vbo, ebo;
} studio_shader_state_t;

static studio_shader_state_t g_studio_shader;

static const char *R_StudioShaderVertexSource( void )
{
	if( glConfig.context == CONTEXT_TYPE_GL_CORE )
		return
			"#version 330 core\n"
			"layout(location=0) in vec3 a_Position;\n"
			"layout(location=1) in vec3 a_Normal;\n"
			"layout(location=3) in vec2 a_TexCoord;\n"
			"layout(location=4) in vec4 a_Color;\n"
			"uniform mat4 u_Model; uniform mat4 u_View; uniform mat4 u_Projection;\n"
			"uniform mat3 u_NormalMatrix;\n"
			"out vec2 v_TexCoord; out vec4 v_Color; out vec3 v_Normal;\n"
			"void main(){ v_Normal=normalize(u_NormalMatrix*a_Normal); gl_Position=u_Projection*u_View*u_Model*vec4(a_Position,1.0); v_TexCoord=a_TexCoord; v_Color=a_Color; }\n";
#if XASH_GLES
	return
		"attribute vec3 a_Position; attribute vec3 a_Normal; attribute vec4 a_Tangent;\n"
		"attribute vec2 a_TexCoord; attribute vec4 a_Color;\n"
		"varying vec2 v_TexCoord; varying vec4 v_Color;\n"
		"void main(){ gl_Position=vec4(a_Position,1.0); v_TexCoord=a_TexCoord; v_Color=a_Color; }\n";
#else
	return
		"#version 120\n"
		"attribute vec3 a_Position; attribute vec3 a_Normal; attribute vec4 a_Tangent;\n"
		"attribute vec2 a_TexCoord; attribute vec4 a_Color;\n"
		"varying vec2 v_TexCoord; varying vec4 v_Color;\n"
		"void main(){ gl_Position=gl_ModelViewProjectionMatrix*vec4(a_Position,1.0); v_TexCoord=a_TexCoord; v_Color=a_Color; }\n";
#endif
}

static const char *R_StudioShaderFragmentSource( void )
{
	if( glConfig.context == CONTEXT_TYPE_GL_CORE )
		return
			"#version 330 core\n"
			"in vec2 v_TexCoord; in vec4 v_Color; in vec3 v_Normal; out vec4 out_Color;\n"
			"uniform sampler2D u_DiffuseMap; uniform int u_UseVertexColor; uniform int u_UseNormalLighting;\n"
			"uniform int u_AlphaTest; uniform float u_AlphaRef; uniform float u_ColorScale;\n"
			"void main(){ vec4 color=texture(u_DiffuseMap,v_TexCoord)*(u_UseVertexColor!=0?v_Color:vec4(1.0)); if(u_AlphaTest!=0 && color.a<=u_AlphaRef) discard; color.rgb*=u_ColorScale; out_Color=color; if(u_UseNormalLighting!=0){ float ndl=max(dot(normalize(v_Normal),normalize(vec3(0.25,0.5,0.85))),0.0); out_Color.rgb*=0.25+0.75*ndl; } }\n";
#if XASH_GLES
	return
		"precision mediump float; varying vec2 v_TexCoord; varying vec4 v_Color;\n"
		"uniform sampler2D u_DiffuseMap; uniform int u_UseVertexColor;\n"
		"void main(){ gl_FragColor=texture2D(u_DiffuseMap,v_TexCoord)*(u_UseVertexColor!=0?v_Color:vec4(1.0)); }\n";
#else
	return
		"#version 120\n"
		"varying vec2 v_TexCoord; varying vec4 v_Color; uniform sampler2D u_DiffuseMap; uniform int u_UseVertexColor;\n"
		"void main(){ gl_FragColor=texture2D(u_DiffuseMap,v_TexCoord)*(u_UseVertexColor!=0?v_Color:vec4(1.0)); }\n";
#endif
}

static void R_StudioPrintShaderLog( GLhandleARB object, const char *stage )
{
	GLint log_length = 0;
	GLsizei written = 0;
	char log[2048];

	if( !object )
		return;

	pglGetObjectParameterivARB( object, GL_OBJECT_INFO_LOG_LENGTH_ARB, &log_length );
	if( log_length <= 1 )
	{
		gEngfuncs.Con_Printf( "Studio GLSL: %s failed (driver supplied no info log)\n", stage );
		return;
	}

	pglGetInfoLogARB( object, sizeof( log ) - 1, &written, log );
	if( written < 0 )
		written = 0;
	if( written >= (GLsizei)sizeof( log ))
		written = sizeof( log ) - 1;
	log[written] = '\0';
	gEngfuncs.Con_Printf( "Studio GLSL: %s failed:\n%s\n", stage, log );
}

static qboolean R_StudioCompileShader( GLhandleARB shader, const char *source )
{
	GLint compiled = 0;
	const GLcharARB *sources[1];

	sources[0] = (const GLcharARB *)source;
	pglShaderSourceARB( shader, 1, sources, NULL );
	pglCompileShaderARB( shader );
	pglGetObjectParameterivARB( shader, GL_OBJECT_COMPILE_STATUS_ARB, &compiled );
	if( !compiled )
		R_StudioPrintShaderLog( shader, "shader compilation" );
	return compiled ? true : false;
}

static void R_StudioShaderDeleteProgram( void )
{
	if( g_studio_shader.vao )
	{
		pglDeleteVertexArrays( 1, &g_studio_shader.vao );
		g_studio_shader.vao = 0;
	}
	if( g_studio_shader.vbo )
	{
		pglDeleteBuffersARB( 1, &g_studio_shader.vbo );
		g_studio_shader.vbo = 0;
	}
	if( g_studio_shader.ebo )
	{
		pglDeleteBuffersARB( 1, &g_studio_shader.ebo );
		g_studio_shader.ebo = 0;
	}
	g_studio_shader.model_location = -1;
	g_studio_shader.view_location = -1;
	g_studio_shader.projection_location = -1;
	g_studio_shader.normal_location = -1;
	g_studio_shader.diffuse_location = -1;
	g_studio_shader.vertex_color_location = -1;
	g_studio_shader.normal_lighting_location = -1;
	g_studio_shader.alpha_test_location = -1;
	g_studio_shader.alpha_ref_location = -1;
	g_studio_shader.color_scale_location = -1;
	if( g_studio_shader.program )
	{
#if XASH_GLES
		pglDeleteProgram( g_studio_shader.program );
#else
		if( glConfig.context == CONTEXT_TYPE_GL_CORE )
			pglDeleteProgram( g_studio_shader.program );
		else
			pglDeleteObjectARB( g_studio_shader.program );
#endif
		g_studio_shader.program = 0;
	}
}

static void R_StudioShaderShutdown( void )
{
	if( g_studio_shader.vertex_shader )
		pglDeleteObjectARB( g_studio_shader.vertex_shader );
	if( g_studio_shader.fragment_shader )
		pglDeleteObjectARB( g_studio_shader.fragment_shader );
	g_studio_shader.vertex_shader = 0;
	g_studio_shader.fragment_shader = 0;
	R_StudioShaderDeleteProgram();
	g_studio_shader.initialized = false;
}

static void R_StudioShaderInit( void )
{
	GLint linked = 0;

	R_StudioShaderShutdown();
	if( !GL_Support( GL_SHADER_OBJECTS_EXT ))
		return;

	g_studio_shader.vertex_shader = pglCreateShaderObjectARB( GL_VERTEX_SHADER_ARB );
	g_studio_shader.fragment_shader = pglCreateShaderObjectARB( GL_FRAGMENT_SHADER_ARB );
	if( !g_studio_shader.vertex_shader || !g_studio_shader.fragment_shader )
		goto failed;

	if( !R_StudioCompileShader( g_studio_shader.vertex_shader, R_StudioShaderVertexSource() ))
		goto failed;
	if( !R_StudioCompileShader( g_studio_shader.fragment_shader, R_StudioShaderFragmentSource() ))
		goto failed;

	g_studio_shader.program = pglCreateProgramObjectARB();
	if( !g_studio_shader.program )
		goto failed;

	pglAttachObjectARB( g_studio_shader.program, g_studio_shader.vertex_shader );
	pglAttachObjectARB( g_studio_shader.program, g_studio_shader.fragment_shader );
	/* Keep attribute locations stable across compatibility drivers. */
	pglBindAttribLocationARB( g_studio_shader.program, 0, "a_Position" );
	pglBindAttribLocationARB( g_studio_shader.program, 1, "a_Normal" );
	pglBindAttribLocationARB( g_studio_shader.program, 2, "a_Tangent" );
	pglBindAttribLocationARB( g_studio_shader.program, 3, "a_TexCoord" );
	pglBindAttribLocationARB( g_studio_shader.program, 4, "a_Color" );
	pglLinkProgramARB( g_studio_shader.program );

#if XASH_GLES
	pglGetProgramiv( g_studio_shader.program, GL_OBJECT_LINK_STATUS_ARB, (GLuint *)&linked );
#else
	if( glConfig.context == CONTEXT_TYPE_GL_CORE )
		pglGetProgramiv( g_studio_shader.program, GL_OBJECT_LINK_STATUS_ARB, (GLuint *)&linked );
	else
		pglGetObjectParameterivARB( g_studio_shader.program, GL_OBJECT_LINK_STATUS_ARB, &linked );
#endif

	if( !linked )
	{
		R_StudioPrintShaderLog( g_studio_shader.program, "program link" );
		goto failed;
	}

	/* Cache locations once; a missing required Core uniform is an init error. */
	g_studio_shader.model_location = pglGetUniformLocationARB( g_studio_shader.program, "u_Model" );
	g_studio_shader.view_location = pglGetUniformLocationARB( g_studio_shader.program, "u_View" );
	g_studio_shader.projection_location = pglGetUniformLocationARB( g_studio_shader.program, "u_Projection" );
	g_studio_shader.normal_location = pglGetUniformLocationARB( g_studio_shader.program, "u_NormalMatrix" );
	g_studio_shader.diffuse_location = pglGetUniformLocationARB( g_studio_shader.program, "u_DiffuseMap" );
	g_studio_shader.vertex_color_location = pglGetUniformLocationARB( g_studio_shader.program, "u_UseVertexColor" );
	g_studio_shader.normal_lighting_location = pglGetUniformLocationARB( g_studio_shader.program, "u_UseNormalLighting" );
	g_studio_shader.alpha_test_location = pglGetUniformLocationARB( g_studio_shader.program, "u_AlphaTest" );
	g_studio_shader.alpha_ref_location = pglGetUniformLocationARB( g_studio_shader.program, "u_AlphaRef" );
	g_studio_shader.color_scale_location = pglGetUniformLocationARB( g_studio_shader.program, "u_ColorScale" );
	if( glConfig.context == CONTEXT_TYPE_GL_CORE &&
		( g_studio_shader.model_location < 0 || g_studio_shader.view_location < 0 ||
		  g_studio_shader.projection_location < 0 || g_studio_shader.normal_location < 0 ||
		  g_studio_shader.diffuse_location < 0 || g_studio_shader.vertex_color_location < 0 ||
		  g_studio_shader.normal_lighting_location < 0 ||
		  g_studio_shader.alpha_test_location < 0 || g_studio_shader.alpha_ref_location < 0 ||
		  g_studio_shader.color_scale_location < 0 ))
	{
		gEngfuncs.Con_Printf( "Studio GLSL: required Core Profile uniform is missing\n" );
		goto failed;
	}

	/* Core Profile requires VAO/VBO/EBO; client-side arrays are not legal. */
	if( glConfig.context == CONTEXT_TYPE_GL_CORE )
	{
		GLint old_vao = 0;
		if( !GL_Support( GL_ARB_VERTEX_ARRAY_OBJECT_EXT ) || !GL_Support( GL_ARB_VERTEX_BUFFER_OBJECT_EXT ) )
			goto failed;
		pglGetIntegerv( GL_VERTEX_ARRAY_BINDING, &old_vao );
		pglGenVertexArrays( 1, &g_studio_shader.vao );
		pglGenBuffersARB( 1, &g_studio_shader.vbo );
		pglGenBuffersARB( 1, &g_studio_shader.ebo );
		if( !g_studio_shader.vao || !g_studio_shader.vbo || !g_studio_shader.ebo )
			goto failed;
		pglBindVertexArray( g_studio_shader.vao );
		pglBindBufferARB( GL_ELEMENT_ARRAY_BUFFER_ARB, g_studio_shader.ebo );
		pglBindVertexArray( old_vao );
	}

	g_studio_shader.initialized = true;
	return;

failed:
	R_StudioShaderShutdown();
	if( glConfig.context == CONTEXT_TYPE_GL_CORE )
		gEngfuncs.Con_Printf( "Studio GLSL: Core Profile initialization failed; Studio draw calls will be skipped\n" );
	else
		gEngfuncs.Con_Printf( "Studio GLSL: initialization failed; using legacy renderer\n" );
}
#endif /* !XASH_GL_STATIC */


#if !XASH_GL_STATIC
/*
 * Scoped Studio GLSL state. The legacy renderer remains the default; these
 * helpers let a future GLSL draw path restore every vertex attribute it
 * touches without leaking program, VBO, or attribute state to other passes.
 */
#define STUDIO_SHADER_ATTRIB_COUNT 5

typedef struct studio_shader_attrib_state_s
{
	GLint enabled;
	GLint size;
	GLint type;
	GLint normalized;
	GLint stride;
	GLint buffer;
	GLvoid *pointer;
} studio_shader_attrib_state_t;

static struct
{
	GLint program;
	GLint array_buffer;
	GLint vertex_array;
	qboolean has_vertex_array;
	studio_shader_attrib_state_t attrib[STUDIO_SHADER_ATTRIB_COUNT];
	qboolean active;
} g_studio_shader_saved;

/*
 * A newly-created GL context has a fresh object namespace. Invalidate stale
 * names without issuing deletes against the new context (the old context may
 * already have been lost).
 */
void R_StudioShaderContextCreated( void )
{
	memset( &g_studio_shader, 0, sizeof( g_studio_shader ));
	g_studio_shader.model_location = -1;
	g_studio_shader.view_location = -1;
	g_studio_shader.projection_location = -1;
	g_studio_shader.normal_location = -1;
	g_studio_shader.diffuse_location = -1;
	g_studio_shader.vertex_color_location = -1;
	g_studio_shader.normal_lighting_location = -1;
	g_studio_shader.alpha_test_location = -1;
	g_studio_shader.alpha_ref_location = -1;
	g_studio_shader.color_scale_location = -1;
	memset( &g_studio_shader_saved, 0, sizeof( g_studio_shader_saved ));
}

void R_StudioShaderBegin( void )
{
	int i;

	if( !g_studio_shader.initialized || g_studio_shader_saved.active )
		return;

	pglGetIntegerv( GL_CURRENT_PROGRAM, &g_studio_shader_saved.program );
	pglGetIntegerv( GL_ARRAY_BUFFER_BINDING_ARB, &g_studio_shader_saved.array_buffer );
	g_studio_shader_saved.has_vertex_array = GL_Support( GL_ARB_VERTEX_ARRAY_OBJECT_EXT );
	if( g_studio_shader_saved.has_vertex_array )
		pglGetIntegerv( GL_VERTEX_ARRAY_BINDING, &g_studio_shader_saved.vertex_array );

	for( i = 0; i < STUDIO_SHADER_ATTRIB_COUNT; i++ )
	{
		studio_shader_attrib_state_t *state = &g_studio_shader_saved.attrib[i];

		pglGetVertexAttribivARB( i, GL_VERTEX_ATTRIB_ARRAY_ENABLED_ARB, &state->enabled );
		pglGetVertexAttribivARB( i, GL_VERTEX_ATTRIB_ARRAY_SIZE_ARB, &state->size );
		pglGetVertexAttribivARB( i, GL_VERTEX_ATTRIB_ARRAY_TYPE_ARB, &state->type );
		pglGetVertexAttribivARB( i, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED_ARB, &state->normalized );
		pglGetVertexAttribivARB( i, GL_VERTEX_ATTRIB_ARRAY_STRIDE_ARB, &state->stride );
		pglGetVertexAttribivARB( i, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING_ARB, &state->buffer );
		pglGetVertexAttribPointervARB( i, GL_VERTEX_ATTRIB_ARRAY_POINTER_ARB, &state->pointer );
	}

#if XASH_GLES
	pglUseProgramObjectARB( g_studio_shader.program );
#else
	if( glConfig.context == CONTEXT_TYPE_GL_CORE )
		pglUseProgramObjectARB( g_studio_shader.program );
	else
		pglUseProgramObjectARB( g_studio_shader.program );
#endif
	g_studio_shader_saved.active = true;
}

void R_StudioShaderEnd( void )
{
	int i;

	if( !g_studio_shader_saved.active )
		return;

	/* Attribute and element-buffer bindings belong to the VAO in Core. */
	if( g_studio_shader_saved.has_vertex_array )
		pglBindVertexArray( g_studio_shader_saved.vertex_array );

	for( i = 0; i < STUDIO_SHADER_ATTRIB_COUNT; i++ )
	{
		studio_shader_attrib_state_t *state = &g_studio_shader_saved.attrib[i];

		pglBindBufferARB( GL_ARRAY_BUFFER_ARB, state->buffer );
		pglVertexAttribPointerARB( i, state->size, state->type,
			state->normalized ? GL_TRUE : GL_FALSE, state->stride, state->pointer );
		if( state->enabled )
			pglEnableVertexAttribArrayARB( i );
		else
			pglDisableVertexAttribArrayARB( i );
	}

	pglBindBufferARB( GL_ARRAY_BUFFER_ARB, g_studio_shader_saved.array_buffer );
#if XASH_GLES
	pglUseProgramObjectARB( g_studio_shader_saved.program );
#else
	if( glConfig.context == CONTEXT_TYPE_GL_CORE )
		pglUseProgramObjectARB( g_studio_shader_saved.program );
	else
		pglUseProgramObjectARB( g_studio_shader_saved.program );
#endif
	g_studio_shader_saved.active = false;
}
#endif /* !XASH_GL_STATIC */

static qboolean m_fDoRemap;
static mstudiomodel_t *m_pSubModel;
static mstudiobodyparts_t *m_pBodyPart;
static player_info_t *m_pPlayerInfo;
static studiohdr_t *m_pStudioHeader;
static float m_flGaitMovement;
static int g_nTopColor, g_nBottomColor;	// remap colors
static int g_nFaceFlags, g_nForceFaceFlags;

/*
====================
R_StudioInit

====================
*/
void R_StudioInit( void )
{
#if !XASH_GL_STATIC
	R_StudioShaderInit();
#endif

#if XASH_PSVITA
	// don't do the same array-building work twice since that's what our FFP shim does anyway
	gEngfuncs.Cvar_FullSet( "r_studio_drawelements", "0", FCVAR_READ_ONLY );
#endif

	Matrix3x4_LoadIdentity( g_studio.rotationmatrix );

	g_studio.interpolate = true;
	g_studio.framecount = 0;
	m_fDoRemap = false;
}


/*
====================
R_StudioShutdown

Release Studio GL resources while the context is still current.
====================
*/
void R_StudioShutdown( void )
{
#if !XASH_GL_STATIC
	R_StudioShaderShutdown();
#endif
}

/*
================
R_StudioSetupTimings

init current time for a given model
================
*/
static void R_StudioSetupTimings( void )
{
	if( FBitSet( RI.rvp.flags, RF_DRAW_WORLD ))
	{
		// synchronize with server time
		g_studio.time = gp_cl->time;
		g_studio.frametime = gp_cl->time - gp_cl->oldtime;
	}
	else
	{
		// menu stuff
		g_studio.time = gp_host->realtime;
		g_studio.frametime = gp_host->frametime;
	}
}

/*
================
R_AllowFlipViewModel

should a flip the viewmodel if cl_righthand is set to 1
================
*/
static qboolean R_AllowFlipViewModel( cl_entity_t *e )
{
	if( cl_righthand && cl_righthand->value > 0 )
	{
		if( e == tr.viewent )
			return true;
	}

	return false;
}

/*
================
R_StudioComputeBBox

Compute a full bounding box for current sequence
================
*/
static qboolean R_StudioComputeBBox( vec3_t bbox[8] )
{
	cl_entity_t	*e = RI.currententity;

	if( !m_pStudioHeader )
		return false;

	vec3_t mins, maxs;
	// check if we have valid mins\maxs
	if( !VectorIsNull( RI.currentmodel->mins ) && !VectorIsNull( RI.currentmodel->maxs ))
	{
		// clipping bounding box
		VectorCopy( RI.currentmodel->mins, mins );
		VectorCopy( RI.currentmodel->maxs, maxs );
	}
	else
	{
		ClearBounds( mins, maxs );
	}

	// check sequence range
	if( e->curstate.sequence < 0 || e->curstate.sequence >= m_pStudioHeader->numseq )
		e->curstate.sequence = 0;

	mstudioseqdesc_t *pseqdesc = (mstudioseqdesc_t *)((byte *)m_pStudioHeader + m_pStudioHeader->seqindex) + e->curstate.sequence;

	// add sequence box to the model box
	AddPointToBounds( pseqdesc->bbmin, mins, maxs );
	AddPointToBounds( pseqdesc->bbmax, mins, maxs );
	vec3_t studio_mins, studio_maxs;
	ClearBounds( studio_mins, studio_maxs );

	// compute a full bounding box
	for( int i = 0; i < 8; i++ )
	{
		vec3_t p1, p2;
  		p1[0] = ( i & 1 ) ? mins[0] : maxs[0];
  		p1[1] = ( i & 2 ) ? mins[1] : maxs[1];
  		p1[2] = ( i & 4 ) ? mins[2] : maxs[2];

		Matrix3x4_VectorTransform( g_studio.rotationmatrix, p1, p2 );
		AddPointToBounds( p2, studio_mins, studio_maxs );
		if( bbox ) VectorCopy( p2, bbox[i] );
	}

	if( !bbox && R_CullModel( e, studio_mins, studio_maxs ))
		return false; // model culled
	return true; // visible
}

static void R_StudioComputeSkinMatrix( mstudioboneweight_t *boneweights, matrix3x4 result )
{
	int	numbones = 0;

	for( int i = 0; i < MAXSTUDIOBONEWEIGHTS; i++ )
	{
		if( boneweights->bone[i] != -1 )
			numbones++;
	}

	if( numbones == 4 )
	{
		vec4_t *boneMat0 = (vec4_t *)g_studio.worldtransform[boneweights->bone[0]];
		vec4_t *boneMat1 = (vec4_t *)g_studio.worldtransform[boneweights->bone[1]];
		vec4_t *boneMat2 = (vec4_t *)g_studio.worldtransform[boneweights->bone[2]];
		vec4_t *boneMat3 = (vec4_t *)g_studio.worldtransform[boneweights->bone[3]];
		float flWeight0 = boneweights->weight[0] / 255.0f;
		float flWeight1 = boneweights->weight[1] / 255.0f;
		float flWeight2 = boneweights->weight[2] / 255.0f;
		float flWeight3 = boneweights->weight[3] / 255.0f;
		float flTotal = flWeight0 + flWeight1 + flWeight2 + flWeight3;

		if( flTotal < 1.0f ) flWeight0 += 1.0f - flTotal;	// compensate rounding error

		result[0][0] = boneMat0[0][0] * flWeight0 + boneMat1[0][0] * flWeight1 + boneMat2[0][0] * flWeight2 + boneMat3[0][0] * flWeight3;
		result[0][1] = boneMat0[0][1] * flWeight0 + boneMat1[0][1] * flWeight1 + boneMat2[0][1] * flWeight2 + boneMat3[0][1] * flWeight3;
		result[0][2] = boneMat0[0][2] * flWeight0 + boneMat1[0][2] * flWeight1 + boneMat2[0][2] * flWeight2 + boneMat3[0][2] * flWeight3;
		result[0][3] = boneMat0[0][3] * flWeight0 + boneMat1[0][3] * flWeight1 + boneMat2[0][3] * flWeight2 + boneMat3[0][3] * flWeight3;
		result[1][0] = boneMat0[1][0] * flWeight0 + boneMat1[1][0] * flWeight1 + boneMat2[1][0] * flWeight2 + boneMat3[1][0] * flWeight3;
		result[1][1] = boneMat0[1][1] * flWeight0 + boneMat1[1][1] * flWeight1 + boneMat2[1][1] * flWeight2 + boneMat3[1][1] * flWeight3;
		result[1][2] = boneMat0[1][2] * flWeight0 + boneMat1[1][2] * flWeight1 + boneMat2[1][2] * flWeight2 + boneMat3[1][2] * flWeight3;
		result[1][3] = boneMat0[1][3] * flWeight0 + boneMat1[1][3] * flWeight1 + boneMat2[1][3] * flWeight2 + boneMat3[1][3] * flWeight3;
		result[2][0] = boneMat0[2][0] * flWeight0 + boneMat1[2][0] * flWeight1 + boneMat2[2][0] * flWeight2 + boneMat3[2][0] * flWeight3;
		result[2][1] = boneMat0[2][1] * flWeight0 + boneMat1[2][1] * flWeight1 + boneMat2[2][1] * flWeight2 + boneMat3[2][1] * flWeight3;
		result[2][2] = boneMat0[2][2] * flWeight0 + boneMat1[2][2] * flWeight1 + boneMat2[2][2] * flWeight2 + boneMat3[2][2] * flWeight3;
		result[2][3] = boneMat0[2][3] * flWeight0 + boneMat1[2][3] * flWeight1 + boneMat2[2][3] * flWeight2 + boneMat3[2][3] * flWeight3;
	}
	else if( numbones == 3 )
	{
		vec4_t *boneMat0 = (vec4_t *)g_studio.worldtransform[boneweights->bone[0]];
		vec4_t *boneMat1 = (vec4_t *)g_studio.worldtransform[boneweights->bone[1]];
		vec4_t *boneMat2 = (vec4_t *)g_studio.worldtransform[boneweights->bone[2]];
		float flWeight0 = boneweights->weight[0] / 255.0f;
		float flWeight1 = boneweights->weight[1] / 255.0f;
		float flWeight2 = boneweights->weight[2] / 255.0f;
		float flTotal = flWeight0 + flWeight1 + flWeight2;

		if( flTotal < 1.0f ) flWeight0 += 1.0f - flTotal;	// compensate rounding error

		result[0][0] = boneMat0[0][0] * flWeight0 + boneMat1[0][0] * flWeight1 + boneMat2[0][0] * flWeight2;
		result[0][1] = boneMat0[0][1] * flWeight0 + boneMat1[0][1] * flWeight1 + boneMat2[0][1] * flWeight2;
		result[0][2] = boneMat0[0][2] * flWeight0 + boneMat1[0][2] * flWeight1 + boneMat2[0][2] * flWeight2;
		result[0][3] = boneMat0[0][3] * flWeight0 + boneMat1[0][3] * flWeight1 + boneMat2[0][3] * flWeight2;
		result[1][0] = boneMat0[1][0] * flWeight0 + boneMat1[1][0] * flWeight1 + boneMat2[1][0] * flWeight2;
		result[1][1] = boneMat0[1][1] * flWeight0 + boneMat1[1][1] * flWeight1 + boneMat2[1][1] * flWeight2;
		result[1][2] = boneMat0[1][2] * flWeight0 + boneMat1[1][2] * flWeight1 + boneMat2[1][2] * flWeight2;
		result[1][3] = boneMat0[1][3] * flWeight0 + boneMat1[1][3] * flWeight1 + boneMat2[1][3] * flWeight2;
		result[2][0] = boneMat0[2][0] * flWeight0 + boneMat1[2][0] * flWeight1 + boneMat2[2][0] * flWeight2;
		result[2][1] = boneMat0[2][1] * flWeight0 + boneMat1[2][1] * flWeight1 + boneMat2[2][1] * flWeight2;
		result[2][2] = boneMat0[2][2] * flWeight0 + boneMat1[2][2] * flWeight1 + boneMat2[2][2] * flWeight2;
		result[2][3] = boneMat0[2][3] * flWeight0 + boneMat1[2][3] * flWeight1 + boneMat2[2][3] * flWeight2;
	}
	else if( numbones == 2 )
	{
		vec4_t *boneMat0 = (vec4_t *)g_studio.worldtransform[boneweights->bone[0]];
		vec4_t *boneMat1 = (vec4_t *)g_studio.worldtransform[boneweights->bone[1]];
		float flWeight0 = boneweights->weight[0] / 255.0f;
		float flWeight1 = boneweights->weight[1] / 255.0f;
		float flTotal = flWeight0 + flWeight1;

		if( flTotal < 1.0f ) flWeight0 += 1.0f - flTotal;	// compensate rounding error

		result[0][0] = boneMat0[0][0] * flWeight0 + boneMat1[0][0] * flWeight1;
		result[0][1] = boneMat0[0][1] * flWeight0 + boneMat1[0][1] * flWeight1;
		result[0][2] = boneMat0[0][2] * flWeight0 + boneMat1[0][2] * flWeight1;
		result[0][3] = boneMat0[0][3] * flWeight0 + boneMat1[0][3] * flWeight1;
		result[1][0] = boneMat0[1][0] * flWeight0 + boneMat1[1][0] * flWeight1;
		result[1][1] = boneMat0[1][1] * flWeight0 + boneMat1[1][1] * flWeight1;
		result[1][2] = boneMat0[1][2] * flWeight0 + boneMat1[1][2] * flWeight1;
		result[1][3] = boneMat0[1][3] * flWeight0 + boneMat1[1][3] * flWeight1;
		result[2][0] = boneMat0[2][0] * flWeight0 + boneMat1[2][0] * flWeight1;
		result[2][1] = boneMat0[2][1] * flWeight0 + boneMat1[2][1] * flWeight1;
		result[2][2] = boneMat0[2][2] * flWeight0 + boneMat1[2][2] * flWeight1;
		result[2][3] = boneMat0[2][3] * flWeight0 + boneMat1[2][3] * flWeight1;
	}
	else
	{
		Matrix3x4_Copy( result, g_studio.worldtransform[boneweights->bone[0]] );
	}
}

/*
===============
pfnGetCurrentEntity

===============
*/
static cl_entity_t *pfnGetCurrentEntity( void )
{
	return RI.currententity;
}

/*
===============
pfnPlayerInfo

===============
*/
player_info_t *pfnPlayerInfo( int index )
{
	if( !FBitSet( RI.rvp.flags, RF_DRAW_WORLD ))
		index = -1;

	return gEngfuncs.pfnPlayerInfo( index );
}

/*
===============
pfnGetPlayerState

===============
*/
static entity_state_t *R_StudioGetPlayerState( int index )
{
	if( !FBitSet( RI.rvp.flags, RF_DRAW_WORLD ) && RI.currententity )
		return &RI.currententity->curstate;

	return gEngfuncs.pfnGetPlayerState( index );
}

/*
===============
pfnGetEngineTimes

===============
*/
static void pfnGetEngineTimes( int *framecount, double *current, double *old )
{
	if( framecount ) *framecount = tr.realframecount;
	if( current ) *current = gp_cl->time;
	if( old ) *old =   gp_cl->oldtime;
}

/*
===============
pfnGetViewInfo

===============
*/
static void pfnGetViewInfo( float *origin, float *upv, float *rightv, float *forwardv )
{
	if( origin ) VectorCopy( RI.rvp.vieworigin, origin );
	if( forwardv ) VectorCopy( RI.vforward, forwardv );
	if( rightv ) VectorCopy( RI.vright, rightv );
	if( upv ) VectorCopy( RI.vup, upv );
}

/*
===============
pfnGetModelCounters

===============
*/
static void pfnGetModelCounters( int **s, int **a )
{
	*s = &g_studio.framecount;
	*a = &r_stats.c_studio_models_drawn;
}

/*
===============
pfnStudioGetBoneTransform

===============
*/
static float ****pfnStudioGetBoneTransform( void )
{
	return (float ****)g_studio.bonestransform;
}

/*
===============
pfnStudioGetLightTransform

===============
*/
static float ****pfnStudioGetLightTransform( void )
{
	return (float ****)g_studio.lighttransform;
}

/*
===============
pfnStudioGetRotationMatrix

===============
*/
static float ***pfnStudioGetRotationMatrix( void )
{
	return (float ***)g_studio.rotationmatrix;
}

/*
====================
StudioPlayerBlend

====================
*/
static void R_StudioPlayerBlend( mstudioseqdesc_t *pseqdesc, int *pBlend, float *pPitch )
{
	// calc up/down pointing
	*pBlend = (*pPitch * 3.0f);

	if( *pBlend < pseqdesc->blendstart[0] )
	{
		*pPitch -= pseqdesc->blendstart[0] / 3.0f;
		*pBlend = 0;
	}
	else if( *pBlend > pseqdesc->blendend[0] )
	{
		*pPitch -= pseqdesc->blendend[0] / 3.0f;
		*pBlend = 255;
	}
	else
	{
		if( pseqdesc->blendend[0] - pseqdesc->blendstart[0] < 0.1f ) // catch qc error
			*pBlend = 127;
		else *pBlend = 255 * (*pBlend - pseqdesc->blendstart[0]) / (pseqdesc->blendend[0] - pseqdesc->blendstart[0]);
		*pPitch = 0.0f;
	}
}

/*
====================
R_StudioLerpMovement

====================
*/
void R_StudioLerpMovement( cl_entity_t *e, double time, vec3_t origin, vec3_t angles )
{
	float	f = 1.0f;

	// don't do it if the goalstarttime hasn't updated in a while.
	// NOTE: Because we need to interpolate multiplayer characters, the interpolation time limit
	// was increased to 1.0 s., which is 2x the max lag we are accounting for.
	if( g_studio.interpolate && ( time < e->curstate.animtime + 1.0f ) && ( e->curstate.animtime != e->latched.prevanimtime ))
		f = ( time - e->curstate.animtime ) / ( e->curstate.animtime - e->latched.prevanimtime );

	// Con_Printf( "%4.2f %.2f %.2f\n", f, e->curstate.animtime, g_studio.time );
	VectorLerp( e->latched.prevorigin, f, e->curstate.origin, origin );

	if( !VectorCompareEpsilon( e->curstate.angles, e->latched.prevangles, ON_EPSILON ))
	{
		vec4_t	q, q1, q2;
		AngleQuaternion( e->curstate.angles, q1, false );
		AngleQuaternion( e->latched.prevangles, q2, false );
		QuaternionSlerp( q2, q1, f, q );
		QuaternionAngle( q, angles );
	}
	else VectorCopy( e->curstate.angles, angles );
}

/*
====================
StudioSetUpTransform

====================
*/
static void R_StudioSetUpTransform( cl_entity_t *e )
{
	vec3_t origin = Vec3( e->origin );
	vec3_t angles = Vec3( e->angles );

	// interpolate monsters position (moved into UpdateEntityFields by user request)
	if( e->curstate.movetype == MOVETYPE_STEP && !FBitSet( gp_host->features, ENGINE_COMPUTE_STUDIO_LERP ))
	{
		R_StudioLerpMovement( e, g_studio.time, origin, angles );
	}

	if( !FBitSet( gp_host->features, ENGINE_COMPENSATE_QUAKE_BUG ))
		angles[PITCH] = -angles[PITCH]; // stupid quake bug

	// don't rotate clients, only aim
	if( e->player ) angles[PITCH] = 0.0f;

	Matrix3x4_CreateFromEntity( g_studio.rotationmatrix, angles, origin, 1.0f );

	if( tr.fFlipViewModel )
	{
		g_studio.rotationmatrix[0][1] = -g_studio.rotationmatrix[0][1];
		g_studio.rotationmatrix[1][1] = -g_studio.rotationmatrix[1][1];
		g_studio.rotationmatrix[2][1] = -g_studio.rotationmatrix[2][1];
	}
}

/*
====================
StudioEstimateFrame

====================
*/
float R_StudioEstimateFrame( cl_entity_t *e, mstudioseqdesc_t *pseqdesc, double time )
{
	double	dfdt, f;

	if( g_studio.interpolate )
	{
		if( time < e->curstate.animtime ) dfdt = 0.0;
		else dfdt = (time - e->curstate.animtime) * e->curstate.framerate * pseqdesc->fps;
	}
	else dfdt = 0;

	if( pseqdesc->numframes <= 1 ) f = 0.0;
	else f = (e->curstate.frame * (pseqdesc->numframes - 1)) / 256.0f;

	f += dfdt;

	if( pseqdesc->flags & STUDIO_LOOPING )
	{
		if( pseqdesc->numframes > 1 )
			f -= (int)(f / (pseqdesc->numframes - 1)) *  (pseqdesc->numframes - 1);
		if( f < 0 ) f += (pseqdesc->numframes - 1);
	}
	else
	{
		if( f >= pseqdesc->numframes - 1.001 )
			f = pseqdesc->numframes - 1.001;
		if( f < 0.0 )  f = 0.0;
	}
	return f;
}

/*
====================
StudioEstimateInterpolant

====================
*/
static float R_StudioEstimateInterpolant( cl_entity_t *e )
{
	float	dadt = 1.0f;

	if( g_studio.interpolate && ( e->curstate.animtime >= e->latched.prevanimtime + 0.01f ))
	{
		dadt = ( g_studio.time - e->curstate.animtime ) / 0.1f;
		if( dadt > 2.0f ) dadt = 2.0f;
	}

	return dadt;
}

/*
====================
StudioFxTransform

====================
*/
static void R_StudioFxTransform( cl_entity_t *ent, matrix3x4 transform )
{
	switch( ent->curstate.renderfx )
	{
	case kRenderFxDistort:
	case kRenderFxHologram:
		if( !gEngfuncs.COM_RandomLong( 0, 49 ))
		{
			int	axis = gEngfuncs.COM_RandomLong( 0, 1 );

			if( axis == 1 ) axis = 2; // choose between x & z
			VectorScale( transform[axis], gEngfuncs.COM_RandomFloat( 1.0f, 1.484f ), transform[axis] );
		}
		else if( !gEngfuncs.COM_RandomLong( 0, 49 ))
		{
			int	axis = gEngfuncs.COM_RandomLong( 0, 1 );

			if( axis == 1 ) axis = 2; // choose between x & z
			float offset = gEngfuncs.COM_RandomFloat( -10.0f, 10.0f );
			transform[gEngfuncs.COM_RandomLong( 0, 2 )][3] += offset;
		}
		break;
	case kRenderFxExplode:
		{
			float scale = 1.0f + ( g_studio.time - ent->curstate.animtime ) * 10.0f;
			if( scale > 2.0f ) scale = 2.0f; // don't blow up more than 200%

			transform[0][1] *= scale;
			transform[1][1] *= scale;
			transform[2][1] *= scale;
		}
		break;
	}
}

/*
====================
StudioCalcBoneAdj

====================
*/
static void R_StudioCalcBoneAdj( float dadt, float *adj, const byte *pcontroller1, const byte *pcontroller2, byte mouthopen )
{
	mstudiobonecontroller_t	*pbonecontroller = (mstudiobonecontroller_t *)((byte *)m_pStudioHeader + m_pStudioHeader->bonecontrollerindex);

	for( int j = 0; j < m_pStudioHeader->numbonecontrollers; j++ )
	{
		float value = 0.0f;
		int i = pbonecontroller[j].index;

		if( i == STUDIO_MOUTH )
		{
			// mouth hardcoded at controller 4
			value = (float)mouthopen / 64.0f;
			value = bound( 0.0f, value, 1.0f );
			value = (1.0f - value) * pbonecontroller[j].start + value * pbonecontroller[j].end;
		}
		else if( i < 4 )
		{
			// check for 360% wrapping
			if( FBitSet( pbonecontroller[j].type, STUDIO_RLOOP ))
			{
				if( abs( pcontroller1[i] - pcontroller2[i] ) > 128 )
				{
					int a = (pcontroller1[i] + 128) % 256;
					int b = (pcontroller2[i] + 128) % 256;
					value = (( a * dadt ) + ( b * ( 1.0f - dadt )) - 128) * (360.0f / 256.0f) + pbonecontroller[j].start;
				}
				else
				{
					value = ((pcontroller1[i] * dadt + (pcontroller2[i]) * (1.0f - dadt))) * (360.0f / 256.0f) + pbonecontroller[j].start;
				}
			}
			else
			{
				value = (pcontroller1[i] * dadt + pcontroller2[i] * (1.0f - dadt)) / 255.0f;
				value = bound( 0.0f, value, 1.0f );
				value = (1.0f - value) * pbonecontroller[j].start + value * pbonecontroller[j].end;
			}
		}

		switch( pbonecontroller[j].type & STUDIO_TYPES )
		{
		case STUDIO_XR:
		case STUDIO_YR:
		case STUDIO_ZR:
			adj[j] = DEG2RAD( value );
			break;
		case STUDIO_X:
		case STUDIO_Y:
		case STUDIO_Z:
			adj[j] = value;
			break;
		}
	}
}

/*
====================
StudioCalcRotations

====================
*/
static void R_StudioCalcRotations( cl_entity_t *e, float pos[][3], vec4_t *q, mstudioseqdesc_t *pseqdesc, mstudioanim_t *panim, float f )
{
	float adj[MAXSTUDIOCONTROLLERS];

	// bah, fix this bug with changing sequences too fast
	if( f > pseqdesc->numframes - 1 )
	{
		f = 0.0f;
	}
	else if( f < -0.01f )
	{
		// BUG ( somewhere else ) but this code should validate this data.
		// This could cause a crash if the frame # is negative, so we'll go ahead
		// and clamp it here
		f = -0.01f;
	}

	int frame = (int)f;
	float dadt = R_StudioEstimateInterpolant( e );
	float s = (f - frame);

	// add in programtic controllers
	mstudiobone_t *pbone = (mstudiobone_t *)((byte *)m_pStudioHeader + m_pStudioHeader->boneindex);

	R_StudioCalcBoneAdj( dadt, adj, e->curstate.controller, e->latched.prevcontroller, e->mouth.mouthopen );

	for( int i = 0; i < m_pStudioHeader->numbones; i++, pbone++, panim++ )
		R_StudioCalcBones( frame, s, pbone, panim, adj, pos[i], q[i] );

	if( pseqdesc->motiontype & STUDIO_X ) pos[pseqdesc->motionbone][0] = 0.0f;
	if( pseqdesc->motiontype & STUDIO_Y ) pos[pseqdesc->motionbone][1] = 0.0f;
	if( pseqdesc->motiontype & STUDIO_Z ) pos[pseqdesc->motionbone][2] = 0.0f;
}

/*
====================
StudioMergeBones

====================
*/
static void R_StudioMergeBones( cl_entity_t *e, model_t *m_pSubModel )
{
	static vec4_t	q[MAXSTUDIOBONES];
	static float	pos[MAXSTUDIOBONES][3];

	if( e->curstate.sequence >=  m_pStudioHeader->numseq )
		e->curstate.sequence = 0;

	mstudioseqdesc_t *pseqdesc = (mstudioseqdesc_t *)((byte *)m_pStudioHeader + m_pStudioHeader->seqindex) + e->curstate.sequence;
	float f = R_StudioEstimateFrame( e, pseqdesc, g_studio.time );

	mstudioanim_t *panim = gEngfuncs.R_StudioGetAnim( m_pStudioHeader, m_pSubModel, pseqdesc );
	R_StudioCalcRotations( e, pos, q, pseqdesc, panim, f );
	mstudiobone_t *pbones = (mstudiobone_t *)((byte *)m_pStudioHeader + m_pStudioHeader->boneindex);

	for( int i = 0; i < m_pStudioHeader->numbones; i++ )
	{
		int j;
		for( j = 0; j < g_studio.cached_numbones; j++ )
		{
			if( !Q_stricmp( pbones[i].name, g_studio.cached_bonenames[j] ))
			{
				Matrix3x4_Copy( g_studio.bonestransform[i], g_studio.cached_bonestransform[j] );
				Matrix3x4_Copy( g_studio.lighttransform[i], g_studio.cached_lighttransform[j] );
				break;
			}
		}

		if( j >= g_studio.cached_numbones )
		{
			matrix3x4 bonematrix;
			Matrix3x4_FromOriginQuat( bonematrix, q[i], pos[i] );
			if( pbones[i].parent == -1 )
			{
				Matrix3x4_ConcatTransforms( g_studio.bonestransform[i], g_studio.rotationmatrix, bonematrix );
				Matrix3x4_Copy( g_studio.lighttransform[i], g_studio.bonestransform[i] );

				// apply client-side effects to the transformation matrix
				R_StudioFxTransform( e, g_studio.bonestransform[i] );
			}
			else
			{
				Matrix3x4_ConcatTransforms( g_studio.bonestransform[i], g_studio.bonestransform[pbones[i].parent], bonematrix );
				Matrix3x4_ConcatTransforms( g_studio.lighttransform[i], g_studio.lighttransform[pbones[i].parent], bonematrix );
			}
		}
	}
}

/*
====================
StudioSetupBones

====================
*/
static void R_StudioSetupBones( cl_entity_t *e )
{
	static vec3_t	pos[MAXSTUDIOBONES];
	static vec4_t	q[MAXSTUDIOBONES];
	static vec3_t	pos2[MAXSTUDIOBONES];
	static vec4_t	q2[MAXSTUDIOBONES];
	static vec3_t	pos3[MAXSTUDIOBONES];
	static vec4_t	q3[MAXSTUDIOBONES];
	static vec3_t	pos4[MAXSTUDIOBONES];
	static vec4_t	q4[MAXSTUDIOBONES];

	if( e->curstate.sequence >= m_pStudioHeader->numseq )
		e->curstate.sequence = 0;

	mstudioseqdesc_t *pseqdesc = (mstudioseqdesc_t *)((byte *)m_pStudioHeader + m_pStudioHeader->seqindex) + e->curstate.sequence;
	float f = R_StudioEstimateFrame( e, pseqdesc, g_studio.time );

	mstudioanim_t *panim = gEngfuncs.R_StudioGetAnim( m_pStudioHeader, RI.currentmodel, pseqdesc );
	R_StudioCalcRotations( e, pos, q, pseqdesc, panim, f );

	if( pseqdesc->numblends > 1 )
	{
		panim += m_pStudioHeader->numbones;
		R_StudioCalcRotations( e, pos2, q2, pseqdesc, panim, f );

		float dadt = R_StudioEstimateInterpolant( e );
		float s = (e->curstate.blending[0] * dadt + e->latched.prevblending[0] * (1.0f - dadt)) / 255.0f;

		R_StudioSlerpBones( m_pStudioHeader->numbones, q, pos, q2, pos2, s );

		if( pseqdesc->numblends == 4 )
		{
			panim += m_pStudioHeader->numbones;
			R_StudioCalcRotations( e, pos3, q3, pseqdesc, panim, f );

			panim += m_pStudioHeader->numbones;
			R_StudioCalcRotations( e, pos4, q4, pseqdesc, panim, f );

			s = (e->curstate.blending[0] * dadt + e->latched.prevblending[0] * (1.0f - dadt)) / 255.0f;
			R_StudioSlerpBones( m_pStudioHeader->numbones, q3, pos3, q4, pos4, s );

			s = (e->curstate.blending[1] * dadt + e->latched.prevblending[1] * (1.0f - dadt)) / 255.0f;
			R_StudioSlerpBones( m_pStudioHeader->numbones, q, pos, q3, pos3, s );
		}
	}

	if( g_studio.interpolate && e->latched.sequencetime && ( e->latched.sequencetime + 0.2f > g_studio.time ) && ( e->latched.prevsequence < m_pStudioHeader->numseq ))
	{
		// blend from last sequence
		static vec3_t	pos1b[MAXSTUDIOBONES];
		static vec4_t	q1b[MAXSTUDIOBONES];

		pseqdesc = (mstudioseqdesc_t *)((byte *)m_pStudioHeader + m_pStudioHeader->seqindex) + e->latched.prevsequence;
		panim = gEngfuncs.R_StudioGetAnim( m_pStudioHeader, RI.currentmodel, pseqdesc );

		// clip prevframe
		R_StudioCalcRotations( e, pos1b, q1b, pseqdesc, panim, e->latched.prevframe );

		if( pseqdesc->numblends > 1 )
		{
			panim += m_pStudioHeader->numbones;
			R_StudioCalcRotations( e, pos2, q2, pseqdesc, panim, e->latched.prevframe );

			float s = (e->latched.prevseqblending[0]) / 255.0f;
			R_StudioSlerpBones( m_pStudioHeader->numbones, q1b, pos1b, q2, pos2, s );

			if( pseqdesc->numblends == 4 )
			{
				panim += m_pStudioHeader->numbones;
				R_StudioCalcRotations( e, pos3, q3, pseqdesc, panim, e->latched.prevframe );

				panim += m_pStudioHeader->numbones;
				R_StudioCalcRotations( e, pos4, q4, pseqdesc, panim, e->latched.prevframe );

				s = (e->latched.prevseqblending[0]) / 255.0f;
				R_StudioSlerpBones( m_pStudioHeader->numbones, q3, pos3, q4, pos4, s );

				s = (e->latched.prevseqblending[1]) / 255.0f;
				R_StudioSlerpBones( m_pStudioHeader->numbones, q1b, pos1b, q3, pos3, s );
			}
		}

		float s = 1.0f - ( g_studio.time - e->latched.sequencetime ) / 0.2f;
		R_StudioSlerpBones( m_pStudioHeader->numbones, q, pos, q1b, pos1b, s );
	}
	else
	{
		// store prevframe otherwise
		e->latched.prevframe = f;
	}

	mstudiobone_t *pbones = (mstudiobone_t *)((byte *)m_pStudioHeader + m_pStudioHeader->boneindex);

	// calc gait animation
	if( m_pPlayerInfo && m_pPlayerInfo->gaitsequence != 0 )
	{
		qboolean	copy_bones = true;

		if( m_pPlayerInfo->gaitsequence >= m_pStudioHeader->numseq )
			m_pPlayerInfo->gaitsequence = 0;

		pseqdesc = (mstudioseqdesc_t *)((byte *)m_pStudioHeader + m_pStudioHeader->seqindex) + m_pPlayerInfo->gaitsequence;

		panim = gEngfuncs.R_StudioGetAnim( m_pStudioHeader, RI.currentmodel, pseqdesc );
		R_StudioCalcRotations( e, pos2, q2, pseqdesc, panim, m_pPlayerInfo->gaitframe );

		for( int i = 0; i < m_pStudioHeader->numbones; i++ )
		{
			if( !Q_strcmp( pbones[i].name, "Bip01 Spine" ))
				copy_bones = false;
			else if( !Q_strcmp( pbones[pbones[i].parent].name, "Bip01 Pelvis" ))
				copy_bones = true;

			if( !copy_bones ) continue;

			VectorCopy( pos2[i], pos[i] );
			Vector4Copy( q2[i], q[i] );
		}
	}

	for( int i = 0; i < m_pStudioHeader->numbones; i++ )
	{
		matrix3x4 bonematrix;
		Matrix3x4_FromOriginQuat( bonematrix, q[i], pos[i] );

		if( pbones[i].parent == -1 )
		{
			Matrix3x4_ConcatTransforms( g_studio.bonestransform[i], g_studio.rotationmatrix, bonematrix );
			Matrix3x4_Copy( g_studio.lighttransform[i], g_studio.bonestransform[i] );

			// apply client-side effects to the transformation matrix
			R_StudioFxTransform( e, g_studio.bonestransform[i] );
		}
		else
		{
			Matrix3x4_ConcatTransforms( g_studio.bonestransform[i], g_studio.bonestransform[pbones[i].parent], bonematrix );
			Matrix3x4_ConcatTransforms( g_studio.lighttransform[i], g_studio.lighttransform[pbones[i].parent], bonematrix );
		}
	}
}

/*
====================
StudioSaveBones

====================
*/
static void R_StudioSaveBones( void )
{
	mstudiobone_t *pbones = (mstudiobone_t *)((byte *)m_pStudioHeader + m_pStudioHeader->boneindex);
	g_studio.cached_numbones = m_pStudioHeader->numbones;

	for( int i = 0; i < m_pStudioHeader->numbones; i++ )
	{
		Matrix3x4_Copy( g_studio.cached_bonestransform[i], g_studio.bonestransform[i] );
		Matrix3x4_Copy( g_studio.cached_lighttransform[i], g_studio.lighttransform[i] );
		Q_strncpy( g_studio.cached_bonenames[i], pbones[i].name, 32 );
	}
}

/*
====================
StudioBuildNormalTable

NOTE: m_pSubModel must be set
====================
*/
static void R_StudioBuildNormalTable( void )
{
	cl_entity_t	*e = RI.currententity;

	// reset chrome cache
	for( int i = 0; i < m_pStudioHeader->numbones; i++ )
		g_studio.chromeage[i] = 0;

	for( int i = 0; i < m_pSubModel->numverts; i++ )
		g_studio.normaltable[i] = -1;

	for( int j = 0; j < m_pSubModel->nummesh; j++ )
	{
		mstudiomesh_t *pmesh = (mstudiomesh_t *)((byte *)m_pStudioHeader + m_pSubModel->meshindex) + j;
		short *ptricmds = (short *)((byte *)m_pStudioHeader + pmesh->triindex);

		int i;
		while(( i = *( ptricmds++ )))
		{
			if( i < 0 ) i = -i;

			for( ; i > 0; i--, ptricmds += 4 )
			{
				if( ptricmds[0] < 0 || ptricmds[0] >= m_pSubModel->numverts )
					continue;

				if( g_studio.normaltable[ptricmds[0]] < 0 )
					g_studio.normaltable[ptricmds[0]] = ptricmds[1];
			}
		}
	}

	g_studio.chrome_origin[0] = cos( r_glowshellfreq->value * g_studio.time ) * 4000.0f;
	g_studio.chrome_origin[1] = sin( r_glowshellfreq->value * g_studio.time ) * 4000.0f;
	g_studio.chrome_origin[2] = cos( r_glowshellfreq->value * g_studio.time * 0.33f ) * 4000.0f;

	if( e->curstate.rendercolor.r || e->curstate.rendercolor.g || e->curstate.rendercolor.b )
		TriColor4ub( e->curstate.rendercolor.r, e->curstate.rendercolor.g, e->curstate.rendercolor.b, 255 );
	else TriColor4ub( 255, 255, 255, 255 );
}

/*
====================
StudioGenerateNormals

NOTE: m_pSubModel must be set
g_studio.verts must be computed
====================
*/
static void R_StudioGenerateNormals( void )
{
	for( int i = 0; i < m_pSubModel->numverts; i++ )
		VectorClear( g_studio.norms[i] );

	for( int j = 0; j < m_pSubModel->nummesh; j++ )
	{
		mstudiomesh_t *pmesh = (mstudiomesh_t *)((byte *)m_pStudioHeader + m_pSubModel->meshindex) + j;
		short *ptricmds = (short *)((byte *)m_pStudioHeader + pmesh->triindex);

		int i;
		while(( i = *( ptricmds++ )))
		{
			if( i < 0 )
			{
				i = -i;

				if( i > 2 )
				{
					vec3_t e0, e1, norm;
					int v0 = ptricmds[0]; ptricmds += 4;
					int v1 = ptricmds[0]; ptricmds += 4;

					for( i -= 2; i > 0; i--, ptricmds += 4 )
					{
						int v2 = ptricmds[0];

						VectorSubtract( g_studio.verts[v1], g_studio.verts[v0], e0 );
						VectorSubtract( g_studio.verts[v2], g_studio.verts[v0], e1 );
						CrossProduct( e1, e0, norm );

						VectorAdd( g_studio.norms[v0], norm, g_studio.norms[v0] );
						VectorAdd( g_studio.norms[v1], norm, g_studio.norms[v1] );
						VectorAdd( g_studio.norms[v2], norm, g_studio.norms[v2] );

						v1 = v2;
					}
				}
				else
				{
					ptricmds += i;
				}
			}
			else
			{
				if( i > 2 )
				{
					qboolean	odd = false;
					vec3_t e0, e1, norm;
					int v0 = ptricmds[0]; ptricmds += 4;
					int v1 = ptricmds[0]; ptricmds += 4;

					for( i -= 2; i > 0; i--, ptricmds += 4 )
					{
						int v2 = ptricmds[0];

						VectorSubtract( g_studio.verts[v1], g_studio.verts[v0], e0 );
						VectorSubtract( g_studio.verts[v2], g_studio.verts[v0], e1 );
						CrossProduct( e1, e0, norm );

						VectorAdd( g_studio.norms[v0], norm, g_studio.norms[v0] );
						VectorAdd( g_studio.norms[v1], norm, g_studio.norms[v1] );
						VectorAdd( g_studio.norms[v2], norm, g_studio.norms[v2] );

						if( odd ) v1 = v2;
						else v0 = v2;

						odd = !odd;
					}
				}
				else
				{
					ptricmds += i;
				}
			}
		}
	}

	for( int i = 0; i < m_pSubModel->numverts; i++ )
		VectorNormalize( g_studio.norms[i] );
}

/*
====================
StudioSetupChrome

====================
*/
static void R_StudioSetupChrome( float *pchrome, int bone, vec3_t normal )
{
	if( g_studio.chromeage[bone] != g_studio.framecount )
	{
		// calculate vectors from the viewer to the bone. This roughly adjusts for position
		vec3_t	chromeupvec;	// g_studio.chrome t vector in world reference frame
		vec3_t	chromerightvec;	// g_studio.chrome s vector in world reference frame
		vec3_t	tmp;		// vector pointing at bone in world reference frame

		VectorNegate( g_studio.chrome_origin, tmp );
		tmp[0] += g_studio.lighttransform[bone][0][3];
		tmp[1] += g_studio.lighttransform[bone][1][3];
		tmp[2] += g_studio.lighttransform[bone][2][3];

		VectorNormalize( tmp );
		CrossProduct( tmp, RI.vright, chromeupvec );
		VectorNormalize( chromeupvec );
		CrossProduct( chromeupvec, tmp, chromerightvec );
		VectorNormalize( chromerightvec );

		Matrix3x4_VectorIRotate( g_studio.lighttransform[bone], chromeupvec, g_studio.chromeup[bone] );
		Matrix3x4_VectorIRotate( g_studio.lighttransform[bone], chromerightvec, g_studio.chromeright[bone] );

		g_studio.chromeage[bone] = g_studio.framecount;
	}

	// calc s coord
	float n = DotProduct( normal, g_studio.chromeright[bone] );
	pchrome[0] = (n + 1.0f) * 32.0f;

	// calc t coord
	n = DotProduct( normal, g_studio.chromeup[bone] );
	pchrome[1] = (n + 1.0f) * 32.0f;

	if( g_studio.chromeRoughness > 0.0f )
	{
		float scale = 1.0f - bound( 0.0f, g_studio.chromeRoughness, 1.0f ) * 0.85f;
		pchrome[0] = 32.0f + ( pchrome[0] - 32.0f ) * scale;
		pchrome[1] = 32.0f + ( pchrome[1] - 32.0f ) * scale;
	}
}

/*
====================
StudioCalcAttachments

====================
*/
static void R_StudioCalcAttachments( void )
{
	// calculate attachment points
	mstudioattachment_t *pAtt = (mstudioattachment_t *)((byte *)m_pStudioHeader + m_pStudioHeader->attachmentindex);

	for( int i = 0; i < Q_min( (int)ARRAYSIZE( RI.currententity->attachment ), m_pStudioHeader->numattachments ); i++ )
	{
		Matrix3x4_VectorTransform( g_studio.lighttransform[pAtt[i].bone], pAtt[i].org, RI.currententity->attachment[i] );
	}
}

/*
===============
pfnStudioSetupModel

===============
*/
static void R_StudioSetupModel( int bodypart, void **ppbodypart, void **ppsubmodel )
{
	if( bodypart < 0 || bodypart >= m_pStudioHeader->numbodyparts )
		bodypart = 0;

	m_pBodyPart = (mstudiobodyparts_t *)((byte *)m_pStudioHeader + m_pStudioHeader->bodypartindex) + bodypart;

	int index = 0;

	if( m_pBodyPart->base > 0 && m_pBodyPart->nummodels > 0 )
		index = RI.currententity->curstate.body / m_pBodyPart->base % m_pBodyPart->nummodels;

	m_pSubModel = (mstudiomodel_t *)((byte *)m_pStudioHeader + m_pBodyPart->modelindex) + index;

	if( ppbodypart ) *ppbodypart = m_pBodyPart;
	if( ppsubmodel ) *ppsubmodel = m_pSubModel;
}

/*
===============
R_StudioCheckBBox

===============
*/
static int R_StudioCheckBBox( void )
{
	if( !RI.currententity || !RI.currentmodel )
		return false;

	return R_StudioComputeBBox( NULL );
}

/*
===============
pfnStudioEntityLight

===============
*/
static void R_StudioEntityLight( alight_t *lightinfo )
{
	float		lstrength[MAX_LOCALLIGHTS];
	cl_entity_t	*ent = RI.currententity;

	g_studio.numlocallights = 0;

	if( !ent || !r_dynamic->value || !gl_light.value || r_studio_elights.value <= 0.0f )
		return;

	for( int i = 0; i < MAX_LOCALLIGHTS; i++ )
		lstrength[i] = 0;

	vec3_t origin;
	Matrix3x4_OriginFromMatrix( g_studio.rotationmatrix, origin );
	float dist2 = 1000000.0f;
	int k = 0;

	for( int lnum = 0; lnum < MAX_ELIGHTS; lnum++ )
	{
		dlight_t *el = &tr.elights[lnum];

		if( el->die < g_studio.time || el->radius <= 0.0f )
			continue;

		if(( el->key & 0xFFF ) == ent->index )
		{
			int	att = (el->key >> 12) & 0xF;

			if( att ) VectorCopy( ent->attachment[att], el->origin );
			else VectorCopy( ent->origin, el->origin );
		}

		vec3_t mid;
		VectorSubtract( origin, el->origin, mid );

		float f = DotProduct( mid, mid );
		float r2 = el->radius * el->radius;

		float minstrength;
		if( f > r2 ) minstrength = r2 / f;
		else minstrength = 1.0f;

		if( minstrength > 0.05f )
		{
			if( g_studio.numlocallights >= MAX_LOCALLIGHTS )
			{
				k = -1;
				for( int j = 0; j < g_studio.numlocallights; j++ )
				{
					if( lstrength[j] < dist2 && lstrength[j] < minstrength )
					{
						dist2 = lstrength[j];
						k = j;
					}
				}
			}
			else k = g_studio.numlocallights;

			if( k != -1 )
			{
				g_studio.locallightcolor[k][0] = LinearGammaTable( el->color.r << 2 );
				g_studio.locallightcolor[k][1] = LinearGammaTable( el->color.g << 2 );
				g_studio.locallightcolor[k][2] = LinearGammaTable( el->color.b << 2 );
				g_studio.locallightR2[k] = r2;
				g_studio.locallight[k] = el;
				lstrength[k] = minstrength;

				if( k >= g_studio.numlocallights )
					g_studio.numlocallights = k + 1;
			}
		}
	}
}

/*
===============
R_StudioSetupLighting

===============
*/
static void R_StudioSetupLighting( alight_t *plight )
{
	float	scale = 1.0f;

	if( !m_pStudioHeader || !plight )
		return;

	if( RI.currententity != NULL )
		scale = RI.currententity->curstate.scale;

	g_studio.ambientlight = plight->ambientlight;
	if( r_studio_lighting_environment.value > 0.0f )
	{
		float environment = bound( 0.0f, r_lighting_ambient.value, 1.0f ) * 255.0f;
		float blend = bound( 0.0f, r_studio_lighting_environment.value, 1.0f );
		g_studio.ambientlight += ( Q_max( g_studio.ambientlight, environment ) - g_studio.ambientlight ) * blend;
	}
	g_studio.shadelight = plight->shadelight;
	VectorCopy( plight->plightvec, g_studio.lightvec );

	for( int i = 0; i < m_pStudioHeader->numbones; i++ )
	{
		Matrix3x4_VectorIRotate( g_studio.lighttransform[i], plight->plightvec, g_studio.blightvec[i] );
		if( scale > 1.0f ) VectorNormalize( g_studio.blightvec[i] ); // in case model may be scaled
	}

	VectorCopy( plight->color, g_studio.lightcolor );
}

/*
===============
R_StudioLighting

===============
*/
static void R_StudioLighting( float *lv, int bone, int flags, vec3_t normal )
{
	if( FBitSet( flags, STUDIO_NF_FULLBRIGHT ))
	{
		*lv = 1.0f;
		return;
	}

	float illum = g_studio.ambientlight;

	if( FBitSet( flags, STUDIO_NF_FLATSHADE ))
	{
		illum += g_studio.shadelight * 0.8f;
	}
	else
	{
		float lightcos;
		if( bone != -1 ) lightcos = DotProduct( normal, g_studio.blightvec[bone] );
		else lightcos = DotProduct( normal, g_studio.lightvec ); // -1 colinear, 1 opposite
		if( lightcos > 1.0f ) lightcos = 1.0f;

		illum += g_studio.shadelight;

		float r = 1.0f + ( SHADE_LAMBERT - 1.0f ) * bound( 0.0f, r_studio_lambert.value, 1.0f );

 		// do modified hemispherical lighting
		if( r <= 1.0f )
		{
			r += 1.0f;
			lightcos = (( r - 1.0f ) - lightcos) / r;
			if( lightcos > 0.0f )
				illum += g_studio.shadelight * lightcos;
		}
		else
		{
			lightcos = (lightcos + ( r - 1.0f )) / r;
			if( lightcos > 0.0f )
				illum -= g_studio.shadelight * lightcos;
		}

		illum = Q_max( illum, 0.0f );
	}

	if( gl_overbright_studio.value )
		illum *= 2.0f;
	illum = Q_min( illum, 255.0f );

	*lv = LightToTexGamma( illum * 4 ) / 1023.0f;
}

/*
====================
R_LightLambert

====================
*/
static void R_LightLambert( vec4_t light[MAX_LOCALLIGHTS], const vec3_t normal, const vec3_t color, byte *out )
{
	if( !g_studio.numlocallights )
	{
		VectorScale( color, 255.0f, out );
		return;
	}

	vec3_t finalLight = { 0, 0, 0 };

	for( int i = 0; i < g_studio.numlocallights; i++ )
	{
		float r = DotProduct( normal, light[i] );
		if( likely( !tr.fFlipViewModel ))
			r = -r;

		if( r > 0.0f )
		{
			if( light[i][3] == 0.0f )
			{
				float r2 = DotProduct( light[i], light[i] );

				if( r2 > 0.0f )
					light[i][3] = g_studio.locallightR2[i] / ( r2 * sqrt( r2 ));
				else light[i][3] = 0.0001f;
			}

			float temp = r * light[i][3];

			vec3_t localLight;
			VectorAddScalar( g_studio.locallightcolor[i], temp, localLight );
			VectorAdd( finalLight, localLight, finalLight );
		}
	}

	if( !VectorIsNull( finalLight ))
	{
		for( int i = 0; i < 3; i++ )
		{
			float c = finalLight[i] + LinearGammaTable( color[i] * 1023.0f );

			if( c > 1023.0f )
				out[i] = 255;
			else
				out[i] = ScreenGammaTable( c ) >> 2;
		}
	}
	else
	{
		VectorScale( color, 255.0f, out );
	}
}

static qboolean R_StudioSampleNormalMap( const rgbdata_t *image, float s, float t, vec3_t normal )
{
	if( !image || !image->buffer || image->width == 0 || image->height == 0 )
		return false;

	int channels, red = 0, green = 1, blue = 2;
	switch( image->type )
	{
	case PF_RGBA_32: channels = 4; break;
	case PF_BGRA_32: channels = 4; red = 2; blue = 0; break;
	case PF_RGB_24: channels = 3; break;
	case PF_BGR_24: channels = 3; red = 2; blue = 0; break;
	default: return false;
	}

	s -= floorf( s );
	t -= floorf( t );
	int x = bound( 0, (int)( s * image->width ), image->width - 1 );
	int y = bound( 0, (int)( t * image->height ), image->height - 1 );
	size_t offset = ((size_t)y * image->width + x) * channels;
	if( offset + channels > image->size )
		return false;

	const byte *pixel = image->buffer + offset;
	normal[0] = pixel[red] * ( 2.0f / 255.0f ) - 1.0f;
	normal[1] = pixel[green] * ( 2.0f / 255.0f ) - 1.0f;
	normal[2] = pixel[blue] * ( 2.0f / 255.0f ) - 1.0f;
	float length = sqrtf( DotProduct( normal, normal ));
	if( length <= 0.0f )
		return false;
	VectorScale( normal, 1.0f / length, normal );
	return true;
}

static rgbdata_t *R_StudioFindNormalMap( model_t *mod, mstudiotexture_t *texture )
{
	if( !mod || !texture )
		return NULL;

	int diffuse = texture->index;
	if( !gl_bump.value || !Mod_AllowMaterials() || diffuse <= 0 || diffuse == tr.defaultTexture || diffuse >= MAX_TEXTURES )
		return NULL;

	if( r_studio_normalmaps_checked[diffuse] )
		return r_studio_normalmaps[diffuse];

	r_studio_normalmaps_checked[diffuse] = true;
	char modelname[MAX_OSPATH], texturename[MAX_OSPATH], path[MAX_OSPATH];
	Q_strncpy( modelname, mod->name, sizeof( modelname ));
	COM_StripExtension( modelname );
	COM_FileBase( texture->name, texturename, sizeof( texturename ));

	if( R_SearchForTextureReplacement( path, sizeof( path ), modelname, "materials/%s/%s_normal.tga", modelname, texturename ))
	{
		r_studio_normalmaps[diffuse] = gEngfuncs.FS_LoadImage( path, NULL, 0 );
		if( r_studio_normalmaps[diffuse] )
			R_TextureReplacementReport( modelname, 1, path );
		else
		{
			R_TextureReplacementReport( modelname, -1, path );
			gEngfuncs.Con_Printf( S_ERROR "%s: failed to load studio normal map %s\n", __func__, path );
		}
	}

	return r_studio_normalmaps[diffuse];
}

static void R_StudioLoadMaterialMaps( model_t *mod, mstudiotexture_t *texture )
{
	if( !mod || !texture || !Mod_AllowMaterials() )
		return;

	int diffuse = texture->index;
	if( diffuse <= 0 || diffuse == tr.defaultTexture || diffuse >= MAX_TEXTURES )
		return;

	for( int i = 0; i < STUDIO_MATERIAL_COUNT; i++ )
	{
		if( r_studio_materialmaps_checked[i][diffuse] )
			continue;

		r_studio_materialmaps_checked[i][diffuse] = true;

		char modelname[MAX_OSPATH], texturename[MAX_OSPATH], path[MAX_OSPATH];
		Q_strncpy( modelname, mod->name, sizeof( modelname ));
		COM_StripExtension( modelname );
		COM_FileBase( texture->name, texturename, sizeof( texturename ));

		int length = Q_snprintf( path, sizeof( path ), "materials/%s/%s_%s.tga",
			modelname, texturename, r_studio_materialmap_names[i] );
		if( length < 0 || length >= sizeof( path ))
		{
			gEngfuncs.Con_Printf( S_ERROR "%s: material map path is too long for %s/%s\n",
				__func__, modelname, texturename );
			continue;
		}

		if( !gEngfuncs.fsapi->FileExists( path, false ))
			continue;

		r_studio_materialmaps[i][diffuse] = gEngfuncs.FS_LoadImage( path, NULL, 0 );
		if( r_studio_materialmaps[i][diffuse] )
			R_TextureReplacementReport( modelname, 1, path );
		else
		{
			R_TextureReplacementReport( modelname, -1, path );
			gEngfuncs.Con_Printf( S_ERROR "%s: failed to load studio material map %s\n", __func__, path );
		}
	}
}

static float R_StudioSampleMaterialMap( const rgbdata_t *image, float s, float t, float fallback )
{
	if( !image || !image->buffer || image->width == 0 || image->height == 0 )
		return fallback;

	int channels, red = 0, green = 1, blue = 2;
	switch( image->type )
	{
	case PF_RGBA_32: channels = 4; break;
	case PF_BGRA_32: channels = 4; red = 2; blue = 0; break;
	case PF_RGB_24: channels = 3; break;
	case PF_BGR_24: channels = 3; red = 2; blue = 0; break;
	default: return fallback;
	}

	s -= floorf( s );
	t -= floorf( t );
	int x = bound( 0, (int)( s * image->width ), image->width - 1 );
	int y = bound( 0, (int)( t * image->height ), image->height - 1 );
	size_t offset = ((size_t)y * image->width + x) * channels;
	if( offset + channels > image->size )
		return fallback;

	const byte *pixel = image->buffer + offset;
	return ( 0.2126f * pixel[red] + 0.7152f * pixel[green] + 0.0722f * pixel[blue] ) / 255.0f;
}

static void R_StudioGetCommandTexcoord( const short *command, float *s, float *t )
{
	if( FBitSet( g_nFaceFlags, STUDIO_NF_UV_COORDS ))
	{
		*s = HalfToFloat( command[2] );
		*t = HalfToFloat( command[3] );
	}
	else
	{
		*s = g_studio.texturewidth ? (float)command[2] / g_studio.texturewidth : 0.0f;
		*t = g_studio.textureheight ? (float)command[3] / g_studio.textureheight : 0.0f;
	}
}

static void R_StudioApplyFabric( const short *command, byte *color )
{
	if( !gl_pbr.value || RI.currententity != tr.viewent ||
		( g_nFaceFlags & ( STUDIO_NF_CHROME|STUDIO_NF_FULLBRIGHT|STUDIO_NF_ADDITIVE )))
		return;

	float s, t;
	R_StudioGetCommandTexcoord( command, &s, &t );

	const float frequency = 32.0f * M_PI2_F;
	float warpS = sinf( t * frequency ) * 0.18f;
	float warpT = sinf( s * frequency ) * 0.18f;
	float threadS = cosf( s * frequency + warpS );
	float threadT = cosf( t * frequency + warpT );
	float weave = 0.97f + 0.015f * ( threadS + threadT );

	for( int i = 0; i < 3; i++ )
		color[i] = bound( 0, (int)( color[i] * weave ), 255 );
}

static void R_StudioApplyPBRReflection( const short *command, byte *color )
{
	if( !g_studio.pbrReflectionPass || RI.currententity != tr.viewent )
		return;
	if( command[1] < 0 || command[1] >= MAXSTUDIOVERTS )
		return;

	float s, t;
	R_StudioGetCommandTexcoord( command, &s, &t );

	float roughness = bound( 0.0f, gl_roughness.value, 1.0f );
	roughness = Q_max( roughness, R_StudioSampleMaterialMap(
		g_studio.materialmaps[STUDIO_MATERIAL_ROUGHNESS], s, t, 0.65f ));

	float specular = R_StudioSampleMaterialMap(
		g_studio.materialmaps[STUDIO_MATERIAL_SPECULAR], s, t, 1.0f );
	specular *= R_StudioSampleMaterialMap( g_studio.materialmaps[STUDIO_MATERIAL_PBR], s, t, 1.0f );
	roughness = bound( 0.0f, roughness, 1.0f );
	float chromeS = g_studio.chrome[command[1]][0] / 32.0f - 1.0f;
	float chromeT = g_studio.chrome[command[1]][1] / 32.0f - 1.0f;
	float ndotv = sqrtf( Q_max( 0.0f, 1.0f - chromeS * chromeS - chromeT * chromeT ));
	float fresnel = 0.04f + 0.96f * powf( 1.0f - bound( 0.0f, ndotv, 1.0f ), 5.0f );
	float reflection = bound( 0.0f, gl_pbr_reflection.value, 1.0f ) *
		bound( 0.0f, specular, 1.0f ) * fresnel * ( 1.0f - roughness * 0.75f );

	for( int i = 0; i < 3; i++ )
		color[i] = bound( 0, (int)( color[i] * reflection ), 255 );
}

static void R_StudioApplyFresnelReflection( const short *command, byte *color )
{
    if( !command || !color || !m_pSubModel )
        return;

    if( !g_studio.fresnelReflectionPass || g_studio.pbrReflectionPass )
        return;

    int normalIndex = command[1];

    if( normalIndex < 0 ||
        normalIndex >= m_pSubModel->numnorms ||
        normalIndex >= MAXSTUDIOVERTS )
        return;

    float s, t;
    R_StudioGetCommandTexcoord( command, &s, &t );

    // Gloss mapping
    float gloss = R_StudioSampleMaterialMap(
        g_studio.materialmaps[STUDIO_MATERIAL_GLOSS],
        s, t, 0.0f
    );

    gloss = bound( 0.0f, gloss, 1.0f );

    // Reflection coordinates
    float chromeS =
        g_studio.chrome[normalIndex][0] / 32.0f - 1.0f;

    float chromeT =
        g_studio.chrome[normalIndex][1] / 32.0f - 1.0f;

    // Approximate viewing angle
    float ndotv = sqrtf(
        Q_max(
            0.0f,
            1.0f - chromeS * chromeS - chromeT * chromeT
        )
    );

    ndotv = bound( 0.0f, ndotv, 1.0f );

    // Stronger Fresnel reflection
    float fresnel =
        0.15f +
        0.85f * powf( 1.0f - ndotv, 5.0f );

    // Gloss + Fresnel intensity
    // gl_specular enables the gloss-map reflection pass; r_fresnel can
    // independently enable the same effect for compatibility with existing configs.
    float intensity = gl_specular.value > 0.0f ? gl_specular.value : r_fresnel.value;
    float reflection = bound(
        0.0f,
        gloss * fresnel * bound( 0.0f, intensity, 1.0f ),
        1.0f
    );

    // Apply reflection intensity
    for( int i = 0; i < 3; i++ )
    {
        color[i] = bound(
            0,
            (int)( color[i] * reflection ),
            255
        );
    }
}static void R_StudioAccumulateTangent( const short *a, const short *b, const short *c, vec3_t *pstudioverts, int numnorms )
{
	int normalIndices[3] = { a[1], b[1], c[1] };
	if( normalIndices[0] < 0 || normalIndices[0] >= numnorms ||
		normalIndices[1] < 0 || normalIndices[1] >= numnorms ||
		normalIndices[2] < 0 || normalIndices[2] >= numnorms )
		return;

	float s0, t0, s1, t1, s2, t2;
	R_StudioGetCommandTexcoord( a, &s0, &t0 );
	R_StudioGetCommandTexcoord( b, &s1, &t1 );
	R_StudioGetCommandTexcoord( c, &s2, &t2 );

	float du1 = s1 - s0, dv1 = t1 - t0;
	float du2 = s2 - s0, dv2 = t2 - t0;
	float denom = du1 * dv2 - du2 * dv1;
	if( fabsf( denom ) < 0.000001f )
		return;

	vec3_t edge1, edge2, tangent, bitangent;
	VectorSubtract( pstudioverts[b[0]], pstudioverts[a[0]], edge1 );
	VectorSubtract( pstudioverts[c[0]], pstudioverts[a[0]], edge2 );
	float reciprocal = 1.0f / denom;
	for( int i = 0; i < 3; i++ )
	{
		tangent[i] = ( edge1[i] * dv2 - edge2[i] * dv1 ) * reciprocal;
		bitangent[i] = ( edge2[i] * du1 - edge1[i] * du2 ) * reciprocal;
	}

	for( int i = 0; i < 3; i++ )
	{
		VectorAdd( g_studio.tangents[normalIndices[i]], tangent, g_studio.tangents[normalIndices[i]] );
		VectorAdd( g_studio.bitangents[normalIndices[i]], bitangent, g_studio.bitangents[normalIndices[i]] );
	}
}

static void R_StudioBuildTangents( short *commands, vec3_t *pstudioverts, int numnorms )
{
	memset( g_studio.tangents, 0, sizeof( vec3_t ) * numnorms );
	memset( g_studio.bitangents, 0, sizeof( vec3_t ) * numnorms );

	int count;
	while(( count = *( commands++ )))
	{
		qboolean fan = count < 0;
		if( fan )
			count = -count;

		short *first = NULL, *previous = NULL, *previous2 = NULL;
		for( int i = 0; i < count; i++, commands += 4 )
		{
			if( i == 0 )
			{
				first = commands;
				continue;
			}
			if( i == 1 )
			{
				previous = commands;
				previous2 = first;
				continue;
			}

			if( fan )
				R_StudioAccumulateTangent( first, previous, commands, pstudioverts, numnorms );
			else
				R_StudioAccumulateTangent( previous2, previous, commands, pstudioverts, numnorms );

			previous2 = previous;
			previous = commands;
		}
	}
}


/*
====================
R_StudioGetTangentFrame

Build a skinned tangent frame for the expanded Studio draw-element vertex.
The result remains in model space; the eventual GLSL path applies the entity
normal matrix to all three vectors.
====================
*/
static qboolean R_StudioGetTangentFrame( int normalIndex, vec3_t *pstudionorms, vec3_t normal, vec4_t tangent4 )
{
	vec3_t tangent, bitangent;
	matrix3x4 skinMat;

	if( normalIndex < 0 || normalIndex >= m_pSubModel->numnorms )
		return false;

	if( FBitSet( m_pStudioHeader->flags, STUDIO_HAS_BONEWEIGHTS ) &&
		m_pSubModel->blendnorminfoindex != 0 && m_pSubModel->blendvertinfoindex != 0 )
	{
		mstudioboneweight_t *pnormweight = (mstudioboneweight_t *)((byte *)m_pStudioHeader + m_pSubModel->blendnorminfoindex);
		R_StudioComputeSkinMatrix( &pnormweight[normalIndex], skinMat );
		Matrix3x4_VectorRotate( skinMat, g_studio.tangents[normalIndex], tangent );
		Matrix3x4_VectorRotate( skinMat, g_studio.bitangents[normalIndex], bitangent );
		VectorCopy( g_studio.norms[normalIndex], normal );
	}
	else
	{
		byte *pnormbone = (byte *)m_pStudioHeader + m_pSubModel->norminfoindex;
		int bone = pnormbone[normalIndex];
		if( bone < 0 || bone >= m_pStudioHeader->numbones )
			return false;
		Matrix3x4_VectorRotate( g_studio.bonestransform[bone], pstudionorms[normalIndex], normal );
		Matrix3x4_VectorRotate( g_studio.bonestransform[bone], g_studio.tangents[normalIndex], tangent );
		Matrix3x4_VectorRotate( g_studio.bonestransform[bone], g_studio.bitangents[normalIndex], bitangent );
	}

	float length = sqrtf( DotProduct( normal, normal ));
	if( length <= 0.000001f )
		return false;
	VectorScale( normal, 1.0f / length, normal );

	VectorMA( tangent, -DotProduct( tangent, normal ), normal, tangent );
	length = sqrtf( DotProduct( tangent, tangent ));
	if( length <= 0.000001f )
		return false;
	VectorScale( tangent, 1.0f / length, tangent );

	float handedness = normal[0] * ( tangent[1] * bitangent[2] - tangent[2] * bitangent[1] )
		+ normal[1] * ( tangent[2] * bitangent[0] - tangent[0] * bitangent[2] )
		+ normal[2] * ( tangent[0] * bitangent[1] - tangent[1] * bitangent[0] );

	VectorCopy( tangent, tangent4 );
	tangent4[3] = handedness < 0.0f ? -1.0f : 1.0f;
	return true;
}

static qboolean R_StudioBumpNormal( int normalIndex, const short *command, vec3_t *pstudionorms, vec3_t normal )
{
	vec3_t baseNormal, tangent, bitangent, mapped;
	float s, t;

	if( normalIndex < 0 || normalIndex >= m_pSubModel->numnorms )
		return false;

	if( FBitSet( m_pStudioHeader->flags, STUDIO_HAS_BONEWEIGHTS ) &&
		m_pSubModel->blendnorminfoindex != 0 && m_pSubModel->blendvertinfoindex != 0 )
	{
		mstudioboneweight_t *pnormweight = (mstudioboneweight_t *)((byte *)m_pStudioHeader + m_pSubModel->blendnorminfoindex);
		matrix3x4 skinMat;
		R_StudioComputeSkinMatrix( &pnormweight[normalIndex], skinMat );
		Matrix3x4_VectorRotate( skinMat, g_studio.tangents[normalIndex], tangent );
		Matrix3x4_VectorRotate( skinMat, g_studio.bitangents[normalIndex], bitangent );
		VectorCopy( g_studio.norms[normalIndex], baseNormal );
	}
	else
	{
		VectorCopy( g_studio.tangents[normalIndex], tangent );
		VectorCopy( g_studio.bitangents[normalIndex], bitangent );
		VectorCopy( pstudionorms[normalIndex], baseNormal );
	}

	R_StudioGetCommandTexcoord( command, &s, &t );
	float length = sqrtf( DotProduct( baseNormal, baseNormal ));
	if( length <= 0.0f )
		return false;
	VectorScale( baseNormal, 1.0f / length, baseNormal );

	length = sqrtf( DotProduct( tangent, tangent ));
	if( length <= 0.0f )
		return false;
	VectorScale( tangent, 1.0f / length, tangent );

	VectorMA( tangent, -DotProduct( tangent, baseNormal ), baseNormal, tangent );
	length = sqrtf( DotProduct( tangent, tangent ));
	if( length <= 0.0f )
		return false;
	VectorScale( tangent, 1.0f / length, tangent );

	VectorMA( bitangent, -DotProduct( bitangent, baseNormal ), baseNormal, bitangent );
	VectorMA( bitangent, -DotProduct( bitangent, tangent ), tangent, bitangent );
	length = sqrtf( DotProduct( bitangent, bitangent ));
	if( length <= 0.0f )
		return false;
	VectorScale( bitangent, 1.0f / length, bitangent );
	if( !R_StudioSampleNormalMap( g_studio.normalmap, s, t, mapped ))
		return false;

	VectorScale( tangent, mapped[0], normal );
	VectorMA( normal, mapped[1], bitangent, normal );
	VectorMA( normal, mapped[2], baseNormal, normal );
	length = sqrtf( DotProduct( normal, normal ));
	if( length <= 0.0f )
		return false;
	VectorScale( normal, 1.0f / length, normal );
	return true;
}

static void R_StudioSetColorArray( short *ptricmds, vec3_t *pstudionorms, byte *color )
{
	float	*lv = (float *)g_studio.lightvalues[ptricmds[1]];

	color[3] = tr.blend * 255;
	if( g_studio.normalmap && !( g_nFaceFlags & ( STUDIO_NF_CHROME|STUDIO_NF_FULLBRIGHT|STUDIO_NF_ADDITIVE )) )
	{
		vec3_t normal;
		if( R_StudioBumpNormal( ptricmds[1], ptricmds, pstudionorms, normal ))
		{
			int bone = -1;
			if( !( FBitSet( m_pStudioHeader->flags, STUDIO_HAS_BONEWEIGHTS ) &&
				m_pSubModel->blendnorminfoindex != 0 && m_pSubModel->blendvertinfoindex != 0 ))
			{
				byte *pnormbone = (byte *)m_pStudioHeader + m_pSubModel->norminfoindex;
				bone = pnormbone[ptricmds[1]];
			}

			float lightlevel;
			vec3_t colorValue;
			R_StudioLighting( &lightlevel, bone, g_nFaceFlags, normal );
			VectorScale( g_studio.lightcolor, lightlevel, colorValue );
			R_LightLambert( g_studio.lightpos[ptricmds[0]], normal, colorValue, color );
			R_StudioApplyFabric( ptricmds, color );
			R_StudioApplyPBRReflection( ptricmds, color );
			R_StudioApplyFresnelReflection( ptricmds, color );
			return;
		}
	}

	R_LightLambert( g_studio.lightpos[ptricmds[0]], pstudionorms[ptricmds[1]], lv, color );
	R_StudioApplyFabric( ptricmds, color );
	R_StudioApplyPBRReflection( ptricmds, color );
	R_StudioApplyFresnelReflection( ptricmds, color );
}

static void R_StudioSetColorBegin( short *ptricmds, vec3_t *pstudionorms )
{
	rgba_t color;

	R_StudioSetColorArray( ptricmds, pstudionorms, color );
	pglColor4ubv( color );
}

/*
====================
R_LightStrength

====================
*/
static void R_LightStrength( int bone, vec3_t localpos, vec4_t light[MAX_LOCALLIGHTS] )
{
	if( g_studio.lightage[bone] != g_studio.framecount )
	{
		for( int i = 0; i < g_studio.numlocallights; i++ )
		{
			dlight_t *el = g_studio.locallight[i];
			Matrix3x4_VectorITransform( g_studio.lighttransform[bone], el->origin, g_studio.lightbonepos[bone][i] );
		}

		g_studio.lightage[bone] = g_studio.framecount;
	}

	for( int i = 0; i < g_studio.numlocallights; i++ )
	{
		VectorSubtract( localpos, g_studio.lightbonepos[bone][i], light[i] );
		light[i][3] = 0.0f;
	}
}

/*
===============
R_StudioSetupSkin

===============
*/
static void R_StudioSetupSkin( studiohdr_t *ptexturehdr, int index )
{
	mstudiotexture_t	*ptexture = NULL;

	if( FBitSet( g_nForceFaceFlags, STUDIO_NF_CHROME ))
		return;

	if( ptexturehdr == NULL )
		return;

	int numtextures = ptexturehdr->numtextures;

	// NOTE: user may ignore to call StudioRemapColors and remap_info will be unavailable
	if( m_fDoRemap )
	{
		const remap_info_t *info = gEngfuncs.CL_GetRemapInfoForEntity( RI.currententity );

		if( info->ptexture )
		{
			ptexture = info->ptexture;
			numtextures = info->numtextures;
		}
	}

	if( !ptexture ) ptexture = (mstudiotexture_t *)((byte *)ptexturehdr + ptexturehdr->textureindex); // fallback

	if( r_lightmap->value && !r_fullbright->value )
		GL_Bind( XASH_TEXTURE0, tr.whiteTexture );
	else if( index < 0 || index >= numtextures )
		GL_Bind( XASH_TEXTURE0, tr.defaultTexture );
	else GL_Bind( XASH_TEXTURE0, ptexture[index].index );
}

/*
===============
R_StudioGetTexture

Doesn't changes studio global state at all
===============
*/
mstudiotexture_t *R_StudioGetTexture( cl_entity_t *e )
{
	studiohdr_t *phdr;

	if(( phdr = gEngfuncs.Mod_Extradata( mod_studio, e->model )) == NULL )
		return NULL;

	studiohdr_t *thdr = m_pStudioHeader;
	if( !thdr ) return NULL;

	mstudiotexture_t *ptexture;
	if( m_fDoRemap ) ptexture = gEngfuncs.CL_GetRemapInfoForEntity( e )->ptexture;
	else ptexture = (mstudiotexture_t *)((byte *)thdr + thdr->textureindex);

	return ptexture;
}

static void R_StudioSetRenderamt( int iRenderamt )
{
	if( !RI.currententity ) return;

	RI.currententity->curstate.renderamt = iRenderamt;
	tr.blend = CL_FxBlend( RI.currententity ) / 255.0f;
}

/*
===============
R_StudioSetCullState

sets true for enable backculling (for left-hand viewmodel)
===============
*/
static void R_StudioSetCullState( int iCull )
{
	// This function intentionally does nothing
}

/*
===============
R_StudioRenderShadow

just a prefab for render shadow
===============
*/
static void R_StudioRenderShadow( int iSprite, float *p1, float *p2, float *p3, float *p4 )
{
	/* These legacy debug/shadow helpers use immediate mode or fixed-function state. */
	if( glConfig.context == CONTEXT_TYPE_GL_CORE )
		return;
	if( !p1 || !p2 || !p3 || !p4 )
		return;

	if( TriSpriteTexture( CL_ModelHandle( iSprite ), 0 ))
	{
		TriRenderMode( kRenderTransAlpha );
		TriColor4f( 0.0f, 0.0f, 0.0f, 1.0f );

		pglBegin( GL_QUADS );
			pglTexCoord2f( 0.0f, 0.0f );
			pglVertex3fv( p1 );
			pglTexCoord2f( 0.0f, 1.0f );
			pglVertex3fv( p2 );
			pglTexCoord2f( 1.0f, 1.0f );
			pglVertex3fv( p3 );
			pglTexCoord2f( 1.0f, 0.0f );
			pglVertex3fv( p4 );
		pglEnd();

		TriRenderMode( kRenderNormal );
	}
}

/*
===============
R_StudioMeshCompare

Sorting opaque entities by model type
===============
*/
static int R_StudioMeshCompare( const void *a, const void *b )
{
	if( FBitSet( ((const sortedmesh_t*)a)->flags, STUDIO_NF_ADDITIVE ))
		return 1;

	if( FBitSet( ((const sortedmesh_t*)a)->flags, STUDIO_NF_MASKED ))
		return -1;

	return 0;
}

/*
===============
R_StudioDrawNormalMesh

generic path
===============
*/
static void R_StudioDrawNormalMesh( short *ptricmds, vec3_t *pstudionorms, float s, float t )
{
	int	i;

	while(( i = *( ptricmds++ )))
	{
		if( i < 0 )
		{
			pglBegin( GL_TRIANGLE_FAN );
			i = -i;
		}
		else pglBegin( GL_TRIANGLE_STRIP );

		for( ; i > 0; i--, ptricmds += 4 )
		{
			R_StudioSetColorBegin( ptricmds, pstudionorms );

			pglTexCoord2f( ptricmds[2] * s, ptricmds[3] * t );
			pglVertex3fv( g_studio.verts[ptricmds[0]] );
		}

		pglEnd();
	}
}

/*
===============
R_StudioDrawNormalMesh

generic path
===============
*/
static void R_StudioDrawFloatMesh( short *ptricmds, vec3_t *pstudionorms )
{
	int	i;

	while(( i = *( ptricmds++ )))
	{
		if( i < 0 )
		{
			pglBegin( GL_TRIANGLE_FAN );
			i = -i;
		}
		else pglBegin( GL_TRIANGLE_STRIP );

		for( ; i > 0; i--, ptricmds += 4 )
		{
			R_StudioSetColorBegin( ptricmds, pstudionorms );
			pglTexCoord2f( HalfToFloat( ptricmds[2] ), HalfToFloat( ptricmds[3] ));
			pglVertex3fv( g_studio.verts[ptricmds[0]] );
		}

		pglEnd();
	}
}

/*
===============
R_StudioDrawNormalMesh

generic path
===============
*/
static void R_StudioDrawChromeMesh( short *ptricmds, vec3_t *pstudionorms, float s, float t, float scale )
{
	int	i;
	qboolean	glowShell = (scale > 0.0f) ? true : false;

	while(( i = *( ptricmds++ )))
	{
		if( i < 0 )
		{
			pglBegin( GL_TRIANGLE_FAN );
			i = -i;
		}
		else pglBegin( GL_TRIANGLE_STRIP );

		for( ; i > 0; i--, ptricmds += 4 )
		{
			int idx;
			if( glowShell )
			{
				color24 *clr = &RI.currententity->curstate.rendercolor;

				idx = g_studio.normaltable[ptricmds[0]];
				float *av = g_studio.verts[ptricmds[0]];
				float *lv = g_studio.norms[ptricmds[0]];
				vec3_t vert;
				VectorMA( av, scale, lv, vert );
				pglColor4ub( clr->r, clr->g, clr->b, 255 );
				pglTexCoord2f( g_studio.chrome[idx][0] * s, g_studio.chrome[idx][1] * t );
				pglVertex3fv( vert );
			}
			else
			{
				idx = ptricmds[1];
				R_StudioSetColorBegin( ptricmds, pstudionorms );
				pglTexCoord2f( g_studio.chrome[idx][0] * s, g_studio.chrome[idx][1] * t );
				pglVertex3fv( g_studio.verts[ptricmds[0]] );
			}
		}

		pglEnd();
	}
}


static int R_StudioBuildIndices( qboolean tri_strip, int vertexState )
{
	if( g_studio.numverts >= MAXSTUDIOVERTS || g_studio.numelems > ( MAXSTUDIOVERTS * 6 ) - 3 )
	{
		g_studio.array_overflow = true;
		return vertexState;
	}

	// build in indices
	if( vertexState++ < 3 )
	{
		g_studio.arrayelems[g_studio.numelems++] = g_studio.numverts;
	}
	else if( tri_strip )
	{
		// flip triangles between clockwise and counter clockwise
		if( vertexState & 1 )
		{
			// draw triangle [n-2 n-1 n]
			g_studio.arrayelems[g_studio.numelems++] = g_studio.numverts - 2;
			g_studio.arrayelems[g_studio.numelems++] = g_studio.numverts - 1;
			g_studio.arrayelems[g_studio.numelems++] = g_studio.numverts;
		}
		else
		{
			// draw triangle [n-1 n-2 n]
			g_studio.arrayelems[g_studio.numelems++] = g_studio.numverts - 1;
			g_studio.arrayelems[g_studio.numelems++] = g_studio.numverts - 2;
			g_studio.arrayelems[g_studio.numelems++] = g_studio.numverts;
		}
	}
	else
	{
		// draw triangle fan [0 n-1 n]
		g_studio.arrayelems[g_studio.numelems++] = g_studio.numverts - ( vertexState - 1 );
		g_studio.arrayelems[g_studio.numelems++] = g_studio.numverts - 1;
		g_studio.arrayelems[g_studio.numelems++] = g_studio.numverts;
	}

	return vertexState;
}

/*
===============
R_StudioDrawNormalMesh

generic path
===============
*/
static void R_StudioBuildArrayNormalMesh( short *ptricmds, vec3_t *pstudionorms, float s, float t )
{
	int	i;

	while(( i = *( ptricmds++ )))
	{
		int vertexState = 0;
		qboolean tri_strip = true;

		if( i < 0 )
		{
			tri_strip = false;
			i = -i;
		}

		for( ; i > 0; i--, ptricmds += 4 )
		{
			if( g_studio.numverts >= MAXSTUDIOVERTS || g_studio.numelems > ( MAXSTUDIOVERTS * 6 ) - 3 )
			{
				g_studio.array_overflow = true;
				return;
			}

			GLubyte *cl = g_studio.arraycolor[g_studio.numverts];

			vertexState = R_StudioBuildIndices( tri_strip, vertexState );

			R_StudioSetColorArray( ptricmds, pstudionorms, cl );

			g_studio.arraycoord[g_studio.numverts][0] = ptricmds[2] * s;
			g_studio.arraycoord[g_studio.numverts][1] = ptricmds[3] * t;

			VectorCopy( g_studio.verts[ptricmds[0]], g_studio.arrayverts[g_studio.numverts] );
			if( !R_StudioGetTangentFrame( ptricmds[1], pstudionorms, g_studio.arraynormals[g_studio.numverts], g_studio.arraytangents[g_studio.numverts] ))
			{
				VectorCopy( pstudionorms[ptricmds[1]], g_studio.arraynormals[g_studio.numverts] );
				VectorClear( g_studio.arraytangents[g_studio.numverts] );
				g_studio.arraytangents[g_studio.numverts][3] = 1.0f;
			}
			g_studio.numverts++;
		}
	}
}

/*
===============
R_StudioDrawNormalMesh

generic path
===============
*/
static void R_StudioBuildArrayFloatMesh( short *ptricmds, vec3_t *pstudionorms )
{
	int	i;

	while(( i = *( ptricmds++ )))
	{
		int vertexState = 0;
		qboolean tri_strip = true;

		if( i < 0 )
		{
			tri_strip = false;
			i = -i;
		}

		for( ; i > 0; i--, ptricmds += 4 )
		{
			if( g_studio.numverts >= MAXSTUDIOVERTS || g_studio.numelems > ( MAXSTUDIOVERTS * 6 ) - 3 )
			{
				g_studio.array_overflow = true;
				return;
			}

			GLubyte *cl = g_studio.arraycolor[g_studio.numverts];

			vertexState = R_StudioBuildIndices( tri_strip, vertexState );

			R_StudioSetColorArray( ptricmds, pstudionorms, cl );

			g_studio.arraycoord[g_studio.numverts][0] = HalfToFloat( ptricmds[2] );
			g_studio.arraycoord[g_studio.numverts][1] = HalfToFloat( ptricmds[3] );

			VectorCopy( g_studio.verts[ptricmds[0]], g_studio.arrayverts[g_studio.numverts] );
			VectorCopy( pstudionorms[ptricmds[1]], g_studio.arraynormals[g_studio.numverts] );
			g_studio.numverts++;
		}
	}
}

/*
===============
R_StudioDrawNormalMesh

generic path
===============
*/
static void R_StudioBuildArrayChromeMesh( short *ptricmds, vec3_t *pstudionorms, float s, float t, float scale )
{
	int	i;
	qboolean	glowShell = (scale > 0.0f) ? true : false;

	while(( i = *( ptricmds++ )))
	{
		int vertexState = 0;
		qboolean tri_strip = true;

		if( i < 0 )
		{
			tri_strip = false;
			i = -i;
		}

		for( ; i > 0; i--, ptricmds += 4 )
		{
			if( g_studio.numverts >= MAXSTUDIOVERTS || g_studio.numelems > ( MAXSTUDIOVERTS * 6 ) - 3 )
			{
				g_studio.array_overflow = true;
				return;
			}

			GLubyte *cl = g_studio.arraycolor[g_studio.numverts];

			vertexState = R_StudioBuildIndices( tri_strip, vertexState );

			int idx;
			if( glowShell )
			{
				idx = g_studio.normaltable[ptricmds[0]];
				float *av = g_studio.verts[ptricmds[0]];
				float *lv = g_studio.norms[ptricmds[0]];

				cl[0] = RI.currententity->curstate.rendercolor.r;
				cl[1] = RI.currententity->curstate.rendercolor.g;
				cl[2] = RI.currententity->curstate.rendercolor.b;
				cl[3] = 255;

				vec3_t vert;
				VectorMA( av, scale, lv, vert );
				VectorCopy( vert, g_studio.arrayverts[g_studio.numverts] );
				VectorCopy( lv, g_studio.arraynormals[g_studio.numverts] );
			}
			else
			{
				idx = ptricmds[1];
				R_StudioSetColorArray( ptricmds, pstudionorms, cl );

				VectorCopy( g_studio.verts[ptricmds[0]], g_studio.arrayverts[g_studio.numverts] );
				VectorCopy( pstudionorms[ptricmds[1]], g_studio.arraynormals[g_studio.numverts] );
			}

			g_studio.arraycoord[g_studio.numverts][0] = g_studio.chrome[idx][0] * s;
			g_studio.arraycoord[g_studio.numverts][1] = g_studio.chrome[idx][1] * t;

			g_studio.numverts++;
		}
	}
}

#if !XASH_GL_STATIC
/*
 * Convert the inverse-transpose of the current model-view 3x3 to a
 * row-major float array. Matrix uniforms below use transpose=GL_TRUE.
 */
static void R_StudioBuildNormalMatrix( GLfloat out[9] )
{
	matrix4x4 inverse;
	int row, col;

	/*
	 * R_RotateForEntity builds modelviewMatrix = worldviewMatrix * objectMatrix.
	 * This inverse-transpose therefore matches the View * Model transform
	 * uploaded separately to the Core shader.
	 */
	if( !Matrix4x4_Invert_Full( inverse, RI.modelviewMatrix ))
		Matrix4x4_LoadIdentity( inverse );

	for( row = 0; row < 3; row++ )
		for( col = 0; col < 3; col++ )
			out[row * 3 + col] = inverse[col][row];
}
#endif

static void R_StudioDrawArrays( uint startverts, uint startelems )
{
	if( g_studio.array_overflow )
	{
		gEngfuncs.Con_Printf( S_ERROR "Studio mesh exceeds renderer vertex/index buffer capacity; skipping remaining meshes\n" );
		return;
	}

	if( startverts > g_studio.numverts || startelems > g_studio.numelems ||
		g_studio.numverts > MAXSTUDIOVERTS || g_studio.numelems > MAXSTUDIOVERTS * 6 ||
		( ( g_studio.numelems - startelems ) % 3 ) != 0 )
		return;

	/*
	 * The element builder emits absolute indices into arrayverts. Validate
	 * this mesh's range before either the VBO upload or the legacy draw path.
	 */
	for( uint i = startelems; i < g_studio.numelems; i++ )
	{
		if( g_studio.arrayelems[i] < startverts || g_studio.arrayelems[i] >= g_studio.numverts )
		{
			gEngfuncs.Con_Printf( S_ERROR "Studio mesh contains an out-of-range vertex index; skipping mesh\n" );
			return;
		}
	}

	if( g_studio.numelems == startelems )
		return;

#if !XASH_GLES && !XASH_GL_STATIC
	/*
	 * GLSL 1.20 compatibility path. Keep GLES1/NanoGL and core contexts on
	 * the legacy path until their explicit matrix and texture interfaces
	 * are available. The bound diffuse texture and fixed-function MVP are
	 * already established by the surrounding Studio material code.
	 */
	/*
	 * Core Profile path: all vertex streams are uploaded to owned buffers.
	 * The dedicated VAO isolates attribute and element-buffer state.
	 */
	if( g_studio_shader.initialized && glConfig.context == CONTEXT_TYPE_GL_CORE )
	{
		GLint old_program = 0, old_vao = 0, old_array_buffer = 0;
		GLint old_active_texture = GL_TEXTURE0_ARB;
		GLint diffuse_texture = 0, old_texture0_binding = 0;
		GLsizeiptrARB position_bytes, normal_bytes, texcoord_bytes, color_bytes, index_bytes;
		GLintptrARB normal_offset, texcoord_offset, color_offset;
		GLfloat normal_matrix[9];

		if( !g_studio_shader.vao || !g_studio_shader.vbo || !g_studio_shader.ebo )
			return;

		pglGetIntegerv( GL_CURRENT_PROGRAM, &old_program );
		pglGetIntegerv( GL_VERTEX_ARRAY_BINDING, &old_vao );
		pglGetIntegerv( GL_ARRAY_BUFFER_BINDING_ARB, &old_array_buffer );
		pglGetIntegerv( GL_ACTIVE_TEXTURE_ARB, &old_active_texture );

		/*
		 * Studio material setup binds the diffuse texture on the currently
		 * active unit. The Core shader samples unit zero, so temporarily mirror
		 * that binding there and restore unit zero before returning.
		 */
		pglGetIntegerv( GL_TEXTURE_BINDING_2D, &diffuse_texture );
		if( old_active_texture != GL_TEXTURE0_ARB )
		{
			pglActiveTextureARB( GL_TEXTURE0_ARB );
			pglGetIntegerv( GL_TEXTURE_BINDING_2D, &old_texture0_binding );
			pglBindTexture( GL_TEXTURE_2D, (GLuint)diffuse_texture );
			pglActiveTextureARB( old_active_texture );
		}
		else
			old_texture0_binding = diffuse_texture;

		position_bytes = (GLsizeiptrARB)( g_studio.numverts * sizeof( vec3_t ));
		normal_bytes = (GLsizeiptrARB)( g_studio.numverts * sizeof( vec3_t ));
		texcoord_bytes = (GLsizeiptrARB)( g_studio.numverts * sizeof( vec2_t ));
		color_bytes = (GLsizeiptrARB)( g_studio.numverts * sizeof( g_studio.arraycolor[0] ));
		index_bytes = (GLsizeiptrARB)( g_studio.numelems * sizeof( unsigned short ));
		normal_offset = (GLintptrARB)position_bytes;
		texcoord_offset = (GLintptrARB)( position_bytes + normal_bytes );
		color_offset = (GLintptrARB)( position_bytes + normal_bytes + texcoord_bytes );

		pglUseProgramObjectARB( g_studio_shader.program );
		pglBindVertexArray( g_studio_shader.vao );
		pglBindBufferARB( GL_ARRAY_BUFFER_ARB, g_studio_shader.vbo );
		pglBufferDataARB( GL_ARRAY_BUFFER_ARB, position_bytes + normal_bytes + texcoord_bytes + color_bytes, NULL, GL_STREAM_DRAW_ARB );
		pglBufferSubDataARB( GL_ARRAY_BUFFER_ARB, 0, position_bytes, g_studio.arrayverts );
		pglBufferSubDataARB( GL_ARRAY_BUFFER_ARB, normal_offset, normal_bytes, g_studio.arraynormals );
		pglBufferSubDataARB( GL_ARRAY_BUFFER_ARB, texcoord_offset, texcoord_bytes, g_studio.arraycoord );
		pglBufferSubDataARB( GL_ARRAY_BUFFER_ARB, color_offset, color_bytes, g_studio.arraycolor );

		pglEnableVertexAttribArrayARB( 0 );
		pglVertexAttribPointerARB( 0, 3, GL_FLOAT, GL_FALSE, sizeof( vec3_t ), (const GLvoid *)0 );
		pglEnableVertexAttribArrayARB( 1 );
		pglVertexAttribPointerARB( 1, 3, GL_FLOAT, GL_FALSE, sizeof( vec3_t ), (const GLvoid *)normal_offset );
		pglEnableVertexAttribArrayARB( 3 );
		pglVertexAttribPointerARB( 3, 2, GL_FLOAT, GL_FALSE, sizeof( vec2_t ), (const GLvoid *)texcoord_offset );
		pglEnableVertexAttribArrayARB( 4 );
		pglVertexAttribPointerARB( 4, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof( g_studio.arraycolor[0] ), (const GLvoid *)color_offset );

		pglBindBufferARB( GL_ELEMENT_ARRAY_BUFFER_ARB, g_studio_shader.ebo );
		pglBufferDataARB( GL_ELEMENT_ARRAY_BUFFER_ARB, index_bytes, g_studio.arrayelems, GL_STREAM_DRAW_ARB );

		pglUniformMatrix4fvARB( g_studio_shader.model_location, 1, GL_TRUE, (const GLfloat *)RI.objectMatrix );
		pglUniformMatrix4fvARB( g_studio_shader.view_location, 1, GL_TRUE, (const GLfloat *)RI.worldviewMatrix );
		pglUniformMatrix4fvARB( g_studio_shader.projection_location, 1, GL_TRUE, (const GLfloat *)RI.projectionMatrix );
		R_StudioBuildNormalMatrix( normal_matrix );
		pglUniformMatrix3fvARB( g_studio_shader.normal_location, 1, GL_TRUE, normal_matrix );

		pglActiveTextureARB( GL_TEXTURE0_ARB );
		pglUniform1iARB( g_studio_shader.diffuse_location, 0 );
		/* CPU mesh builders generate vertex colors for diffuse, chrome and glow-shell passes. */
		pglUniform1iARB( g_studio_shader.vertex_color_location, 1 );
		/*
		 * Studio Lambert, ambient and dynamic-light terms are already
		 * evaluated by R_StudioSetColorArray into arraycolor. Keep the
		 * optional synthetic shader light disabled to avoid double lighting.
		 */
		pglUniform1iARB( g_studio_shader.normal_lighting_location, 0 );
		pglUniform1iARB( g_studio_shader.alpha_test_location,
			( g_nFaceFlags & STUDIO_NF_MASKED ) ? 1 : 0 );
		pglUniform1fARB( g_studio_shader.alpha_ref_location, 0.5f );
		/* Legacy additive mode scales RGB through glColor4f(tr.blend,...). */
		pglUniform1fARB( g_studio_shader.color_scale_location,
			g_studio.rendermode == kRenderTransAdd ? tr.blend : 1.0f );

		pglDrawElements( GL_TRIANGLES, (GLsizei)( g_studio.numelems - startelems ), GL_UNSIGNED_SHORT,
			(const GLvoid *)( startelems * sizeof( unsigned short )) );

		/* Restore the caller's VAO, array buffer, program and active texture. */
		pglBindVertexArray( old_vao );
		pglBindBufferARB( GL_ARRAY_BUFFER_ARB, old_array_buffer );
		pglUseProgramObjectARB( old_program );
		if( old_active_texture != GL_TEXTURE0_ARB )
		{
			pglActiveTextureARB( GL_TEXTURE0_ARB );
			pglBindTexture( GL_TEXTURE_2D, (GLuint)old_texture0_binding );
		}
		pglActiveTextureARB( old_active_texture );
		return;
	}
	if( r_studio_shader.value > 0.0f && g_studio_shader.initialized && glConfig.context != CONTEXT_TYPE_GL_CORE )
	{
		R_StudioShaderBegin();

		pglBindBufferARB( GL_ARRAY_BUFFER_ARB, 0 );
		pglEnableVertexAttribArrayARB( 0 );
		pglVertexAttribPointerARB( 0, 3, GL_FLOAT, GL_FALSE, sizeof( vec3_t ), g_studio.arrayverts );
		pglEnableVertexAttribArrayARB( 3 );
		pglVertexAttribPointerARB( 3, 2, GL_FLOAT, GL_FALSE, sizeof( vec2_t ), g_studio.arraycoord );
		pglEnableVertexAttribArrayARB( 4 );
		pglVertexAttribPointerARB( 4, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof( g_studio.arraycolor[0] ), g_studio.arraycolor );

		pglUniform1iARB( g_studio_shader.diffuse_location, 0 );
		pglUniform1iARB( g_studio_shader.vertex_color_location,
			( g_nForceFaceFlags & STUDIO_NF_CHROME ) ? 0 : 1 );
		GL_DrawRangeElements( GL_TRIANGLES, startverts, g_studio.numverts - 1,
			g_studio.numelems - startelems, GL_UNSIGNED_SHORT, &g_studio.arrayelems[startelems] );
		R_StudioShaderEnd();
		return;
	}

	/* Client-side arrays and fixed-function state are invalid in Core Profile. */
	if( glConfig.context == CONTEXT_TYPE_GL_CORE )
		return;
#endif

	pglEnableClientState( GL_VERTEX_ARRAY );
	pglVertexPointer( 3, GL_FLOAT, 12, g_studio.arrayverts );

	pglEnableClientState( GL_TEXTURE_COORD_ARRAY );
	pglTexCoordPointer( 2, GL_FLOAT, 0, g_studio.arraycoord );

	if( !( g_nForceFaceFlags & STUDIO_NF_CHROME ) )
	{
		pglEnableClientState( GL_COLOR_ARRAY );
		pglColorPointer( 4, GL_UNSIGNED_BYTE, 0, g_studio.arraycolor );
	}

	GL_DrawRangeElements( GL_TRIANGLES, startverts, g_studio.numverts - 1, g_studio.numelems - startelems, GL_UNSIGNED_SHORT, &g_studio.arrayelems[startelems] );
	pglDisableClientState( GL_VERTEX_ARRAY );
	pglDisableClientState( GL_TEXTURE_COORD_ARRAY );
	if( !( g_nForceFaceFlags & STUDIO_NF_CHROME ) )
		pglDisableClientState( GL_COLOR_ARRAY );
}

/*
===============
R_StudioSubmitMesh

===============
*/
static void R_StudioSubmitMesh( short *ptricmds, vec3_t *pstudionorms, float s, float t, float shellscale, int tesslevel )
{
	if( g_studio.array_overflow )
		return;

	if( tesslevel > 0 )
	{
		// R_StudioDrawTruformMesh( ptricmds, pstudionorms, s, t, shellscale, tesslevel );
	}
	else if( r_studio_drawelements.value || glConfig.context == CONTEXT_TYPE_GL_CORE )
	{
		uint startArrayVerts = g_studio.numverts;
		uint startArrayElems = g_studio.numelems;

		if( FBitSet( g_nFaceFlags, STUDIO_NF_CHROME ))
			R_StudioBuildArrayChromeMesh( ptricmds, pstudionorms, s, t, shellscale );
		else if( FBitSet( g_nFaceFlags, STUDIO_NF_UV_COORDS ))
			R_StudioBuildArrayFloatMesh( ptricmds, pstudionorms );
		else
			R_StudioBuildArrayNormalMesh( ptricmds, pstudionorms, s, t );

		R_StudioDrawArrays( startArrayVerts, startArrayElems );
	}
	else
	{
		if( FBitSet( g_nFaceFlags, STUDIO_NF_CHROME ))
			R_StudioDrawChromeMesh( ptricmds, pstudionorms, s, t, shellscale );
		else if( FBitSet( g_nFaceFlags, STUDIO_NF_UV_COORDS ))
			R_StudioDrawFloatMesh( ptricmds, pstudionorms );
		else
			R_StudioDrawNormalMesh( ptricmds, pstudionorms, s, t );
	}
}

/*
===============
R_StudioDrawPoints

===============
*/
static void R_StudioDrawPoints( void )
{
	float		shellscale = 0.0f;
	qboolean		need_sort = false;

	if( !m_pStudioHeader ) return;


	g_studio.numverts = g_studio.numelems = 0;
	g_studio.array_overflow = false;

	int m_skinnum = RI.currententity->curstate.skin;
	mstudiotexture_t *ptexture = (mstudiotexture_t *)((byte *)m_pStudioHeader + m_pStudioHeader->textureindex);
	byte *pvertbone = ((byte *)m_pStudioHeader + m_pSubModel->vertinfoindex);
	byte *pnormbone = ((byte *)m_pStudioHeader + m_pSubModel->norminfoindex);

	mstudiomesh_t *pmesh = (mstudiomesh_t *)((byte *)m_pStudioHeader + m_pSubModel->meshindex);
	vec3_t *pstudioverts = (vec3_t *)((byte *)m_pStudioHeader + m_pSubModel->vertindex);
	vec3_t *pstudionorms = (vec3_t *)((byte *)m_pStudioHeader + m_pSubModel->normindex);

	short *pskinref = (short *)((byte *)m_pStudioHeader + m_pStudioHeader->skinindex);
	if( m_skinnum > 0 && m_skinnum < m_pStudioHeader->numskinfamilies )
		pskinref += (m_skinnum * m_pStudioHeader->numskinref);

	const int numverts = m_pSubModel->numverts;
	const int numnorms = m_pSubModel->numnorms;

	if( numverts < 0 || numverts > MAXSTUDIOVERTS || numnorms < 0 || numnorms > MAXSTUDIOVERTS ||
		m_pSubModel->nummesh < 0 || m_pSubModel->nummesh > MAXSTUDIOMESHES )
	{
		gEngfuncs.Con_Printf( S_ERROR "Studio submodel exceeds renderer limits; skipping model\n" );
		return;
	}

	if( FBitSet( m_pStudioHeader->flags, STUDIO_HAS_BONEWEIGHTS ) && m_pSubModel->blendvertinfoindex != 0 && m_pSubModel->blendnorminfoindex != 0 )
	{
		mstudioboneweight_t	*pvertweight = (mstudioboneweight_t *)((byte *)m_pStudioHeader + m_pSubModel->blendvertinfoindex);
		mstudioboneweight_t	*pnormweight = (mstudioboneweight_t *)((byte *)m_pStudioHeader + m_pSubModel->blendnorminfoindex);
		matrix3x4		skinMat;

		for( int i = 0; i < numverts; i++ )
		{
			R_StudioComputeSkinMatrix( &pvertweight[i], skinMat );
			Matrix3x4_VectorTransform( skinMat, pstudioverts[i], g_studio.verts[i] );
			R_LightStrength( pvertbone[i], pstudioverts[i], g_studio.lightpos[i] );
		}

		for( int i = 0; i < numnorms; i++ )
		{
			R_StudioComputeSkinMatrix( &pnormweight[i], skinMat );
			Matrix3x4_VectorRotate( skinMat, pstudionorms[i], g_studio.norms[i] );
		}
	}
	else
	{
		for( int i = 0; i < numverts; i++ )
			Matrix3x4_VectorTransform( g_studio.bonestransform[pvertbone[i]], pstudioverts[i], g_studio.verts[i] );

		for( int i = 0; i < numverts; i++ )
			R_LightStrength( pvertbone[i], pstudioverts[i], g_studio.lightpos[i] );
	}

	// generate shared normals for properly scaling glowing shell
	if( RI.currententity->curstate.renderfx == kRenderFxGlowShell )
	{
		float factor = (1.0f / 128.0f);
		shellscale = Q_max( factor, RI.currententity->curstate.renderamt * factor );
		R_StudioBuildNormalTable();
		R_StudioGenerateNormals();
	}

	int k = 0;
	for( int j = 0; j < m_pSubModel->nummesh; j++ )
	{
		g_nFaceFlags = ptexture[pskinref[pmesh[j].skinref]].flags | g_nForceFaceFlags;

		// fill in sortedmesh info
		g_studio.meshes[j].flags = g_nFaceFlags;
		g_studio.meshes[j].mesh = &pmesh[j];

		if( FBitSet( g_nFaceFlags, STUDIO_NF_MASKED|STUDIO_NF_ADDITIVE ))
			need_sort = true;

		if( RI.currententity->curstate.rendermode == kRenderTransAdd )
		{
			for( int i = 0; i < pmesh[j].numnorms; i++, k++, pstudionorms++, pnormbone++ )
			{
				if( FBitSet( g_nFaceFlags, STUDIO_NF_CHROME ))
					R_StudioSetupChrome( g_studio.chrome[k], *pnormbone, (float *)pstudionorms );
				VectorSet( g_studio.lightvalues[k], tr.blend, tr.blend, tr.blend );
			}
		}
		else
		{
			for( int i = 0; i < pmesh[j].numnorms; i++, k++, pstudionorms++, pnormbone++ )
			{
				float lv_tmp;
				if( FBitSet( m_pStudioHeader->flags, STUDIO_HAS_BONEWEIGHTS ))
					R_StudioLighting( &lv_tmp, -1, g_nFaceFlags, g_studio.norms[k] );
				else R_StudioLighting( &lv_tmp, *pnormbone, g_nFaceFlags, (float *)pstudionorms );

				if( FBitSet( g_nFaceFlags, STUDIO_NF_CHROME ))
					R_StudioSetupChrome( g_studio.chrome[k], *pnormbone, (float *)pstudionorms );
				VectorScale( g_studio.lightcolor, lv_tmp, g_studio.lightvalues[k] );
			}
		}
	}

	if( r_studio_sort_textures.value && need_sort )
	{
		// resort opaque and translucent meshes draw order
		qsort( g_studio.meshes, m_pSubModel->nummesh, sizeof( sortedmesh_t ), R_StudioMeshCompare );
	}

	// NOTE: rewind normals at start
	pstudionorms = (vec3_t *)((byte *)m_pStudioHeader + m_pSubModel->normindex);

	// backface culling for left-handed weapons
	//
	// there is a bug in GoldSrc that sets backface culling to GL_FRONT
	// but doesn't enable OpenGL GL_CULL_FACE. This allows mod developers to disable
	// backface culling through TriAPI call
	//
	// see https://github.com/FWGS/xash3d-fwgs/issues/2517
	if( glState.faceCull != GL_NONE )
	{
		if( R_AllowFlipViewModel( RI.currententity ))
		{
			tr.fFlipViewModel = true;
			GL_Cull( GL_NONE );
		}
		else
		{
			tr.fFlipViewModel = false;
			GL_Cull( GL_FRONT );
		}
	}

	for( int j = 0; j < m_pSubModel->nummesh; j++ )
	{
		float	oldblend = tr.blend;

		pmesh = g_studio.meshes[j].mesh;
		short *ptricmds = (short *)((byte *)m_pStudioHeader + pmesh->triindex);

		g_nFaceFlags = ptexture[pskinref[pmesh->skinref]].flags | g_nForceFaceFlags;
		R_StudioLoadMaterialMaps( RI.currentmodel, &ptexture[pskinref[pmesh->skinref]] );
		int diffuseIndex = ptexture[pskinref[pmesh->skinref]].index;
		for( int i = 0; i < STUDIO_MATERIAL_COUNT; i++ )
			g_studio.materialmaps[i] = diffuseIndex > 0 && diffuseIndex < MAX_TEXTURES ?
				r_studio_materialmaps[i][diffuseIndex] : NULL;
		g_studio.normalmap = R_StudioFindNormalMap( RI.currentmodel, &ptexture[pskinref[pmesh->skinref]] );
		g_studio.texturewidth = ptexture[pskinref[pmesh->skinref]].width;
		g_studio.textureheight = ptexture[pskinref[pmesh->skinref]].height;
		if(( g_studio.normalmap || g_studio.materialmaps[STUDIO_MATERIAL_GLOSS] ) &&
			!( g_nFaceFlags & ( STUDIO_NF_CHROME|STUDIO_NF_FULLBRIGHT|STUDIO_NF_ADDITIVE )))
			R_StudioBuildTangents( ptricmds, pstudioverts, m_pSubModel->numnorms );

		float s = 1.0f / (float)ptexture[pskinref[pmesh->skinref]].width;
		float t = 1.0f / (float)ptexture[pskinref[pmesh->skinref]].height;

		if( FBitSet( g_nFaceFlags, STUDIO_NF_MASKED ))
		{
			if( glConfig.context != CONTEXT_TYPE_GL_CORE )
			{
				pglEnable( GL_ALPHA_TEST );
				pglAlphaFunc( GL_GREATER, 0.5f );
			}
			pglDepthMask( GL_TRUE );
			if( R_ModelOpaque( RI.currententity->curstate.rendermode ))
				tr.blend = 1.0f;
		}
		else if( FBitSet( g_nFaceFlags, STUDIO_NF_ADDITIVE ))
		{
			if( R_ModelOpaque( RI.currententity->curstate.rendermode ))
			{
				pglBlendFunc( GL_ONE, GL_ONE );
				pglDepthMask( GL_FALSE );
				pglEnable( GL_BLEND );
				R_AllowFog( false );
			}
			else pglBlendFunc( GL_SRC_ALPHA, GL_ONE );
		}

		R_StudioSetupSkin( m_pStudioHeader, pskinref[pmesh->skinref] );

		R_StudioSubmitMesh( ptricmds, pstudionorms, s, t, shellscale, 0 );

		if( FBitSet( g_nFaceFlags, STUDIO_NF_MASKED ))
		{
			if( glConfig.context != CONTEXT_TYPE_GL_CORE )
			{
				pglAlphaFunc( GL_GREATER, DEFAULT_ALPHATEST );
				pglDisable( GL_ALPHA_TEST );
			}
		}
		else if( FBitSet( g_nFaceFlags, STUDIO_NF_ADDITIVE ) && R_ModelOpaque( RI.currententity->curstate.rendermode ))
		{
			pglDepthMask( GL_TRUE );
			pglDisable( GL_BLEND );
			R_AllowFog( true );
		}

		r_stats.c_studio_polys += pmesh->numtris;
		tr.blend = oldblend;
	}
}

/*
===============
R_StudioDrawHulls

===============
*/
static void R_StudioDrawHulls( void )
{
	/* These legacy debug/shadow helpers use immediate mode or fixed-function state. */
	if( glConfig.context == CONTEXT_TYPE_GL_CORE )
		return;
	float alpha = ( r_drawentities->value == 4 ) ? 0.5f : 1.0f;

	GL_Bind( XASH_TEXTURE0, tr.whiteTexture );
	pglTexEnvf( GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE );

	for( int i = 0; i < m_pStudioHeader->numhitboxes; i++ )
	{
		mstudiobbox_t	*pbbox = (mstudiobbox_t *)((byte *)m_pStudioHeader + m_pStudioHeader->hitboxindex);
		vec3_t		tmp, p[8];

		for( int j = 0; j < 8; j++ )
		{
			tmp[0] = (j & 1) ? pbbox[i].bbmin[0] : pbbox[i].bbmax[0];
			tmp[1] = (j & 2) ? pbbox[i].bbmin[1] : pbbox[i].bbmax[1];
			tmp[2] = (j & 4) ? pbbox[i].bbmin[2] : pbbox[i].bbmax[2];

			Matrix3x4_VectorTransform( g_studio.bonestransform[pbbox[i].bone], tmp, p[j] );
		}

		int j = (pbbox[i].group % 8);

		TriBegin( TRI_QUADS );
		TriColor4f( hullcolor[j][0], hullcolor[j][1], hullcolor[j][2], alpha );

		for( j = 0; j < 6; j++ )
		{
			float lv;
			VectorClear( tmp );
			tmp[j % 3] = (j < 3) ? 1.0f : -1.0f;
			R_StudioLighting( &lv, pbbox[i].bone, 0, tmp );

			TriBrightness( lv );
			TriVertex3fv( p[boxpnt[j][0]] );
			TriVertex3fv( p[boxpnt[j][1]] );
			TriVertex3fv( p[boxpnt[j][2]] );
			TriVertex3fv( p[boxpnt[j][3]] );
		}
		TriEnd();
	}
}

/*
===============
R_StudioDrawAbsBBox

===============
*/
static void R_StudioDrawAbsBBox( void )
{
	/* These legacy debug/shadow helpers use immediate mode or fixed-function state. */
	if( glConfig.context == CONTEXT_TYPE_GL_CORE )
		return;
	vec3_t	p[8], tmp;

	// looks ugly, skip
	if( RI.currententity == tr.viewent )
		return;

	if( !R_StudioComputeBBox( p ))
		return;

	GL_Bind( XASH_TEXTURE0, tr.whiteTexture );
	TriColor4f( 0.5f, 0.5f, 1.0f, 0.5f );
	TriRenderMode( kRenderTransAdd );

	TriBegin( TRI_QUADS );
	for( int i = 0; i < 6; i++ )
	{
		float lv;
		VectorClear( tmp );
		tmp[i % 3] = (i < 3) ? 1.0f : -1.0f;
		R_StudioLighting( &lv, -1, 0, tmp );

		TriBrightness( lv );
		TriVertex3fv( p[boxpnt[i][0]] );
		TriVertex3fv( p[boxpnt[i][1]] );
		TriVertex3fv( p[boxpnt[i][2]] );
		TriVertex3fv( p[boxpnt[i][3]] );
	}
	TriEnd();
	TriRenderMode( kRenderNormal );
}

/*
===============
R_StudioDrawBones

===============
*/
static void R_StudioDrawBones( void )
{
	/* These legacy debug/shadow helpers use immediate mode or fixed-function state. */
	if( glConfig.context == CONTEXT_TYPE_GL_CORE )
		return;
	mstudiobone_t	*pbones = (mstudiobone_t *) ((byte *)m_pStudioHeader + m_pStudioHeader->boneindex);
	vec3_t		point;

	pglDisable( GL_TEXTURE_2D );

	for( int i = 0; i < m_pStudioHeader->numbones; i++ )
	{
		if( pbones[i].parent >= 0 )
		{
			pglPointSize( 3.0f );
			pglColor3f( 1, 0.7f, 0 );
			pglBegin( GL_LINES );

			Matrix3x4_OriginFromMatrix( g_studio.bonestransform[pbones[i].parent], point );
			pglVertex3fv( point );
			Matrix3x4_OriginFromMatrix( g_studio.bonestransform[i], point );
			pglVertex3fv( point );

			pglEnd();

			pglColor3f( 0, 0, 0.8f );
			pglBegin( GL_POINTS );
			if( pbones[pbones[i].parent].parent != -1 )
			{
				Matrix3x4_OriginFromMatrix( g_studio.bonestransform[pbones[i].parent], point );
				pglVertex3fv( point );
			}
			Matrix3x4_OriginFromMatrix( g_studio.bonestransform[i], point );
			pglVertex3fv( point );
			pglEnd();
		}
		else
		{
			// draw parent bone node
			pglPointSize( 5.0f );
			pglColor3f( 0.8f, 0, 0 );
			pglBegin( GL_POINTS );
			Matrix3x4_OriginFromMatrix( g_studio.bonestransform[i], point );
			pglVertex3fv( point );
			pglEnd();
		}
	}

	pglPointSize( 1.0f );
	pglEnable( GL_TEXTURE_2D );
}

static void R_StudioDrawAttachments( void )
{
	/* These legacy debug/shadow helpers use immediate mode or fixed-function state. */
	if( glConfig.context == CONTEXT_TYPE_GL_CORE )
		return;
	pglDisable( GL_TEXTURE_2D );
	pglDisable( GL_DEPTH_TEST );

	for( int i = 0; i < m_pStudioHeader->numattachments; i++ )
	{
		vec3_t		v[4];

		mstudioattachment_t *pattachments = (mstudioattachment_t *)((byte *)m_pStudioHeader + m_pStudioHeader->attachmentindex);
		Matrix3x4_VectorTransform( g_studio.bonestransform[pattachments[i].bone], pattachments[i].org, v[0] );
		Matrix3x4_VectorTransform( g_studio.bonestransform[pattachments[i].bone], pattachments[i].vectors[0], v[1] );
		Matrix3x4_VectorTransform( g_studio.bonestransform[pattachments[i].bone], pattachments[i].vectors[1], v[2] );
		Matrix3x4_VectorTransform( g_studio.bonestransform[pattachments[i].bone], pattachments[i].vectors[2], v[3] );

		pglBegin( GL_LINES );
		pglColor3f( 1, 0, 0 );
		pglVertex3fv( v[0] );
		pglColor3f( 1, 1, 1 );
		pglVertex3fv (v[1] );
		pglColor3f( 1, 0, 0 );
		pglVertex3fv (v[0] );
		pglColor3f( 1, 1, 1 );
		pglVertex3fv (v[2] );
		pglColor3f( 1, 0, 0 );
		pglVertex3fv (v[0] );
		pglColor3f( 1, 1, 1 );
		pglVertex3fv( v[3] );
		pglEnd();

		pglPointSize( 5.0f );
		pglColor3f( 0, 1, 0 );
		pglBegin( GL_POINTS );
		pglVertex3fv( v[0] );
		pglEnd();
		pglPointSize( 1.0f );
	}

	pglEnable( GL_TEXTURE_2D );
	pglEnable( GL_DEPTH_TEST );
}

/*
===============
R_StudioSetRemapColors

===============
*/
static void R_StudioSetRemapColors( int newTop, int newBottom )
{
	if( gEngfuncs.CL_EntitySetRemapColors( RI.currententity, RI.currentmodel, newTop, newBottom ))
		m_fDoRemap = true;
}

void R_StudioResetPlayerModels( void )
{
	memset( g_studio.player_models, 0, sizeof( g_studio.player_models ));
}

/*
===============
R_StudioSetupPlayerModel

===============
*/
static model_t *R_StudioSetupPlayerModel( int index )
{
	player_info_t  *info = gEngfuncs.pfnPlayerInfo( index );

	if( index < 0 || index >= gp_cl->maxclients )
		return NULL;

	player_model_t *state = &g_studio.player_models[index];

	// g-cont: force for "dev-mode", non-local games and menu preview
	if(( gpGlobals->developer || !ENGINE_GET_PARM( PARM_SINGLEPLAYER_GAME ) || !FBitSet( RI.rvp.flags, RF_DRAW_WORLD ) ) && info->model[0] )
	{
		if( Q_strcmp( state->name, info->model ))
		{
			Q_strncpy( state->name, info->model, sizeof( state->name ));
			state->name[sizeof( state->name ) - 1] = 0;

			Q_snprintf( state->modelname, sizeof( state->modelname ), "models/player/%s/%s.mdl", info->model, info->model );

			if( gEngfuncs.fsapi->FileExists( state->modelname, false ))
				state->model = gEngfuncs.Mod_ForName( state->modelname, false, true );
			else
				state->model = NULL;

			if( !state->model )
				state->model = RI.currententity->model;
		}
	}
	else
	{
		if( state->model != RI.currententity->model )
			state->model = RI.currententity->model;
		state->name[0] = 0;
	}

	return state->model;
}

/*
================
R_GetEntityRenderMode

check for texture flags
================
*/
int R_GetEntityRenderMode( cl_entity_t *ent )
{
	model_t *model = NULL;

	cl_entity_t *oldent = RI.currententity;
	RI.currententity = ent;

	if( ent->player ) // check it for real playermodel
		model = R_StudioSetupPlayerModel( ent->curstate.number - 1 );

	if( !model )
		model = ent->model;

	RI.currententity = oldent;

	studiohdr_t *phdr;
	if(( phdr = gEngfuncs.Mod_Extradata( mod_studio, model )) == NULL )
	{
		if( R_ModelOpaque( ent->curstate.rendermode ))
		{
			// forcing to choose right sorting type
			if(( model && model->type == mod_brush ) && FBitSet( model->flags, MODEL_TRANSPARENT ))
				return kRenderTransAlpha;
		}
		return ent->curstate.rendermode;
	}
	mstudiotexture_t *ptexture = (mstudiotexture_t *)((byte *)phdr + phdr->textureindex);

	int opaque = 0, trans = 0;
	for( int i = 0; i < phdr->numtextures; i++, ptexture++ )
	{
		// ignore chrome & additive it's just a specular-like effect
		if( FBitSet( ptexture->flags, STUDIO_NF_ADDITIVE ) && !FBitSet( ptexture->flags, STUDIO_NF_CHROME ))
			trans++;
		else opaque++;
	}

	// if model is more additive than opaque
	if( trans > opaque )
		return kRenderTransAdd;
	return ent->curstate.rendermode;
}

/*
===============
R_StudioClientEvents

===============
*/
static void R_StudioClientEvents( void )
{
	cl_entity_t	*e = RI.currententity;

	if( g_studio.frametime == 0.0 )
		return; // gamepaused

	// fill attachments with interpolated origin
	if( m_pStudioHeader->numattachments <= 0 )
	{
		Matrix3x4_OriginFromMatrix( g_studio.rotationmatrix, e->attachment[0] );
		Matrix3x4_OriginFromMatrix( g_studio.rotationmatrix, e->attachment[1] );
		Matrix3x4_OriginFromMatrix( g_studio.rotationmatrix, e->attachment[2] );
		Matrix3x4_OriginFromMatrix( g_studio.rotationmatrix, e->attachment[3] );
	}

	if( FBitSet( e->curstate.effects, EF_MUZZLEFLASH ))
	{
		dlight_t	*el = gEngfuncs.CL_AllocElight( 0 );

		ClearBits( e->curstate.effects, EF_MUZZLEFLASH );
		VectorCopy( e->attachment[0], el->origin );
		el->die = gp_cl->time + 0.05f;
		el->color.r = 255;
		el->color.g = 192;
		el->color.b = 64;
		el->decay = 320;
		el->radius = 24;
	}

	int sequence = bound( 0, e->curstate.sequence, m_pStudioHeader->numseq - 1 );
	mstudioseqdesc_t *pseqdesc = (mstudioseqdesc_t *)((byte *)m_pStudioHeader + m_pStudioHeader->seqindex) + sequence;

	// no events for this animation
	if( pseqdesc->numevents == 0 )
		return;

	float end = R_StudioEstimateFrame( e, pseqdesc, g_studio.time );
	float start = end - e->curstate.framerate * gp_host->frametime * pseqdesc->fps;
	mstudioevent_t *pevent = (mstudioevent_t *)((byte *)m_pStudioHeader + pseqdesc->eventindex);

	if( e->latched.sequencetime == e->curstate.animtime )
	{
		if( !FBitSet( pseqdesc->flags, STUDIO_LOOPING ))
			start = -0.01f;
	}

	for( int i = 0; i < pseqdesc->numevents; i++ )
	{
		// ignore all non-client-side events
		if( pevent[i].event < EVENT_CLIENT )
			continue;

		if( (float)pevent[i].frame > start && pevent[i].frame <= end )
			gEngfuncs.pfnStudioEvent( &pevent[i], e );
	}
}

/*
===============
R_StudioGetForceFaceFlags

===============
*/
static int R_StudioGetForceFaceFlags( void )
{
	return g_nForceFaceFlags;
}

/*
===============
R_StudioSetForceFaceFlags

===============
*/
static void R_StudioSetForceFaceFlags( int flags )
{
	g_nForceFaceFlags = flags;
}

/*
===============
pfnStudioSetHeader

===============
*/
static void R_StudioSetHeader( studiohdr_t *pheader )
{
	m_pStudioHeader = pheader;
	m_fDoRemap = false;
}

studiohdr_t *R_StudioGetHeader( void )
{
	return m_pStudioHeader;
}

/*
===============
R_StudioSetRenderModel

===============
*/
static void R_StudioSetRenderModel( model_t *model )
{
	RI.currentmodel = model;
}

/*
===============
R_StudioSetupRenderer

===============
*/
static void R_StudioSetupRenderer( int rendermode )
{
	studiohdr_t	*phdr = m_pStudioHeader;

	if( rendermode > kRenderTransAdd ) rendermode = 0;
	g_studio.rendermode = bound( 0, rendermode, kRenderTransAdd );

	if( g_studio.rendermode == kRenderTransAdd || g_studio.rendermode == kRenderGlow )
		R_AllowFog( false );

	if( glConfig.context != CONTEXT_TYPE_GL_CORE )
	{
		pglTexEnvf( GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE );
		pglDisable( GL_ALPHA_TEST );
		pglShadeModel( GL_SMOOTH );
	}

	// a point to setup local to world transform for boneweighted models
	if( phdr && FBitSet( phdr->flags, STUDIO_HAS_BONEINFO ))
	{
		// NOTE: extended boneinfo goes immediately after bones
		mstudioboneinfo_t *boneinfo = (mstudioboneinfo_t *)((byte *)phdr + phdr->boneindex + phdr->numbones * sizeof( mstudiobone_t ));

		for( int i = 0; i < phdr->numbones; i++ )
			Matrix3x4_ConcatTransforms( g_studio.worldtransform[i], g_studio.bonestransform[i], boneinfo[i].poseToBone );
	}
}

/*
===============
R_StudioRestoreRenderer

===============
*/
static void R_StudioRestoreRenderer( void )
{
	if( g_studio.rendermode != kRenderNormal )
		pglDisable( GL_BLEND );

	if( g_studio.rendermode == kRenderTransAdd || g_studio.rendermode == kRenderGlow )
		R_AllowFog( true );

	if( glConfig.context != CONTEXT_TYPE_GL_CORE )
	{
		pglTexEnvf( GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE );
		pglShadeModel( GL_FLAT );
	}
	m_fDoRemap = false;
}

/*
===============
R_StudioSetChromeOrigin

===============
*/
static void R_StudioSetChromeOrigin( void )
{
	VectorCopy( RI.rvp.vieworigin, g_studio.chrome_origin );
}

/*
===============
R_StudioDrawPointsShadow

===============
*/
static void R_StudioDrawPointsShadow( void )
{
	/* These legacy debug/shadow helpers use immediate mode or fixed-function state. */
	if( glConfig.context == CONTEXT_TYPE_GL_CORE )
		return;
	vec3_t		point;

	if( FBitSet( RI.currententity->curstate.effects, EF_NOSHADOW ))
		return;

	if( glState.stencilEnabled )
		pglEnable( GL_STENCIL_TEST );

	float vec_x = -g_studio.lightvec[0] * 8.0f;
	float vec_y = -g_studio.lightvec[1] * 8.0f;

	for( int k = 0; k < m_pSubModel->nummesh; k++ )
	{
		mstudiomesh_t *pmesh = (mstudiomesh_t *)((byte *)m_pStudioHeader + m_pSubModel->meshindex) + k;
		short *ptricmds = (short *)((byte *)m_pStudioHeader + pmesh->triindex);

		r_stats.c_studio_polys += pmesh->numtris;

		int i;
		while(( i = *( ptricmds++ )))
		{
			if( i < 0 )
			{
				pglBegin( GL_TRIANGLE_FAN );
				i = -i;
			}
			else
			{
				pglBegin( GL_TRIANGLE_STRIP );
			}


			for( ; i > 0; i--, ptricmds += 4 )
			{
				float *av = g_studio.verts[ptricmds[0]];
				point[0] = av[0] - (vec_x * ( av[2] - g_studio.lightspot[2] ));
				point[1] = av[1] - (vec_y * ( av[2] - g_studio.lightspot[2] ));
				point[2] = g_studio.lightspot[2] + 1.0f;

				pglVertex3fv( point );
			}

			pglEnd();
		}
	}

	if( glState.stencilEnabled )
		pglDisable( GL_STENCIL_TEST );
}

/*
===============
GL_StudioSetRenderMode

set rendermode for studiomodel
===============
*/
static void GL_StudioSetRenderMode( int rendermode )
{
	switch( rendermode )
	{
	case kRenderNormal:
		break;
	case kRenderTransColor:
		pglBlendFunc( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA );
		if( glConfig.context != CONTEXT_TYPE_GL_CORE )
			pglTexEnvi( GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE );
		pglEnable( GL_BLEND );
		break;
	case kRenderTransAdd:
		if( glConfig.context != CONTEXT_TYPE_GL_CORE )
		{
			pglTexEnvf( GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE );
			pglColor4f( tr.blend, tr.blend, tr.blend, 1.0f );
		}
		pglBlendFunc( GL_ONE, GL_ONE );
		pglDepthMask( GL_FALSE );
		pglEnable( GL_BLEND );
		break;
	default:
		if( glConfig.context != CONTEXT_TYPE_GL_CORE )
		{
			pglTexEnvf( GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE );
			pglColor4f( 1.0f, 1.0f, 1.0f, tr.blend );
		}
		pglBlendFunc( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA );
		pglDepthMask( GL_TRUE );
		pglEnable( GL_BLEND );
		break;
	}
}

/*
===============
GL_StudioDrawShadow

g-cont: don't modify this code it's 100% matched with
original GoldSrc code and used in some mods to enable
studio shadows with some asm tricks
===============
*/
static void GL_StudioDrawShadow( void )
{
	pglDepthMask( GL_TRUE );

	if(( r_shadows.value || gl_shadows.value ) && g_studio.rendermode != kRenderTransAdd && !FBitSet( RI.currentmodel->flags, STUDIO_AMBIENT_LIGHT ))
	{
		float	color = 1.0f - (tr.blend * 0.5f);

		pglDisable( GL_TEXTURE_2D );
		pglBlendFunc( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA );
		pglEnable( GL_BLEND );
		pglColor4f( 0.0f, 0.0f, 0.0f, 1.0f - color );

		pglDepthFunc( GL_LESS );
		R_StudioDrawPointsShadow();
		pglDepthFunc( GL_LEQUAL );

		pglEnable( GL_TEXTURE_2D );
		pglDisable( GL_BLEND );
		pglColor4f( 1.0f, 1.0f, 1.0f, 1.0f );
		pglShadeModel( GL_SMOOTH );
	}
}

/*
====================
StudioRenderFinal

====================
*/
static void R_StudioRenderFinal( void )
{
	int rendermode = R_StudioGetForceFaceFlags() ? kRenderTransAdd : RI.currententity->curstate.rendermode;
	R_StudioSetupRenderer( rendermode );

	if( r_drawentities->value == 2 )
	{
		R_StudioDrawBones();
	}
	else if( r_drawentities->value == 3 )
	{
		R_StudioDrawHulls();
	}
	else
	{
		for( int i = 0; i < m_pStudioHeader->numbodyparts; i++ )
		{
			R_StudioSetupModel( i, (void**)&m_pBodyPart, (void**)&m_pSubModel );

			GL_StudioSetRenderMode( rendermode );
			R_StudioDrawPoints();
			GL_StudioDrawShadow();
		}
	}

	if( r_drawentities->value == 4 )
	{
		TriRenderMode( kRenderTransAdd );
		R_StudioDrawHulls( );
		TriRenderMode( kRenderNormal );
	}

	if( r_drawentities->value == 5 )
	{
		R_StudioDrawAbsBBox( );
	}

	if( r_drawentities->value == 6 )
	{
		R_StudioDrawAttachments();
	}

	if( r_drawentities->value == 7 && glConfig.context != CONTEXT_TYPE_GL_CORE )
	{
		vec3_t	origin;

		pglDisable( GL_TEXTURE_2D );
		pglDisable( GL_DEPTH_TEST );

		Matrix3x4_OriginFromMatrix( g_studio.rotationmatrix, origin );

		pglBegin( GL_LINES );
		pglColor3f( 1, 0.5, 0 );
		pglVertex3fv( origin );
		pglVertex3fv( g_studio.lightspot );
		pglEnd();

		pglBegin( GL_LINES );
		pglColor3f( 0, 0.5, 1 );
		VectorMA( g_studio.lightspot, -64.0f, g_studio.lightvec, origin );
		pglVertex3fv( g_studio.lightspot );
		pglVertex3fv( origin );
		pglEnd();

		pglPointSize( 5.0f );
		pglColor3f( 1, 0, 0 );
		pglBegin( GL_POINTS );
		pglVertex3fv( g_studio.lightspot );
		pglEnd();
		pglPointSize( 1.0f );

		pglEnable( GL_DEPTH_TEST );
		pglEnable( GL_TEXTURE_2D );
	}

	R_StudioRestoreRenderer();
}

static void R_StudioRenderSpecular( void )
{
	int renderfx = RI.currententity->curstate.renderfx;
	g_studio.chromeRoughness = RI.currententity == tr.viewent ? bound( 0.0f, gl_roughness.value, 1.0f ) : 0.0f;
	g_studio.pbrReflectionPass = RI.currententity == tr.viewent && gl_pbr_reflection.value;
	g_studio.fresnelReflectionPass = gl_specular.value > 0.0f || r_fresnel.value > 0.0f;
	if( renderfx == kRenderFxGlowShell )
		RI.currententity->curstate.renderfx = kRenderFxNone;

	R_StudioSetForceFaceFlags( STUDIO_NF_CHROME );
	TriSpriteTexture( gEngfuncs.GetDefaultSprite( REF_CHROME_SPRITE ), 0 );
	R_StudioRenderFinal();
	R_StudioSetForceFaceFlags( 0 );

	g_studio.chromeRoughness = 0.0f;
	g_studio.pbrReflectionPass = false;
	g_studio.fresnelReflectionPass = false;
	RI.currententity->curstate.renderfx = renderfx;
}

/*
====================
StudioRenderModel

====================
*/
static void R_StudioRenderModel( void )
{
	R_StudioSetChromeOrigin();
	R_StudioSetForceFaceFlags( 0 );

	if( RI.currententity->curstate.renderfx == kRenderFxGlowShell )
	{
		RI.currententity->curstate.renderfx = kRenderFxNone;

		R_StudioRenderFinal( );

		R_StudioSetForceFaceFlags( STUDIO_NF_CHROME );
		TriSpriteTexture( gEngfuncs.GetDefaultSprite( REF_CHROME_SPRITE ), 0 );
		RI.currententity->curstate.renderfx = kRenderFxGlowShell;

		R_StudioRenderFinal( );
	}
	else
	{
		R_StudioRenderFinal( );
	}

	if( gl_specular.value || r_fresnel.value || ( RI.currententity == tr.viewent && gl_pbr_reflection.value ))
		R_StudioRenderSpecular();
}

/*
====================
StudioEstimateGait

====================
*/
static void R_StudioEstimateGait( entity_state_t *pplayer )
{
	vec3_t	est_velocity;
	float dt = bound( 0.0f, g_studio.frametime, 1.0f );

	if( dt == 0.0f || m_pPlayerInfo->renderframe == tr.realframecount )
	{
		m_flGaitMovement = 0;
		return;
	}

	VectorSubtract( RI.currententity->origin, m_pPlayerInfo->prevgaitorigin, est_velocity );
	VectorCopy( RI.currententity->origin, m_pPlayerInfo->prevgaitorigin );
	m_flGaitMovement = VectorLength( est_velocity );

	if( dt <= 0.0f || m_flGaitMovement / dt < 5.0f )
	{
		m_flGaitMovement = 0.0f;
		est_velocity[0] = 0.0f;
		est_velocity[1] = 0.0f;
	}

	if( est_velocity[1] == 0.0f && est_velocity[0] == 0.0f )
	{
		float	flYawDiff = RI.currententity->angles[YAW] - m_pPlayerInfo->gaityaw;

		flYawDiff = flYawDiff - (int)(flYawDiff / 360) * 360;
		if( flYawDiff > 180.0f ) flYawDiff -= 360.0f;
		if( flYawDiff < -180.0f ) flYawDiff += 360.0f;

		if( dt < 0.25f )
			flYawDiff *= dt * 4.0f;
		else flYawDiff *= dt;

		m_pPlayerInfo->gaityaw += flYawDiff;
		m_pPlayerInfo->gaityaw = m_pPlayerInfo->gaityaw - (int)(m_pPlayerInfo->gaityaw / 360) * 360;

		m_flGaitMovement = 0.0f;
	}
	else
	{
		m_pPlayerInfo->gaityaw = ( atan2( est_velocity[1], est_velocity[0] ) * 180 / M_PI_F );
		if( m_pPlayerInfo->gaityaw > 180.0f ) m_pPlayerInfo->gaityaw = 180.0f;
		if( m_pPlayerInfo->gaityaw < -180.0f ) m_pPlayerInfo->gaityaw = -180.0f;
	}

}

/*
====================
StudioProcessGait

====================
*/
static void R_StudioProcessGait( entity_state_t *pplayer )
{
	if( RI.currententity->curstate.sequence >= m_pStudioHeader->numseq )
		RI.currententity->curstate.sequence = 0;

	float dt = bound( 0.0f, g_studio.frametime, 1.0f );

	mstudioseqdesc_t *pseqdesc = (mstudioseqdesc_t *)((byte *)m_pStudioHeader + m_pStudioHeader->seqindex) + RI.currententity->curstate.sequence;

	int iBlend;
	R_StudioPlayerBlend( pseqdesc, &iBlend, &RI.currententity->angles[PITCH] );

	RI.currententity->latched.prevangles[PITCH] = RI.currententity->angles[PITCH];
	RI.currententity->curstate.blending[0] = iBlend;
	RI.currententity->latched.prevblending[0] = RI.currententity->curstate.blending[0];
	RI.currententity->latched.prevseqblending[0] = RI.currententity->curstate.blending[0];
	R_StudioEstimateGait( pplayer );

	// calc side to side turning
	float flYaw = RI.currententity->angles[YAW] - m_pPlayerInfo->gaityaw;
	flYaw = flYaw - (int)(flYaw / 360) * 360;
	if( flYaw < -180.0f ) flYaw = flYaw + 360.0f;
	if( flYaw > 180.0f ) flYaw = flYaw - 360.0f;

	if( flYaw > 120.0f )
	{
		m_pPlayerInfo->gaityaw = m_pPlayerInfo->gaityaw - 180.0f;
		m_flGaitMovement = -m_flGaitMovement;
		flYaw = flYaw - 180.0f;
	}
	else if( flYaw < -120.0f )
	{
		m_pPlayerInfo->gaityaw = m_pPlayerInfo->gaityaw + 180.0f;
		m_flGaitMovement = -m_flGaitMovement;
		flYaw = flYaw + 180.0f;
	}

	// adjust torso
	RI.currententity->curstate.controller[0] = ((flYaw / 4.0f) + 30.0f) / (60.0f / 255.0f);
	RI.currententity->curstate.controller[1] = ((flYaw / 4.0f) + 30.0f) / (60.0f / 255.0f);
	RI.currententity->curstate.controller[2] = ((flYaw / 4.0f) + 30.0f) / (60.0f / 255.0f);
	RI.currententity->curstate.controller[3] = ((flYaw / 4.0f) + 30.0f) / (60.0f / 255.0f);
	RI.currententity->latched.prevcontroller[0] = RI.currententity->curstate.controller[0];
	RI.currententity->latched.prevcontroller[1] = RI.currententity->curstate.controller[1];
	RI.currententity->latched.prevcontroller[2] = RI.currententity->curstate.controller[2];
	RI.currententity->latched.prevcontroller[3] = RI.currententity->curstate.controller[3];

	RI.currententity->angles[YAW] = m_pPlayerInfo->gaityaw;
	if( RI.currententity->angles[YAW] < -0 ) RI.currententity->angles[YAW] += 360.0f;
	RI.currententity->latched.prevangles[YAW] = RI.currententity->angles[YAW];

	if( pplayer->gaitsequence >= m_pStudioHeader->numseq )
		pplayer->gaitsequence = 0;

	pseqdesc = (mstudioseqdesc_t *)((byte *)m_pStudioHeader + m_pStudioHeader->seqindex) + pplayer->gaitsequence;

	// calc gait frame
	if( pseqdesc->linearmovement[0] > 0 )
		m_pPlayerInfo->gaitframe += (m_flGaitMovement / pseqdesc->linearmovement[0]) * pseqdesc->numframes;
	else m_pPlayerInfo->gaitframe += pseqdesc->fps * dt;

	// do modulo
	m_pPlayerInfo->gaitframe = m_pPlayerInfo->gaitframe - (int)(m_pPlayerInfo->gaitframe / pseqdesc->numframes) * pseqdesc->numframes;
	if( m_pPlayerInfo->gaitframe < 0 ) m_pPlayerInfo->gaitframe += pseqdesc->numframes;
}

/*
===============
R_StudioDrawPlayer

===============
*/
static int R_StudioDrawPlayer( int flags, entity_state_t *pplayer )
{
	alight_t	lighting;
	vec3_t	dir;

	int m_nPlayerIndex = pplayer->number - 1;

	if( m_nPlayerIndex < 0 || m_nPlayerIndex >= gp_cl->maxclients )
		return 0;

	RI.currentmodel = R_StudioSetupPlayerModel( m_nPlayerIndex );
	if( RI.currentmodel == NULL )
		return 0;

	R_StudioSetHeader((studiohdr_t *)gEngfuncs.Mod_Extradata( mod_studio, RI.currentmodel ));

	if( pplayer->gaitsequence )
	{
		m_pPlayerInfo = pfnPlayerInfo( m_nPlayerIndex );
		vec3_t orig_angles = Vec3( RI.currententity->angles );

		R_StudioProcessGait( pplayer );

		m_pPlayerInfo->gaitsequence = pplayer->gaitsequence;
		m_pPlayerInfo = NULL;

		R_StudioSetUpTransform( RI.currententity );
		VectorCopy( orig_angles, RI.currententity->angles );
	}
	else
	{
		RI.currententity->curstate.controller[0] = 127;
		RI.currententity->curstate.controller[1] = 127;
		RI.currententity->curstate.controller[2] = 127;
		RI.currententity->curstate.controller[3] = 127;
		RI.currententity->latched.prevcontroller[0] = RI.currententity->curstate.controller[0];
		RI.currententity->latched.prevcontroller[1] = RI.currententity->curstate.controller[1];
		RI.currententity->latched.prevcontroller[2] = RI.currententity->curstate.controller[2];
		RI.currententity->latched.prevcontroller[3] = RI.currententity->curstate.controller[3];

		m_pPlayerInfo = pfnPlayerInfo( m_nPlayerIndex );
		m_pPlayerInfo->gaitsequence = 0;

		R_StudioSetUpTransform( RI.currententity );
	}

	if( flags & STUDIO_RENDER )
	{
		// see if the bounding box lets us trivially reject, also sets
		if( !R_StudioCheckBBox( ))
			return 0;

		r_stats.c_studio_models_drawn++;
		g_studio.framecount++; // render data cache cookie

		if( m_pStudioHeader->numbodyparts == 0 )
			return 1;
	}

	m_pPlayerInfo = pfnPlayerInfo( m_nPlayerIndex );
	R_StudioSetupBones( RI.currententity );
	R_StudioSaveBones( );

	m_pPlayerInfo->renderframe = tr.realframecount;
	m_pPlayerInfo = NULL;

	if( flags & STUDIO_EVENTS )
	{
		R_StudioCalcAttachments( );
		R_StudioClientEvents( );

		// copy attachments into global entity array
		if( RI.currententity->index > 0 )
		{
			cl_entity_t *ent = CL_GetEntityByIndex( RI.currententity->index );
			memcpy( ent->attachment, RI.currententity->attachment, sizeof( vec3_t ) * 4 );
		}
	}

	if( flags & STUDIO_RENDER )
	{
		// change body if it's a menu entity
		if( cl_himodels->value && ( RI.currentmodel != RI.currententity->model || !FBitSet( RI.rvp.flags, RF_DRAW_WORLD )))
		{
			// show highest resolution multiplayer model
			RI.currententity->curstate.body = 255;
		}

		if( !( !gpGlobals->developer && gp_cl->maxclients == 1 ) && ( RI.currentmodel == RI.currententity->model ))
			RI.currententity->curstate.body = 1; // force helmet

		lighting.plightvec = dir;
		R_EntityDynamicLight( RI.currententity, &lighting, FBitSet( RI.rvp.flags, RF_DRAW_WORLD ), g_studio.time, g_studio.lightspot, g_studio.lightvec, gl_light.value );

		R_StudioEntityLight( &lighting );

		// model and frame independant
		R_StudioSetupLighting( &lighting );

		m_pPlayerInfo = pfnPlayerInfo( m_nPlayerIndex );

		// get remap colors
		g_nTopColor = m_pPlayerInfo->topcolor;
		g_nBottomColor = m_pPlayerInfo->bottomcolor;

		if( g_nTopColor < 0 ) g_nTopColor = 0;
		if( g_nTopColor > 360 ) g_nTopColor = 360;
		if( g_nBottomColor < 0 ) g_nBottomColor = 0;
		if( g_nBottomColor > 360 ) g_nBottomColor = 360;

		R_StudioSetRemapColors( g_nTopColor, g_nBottomColor );

		R_StudioRenderModel( );
		m_pPlayerInfo = NULL;

		if( pplayer->weaponmodel )
		{
			cl_entity_t	saveent = *RI.currententity;
			model_t		*pweaponmodel = CL_ModelHandle( pplayer->weaponmodel );

			m_pStudioHeader = (studiohdr_t *)gEngfuncs.Mod_Extradata( mod_studio, pweaponmodel );

			R_StudioMergeBones( RI.currententity, pweaponmodel );
			R_StudioSetupLighting( &lighting );
			R_StudioRenderModel( );
			R_StudioCalcAttachments( );

			*RI.currententity = saveent;
		}
	}

	return 1;
}

/*
===============
R_StudioDrawModel

===============
*/
static int R_StudioDrawModel( int flags )
{
	alight_t	lighting;
	vec3_t	dir;

	if( RI.currententity->curstate.renderfx == kRenderFxDeadPlayer )
	{
		if( RI.currententity->curstate.renderamt <= 0 ||
			RI.currententity->curstate.renderamt > gp_cl->maxclients )
			return 0;

		// get copy of player
		entity_state_t deadplayer = *R_StudioGetPlayerState( RI.currententity->curstate.renderamt - 1 );

		// clear weapon, movement state
		deadplayer.number = RI.currententity->curstate.renderamt;
		deadplayer.weaponmodel = 0;
		deadplayer.gaitsequence = 0;

		deadplayer.movetype = MOVETYPE_NONE;
		VectorCopy( RI.currententity->curstate.angles, deadplayer.angles );
		VectorCopy( RI.currententity->curstate.origin, deadplayer.origin );

		g_studio.interpolate = false;
		int result = R_StudioDrawPlayer( flags, &deadplayer ); // draw as though it were a player
		g_studio.interpolate = true;

		return result;
	}

	R_StudioSetHeader((studiohdr_t *)gEngfuncs.Mod_Extradata( mod_studio, RI.currentmodel ));

	R_StudioSetUpTransform( RI.currententity );

	if( flags & STUDIO_RENDER )
	{
		// see if the bounding box lets us trivially reject, also sets
		if( !R_StudioCheckBBox( ))
			return 0;

		r_stats.c_studio_models_drawn++;
		g_studio.framecount++; // render data cache cookie

		if( m_pStudioHeader->numbodyparts == 0 )
			return 1;
	}

	if( RI.currententity->curstate.movetype == MOVETYPE_FOLLOW )
		R_StudioMergeBones( RI.currententity, RI.currentmodel );
	else R_StudioSetupBones( RI.currententity );

	R_StudioSaveBones();

	if( flags & STUDIO_EVENTS )
	{
		R_StudioCalcAttachments( );
		R_StudioClientEvents( );

		// copy attachments into global entity array
		if( RI.currententity->index > 0 )
		{
			cl_entity_t *ent = CL_GetEntityByIndex( RI.currententity->index );
			memcpy( ent->attachment, RI.currententity->attachment, sizeof( vec3_t ) * 4 );
		}
	}

	if( flags & STUDIO_RENDER )
	{
		lighting.plightvec = dir;
		R_EntityDynamicLight( RI.currententity, &lighting, FBitSet( RI.rvp.flags, RF_DRAW_WORLD ), g_studio.time, g_studio.lightspot, g_studio.lightvec, gl_light.value );

		R_StudioEntityLight( &lighting );

		// model and frame independant
		R_StudioSetupLighting( &lighting );

		// get remap colors
		g_nTopColor = RI.currententity->curstate.colormap & 0xFF;
		g_nBottomColor = (RI.currententity->curstate.colormap & 0xFF00) >> 8;

		R_StudioSetRemapColors( g_nTopColor, g_nBottomColor );

		R_StudioRenderModel();
	}

	return 1;
}

/*
=================
R_StudioDrawModelInternal
=================
*/
static void R_StudioDrawModelInternal( cl_entity_t *e, int flags )
{
	if( !FBitSet( RI.rvp.flags, RF_DRAW_WORLD ))
	{
		if( e->player )
			R_StudioDrawPlayer( flags, &e->curstate );
		else R_StudioDrawModel( flags );
	}
	else if( unlikely( r_studio_builtin_renderer.value ))
	{
		if( e->player )
			R_StudioDrawPlayer( flags, R_StudioGetPlayerState( e->index - 1 ));
		else R_StudioDrawModel( flags );
	}
	else
	{
		// select the properly method
		if( e->player )
			pStudioDraw->StudioDrawPlayer( flags, R_StudioGetPlayerState( e->index - 1 ));
		else pStudioDraw->StudioDrawModel( flags );
	}
}

static cl_entity_t *R_FindParentEntity( cl_entity_t *e, cl_entity_t **entities, uint num_entities )
{
	for( uint i = 0; i < num_entities; i++ )
	{
		if( entities[i]->index == e->curstate.aiment )
			return entities[i];
	}

	return NULL;
}

/*
=================
R_DrawStudioModel
=================
*/
void R_DrawStudioModel( cl_entity_t *e )
{
	if( FBitSet( RI.rvp.flags, RF_DRAW_CUBEMAP ))
		return;

	R_StudioSetupTimings();

	if( e->player )
	{
		R_StudioDrawModelInternal( e, STUDIO_RENDER|STUDIO_EVENTS );
	}
	else if( e->curstate.movetype == MOVETYPE_FOLLOW )
	{
		cl_entity_t *parent = CL_GetEntityByIndex( e->curstate.aiment );

		if( !parent || !parent->model || parent->model->type != mod_studio )
			return;

		parent = R_FindParentEntity( e, tr.draw_list->solid_entities, tr.draw_list->num_solid_entities );

		if( !parent )
			parent = R_FindParentEntity( e, tr.draw_list->trans_entities, tr.draw_list->num_trans_entities );

		if( parent )
		{
			RI.currententity = parent;
			R_StudioDrawModelInternal( RI.currententity, 0 );
			VectorCopy( RI.currententity->curstate.origin, e->curstate.origin );
			VectorCopy( RI.currententity->origin, e->origin );
			RI.currententity = e;

			R_StudioDrawModelInternal( e, STUDIO_RENDER|STUDIO_EVENTS );
		}
	}
	else
	{
		R_StudioDrawModelInternal( e, STUDIO_RENDER|STUDIO_EVENTS );
	}
}

/*
=================
R_RunViewmodelEvents
=================
*/
void R_RunViewmodelEvents( void )
{
	if( r_drawviewmodel->value == 0 )
		return;

	if( ENGINE_GET_PARM( PARM_THIRDPERSON ))
		return;

	// ignore in thirdperson, camera view or client is died
	if( FBitSet( RI.rvp.flags, RF_DRAW_CUBEMAP ) || ENGINE_GET_PARM( PARM_LOCAL_HEALTH ) <= 0 || !CL_IsViewEntityLocalPlayer())
		return;

	RI.currententity = tr.viewent;

	if( !RI.currententity->model || RI.currententity->model->type != mod_studio )
		return;

	R_StudioSetupTimings();

	vec3_t simorg = Vec3( gp_cl->simorg );
	for( int i = 0; i < 4; i++ )
		VectorCopy( simorg, RI.currententity->attachment[i] );
	RI.currentmodel = RI.currententity->model;

	R_StudioDrawModelInternal( RI.currententity, STUDIO_EVENTS );
}

/*
=================
R_DrawViewModel
=================
*/
void R_DrawViewModel( void )
{
	cl_entity_t	*view = tr.viewent;

	R_GatherPlayerLight( view );

	if( r_drawviewmodel->value == 0 )
		return;

	if( ENGINE_GET_PARM( PARM_THIRDPERSON ))
		return;

	// ignore in thirdperson, camera view or client is died
	if( FBitSet( RI.rvp.flags, RF_DRAW_CUBEMAP ) || ENGINE_GET_PARM( PARM_LOCAL_HEALTH ) <= 0 || !CL_IsViewEntityLocalPlayer())
		return;

	tr.blend = CL_FxBlend( view ) / 255.0f;
	if( !R_ModelOpaque( view->curstate.rendermode ) && tr.blend <= 0.0f )
		return; // invisible ?

	RI.currententity = view;

	if( !RI.currententity->model )
		return;

	// adjust the depth range to prevent view model from poking into walls
	pglDepthRange( gldepthmin, gldepthmin + VIEWMODEL_DEPTH_RANGE * ( gldepthmax - gldepthmin ));
	RI.currentmodel = RI.currententity->model;

	switch( RI.currententity->model->type )
	{
	case mod_alias:
		R_DrawAliasModel( RI.currententity );
		break;
	case mod_studio:
		R_StudioSetupTimings();
		R_StudioDrawModelInternal( RI.currententity, STUDIO_RENDER );
		break;
	}

	// restore depth range
	pglDepthRange( gldepthmin, gldepthmax );
}

/*
====================
R_StudioLoadTexture

load model texture with unique name
====================
*/
static void R_StudioLoadTexture( model_t *mod, studiohdr_t *phdr, mstudiotexture_t *ptexture )
{
	int		flags = 0;
	char		texname[128], name[128], mdlname[128];
	texture_t		*tx = NULL;
	qboolean load_external = false;

	if( ptexture->flags & STUDIO_NF_NORMALMAP )
		flags |= (TF_NORMALMAP);

	// store some textures for remapping
	if( !Q_strnicmp( ptexture->name, "DM_Base", 7 ) || !Q_strnicmp( ptexture->name, "remap", 5 ))
	{
		char	val[6];

		int i = mod->numtextures;
		mod->textures = (texture_t **)Mem_Realloc( mod->mempool, mod->textures, ( i + 1 ) * sizeof( texture_t* ));
		int size = ptexture->width * ptexture->height + 768;
		tx = Mem_Calloc( mod->mempool, sizeof( *tx ) + size );
		mod->textures[i] = tx;

		// store ranges into anim_min, anim_max etc
		if( !Q_strnicmp( ptexture->name, "DM_Base", 7 ))
		{
			Q_strncpy( tx->name, "DM_Base", sizeof( tx->name ));
			tx->anim_min = PLATE_HUE_START; // topcolor start
			tx->anim_max = PLATE_HUE_END; // topcolor end
			// bottomcolor start always equal is (topcolor end + 1)
			tx->anim_total = SUIT_HUE_END;// bottomcolor end
		}
		else
		{
			Q_strncpy( tx->name, "DM_User", sizeof( tx->name )); // custom remapped
			Q_strncpy( val, ptexture->name + 7, 4 );
			tx->anim_min = bound( 0, Q_atoi( val ), 255 ); // topcolor start
			Q_strncpy( val, ptexture->name + 11, 4 );
			tx->anim_max = bound( 0, Q_atoi( val ), 255 ); // topcolor end
			// bottomcolor start always equal is (topcolor end + 1)
			Q_strncpy( val, ptexture->name + 15, 4 );
			tx->anim_total = bound( 0, Q_atoi( val ), 255 ); // bottomcolor end
		}

		tx->width = ptexture->width;
		tx->height = ptexture->height;

		// the pixels immediately follow the structures
		byte *pixels = (byte *)phdr + ptexture->index;
		memcpy( tx+1, pixels, size );

		ptexture->flags |= STUDIO_NF_COLORMAP;	// yes, this is colormap image
		flags |= TF_FORCE_COLOR;

		mod->numtextures++;	// done
	}

	Q_strncpy( mdlname, mod->name, sizeof( mdlname ));
	COM_FileBase( ptexture->name, name, sizeof( name ));
	COM_StripExtension( mdlname );

	if( FBitSet( ptexture->flags, STUDIO_NF_NOMIPS ))
		SetBits( flags, TF_NOMIPMAP );

	if( FBitSet( gp_host->features, ENGINE_IMPROVED_LINETRACE ) && FBitSet( ptexture->flags, STUDIO_NF_MASKED ))
		flags |= TF_KEEP_SOURCE; // Paranoia2 texture alpha-tracing

	// NOTE: colormaps must have the palette for properly work. Ignore them
	if( Mod_AllowMaterials( ) && !FBitSet( ptexture->flags, STUDIO_NF_COLORMAP ))
	{
		if( R_SearchForTextureReplacement( texname, sizeof( texname ), mdlname, "materials/%s/%s.tga", mdlname, name ))
		{
			int gl_texturenum = GL_LoadTexture( texname, NULL, 0, flags );
			R_TextureReplacementReport( mdlname, gl_texturenum, texname );
			if(( load_external = gl_texturenum != 0 ))
				ptexture->index = gl_texturenum;
		}
	}

	if( !load_external )
	{
		// NOTE: replace index with pointer to start of imagebuffer, ImageLib expected it
		gEngfuncs.Image_SetMDLPointer((byte *)phdr + ptexture->index);
		size_t size = sizeof( mstudiotexture_t ) + ptexture->width * ptexture->height + 768;

		// build the texname
		Q_snprintf( texname, sizeof( texname ), "#%s/%s.mdl", mdlname, name );
		ptexture->index = GL_LoadTexture( texname, (byte *)ptexture, size, flags );
	}

	if( !ptexture->index )
	{
		ptexture->index = tr.defaultTexture;
	}
	else if( tx )
	{
		// duplicate texnum for easy acess
		tx->gl_texturenum = ptexture->index;
	}
}

/*
=================
Mod_StudioLoadTextures
=================
*/
void Mod_StudioLoadTextures( model_t *mod, void *data )
{
	studiohdr_t	*phdr = (studiohdr_t *)data;

	if( !phdr )
		return;

	mstudiotexture_t *ptexture = (mstudiotexture_t *)(((byte *)phdr) + phdr->textureindex);
	if( phdr->textureindex > 0 )
	{
		for( int i = 0; i < phdr->numtextures; i++ )
			R_StudioLoadTexture( mod, phdr, &ptexture[i] );
	}
}

/*
=================
Mod_StudioUnloadTextures
=================
*/
void Mod_StudioUnloadTextures( void *data )
{
	studiohdr_t	*phdr = (studiohdr_t *)data;

	if( !phdr )
		return;

	mstudiotexture_t *ptexture = (mstudiotexture_t *)(((byte *)phdr) + phdr->textureindex);

	// release all textures
	for( int i = 0; i < phdr->numtextures; i++ )
	{
		if( ptexture[i].index == tr.defaultTexture )
			continue;
		if( ptexture[i].index > 0 && ptexture[i].index < MAX_TEXTURES )
		{
			if( r_studio_normalmaps[ptexture[i].index] )
				gEngfuncs.FS_FreeImage( r_studio_normalmaps[ptexture[i].index] );
			r_studio_normalmaps[ptexture[i].index] = NULL;
			r_studio_normalmaps_checked[ptexture[i].index] = false;
			for( int j = 0; j < STUDIO_MATERIAL_COUNT; j++ )
			{
				if( r_studio_materialmaps[j][ptexture[i].index] )
					gEngfuncs.FS_FreeImage( r_studio_materialmaps[j][ptexture[i].index] );
				r_studio_materialmaps[j][ptexture[i].index] = NULL;
				r_studio_materialmaps_checked[j][ptexture[i].index] = false;
			}
		}
		GL_FreeTexture( ptexture[i].index );
	}
}

static void pfnStudioDynamicLight( cl_entity_t *ent, alight_t *plight )
{
	R_EntityDynamicLight( ent, plight, FBitSet( RI.rvp.flags, RF_DRAW_WORLD ), g_studio.time, g_studio.lightspot, g_studio.lightvec, gl_light.value );
}

qboolean R_StudioFillAPI( engine_studio_api_t *api, r_studio_interface_t *pDefaultDraw )
{
	cl_righthand = gEngfuncs.pfnGetCvarPointer( "cl_righthand" );

	api->GetCurrentEntity        = pfnGetCurrentEntity;
	api->PlayerInfo              = pfnPlayerInfo;
	api->GetPlayerState          = R_StudioGetPlayerState;
	api->GetTimes                = pfnGetEngineTimes;
	api->GetViewInfo             = pfnGetViewInfo;
	api->GetModelCounters        = pfnGetModelCounters;
	api->StudioGetBoneTransform  = pfnStudioGetBoneTransform;
	api->StudioGetLightTransform = pfnStudioGetLightTransform;
	api->StudioGetRotationMatrix = pfnStudioGetRotationMatrix;
	api->StudioSetupModel        = R_StudioSetupModel;
	api->StudioCheckBBox         = R_StudioCheckBBox;
	api->StudioDynamicLight      = pfnStudioDynamicLight;
	api->StudioEntityLight       = R_StudioEntityLight;
	api->StudioSetupLighting     = R_StudioSetupLighting;
	api->StudioDrawPoints        = R_StudioDrawPoints;
	api->StudioDrawHulls         = R_StudioDrawHulls;
	api->StudioDrawAbsBBox       = R_StudioDrawAbsBBox;
	api->StudioDrawBones         = R_StudioDrawBones;
	api->StudioSetupSkin         = (void *)R_StudioSetupSkin;
	api->StudioSetRemapColors    = R_StudioSetRemapColors;
	api->SetupPlayerModel        = R_StudioSetupPlayerModel;
	api->StudioClientEvents      = R_StudioClientEvents;
	api->GetForceFaceFlags       = R_StudioGetForceFaceFlags;
	api->SetForceFaceFlags       = R_StudioSetForceFaceFlags;
	api->StudioSetHeader         = (void *)R_StudioSetHeader;
	api->SetRenderModel          = R_StudioSetRenderModel;
	api->SetupRenderer           = R_StudioSetupRenderer;
	api->RestoreRenderer         = R_StudioRestoreRenderer;
	api->SetChromeOrigin         = R_StudioSetChromeOrigin;
	api->GL_StudioDrawShadow     = GL_StudioDrawShadow;
	api->GL_SetRenderMode        = GL_StudioSetRenderMode;
	api->StudioSetRenderamt      = R_StudioSetRenderamt;
	api->StudioSetCullState      = R_StudioSetCullState;
	api->StudioRenderShadow      = R_StudioRenderShadow;

	pDefaultDraw->version         = STUDIO_INTERFACE_VERSION;
	pDefaultDraw->StudioDrawModel  = R_StudioDrawModel;
	pDefaultDraw->StudioDrawPlayer = R_StudioDrawPlayer;

	return true;
}

void R_StudioSetDrawInterface( r_studio_interface_t *pDraw )
{
	pStudioDraw = pDraw;
}
