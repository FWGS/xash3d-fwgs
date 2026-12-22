/*
sys_apple.c - macOS system utilities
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

#include "platform/platform.h"
#include "common.h"
#include <errno.h>
#include <mach/mach_time.h>
#include <sys/event.h>

/*
====================
Apple_PreciseSleep

macOS lets ordinary sleeps end late to save power, later the longer they are, but doesn't
coalesce a kqueue timer marked NOTE_CRITICAL. Only the frame limiter calls this, so one
kqueue is enough
====================
*/
void Apple_PreciseSleep( double seconds )
{
	static int kq = -1;
	static mach_timebase_info_data_t tb;

	if( seconds <= 0.0 )
		return;

	if( !tb.denom )
	{
		mach_timebase_info( &tb );
		kq = kqueue();
	}

	if( kq >= 0 )
	{
		uint64_t deadline = mach_absolute_time() + (uint64_t)( seconds * 1e9 ) * tb.denom / tb.numer;
		struct timespec limit = { (time_t)seconds + 1, 0 }; // in case the timer never fires
		struct kevent64_s ev, out;

		EV_SET64( &ev, 1, EVFILT_TIMER, EV_ADD | EV_ONESHOT | EV_ENABLE, NOTE_CRITICAL | NOTE_LEEWAY | NOTE_MACHTIME | NOTE_ABSOLUTE, deadline, 0, 0, 0 );
		int n = kevent64( kq, &ev, 1, &out, 1, 0, &limit );

		// a timer the kernel couldn't set up returns at once with EV_ERROR
		if( n == 0 || ( n > 0 && !FBitSet( out.flags, EV_ERROR )) || ( n < 0 && errno == EINTR ))
			return;
	}

	Platform_NanoSleep( (int)( Q_min( seconds, 0.1 ) * 1e9 ));
}
