// Copyright 2026, air/OS. All rights reserved.
// Distributed under the terms of the MIT License.
#ifndef AIRTIME_COMPOSITING_H
#define AIRTIME_COMPOSITING_H

#include <Screen.h>

#include <dlfcn.h>


namespace airtime {

// air/OS's values, for SDKs without them: B_NO_DIRECT_CONNECTION (a flag for
// BDirectWindow's constructor) and B_DEVICE_PIXEL_BITMAP (for DrawBitmap(): the
// bitmap has the screen's own pixels and is drawn one to one).
static const uint32 kNoDirectConnection = 0x00000800;
static const uint32 kDevicePixelBitmap = 0x00001000;


/*!	Whether app_server composites the desktop from a buffer per window. A
	picture then belongs into the window like everything else: the GPU copies
	it there and shows it at the blank. A direct connection would only lead
	to a buffer the size of the screen that app_server searches for changes.
	The answer holds for as long as app_server runs. */
inline bool
composited_desktop()
{
	static const bool composited = [] {
		typedef bool (*Query)();
		Query query = (Query)dlsym(RTLD_DEFAULT, "is_composited_desktop");
		return query != NULL && query();
	}();
	return composited;
}


//!	BScreen::DeviceScale(): screen pixels to one of a view's.
inline float
desktop_scale()
{
	typedef float (*Query)(BScreen*);
	static const Query query
		= (Query)dlsym(RTLD_DEFAULT, "_ZN7BScreen11DeviceScaleEv");
	if (query == NULL)
		return 1.0f;
	BScreen screen;
	float scale = query(&screen);
	return scale > 1.0f && scale <= 4.0f ? scale : 1.0f;
}

}	// namespace airtime

#endif	// AIRTIME_COMPOSITING_H
