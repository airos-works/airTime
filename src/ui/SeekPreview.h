/*
 * Copyright 2026, air/OS contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef AIRTIME_SEEK_PREVIEW_H
#define AIRTIME_SEEK_PREVIEW_H

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

#include <Bitmap.h>
#include <String.h>
#include <View.h>

namespace airtime {

class VideoView;

class SeekPreview : public BView {
public:
	explicit SeekPreview(VideoView* video);
	~SeekPreview();

	void Reset();
	void Preview(const BString& path, int stream, double aspect,
		bigtime_t time, float x, float bottom);
	void Dismiss();
	void Draw(BRect update) override;
	void MessageReceived(BMessage* message) override;

private:
	void _Run(BString path, int stream, int width, int height);

	VideoView* fVideo;
	BString fLabel;
	std::shared_ptr<BBitmap> fPicture;
	std::thread fThread;
	std::mutex fLock;
	std::condition_variable fWake;
	std::atomic<bool> fStop{false};
	std::atomic<bigtime_t> fWanted{-1};
	uint64 fRequest = 0;
	std::shared_ptr<BBitmap> fResult;
	bigtime_t fResultTime = -1;
};

} // namespace airtime
#endif
