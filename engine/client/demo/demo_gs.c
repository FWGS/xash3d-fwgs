/*
demo_gs.c - GoldSrc demo record & playback
Copyright (C) 2025 Garey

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

#define GS_DEMO_PROTOCOL       5
#define GS_MAX_DIR_ENTRY_COUNT 1024

#define GS_DEMO_STARTUP 0 // this lump contains startup info needed to spawn into the server
#define GS_DEMO_NORMAL  1 // this lump contains playback info of messages, etc., needed during playback.

#define GS_CMD_NETMSG_STARTUP  0 // anything that isn't listed below is a network message
#define GS_CMD_NETMSG          1
#define GS_CMD_DEMO_START      2
#define GS_CMD_CONSOLE_COMMAND 3
#define GS_CMD_CLIENT_DATA     4
#define GS_CMD_NEXT_SECTION    5
#define GS_CMD_EVENT           6
#define GS_CMD_WEAPON_ANIM     7
#define GS_CMD_SOUND           8
#define GS_CMD_DEMO_BUFFER     9

#define GS_REFPARAMS_SIZE 200 // ref_params_t up to the first pointer
#define GS_MOVEVARS_SIZE  132 // movevars_t without Xash3D extensions
#define GS_STRINGCMD_SIZE 64

#define DEM_EXT_SIGNATURE LittleFourCC( 'F', 'W', 'G', 'S' )
#define DEM_EXT_VERSION   1

#define DEM_EXT_BUFFER_USERCMD 1

static const char gs_demo_signature[8] = "HLDEMO";

#pragma pack( push, 1 )
typedef struct
{
	char filestamp[8];
	int demo_protocol;
	int net_protocol;
	char mapname[260];
	char gamedir[260];
	uint32_t mapcrc;
	int directory_offset;
} gs_demoheader_t;

typedef struct
{
	int entrytype;
	char description[64];
	int flags;
	int cdtrack;
	float tracktime;
	int framecount;
	int offset;
	int length;
} gs_demoentry_t;

// demo_info_t from 32-bit GoldSrc, prepended to every network message
typedef struct
{
	float timestamp;
	byte refparams[GS_REFPARAMS_SIZE];
	int cmd_ptr; // unused 32-bit pointers
	int movevars_ptr;
	int viewport[4];
	int nextView;
	int onlyClientDraw;
	usercmd_t cmd;
	byte movevars[GS_MOVEVARS_SIZE];
	vec3_t view;
	int viewmodel;
} gs_demoinfo_t;

typedef struct
{
	int signature; // FWGS in little endian
	int version; // DEM_EXT_VERSION
	int size; // whole block, so a newer block can be skipped by an older reader
	int flags;
	float host_fps;
	char comment[64];
} gs_demoext_t;
#pragma pack( pop )

STATIC_CHECK_SIZEOF( gs_demoheader_t, 544, 544 );
STATIC_CHECK_SIZEOF( gs_demoentry_t, 92, 92 );
STATIC_CHECK_SIZEOF( gs_demoinfo_t, 436, 436 );
STATIC_CHECK_SIZEOF( gs_demoext_t, 84, 84 );
STATIC_ASSERT( offsetof( ref_params_t, cmd ) == GS_REFPARAMS_SIZE, "ref_params_t layout doesn't match GoldSrc" );
STATIC_ASSERT( offsetof( movevars_t, features ) == GS_MOVEVARS_SIZE, "movevars_t layout doesn't match GoldSrc" );
STATIC_CHECK_SIZEOF( usercmd_t, 52, 52 );
STATIC_CHECK_SIZEOF( event_args_t, 72, 72 );
STATIC_CHECK_SIZEOF( client_data_t, 32, 32 );

// private demo states
static struct
{
	gs_demoheader_t header;
	gs_demoentry_t *entry;
	gs_demoentry_t *entries;
	int numentries;
	int entryIndex;
	qboolean nodirectory; // demo wasn't finalized, sections follow each other
	int framecount;
	int startframe;
	double starttime;
	float timestamp;
	double fps;
	qboolean hasext;
	float ext_fps;
	char ext_comment[MAX_STRING];
	qboolean usercmds; // seen in the current section
	qboolean readahead; // a network message was read, read on to the usercmd that was created after it
	qboolean cmdread; // a usercmd was read, it's predicted before the next network message is read
} demo;

static double DEM_GS_DefaultFPS( void )
{
	double maxfps = fps_override.value ? MAX_FPS_HARD : MAX_FPS_SOFT;

	return host_maxfps.value ? bound( MIN_FPS, host_maxfps.value, maxfps ) : maxfps;
}

/*
=======================================================================

CLIENT SIDE DEMO RECORDING

=======================================================================
*/
static void DEM_GS_WriteDemoCmdHeader( byte cmd, file_t *file )
{
	// GoldSrc measures demo time in real time, so changelevels need no special handling.
	// The spooled startup messages are written before the demo clock starts
	float dt = file != cls.demorecfile ? 0.0f : (float)( host.realtime - demo.starttime );
	int frame = file != cls.demorecfile ? 0 : host.framecount - demo.startframe;

	FS_Write( file, &cmd, sizeof( cmd ));
	FS_Write( file, &dt, sizeof( dt ));
	FS_Write( file, &frame, sizeof( frame ));
}

static void DEM_GS_WriteNetPacket( file_t *file, int start, sizebuf_t *msg )
{
	const ref_params_t *rp = V_RefParams();
	gs_demoinfo_t info = { 0 };

	int swlen = MSG_GetNumBytesWritten( msg ) - start;
	if( swlen <= 0 )
		return;

	DEM_GS_WriteDemoCmdHeader(( cls.state != ca_active ) ? GS_CMD_NETMSG_STARTUP : GS_CMD_NETMSG, file );

	info.timestamp = file != cls.demorecfile ? 0.0f : (float)( host.realtime - demo.starttime );
	memcpy( info.refparams, rp, sizeof( info.refparams ));
	memcpy( info.viewport, rp->viewport, sizeof( info.viewport ));
	info.nextView = rp->nextView;
	info.onlyClientDraw = rp->onlyClientDraw;
	info.cmd = cl.cmd;
	memcpy( info.movevars, &clgame.movevars, sizeof( info.movevars ));
	VectorCopy( cl.local.lastorigin, info.view ); // TODO: not sure if GoldSrc stores the same origin here
	info.viewmodel = cl.local.viewmodel;
	FS_Write( file, &info, sizeof( info ));

	FS_Write( file, &cls.netchan.incoming_sequence, sizeof( int ));
	FS_Write( file, &cls.netchan.incoming_acknowledged, sizeof( int ));
	FS_Write( file, &cls.netchan.incoming_reliable_acknowledged, sizeof( int ));
	FS_Write( file, &cls.netchan.incoming_reliable_sequence, sizeof( int ));
	FS_Write( file, &cls.netchan.outgoing_sequence, sizeof( int ));
	FS_Write( file, &cls.netchan.reliable_sequence, sizeof( int ));
	FS_Write( file, &cls.netchan.last_reliable_sequence, sizeof( int ));

	FS_Write( file, &swlen, sizeof( int ));
	FS_Write( file, MSG_GetData( msg ) + start, swlen );
}

static void DEM_GS_WriteClientData( const client_data_t *cdata )
{
	if( cls.demowaiting || !cls.demorecfile )
		return;

	DEM_GS_WriteDemoCmdHeader( GS_CMD_CLIENT_DATA, cls.demorecfile );
	FS_Write( cls.demorecfile, cdata, sizeof( *cdata ));
}

static void DEM_GS_WriteAnim( int anim, int body )
{
	if( cls.demowaiting || !cls.demorecfile )
		return;

	DEM_GS_WriteDemoCmdHeader( GS_CMD_WEAPON_ANIM, cls.demorecfile );
	FS_Write( cls.demorecfile, &anim, sizeof( anim ));
	FS_Write( cls.demorecfile, &body, sizeof( body ));
}

static void DEM_GS_WriteEvent( int flags, int idx, float delay, const event_args_t *args )
{
	if( cls.demowaiting || !cls.demorecfile )
		return;

	DEM_GS_WriteDemoCmdHeader( GS_CMD_EVENT, cls.demorecfile );
	FS_Write( cls.demorecfile, &flags, sizeof( flags ));
	FS_Write( cls.demorecfile, &idx, sizeof( idx ));
	FS_Write( cls.demorecfile, &delay, sizeof( delay ));
	FS_Write( cls.demorecfile, args, sizeof( *args ));
}

static void DEM_GS_WriteSound( int channel, const char *sample, float vol, float attn, int flags, int pitch )
{
	if( cls.demowaiting || !cls.demorecfile )
		return;

	int len = Q_strlen( sample );

	DEM_GS_WriteDemoCmdHeader( GS_CMD_SOUND, cls.demorecfile );
	FS_Write( cls.demorecfile, &channel, sizeof( channel ));
	FS_Write( cls.demorecfile, &len, sizeof( len ));
	FS_Write( cls.demorecfile, sample, len );
	FS_Write( cls.demorecfile, &attn, sizeof( attn ));
	FS_Write( cls.demorecfile, &vol, sizeof( vol ));
	FS_Write( cls.demorecfile, &flags, sizeof( flags ));
	FS_Write( cls.demorecfile, &pitch, sizeof( pitch ));
}

static void DEM_GS_WriteStringCmd( const char *cmdname )
{
	char command[GS_STRINGCMD_SIZE] = { 0 };

	if( cls.demowaiting || !cls.demorecfile )
		return;

	Q_strncpy( command, cmdname, sizeof( command ));

	DEM_GS_WriteDemoCmdHeader( GS_CMD_CONSOLE_COMMAND, cls.demorecfile );
	FS_Write( cls.demorecfile, command, sizeof( command ));
}

static void DEM_GS_WriteUserMessage( int size, byte *buffer )
{
	if( cls.demowaiting || !cls.demorecfile || !buffer || size <= 0 )
		return;

	DEM_GS_WriteDemoCmdHeader( GS_CMD_DEMO_BUFFER, cls.demorecfile );
	FS_Write( cls.demorecfile, &size, sizeof( size ));
	FS_Write( cls.demorecfile, buffer, size );
}

static void DEM_GS_WriteUserCmd( int sequence, const usercmd_t *cmd )
{
	const usercmd_t nullcmd = { 0 };
	sizebuf_t buf;
	byte data[1024];

	MSG_Init( &buf, "UserCmd", data, sizeof( data ));
	MSG_WriteLong( &buf, DEM_EXT_SIGNATURE );
	MSG_WriteLong( &buf, DEM_EXT_BUFFER_USERCMD );
	MSG_WriteLong( &buf, sequence );
	MSG_WriteLong( &buf, sequence & CL_UPDATE_MASK );
	MSG_WriteDeltaUsercmd( &buf, &nullcmd, cmd );

	DEM_GS_WriteUserMessage( MSG_GetNumBytesWritten( &buf ), data );
}

static qboolean DEM_GS_CanRecord( void )
{
	// Xash3D protocol in GoldSrc container can only be played back by Xash3D
	switch( cls.net_protocol )
	{
	case PROTO_CURRENT:
	case PROTO_GOLDSRC_STEAM:
	case PROTO_GOLDSRC_WON46:
	case PROTO_GOLDSRC_WON45:
		return true;
	default:
		Con_Printf( S_ERROR "%s demos can't be recorded with this protocol\n", demo_handler_gs.name );
		return false;
	}
}

static void DEM_GS_StartRecord( file_t *file, file_t *header )
{
	memset( &demo.header, 0, sizeof( demo.header ));
	memcpy( demo.header.filestamp, gs_demo_signature, sizeof( demo.header.filestamp ));
	demo.header.demo_protocol = GS_DEMO_PROTOCOL;
	demo.header.net_protocol = CL_GetProtocolVersion( cls.net_protocol );

	Q_strncpy( demo.header.mapname, clgame.mapname, sizeof( demo.header.mapname ));
	Q_strncpy( demo.header.gamedir, FS_Gamedir(), sizeof( demo.header.gamedir ));

	// cl.worldmapCRC is a dummy value in singleplayer
	char mapfile[MAX_QPATH];
	Q_snprintf( mapfile, sizeof( mapfile ), "maps/%s.bsp", clgame.mapname );
	if( !CRC32_MapFile( &demo.header.mapcrc, mapfile, true ))
		demo.header.mapcrc = 0;
	// converted demos keep the framerate of the source demo
	demo.fps = CL_IsConvertingDemo() ? DEM_GetHostFPS() : DEM_GS_DefaultFPS();
	Q_strncpy( demo.ext_comment, clgame.maptitle, sizeof( demo.ext_comment ));

	// directory offset is written when recording is finished
	FS_Write( file, &demo.header, sizeof( demo.header ));

	demo.numentries = 2;
	demo.entries = Mem_Calloc( cls.mempool, sizeof( *demo.entries ) * demo.numentries );

	demo.entry = &demo.entries[0];
	Q_strncpy( demo.entry->description, "LOADING", sizeof( demo.entry->description ));
	demo.entry->entrytype = GS_DEMO_STARTUP;
	demo.entry->cdtrack = -1;
	demo.entry->offset = FS_Tell( file );

	// finish off the startup info and copy the stuff we cached from the server
	DEM_GS_WriteDemoCmdHeader( GS_CMD_NEXT_SECTION, header );
	FS_Flush( header );

	int copysize, savepos;
	copysize = savepos = FS_Tell( header );
	FS_Seek( header, 0, SEEK_SET );
	FS_FileCopy( file, header, copysize );

	// jump back to end, in case we record another demo for this session
	FS_Seek( header, savepos, SEEK_SET );

	demo.entry->length = FS_Tell( file ) - demo.entry->offset;

	demo.starttime = host.realtime;
	demo.startframe = host.framecount;
	demo.framecount = 0;

	demo.entry = &demo.entries[1];
	Q_strncpy( demo.entry->description, "PLAYBACK", sizeof( demo.entry->description ));
	demo.entry->entrytype = GS_DEMO_NORMAL;
	demo.entry->cdtrack = -1;
	demo.entry->offset = FS_Tell( file );

	DEM_GS_WriteDemoCmdHeader( GS_CMD_DEMO_START, file );
}

static void DEM_GS_WriteExtension( file_t *file )
{
	gs_demoext_t ext = { 0 };

	ext.signature = DEM_EXT_SIGNATURE;
	ext.version = DEM_EXT_VERSION;
	ext.size = sizeof( ext );
	ext.host_fps = demo.fps;
	Q_strncpy( ext.comment, demo.ext_comment, sizeof( ext.comment ));

	FS_Write( file, &ext, sizeof( ext ));
}

static void DEM_GS_StopRecord( file_t *file )
{
	DEM_GS_WriteDemoCmdHeader( GS_CMD_NEXT_SECTION, file );

	int curpos = FS_Tell( file );
	demo.entry->length = curpos - demo.entry->offset;
	demo.entry->tracktime = host.realtime - demo.starttime;
	demo.entry->framecount = host.framecount - demo.startframe;

	// now write out the directory and free it and touch up the demo header
	FS_Write( file, &demo.numentries, sizeof( int ));
	FS_Write( file, demo.entries, sizeof( *demo.entries ) * demo.numentries );
	DEM_GS_WriteExtension( file );

	Mem_Free( demo.entries );
	demo.entries = NULL;
	demo.entry = NULL;
	demo.numentries = 0;

	demo.header.directory_offset = curpos;
	FS_Seek( file, 0, SEEK_SET );
	FS_Write( file, &demo.header, sizeof( demo.header ));
}

/*
=======================================================================

CLIENT SIDE DEMO PLAYBACK

=======================================================================
*/
static qboolean DEM_GS_ReadHeader( file_t *file, gs_demoheader_t *hdr )
{
	if( FS_Read( file, hdr, sizeof( *hdr )) != sizeof( *hdr ))
		return false;

	if( memcmp( hdr->filestamp, gs_demo_signature, sizeof( hdr->filestamp )))
		return false;

	hdr->mapname[sizeof( hdr->mapname ) - 1] = 0;
	hdr->gamedir[sizeof( hdr->gamedir ) - 1] = 0;

	return true;
}

static qboolean DEM_GS_IsKnownNetProtocol( int net_protocol )
{
	switch( net_protocol )
	{
	case PROTOCOL_VERSION:
	case PROTOCOL_GOLDSRC_STEAM_VERSION:
	case PROTOCOL_GOLDSRC_WON46_VERSION:
	case PROTOCOL_GOLDSRC_WON45_VERSION:
		return true;
	}

	return false;
}

static qboolean DEM_GS_CheckProtocol( const char *callee, const char *filename, const gs_demoheader_t *hdr )
{
	if( hdr->demo_protocol != GS_DEMO_PROTOCOL )
	{
		Con_Printf( S_ERROR "%s: %s has unsupported demo protocol %i (should be %i)\n",
			callee, filename, hdr->demo_protocol, GS_DEMO_PROTOCOL );
		return false;
	}

	if( !DEM_GS_IsKnownNetProtocol( hdr->net_protocol ))
	{
		Con_Printf( S_ERROR "%s: %s has unsupported net protocol %i (should be %i, %i, %i or %i)\n", callee, filename, hdr->net_protocol, PROTOCOL_GOLDSRC_STEAM_VERSION, PROTOCOL_GOLDSRC_WON46_VERSION, PROTOCOL_GOLDSRC_WON45_VERSION, PROTOCOL_VERSION );
		return false;
	}

	return true;
}

static int DEM_GS_ReadDirectory( file_t *file, const gs_demoheader_t *hdr, gs_demoentry_t **entries )
{
	int count;

	if( hdr->directory_offset < (int)sizeof( *hdr ))
		return 0;

	if( FS_Seek( file, hdr->directory_offset, SEEK_SET ) < 0 )
		return 0;

	if( FS_Read( file, &count, sizeof( count )) != sizeof( count ))
		return 0;

	if( count < 1 || count > GS_MAX_DIR_ENTRY_COUNT )
		return 0;

	*entries = Mem_Malloc( cls.mempool, sizeof( **entries ) * count );

	if( FS_Read( file, *entries, sizeof( **entries ) * count ) != sizeof( **entries ) * count )
	{
		Mem_Free( *entries );
		*entries = NULL;
		return 0;
	}

	for( int i = 0; i < count; i++ )
		( *entries )[i].description[sizeof(( *entries )[i].description ) - 1] = 0;

	return count;
}

/*
=================
DEM_GS_ReadExtension

Reads the Xash3D block that follows the directory, absent or unreadable is not an error
=================
*/
static qboolean DEM_GS_ReadExtension( file_t *file, const gs_demoheader_t *hdr, int numentries, gs_demoext_t *ext )
{
	int offset = hdr->directory_offset + (int)sizeof( int ) + numentries * (int)sizeof( gs_demoentry_t );

	if( hdr->directory_offset < (int)sizeof( *hdr ) || numentries < 1 )
		return false;

	if( FS_Seek( file, offset, SEEK_SET ) < 0 )
		return false;

	if( FS_Read( file, ext, sizeof( *ext )) != sizeof( *ext ))
		return false;

	if( ext->signature != DEM_EXT_SIGNATURE )
		return false;

	if( ext->version != DEM_EXT_VERSION )
	{
		Con_Reportf( S_WARN "unsupported Xash3D demo extension version %i\n", ext->version );
		return false;
	}

	ext->comment[sizeof( ext->comment ) - 1] = '\0';

	return true;
}

static qboolean DEM_GS_CanHandle( file_t *file )
{
	gs_demoheader_t hdr;

	return DEM_GS_ReadHeader( file, &hdr );
}

static void DEM_GS_StopPlayback( void )
{
	if( demo.entries )
		Mem_Free( demo.entries );

	demo.entries = NULL;
	demo.entry = NULL;
	demo.numentries = 0;
	demo.framecount = 0;
	demo.hasext = false;
	demo.ext_fps = 0.0f;
	demo.ext_comment[0] = '\0';
	demo.usercmds = false;
	demo.readahead = false;
	demo.cmdread = false;
}

static qboolean DEM_GS_StartPlayback( file_t *file )
{
	if( !DEM_GS_ReadHeader( file, &demo.header ))
		return false;

	if( !DEM_GS_CheckProtocol( Cmd_Argv( 0 ), cls.demoname, &demo.header ))
		return false;

	// GoldSrc never fills it in
	if( demo.header.mapcrc != 0 )
	{
		char mapfile[MAX_QPATH];
		uint32_t mapcrc;

		Q_snprintf( mapfile, sizeof( mapfile ), "maps/%s.bsp", demo.header.mapname );
		if( CRC32_MapFile( &mapcrc, mapfile, true ) && mapcrc != demo.header.mapcrc )
			Con_Printf( S_WARN "%s was recorded on a different version of %s, playback may go out of sync\n", cls.demoname, demo.header.mapname );
	}

	demo.numentries = DEM_GS_ReadDirectory( file, &demo.header, &demo.entries );
	demo.nodirectory = demo.numentries == 0;

	if( demo.nodirectory )
	{
		// client probably crashed before the directory was written,
		// but sections follow each other, so it still can be played
		Con_Printf( S_WARN "%s has no directory, playing it sequentially\n", cls.demoname );
		demo.numentries = 1;
		demo.entries = Mem_Calloc( cls.mempool, sizeof( *demo.entries ));
		demo.entries[0].offset = sizeof( demo.header );
	}

	demo.hasext = false;

	if( !demo.nodirectory )
	{
		gs_demoext_t ext;

		if( DEM_GS_ReadExtension( file, &demo.header, demo.numentries, &ext ))
		{
			demo.hasext = true;
			demo.ext_fps = ext.host_fps;
			Q_strncpy( demo.ext_comment, ext.comment, sizeof( demo.ext_comment ));
		}
	}

	demo.entryIndex = 0;
	demo.entry = &demo.entries[0];
	FS_Seek( file, demo.entry->offset, SEEK_SET );

	CL_DemoStartPlayback( DEMO_GOLDSRC );

	demo.starttime = CL_GetDemoPlaybackClock();
	demo.framecount = 0;
	demo.usercmds = false;
	demo.readahead = false;
	demo.cmdread = false;
	// a per message frametime overrides this, HLTV and converted demos record neither
	demo.fps = demo.hasext && demo.ext_fps > 0.0f ? demo.ext_fps : DEM_GS_DefaultFPS();

	// must be after DemoStartPlayback, as CL_Disconnect_f resets the protocol
	switch( demo.header.net_protocol )
	{
	case PROTOCOL_VERSION:
		cls.net_protocol = PROTO_CURRENT;
		break;
	case PROTOCOL_GOLDSRC_WON46_VERSION:
		cls.net_protocol = PROTO_GOLDSRC_WON46;
		break;
	case PROTOCOL_GOLDSRC_WON45_VERSION:
		cls.net_protocol = PROTO_GOLDSRC_WON45;
		break;
	default:
		cls.net_protocol = PROTO_GOLDSRC_STEAM;
		break;
	}

	Q_strncpy( cls.servername, cls.demoname, sizeof( cls.servername ));

	return true;
}

static qboolean DEM_GS_Read( void *buf, size_t size )
{
	// FS_Read returns 1 for empty reads
	if( size == 0 || FS_Read( cls.demoplayfile, buf, size ) == size )
		return true;

	Con_Printf( S_ERROR "Unexpected end of demo, file offset = %d\n", (int)FS_Tell( cls.demoplayfile ));
	CL_DemoCompleted();
	return false;
}

static qboolean DEM_GS_ReadDemoCmdHeader( byte *cmd, float *dt )
{
	int frame;

	if( FS_Read( cls.demoplayfile, cmd, sizeof( *cmd )) != sizeof( *cmd ))
	{
		// unfinalized demo without directory ends here
		CL_DemoFinished();
		return false;
	}

	if( !DEM_GS_Read( dt, sizeof( *dt )))
		return false;

	return DEM_GS_Read( &frame, sizeof( frame ));
}

static void DEM_GS_MoveToNextSection( void )
{
	if( !demo.nodirectory )
	{
		if( ++demo.entryIndex >= demo.numentries )
		{
			// done
			CL_DemoFinished();
			return;
		}

		// switch to next section, we got a dem_stop
		demo.entry = &demo.entries[demo.entryIndex];

		// ready to continue reading, reset clock.
		FS_Seek( cls.demoplayfile, demo.entry->offset, SEEK_SET );
	}
	else demo.entryIndex++;

	// time is now relative to this chunk's clock.
	demo.starttime = CL_GetDemoPlaybackClock();
	demo.framecount = 0;
	demo.usercmds = false;
	demo.readahead = false;
	demo.cmdread = false;
}

static qboolean DEM_GS_ReadNetPacket( byte *buffer, size_t *length )
{
	gs_demoinfo_t info;
	float frametime;
	int seq[7];
	int msglen;

	if( !DEM_GS_Read( &info, sizeof( info )) || !DEM_GS_Read( seq, sizeof( seq )) || !DEM_GS_Read( &msglen, sizeof( msglen )))
		return false;

	// HLTV leaves demo info empty
	memcpy( &frametime, info.refparams + offsetof( ref_params_t, frametime ), sizeof( frametime ));
	if( frametime > 0.0f )
	{
		demo.fps = 1.0 / frametime;
		cl.cmd = info.cmd;
		memcpy( &clgame.movevars, info.movevars, sizeof( info.movevars ));
		clgame.movevars.skyName[sizeof( clgame.movevars.skyName ) - 1] = 0;
		VectorCopy( info.view, cl.local.lastorigin );
		cl.local.viewmodel = info.viewmodel;
	}

	cls.netchan.incoming_sequence = seq[0];
	cls.netchan.incoming_acknowledged = seq[1];
	cls.netchan.incoming_reliable_acknowledged = seq[2];
	cls.netchan.incoming_reliable_sequence = seq[3];
	cls.netchan.outgoing_sequence = seq[4];
	cls.netchan.reliable_sequence = seq[5];
	cls.netchan.last_reliable_sequence = seq[6];

	if( msglen < 0 || msglen > MAX_INIT_MSG )
	{
		Con_Reportf( S_ERROR "Demo message length %i is invalid\n", msglen );
		CL_DemoCompleted();
		return false;
	}

	if( !DEM_GS_Read( buffer, msglen ))
		return false;

	cls.netchan.last_received = host.realtime;
	cls.netchan.total_received += msglen;
	*length = msglen;

	if( cls.state != ca_active )
		Cbuf_Execute();

	return true;
}

static qboolean DEM_GS_ReadClientData( void )
{
	client_data_t cdat;

	if( !DEM_GS_Read( &cdat, sizeof( cdat )))
		return false;

	// recorded before client.dll modified it, it's passed to client.dll again in CL_UpdateClientData
	VectorCopy( cdat.viewangles, cl.viewangles );
	cl.local.scr_fov = cdat.fov;

	return true;
}

static qboolean DEM_GS_ReadAnim( void )
{
	int anim, body;

	if( !DEM_GS_Read( &anim, sizeof( anim )) || !DEM_GS_Read( &body, sizeof( body )))
		return false;

	// client.dll plays it again when it predicts the weapons from the usercmds
	if( demo.usercmds && cl_lw.value )
		return true;

	CL_WeaponAnim( anim, body );
	return true;
}

static qboolean DEM_GS_ReadEvent( void )
{
	event_args_t args;
	int flags, idx;
	float delay;

	if( !DEM_GS_Read( &flags, sizeof( flags )) || !DEM_GS_Read( &idx, sizeof( idx ))
		|| !DEM_GS_Read( &delay, sizeof( delay )) || !DEM_GS_Read( &args, sizeof( args )))
		return false;

	if( idx < 1 || idx >= MAX_EVENTS )
	{
		Con_Reportf( S_ERROR "%s: invalid event index %i\n", __func__, idx );
		return true;
	}

	// client.dll plays it again when it predicts the weapons from the usercmds
	if( demo.usercmds && cl_lw.value )
		return true;

	CL_QueueEvent( flags, idx, delay, &args );
	return true;
}

static qboolean DEM_GS_ReadSound( void )
{
	char sample[MAX_QPATH];
	int channel, len, flags, pitch;
	float attn, vol;

	if( !DEM_GS_Read( &channel, sizeof( channel )) || !DEM_GS_Read( &len, sizeof( len )))
		return false;

	if( len < 0 || len >= sizeof( sample ))
	{
		Con_Reportf( S_ERROR "%s: invalid sample name length %i\n", __func__, len );
		CL_DemoCompleted();
		return false;
	}

	if( !DEM_GS_Read( sample, len ))
		return false;

	sample[len] = 0;

	if( !DEM_GS_Read( &attn, sizeof( attn )) || !DEM_GS_Read( &vol, sizeof( vol ))
		|| !DEM_GS_Read( &flags, sizeof( flags )) || !DEM_GS_Read( &pitch, sizeof( pitch )))
		return false;

	// prediction plays the movement sounds again
	if( CL_IsPredicted( ))
		return true;

	S_StartSound( NULL, cl.playernum + 1, channel, S_RegisterSound( sample ), vol, attn, pitch, flags );
	return true;
}

static qboolean DEM_GS_ReadStringCmd( void )
{
	char cmd[GS_STRINGCMD_SIZE];

	if( !DEM_GS_Read( cmd, sizeof( cmd )))
		return false;

	cmd[sizeof( cmd ) - 1] = 0;

	// GoldSrc only records client.dll commands, so don't let the demo run anything else
	const cmd_t *pcmd = Cmd_Exists( cmd );

	if( !pcmd || !FBitSet( Cmd_GetFlags( pcmd ), CMD_CLIENTDLL ))
	{
		Con_Reportf( S_WARN "%s: ignoring \"%s\" command\n", __func__, cmd );
		return true;
	}

	Cbuf_AddFilteredText( cmd );
	Cbuf_AddFilteredText( "\n" );
	return true;
}

static void DEM_GS_ReadUserCmd( sizebuf_t *msg )
{
	const usercmd_t nullcmd = { 0 };
	usercmd_t cmd;

	int outgoing_sequence = MSG_ReadLong( msg );
	int cmdnumber = MSG_ReadLong( msg );
	MSG_ReadDeltaUsercmd( msg, &nullcmd, &cmd );

	if( MSG_CheckOverflow( msg ))
	{
		Con_Reportf( S_ERROR "%s: usercmd buffer is truncated\n", __func__ );
		return;
	}

	runcmd_t *pcmd = &cl.commands[cmdnumber & CL_UPDATE_MASK];
	pcmd->processedfuncs = false;
	pcmd->senttime = 0.0f;
	pcmd->receivedtime = 0.1f;
	pcmd->frame_lerp = 0.1f;
	pcmd->heldback = false;
	pcmd->sendsize = 1;
	pcmd->cmd = cmd;

	cls.netchan.outgoing_sequence = outgoing_sequence;
	cl.cmd = cmd;
	demo.usercmds = true;
	demo.cmdread = true;

	CL_WriteDemoUserCmd( outgoing_sequence, &cmd );
}

/*
====================
DEM_GS_ReadEngineBuffer

returns false for demo buffers that belong to client.dll
====================
*/
static qboolean DEM_GS_ReadEngineBuffer( byte *buffer, int size )
{
	sizebuf_t msg;

	if( size < (int)( sizeof( int ) * 2 ))
		return false;

	MSG_Init( &msg, "DemoBuffer", buffer, size );

	if( (uint32_t)MSG_ReadLong( &msg ) != DEM_EXT_SIGNATURE )
		return false;

	int type = MSG_ReadLong( &msg );

	switch( type )
	{
	case DEM_EXT_BUFFER_USERCMD:
		DEM_GS_ReadUserCmd( &msg );
		break;
	default:
		Con_Reportf( S_WARN "%s: unknown demo buffer type %i\n", __func__, type );
		break;
	}

	return true;
}

static qboolean DEM_GS_ReadClientDLLData( void )
{
	int size;

	if( !DEM_GS_Read( &size, sizeof( size )))
		return false;

	if( size < 0 || size > MAX_INIT_MSG )
	{
		Con_Reportf( S_ERROR "Demo userdata size %i is invalid\n", size );
		CL_DemoCompleted();
		return false;
	}

	if( size == 0 )
		return true;

	byte *buf = Mem_Malloc( cls.mempool, size );

	if( !DEM_GS_Read( buf, size ))
	{
		Mem_Free( buf );
		return false;
	}

	if( !DEM_GS_ReadEngineBuffer( buf, size ) && clgame.hInstance )
		clgame.dllFuncs.pfnDemo_ReadBuffer( size, buf );

	Mem_Free( buf );
	return true;
}

static qboolean DEM_GS_ReadMessage( byte *buffer, size_t *length )
{
	qboolean swallowmessages = true;
	qboolean success = true;
	size_t curpos;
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

	do
	{
		curpos = FS_Tell( cls.demoplayfile );

		if( !DEM_GS_ReadDemoCmdHeader( &cmd, &demo.timestamp ))
			return false;

		float fElapsedTime = CL_GetDemoPlaybackClock() - demo.starttime;
		qboolean bSkipMessage = !cls.timedemo && demo.timestamp > fElapsedTime;
		qboolean netmsg = cmd == GS_CMD_NETMSG_STARTUP || cmd == GS_CMD_NETMSG || cmd > GS_CMD_DEMO_BUFFER;

		// these come before the usercmd that's predicted from the last network message
		if( demo.readahead && !netmsg )
			bSkipMessage = false;

		// changelevel issues
		if( demo.framecount <= 2 && ( fElapsedTime - demo.timestamp ) > host.frametime )
			demo.starttime = CL_GetDemoPlaybackClock();

		// not ready for a message yet, put it back on the file.
		if( cmd != GS_CMD_NETMSG_STARTUP && cmd != GS_CMD_DEMO_START && cmd != GS_CMD_NEXT_SECTION && bSkipMessage )
		{
			// never skip first message
			if( demo.framecount != 0 )
			{
				FS_Seek( cls.demoplayfile, curpos, SEEK_SET );
				return false; // not time yet.
			}
		}

		switch( cmd )
		{
		case GS_CMD_DEMO_START:
			break;
		case GS_CMD_CONSOLE_COMMAND:
			success = DEM_GS_ReadStringCmd();
			break;
		case GS_CMD_CLIENT_DATA:
			success = DEM_GS_ReadClientData();
			break;
		case GS_CMD_NEXT_SECTION:
			DEM_GS_MoveToNextSection();
			return false; // header is ended, skip frame
		case GS_CMD_EVENT:
			success = DEM_GS_ReadEvent();
			break;
		case GS_CMD_WEAPON_ANIM:
			success = DEM_GS_ReadAnim();
			break;
		case GS_CMD_SOUND:
			success = DEM_GS_ReadSound();
			break;
		case GS_CMD_DEMO_BUFFER:
			success = DEM_GS_ReadClientDLLData();
			break;
		default:
			swallowmessages = false;
			break;
		}

		if( !success )
			return false;

		// predict the usercmd before reading the next network message, as the client did
		if( demo.cmdread )
		{
			demo.cmdread = false;
			demo.readahead = false;
			return false;
		}
	}
	while( swallowmessages );

	// If we are playing back a timedemo, and we've already passed on a
	//  frame update for this host_frame tag, then we'll just skip this message.
	if( cls.timedemo && cls.td_lastframe == host.framecount )
	{
		FS_Seek( cls.demoplayfile, curpos, SEEK_SET );
		return false;
	}

	cls.td_lastframe = host.framecount;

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

	// the client predicted its next usercmd from this message, so read on up to it
	demo.readahead = demo.usercmds;

	return DEM_GS_ReadNetPacket( buffer, length );
}

static qboolean DEM_GS_HasUserCmds( void )
{
	return demo.usercmds;
}

static double DEM_GS_GetHostFPS( void )
{
	return demo.fps;
}

static void DEM_GS_ListDemo( file_t *file, const char *filename )
{
	gs_demoheader_t hdr;
	gs_demoentry_t *entries = NULL;

	if( !DEM_GS_ReadHeader( file, &hdr ))
		return;

	Con_Printf( "Demo contents for %s:\n"
		"\tFormat: %s\n"
		"\tProtocol: %i net/%i demo\n"
		"\tMap: %s (CRC 0x%08x)\n"
		"\tGame: %s\n",
		filename, demo_handler_gs.name, hdr.net_protocol, hdr.demo_protocol, hdr.mapname, hdr.mapcrc, hdr.gamedir );

	int count = DEM_GS_ReadDirectory( file, &hdr, &entries );

	if( !count )
	{
		Con_Printf( S_WARN "demo has no directory\n" );
		return;
	}

	gs_demoext_t ext;

	if( DEM_GS_ReadExtension( file, &hdr, count, &ext ))
		Con_Printf( "\tXash3D extension: fps %g, comment \"%s\"\n", ext.host_fps, ext.comment );

	for( int i = 0; i < count; i++ )
	{
		Con_Printf( "Demo entry #%i:\n"
			"\tEntry type: %s (%i)\n"
			"\tEntry description: %s\n"
			"\tEntry playback time/frames: %.2f seconds/%i frames\n"
			"\tEntry flags: 0x%x\n"
			"\tEntry CD track: %i\n",
			i, entries[i].entrytype == GS_DEMO_STARTUP ? S_YELLOW "startup" S_DEFAULT : S_GREEN "normal" S_DEFAULT,
			entries[i].entrytype, entries[i].description, entries[i].tracktime, entries[i].framecount,
			entries[i].flags, entries[i].cdtrack );
	}

	Mem_Free( entries );
}

static qboolean DEM_GS_GetComment( file_t *file, char *comment )
{
	gs_demoheader_t hdr;
	gs_demoentry_t *entries = NULL;
	float playtime = 0.0f;

	if( !DEM_GS_ReadHeader( file, &hdr ))
	{
		Q_strncpy( comment, "<corrupted>", MAX_STRING );
		return false;
	}

	if( hdr.demo_protocol != GS_DEMO_PROTOCOL || !DEM_GS_IsKnownNetProtocol( hdr.net_protocol ))
	{
		Q_strncpy( comment, "<invalid protocol>", MAX_STRING );
		return false;
	}

	int count = DEM_GS_ReadDirectory( file, &hdr, &entries );

	for( int i = 0; i < count; i++ )
		playtime += entries[i].tracktime;

	gs_demoext_t ext;
	qboolean hasext = count > 0 && DEM_GS_ReadExtension( file, &hdr, count, &ext );

	if( entries )
		Mem_Free( entries );

	// split comment to sections
	Q_strncpy( comment, hdr.mapname, CS_SIZE );
	Q_strncpy( comment + CS_SIZE, hasext ? ext.comment : "", CS_SIZE );
	Q_snprintf( comment + CS_SIZE * 2, CS_TIME, "%g sec", playtime );

	return true;
}

const demo_handler_t demo_handler_gs =
{
	.name = "gs",

	.CanHandle = DEM_GS_CanHandle,
	.StartPlayback = DEM_GS_StartPlayback,
	.StopPlayback = DEM_GS_StopPlayback,
	.ReadMessage = DEM_GS_ReadMessage,
	.GetHostFPS = DEM_GS_GetHostFPS,
	.HasUserCmds = DEM_GS_HasUserCmds,

	.ListDemo = DEM_GS_ListDemo,
	.GetComment = DEM_GS_GetComment,

	.CanRecord = DEM_GS_CanRecord,
	.StartRecord = DEM_GS_StartRecord,
	.StopRecord = DEM_GS_StopRecord,
	.WriteNetPacket = DEM_GS_WriteNetPacket,
	.WriteUserMessage = DEM_GS_WriteUserMessage,
	.WriteUserCmd = DEM_GS_WriteUserCmd,
	.WriteClientData = DEM_GS_WriteClientData,
	.WriteEvent = DEM_GS_WriteEvent,
	.WriteSound = DEM_GS_WriteSound,
	.WriteAnim = DEM_GS_WriteAnim,
	.WriteStringCmd = DEM_GS_WriteStringCmd,
};
