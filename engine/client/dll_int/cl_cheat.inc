// Client-side ESP and aim assist, included at the end of cl_game.c.
// Uses only entities and traces available to the connected client.

#include "mod_local.h"
#include "triangleapi.h"
#include "input.h"
#include <math.h>
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static CVAR_DEFINE_AUTO( z0h1xx3d_esp, "1", 0, "boxes on enemies" );
static CVAR_DEFINE_AUTO( z0h1xx3d_aimbot, "0", 0, "aim assist" );
static CVAR_DEFINE_AUTO( z0h1xx3d_aim_fov, "15", 0, "aim cone, degrees" );
static CVAR_DEFINE_AUTO( z0h1xx3d_aim_smooth, "4", 0, "1 = snap" );
static CVAR_DEFINE_AUTO( z0h1xx3d_aim_always, "0", 0, "0 = aim only while firing" );

static CVAR_DEFINE_AUTO( z0h1xx3d_esp_lines, "1", 0, "" );
static CVAR_DEFINE_AUTO( z0h1xx3d_esp_names, "1", 0, "" );
static CVAR_DEFINE_AUTO( z0h1xx3d_esp_distance, "1", 0, "" );
static CVAR_DEFINE_AUTO( z0h1xx3d_esp_tags, "1", 0, "" );
static CVAR_DEFINE_AUTO( z0h1xx3d_esp_teammates, "0", 0, "" );
static CVAR_DEFINE_AUTO( z0h1xx3d_aim_bone, "0", 0, "" );
static CVAR_DEFINE_AUTO( z0h1xx3d_aim_prediction, "1", 0, "" );
static CVAR_DEFINE_AUTO( z0h1xx3d_aim_lead_ms, "80", 0, "" );
static CVAR_DEFINE_AUTO( z0h1xx3d_fov_circle, "1", 0, "" );
static CVAR_DEFINE_AUTO( z0h1xx3d_silent_aim, "0", 0, "" );
static CVAR_DEFINE_AUTO( z0h1xx3d_silent_fov, "30", 0, "" );
static CVAR_DEFINE_AUTO( z0h1xx3d_silent_bone, "0", 0, "" );
static CVAR_DEFINE_AUTO( z0h1xx3d_silent_rage, "0", 0, "silent aim rage mode" );
static CVAR_DEFINE_AUTO( z0h1xx3d_aim_visible, "1", 0, "require a clear line of sight" );
static CVAR_DEFINE_AUTO( z0h1xx3d_aim_target, "0", 0, "0 enemies, 1 teammates, 2 everyone" );
static CVAR_DEFINE_AUTO( z0h1xx3d_aim_headz, "22", 0, "head offset from player origin" );
static CVAR_DEFINE_AUTO( z0h1xx3d_bhop, "0", 0, "automatic jump while grounded" );
static CVAR_DEFINE_AUTO( z0h1xx3d_norecoil, "0", 0, "remove view punch" );

static void Cheat_Register( void )
{
	static qboolean done = false;
	if( done ) return;
	Cvar_RegisterVariable( &z0h1xx3d_esp );
	Cvar_RegisterVariable( &z0h1xx3d_aimbot );
	Cvar_RegisterVariable( &z0h1xx3d_aim_fov );
	Cvar_RegisterVariable( &z0h1xx3d_aim_smooth );
	Cvar_RegisterVariable( &z0h1xx3d_aim_always );
	Cvar_RegisterVariable( &z0h1xx3d_esp_lines );
	Cvar_RegisterVariable( &z0h1xx3d_esp_names );
	Cvar_RegisterVariable( &z0h1xx3d_esp_distance );
	Cvar_RegisterVariable( &z0h1xx3d_esp_tags );
	Cvar_RegisterVariable( &z0h1xx3d_esp_teammates );
	Cvar_RegisterVariable( &z0h1xx3d_aim_bone );
	Cvar_RegisterVariable( &z0h1xx3d_aim_prediction );
	Cvar_RegisterVariable( &z0h1xx3d_aim_lead_ms );
	Cvar_RegisterVariable( &z0h1xx3d_fov_circle );
	Cvar_RegisterVariable( &z0h1xx3d_silent_aim );
	Cvar_RegisterVariable( &z0h1xx3d_silent_fov );
	Cvar_RegisterVariable( &z0h1xx3d_silent_bone );
	Cvar_RegisterVariable( &z0h1xx3d_silent_rage );
	Cvar_RegisterVariable( &z0h1xx3d_aim_visible );
	Cvar_RegisterVariable( &z0h1xx3d_aim_target );
	Cvar_RegisterVariable( &z0h1xx3d_aim_headz );
	Cvar_RegisterVariable( &z0h1xx3d_bhop );
	Cvar_RegisterVariable( &z0h1xx3d_norecoil );
	done = true;
}

// team from player model name: 1 = CT, 2 = T, 0 = unknown
static int Cheat_Team( int index )
{
	const char *m;
	if( index <= 0 || index > cl.maxclients ) return 0;
	m = cl.players[index - 1].model;
	if( !m || !m[0] ) return 0;
	if( !Q_stricmp( m, "urban" ) || !Q_stricmp( m, "gsg9" ) || !Q_stricmp( m, "sas" )
		|| !Q_stricmp( m, "gign" ) || !Q_stricmp( m, "vip" )) return 1;
	if( !Q_stricmp( m, "terror" ) || !Q_stricmp( m, "leet" )
		|| !Q_stricmp( m, "arctic" ) || !Q_stricmp( m, "guerilla" )) return 2;
	return 0;
}

static cl_entity_t *Cheat_Player( int i, qboolean teammates )
{
	int self = cl.playernum + 1;
	cl_entity_t *me = CL_GetEntityByIndex( self );
	cl_entity_t *e = CL_GetEntityByIndex( i );
	if( !me || !e || i == self || !e->player ) return NULL;
	if( e->curstate.messagenum < me->curstate.messagenum ) return NULL;
	if( e->curstate.effects & EF_NODRAW ) return NULL;
	if( e->curstate.solid == SOLID_NOT ) return NULL;
	if( !teammates && Cheat_Team( i ) && Cheat_Team( i ) == Cheat_Team( self )) return NULL;
	return e;
}

static qboolean Cheat_Visible( vec3_t from, vec3_t to )
{
	pmtrace_t tr = CL_TraceLine( from, to, PM_WORLD_ONLY );
	return tr.fraction >= 1.0f;
}

static qboolean Cheat_Eye( vec3_t eye )
{
	cl_entity_t *me = CL_GetEntityByIndex( cl.playernum + 1 );
	if( !me ) return false;
	VectorCopy( me->origin, eye );
	eye[2] += me->curstate.usehull ? 12.0f : 17.0f; // eye height
	return true;
}

static qboolean Cheat_Screen( vec3_t world, int *x, int *y )
{
	vec3_t s;
	if( ref.dllFuncs.WorldToScreen( world, s )) return false; // behind us
	*x = (int)(( 1.0f + s[0] ) * clgame.scrInfo.iWidth * 0.5f );
	*y = (int)(( 1.0f - s[1] ) * clgame.scrInfo.iHeight * 0.5f );
	return true;
}

static float Cheat_Wrap( float a )
{
	while( a > 180.0f ) a -= 360.0f;
	while( a < -180.0f ) a += 360.0f;
	return a;
}

// bone: 0 head, 1 body
static void Cheat_AimPoint( int i, cl_entity_t *e, int bone, vec3_t out )
{
	// Remote clients cannot access server edicts or server-side studio bones.
	// Use the same hull-relative fallback as the original CS16 client module.
	float offset;
	(void)i;
	if( bone == 1 ) offset = e->curstate.usehull ? 4.0f : 8.0f;
	else if( bone == 2 ) offset = 0.0f;
	else offset = z0h1xx3d_aim_headz.value - ( e->curstate.usehull ? 9.0f : 0.0f );
	VectorCopy( e->origin, out );
	out[2] += offset;
}

// Pick the smallest angular error inside FOV. Returns pitch/yaw deltas from cl.viewangles.
// Bone values: 0 head, 1 chest, 2 stomach. Target mode: 0 enemies, 1 teammates, 2 all.
static qboolean Cheat_Target( float fov, int bone, float *dp, float *dy )
{
	vec3_t eye, point, direction;
	float best, localTeam;
	qboolean found = false;
	int self = cl.playernum + 1;
	int targetMode = (int)z0h1xx3d_aim_target.value;

	if( !dp || !dy || fov <= 0.0f || !Cheat_Eye( eye )) return false;
	if( targetMode < 0 || targetMode > 2 ) targetMode = 0;
	localTeam = (float)Cheat_Team( self );
	if( targetMode != 2 && localTeam == 0.0f ) return false;
	best = fov * fov;

	for( int i = 1; i <= cl.maxclients; i++ )
	{
		cl_entity_t *e = Cheat_Player( i, true );
		float team, pitch, yaw, score;
		if( !e ) continue;
		team = (float)Cheat_Team( i );
		if( targetMode != 2 )
		{
			if( team == 0.0f || localTeam == 0.0f ) continue;
			if( targetMode == 0 && team == localTeam ) continue;
			if( targetMode == 1 && team != localTeam ) continue;
		}

		Cheat_AimPoint( i, e, bone, point );
		if( z0h1xx3d_aim_prediction.value )
		{
			float lead = bound( 0.0f, z0h1xx3d_aim_lead_ms.value, 250.0f ) * 0.001f;
			point[0] += e->curstate.velocity[0] * lead;
			point[1] += e->curstate.velocity[1] * lead;
			point[2] += e->curstate.velocity[2] * lead;
		}
		if( z0h1xx3d_aim_visible.value && !Cheat_Visible( eye, point )) continue;

		VectorSubtract( point, eye, direction );
		if( VectorLength( direction ) < 1.0f ) continue;
		pitch = Cheat_Wrap( -atan2f( direction[2], sqrtf( direction[0] * direction[0] + direction[1] * direction[1] )) * 180.0f / (float)M_PI - cl.viewangles[PITCH] );
		yaw = Cheat_Wrap( atan2f( direction[1], direction[0] ) * 180.0f / (float)M_PI - cl.viewangles[YAW] );
		score = pitch * pitch + yaw * yaw;
		if( score > best ) continue;
		best = score;
		*dp = pitch;
		*dy = yaw;
		found = true;
	}
	return found;
}

static void Cheat_Text( int cx, int y, const char *text, int r, int g, int b )
{
	// text is drawn in real pixels, boxes in HUD units
	float sx = refState.width / (float)clgame.scrInfo.iWidth;
	float sy = refState.height / (float)clgame.scrInfo.iHeight;
	int w = 0, h = 0;
	rgba_t color = { r, g, b, 255 };
	Con_DrawStringLen( text, &w, &h );
	Con_DrawString( (int)( cx * sx ) - w / 2, (int)( y * sy ), text, color );
}

// HUD units -> real pixels
#define SX( v ) (( v ) * refState.width / (float)clgame.scrInfo.iWidth )
#define SY( v ) (( v ) * refState.height / (float)clgame.scrInfo.iHeight )

// solid line in real pixels
static void Cheat_Line( float x0, float y0, float x1, float y1, float width, int r, int g, int b, int a )
{
	float dx = x1 - x0, dy = y1 - y0, len = sqrt( dx * dx + dy * dy );
	if( len < 0.5f ) return;
	float nx = -dy / len * width * 0.5f, ny = dx / len * width * 0.5f;

	ref.dllFuncs.GL_SetRenderMode( kRenderTransTexture );
	ref.dllFuncs.GL_Bind( XASH_TEXTURE0, R_GetBuiltinTexture( REF_WHITE_TEXTURE ));
	ref.dllFuncs.Begin( TRI_QUADS );
	ref.dllFuncs.Color4ub( r, g, b, a );
	ref.dllFuncs.Vertex3f( x0 + nx, y0 + ny, 0 );
	ref.dllFuncs.Vertex3f( x1 + nx, y1 + ny, 0 );
	ref.dllFuncs.Vertex3f( x1 - nx, y1 - ny, 0 );
	ref.dllFuncs.Vertex3f( x0 - nx, y0 - ny, 0 );
	ref.dllFuncs.End();
	ref.dllFuncs.GL_SetRenderMode( kRenderNormal );
}

static void Cheat_Box( float x, float y, float w, float h, float t, int r, int g, int b )
{
	Cheat_Line( x, y, x + w, y, t, r, g, b, 255 );
	Cheat_Line( x, y + h, x + w, y + h, t, r, g, b, 255 );
	Cheat_Line( x, y, x, y + h, t, r, g, b, 255 );
	Cheat_Line( x + w, y, x + w, y + h, t, r, g, b, 255 );
}

static void Cheat_Circle( float fov, int bone, qboolean silent )
{
	float dp, dy;
	float half = ( cl.local.scr_fov > 1.0f ? cl.local.scr_fov : 90.0f ) * 0.5f;
	float cx = refState.width * 0.5f, cy = refState.height * 0.5f;
	float radius = fov >= 89.0f ? cy : tan( fov * M_PI / 180.0f ) / tan( half * M_PI / 180.0f ) * cx;
	radius = bound( 4.0f, radius, cy - 4.0f ); // wide cones stay visible
	qboolean hit = Cheat_Target( fov, bone, &dp, &dy );
	int r = hit ? 255 : ( silent ? 255 : 0 );
	int g = hit ? 40 : ( silent ? 210 : 255 );

	for( int i = 0; i < 96; i++ )
	{
		float a0 = i * ( M_PI * 2.0 / 96.0 ), a1 = ( i + 1 ) * ( M_PI * 2.0 / 96.0 );
		Cheat_Line( cx + cos( a0 ) * radius, cy + sin( a0 ) * radius,
			cx + cos( a1 ) * radius, cy + sin( a1 ) * radius, 2.0f, r, g, 40, 230 );
	}
}

// ---------------- menu ----------------

static struct
{
	qboolean open, down, click;
	int finger, tab;
	float x, y, scale, ox, oy;
} menu = { .finger = -1, .scale = 1.0f };

static void Menu_Fill( float x, float y, float w, float h, int r, int g, int b, int a )
{
	float s = menu.scale;
	float py = menu.oy + ( y + h * 0.5f ) * s;
	Cheat_Line( menu.ox + x * s, py, menu.ox + ( x + w ) * s, py, h * s, r, g, b, a );
}

static void Menu_Text( float x, float y, const char *text )
{
	rgba_t ink = { 42, 41, 37, 255 };
	int w = 0, h = 0;
	Con_DrawStringLen( text, &w, &h );
	// y is the middle of the row
	Con_DrawString( menu.ox + x * menu.scale, menu.oy + y * menu.scale - h / 2, text, ink );
}

static qboolean Menu_Inside( float x, float y, float w, float h )
{
	float mx = ( menu.x - menu.ox ) / menu.scale, my = ( menu.y - menu.oy ) / menu.scale;
	return mx >= x && mx <= x + w && my >= y && my <= y + h;
}

static void Menu_Check( float x, float y, const char *label, convar_t *var )
{
	if( menu.click && Menu_Inside( x, y, 370, 40 ))
		Cvar_SetValue( var->name, var->value ? 0.0f : 1.0f );
	Menu_Fill( x, y + 8, 24, 24, 45, 45, 45, 255 );
	if( var->value ) Menu_Fill( x + 4, y + 12, 16, 16, 0, 200, 0, 255 );
	Menu_Text( x + 34, y + 20, label );
}

static void Menu_Slider( float x, float y, const char *label, convar_t *var, float lo, float hi )
{
	if( menu.down && Menu_Inside( x - 10, y + 18, 340, 30 ))
	{
		float mx = ( menu.x - menu.ox ) / menu.scale;
		float frac = bound( 0.0f, ( mx - x ) / 320.0f, 1.0f );
		Cvar_SetValue( var->name, (int)( lo + ( hi - lo ) * frac + 0.5f ));
	}
	Menu_Text( x, y + 10, va( "%s {%.0f}", label, var->value ));
	Menu_Fill( x, y + 28, 320, 12, 45, 45, 45, 255 );
	Menu_Fill( x, y + 28, 320 * bound( 0.0f, ( var->value - lo ) / ( hi - lo ), 1.0f ), 12, 0, 150, 220, 255 );
}

static void Menu_Combo( float x, float y, const char *label, convar_t *var )
{
	if( menu.click && Menu_Inside( x, y + 18, 320, 30 ))
		Cvar_SetValue( var->name, var->value >= 1.0f ? 0.0f : 1.0f );
	Menu_Text( x, y + 8, label );
	Menu_Fill( x, y + 20, 320, 28, 50, 50, 50, 255 );
	Menu_Text( x + 10, y + 34, var->value ? "Body" : "Head" );
	Menu_Text( x + 300, y + 34, "v" );
}

static void Menu_TargetMode( float x, float y )
{
	static const char *names[] = { "Enemies", "Teammates", "Everyone / FFA" };
	int mode = (int)z0h1xx3d_aim_target.value;
	if( mode < 0 || mode > 2 ) mode = 0;
	if( menu.click && Menu_Inside( x, y + 18, 320, 30 ))
		mode = ( mode + 1 ) % 3;
	if( menu.click && Menu_Inside( x, y + 18, 320, 30 ))
		Cvar_SetValue( z0h1xx3d_aim_target.name, (float)mode );
	Menu_Text( x, y + 8, "Target mode" );
	Menu_Fill( x, y + 20, 320, 28, 50, 50, 50, 255 );
	Menu_Text( x + 10, y + 34, names[mode] );
	Menu_Text( x + 300, y + 34, "v" );
}

static void Menu_Switch( float x, float y, const char *label, convar_t *var )
{
	if( menu.click && Menu_Inside( x, y, 510, 34 ))
		Cvar_SetValue( var->name, var->value ? 0.0f : 1.0f );
	Menu_Text( x, y + 17, label );
	Menu_Fill( x + 455, y + 5, 48, 24, var->value ? 35 : 190, var->value ? 125 : 190, var->value ? 225 : 190, 255 );
	Menu_Fill( x + ( var->value ? 481 : 457 ), y + 7, 20, 20, 250, 250, 250, 255 );
}

static void Menu_Slider( float x, float y, const char *label, convar_t *var, float lo, float hi )
{
	float frac = bound( 0.0f, ( var->value - lo ) / ( hi - lo ), 1.0f );
	if( menu.down && Menu_Inside( x - 4, y + 28, 500, 28 ))
	{
		float mx = ( menu.x - menu.ox ) / menu.scale;
		frac = bound( 0.0f, ( mx - x ) / 480.0f, 1.0f );
		Cvar_SetValue( var->name, (int)( lo + ( hi - lo ) * frac + 0.5f ));
	}
	Menu_Text( x, y + 9, va( "%s: %.0f", label, var->value ));
	Menu_Fill( x, y + 28, 480, 5, 205, 201, 190, 255 );
	Menu_Fill( x, y + 28, 480 * frac, 5, 35, 125, 225, 255 );
	Menu_Fill( x + 480 * frac - 6, y + 22, 12, 17, 255, 255, 255, 255 );
}

static void Menu_Combo( float x, float y, const char *label, convar_t *var )
{
	static const char *names[] = { "Head", "Chest", "Stomach" };
	int value = bound( 0, (int)var->value, 2 );
	if( menu.click && Menu_Inside( x + 300, y, 180, 34 ))
	{
		value = ( value + 1 ) % 3;
		Cvar_SetValue( var->name, (float)value );
	}
	Menu_Text( x, y + 17, label );
	Menu_Fill( x + 300, y, 180, 34, 255, 253, 244, 255 );
	Menu_Text( x + 312, y + 17, names[value] );
	Menu_Text( x + 460, y + 17, "v" );
}

static void Menu_TargetMode( float x, float y )
{
	static const char *names[] = { "Enemies", "Teammates", "Everyone / FFA" };
	int mode = bound( 0, (int)z0h1xx3d_aim_target.value, 2 );
	if( menu.click && Menu_Inside( x + 300, y, 180, 34 ))
	{
		mode = ( mode + 1 ) % 3;
		Cvar_SetValue( z0h1xx3d_aim_target.name, (float)mode );
	}
	Menu_Text( x, y + 17, "Target Mode" );
	Menu_Fill( x + 300, y, 180, 34, 255, 253, 244, 255 );
	Menu_Text( x + 312, y + 17, names[mode] );
	Menu_Text( x + 460, y + 17, "v" );
}

static void Cheat_Menu( void )
{
	static const char *tabs[] = { "AIMBOT", "SILENT", "ESP", "MISC" };
	float W = refState.width, H = refState.height;
	menu.scale = Q_min( W / 900.0f, H / 560.0f ) * 0.92f;
	menu.ox = ( W - 900 * menu.scale ) * 0.5f;
	menu.oy = ( H - 560 * menu.scale ) * 0.5f;
	if( !menu.open )
	{
		float bx = W * 0.2f, by = 6, bw = 90, bh = 40;
		Cheat_Line( bx, by + bh / 2, bx + bw, by + bh / 2, bh, 35, 125, 225, 220 );
		{
			rgba_t white = { 255, 255, 255, 255 };
			Con_DrawString( bx + 20, by + 12, "MENU", white );
		}
		return;
	}
	/* Cream macOS-like panel, title bar, four tabs and two inset columns. */
	Menu_Fill( 0, 0, 900, 560, 248, 245, 232, 255 );
	Menu_Fill( 0, 0, 900, 58, 255, 253, 246, 255 );
	Menu_Fill( 0, 57, 900, 1, 218, 213, 199, 255 );
	Menu_Fill( 20, 20, 14, 14, 232, 92, 82, 255 );
	Menu_Fill( 44, 20, 14, 14, 245, 184, 66, 255 );
	Menu_Fill( 68, 20, 14, 14, 70, 185, 105, 255 );
	Menu_Text( 112, 27, "z0h1xx3D" );
	for( int i = 0; i < 4; i++ )
	{
		float tx = i * 225.0f;
		if( menu.click && Menu_Inside( tx, 58, 225, 42 )) { menu.tab = i; menu.click = false; }
		Menu_Fill( tx, 58, 225, 42, 246, 241, 225, 255 );
		Menu_Text( tx + 82, 79, tabs[i] );
		if( menu.tab == i ) Menu_Fill( tx, 98, 225, 3, 35, 125, 225, 255 );
	}
	Menu_Fill( 20, 120, 420, 420, 255, 252, 239, 255 );
	Menu_Fill( 460, 120, 420, 420, 255, 252, 239, 255 );
	if( menu.tab == 0 )
	{
		Menu_Text( 40, 145, "Aimbot Configuration" );
		Menu_Text( 480, 145, "Targeting & Settings" );
		Menu_Switch( 40, 168, "Enable Aimbot", &z0h1xx3d_aimbot );
		Menu_Switch( 40, 218, "Aim Without Firing", &z0h1xx3d_aim_always );
		Menu_Switch( 40, 268, "Predict Target", &z0h1xx3d_aim_prediction );
		Menu_Switch( 40, 318, "Visible Targets Only", &z0h1xx3d_aim_visible );
		Menu_Switch( 40, 368, "Show FOV Circles", &z0h1xx3d_fov_circle );
		Menu_Combo( 500, 168, "Aim At", &z0h1xx3d_aim_bone );
		Menu_Slider( 500, 218, "FOV", &z0h1xx3d_aim_fov, 1, 90 );
		Menu_Slider( 500, 278, "Smooth", &z0h1xx3d_aim_smooth, 1, 20 );
		Menu_Slider( 500, 338, "Predict (ms)", &z0h1xx3d_aim_lead_ms, 0, 250 );
		Menu_TargetMode( 500, 408 );
	}
	else if( menu.tab == 1 )
	{
		Menu_Text( 40, 145, "Silent Aim Configuration" );
		Menu_Text( 480, 145, "Targeting & Settings" );
		Menu_Switch( 40, 168, "Enable Silent Aim", &z0h1xx3d_silent_aim );
		Menu_Switch( 40, 218, "Visible Targets Only", &z0h1xx3d_aim_visible );
		Menu_Switch( 40, 268, "Predict Target", &z0h1xx3d_aim_prediction );
		Menu_Switch( 40, 318, "Rage Mode", &z0h1xx3d_silent_rage );
		Menu_Switch( 40, 368, "Show FOV Circles", &z0h1xx3d_fov_circle );
		Menu_Combo( 500, 168, "Aim At", &z0h1xx3d_silent_bone );
		Menu_Slider( 500, 218, "Silent FOV", &z0h1xx3d_silent_fov, 1, 90 );
		Menu_Slider( 500, 278, "Predict (ms)", &z0h1xx3d_aim_lead_ms, 0, 250 );
	}
	else if( menu.tab == 2 )
	{
		Menu_Text( 40, 145, "ESP Configuration" );
		Menu_Text( 480, 145, "Display Options" );
		Menu_Switch( 40, 168, "Enable ESP", &z0h1xx3d_esp );
		Menu_Switch( 40, 218, "ESP Lines", &z0h1xx3d_esp_lines );
		Menu_Switch( 40, 268, "ESP Names", &z0h1xx3d_esp_names );
		Menu_Switch( 40, 318, "ESP Distance", &z0h1xx3d_esp_distance );
		Menu_Switch( 500, 168, "Weapon / C4 / VIP", &z0h1xx3d_esp_tags );
		Menu_Switch( 500, 218, "Show Teammates", &z0h1xx3d_esp_teammates );
	}
	else
	{
		Menu_Text( 40, 145, "Miscellaneous" );
		Menu_Text( 480, 145, "Movement & View" );
		Menu_Switch( 40, 168, "Bunny Hop", &z0h1xx3d_bhop );
		Menu_Switch( 40, 218, "No Recoil", &z0h1xx3d_norecoil );
	}
}

// called from IN_TouchEvent; returns true when the menu used the touch
qboolean Cheat_Touch( touchEventType type, int finger, float x, float y )
{
	if( cls.key_dest != key_game || cls.state != ca_active )
	{
		menu.down = false;
		menu.finger = -1;
		return false;
	}

	float px = x * refState.width, py = y * refState.height;

	if( type == event_down )
	{
		float bx = refState.width * 0.2f;
		qboolean button = !menu.open && px >= bx && px <= bx + 90 && py <= 50;
		if( !menu.open && !button ) return false;
		if( menu.finger != -1 ) return true;
		menu.finger = finger;
		menu.x = px;
		menu.y = py;
		if( button ) menu.open = true;
		else menu.down = menu.click = true;
		return true;
	}

	if( finger != menu.finger ) return false; // let held sticks release
	menu.x = px;
	menu.y = py;
	if( type == event_up )
	{
		menu.down = false;
		menu.finger = -1;
	}
	return true;
}

static void Cheat_DrawWorld( void )
{
	vec3_t eye, top, bot, head;
	int tx, ty, bx, by;

	Cheat_Register();
	if( !Cheat_Eye( eye )) return;

	if( z0h1xx3d_fov_circle.value )
	{
		if( z0h1xx3d_aimbot.value )
			Cheat_Circle( z0h1xx3d_aim_fov.value, (int)z0h1xx3d_aim_bone.value, false );
		if( z0h1xx3d_silent_aim.value )
			Cheat_Circle( z0h1xx3d_silent_fov.value, (int)z0h1xx3d_silent_bone.value, true );
	}
	if( !z0h1xx3d_esp.value ) return;

	for( int i = 1; i <= cl.maxclients; i++ )
	{
		cl_entity_t *e = Cheat_Player( i, z0h1xx3d_esp_teammates.value != 0.0f );
		if( !e ) continue;

		float half = e->curstate.usehull ? 18.0f : 36.0f; // ducking
		VectorCopy( e->origin, top );
		VectorCopy( e->origin, bot );
		top[2] += half;
		bot[2] -= half;
		if( !Cheat_Screen( top, &tx, &ty ) || !Cheat_Screen( bot, &bx, &by )) continue;

		int h = by - ty, w = h / 2, x = tx - w / 2;
		if( h < 4 ) continue;

		// CT blue, T red, visible enemy green
		int team = Cheat_Team( i );
		int r = 255, g = 220, b = 60;
		if( team == 1 ) { r = 60; g = 140; b = 255; }
		if( team == 2 ) { r = 255; g = 60; b = 60; }
		Cheat_AimPoint( i, e, 0, head );
		if(( !team || team != Cheat_Team( cl.playernum + 1 ))
			&& ( Cheat_Visible( eye, head ) || Cheat_Visible( eye, e->origin )))
		{ r = 40; g = 255; b = 90; }

		Cheat_Box( SX( x ), SY( ty ), SX( w ), SY( h ), 4.0f, 0, 0, 0 ); // outline
		Cheat_Box( SX( x ), SY( ty ), SX( w ), SY( h ), 2.0f, r, g, b );

		if( z0h1xx3d_esp_lines.value )
			Cheat_Line( refState.width * 0.5f, refState.height, SX( tx ), SY( by ), 2.0f, r, g, b, 220 );

		if( z0h1xx3d_esp_names.value )
			Cheat_Text( tx, ty - 14, cl.players[i - 1].name, 255, 255, 255 );

		int below = by + 2;
		if( z0h1xx3d_esp_distance.value )
		{
			vec3_t d;
			VectorSubtract( e->origin, eye, d );
			Cheat_Text( tx, below, va( "%dm", (int)( VectorLength( d ) * 0.0254f )), 210, 230, 255 );
			below += 12;
		}
		if( z0h1xx3d_esp_tags.value )
		{
			model_t *wm = CL_ModelHandle( e->curstate.weaponmodel );
			if( wm )
			{
				char gun[64];
				COM_FileBase( wm->name, gun, sizeof( gun ));
				Cheat_Text( tx, below, !Q_strncmp( gun, "p_", 2 ) ? gun + 2 : gun, 255, 255, 255 );
				below += 12;
			}
			if( !Q_stricmp( cl.players[i - 1].model, "vip" ))
				Cheat_Text( tx, below, "VIP", 255, 230, 60 );
			else if( team == 2 && e->curstate.body == 1 ) // bomb backpack
				Cheat_Text( tx, below, "C4", 255, 160, 30 );
		}
	}
}

static void Cheat_DrawESP( void )
{
	Cheat_Register();
	if( cls.state != ca_active ) return;
	Cheat_DrawWorld();
	Cheat_Menu();
	menu.click = false;
}

void Cheat_Aim( usercmd_t *cmd )
{
	float dp = 0.0f, dy = 0.0f;
	qboolean firing;
	qboolean silent;
	qboolean rage;

	if( !cmd ) return;
	Cheat_Register();
	if( cls.state != ca_active ) return;

	firing = ( cmd->buttons & IN_ATTACK ) != 0;
	rage = z0h1xx3d_silent_rage.value != 0.0f;
	silent = z0h1xx3d_silent_aim.value != 0.0f;

	// Bunny-hop: hold jump only while the local player is grounded.
	if( z0h1xx3d_bhop.value )
	{
		if( cl.local.onground != -1 ) cmd->buttons |= IN_JUMP;
		else cmd->buttons &= ~IN_JUMP;
	}

	// Silent aim modifies only the outgoing command; camera view remains unchanged.
	if( silent && ( firing || rage ) && Cheat_Target(
		 z0h1xx3d_silent_fov.value, (int)z0h1xx3d_silent_bone.value, &dp, &dy ))
	{
		float targetYaw = Cheat_Wrap( cl.viewangles[YAW] + dy );
		float moveDelta = Cheat_Wrap( targetYaw - cmd->viewangles[YAW] ) * (float)M_PI / 180.0f;
		float forward = cmd->forwardmove;
		float side = cmd->sidemove;
		float targetPitch = cl.viewangles[PITCH] + dp;
		cmd->viewangles[PITCH] = bound( -89.0f, targetPitch, 89.0f );
		cmd->viewangles[YAW] = targetYaw;
		cmd->viewangles[2] = 0.0f;
		cmd->forwardmove = forward * cosf( moveDelta ) - side * sinf( moveDelta );
		cmd->sidemove = forward * sinf( moveDelta ) + side * cosf( moveDelta );
		return;
	}

	if( !z0h1xx3d_aimbot.value || ( !z0h1xx3d_aim_always.value && !firing )) return;
	if( !Cheat_Target( z0h1xx3d_aim_fov.value, (int)z0h1xx3d_aim_bone.value, &dp, &dy )) return;

	{
		float smooth = z0h1xx3d_aim_smooth.value;
		if( smooth < 1.0f ) smooth = 1.0f;
		cl.viewangles[PITCH] = bound( -89.0f, cl.viewangles[PITCH] + dp / smooth, 89.0f );
		cl.viewangles[YAW] = Cheat_Wrap( cl.viewangles[YAW] + dy / smooth );
		cmd->viewangles[PITCH] = cl.viewangles[PITCH];
		cmd->viewangles[YAW] = cl.viewangles[YAW];
		cmd->viewangles[2] = 0.0f;
	}
}
