/*
vibrate_sdl2.c - SDL vibration
Copyright (C) 2026 Xash3D FWGS contributors

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.
*/
#include <SDL.h>
#include "common.h"
#include "platform_sdl2.h"

#ifdef XASH_DEVICE_HAPTIC

#define DEVICE_HAPTIC_NAME "VIBRATOR_SERVICE" // how SDL names the built-in vibrator

#define HAPTIC_LEVELS          8
#define HAPTIC_MAX_DURATION_MS 65535

static SDL_Haptic *g_device_haptic;
static qboolean g_haptic_inited;
static int g_haptic_level = -1;
static double g_haptic_start;
static Uint32 g_haptic_ms;

/*
==============
SDLash_InitHaptic

separate from SDL_Init: optional, only needed on Android, failure is not fatal
==============
*/
void SDLash_InitHaptic( void )
{
	if( SDL_InitSubSystem( SDL_INIT_HAPTIC ) != 0 )
	{
		Con_Printf( S_ERROR "%s: SDL_InitSubSystem: %s\n", __func__, SDL_GetError( ));
		return;
	}

	g_haptic_inited = true;

	int num_haptics = SDL_NumHaptics();

	for( int i = 0; i < num_haptics; i++ )
	{
		const char *name = SDL_HapticName( i );

		if( !name || Q_strcmp( name, DEVICE_HAPTIC_NAME ))
			continue;

		g_device_haptic = SDL_HapticOpen( i );

		if( !g_device_haptic )
		{
			Con_Printf( S_ERROR "%s: failed to open device vibrator: %s\n", __func__, SDL_GetError( ));
			break;
		}

		if( SDL_HapticRumbleInit( g_device_haptic ) != 0 )
		{
			Con_Printf( S_ERROR "%s: failed to init device rumble: %s\n", __func__, SDL_GetError( ));
			SDL_HapticClose( g_device_haptic );
			g_device_haptic = NULL;
			break;
		}

		Con_Reportf( "SDL: Opened built-in vibrator: %s\n", name );
		break;
	}

	if( !g_device_haptic )
	{
		SDL_QuitSubSystem( SDL_INIT_HAPTIC );
		g_haptic_inited = false;
	}
}

/*
==============
SDLash_ShutdownHaptic

==============
*/
void SDLash_ShutdownHaptic( void )
{
	if( g_device_haptic )
	{
		SDL_HapticRumbleStop( g_device_haptic );
		SDL_HapticClose( g_device_haptic );
		g_device_haptic = NULL;
		g_haptic_level = -1;
		g_haptic_ms = 0;
	}

	if( g_haptic_inited )
	{
		SDL_QuitSubSystem( SDL_INIT_HAPTIC );
		g_haptic_inited = false;
	}
}

/*
==============
SDLash_DeviceVibrate

==============
*/
static qboolean SDLash_DeviceVibrate( float time, int low_freq, int high_freq )
{
	if( !g_device_haptic )
		return false;

	// negative means "default strength", one motor so both channels add up
	int strength = ( low_freq < 0 || high_freq < 0 ) ? 0xFFFF : Q_min( low_freq + high_freq, 0xFFFF );

	if( time <= 0.0f || strength <= 0 )
	{
		SDL_HapticRumbleStop( g_device_haptic );
		g_haptic_level = -1;
		g_haptic_ms = 0;
		return true;
	}

	// screen shake calls this every frame, don't restart the motor if nothing changed
	int level = (int)ceil( strength * ( HAPTIC_LEVELS / 65535.0f ));
	Uint32 ms = (Uint32)ceil( Q_min( time, HAPTIC_MAX_DURATION_MS ));
	double now = Platform_DoubleTime();

	if( level == g_haptic_level && ms == g_haptic_ms && ( now - g_haptic_start ) * 1000.0 < ms * 0.5 )
		return true;

	if( SDL_HapticRumblePlay( g_device_haptic, level * ( 1.0f / HAPTIC_LEVELS ), ms ) != 0 )
		return false;

	g_haptic_level = level;
	g_haptic_ms = ms;
	g_haptic_start = now;

	return true;
}

#endif // XASH_DEVICE_HAPTIC

/*
=============
Platform_Vibrate2

=============
*/
void Platform_Vibrate2( float time, int val1, int val2, uint flags )
{
	// gamepad has priority, otherwise try the device itself
	if( SDLash_GamepadVibrate( time, val1, val2 ))
		return;

#ifdef XASH_DEVICE_HAPTIC
	SDLash_DeviceVibrate( time, val1, val2 );
#endif
}

/*
=============
Platform_Vibrate

=============
*/
void Platform_Vibrate( float time, char flags )
{
	Platform_Vibrate2( time, -1, -1, flags );
}
