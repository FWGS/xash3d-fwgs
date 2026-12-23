// ESP + aim assist, included at the end of cl_game.c
// Active only while this device is hosting the server.

static CVAR_DEFINE_AUTO( bot_esp, "1", 0, "boxes on enemies" );
static CVAR_DEFINE_AUTO( bot_aim, "0", 0, "aim assist" );
static CVAR_DEFINE_AUTO( bot_aim_fov, "15", 0, "aim cone, degrees" );
static CVAR_DEFINE_AUTO( bot_aim_smooth, "4", 0, "1 = snap" );
static CVAR_DEFINE_AUTO( bot_aim_always, "0", 0, "0 = aim only while firing" );

static void Cheat_Register( void )
{
	static qboolean done = false;
	if( done ) return;
	Cvar_RegisterVariable( &bot_esp );
	Cvar_RegisterVariable( &bot_aim );
	Cvar_RegisterVariable( &bot_aim_fov );
	Cvar_RegisterVariable( &bot_aim_smooth );
	Cvar_RegisterVariable( &bot_aim_always );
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

static cl_entity_t *Cheat_Enemy( int i )
{
	int self = cl.playernum + 1;
	cl_entity_t *me = CL_GetEntityByIndex( self );
	cl_entity_t *e = CL_GetEntityByIndex( i );
	if( !me || !e || i == self || !e->player ) return NULL;
	if( e->curstate.messagenum != me->curstate.messagenum ) return NULL; // stale
	if( e->curstate.effects & EF_NODRAW ) return NULL;
	if( e->curstate.solid == SOLID_NOT ) return NULL; // dead or spectating
	if( Cheat_Team( i ) && Cheat_Team( i ) == Cheat_Team( self )) return NULL;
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

static void Cheat_DrawESP( void )
{
	vec3_t eye, top, bot;
	int i, tx, ty, bx, by;

	Cheat_Register();
	if( !bot_esp.value || !SV_Active() || !Cheat_Eye( eye )) return;

	for( i = 1; i <= cl.maxclients; i++ )
	{
		cl_entity_t *e = Cheat_Enemy( i );
		if( !e ) continue;

		float half = e->curstate.usehull ? 18.0f : 36.0f; // ducking
		VectorCopy( e->origin, top );
		VectorCopy( e->origin, bot );
		top[2] += half;
		bot[2] -= half;
		if( !Cheat_Screen( top, &tx, &ty ) || !Cheat_Screen( bot, &bx, &by )) continue;

		int h = by - ty, w = h / 2, x = tx - w / 2;
		qboolean vis = Cheat_Visible( eye, e->origin );
		int r = vis ? 0 : 255, g = vis ? 255 : 0;

		CL_FillRGBA( x, ty, w, 2, r, g, 0, 255 );
		CL_FillRGBA( x, by, w, 2, r, g, 0, 255 );
		CL_FillRGBA( x, ty, 2, h, r, g, 0, 255 );
		CL_FillRGBA( x + w, ty, 2, h, r, g, 0, 255 );
	}
}

static float Cheat_Wrap( float a )
{
	while( a > 180.0f ) a -= 360.0f;
	while( a < -180.0f ) a += 360.0f;
	return a;
}

void Cheat_Aim( usercmd_t *cmd )
{
	vec3_t eye, aim;
	float best, bestp = 0, besty = 0, s;
	qboolean found = false;
	int i;

	Cheat_Register();
	if( !bot_aim.value || !SV_Active() || !Cheat_Eye( eye )) return;
	if( !bot_aim_always.value && !( cmd->buttons & IN_ATTACK )) return;
	best = bot_aim_fov.value;

	for( i = 1; i <= cl.maxclients; i++ )
	{
		cl_entity_t *e = Cheat_Enemy( i );
		if( !e ) continue;

		VectorCopy( e->origin, aim );
		aim[2] += e->curstate.usehull ? 13.0f : 22.0f; // head
		if( !Cheat_Visible( eye, aim )) continue;

		float dx = aim[0] - eye[0], dy = aim[1] - eye[1], dz = aim[2] - eye[2];
		float dp = Cheat_Wrap( -atan2( dz, sqrt( dx * dx + dy * dy )) * 180.0f / M_PI - cl.viewangles[0] );
		float dyaw = Cheat_Wrap( atan2( dy, dx ) * 180.0f / M_PI - cl.viewangles[1] );
		float dist = sqrt( dp * dp + dyaw * dyaw );

		if( dist < best ) { best = dist; bestp = dp; besty = dyaw; found = true; }
	}

	if( !found ) return;
	s = bot_aim_smooth.value < 1.0f ? 1.0f : bot_aim_smooth.value;
	cl.viewangles[0] += bestp / s;
	cl.viewangles[1] += besty / s;
	cmd->viewangles[0] = cl.viewangles[0];
	cmd->viewangles[1] = cl.viewangles[1];
}
