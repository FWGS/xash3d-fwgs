/*
mtl_screen.m - what AppKit knows of the window the layer is in, for mtl_shim.m
Copyright (C) 2026 Xash3D FWGS Contributors

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.
*/

// A file of its own: AppKit's headers bring Apple's OpenGL types, and mtl_shim.m has ref_gl's
// (gl_export.h).
#import <AppKit/AppKit.h>
#include "mtl_shim.h"

// the refresh period in seconds of the screen the window is on, 0 when it is on none or macOS
// can't tell (before macOS 12)
double MTL_ScreenPeriod( void *window )
{
	NSInteger fps = 0;

#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 120000
	if( @available( macOS 12.0, * ))
		fps = ((__bridge NSWindow *)window ).screen.maximumFramesPerSecond;
#endif

	return fps > 0 ? 1.0 / fps : 0.0;
}

// whether a part of the window is on a screen now: not when it is minimized, hidden, on another
// Space or fully covered
int MTL_WindowVisible( void *window )
{
	return (((__bridge NSWindow *)window ).occlusionState & NSWindowOcclusionStateVisible ) != 0;
}
