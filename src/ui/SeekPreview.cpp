/*
 * Copyright 2026, air/OS contributors.
 * Distributed under the terms of the MIT License.
 */

#include "SeekPreview.h"

#include <algorithm>
#include <cmath>
#include <deque>

#include "StillReader.h"
#include "VideoView.h"


namespace airtime {

static const uint32 kPictureReady = 'thmb';


SeekPreview::SeekPreview(VideoView* video)
	:
	BView(BRect(0, 0, 1, 1), "seek preview", B_FOLLOW_NONE, B_WILL_DRAW),
	fVideo(video)
{
	SetViewColor(27, 28, 31);
	SetLowColor(ViewColor());
	SetFont(be_bold_font);
	Hide();
}


SeekPreview::~SeekPreview()
{
	Reset();
}


void
SeekPreview::Reset()
{
	Dismiss();
	{
		std::lock_guard<std::mutex> lock(fLock);
		fStop = true;
	}
	fWake.notify_one();
	if (fThread.joinable())
		fThread.join();
	fStop = false;
	fResult.reset();
	fResultTime = -1;
}


void
SeekPreview::Dismiss()
{
	if (fWanted.exchange(-1) >= 0) {
		Hide();
		fVideo->SetDirectAllowed(true);
		fPicture.reset();
		fWake.notify_one();
	}
}


void
SeekPreview::Preview(const BString& path, int stream, double aspect,
	bigtime_t time, float x, float bottom)
{
	if (!std::isfinite(aspect) || aspect <= 0 || bottom < 40) {
		Dismiss();
		return;
	}
	int width = std::clamp((int)round(108 * aspect), 2, 192);
	int height = std::clamp((int)round(width / aspect), 2, 108);
	font_height font;
	GetFontHeight(&font);
	fLabel = format_time(time, true);
	float labelHeight = ceilf(font.ascent + font.descent) + 8;
	if (bottom <= labelHeight + 10) {
		Dismiss();
		return;
	}
	float scale = std::min(1.0f, (bottom - labelHeight - 8) / height);
	float w = std::max(ceilf(StringWidth(fLabel.String())) + 16, width * scale + 8);
	float h = height * scale + labelHeight + 4;
	ResizeTo(ceilf(w), ceilf(h));
	MoveTo(roundf(std::clamp(x - w / 2, 0.0f,
		std::max(0.0f, fVideo->Bounds().Width() - w - 1))), floorf(bottom - h));

	// Coalesce nearby pointer positions. The label always follows the mouse.
	bigtime_t bucket = time / 200000 * 200000;
	bigtime_t previous;
	{
		std::lock_guard<std::mutex> lock(fLock);
		previous = fWanted.exchange(bucket);
		if (previous != bucket)
			fRequest++;
	}
	if (previous >= 0 && llabs(previous - bucket) > 1500000)
		fPicture.reset();
	if (previous < 0) {
		fVideo->SetDirectAllowed(false);
		Show();
	}
	if (!fThread.joinable())
		fThread = std::thread(&SeekPreview::_Run, this, path, stream, width, height);
	if (previous != bucket)
		fWake.notify_one();
	Invalidate();
}


void
SeekPreview::Draw(BRect)
{
	BRect bounds = Bounds();
	SetHighColor(127, 130, 136);
	StrokeRect(bounds);
	font_height font;
	GetFontHeight(&font);
	if (fPicture) {
		BRect area = bounds.InsetByCopy(4, 4);
		area.bottom = bounds.bottom - ceilf(font.ascent + font.descent) - 8;
		float width = area.Height() * fPicture->Bounds().Width()
			/ fPicture->Bounds().Height();
		area.InsetBy(std::max(0.0f, (area.Width() - width) / 2), 0);
		DrawBitmap(fPicture.get(), fPicture->Bounds(), area, B_FILTER_BITMAP_BILINEAR);
	}
	SetHighColor(245, 245, 245);
	DrawString(fLabel.String(), BPoint(roundf((bounds.Width()
		- StringWidth(fLabel.String())) / 2), bounds.bottom - font.descent - 4));
}


void
SeekPreview::MessageReceived(BMessage* message)
{
	if (message->what != kPictureReady) {
		BView::MessageReceived(message);
		return;
	}
	std::lock_guard<std::mutex> lock(fLock);
	if (fResultTime == fWanted && fResultTime >= 0) {
		fPicture = fResult;
		Invalidate();
	}
}


void
SeekPreview::_Run(BString path, int stream, int width, int height)
{
	rename_thread(find_thread(NULL), "airTime seek preview");
	set_thread_priority(find_thread(NULL), B_LOW_PRIORITY);
	BMessenger target(this);
	std::unique_ptr<StillReader> reader;
	FrameRenderer renderer;
	using Picture = std::shared_ptr<BBitmap>;
	std::deque<std::pair<bigtime_t, Picture>> cache;
	bigtime_t last = -1;
	uint64 seen = 0;
	bigtime_t deadline = 0;
	auto cancelled = [&]() {
		return fStop || fWanted != last || system_time() > deadline;
	};
	while (!fStop) {
		{
			std::unique_lock<std::mutex> lock(fLock);
			if (!fWake.wait_for(lock, std::chrono::seconds(4),
					[&] { return fStop || fRequest != seen; })) {
				lock.unlock();
				reader.reset();
				continue;
			}
			last = fWanted;
			seen = fRequest;
		}
		if (last < 0 || fStop)
			continue;
		auto publish = [&](Picture picture) {
			{
				std::lock_guard<std::mutex> lock(fLock);
				fResult = picture;
				fResultTime = last;
			}
			BMessage ready(kPictureReady);
			target.SendMessage(&ready, (BHandler*)NULL, 10000);
		};
		auto cached = std::find_if(cache.begin(), cache.end(),
			[&](const auto& entry) { return entry.first == last; });
		if (cached != cache.end()) {
			publish(cached->second);
			continue;
		}
		deadline = system_time() + 2000000;
		if (!reader) {
			reader.reset(new StillReader());
			if (!reader->Open(path.String(), stream, cancelled)) {
				reader.reset();
				continue;
			}
		}
		auto render = [&](const VideoFramePtr& frame) -> Picture {
			auto bitmap = std::make_shared<BBitmap>(BRect(0, 0, width - 1,
				height - 1), B_RGB32);
			if (bitmap->InitCheck() != B_OK || !renderer.Render(frame->frame,
					(uint8*)bitmap->Bits(), bitmap->BytesPerRow(), width, height))
				return {};
			return bitmap;
		};
		auto frame = reader->Read(last, [&](const VideoFramePtr& first) {
			if (cancelled())
				return false;
			publish(render(first));
			// Only decode intervening frames when the pointer has settled.
			std::unique_lock<std::mutex> lock(fLock);
			fWake.wait_for(lock, std::chrono::milliseconds(150), cancelled);
			return !cancelled();
		});
		if (frame && !cancelled()) {
			Picture picture = render(frame);
			if (picture) {
				publish(picture);
				cache.emplace_front(last, picture);
				if (cache.size() > 24)
					cache.pop_back();
			}
		}
	}
}

} // namespace airtime
