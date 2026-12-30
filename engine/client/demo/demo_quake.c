/*
demo_quake.c - Quake demo playback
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

#include "demo.h"

static struct
{
	double host_fps;
	float timestamp;
	float lasttime;
	qboolean has_lasttime;

	// interpolation stuff
	demoangle_t cmds[ANGLE_BACKUP];
	int angle_position;
} demo;

// Quake demos have no header, they start with the forced CD track number on its own line
static qboolean DEM_Quake_ReadForceTrack( file_t *file, int *track )
{
	char buf[16];
	size_t len = 0;

	while( true )
	{
		int c = FS_Getc( file );

		if( c == '\n' )
			break;

		if( len >= sizeof( buf ) - 1 )
			return false;

		if( c == '-' && len == 0 )
		{
			buf[len++] = c;
			continue;
		}

		if( c < '0' || c > '9' )
			return false;

		buf[len++] = c;
	}

	buf[len] = '\0';

	if( len == 0 || !Q_strcmp( buf, "-" ))
		return false;

	if( track )
		*track = Q_atoi( buf );

	return true;
}

static qboolean DEM_Quake_CanHandle( file_t *file )
{
	return DEM_Quake_ReadForceTrack( file, NULL );
}

static qboolean DEM_Quake_StartPlayback( file_t *file )
{
	int track;

	if( !DEM_Quake_ReadForceTrack( file, &track ))
		return false;

	cls.forcetrack = track;
	demo.host_fps = host_maxfps.value;

	CL_DemoStartPlayback( DEMO_QUAKE1 );

	memset( demo.cmds, 0, sizeof( demo.cmds ));
	demo.angle_position = 1;
	demo.has_lasttime = false;

	// must be after DemoStartPlayback, as CL_Disconnect_f resets the protocol
	cls.net_protocol = PROTO_QUAKE;

	return true;
}

static void DEM_Quake_StopPlayback( void )
{
	demo.host_fps = 0.0;
}

/*
=================
DEM_Quake_ReadMessage

reads demo data and write it to client
=================
*/
static qboolean DEM_Quake_ReadMessage( byte *buffer, size_t *length )
{
	vec3_t viewangles;
	int msglen = 0;

	*length = 0; // assume we fail

	if( !cls.demoplayfile )
	{
		CL_DemoCompleted();
		return false;
	}

	if( CL_DemoPaused( ))
		return false; // paused

	// decide if it is time to grab the next message
	if( cls.signon == SIGNONS ) // allways grab until fully connected
	{
		if( cls.timedemo )
		{
			if( host.framecount == cls.td_lastframe )
				return false; // already read this frame's message

			cls.td_lastframe = host.framecount;

			// if this is the second frame, grab the real td_starttime
			// so the bogus time on the first frame doesn't count
			if( host.framecount == cls.td_startframe + 1 )
				cls.td_starttime = host.realtime;
		}
		else if( cl.time <= cl.mtime[0] )
		{
			// don't need another message yet
			return false;
		}
	}

	// get the next message
	if( FS_Read( cls.demoplayfile, &msglen, sizeof( int )) != sizeof( int ))
	{
		// Quake demos have no end marker
		CL_DemoCompleted();
		return false;
	}

	FS_Read( cls.demoplayfile, &viewangles[0], sizeof( float ));
	FS_Read( cls.demoplayfile, &viewangles[1], sizeof( float ));
	FS_Read( cls.demoplayfile, &viewangles[2], sizeof( float ));
	cls.netchan.incoming_sequence++;
	demo.timestamp = cl.mtime[0];
	cl.skip_interp = false;

	// make sure what interp info contain angles from different frames
	// or lerping will stop working
	if( !demo.has_lasttime || demo.lasttime != demo.timestamp )
	{
		// select entry into circular buffer
		demo.angle_position = ( demo.angle_position + 1 ) & ANGLE_MASK;
		demoangle_t *a = &demo.cmds[demo.angle_position];

		// record update
		a->starttime = demo.timestamp;
		VectorCopy( viewangles, a->viewangles );
		demo.lasttime = demo.timestamp;
		demo.has_lasttime = true;
	}

	if( msglen < 0 )
	{
		Con_Reportf( S_ERROR "Demo message length < 0\n" );
		CL_DemoCompleted();
		return false;
	}

	if( msglen > MAX_INIT_MSG )
	{
		Con_Reportf( S_ERROR "Demo message %i > %i\n", msglen, MAX_INIT_MSG );
		CL_DemoCompleted();
		return false;
	}

	if( msglen > 0 )
	{
		if( FS_Read( cls.demoplayfile, buffer, msglen ) != msglen )
		{
			Con_Reportf( S_ERROR "Error reading demo message data\n" );
			CL_DemoCompleted();
			return false;
		}
	}

	cls.netchan.last_received = host.realtime;
	cls.netchan.total_received += msglen;
	*length = msglen;

	if( cls.state != ca_active )
		Cbuf_Execute();

	return true;
}

static void DEM_Quake_InterpolateAngles( void )
{
	vec4_t q, q1, q2;

	// manually select next & prev states
	demoangle_t *next = &demo.cmds[( demo.angle_position - 0 ) & ANGLE_MASK];
	demoangle_t *prev = &demo.cmds[( demo.angle_position - 1 ) & ANGLE_MASK];
	if( cl.skip_interp )
		*prev = *next; // camera was teleported

	AngleQuaternion( next->viewangles, q1, false );
	AngleQuaternion( prev->viewangles, q2, false );
	QuaternionSlerp( q2, q1, cl.lerpFrac, q );
	QuaternionAngle( q, cl.viewangles );
}

static double DEM_Quake_GetHostFPS( void )
{
	return demo.host_fps;
}

const demo_handler_t demo_handler_quake =
{
	.name = "quake",

	.CanHandle = DEM_Quake_CanHandle,
	.StartPlayback = DEM_Quake_StartPlayback,
	.StopPlayback = DEM_Quake_StopPlayback,
	.ReadMessage = DEM_Quake_ReadMessage,
	.InterpolateAngles = DEM_Quake_InterpolateAngles,
	.GetHostFPS = DEM_Quake_GetHostFPS,
};
