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

	SDLash_DeviceVibrate( time, val1, val2 );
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
