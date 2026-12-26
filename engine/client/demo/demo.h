/*
demo.h - interface for working with various demo formats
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

#ifndef DEMO_H
#define DEMO_H

#include "common.h"
#include "client.h"

typedef struct
{
	float starttime;
	vec3_t viewangles;
} demoangle_t;

typedef struct demo_handler_s
{
	const char *name;

	// playback, the file is always cls.demoplayfile
	qboolean (*CanHandle)( file_t *file );
	qboolean (*StartPlayback)( file_t *file );
	void (*StopPlayback)( void );
	qboolean (*ReadMessage)( byte *buffer, size_t *length );
	void (*InterpolateAngles)( void );
	double (*GetHostFPS)( void );
	qboolean (*HasUserCmds)( void ); // NULL if the format never stores usercmds to predict from

	// demo info for listdemo command and menu, file position is undefined
	void (*ListDemo)( file_t *file, const char *filename );
	qboolean (*GetComment)( file_t *file, char *comment );

	// recording, NULL for playback-only formats
	// header is the format's own spool of the connection startup messages
	qboolean (*CanRecord)( void ); // NULL if there are no restrictions
	void (*StartRecord)( file_t *file, file_t *header );
	void (*StopRecord)( file_t *file );
	// file is either cls.demorecfile or the header
	void (*WriteNetPacket)( file_t *file, int start, sizebuf_t *msg );
	void (*WriteUserCmd)( int sequence, const usercmd_t *cmd );
	void (*WriteUserMessage)( int size, byte *buffer );
	void (*WriteJumpTime)( void );
	void (*WriteClientData)( const client_data_t *cdata );
	void (*WriteEvent)( int flags, int idx, float delay, const event_args_t *args );
	void (*WriteSound)( int channel, const char *sample, float vol, float attn, int flags, int pitch );
	void (*WriteAnim)( int anim, int body );
	void (*WriteStringCmd)( const char *cmd );
} demo_handler_t;

extern const demo_handler_t demo_handler_xash;
extern const demo_handler_t demo_handler_gs;
extern const demo_handler_t demo_handler_quake;

//
// demo.c
//
const demo_handler_t *DEM_FindRecordHandler( const char *name );
int DEM_GetRecordFormats( char *formats, size_t size );
void DEM_PrintRecordUsage( void );
qboolean DEM_CanConvert( file_t *file, const char *filename, const demo_handler_t *handler );
qboolean DEM_CanRecord( const demo_handler_t *handler );
void DEM_StartRecord( const demo_handler_t *handler, file_t *file );
void DEM_StopRecord( file_t *file );
qboolean DEM_StartPlayback( file_t *file );
void DEM_StopPlayback( void );
void DEM_ListDemo( file_t *file, const char *filename );
qboolean DEM_GetComment( file_t *file, char *comment );
double DEM_GetHostFPS( void );

//
// cl_demo.c
//
float CL_GetDemoRecordClock( void );
float CL_GetDemoPlaybackClock( void );
qboolean CL_DemoPaused( void );
qboolean CL_DemoPredictUserCmd( float timestamp, float starttime );
void CL_DemoStartPlayback( int mode );
void CL_DemoAborted( void );
void CL_DemoFinished( void );

#endif // DEMO_H
