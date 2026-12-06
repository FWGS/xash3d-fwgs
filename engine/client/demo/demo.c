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

static CVAR_DEFINE_AUTO( dem_format, "xash3d", FCVAR_ARCHIVE, "demo format used for recording: xash3d or goldsource" );

// Quake demos have no signature, so they must be probed last
static const demo_handler_t *const demo_handlers[] =
{
	&demo_handler_xash,
	&demo_handler_gs,
	&demo_handler_quake,
};

// the demo header is spooled from the connection start, so the record handler
// is selected at the same time and can't be changed until the next connection
static const demo_handler_t *demo_record;
static const demo_handler_t *demo_playback;

typedef struct demo_button_s
{
	const char *release; // name of the -command, owned by its cmd_t
	struct demo_button_s *next;
} demo_button_t;

static demo_button_t *demo_buttons;

void DEM_Init( void )
{
	Cvar_RegisterVariable( &dem_format );
}

void DEM_SelectRecordHandler( void )
{
	if( cls.demorecording )
		return;

	for( size_t i = 0; i < ARRAYSIZE( demo_handlers ); i++ )
	{
		if( demo_handlers[i]->StartRecord && !Q_stricmp( demo_handlers[i]->name, dem_format.string ))
		{
			demo_record = demo_handlers[i];
			return;
		}
	}

	Con_Printf( S_WARN "dem_format \"%s\" is not valid, resetting to \"%s\"\n", dem_format.string, demo_handler_xash.name );
	Con_Printf( "Available formats: %s, %s\n", demo_handler_xash.name, demo_handler_gs.name );
	Cvar_DirectSet( &dem_format, demo_handler_xash.name );
	demo_record = &demo_handler_xash;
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

qboolean DEM_StartRecord( file_t *file )
{
	if( !demo_record )
		DEM_SelectRecordHandler();

	if( Q_stricmp( demo_record->name, dem_format.string ))
		Con_Printf( S_WARN "recording in %s format, dem_format change will be applied after reconnect\n", demo_record->name );

	return demo_record->StartRecord( file );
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

double DEM_GetHostFPS( void )
{
	const demo_handler_t *handler = cls.demoplayback ? demo_playback : demo_record;

	if( !handler )
		return 0.0;

	return handler->GetHostFPS();
}

void CL_WriteDemoMessage( qboolean startup, int start, sizebuf_t *msg )
{
	if( !demo_record )
		DEM_SelectRecordHandler();

	demo_record->WriteNetPacket( startup, start, msg );
}

void CL_WriteDemoUserCmd( int cmdnumber )
{
	if( cls.demorecording && demo_record->WriteUserCmd )
		demo_record->WriteUserCmd( cmdnumber );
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
