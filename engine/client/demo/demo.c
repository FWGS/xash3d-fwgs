/*
demo.c - interface for working with various demo formats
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

// Quake demos have no signature, so they must be probed last
static const demo_handler_t *const demo_handlers[] =
{
	&demo_handler_xash,
	&demo_handler_gs,
	&demo_handler_quake,
};

// every format that can be recorded spools its own demo header from the connection
// start, so the format is picked only when recording starts
static file_t *demo_headers[ARRAYSIZE( demo_handlers )];
static const demo_handler_t *demo_record;
static const demo_handler_t *demo_playback;

typedef struct demo_button_s
{
	const char *release; // name of the -command, owned by its cmd_t
	struct demo_button_s *next;
} demo_button_t;

static demo_button_t *demo_buttons;

static void DEM_GetHeaderName( const demo_handler_t *handler, char *name, size_t size )
{
	Q_snprintf( name, size, "demoheader_%s.tmp", handler->name );
}

/*
====================
DEM_StartupHeaders

spooling demo header in case
we record a demo on this level
====================
*/
void DEM_StartupHeaders( void )
{
	DEM_CloseHeaders();

	for( size_t i = 0; i < ARRAYSIZE( demo_handlers ); i++ )
	{
		char name[MAX_QPATH];

		if( !demo_handlers[i]->StartRecord )
			continue;

		DEM_GetHeaderName( demo_handlers[i], name, sizeof( name ));
		demo_headers[i] = FS_Open( name, "w+bm", true );

		if( !demo_headers[i] )
			Con_DPrintf( S_ERROR "couldn't open temporary header file %s.\n", name );
	}

	Con_Printf( "Spooling demo header.\n" );
}

void DEM_CloseHeaders( void )
{
	for( size_t i = 0; i < ARRAYSIZE( demo_handlers ); i++ )
	{
		if( !demo_headers[i] )
			continue;

		FS_Close( demo_headers[i] );
		demo_headers[i] = NULL;
	}
}

/*
====================
DEM_RemoveHeaders

the headers are only on disk where memory files aren't supported
====================
*/
void DEM_RemoveHeaders( void )
{
	for( size_t i = 0; i < ARRAYSIZE( demo_handlers ); i++ )
	{
		char name[MAX_QPATH];

		if( !demo_handlers[i]->StartRecord )
			continue;

		DEM_GetHeaderName( demo_handlers[i], name, sizeof( name ));
		FS_Delete( name );
	}
}

/*
====================
DEM_FindRecordHandler

NULL name picks the default format
====================
*/
const demo_handler_t *DEM_FindRecordHandler( const char *name )
{
	if( !name )
		return &demo_handler_gs;

	for( size_t i = 0; i < ARRAYSIZE( demo_handlers ); i++ )
	{
		if( demo_handlers[i]->StartRecord && !Q_stricmp( demo_handlers[i]->name, name ))
			return demo_handlers[i];
	}

	return NULL;
}

/*
====================
DEM_GetRecordFormats

lists the formats that can be recorded separated by |, returns their number
====================
*/
int DEM_GetRecordFormats( char *formats, size_t size )
{
	int count = 0;

	formats[0] = '\0';

	for( size_t i = 0; i < ARRAYSIZE( demo_handlers ); i++ )
	{
		if( !demo_handlers[i]->StartRecord )
			continue;

		if( count++ )
			Q_strncat( formats, "|", size );

		Q_strncat( formats, demo_handlers[i]->name, size );
	}

	return count;
}

void DEM_PrintRecordUsage( void )
{
	string formats;

	if( DEM_GetRecordFormats( formats, sizeof( formats )) > 1 )
		Con_Printf( S_USAGE "record <demoname> [%s], %s by default\n", formats, DEM_FindRecordHandler( NULL )->name );
	else
		Con_Printf( S_USAGE "record <demoname>\n" );
}

static const demo_handler_t *DEM_FindPlaybackHandler( file_t *file )
{
	for( size_t i = 0; i < ARRAYSIZE( demo_handlers ); i++ )
	{
		FS_Seek( file, 0, SEEK_SET );
		qboolean can_handle = demo_handlers[i]->CanHandle( file );
		FS_Seek( file, 0, SEEK_SET );

		if( can_handle )
			return demo_handlers[i];
	}

	return NULL;
}

/*
====================
DEM_CanConvert

a format can't be converted to itself, as its reader and writer share the state
====================
*/
qboolean DEM_CanConvert( file_t *file, const char *filename, const demo_handler_t *handler )
{
	const demo_handler_t *source = DEM_FindPlaybackHandler( file );

	if( !source )
	{
		Con_Printf( S_ERROR "%s is not a demo file or in unsupported format\n", filename );
		return false;
	}

	if( source == &demo_handler_quake )
	{
		Con_Printf( S_ERROR "%s is a Quake demo, these can't be converted\n", filename );
		return false;
	}

	if( source == handler )
	{
		Con_Printf( S_ERROR "%s is already a %s demo\n", filename, handler->name );
		return false;
	}

	return true;
}

static file_t *DEM_GetHeader( const demo_handler_t *handler )
{
	for( size_t i = 0; i < ARRAYSIZE( demo_handlers ); i++ )
	{
		if( demo_handlers[i] == handler )
			return demo_headers[i];
	}

	return NULL;
}

qboolean DEM_CanRecord( const demo_handler_t *handler )
{
	if( !DEM_GetHeader( handler ))
	{
		Con_Printf( S_ERROR "%s demo header wasn't spooled\n", handler->name );
		return false;
	}

	return !handler->CanRecord || handler->CanRecord();
}

void DEM_StartRecord( const demo_handler_t *handler, file_t *file )
{
	handler->StartRecord( file, DEM_GetHeader( handler ));
	demo_record = handler;
}

void DEM_StopRecord( file_t *file )
{
	if( demo_record )
		demo_record->StopRecord( file );
}

qboolean DEM_StartPlayback( file_t *file )
{
	demo_playback = DEM_FindPlaybackHandler( file );

	if( !demo_playback )
	{
		Con_Printf( S_ERROR "%s is not a demo file or in unsupported format\n", cls.demoname );
		return false;
	}

	if( !demo_playback->StartPlayback( file ))
	{
		demo_playback = NULL;
		return false;
	}

	return true;
}

static void DEM_ReleaseButtons( void )
{
	while( demo_buttons )
	{
		demo_button_t *button = demo_buttons;

		Cbuf_AddTextf( "%s\n", button->release );
		demo_buttons = button->next;
		Mem_Free( button );
	}
}

void DEM_StopPlayback( void )
{
	if( !demo_playback )
		return;

	demo_playback->StopPlayback();
	demo_playback = NULL;

	// demo commands that didn't run yet must not leak into the next game
	Cbuf_ClearFilteredText();
	DEM_ReleaseButtons();
}

void DEM_ListDemo( file_t *file, const char *filename )
{
	const demo_handler_t *handler = DEM_FindPlaybackHandler( file );

	if( !handler )
	{
		Con_Printf( S_ERROR "%s is not a demo file or in unsupported format\n", filename );
		return;
	}

	if( !handler->ListDemo )
	{
		Con_Printf( "%s is a %s demo, its contents can't be listed\n", filename, handler->name );
		return;
	}

	handler->ListDemo( file, filename );
}

qboolean DEM_GetComment( file_t *file, char *comment )
{
	const demo_handler_t *handler = DEM_FindPlaybackHandler( file );

	if( !handler || !handler->GetComment )
	{
		Q_strncpy( comment, "<corrupted>", MAX_STRING );
		return false;
	}

	return handler->GetComment( file, comment );
}

qboolean CL_DemoReadMessage( byte *buffer, size_t *length )
{
	*length = 0;

	if( !demo_playback )
		return false;

	return demo_playback->ReadMessage( buffer, length );
}

void CL_DemoInterpolateAngles( void )
{
	if( demo_playback && demo_playback->InterpolateAngles )
		demo_playback->InterpolateAngles();
}

qboolean CL_DemoHasUserCmds( void )
{
	return demo_playback && demo_playback->HasUserCmds && demo_playback->HasUserCmds();
}

double DEM_GetHostFPS( void )
{
	const demo_handler_t *handler = cls.demoplayback ? demo_playback : demo_record;

	if( !handler )
		return 0.0;

	return handler->GetHostFPS();
}

void CL_WriteDemoMessage( qboolean startup, int start, sizebuf_t *msg )
{
	if( !startup )
	{
		demo_record->WriteNetPacket( cls.demorecfile, start, msg );
		return;
	}

	for( size_t i = 0; i < ARRAYSIZE( demo_handlers ); i++ )
	{
		if( demo_headers[i] )
			demo_handlers[i]->WriteNetPacket( demo_headers[i], start, msg );
	}
}

void CL_WriteDemoUserCmd( int sequence, const usercmd_t *cmd )
{
	if( cls.demorecording && demo_record->WriteUserCmd )
		demo_record->WriteUserCmd( sequence, cmd );
}

void GAME_EXPORT CL_WriteDemoUserMessage( int size, byte *buffer )
{
	if( cls.demorecording && demo_record->WriteUserMessage )
		demo_record->WriteUserMessage( size, buffer );
}

void CL_WriteDemoJumpTime( void )
{
	if( cls.demorecording && demo_record->WriteJumpTime )
		demo_record->WriteJumpTime();
}

void CL_WriteDemoClientData( const client_data_t *cdata )
{
	if( cls.demorecording && demo_record->WriteClientData )
		demo_record->WriteClientData( cdata );
}

void CL_WriteDemoEvent( int flags, int idx, float delay, const event_args_t *args )
{
	if( cls.demorecording && demo_record->WriteEvent )
		demo_record->WriteEvent( flags, idx, delay, args );
}

void CL_WriteDemoSound( int channel, const char *sample, float vol, float attn, int flags, int pitch )
{
	if( cls.demorecording && demo_record->WriteSound )
		demo_record->WriteSound( channel, sample, vol, attn, flags, pitch );
}

void CL_WriteDemoAnim( int anim, int body )
{
	if( cls.demorecording && demo_record->WriteAnim )
		demo_record->WriteAnim( anim, body );
}

void CL_WriteDemoStringCmd( const char *cmd )
{
	if( cls.demorecording && demo_record->WriteStringCmd )
		demo_record->WriteStringCmd( cmd );
}

/*
=================
CL_DemoTrackButton

Demos press buttons with +commands that have no key number, client.dll holds
them until the matching -command. Playback can be stopped in between, leaving
them pressed in the next game, so remember which ones are held and release
them in DEM_StopPlayback
=================
*/
void CL_DemoTrackButton( const char *name )
{
	demo_button_t **prev;

	if( name[0] == '-' )
	{
		for( prev = &demo_buttons; *prev; prev = &( *prev )->next )
		{
			demo_button_t *button = *prev;

			if( button->release == name )
			{
				*prev = button->next;
				Mem_Free( button );
				break;
			}
		}
	}
	else if( name[0] == '+' )
	{
		char release[MAX_TOKEN];

		Q_snprintf( release, sizeof( release ), "-%s", name + 1 );

		cmd_t *cmd = Cmd_Exists( release );
		if( !cmd )
			return;

		const char *release_name = Cmd_GetName( cmd );

		for( prev = &demo_buttons; *prev; prev = &( *prev )->next )
		{
			if( ( *prev )->release == release_name )
				return;
		}

		demo_button_t *button = Mem_Malloc( cls.mempool, sizeof( *button ));
		button->release = release_name;
		button->next = demo_buttons;
		demo_buttons = button;
	}
}
