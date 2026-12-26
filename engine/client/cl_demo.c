/*
cl_demo.c - demo record & playback
Copyright (C) 2007 Uncle Mike

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.
*/

#include "common.h"
#include "client.h"
#include "demo/demo.h"

static qboolean CL_NextDemo( void );

typedef enum
{
	CONVERT_NONE = 0,
	CONVERT_PLAY, // at the speed it was recorded
	CONVERT_FAST, // as fast as frames are drawn
	CONVERT_NORENDER, // as CONVERT_FAST, without drawing the world
} convert_mode_t;

static const char *const convert_mode_names[] =
{
	[CONVERT_PLAY] = "play",
	[CONVERT_FAST] = "fast",
	[CONVERT_NORENDER] = "norender",
};

// a demo is converted by playing it back and recording it at the same time
static struct
{
	convert_mode_t mode;
	const demo_handler_t *handler;
	string name;
	qboolean recorded;
	qboolean finished;
	float norefresh;
} demo_convert;

/*
====================
CL_IsConvertingDemo

====================
*/
qboolean CL_IsConvertingDemo( void )
{
	return demo_convert.mode != CONVERT_NONE;
}

/*
====================
CL_GetDemoRecordClock

write time while demo is recording
====================
*/
float CL_GetDemoRecordClock( void )
{
	// the playback clock already went over the time jumps of the source demo
	if( CL_IsConvertingDemo( ))
		return host.realtime;

	return cl.mtime[0];
}

/*
====================
CL_GetDemoPlaybackClock

overwrite host.realtime
====================
*/
float CL_GetDemoPlaybackClock( void )
{
	return host.realtime + host.frametime;
}

/*
====================
CL_GetDemoFramerate

overwrite host.frametime
====================
*/
double CL_GetDemoFramerate( void )
{
	if( cls.timedemo || demo_convert.mode == CONVERT_FAST || demo_convert.mode == CONVERT_NORENDER )
		return 0.0;
	return bound( MIN_FPS, DEM_GetHostFPS(), MAX_FPS_HARD );
}

/*
====================
CL_GetDemoConvertFrametime

the clock steps by the demo frametime while converting, so the converted
demo comes out the same however fast this machine plays it back
====================
*/
double CL_GetDemoConvertFrametime( void )
{
	if( !CL_IsConvertingDemo( ))
		return 0.0;

	return 1.0 / bound( MIN_FPS, DEM_GetHostFPS(), MAX_FPS_HARD );
}

/*
====================
CL_DemoPaused

the converted demo would keep a pause, so the menu and console don't pause it
====================
*/
qboolean CL_DemoPaused( void )
{
	if( CL_IsConvertingDemo( ))
		return false;

	return ( !cl.background && ( cl.demopaused || cls.key_dest != key_game )) || cls.key_dest == key_console;
}

/*
====================
CL_DemoPredictUserCmd

A usercmd must be predicted before the next network message is read, as the
client did. Returns false to leave that to the current frame, or predicts it
right away and returns true if playback is late and must read on to catch up
====================
*/
qboolean CL_DemoPredictUserCmd( float timestamp, float starttime )
{
	float late = CL_GetDemoPlaybackClock() - starttime - timestamp;

	if( cls.timedemo || CL_IsConvertingDemo() || late <= host.frametime )
		return false;

	CL_SetSolidEntities();
	CL_PredictMovement( false );

	return true;
}

/*
====================
CL_WriteDemoHeader

Write demo header
====================
*/
static qboolean CL_WriteDemoHeader( const char *name, const demo_handler_t *handler )
{
	// check it first to not lose the old demo
	if( !DEM_CanRecord( handler ))
		return false;

	if( FS_FileExists( name, false ))
		FS_Delete( name );

	Con_Printf( "recording to %s.\n", name );
	cls.demorecfile = FS_Open( name, "wb", false );
	cls.demotime = 0.0;

	if( !cls.demorecfile )
	{
		Con_Printf( S_ERROR "couldn't open %s.\n", name );
		return false;
	}

	DEM_StartRecord( handler, cls.demorecfile );

	cls.demorecording = true;
	cls.td_startframe = host.framecount;
	cls.td_lastframe = -1;			// get a new message this frame

	return true;
}

/*
=================
CL_StopRecord

finish recording demo
=================
*/
static void CL_StopRecord( void )
{
	if( !cls.demorecording ) return;

	// client.dll may still write to the demo from here
	if( clgame.hInstance ) clgame.dllFuncs.pfnReset();

	DEM_StopRecord( cls.demorecfile );

	FS_Close( cls.demorecfile );
	cls.demorecfile = NULL;
	cls.demorecording = false;
	cls.demorecname[0] = '\0';
	cls.td_lastframe = host.framecount;
	gameui.globals->demoname[0] = '\0';

	int frames = cls.td_lastframe - cls.td_startframe;
	Con_Printf( "Completed demo\nRecording time: %02d:%02d, frames %i\n", (int)(cls.demotime / 60.0f), (int)fmod(cls.demotime, 60.0f), frames );
	cls.demotime = 0.0;
}

/*
=================
CL_RecordConvertedDemo

recording starts as soon as the client is active, the spooled startup
messages have everything before it, so no full update is needed
=================
*/
void CL_RecordConvertedDemo( void )
{
	string path;

	if( !CL_IsConvertingDemo() || cls.demorecording )
		return;

	Q_snprintf( path, sizeof( path ), "%s.dem", demo_convert.name );

	if( !CL_WriteDemoHeader( path, demo_convert.handler ))
	{
		CL_DemoCompleted();
		return;
	}

	Q_strncpy( cls.demorecname, demo_convert.name, sizeof( cls.demorecname ));
	cls.demowaiting = false;
	demo_convert.recorded = true;
}

/*
=================
CL_StopDemoConvert

=================
*/
static void CL_StopDemoConvert( void )
{
	CL_StopRecord();

	if( !demo_convert.recorded )
		Con_Printf( S_ERROR "nothing was converted from %s.dem\n", cls.demoname );
	else if( !demo_convert.finished )
		Con_Printf( S_WARN "%s.dem is incomplete, the conversion stopped before the end of %s.dem\n", demo_convert.name, cls.demoname );
	else
		Con_Printf( "Converted demo is saved to %s.dem\n", demo_convert.name );

	if( demo_convert.mode == CONVERT_NORENDER )
		Cvar_SetValue( "r_norefresh", demo_convert.norefresh );

	memset( &demo_convert, 0, sizeof( demo_convert ));
}

/*
=================
CL_DemoAborted
=================
*/
void CL_DemoAborted( void )
{
	if( CL_IsConvertingDemo( ))
		CL_StopDemoConvert();

	DEM_StopPlayback();

	if( cls.demoplayfile )
		FS_Close( cls.demoplayfile );
	cls.demoplayback = false;
	cls.changedemo = false;
	cls.timedemo = false;
	cls.demoplayfile = NULL;
	cls.demonum = -1;

	Cvar_DirectSet( &v_dark, "0" );
}

/*
=================
CL_DrawDemoRecording
=================
*/
void CL_DrawDemoRecording( void )
{
	char	string[64];
	rgba_t	color = { 255, 255, 255, 255 };
	int	len;

	if(!( host_developer.value && cls.demorecording ))
		return;

	int pos = FS_Tell( cls.demorecfile );
	Q_snprintf( string, sizeof( string ), "^1RECORDING:^7 %s: %s time: %02d:%02d", cls.demorecname,
		Q_memprint( pos ), (int)(cls.demotime / 60.0f ), (int)fmod( cls.demotime, 60.0f ));

	Con_DrawStringLen( string, &len, NULL );
	Con_DrawString(( refState.width - len ) >> 1, refState.height >> 4, string, color );
}

/*
=================
CL_DemoStartPlayback
=================
*/
void CL_DemoStartPlayback( int mode )
{
	if( cls.changedemo )
	{
		int maxclients = cl.maxclients;

		S_StopAllSounds( true );
		SCR_BeginLoadingPlaque( false );

		CL_ClearState( );
		CL_InitEdicts( maxclients ); // re-arrange edicts
	}
	else
	{
		// NOTE: at this point demo is still valid
		CL_Disconnect();
		SV_Shutdown( "Server was killed due to demo playback start\n" );

		Con_FastClose();
		UI_SetActiveMenu( false );
	}

	cls.demoplayback = mode;
	cls.state = ca_connected;
	cl.background = (cls.demonum != -1) ? true : false;
	cls.spectator = false;
	cls.signon = 0;

	CL_SetupNetchanForProtocol( cls.net_protocol );

	cls.lastoutgoingcommand = -1;
 	cls.nextcmdtime = host.realtime;
	cl.last_command_ack = -1;
}

/*
=================
CL_DemoCompleted
=================
*/
void CL_DemoCompleted( void )
{
	if( cls.demonum != -1 )
		cls.changedemo = true;

	CL_StopPlayback();

	if( !CL_NextDemo() && !cls.changedemo )
		UI_SetActiveMenu( true );

	Cvar_DirectSet( &v_dark, "0" );
}

/*
=================
CL_DemoFinished

the readers call it when they reach the end of the demo, on read errors they call CL_DemoCompleted
=================
*/
void CL_DemoFinished( void )
{
	if( CL_IsConvertingDemo( ))
		demo_convert.finished = true;

	CL_DemoCompleted();
}

/*
==============
CL_FinishTimeDemo

show stats
==============
*/
static void CL_FinishTimeDemo( void )
{
	qboolean temp = host.allow_console;
	int	frames;
	double	time;

	cls.timedemo = false;

	// the first frame didn't count
	frames = Q_max( 0, (int)( host.framecount - cls.td_startframe ) - 1 );
	time = host.realtime - cls.td_starttime;
	if( !time ) time = 1.0;

	host.allow_console = true;
	Con_Printf( "timedemo result: %i frames %5.3f seconds %5.3f fps\n", frames, time, frames / time );
	host.allow_console = temp;

	if( Sys_CheckParm( "-timedemo" ))
	{
		CL_Disconnect();
		Sys_Quit( "timedemo finished" );
	}
}

/*
==============
CL_StopPlayback

Called when a demo file runs out, or the user starts a game
==============
*/
void CL_StopPlayback( void )
{
	if( !cls.demoplayback ) return;

	if( CL_IsConvertingDemo( ))
		CL_StopDemoConvert();

	DEM_StopPlayback();

	// release demoplayfile
	FS_Close( cls.demoplayfile );
	cls.demoplayback = false;
	cls.demoplayfile = NULL;

	cls.olddemonum = Q_max( -1, cls.demonum - 1 );
	cls.td_lastframe = host.framecount;

	cls.demoname[0] = '\0';	// clear demoname too
	gameui.globals->demoname[0] = '\0';

	if( cls.timedemo )
		CL_FinishTimeDemo();

	if( cls.changedemo )
	{
		S_StopAllSounds( true );
		S_StopBackgroundTrack();
	}
	else
	{
		// let game known about demo state
		Cvar_DirectFullSet( &cl_background, "0", FCVAR_READ_ONLY );
		cls.state = ca_disconnected;
		memset( &cls.serveradr, 0, sizeof( cls.serveradr ) );
		cls.set_lastdemo = false;
		S_StopBackgroundTrack();
		cls.connect_time = 0;
		cls.demonum = -1;
		cls.signon = 0;

		// and finally clear the state
		CL_ClearState ();
	}
}

/*
==================
CL_GetDemoComment
==================
*/
int GAME_EXPORT CL_GetDemoComment( const char *demoname, char *comment )
{
	if( !comment ) return false;

	file_t *demfile = FS_Open( demoname, "rb", false );
	if( !demfile )
	{
		comment[0] = '\0';
		return false;
	}

	qboolean ret = DEM_GetComment( demfile, comment );
	FS_Close( demfile );

	return ret;
}

/*
==================
CL_NextDemo

Called when a demo finishes
==================
*/
static qboolean CL_NextDemo( void )
{
	char	str[MAX_STRING];

	if( cls.demonum == -1 )
		return false; // don't play demos
	S_StopAllSounds( true );

	if( cls.demonum == MAX_DEMOS || !cls.demos[cls.demonum][0] )
	{
		cls.demonum = 0;
		if( !cls.demos[cls.demonum][0] )
		{
			Con_Printf( "no demos listed with startdemos\n" );
			cls.demonum = -1;
			return false;
		}
	}

	Q_snprintf( str, sizeof( str ), "playdemo \"%s\"\n", cls.demos[cls.demonum] );
	Cbuf_InsertText( str );
	cls.demonum++;

	return true;
}

/*
==================
CL_CheckStartupDemos

queue demos loop after movie playing
==================
*/
void CL_CheckStartupDemos( void )
{
	if( !cls.demos_pending )
		return; // no demos in loop

	if( cls.movienum != -1 )
		return; // wait until movies finished

	if( GameState->nextstate != STATE_RUNFRAME || cls.demoplayback )
	{
		// commandline override
		cls.demos_pending = false;
		cls.demonum = -1;
		return;
	}

	// run demos loop in background mode
	Cvar_DirectSet( &v_dark, "1" );
	cls.demos_pending = false;
	cls.demonum = 0;
	CL_NextDemo ();
}

/*
==================
CL_DemoGetName
==================
*/
static void CL_DemoGetName( int lastnum, char *filename, size_t size )
{
	if( lastnum < 0 || lastnum > 9999 )
	{
		// bound
		Q_strncpy( filename, "demo9999", size );
		return;
	}

	Q_snprintf( filename, size, "demo%04d", lastnum );
}

/*
====================
CL_Record_f

record <demoname> [format]
Begins recording a demo from the current position
====================
*/
void CL_Record_f( void )
{
	string		demoname, demopath;
	const char	*name;

	if( Cmd_Argc() == 1 )
	{
		name = "new";
	}
	else if( Cmd_Argc() <= 3 )
	{
		name = Cmd_Argv( 1 );
	}
	else
	{
		DEM_PrintRecordUsage();
		return;
	}

	const demo_handler_t *handler = DEM_FindRecordHandler( Cmd_Argc() == 3 ? Cmd_Argv( 2 ) : NULL );

	if( !handler )
	{
		Con_Printf( S_ERROR "unknown demo format %s\n", Cmd_Argv( 2 ));
		DEM_PrintRecordUsage();
		return;
	}

	if( cls.demorecording )
	{
		Con_Printf( "Already recording.\n");
		return;
	}

	if( cls.demoplayback )
	{
		Con_Printf( "Can't record during demo playback.\n");
		return;
	}

	if( cls.state != ca_active )
	{
		Con_Printf( "You must be in a level to record.\n");
		return;
	}

	if( !Q_stricmp( name, "new" ))
	{
		// scan for a free filename
		int n;
		for( n = 0; n < 10000; n++ )
		{
			CL_DemoGetName( n, demoname, sizeof( demoname ));
			Q_snprintf( demopath, sizeof( demopath ), "%s.dem", demoname );

			if( !FS_FileExists( demopath, true ))
				break;
		}

		if( n == 10000 )
		{
			Con_Printf( S_ERROR "no free slots for demo recording\n" );
			return;
		}
	}
	else Q_strncpy( demoname, name, sizeof( demoname ));

	// open the demo file
	Q_snprintf( demopath, sizeof( demopath ), "%s.dem", demoname );

	if( !CL_WriteDemoHeader( demopath, handler ))
		return;

	Q_strncpy( cls.demorecname, demoname, sizeof( cls.demorecname ));
	Q_strncpy( gameui.globals->demoname, demoname, sizeof( gameui.globals->demoname ));

	cls.demowaiting = true; // don't start saving messages until a non-delta compressed message is received

	if( clgame.hInstance )
		clgame.dllFuncs.pfnReset();

	Cbuf_InsertText( "fullupdate\n" );
	Cbuf_Execute();
}

/*
====================
CL_PlayDemo

demoname is without extension
====================
*/
static qboolean CL_PlayDemo( const char *demoname )
{
	char filename[MAX_QPATH];

	Q_snprintf( filename, sizeof( filename ), "%s.dem", demoname );
	cls.demoplayfile = FS_Open( filename, "rb", true );

	if( !cls.demoplayfile )
	{
		Con_Printf( S_ERROR "couldn't open %s\n", filename );
		CL_DemoAborted();
		return false;
	}

	Q_strncpy( cls.demoname, demoname, sizeof( cls.demoname ));
	Q_strncpy( gameui.globals->demoname, demoname, sizeof( gameui.globals->demoname ));
	cls.forcetrack = 0;

	if( !DEM_StartPlayback( cls.demoplayfile ))
	{
		CL_DemoAborted();
		return false;
	}

	return true;
}

/*
====================
CL_PlayDemoCmd

returns false if the demo given to playdemo or timedemo didn't start
====================
*/
static qboolean CL_PlayDemoCmd( void )
{
	char	demoname[MAX_QPATH];

	if( Cmd_Argc() < 2 )
	{
		Con_Printf( S_USAGE "%s <demoname>\n", Cmd_Argv( 0 ));
		return false;
	}

	if( cls.demoplayback )
		CL_StopPlayback();

	if( cls.demorecording )
	{
		Con_Printf( "Can't playback during demo record.\n");
		return false;
	}

	Q_strncpy( demoname, Cmd_Argv( 1 ), sizeof( demoname ));
	COM_StripExtension( demoname );

	// hidden parameter
	if( Cmd_Argc() > 2 )
		cls.set_lastdemo = Q_atoi( Cmd_Argv( 2 ));

	// member last demo
	if( cls.set_lastdemo )
		Cvar_Set( "lastdemo", demoname );

	return CL_PlayDemo( demoname );
}

/*
====================
CL_PlayDemo_f

playdemo <demoname>
====================
*/
void CL_PlayDemo_f( void )
{
	CL_PlayDemoCmd();
}

/*
====================
CL_TimeDemo_f

timedemo <demoname>
====================
*/
void CL_TimeDemo_f( void )
{
	if( !CL_PlayDemoCmd( ))
		return;

	// cls.td_starttime will be grabbed at the second frame of the demo, so
	// all the loading time doesn't get counted
	cls.timedemo = true;
	cls.td_starttime = host.realtime;
	cls.td_startframe = host.framecount;
	cls.td_lastframe = -1;		// get a new message this frame
}

/*
====================
CL_FindConvertMode

====================
*/
static convert_mode_t CL_FindConvertMode( const char *name )
{
	for( size_t i = CONVERT_PLAY; i < ARRAYSIZE( convert_mode_names ); i++ )
	{
		if( !Q_stricmp( convert_mode_names[i], name ))
			return i;
	}

	return CONVERT_NONE;
}

/*
====================
CL_PrintConvertUsage

====================
*/
static void CL_PrintConvertUsage( void )
{
	string formats;

	if( DEM_GetRecordFormats( formats, sizeof( formats )) > 1 )
		Con_Printf( S_USAGE "convertdemo <demoname> [%s] [play|fast|norender], %s and fast by default\n", formats, DEM_FindRecordHandler( NULL )->name );
	else
		Con_Printf( S_USAGE "convertdemo <demoname> [play|fast|norender], fast by default\n" );
}

/*
====================
CL_ConvertDemo_f

convertdemo <demoname> [format] [mode]
Plays back a demo and records it into <demoname>_converted.dem
====================
*/
void CL_ConvertDemo_f( void )
{
	const demo_handler_t *handler = NULL;
	convert_mode_t mode = CONVERT_NONE;
	char filename[MAX_QPATH];
	char demoname[MAX_QPATH];

	if( Cmd_Argc() < 2 || Cmd_Argc() > 4 )
	{
		CL_PrintConvertUsage();
		return;
	}

	for( int i = 2; i < Cmd_Argc(); i++ )
	{
		const demo_handler_t *format = DEM_FindRecordHandler( Cmd_Argv( i ));
		convert_mode_t m = CL_FindConvertMode( Cmd_Argv( i ));

		if( format && !handler )
			handler = format;
		else if( m != CONVERT_NONE && mode == CONVERT_NONE )
			mode = m;
		else
		{
			if( format || m != CONVERT_NONE )
				Con_Printf( S_ERROR "only one demo format and one conversion mode can be given\n" );
			else
				Con_Printf( S_ERROR "unknown demo format or conversion mode %s\n", Cmd_Argv( i ));
			CL_PrintConvertUsage();
			return;
		}
	}

	if( !handler )
		handler = DEM_FindRecordHandler( NULL );

	if( mode == CONVERT_NONE )
		mode = CONVERT_FAST;

	if( cls.demoplayback )
		CL_StopPlayback();

	if( cls.demorecording )
	{
		Con_Printf( "Can't convert during demo record.\n" );
		return;
	}

	Q_strncpy( demoname, Cmd_Argv( 1 ), sizeof( demoname ));
	COM_StripExtension( demoname );
	Q_snprintf( filename, sizeof( filename ), "%s.dem", demoname );

	// check before playback disconnects from the game
	file_t *file = FS_Open( filename, "rb", true );

	if( !file )
	{
		Con_Printf( S_ERROR "couldn't open %s\n", filename );
		return;
	}

	qboolean convertible = DEM_CanConvert( file, filename, handler );
	FS_Close( file );

	if( !convertible || !CL_PlayDemo( demoname ))
		return;

	demo_convert.mode = mode;
	demo_convert.handler = handler;
	Q_snprintf( demo_convert.name, sizeof( demo_convert.name ), "%s_converted", demoname );

	if( mode == CONVERT_NORENDER )
	{
		demo_convert.norefresh = Cvar_VariableValue( "r_norefresh" );
		Cvar_SetValue( "r_norefresh", 1.0f );
	}

	// the startup messages make the header of the converted demo, as when connecting to a server
	DEM_StartupHeaders();

	Con_Printf( "converting %s to %s.dem (%s)\n", filename, demo_convert.name, handler->name );
}

/*
==================
CL_StartDemos_f
==================
*/
void CL_StartDemos_f( void )
{
	if( cls.key_dest != key_menu )
	{
		Con_Printf( "'startdemos' is not valid from the console\n" );
		return;
	}

	int c = Cmd_Argc() - 1;
	if( c > MAX_DEMOS )
	{
		Con_DPrintf( S_WARN "%s: max %i demos in demoloop\n", __func__, MAX_DEMOS );
		c = MAX_DEMOS;
	}

	Con_Printf( "%i demo%s in loop\n", c, (c > 1) ? "s" : "" );

	for( int i = 1; i < c + 1; i++ )
		Q_strncpy( cls.demos[i-1], Cmd_Argv( i ), sizeof( cls.demos[0] ));
	cls.demos_pending = true;
}

/*
==================
CL_Demos_f

Return to looping demos
==================
*/
void CL_Demos_f( void )
{
	if( cls.key_dest != key_menu )
	{
		Con_Printf( "'demos' is not valid from the console\n" );
		return;
	}

	// demos loop are not running
	if( cls.olddemonum == -1 )
		return;

	cls.demonum = cls.olddemonum;

	// run demos loop in background mode
	if( !SV_Active() && !cls.demoplayback )
		CL_NextDemo ();
}


/*
====================
CL_Stop_f

stop any client activity
====================
*/
void CL_Stop_f( void )
{
	// stop all
	CL_StopRecord();
	CL_StopPlayback();
	SCR_StopCinematic();

	// stop background track that was runned from the console
	if( !SV_Active( ))
	{
		S_StopBackgroundTrack();
	}
}

void CL_ListDemo_f( void )
{
	file_t *f;
	char filename[MAX_QPATH];
	char demoname[MAX_QPATH];

	if( Cmd_Argc() < 2 )
	{
		Con_Printf( S_USAGE "%s <demoname>\n", Cmd_Argv( 0 ));
		return;
	}

	Q_strncpy( demoname, Cmd_Argv( 1 ), sizeof( demoname ));
	COM_StripExtension( demoname );
	Q_snprintf( filename, sizeof( filename ), "%s.dem", demoname );

	f = FS_Open( filename, "rb", true );
	if( !f )
	{
		Con_Printf( S_ERROR "couldn't open %s\n", filename );
		return;
	}

	DEM_ListDemo( f, filename );
	FS_Close( f );
}
