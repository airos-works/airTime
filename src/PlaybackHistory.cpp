/*
 * Copyright 2026, air/OS contributors.
 * Distributed under the terms of the MIT License.
 */

#include "PlaybackHistory.h"

#include <mutex>
#include <stdio.h>
#include <sys/stat.h>

#include <Directory.h>
#include <File.h>
#include <FindDirectory.h>
#include <Message.h>
#include <Path.h>


namespace airtime {

static std::mutex sLock;
static const int32 kMaxEntries = 500;


static BPath
history_path()
{
	BPath path;
	if (find_directory(B_USER_SETTINGS_DIRECTORY, &path, true) != B_OK)
		return BPath();
	path.Append("airTime");
	create_directory(path.Path(), 0755);
	path.Append("playback");
	return path;
}


static void
read_history(BMessage& history)
{
	BFile file(history_path().Path(), B_READ_ONLY);
	if (file.InitCheck() == B_OK && history.Unflatten(&file) != B_OK)
		history.MakeEmpty();
}


PlaybackMemory
PlaybackHistory::Load(const char* path)
{
	fKey = "";
	struct stat info;
	if (stat(path, &info) != 0 || !S_ISREG(info.st_mode))
		return {};
	fKey.SetToFormat("%lld/%lld/%s", (long long)info.st_size,
		(long long)info.st_mtime, path);

	std::lock_guard<std::mutex> lock(sLock);
	BMessage history, item;
	read_history(history);
	for (int32 i = 0; history.FindMessage("file", i, &item) == B_OK; i++) {
		if (fKey == item.GetString("key", "")) {
			PlaybackMemory memory{item.GetInt64("position", 0),
				item.GetInt64("audio", 0), item.GetInt64("subtitles", 0)};
			memory.Clamp();
			return memory;
		}
	}
	return {};
}


void
PlaybackHistory::Save(const PlaybackMemory& memory) const
{
	if (fKey.IsEmpty())
		return;
	std::lock_guard<std::mutex> lock(sLock);
	BMessage history, updated, item;
	read_history(history);
	int32 count = 0;
	if (memory.position || memory.audio || memory.subtitles) {
		item.AddString("key", fKey);
		item.AddInt64("position", memory.position);
		item.AddInt64("audio", memory.audio);
		item.AddInt64("subtitles", memory.subtitles);
		updated.AddMessage("file", &item);
		count++;
	}
	for (int32 i = 0; count < kMaxEntries
		&& history.FindMessage("file", i, &item) == B_OK; i++) {
		if (fKey != item.GetString("key", "")) {
			updated.AddMessage("file", &item);
			count++;
		}
	}

	BPath path = history_path();
	if (path.InitCheck() != B_OK)
		return;
	BString temp(path.Path());
	temp << ".new";
	BFile file(temp.String(), B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE);
	if (file.InitCheck() == B_OK && updated.Flatten(&file) == B_OK) {
		file.Unset();
		rename(temp.String(), path.Path());
	}
}


void
PlaybackHistory::Clear()
{
	std::lock_guard<std::mutex> lock(sLock);
	BPath path = history_path();
	if (path.InitCheck() == B_OK)
		remove(path.Path());
}

} // namespace airtime
