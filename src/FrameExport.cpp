/*
 * Copyright 2026, air/OS contributors.
 * Distributed under the terms of the MIT License.
 */

#include "FrameExport.h"

#include <Bitmap.h>
#include <BitmapStream.h>
#include <Directory.h>
#include <File.h>
#include <FindDirectory.h>
#include <NodeInfo.h>
#include <Path.h>
#include <Roster.h>
#include <TranslatorRoster.h>

#include "FrameRenderer.h"
#include "Messages.h"
#include "StillReader.h"


namespace airtime {

static status_t
save_png(const VideoFramePtr& frame, const char* movie, BPath& path)
{
	BPath folder;
	status_t result = find_directory(B_USER_DIRECTORY, &folder);
	if (result != B_OK)
		return result;
	folder.Append("Pictures/airTime");
	result = create_directory(folder.Path(), 0755);
	if (result != B_OK)
		return result;

	const AVFrame* source = frame->frame;
	BBitmap* bitmap = new BBitmap(BRect(0, 0, source->width - 1,
		source->height - 1), B_RGB32);
	BBitmapStream pixels(bitmap); // owns the bitmap
	FrameRenderer renderer;
	if (bitmap->InitCheck() != B_OK || !renderer.Render(source,
			(uint8*)bitmap->Bits(), bitmap->BytesPerRow(), source->width,
			source->height))
		return B_ERROR;

	BString base(BPath(movie).Leaf());
	base.TruncateChars(48);
	base << " - " << (int64)(frame->pts / 1000) << "ms";
	BFile file;
	for (int i = 0; i < 1000; i++) {
		BString leaf(base);
		if (i > 0)
			leaf << " (" << i + 1 << ")";
		leaf << ".png";
		result = path.SetTo(folder.Path(), leaf.String());
		if (result != B_OK)
			return result;
		result = file.SetTo(path.Path(), B_WRITE_ONLY | B_CREATE_FILE
			| B_FAIL_IF_EXISTS);
		if (result != B_FILE_EXISTS)
			break;
	}
	if (result != B_OK)
		return result;
	result = BTranslatorRoster::Default()->Translate(&pixels, NULL, NULL,
		&file, B_PNG_FORMAT, B_TRANSLATOR_BITMAP);
	if (result != B_OK) {
		BEntry(path.Path()).Remove();
		return result;
	}
	BNodeInfo(&file).SetType("image/png");
	return B_OK;
}


void
export_frame(VideoFramePtr frame, BString path, int stream, int sourceWidth,
	int sourceHeight, bool edit, BMessenger target)
{
	rename_thread(find_thread(NULL), "airTime save frame");
	// Hardware may have delivered a half-resolution picture for the display.
	// Fetch the original timestamp independently, without moving the playhead.
	if (frame->hardware && (frame->frame->width < sourceWidth
			|| frame->frame->height < sourceHeight)) {
		StillReader reader;
		bigtime_t limit = system_time() + 30000000;
		if (reader.Open(path.String(), stream, [limit] { return system_time() > limit; }))
			frame = reader.Read(frame->pts);
		else
			frame.reset();
	}

	BPath saved;
	status_t status = frame ? save_png(frame, path.String(), saved) : B_ERROR;
	BMessage done(kMsgFrameSaved);
	done.AddInt32("status", status);
	if (status == B_OK && edit) {
		// An image argument takes airShot straight to its editor, including
		// on first launch. The roster forwards it to a running instance.
		const char* args[] = {saved.Path()};
		status = be_roster->Launch("application/x-vnd.airOS-airShot", 1, args);
		done.AddBool("opened", status == B_OK || status == B_ALREADY_RUNNING);
	}
	target.SendMessage(&done, (BHandler*)NULL, 100000);
}

} // namespace airtime
