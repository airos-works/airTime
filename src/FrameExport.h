/*
 * Copyright 2026, air/OS contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef AIRTIME_FRAME_EXPORT_H
#define AIRTIME_FRAME_EXPORT_H

#include <Messenger.h>
#include <String.h>
#include "VideoFrame.h"

namespace airtime {

void export_frame(VideoFramePtr frame, BString path, int stream,
	int sourceWidth, int sourceHeight, bool edit, BMessenger target);

} // namespace airtime
#endif
