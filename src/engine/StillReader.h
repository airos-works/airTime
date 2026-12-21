/*
 * Copyright 2026, air/OS contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef AIRTIME_STILL_READER_H
#define AIRTIME_STILL_READER_H

#include "VideoFrame.h"


namespace airtime {

// A separate software decoder for timeline pictures and full-resolution
// stills. Never seek the playing file or claim a second hardware decoder.
class StillReader {
public:
	StillReader() = default;
	~StillReader();
	StillReader(const StillReader&) = delete;
	StillReader& operator=(const StillReader&) = delete;

	bool Open(const char* path, int stream, std::function<bool()> stop);
	// The first picture is a quick approximation. Returning false from
	// preview skips refinement. A cancelled read returns no final picture.
	VideoFramePtr Read(bigtime_t time,
		const std::function<bool(const VideoFramePtr&)>& preview = {});

private:
	AVFormatContext* fFormat = NULL;
	AVCodecContext* fDecoder = NULL;
	AVPacket* fPacket = NULL;
	int fStream = -1;
	std::function<bool()> fStop;
};

} // namespace airtime
#endif
