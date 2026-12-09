/*
mtl_shim.h - fixed function OpenGL over Metal for ref_gl on macOS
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
#ifndef MTL_SHIM_H
#define MTL_SHIM_H

// included by ref_gl code, so no Objective-C here

// layer: the CAMetalLayer the engine made for REF_METAL, R_GetWindowHandle( REF_WINDOW_TYPE_METAL )
// window: its NSWindow, R_GetWindowHandle( REF_WINDOW_TYPE_MACOS )
// log: the engine's console print
int MTL_ShimInit( void *layer, void *window, void (*log)( const char *fmt, ... ));
// finishes the frame and shows it; vsync: wait for the display; frame_delay: with vsync, let the
// game go as late as its frames allow (gl_frame_delay, see frame_delay() in mtl_shim.m)
void MTL_ShimEndFrame( int vsync, int frame_delay );
void MTL_ShimShutdown( void );
void *MTL_ShimGetProcAddress( const char *name );

// mtl_screen.m, for mtl_shim.m. window: the NSWindow; main thread only
double MTL_ScreenPeriod( void *window );
int MTL_WindowVisible( void *window );

#endif // MTL_SHIM_H
