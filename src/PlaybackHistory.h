/*
 * Copyright 2026, air/OS contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef AIRTIME_PLAYBACK_HISTORY_H
#define AIRTIME_PLAYBACK_HISTORY_H

#include <String.h>
#include "Playback.h"

namespace airtime {

// The identity is captured at open, even if the file is replaced while playing.
class PlaybackHistory {
public:
	PlaybackMemory Load(const char* path);
	void Save(const PlaybackMemory& memory) const;
	static void Clear();

private:
	BString fKey;
};

} // namespace airtime
#endif
