/*
haptics_ios.m - Haptics implementation for iOS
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

#include "common.h"
#import <Foundation/Foundation.h>
#import <CoreHaptics/CoreHaptics.h>

API_AVAILABLE(ios(13.0))
static CHHapticEngine* engine = nil;
static int g_haptic_level = -1;
static double g_haptic_start;
static UInt32 g_haptic_ms;

#define HAPTIC_LEVELS          8
#define HAPTIC_MAX_DURATION_MS 65535

qboolean IOS_InitHaptics( void ) 
{
	if (@available(iOS 13.0, *))
	{
		if (!CHHapticEngine.capabilitiesForHardware.supportsHaptics)
		{
			Con_Printf(S_WARN "%s: Device does not support the haptic engine\n", __func__);
			return false;
		}

		NSError *error;
		engine = [[CHHapticEngine alloc] initAndReturnError:&error];

		if (error)
		{		
			Con_Printf(S_ERROR "%s: Failed to initalize haptic engine: %s\n", __func__, error.localizedDescription.UTF8String);
			return false;
		}

		[engine setResetHandler:^{				
			NSError* startupError;
			[engine startAndReturnError:&startupError];
			
			if (startupError) 
			{
				Con_Printf(S_ERROR "Failed to restart haptic engine: %s\n", error.localizedDescription.UTF8String);
			}
		}];

		[engine notifyWhenPlayersFinished:^CHHapticEngineFinishedAction(NSError * _Nullable error) {
			return CHHapticEngineFinishedActionStopEngine;
		}];

		return true;
	}
	else return false;
}

qboolean IOS_Vibrate( float time, int low_freq, int high_freq )
{
	if (@available(iOS 13.0, *)) {
		if (!engine)
			if (!IOS_InitHaptics()) return false;

		int strength = ( low_freq < 0 || high_freq < 0 ) ? 0xFFFF : Q_min( low_freq + high_freq, 0xFFFF );

		if( time <= 0.0f || strength <= 0 )
		{
			[engine stopWithCompletionHandler:nil];
			return true;
		}

		int level = (int)ceil( strength * ( HAPTIC_LEVELS / 65535.0f ));
		UInt32 ms = (UInt32)ceil( Q_min( time, HAPTIC_MAX_DURATION_MS ));
		double now = Platform_DoubleTime();

		if( level == g_haptic_level && ms == g_haptic_ms && ( now - g_haptic_start ) * 1000.0 < ms * 0.5 )
			return true;

		NSDictionary* hapticPattern = @{
			CHHapticPatternKeyPattern: @[ 
				@{ CHHapticPatternKeyEvent: @{
					CHHapticPatternKeyEventType: CHHapticEventTypeHapticContinuous,
					CHHapticPatternKeyTime: @(CHHapticTimeImmediate),
					CHHapticPatternKeyEventParameters: @[ @{
						CHHapticPatternKeyParameterID: CHHapticEventParameterIDHapticIntensity,
    					CHHapticPatternKeyParameterValue: @(level * ( 1.0f / HAPTIC_LEVELS ))
					}],
					CHHapticPatternKeyEventDuration: @(time / 1000.0f) },
				},
			],
		};

		NSError *patternerror;
		CHHapticPattern *pattern = [[CHHapticPattern alloc] initWithDictionary:hapticPattern error:&patternerror];

		if (patternerror)
		{
			Con_Printf(S_ERROR "%s: Failed to create pattern: %s", __func__, patternerror.localizedDescription.UTF8String);
			return false;
		}

		NSError *playererror;
		id<CHHapticPatternPlayer> player = [engine createPlayerWithPattern:pattern error:&playererror];

		[engine startWithCompletionHandler:^(NSError * _Nullable error){
			NSError *starterror;
			[player startAtTime:0 error:&starterror];

			if (starterror)
				Con_Printf(S_ERROR "%s: Failed to start haptic event: %s", __func__, starterror.localizedDescription.UTF8String);
		}];

		g_haptic_level = level;
		g_haptic_ms = ms;
		g_haptic_start = now;
		return true;
	}
	else return false;
}
