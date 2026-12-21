/*
 * Copyright 2026, air/OS contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef AIRTIME_PLAYBACK_H
#define AIRTIME_PLAYBACK_H

#include <algorithm>
#include <SupportDefs.h>


namespace airtime {

// All offsets are in media microseconds. Positive means later.
struct PlaybackMemory {
	bigtime_t position = 0;
	bigtime_t audio = 0;
	bigtime_t subtitles = 0;

	static constexpr bigtime_t kStep = 100000;
	static constexpr bigtime_t kAudioLimit = 5000000;
	static constexpr bigtime_t kSubtitleLimit = 10000000;

	void Clamp()
	{
		audio = std::clamp(audio, -kAudioLimit, kAudioLimit);
		subtitles = std::clamp(subtitles, -kSubtitleLimit, kSubtitleLimit);
	}

	static bigtime_t Resume(bigtime_t time, bigtime_t duration, bool ended)
	{
		// Leave a small margin at each end, including on short clips.
		bigtime_t margin = std::min<bigtime_t>(2000000, duration / 20);
		return !ended && time > margin && time < duration - margin ? time : 0;
	}
};


struct LoopRange {
	bigtime_t start = -1;
	bigtime_t end = -1;

	bool Active() const { return end > start && start >= 0; }

	bool Mark(bigtime_t at)
	{
		if (Active())
			*this = LoopRange();
		else if (start < 0)
			start = at;
		else if (at > start)
			end = at;
		else
			return false;
		return true;
	}
};

} // namespace airtime

#endif
