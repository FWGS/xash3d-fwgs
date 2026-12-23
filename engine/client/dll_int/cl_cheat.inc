// ESP + aim assist, included at the end of cl_game.c
// Active only while this device is hosting the server.

#include "server.h"    // bot bones and velocity: we are the host
#include "mod_local.h"

static CVAR_DEFINE_AUTO( bot_esp, "1", 0, "boxes on enemies" );
static CVAR_DEFINE_AUTO( bot_aim, "0", 0, "aim assist" );
static CVAR_DEFINE_AUTO( bot_aim_fov, "15", 0, "aim cone, degrees" );
static CVAR_DEFINE_AUTO( bot_aim_smooth, "4", 0, "1 = snap" );
static CVAR_DEFINE_AUTO( bot_aim_always, "0", 0, "0 = aim only while firing" );

static CVAR_DEFINE_AUTO( bot_esp_line, "1", 0, "" );
static CVAR_DEFINE_AUTO( bot_esp_name, "1", 0, "" );
static CVAR_DEFINE_AUTO( bot_esp_dist, "1", 0, "" );
static CVAR_DEFINE_AUTO( bot_esp_tags, "1", 0, "" );
static CVAR_DEFINE_AUTO( bot_esp_team, "0", 0, "" );
static CVAR_DEFINE_AUTO( bot_aim_bone, "0", 0, "" );
static CVAR_DEFINE_AUTO( bot_aim_predict, "1", 0, "" );
static CVAR_DEFINE_AUTO( bot_aim_lead, "80", 0, "" );
static CVAR_DEFINE_AUTO( bot_aim_circle, "1", 0, "" );
static CVAR_DEFINE_AUTO( bot_silent, "0", 0, "" );
static CVAR_DEFINE_AUTO( bot_silent_fov, "30", 0, "" );
static CVAR_DEFINE_AUTO( bot_silent_bone, "0", 0, "" );

static void Cheat_Register( void )
{
	static qboolean done = false;
	if( done ) return;
	Cvar_RegisterVariable( &bot_esp );
	Cvar_RegisterVariable( &bot_aim );
	Cvar_RegisterVariable( &bot_aim_fov );
	Cvar_RegisterVariable( &bot_aim_smooth );
	Cvar_RegisterVariable( &bot_aim_always );
	Cvar_RegisterVariable( &bot_esp_line );
	Cvar_RegisterVariable( &bot_esp_name );
	Cvar_RegisterVariable( &bot_esp_dist );
	Cvar_RegisterVariable( &bot_esp_tags );
	Cvar_RegisterVariable( &bot_esp_team );
	Cvar_RegisterVariable( &bot_aim_bone );
	Cvar_RegisterVariable( &bot_aim_predict );
	Cvar_RegisterVariable( &bot_aim_lead );
	Cvar_RegisterVariable( &bot_aim_circle );
	Cvar_RegisterVariable( &bot_silent );
	Cvar_RegisterVariable( &bot_silent_fov );
	Cvar_RegisterVariable( &bot_silent_bone );
	done = true;
}

// team from player model name: 1 = CT, 2 = T, 0 = unknown
static int Cheat_Team( int index )
{
	const char *m = cl.players[index - 1].model;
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
	if( e->curstate.messagenum != me->curstate.messagenum ) return NULL; // stale
	if( e->curstate.effects & EF_NODRAW ) return NULL;
	if( e->curstate.solid == SOLID_NOT ) return NULL; // dead or spectating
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
	const char *want = bone ? "Bip01 Spine1" : "Bip01 Head";
	edict_t *ed = SV_EdictNum( i );

	VectorCopy( e->origin, out );
	out[2] += bone ? ( e->curstate.usehull ? 4.0f : 8.0f ) : ( e->curstate.usehull ? 13.0f : 22.0f );

	if( !ed || ed->free ) return;
	model_t *mod = SV_ModelHandle( ed->v.modelindex );
	if( !mod || mod->type != mod_studio ) return;
	studiohdr_t *hdr = (studiohdr_t *)Mod_StudioExtradata( mod );
	if( !hdr ) return;
	mstudiobone_t *bones = (mstudiobone_t *)((byte *)hdr + hdr->boneindex );

	for( int b = 0; b < hdr->numbones; b++ )
	{
		if( Q_stricmp( bones[b].name, want )) continue;
		vec3_t pos;
		Mod_GetBonePosition( ed, b, pos, NULL );
		// follow the client's smoothed position
		for( int k = 0; k < 3; k++ ) out[k] = e->origin[k] + ( pos[k] - ed->v.origin[k] );
		if( !bone ) out[2] += 3.0f; // head bone sits at the base of the skull
		return;
	}
}

// closest visible enemy inside the cone; returns the angle change needed
static qboolean Cheat_Target( float fov, int bone, float *dpitch, float *dyaw )
{
	vec3_t eye, aim;
	float best = fov;
	qboolean found = false;

	if( !Cheat_Eye( eye )) return false;

	for( int i = 1; i <= cl.maxclients; i++ )
	{
		cl_entity_t *e = Cheat_Player( i, false );
		if( !e ) continue;

		Cheat_AimPoint( i, e, bone, aim );
		if( bot_aim_predict.value )
		{
			edict_t *ed = SV_EdictNum( i );
			float t = bound( 0.0f, bot_aim_lead.value, 250.0f ) * 0.001f;
			if( ed && !ed->free )
				for( int k = 0; k < 3; k++ ) aim[k] += ed->v.velocity[k] * t;
		}
		if( !Cheat_Visible( eye, aim )) continue;

		float dx = aim[0] - eye[0], dy = aim[1] - eye[1], dz = aim[2] - eye[2];
		float p = Cheat_Wrap( -atan2( dz, sqrt( dx * dx + dy * dy )) * 180.0f / M_PI - cl.viewangles[0] );
		float y = Cheat_Wrap( atan2( dy, dx ) * 180.0f / M_PI - cl.viewangles[1] );
		float dist = sqrt( p * p + y * y );

		if( dist < best ) { best = dist; *dpitch = p; *dyaw = y; found = true; }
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

static void Cheat_Rect( int x, int y, int w, int h, int r, int g, int b )
{
	CL_FillRGBABlend( x - 1, y - 1, w + 2, h + 2, 0, 0, 0, 180 ); // shadow
	CL_FillRGBABlend( x, y, w, h, r, g, b, 255 );
}

static void Cheat_Line( int x0, int y0, int x1, int y1, int r, int g, int b )
{
	int steps = Q_max( abs( x1 - x0 ), abs( y1 - y0 )) / 2;
	steps = bound( 1, steps, 600 );
	for( int i = 0; i <= steps; i++ )
		CL_FillRGBABlend( x0 + ( x1 - x0 ) * i / steps, y0 + ( y1 - y0 ) * i / steps, 2, 2, r, g, b, 200 );
}

static void Cheat_Circle( float fov, int bone )
{
	float dp, dy;
	float half = ( cl.local.scr_fov > 1.0f ? cl.local.scr_fov : 90.0f ) * 0.5f;
	if( fov <= 0.0f || fov >= 89.0f ) return;
	float radius = tan( fov * M_PI / 180.0f ) / tan( half * M_PI / 180.0f ) * clgame.scrInfo.iWidth * 0.5f;
	qboolean hit = Cheat_Target( fov, bone, &dp, &dy );
	int r = hit ? 255 : 0, g = hit ? 40 : 255;

	for( int i = 0; i < 180; i++ )
	{
		float a = i * ( M_PI * 2.0 / 180.0 );
		CL_FillRGBABlend( clgame.scrInfo.iWidth / 2 + cos( a ) * radius,
			clgame.scrInfo.iHeight / 2 + sin( a ) * radius, 2, 2, r, g, 40, 220 );
	}
}

static void Cheat_DrawESP( void )
{
	vec3_t eye, top, bot, head;
	int tx, ty, bx, by;

	Cheat_Register();
	if( !SV_Active() || !Cheat_Eye( eye )) return;

	if( bot_aim_circle.value )
	{
		if( bot_aim.value ) Cheat_Circle( bot_aim_fov.value, (int)bot_aim_bone.value );
		if( bot_silent.value ) Cheat_Circle( bot_silent_fov.value, (int)bot_silent_bone.value );
	}
	if( !bot_esp.value ) return;

	for( int i = 1; i <= cl.maxclients; i++ )
	{
		cl_entity_t *e = Cheat_Player( i, bot_esp_team.value != 0.0f );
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

		// corner box
		int lw = Q_max( w / 3, 3 ), lh = Q_max( h / 4, 3 );
		CL_FillRGBABlend( x, ty, w, h, r, g, b, 28 );
		Cheat_Rect( x, ty, lw, 2, r, g, b );           Cheat_Rect( x, ty, 2, lh, r, g, b );
		Cheat_Rect( x + w - lw, ty, lw, 2, r, g, b );  Cheat_Rect( x + w - 2, ty, 2, lh, r, g, b );
		Cheat_Rect( x, by - 2, lw, 2, r, g, b );       Cheat_Rect( x, by - lh, 2, lh, r, g, b );
		Cheat_Rect( x + w - lw, by - 2, lw, 2, r, g, b ); Cheat_Rect( x + w - 2, by - lh, 2, lh, r, g, b );

		if( bot_esp_line.value )
			Cheat_Line( clgame.scrInfo.iWidth / 2, clgame.scrInfo.iHeight - 2, tx, by, r, g, b );

		if( bot_esp_name.value )
			Cheat_Text( tx, ty - 14, cl.players[i - 1].name, 255, 255, 255 );

		int below = by + 2;
		if( bot_esp_dist.value )
		{
			vec3_t d;
			VectorSubtract( e->origin, eye, d );
			Cheat_Text( tx, below, va( "%dm", (int)( VectorLength( d ) * 0.0254f )), 210, 230, 255 );
			below += 12;
		}
		if( bot_esp_tags.value )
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

void Cheat_Aim( usercmd_t *cmd )
{
	float dp = 0, dy = 0;
	qboolean firing = ( cmd->buttons & IN_ATTACK ) != 0;

	Cheat_Register();
	if( !SV_Active( )) return;

	// silent: only the shot is aimed, the screen stays still
	if( bot_silent.value && firing && Cheat_Target( bot_silent_fov.value, (int)bot_silent_bone.value, &dp, &dy ))
	{
		float yaw = cl.viewangles[1] + dy;
		float d = ( yaw - cmd->viewangles[1] ) * M_PI / 180.0f;
		float f = cmd->forwardmove, side = cmd->sidemove;
		cmd->viewangles[0] = cl.viewangles[0] + dp;
		cmd->viewangles[1] = yaw;
		cmd->forwardmove = f * cos( d ) - side * sin( d ); // keep walking the same way
		cmd->sidemove = f * sin( d ) + side * cos( d );
		return;
	}

	if( !bot_aim.value || ( !bot_aim_always.value && !firing )) return;
	if( !Cheat_Target( bot_aim_fov.value, (int)bot_aim_bone.value, &dp, &dy )) return;

	float smooth = bot_aim_smooth.value < 1.0f ? 1.0f : bot_aim_smooth.value;
	cl.viewangles[0] += dp / smooth;
	cl.viewangles[1] += dy / smooth;
	cmd->viewangles[0] = cl.viewangles[0];
	cmd->viewangles[1] = cl.viewangles[1];
}
