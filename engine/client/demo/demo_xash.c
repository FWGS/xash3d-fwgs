/*
demo_xash.c - Xash3D demo record & playback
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
#include "net_encode.h"

#define dem_unknown  0 // unknown command
#define dem_norewind 1 // startup message
#define dem_read     2 // it's a normal network packet
#define dem_jumptime 3 // move the demostart time value forward by this amount
#define dem_userdata 4 // userdata from the client.dll
#define dem_usercmd  5 // read usercmd_t
#define dem_stop     6 // end of time
#define dem_lastcmd  dem_stop

#define DEMO_STARTUP 0 // this lump contains startup info needed to spawn into the server
#define DEMO_NORMAL  1 // this lump contains playback info of messages, etc., needed during playback.

#define IDEMOHEADER   (( 'M' << 24 ) + ( 'E' << 16 ) + ( 'D' << 8 ) + 'I' ) // little-endian "IDEM"
#define DEMO_PROTOCOL 3

#define PROTOCOL_GOLDSRC_STEAM_VERSION_DEMO ( PROTOCOL_GOLDSRC_STEAM_VERSION | ( BIT( 7 ))) // should be 48, only to differentiate it from PROTOCOL_LEGACY_VERSION

#pragma pack( push, 1 )
typedef struct
{
	int id; // should be IDEM
	int dem_protocol; // should be DEMO_PROTOCOL
	int net_protocol; // should be PROTOCOL_VERSION
	double host_fps; // fps for demo playing
	char mapname[64]; // name of map
	char comment[64]; // comment for demo
	char gamedir[64]; // name of game directory (FS_Gamedir())
	int directory_offset; // offset of Entry Directory.
} demoheader_t;
#pragma pack( pop )

typedef struct
{
	int entrytype; // DEMO_STARTUP or DEMO_NORMAL
	float playback_time; // time of track
	int playback_frames; // # of frames in track
	int offset; // file offset of track data
	int length; // length of track
	int flags; // FX-flags
	char description[64]; // entry description
} demoentry_t;

typedef struct
{
	demoentry_t *entries; // track entry info
	int32_t numentries; // number of tracks
} demodirectory_t;

// private demo states
static struct
{
	demoheader_t header;
	demoentry_t *entry;
	demodirectory_t directory;
	int framecount;
	float starttime;
	float realstarttime;
	float timestamp;
	float lasttime;
	qboolean has_lasttime;
	int entryIndex;
	qboolean readahead; // a network message was read, read on to the usercmd that was created after it

	// interpolation stuff
	demoangle_t cmds[ANGLE_BACKUP];
	int angle_position;
} demo;

/*
=======================================================================

CLIENT SIDE DEMO RECORDING

=======================================================================
*/
// a1ba: not even a build option! in theory in near future nobody should use
// Xash's demo container format. First we remove writing ability, then we provide
// converter (online or offline?) and then we remove this file altogether.
#define XASH_DEPRECATED_DEMO_WRITER 0
#if XASH_DEPRECATED_DEMO_WRITER
/*
====================
CL_WriteDemoCmdHeader

Writes the demo command header and time-delta
====================
*/
static void CL_WriteDemoCmdHeader( byte cmd, file_t *file )
{
	if( !file )
		return;

	// command
	FS_Write( file, &cmd, sizeof( byte ));

	// time offset
	float dt = (float)( CL_GetDemoRecordClock() - demo.starttime );
	FS_Write( file, &dt, sizeof( float ));
}

/*
====================
DEM_Xash_WriteJumpTime

Update level time on a next level
====================
*/
static void DEM_Xash_WriteJumpTime( void )
{
	if( cls.demowaiting || !cls.demorecfile )
		return;

	demo.starttime = CL_GetDemoRecordClock(); // setup the demo starttime

	// demo playback should read this as an incoming message.
	// write the client's realtime value out so we can synchronize the reads.
	CL_WriteDemoCmdHeader( dem_jumptime, cls.demorecfile );
}

/*
====================
DEM_Xash_WriteUserCmd

Writes the current user cmd
====================
*/
static void DEM_Xash_WriteUserCmd( int sequence, const usercmd_t *cmd )
{
	const usercmd_t nullcmd = { 0 };
	int cmdnumber = sequence & CL_UPDATE_MASK;
	sizebuf_t buf;
	byte data[1024];

	if( !cls.demorecfile )
		return;

	CL_WriteDemoCmdHeader( dem_usercmd, cls.demorecfile );

	FS_Write( cls.demorecfile, &sequence, sizeof( int ));
	FS_Write( cls.demorecfile, &cmdnumber, sizeof( int ));

	// write usercmd_t
	MSG_Init( &buf, "UserCmd", data, sizeof( data ));
	MSG_WriteDeltaUsercmd( &buf, &nullcmd, cmd );

	word bytes = MSG_GetNumBytesWritten( &buf );

	FS_Write( cls.demorecfile, &bytes, sizeof( word ));
	FS_Write( cls.demorecfile, data, bytes );
}

/*
====================
CL_WriteDemoSequence

Save state of cls.netchan sequences
so that we can play the demo correctly.
====================
*/
static void CL_WriteDemoSequence( file_t *file )
{
	FS_Write( file, &cls.netchan.incoming_sequence, sizeof( int ));
	FS_Write( file, &cls.netchan.incoming_acknowledged, sizeof( int ));
	FS_Write( file, &cls.netchan.incoming_reliable_acknowledged, sizeof( int ));
	FS_Write( file, &cls.netchan.incoming_reliable_sequence, sizeof( int ));
	FS_Write( file, &cls.netchan.outgoing_sequence, sizeof( int ));
	FS_Write( file, &cls.netchan.reliable_sequence, sizeof( int ));
	FS_Write( file, &cls.netchan.last_reliable_sequence, sizeof( int ));
}

/*
====================
DEM_Xash_WriteNetPacket

Dumps the current net message, prefixed by the length
====================
*/
static void DEM_Xash_WriteNetPacket( file_t *file, int start, sizebuf_t *msg )
{
	int swlen = MSG_GetNumBytesWritten( msg ) - start;
	if( swlen <= 0 )
		return;

	if( file == cls.demorecfile )
		demo.framecount++;

	// demo playback should read this as an incoming message.
	byte c = ( cls.state != ca_active ) ? dem_norewind : dem_read;

	CL_WriteDemoCmdHeader( c, file );
	CL_WriteDemoSequence( file );

	// write the length out.
	FS_Write( file, &swlen, sizeof( int ));

	// output the buffer. Skip the network packet stuff.
	FS_Write( file, MSG_GetData( msg ) + start, swlen );
}

/*
====================
DEM_Xash_WriteUserMessage

Dumps the user message (demoaction)
====================
*/
static void DEM_Xash_WriteUserMessage( int size, byte *buffer )
{
	if( cls.demowaiting )
		return;

	if( !cls.demorecfile || !buffer || size <= 0 )
		return;

	CL_WriteDemoCmdHeader( dem_userdata, cls.demorecfile );

	// write the length out.
	FS_Write( cls.demorecfile, &size, sizeof( int ));

	// output the buffer.
	FS_Write( cls.demorecfile, buffer, size );
}

static void DEM_Xash_StartRecord( file_t *file, file_t *header )
{
	double maxfps = fps_override.value ? MAX_FPS_HARD : MAX_FPS_SOFT;

	memset( &demo.header, 0, sizeof( demo.header ));

	demo.header.id = IDEMOHEADER;
	demo.header.dem_protocol = DEMO_PROTOCOL;
	if( cls.net_protocol == PROTO_GOLDSRC_STEAM )
		demo.header.net_protocol = PROTOCOL_GOLDSRC_STEAM_VERSION_DEMO;
	else if( COM_IsGoldSrcWONProtocol( cls.net_protocol ))
		demo.header.net_protocol = CL_GetProtocolVersion( cls.net_protocol );
	else
		demo.header.net_protocol = PROTOCOL_VERSION;

	// converted demos keep the framerate of the source demo
	if( CL_IsConvertingDemo( ))
		demo.header.host_fps = DEM_GetHostFPS();
	else
		demo.header.host_fps = host_maxfps.value ? bound( MIN_FPS, host_maxfps.value, maxfps ) : maxfps;
	Q_strncpy( demo.header.mapname, clgame.mapname, sizeof( demo.header.mapname ));
	Q_strncpy( demo.header.comment, clgame.maptitle, sizeof( demo.header.comment ));
	Q_strncpy( demo.header.gamedir, FS_Gamedir(), sizeof( demo.header.gamedir ));

	// write header
	FS_Write( file, &demo.header, sizeof( demo.header ));

	demo.directory.numentries = 2;
	demo.directory.entries = Mem_Calloc( cls.mempool, sizeof( demoentry_t ) * demo.directory.numentries );

	// DIRECTORY ENTRY # 0
	demo.entry = &demo.directory.entries[0]; // only one here.
	demo.entry->entrytype = DEMO_STARTUP;
	demo.entry->playback_time = 0.0f; // startup takes 0 time.
	demo.entry->offset = FS_Tell( file ); // position for this chunk.

	// finish off the startup info.
	CL_WriteDemoCmdHeader( dem_stop, header );
	FS_Flush( header );

	// now copy the stuff we cached from the server.
	int copysize, savepos;
	copysize = savepos = FS_Tell( header );

	FS_Seek( header, 0, SEEK_SET );

	FS_FileCopy( file, header, copysize );

	// jump back to end, in case we record another demo for this session.
	FS_Seek( header, savepos, SEEK_SET );

	demo.starttime = CL_GetDemoRecordClock(); // setup the demo starttime
	demo.realstarttime = demo.starttime;
	demo.framecount = 0;

	// now move on to entry # 1, the first data chunk.
	int curpos = FS_Tell( file );
	demo.entry->length = curpos - demo.entry->offset;

	// now we are writing the first real lump.
	demo.entry = &demo.directory.entries[1]; // first real data lump
	demo.entry->entrytype = DEMO_NORMAL;
	demo.entry->playback_time = 0.0f; // startup takes 0 time.

	demo.entry->offset = FS_Tell( file );

	// demo playback should read this as an incoming message.
	// write the client's realtime value out so we can synchronize the reads.
	CL_WriteDemoCmdHeader( dem_jumptime, file );
}

static void DEM_Xash_StopRecord( file_t *file )
{
	// demo playback should read this as an incoming message.
	CL_WriteDemoCmdHeader( dem_stop, file );

	float stoptime = CL_GetDemoRecordClock();

	int curpos = FS_Tell( file );
	demo.entry->length = curpos - demo.entry->offset;
	demo.entry->playback_time = stoptime - demo.realstarttime;
	demo.entry->playback_frames = demo.framecount;

	//  Now write out the directory and free it and touch up the demo header.
	FS_Write( file, &demo.directory.numentries, sizeof( int ));

	for( int i = 0; i < demo.directory.numentries; i++ )
		FS_Write( file, &demo.directory.entries[i], sizeof( demoentry_t ));

	Mem_Free( demo.directory.entries );
	demo.directory.entries = NULL;
	demo.directory.numentries = 0;
	demo.entry = NULL;

	demo.header.directory_offset = curpos;
	FS_Seek( file, 0, SEEK_SET );
	FS_Write( file, &demo.header, sizeof( demo.header ));

	demo.header.host_fps = 0.0;
}
#endif // XASH_DEPRECATED_DEMO_WRITER

/*
=======================================================================

CLIENT SIDE DEMO PLAYBACK

=======================================================================
*/
/*
=================
CL_ReadDemoCmdHeader

read the demo command
=================
*/
static qboolean CL_ReadDemoCmdHeader( byte *cmd, float *dt )
{
	// read the command
	// HACKHACK: skip NOPs
	do
	{
		if( FS_Read( cls.demoplayfile, cmd, sizeof( byte )) != sizeof( byte ))
		{
			Con_Printf( S_ERROR "Unexpected end of demo, file offset = %d\n", (int)FS_Tell( cls.demoplayfile ));
			CL_DemoCompleted();
			return false;
		}
	}
	while( *cmd == dem_unknown );

	if( *cmd > dem_lastcmd )
	{
		Con_Printf( S_ERROR "Demo cmd %d > %d, file offset = %d\n", *cmd, dem_lastcmd, (int)FS_Tell( cls.demoplayfile ));
		CL_DemoCompleted();
		return false;
	}

	// read the timestamp
	FS_Read( cls.demoplayfile, dt, sizeof( float ));

	return true;
}

/*
=================
CL_ReadDemoUserCmd

read the demo usercmd for predicting
and smooth movement during playback the demo
=================
*/
static void CL_ReadDemoUserCmd( qboolean discard )
{
	byte data[1024];
	int cmdnumber;
	int outgoing_sequence;
	word bytes;

	FS_Read( cls.demoplayfile, &outgoing_sequence, sizeof( int ));
	FS_Read( cls.demoplayfile, &cmdnumber, sizeof( int ));
	FS_Read( cls.demoplayfile, &bytes, sizeof( short ));

	if( bytes >= sizeof( data ))
	{
		Con_Printf( S_ERROR "%s: too large dem_usercmd (size %u seq %i)\n", __func__, bytes, outgoing_sequence );
		CL_DemoAborted();
		return;
	}

	FS_Read( cls.demoplayfile, data, bytes );

	if( !discard )
	{
		const usercmd_t nullcmd = { 0 };
		sizebuf_t buf;

		MSG_Init( &buf, "UserCmd", data, sizeof( data ));

		runcmd_t *pcmd = &cl.commands[cmdnumber & CL_UPDATE_MASK];
		pcmd->processedfuncs = false;
		pcmd->senttime = 0.0f;
		pcmd->receivedtime = 0.1f;
		pcmd->frame_lerp = 0.1f;
		pcmd->heldback = false;
		pcmd->sendsize = 1;

		// always delta'ing from null
		MSG_ReadDeltaUsercmd( &buf, &nullcmd, &pcmd->cmd );

		// make sure what interp info contain angles from different frames
		// or lerping will stop working
		if( !demo.has_lasttime || demo.lasttime != demo.timestamp )
		{
			// select entry into circular buffer
			demo.angle_position = ( demo.angle_position + 1 ) & ANGLE_MASK;
			demoangle_t *a = &demo.cmds[demo.angle_position];

			// record update
			a->starttime = demo.timestamp;
			VectorCopy( pcmd->cmd.viewangles, a->viewangles );
			demo.lasttime = demo.timestamp;
			demo.has_lasttime = true;
		}

		// NOTE: we need to have the current outgoing sequence correct
		// so we can do prediction correctly during playback
		cls.netchan.outgoing_sequence = outgoing_sequence;

		// save last usercmd
		cl.cmd = pcmd->cmd;

		CL_WriteDemoUserCmd( outgoing_sequence, &pcmd->cmd );
	}
}

/*
=================
CL_ReadDemoSequence

read netchan sequences
=================
*/
static void CL_ReadDemoSequence( qboolean discard )
{
	int incoming_sequence;
	int incoming_acknowledged;
	int incoming_reliable_acknowledged;
	int incoming_reliable_sequence;
	int outgoing_sequence;
	int reliable_sequence;
	int last_reliable_sequence;

	FS_Read( cls.demoplayfile, &incoming_sequence, sizeof( int ));
	FS_Read( cls.demoplayfile, &incoming_acknowledged, sizeof( int ));
	FS_Read( cls.demoplayfile, &incoming_reliable_acknowledged, sizeof( int ));
	FS_Read( cls.demoplayfile, &incoming_reliable_sequence, sizeof( int ));
	FS_Read( cls.demoplayfile, &outgoing_sequence, sizeof( int ));
	FS_Read( cls.demoplayfile, &reliable_sequence, sizeof( int ));
	FS_Read( cls.demoplayfile, &last_reliable_sequence, sizeof( int ));

	if( discard )
		return;

	cls.netchan.incoming_sequence = incoming_sequence;
	cls.netchan.incoming_acknowledged = incoming_acknowledged;
	cls.netchan.incoming_reliable_acknowledged = incoming_reliable_acknowledged;
	cls.netchan.incoming_reliable_sequence = incoming_reliable_sequence;
	cls.netchan.outgoing_sequence = outgoing_sequence;
	cls.netchan.reliable_sequence = reliable_sequence;
	cls.netchan.last_reliable_sequence = last_reliable_sequence;
}

/*
=================
CL_DemoMoveToNextSection

returns true on success, false on failure
g-cont. probably captain obvious mode is ON
=================
*/
static qboolean CL_DemoMoveToNextSection( void )
{
	if( ++demo.entryIndex >= demo.directory.numentries )
	{
		// done
		CL_DemoFinished();
		return false;
	}

	// switch to next section, we got a dem_stop
	demo.entry = &demo.directory.entries[demo.entryIndex];

	// ready to continue reading, reset clock.
	FS_Seek( cls.demoplayfile, demo.entry->offset, SEEK_SET );

	// time is now relative to this chunk's clock.
	demo.starttime = CL_GetDemoPlaybackClock();
	demo.framecount = 0;
	demo.readahead = false;

	return true;
}

static qboolean CL_ReadRawNetworkData( byte *buffer, size_t *length )
{
	int msglen = 0;

	*length = 0; // assume we fail
	FS_Read( cls.demoplayfile, &msglen, sizeof( int ));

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

static qboolean CL_ParseDemoHeader( const char *callee, const char *filename, file_t *f, demoheader_t *hdr, int32_t *numentries )
{
	if( FS_Read( f, hdr, sizeof( *hdr )) != sizeof( *hdr ) || hdr->id != IDEMOHEADER )
	{
		Con_Printf( S_ERROR "%s: %s is not in supported format or not a demo file\n", callee, filename );
		return false;
	}

	// force null terminate strings
	hdr->mapname[sizeof( hdr->mapname ) - 1] = 0;
	hdr->comment[sizeof( hdr->comment ) - 1] = 0;
	hdr->gamedir[sizeof( hdr->gamedir ) - 1] = 0;

	if( hdr->dem_protocol != DEMO_PROTOCOL )
	{
		Con_Printf( S_ERROR "%s: demo protocol outdated (%i should be %i)\n",
			callee, hdr->dem_protocol, DEMO_PROTOCOL );
		return false;
	}

	if( hdr->net_protocol != PROTOCOL_VERSION
		&& hdr->net_protocol != PROTOCOL_GOLDSRC_STEAM_VERSION_DEMO
		&& hdr->net_protocol != PROTOCOL_GOLDSRC_WON46_VERSION
		&& hdr->net_protocol != PROTOCOL_GOLDSRC_WON45_VERSION )
	{
		Con_Printf( S_ERROR "%s: net protocol outdated (%i should be %i, %i, %i or %i)\n", callee, hdr->net_protocol, PROTOCOL_VERSION, PROTOCOL_GOLDSRC_STEAM_VERSION, PROTOCOL_GOLDSRC_WON46_VERSION, PROTOCOL_GOLDSRC_WON45_VERSION );
		return false;
	}

	if( FS_Seek( f, hdr->directory_offset, SEEK_SET ) < 0
		|| FS_Read( f, numentries, sizeof( *numentries )) != sizeof( *numentries ))
	{
		Con_Printf( S_ERROR "%s: can't find directory offset in %s, demo file corrupted\n",
			callee, filename );
		return false;
	}

	if(( *numentries < 1 ) || ( *numentries > 1024 ))
	{
		Con_Printf( S_ERROR "%s: demo have bogus # of directory entries: %i\n",
			callee, *numentries );
		return false;
	}

	return true;
}

static qboolean DEM_Xash_CanHandle( file_t *file )
{
	int ident;

	if( FS_Read( file, &ident, sizeof( ident )) != sizeof( ident ))
		return false;

	return ident == IDEMOHEADER;
}

static void DEM_Xash_StopPlayback( void )
{
	if( demo.directory.entries != NULL )
		Mem_Free( demo.directory.entries );

	demo.directory.numentries = 0;
	demo.directory.entries = NULL;
	demo.header.host_fps = 0.0;
	demo.entry = NULL;
	demo.framecount = 0;
	demo.readahead = false;
}

static qboolean DEM_Xash_StartPlayback( file_t *file )
{
	// read in the demo header
	if( !CL_ParseDemoHeader( Cmd_Argv( 0 ), cls.demoname, file, &demo.header, &demo.directory.numentries ))
		return false;

	// allocate demo entries
	demo.directory.entries = Mem_Malloc( cls.mempool, sizeof( *demo.directory.entries ) * demo.directory.numentries );

	for( int i = 0; i < demo.directory.numentries; i++ )
	{
		demoentry_t *entry = &demo.directory.entries[i];

		if( FS_Read( file, entry, sizeof( *entry )) != sizeof( *entry ))
		{
			Con_Printf( S_ERROR "%s: demo entry %i of %s corrupted\n", Cmd_Argv( 0 ), i, cls.demoname );
			DEM_Xash_StopPlayback();
			return false;
		}

		entry->description[sizeof( entry->description ) - 1] = 0;
	}

	demo.entryIndex = 0;
	demo.entry = &demo.directory.entries[demo.entryIndex];

	FS_Seek( file, demo.entry->offset, SEEK_SET );

	CL_DemoStartPlayback( DEMO_XASH3D );

	demo.starttime = CL_GetDemoPlaybackClock(); // for determining whether to read another message
	memset( demo.cmds, 0, sizeof( demo.cmds ));
	demo.angle_position = 1;
	demo.has_lasttime = false;
	demo.framecount = 0;
	demo.readahead = false;

	// must be after DemoStartPlayback, as CL_Disconnect_f resets the protocol
	switch( demo.header.net_protocol )
	{
	case PROTOCOL_GOLDSRC_STEAM_VERSION_DEMO:
		cls.net_protocol = PROTO_GOLDSRC_STEAM;
		break;
	case PROTOCOL_GOLDSRC_WON46_VERSION:
		cls.net_protocol = PROTO_GOLDSRC_WON46;
		break;
	case PROTOCOL_GOLDSRC_WON45_VERSION:
		cls.net_protocol = PROTO_GOLDSRC_WON45;
		break;
	default:
		cls.net_protocol = PROTO_CURRENT;
		break;
	}

	// g-cont. is this need?
	Q_strncpy( cls.servername, cls.demoname, sizeof( cls.servername ));

	return true;
}

/*
=================
DEM_Xash_ReadMessage

reads demo data and write it to client
=================
*/
static qboolean DEM_Xash_ReadMessage( byte *buffer, size_t *length )
{
	size_t curpos = 0;
	qboolean swallowmessages = true;
	static int tdlastdemoframe = 0;
	byte *userbuf;
	int size = 0;
	byte cmd;

	if( !cls.demoplayfile )
	{
		CL_DemoCompleted();
		return false;
	}

	if( CL_DemoPaused( ))
	{
		demo.starttime += host.frametime;
		return false; // paused
	}

	if( cls.timedemo && host.framecount == cls.td_startframe + 1 )
		cls.td_starttime = host.realtime;

	do
	{
		qboolean bSkipMessage = false;

		if( !cls.demoplayfile )
			break;
		curpos = FS_Tell( cls.demoplayfile );

		if( !CL_ReadDemoCmdHeader( &cmd, &demo.timestamp ))
			return false;

		float fElapsedTime = CL_GetDemoPlaybackClock() - demo.starttime;
		if( !cls.timedemo )
			bSkipMessage = (( demo.timestamp - cl_serverframetime()) >= fElapsedTime ) ? true : false;

		// these come before the usercmd that's predicted from the last network message
		if( demo.readahead && cmd != dem_norewind && cmd != dem_read )
			bSkipMessage = false;

		if( cls.changelevel )
			demo.framecount = 1;

		// changelevel issues
		if( demo.framecount <= 2 && ( fElapsedTime - demo.timestamp ) > host.frametime )
			demo.starttime = CL_GetDemoPlaybackClock();

		// not ready for a message yet, put it back on the file.
		if( cmd != dem_norewind && cmd != dem_stop && bSkipMessage )
		{
			// never skip first message
			if( demo.framecount != 0 )
			{
				FS_Seek( cls.demoplayfile, curpos, SEEK_SET );
				return false; // not time yet.
			}
		}

		// COMMAND HANDLERS
		switch( cmd )
		{
		case dem_jumptime:
			demo.starttime = CL_GetDemoPlaybackClock();
			return false; // time is changed, skip frame
		case dem_stop:
			CL_DemoMoveToNextSection();
			return false; // header is ended, skip frame
		case dem_userdata:
			FS_Read( cls.demoplayfile, &size, sizeof( int ));

			if( size < 0 || size > MAX_INIT_MSG )
			{
				Con_Reportf( S_ERROR "Demo userdata size %i is invalid\n", size );
				CL_DemoCompleted();
				return false;
			}

			userbuf = Mem_Malloc( cls.mempool, size );
			FS_Read( cls.demoplayfile, userbuf, size );

			if( clgame.hInstance )
				clgame.dllFuncs.pfnDemo_ReadBuffer( size, userbuf );
			Mem_Free( userbuf );
			break;
		case dem_usercmd:
			CL_ReadDemoUserCmd( false );

			if( !cls.demoplayfile )
				return false;

			demo.readahead = false;

			if( !CL_DemoPredictUserCmd( demo.timestamp, demo.starttime ))
				return false;
			break;
		default:
			swallowmessages = false;
			break;
		}
	}
	while( swallowmessages );

	// If we are playing back a timedemo, and we've already passed on a
	//  frame update for this host_frame tag, then we'll just skip this message.
	if( cls.timedemo && ( tdlastdemoframe == host.framecount ))
	{
		FS_Seek( cls.demoplayfile, FS_Tell( cls.demoplayfile ) - 5, SEEK_SET );
		return false;
	}

	tdlastdemoframe = host.framecount;

	if( !cls.demoplayfile )
		return false;

	// if not on "LOADING" section, check a few things
	if( demo.entryIndex )
	{
		// We are now on the second frame of a new section,
		// if so, reset start time (unless in a timedemo)
		if( demo.framecount == 1 && !cls.timedemo )
		{
			// cheat by moving the relative start time forward.
			demo.starttime = CL_GetDemoPlaybackClock();
		}
	}

	demo.framecount++;
	CL_ReadDemoSequence( false );

	// the client predicted its next usercmd from this message, so read on up to it
	demo.readahead = true;

	return CL_ReadRawNetworkData( buffer, length );
}

static void CL_DemoFindInterpolatedViewAngles( float t, float *frac, demoangle_t **prev, demoangle_t **next )
{
	int i0, i1, imod;

	if( cls.timedemo )
		return;

	imod = demo.angle_position - 1;
	i0 = ( imod + 1 ) & ANGLE_MASK;
	i1 = ( imod + 0 ) & ANGLE_MASK;

	if( demo.cmds[i0].starttime >= t )
	{
		for( int i = 0; i < ANGLE_BACKUP - 2; i++ )
		{
			float at = demo.cmds[imod & ANGLE_MASK].starttime;
			if( at == 0.0f )
				break;

			if( at < t )
			{
				i0 = ( imod + 1 ) & ANGLE_MASK;
				i1 = ( imod + 0 ) & ANGLE_MASK;
				break;
			}
			imod--;
		}
	}

	*next = &demo.cmds[i0];
	*prev = &demo.cmds[i1];

	// avoid division by zero (probably this should never happens)
	if(( *prev )->starttime == ( *next )->starttime )
	{
		*prev = *next;
		*frac = 0.0f;
		return;
	}

	// time spans the two entries
	*frac = ( t - ( *prev )->starttime ) / (( *next )->starttime - ( *prev )->starttime );
	*frac = bound( 0.0f, *frac, 1.0f );
}

/*
==============
DEM_Xash_InterpolateAngles

We can predict or inpolate player movement with standed client code
but viewangles interpolate here
==============
*/
static void DEM_Xash_InterpolateAngles( void )
{
	demoangle_t *prev = NULL, *next = NULL;
	float frac = 0.0f;

	float curtime = ( CL_GetDemoPlaybackClock() - demo.starttime ) - host.frametime;
	if( curtime > demo.timestamp )
		curtime = demo.timestamp; // don't run too far

	CL_DemoFindInterpolatedViewAngles( curtime, &frac, &prev, &next );

	if( prev && next )
	{
		vec4_t q, q1, q2;

		AngleQuaternion( next->viewangles, q1, false );
		AngleQuaternion( prev->viewangles, q2, false );
		QuaternionSlerp( q2, q1, frac, q );
		QuaternionAngle( q, cl.viewangles );
	}
	else VectorCopy( cl.cmd.viewangles, cl.viewangles );
}

static double DEM_Xash_GetHostFPS( void )
{
	return demo.header.host_fps;
}

static qboolean DEM_Xash_HasUserCmds( void )
{
	return true;
}

static void DEM_Xash_ListDemo( file_t *f, const char *filename )
{
	demoheader_t hdr;
	int32_t num_entries;

	if( !CL_ParseDemoHeader( Cmd_Argv( 0 ), filename, f, &hdr, &num_entries ))
		return;

	Con_Printf( "Demo contents for %s:\n"
		"\tFormat: %s\n"
		"\tProtocol: %i net/%i demo\n"
		"\tFPS: %g\n"
		"\tMap: %s\n"
		"\tComment: %s\n"
		"\tGame: %s\n",
		filename, demo_handler_xash.name, hdr.net_protocol, hdr.dem_protocol, hdr.host_fps, hdr.mapname,
		hdr.comment, hdr.gamedir );

	for( int i = 0; i < num_entries; i++ )
	{
		demoentry_t entry;

		Con_Printf( "Demo entry #%i:\n", i );

		if( FS_Read( f, &entry, sizeof( entry )) != sizeof( entry ))
		{
			Con_Printf( S_ERROR "can't read demo entry\n" );
			return;
		}

		entry.description[sizeof( entry.description ) - 1] = 0;

		if( entry.entrytype == DEMO_STARTUP )
		{
			// startup entries don't have anything useful
			Con_Printf( "\tEntry type: " S_YELLOW "startup" S_DEFAULT "\n" );
		}
		else
		{
			Con_Printf( "\tEntry type: " S_GREEN "normal" S_DEFAULT " (%i)\n"
				"\tEntry playback time/frames: %.2f seconds/%i frames\n"
				"\tEntry flags: 0x%x\n"
				"\tEntry description: %s\n",
				entry.entrytype, entry.playback_time, entry.playback_frames,
				entry.flags, entry.description );
		}
	}
}

static qboolean DEM_Xash_GetComment( file_t *f, char *comment )
{
	demoheader_t demohdr;
	demodirectory_t directory;
	demoentry_t entry;
	float playtime = 0.0f;

	// read in the m_DemoHeader
	FS_Read( f, &demohdr, sizeof( demoheader_t ));

	if( demohdr.net_protocol != PROTOCOL_VERSION ||
		demohdr.dem_protocol != DEMO_PROTOCOL )
	{
		Q_strncpy( comment, "<invalid protocol>", MAX_STRING );
		return false;
	}

	// now read in the directory structure.
	FS_Seek( f, demohdr.directory_offset, SEEK_SET );
	FS_Read( f, &directory.numentries, sizeof( int ));

	if( directory.numentries < 1 || directory.numentries > 1024 )
	{
		Q_strncpy( comment, "<corrupted>", MAX_STRING );
		return false;
	}

	for( int i = 0; i < directory.numentries; i++ )
	{
		FS_Read( f, &entry, sizeof( demoentry_t ));
		playtime += entry.playback_time;
	}

	// split comment to sections
	Q_strncpy( comment, demohdr.mapname, CS_SIZE );
	Q_strncpy( comment + CS_SIZE, demohdr.comment, CS_SIZE );
	Q_snprintf( comment + CS_SIZE * 2, CS_TIME, "%g sec", playtime );

	return true;
}

const demo_handler_t demo_handler_xash =
{
	.name = "xash",

	.CanHandle = DEM_Xash_CanHandle,
	.StartPlayback = DEM_Xash_StartPlayback,
	.StopPlayback = DEM_Xash_StopPlayback,
	.ReadMessage = DEM_Xash_ReadMessage,
	.InterpolateAngles = DEM_Xash_InterpolateAngles,
	.GetHostFPS = DEM_Xash_GetHostFPS,
	.HasUserCmds = DEM_Xash_HasUserCmds,

	.ListDemo = DEM_Xash_ListDemo,
	.GetComment = DEM_Xash_GetComment,

#if XASH_DEPRECATED_DEMO_WRITER
	.StartRecord = DEM_Xash_StartRecord,
	.StopRecord = DEM_Xash_StopRecord,
	.WriteNetPacket = DEM_Xash_WriteNetPacket,
	.WriteUserCmd = DEM_Xash_WriteUserCmd,
	.WriteUserMessage = DEM_Xash_WriteUserMessage,
	.WriteJumpTime = DEM_Xash_WriteJumpTime,
#endif // XASH_DEPRECATED_DEMO_WRITER
};
