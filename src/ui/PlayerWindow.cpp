/*
 * Copyright 2026, air/OS contributors.
 * Distributed under the terms of the MIT License.
 */


#include "PlayerWindow.h"
#include "compat/MobileKit.h"


#include <atomic>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <Alert.h>
#include <Application.h>
#include <Bitmap.h>
#include <FilePanel.h>
#include <Menu.h>
#include <MenuBar.h>
#include <MenuItem.h>
#include <MessageRunner.h>
#include <Path.h>
#include <PopUpMenu.h>
#include <PropertyInfo.h>
#include <Roster.h>
#include <Screen.h>
#include <WindowScreen.h>
#if __has_include(<WindowEffects.h>)
#	include <WindowEffects.h>
#endif

#include "AppInfo.h"
#include "ControlBar.h"
#include "Compositing.h"
#include "DirectRescue.h"
#include "FrameExport.h"
#include "GoToTimeWindow.h"
#include "InspectorWindow.h"
#include "Languages.h"
#include "Messages.h"
#include "Look.h"
#include "Screens.h"
#include "SeekPreview.h"
#include "Settings.h"
#include "SkipLookup.h"
#include "TopBar.h"
#include "VideoView.h"
#if __has_include(<SceneView.h>)
#	include "PanoramaWindow.h"
#endif


// Stay connected to the frame buffer on a desktop drawn at a higher density,
// placed in its pixels (air/OS's app_server; older ones drop the flag).
#ifdef B_DIRECT_DEVICE_PIXELS
static const uint32 kDirectDevicePixels = B_DIRECT_DEVICE_PIXELS;
#else
static const uint32 kDirectDevicePixels = 0x00000400;
#endif


// The flag, unless View ▸ Draw at Screen Density or AIRTIME_NO_DEVICE_PIXELS
// says otherwise.
static uint32
device_pixels_flag()
{
	// VideoView draws at the density through the window's own buffer then.
	if (airtime::composited_desktop())
		return 0;
	return airtime::settings().devicePixels
		&& getenv("AIRTIME_NO_DEVICE_PIXELS") == NULL ? kDirectDevicePixels : 0;
}


namespace airtime {

static const float kBorder = 8;
static const float kAudioInfoHeight = 70;
static const float kEmptyVideoWidth = 520;
static const float kEmptyVideoHeight = 292;
static const bigtime_t kPulseInterval = 100000;
static const bigtime_t kScreenSaverInterval = 20000000;


/*!	Asks air/OS's power daemon for full performance while a film plays in
	any window: on battery its power saving profile packs the threads onto
	fewer, slower cores, and a 4K film on a Yoga 11e (Gemini Lake) then made
	13 pictures a second instead of 24. The daemon forgets the request when
	airTime quits; one that does not know the message ignores it. */
static void
ask_for_performance(bool wanted)
{
	static std::atomic<int32> sPlaying(0);
	int32 before = wanted ? sPlaying++ : sPlaying--;
	if ((wanted && before != 0) || (!wanted && before != 1))
		return;
	BMessage request('pwPR');
	request.AddBool("performance", wanted);
	BMessenger("application/x-vnd.Haiku-powermanagement")
		.SendMessage(&request, (BHandler*)NULL, 500000);
}
static const bigtime_t kHudTimeout = 2800000;

static const double kSpeeds[] = {0.5, 0.75, 1.0, 1.25, 1.5, 1.75, 2.0, 3.0};
static const int kSpeedCount = sizeof(kSpeeds) / sizeof(kSpeeds[0]);
static const double kMaxScanRate = 64.0;


/*!	The window's grey surface, with a groove around the picture. */
class FrameView : public BView {
public:
	FrameView(BRect frame)
		:
		BView(frame, "frame", B_FOLLOW_ALL, B_WILL_DRAW | B_FRAME_EVENTS
			| B_FULL_UPDATE_ON_RESIZE),
		fGroove(0, 0, -1, -1)
	{
		SetViewColor(B_TRANSPARENT_COLOR);
	}

	void SetGroove(BRect groove)
	{
		fGroove = groove;
		Invalidate();
	}

	virtual void Draw(BRect updateRect)
	{
		look::surface(this, updateRect);
		if (fGroove.IsValid())
			look::inset_frame(this, fGroove);
	}

private:
	BRect		fGroove;
};


static property_info sProperties[] = {
	{"Position", {B_GET_PROPERTY, B_SET_PROPERTY, 0},
		{B_DIRECT_SPECIFIER, 0}, "Playback position in microseconds; set it "
		"with a number of microseconds or a time such as \"1:10:00\".", 0,
		{B_INT64_TYPE}},
	{"Duration", {B_GET_PROPERTY, 0}, {B_DIRECT_SPECIFIER, 0},
		"Length of the movie in microseconds.", 0, {B_INT64_TYPE}},
	{"Playing", {B_GET_PROPERTY, B_SET_PROPERTY, 0},
		{B_DIRECT_SPECIFIER, 0}, "Whether the movie plays.", 0,
		{B_BOOL_TYPE}},
	{"Rate", {B_GET_PROPERTY, B_SET_PROPERTY, 0}, {B_DIRECT_SPECIFIER, 0},
		"Playback speed; negative or above 3 scans.", 0, {B_DOUBLE_TYPE}},
	{"Volume", {B_GET_PROPERTY, B_SET_PROPERTY, 0},
		{B_DIRECT_SPECIFIER, 0}, "Volume from 0 to 1.", 0, {B_FLOAT_TYPE}},
	{"Muted", {B_GET_PROPERTY, B_SET_PROPERTY, 0}, {B_DIRECT_SPECIFIER, 0},
		"Whether the sound is muted.", 0, {B_BOOL_TYPE}},
	{"AudioTrack", {B_GET_PROPERTY, B_SET_PROPERTY, 0},
		{B_DIRECT_SPECIFIER, 0}, "Index of the audio track playing.", 0,
		{B_INT32_TYPE}},
	{"Subtitle", {B_GET_PROPERTY, B_SET_PROPERTY, 0},
		{B_DIRECT_SPECIFIER, 0}, "Index of the subtitle track shown, -1 none.",
		0, {B_INT32_TYPE}},
	{"Captions", {B_GET_PROPERTY, B_SET_PROPERTY, 0},
		{B_DIRECT_SPECIFIER, 0}, "Whether closed captions are shown.", 0,
		{B_BOOL_TYPE}},
	{"FullScreen", {B_GET_PROPERTY, B_SET_PROPERTY, 0},
		{B_DIRECT_SPECIFIER, 0}, "Whether the window fills the screen.", 0,
		{B_BOOL_TYPE}},
	{"File", {B_GET_PROPERTY, B_SET_PROPERTY, 0}, {B_DIRECT_SPECIFIER, 0},
		"The movie's path; setting it opens another.", 0, {B_STRING_TYPE}},
	{"Decoder", {B_GET_PROPERTY, 0}, {B_DIRECT_SPECIFIER, 0},
		"The video decoder in use.", 0, {B_STRING_TYPE}},
	{"Stats", {B_GET_PROPERTY, 0}, {B_DIRECT_SPECIFIER, 0},
		"Playback statistics.", 0, {B_STRING_TYPE}},
	{"Tracks", {B_GET_PROPERTY, 0}, {B_DIRECT_SPECIFIER, 0},
		"The audio and subtitle tracks.", 0, {B_STRING_TYPE}},
	{"SubtitleText", {B_GET_PROPERTY, 0}, {B_DIRECT_SPECIFIER, 0},
		"The subtitles shown now.", 0, {B_STRING_TYPE}},
	{"Size", {B_SET_PROPERTY, 0}, {B_DIRECT_SPECIFIER, 0},
		"Resize to a scale of the movie; 0 fits the screen.", 0,
		{B_FLOAT_TYPE}},
	{"SubtitleFile", {B_SET_PROPERTY, 0}, {B_DIRECT_SPECIFIER, 0},
		"Adds a subtitle file.", 0, {B_STRING_TYPE}},
	{"DevicePixels", {B_GET_PROPERTY, B_SET_PROPERTY, 0},
		{B_DIRECT_SPECIFIER, 0}, "Whether to draw into the frame buffer at the "
		"screen's density where the app_server allows it.", 0, {B_BOOL_TYPE}},
	{"HardwareDecoding", {B_GET_PROPERTY, B_SET_PROPERTY, 0},
		{B_DIRECT_SPECIFIER, 0}, "Whether hardware decoders may be used.", 0,
		{B_BOOL_TYPE}},
	{"Loop", {B_GET_PROPERTY, B_SET_PROPERTY, 0}, {B_DIRECT_SPECIFIER, 0},
		"Whether the movie starts over at its end.", 0, {B_BOOL_TYPE}},
	{"Frame", {B_GET_PROPERTY, B_SET_PROPERTY, 0}, {B_DIRECT_SPECIFIER, 0},
		"The window's frame on the screen.", 0, {B_RECT_TYPE}},
	{"Skip", {B_GET_PROPERTY, B_EXECUTE_PROPERTY, 0}, {B_DIRECT_SPECIFIER, 0},
		"What the skip button offers now (\"Skip Intro\", \"Skip Credits\" "
		"or \"\"); execute it to press the button.", 0, {B_STRING_TYPE}},
	{"SkipSegments", {B_GET_PROPERTY, 0}, {B_DIRECT_SPECIFIER, 0},
		"The intro and credits times found for the episode.", 0,
		{B_STRING_TYPE}},
	{0}
};


PlayerWindow::PlayerWindow(BRect frame)
	:
	BDirectWindow(frame, "airTime", B_TITLED_WINDOW_LOOK, B_NORMAL_WINDOW_FEEL,
		B_ASYNCHRONOUS_CONTROLS | device_pixels_flag()
			| (composited_desktop() ? kNoDirectConnection : 0)),
	fPlayer(NULL),
	fHasFile(false),
	fSeekOnOpen(-1),
	fPulseRunner(NULL),
	fPulseCount(0),
	fFullScreen(false),
	fHudShown(false),
	fLastActivity(0),
	fScreenSaverKicked(0),
	fAskedForPerformance(false),
	fCreated(system_time()),
	fDaemonKilled(false),
	fAlwaysOnTop(false),
	fIgnoreResize(0),
	fResizePending(false),
	fResizedAt(0),
	fScanHeld(false),
	fScanDirection(0),
	fScanPressedAt(0),
	fScanWasPlaying(false),
	fScanWasScanning(false),
	fScanStartRate(1.0),
	fScrubbing(false),
	fScrubWasPlaying(false),
	fSubtitlePanel(NULL),
	fWasPlayingBeforeEnd(false),
	fSkipGeneration(0),
	fSkipShown(kSkipNone),
	fSkipTarget(0)
{
	fPlayer = new Player(BMessenger(this));
	fPlayer->SetHardwareDecoding(settings().hardwareDecoding
		&& !settings().noHardwareThisRun);
	fPlayer->SetVolume(settings().volume);
	fPlayer->SetMuted(settings().muted);
	fPlayer->SetLooping(settings().loop);

	_BuildMenus();

	BRect bounds = Bounds();
	bounds.top = _MenuHeight();
	fFrame = new FrameView(bounds);
	AddChild(fFrame);

	BRect frameBounds = fFrame->Bounds();
	float controlsHeight = ControlBar::PreferredHeight(false);
	fVideo = new VideoView(BRect(kBorder, kBorder,
		frameBounds.right - kBorder, frameBounds.bottom - controlsHeight),
		BMessenger(this));
	fFrame->AddChild(fVideo);
	fPreview = new SeekPreview(fVideo);
	fVideo->AddChild(fPreview);
	fControls = new ControlBar(BRect(0, frameBounds.bottom - controlsHeight
		+ 1, frameBounds.right, frameBounds.bottom), false, BMessenger(this));
	fFrame->AddChild(fControls);

	fHud = new ControlBar(BRect(0, 0, 640, ControlBar::PreferredHeight(true)),
		true, BMessenger(this));
	fHud->Hide();
	fVideo->AddChild(fHud);
	fTopBar = new TopBar(BRect(0, 0, 640, TopBar::PreferredHeight()),
		BMessenger(this));
	fTopBar->Hide();
	fVideo->AddChild(fTopBar);
	fOpenButton = new HudButton(BRect(0, 0, 200, 60), "Open…", GLYPH_OPEN,
		new BMessage(kMsgOpenFile), BMessenger(this));
	fOpenButton->Hide();
	fVideo->AddChild(fOpenButton);

	fVideo->SetPlayer(fPlayer);
	fVideo->SetSubtitleScale(settings().subtitleScale);
	fControls->SetVolume(settings().volume, settings().muted);
	fHud->SetVolume(settings().volume, settings().muted);
	fControls->SetTimeDisplay(settings().timeDisplay);
	fHud->SetTimeDisplay(settings().timeDisplay);
	fPlayer->SetVideoSink(fVideo);

	_Layout();
	_ApplySizeLimits();
	BMobileKit::PrepareWindow(this, [this](bool mobile) { _SetMobileView(mobile); });

	BMessage pulse(kMsgPulse);
	fPulseRunner = new BMessageRunner(BMessenger(this), &pulse,
		kPulseInterval);
}


PlayerWindow::~PlayerWindow()
{
	delete fPulseRunner;
	_RememberPlayback();
	fPreview->Reset();
	if (fExportThread.joinable())
		fExportThread.join();
	if (fAskedForPerformance)
		ask_for_performance(false);
	// Stop every thread before the views they draw into go away.
	fPlayer->SetVideoSink(NULL);
	fPlayer->Close();
	delete fPlayer;
	// No more DirectConnected() calls into a window half taken down.
	Hide();
	Sync();
	// If the app_server gave up on this window's frame buffer access, the
	// stop never came, and BDirectWindow's destructor would wait for it.
	release_dead_direct_connection(this);
	delete fSubtitlePanel;
	if (fInspector.IsValid())
		fInspector.SendMessage(B_QUIT_REQUESTED);
}


// #pragma mark - opening


status_t
PlayerWindow::OpenFile(const entry_ref& ref, bool play, BString* error)
{
	BPath path(&ref);
	if (path.InitCheck() != B_OK) {
		*error = "The file could not be found.";
		return B_ENTRY_NOT_FOUND;
	}

	_RememberPlayback();
	fPreview->Reset();
	fLoopRange = LoopRange();
	fControls->SetLoopRange(fLoopRange);
	fHud->SetLoopRange(fLoopRange);
	fScrubbing = false;
	bigtime_t start = fSeekOnOpen;
	fSeekOnOpen = -1;

	// Full screen stays, for a film opened from its top bar, unless the new
	// one has no moving picture (below).
	fPlayer->SetVideoSink(NULL);
	fPlayer->Close();
	fVideo->SetPlayer(NULL);
	// What a lookup for the file before finds is for that one.
	fSkipGeneration++;
	fSkipSegments = SkipSegments();
	_UpdateSkipButton();

	fPlayer->SetPreferredLanguages(settings().audioLanguage.String(),
		settings().subtitleLanguage.String());
	// The view first, so that the first picture has somewhere to go.
	fVideo->SetPlayer(fPlayer);
	fPlayer->SetVideoSink(fVideo);
	fMemory = fHistory.Load(path.Path());
	if (!settings().rememberPlayback)
		fMemory = {};
	status_t status = fPlayer->Open(path.Path(), error, fMemory);
	fHasFile = status == B_OK;
	fLastSubtitleTrack = -1;
	fLastCaptions = false;
	if (status != B_OK) {
		if (fFullScreen)
			_SetFullScreen(false);
		SetTitle("airTime");
		fVideo->SetInfo("", "");
		fControls->SetMedia(false, false, false);
		fHud->SetMedia(false, false, false);
		fTopBar->SetTitle("");
		_UpdateTopBar();
		_Layout();
		return status;
	}
	fRef = ref;
	be_roster->AddToRecentDocuments(&ref, kAppSignature);

	SetTitle(ref.name);
	// Again, now that the player knows the picture's shape.
	fVideo->SetPlayer(fPlayer);

	bool hasVideo = fPlayer->HasVideo();
	fVideo->SetAudioOnly(!hasVideo);
	BString title = fPlayer->Metadata("title");
	if (title.Length() == 0)
		title = ref.name;
	BString detail = fPlayer->Metadata("artist");
	BString album = fPlayer->Metadata("album");
	if (album.Length() > 0) {
		if (detail.Length() > 0)
			detail << " — ";
		detail << album;
	}
	fVideo->SetInfo(title.String(), detail.String());
	fTopBar->SetTitle(title.String());

	fControls->SetMedia(true, fPlayer->HasMovingVideo(), fPlayer->HasAudio());
	fHud->SetMedia(true, true, fPlayer->HasAudio());
	std::vector<bigtime_t> chapters;
	for (const Chapter& chapter : fPlayer->Chapters())
		chapters.push_back(chapter.start);
	fControls->SetChapters(chapters);
	fHud->SetChapters(chapters);

	// Subtitle files next to the movie with the same name.
	std::vector<BString> sidecars = Player::FindSidecarSubtitles(path.Path());
	int selectedBefore = fPlayer->CurrentSubtitleTrack();
	for (const BString& file : sidecars) {
		BString reason;
		if (fPlayer->AddSubtitleFile(file.String(), &reason) != B_OK)
			fprintf(stderr, "airTime: %s: %s\n", file.String(), reason.String());
	}
	// Found files are offered, not forced on: keep the earlier choice unless
	// the subtitle language preference picks one of them.
	if (!sidecars.empty()) {
		int chosen = selectedBefore;
		BString preferred = settings().subtitleLanguage;
		if (chosen < 0 && preferred.Length() > 0 && preferred != "off") {
			std::vector<TrackInfo> tracks = fPlayer->SubtitleTracks();
			for (size_t i = 0; i < tracks.size(); i++) {
				if (tracks[i].external >= 0
					&& same_language(tracks[i].language.String(),
						preferred.String())) {
					chosen = (int)i;
					break;
				}
			}
		}
		fPlayer->SelectSubtitleTrack(chosen);
	}

	if (fFullScreen && !fPlayer->HasMovingVideo())
		_SetFullScreen(false);
	_Layout();
	if (fFullScreen)
		fResizeAfterFullScreen = true;
	else
		_ResizeToVideo(1.0f);
	_ApplySizeLimits();

	if (start < 0)
		start = PlaybackMemory::Resume(fMemory.position, fPlayer->Duration(), false);
	if (start > 0)
		fPlayer->Seek(start, true);
	if (play)
		fPlayer->Play();
	// The controls stay a moment before they go for the picture.
	fLastActivity = system_time();
	_UpdateControls();
	_LookUpSkipSegments();
	return B_OK;
}


// #pragma mark - skipping intros and credits


/*!	A television episode's intro and credits times, from the web: the
	answer comes as kMsgSkipSegmentsFound. */
void
PlayerWindow::_LookUpSkipSegments()
{
	if (!fHasFile || !settings().skipLookup || !fPlayer->HasMovingVideo())
		return;
	BPath path(&fRef);
	if (path.InitCheck() != B_OK)
		return;
	EpisodeInfo episode = identify_episode(path.Path(), fPlayer->Tags());
	if (!episode.IsEpisode())
		return;
	if (getenv("AIRTIME_TRACE") != NULL) {
		fprintf(stderr, "airTime: looking up \"%s\"%s season %d episode %d\n",
			episode.show.c_str(), episode.year > 0
				? BString().SetToFormat(" (%d)", episode.year).String() : "",
			episode.season, episode.episode);
	}
	start_skip_lookup(episode, fPlayer->Duration(), BMessenger(this),
		fSkipGeneration);
}


void
PlayerWindow::_UpdateSkipButton()
{
	SkipKind kind = kSkipNone;
	bigtime_t target = 0;
	if (fHasFile && !fSkipSegments.Empty() && !fScrubbing
		&& !fPlayer->IsScanning()) {
		int64_t found = 0;
		kind = active_skip(fSkipSegments, fPlayer->Position(),
			fPlayer->Duration(), &found);
		target = found;
	}
	fSkipTarget = target;
	if (kind == fSkipShown)
		return;
	fSkipShown = kind;
	fVideo->SetSkipButton(kind == kSkipIntro ? "Skip Intro"
		: kind == kSkipCredits ? "Skip Credits" : NULL);
}


void
PlayerWindow::_Skip()
{
	if (!fHasFile || fSkipShown == kSkipNone)
		return;
	bigtime_t duration = fPlayer->Duration();
	if (fSkipTarget >= duration - 500000) {
		// Credits to the end: the film is over, as it is when it plays out.
		fPlayer->Seek(duration, true);
	} else
		fPlayer->Seek(fSkipTarget, true);
	fSkipShown = kSkipNone;
	fVideo->SetSkipButton(NULL);
	_UpdateControls();
}


// #pragma mark - menus


static BMenuItem*
item(const char* label, uint32 what, char shortcut = 0, uint32 modifiers = 0)
{
	return new BMenuItem(label, new BMessage(what), shortcut, modifiers);
}


#if __has_include(<WindowEffects.h>)
static const auto sSetEffects
	= (decltype(&set_window_effects))dlsym(RTLD_DEFAULT, "set_window_effects");


static window_color_matrix
picture_color(int32 mode)
{
	switch (mode) {
		case 1:
			return window_color_matrix::Saturation(1.35f);
		case 2:
			return window_color_matrix::Saturation(0);
		case 3:
			return window_color_matrix::Contrast(1.18f);
		case 4:
		{
			window_color_matrix warm;
			warm.values[1][1] = 0.92f;
			warm.values[2][2] = 0.74f;
			return warm;
		}
		default:
			return window_color_matrix();
	}
}
#endif


// Apply after decoding and scaling. The compositor owns the transition,
// including when playback is paused. Saved and exported frames stay original.
void
PlayerWindow::_UpdatePicture(int32 mode, bool animate)
{
#if __has_include(<WindowEffects.h>)
	if (fPictureMenu == NULL || mode < 0 || mode >= fPictureMenu->CountItems())
		return;
	bool video = fHasFile && fPlayer->HasVideo();
	fPictureMenu->SetEnabled(video);
	BRect frame = fVideo->Frame().OffsetByCopy(fFrame->Frame().LeftTop());
	if (!video || !frame.IsValid()) {
		if (fPictureFrame.IsValid())
			sSetEffects(this, NULL, 0);
		fPictureFrame = BRect();
		return;
	}
	if (mode == fPictureMode && (mode == 0 || frame == fPictureFrame))
		return;
	window_effect effect;
	effect.initialFrame = effect.frame = frame;
	effect.initialColor = picture_color(fPictureMode);
	effect.color = picture_color(mode);
	effect.duration = animate ? 180000 : 0;
	if (sSetEffects(this, &effect, 1) == B_OK) {
		fPictureFrame = frame;
		fPictureMode = mode;
	}
	fPictureMenu->ItemAt(fPictureMode)->SetMarked(true);
#endif
}


void
PlayerWindow::_BuildMenus()
{
	fMenuBar = new BMenuBar(BRect(0, 0, Bounds().Width(), 20), "menu bar");

	fFileMenu = new BMenu("File");
	fFileMenu->AddItem(item("Open…", kMsgOpenFile, 'O'));
	fRecentMenu = new BMenu("Open Recent");
	fFileMenu->AddItem(fRecentMenu);
	fFileMenu->AddSeparatorItem();
	fFileMenu->AddItem(item("Add Subtitle File…", kMsgAddSubtitleFile, 'O',
		B_SHIFT_KEY));
#if __has_include(<SceneView.h>)
	if (BScene3D::SceneView::Available())
		fFileMenu->AddItem(item("View 360° Frame" B_UTF8_ELLIPSIS, '360v', 'J'));
#endif
	fFileMenu->AddItem(item("Save Frame", kMsgSaveFrame, 'P'));
	fFileMenu->AddItem(item("Edit Frame in airShot", kMsgEditFrame, 'P', B_SHIFT_KEY));
	fFileMenu->AddSeparatorItem();
	fFileMenu->AddItem(item("Show in Tracker", kMsgShowInTracker));
	fFileMenu->AddItem(item("Movie Inspector", kMsgShowInspector, 'I'));
	fFileMenu->AddSeparatorItem();
	fFileMenu->AddItem(item("Make airTime the Default Player",
		kMsgMakeDefault));
	fFileMenu->AddSeparatorItem();
	fFileMenu->AddItem(item("Close", B_QUIT_REQUESTED, 'W'));
	BMenuItem* quit = item("Quit", B_QUIT_REQUESTED, 'Q');
	quit->SetTarget(be_app);
	fFileMenu->AddItem(quit);
	fMenuBar->AddItem(fFileMenu);

	fViewMenu = new BMenu("View");
	BMessage* half = new BMessage(kMsgSize);
	half->AddFloat("scale", 0.5f);
	fViewMenu->AddItem(new BMenuItem("Half Size", half, '0'));
	BMessage* actual = new BMessage(kMsgSize);
	actual->AddFloat("scale", 1.0f);
	fViewMenu->AddItem(new BMenuItem("Actual Size", actual, '1'));
	BMessage* twice = new BMessage(kMsgSize);
	twice->AddFloat("scale", 2.0f);
	fViewMenu->AddItem(new BMenuItem("Double Size", twice, '2'));
	BMessage* fit = new BMessage(kMsgSize);
	fit->AddFloat("scale", 0.0f);
	fViewMenu->AddItem(new BMenuItem("Fit to Screen", fit, '3'));
	fViewMenu->AddSeparatorItem();
	fViewMenu->AddItem(item("Full Screen", kMsgToggleFullScreen, 'F'));
	fViewMenu->AddSeparatorItem();
	fViewMenu->AddItem(item("Keep Proportions When Resizing", kMsgToggleSnap));
	fViewMenu->AddItem(item("Always on Top", kMsgToggleOnTop));
	fViewMenu->AddItem(item("Draw at Screen Density", kMsgToggleDevicePixels));
	fViewMenu->AddSeparatorItem();
#if __has_include(<WindowEffects.h>)
	if (sSetEffects && composited_desktop()) {
		fPictureMenu = new BMenu("Picture");
		fPictureMenu->SetRadioMode(true);
		for (const char* label : {"Original", "Vivid", "Black and White", "High Contrast", "Warm"}) {
			BMessage* message = new BMessage(kMsgPictureMode);
			message->AddInt32("mode", fPictureMenu->CountItems());
			fPictureMenu->AddItem(new BMenuItem(label, message));
		}
		fPictureMenu->ItemAt(0)->SetMarked(true);
		fViewMenu->AddItem(fPictureMenu);
	}
#endif
	fSubtitleSizeMenu = new BMenu("Subtitle Size");
	const struct { const char* label; float scale; } kSizes[] = {
		{"Small", 0.8f}, {"Medium", 1.0f}, {"Large", 1.25f},
		{"Extra Large", 1.6f}};
	for (const auto& size : kSizes) {
		BMessage* message = new BMessage(kMsgSubtitleSize);
		message->AddFloat("scale", size.scale);
		fSubtitleSizeMenu->AddItem(new BMenuItem(size.label, message));
	}
	fSubtitleSizeMenu->SetRadioMode(true);
	fViewMenu->AddItem(fSubtitleSizeMenu);
	fViewMenu->AddItem(item("Use Hardware Decoding", kMsgToggleHardware));
	fMenuBar->AddItem(fViewMenu);

	fPlaybackMenu = new BMenu("Playback");
	fPlayItem = item("Play", kMsgTogglePlay);
	fPlaybackMenu->AddItem(fPlayItem);
	fPlaybackMenu->AddSeparatorItem();
	fPlaybackMenu->AddItem(item("Go to Beginning", kMsgGoToStart));
	fPlaybackMenu->AddItem(item("Go to End", kMsgGoToEnd));
	fPlaybackMenu->AddItem(item("Go to Time…", kMsgGoToTime, 'G'));
	fChapterMenu = new BMenu("Chapters");
	fPlaybackMenu->AddItem(fChapterMenu);
	fPlaybackMenu->AddSeparatorItem();
	fPlaybackMenu->AddItem(item("Step Forward", kMsgStepForward, B_RIGHT_ARROW,
		B_COMMAND_KEY));
	fPlaybackMenu->AddItem(item("Step Backward", kMsgStepBackward,
		B_LEFT_ARROW, B_COMMAND_KEY));
	fPlaybackMenu->AddSeparatorItem();
	fPlaybackMenu->AddItem(item("Fast Forward", kMsgFastForward, B_RIGHT_ARROW,
		B_COMMAND_KEY | B_SHIFT_KEY));
	fPlaybackMenu->AddItem(item("Rewind", kMsgRewind, B_LEFT_ARROW,
		B_COMMAND_KEY | B_SHIFT_KEY));
	fSpeedMenu = _BuildSpeedMenu("Playback Speed");
	fPlaybackMenu->AddItem(fSpeedMenu);
	fPlaybackMenu->AddSeparatorItem();
	fPlaybackMenu->AddItem(item("Loop", kMsgToggleLoop, 'L'));
	fPlaybackMenu->AddItem(item("Set Loop Start (A)", kMsgMarkLoop, 'B'));
	fPlaybackMenu->AddSeparatorItem();
	fPlaybackMenu->AddItem(item("Remember Position and Delays", kMsgRememberPlayback));
	fPlaybackMenu->AddItem(item("Offer to Skip Intros and Credits",
		kMsgToggleSkipLookup));
	fMenuBar->AddItem(fPlaybackMenu);

	fAudioMenu = new BMenu("Audio");
	fMenuBar->AddItem(fAudioMenu);
	fSubtitleMenu = new BMenu("Subtitles");
	fMenuBar->AddItem(fSubtitleMenu);

	BMenu* help = new BMenu("Help");
	BMenuItem* about = item("About airTime", B_ABOUT_REQUESTED);
	about->SetTarget(be_app);
	help->AddItem(about);
	help->AddItem(item("Keyboard Shortcuts", 'keys'));
	fMenuBar->AddItem(help);

	AddChild(fMenuBar);
	_BuildTrackMenus();
}


BMenu*
PlayerWindow::_BuildSpeedMenu(const char* name)
{
	BMenu* menu = new BMenu(name);
	for (double speed : kSpeeds) {
		BString label;
		if (speed == 1.0)
			label = "Normal";
		else
			label.SetToFormat("%g×", speed);
		BMessage* message = new BMessage(kMsgSetRate);
		message->AddDouble("rate", speed);
		menu->AddItem(new BMenuItem(label.String(), message));
	}
	menu->AddSeparatorItem();
	menu->AddItem(item("Faster", kMsgFaster, ']'));
	menu->AddItem(item("Slower", kMsgSlower, '['));
	return menu;
}


void
PlayerWindow::_BuildTrackMenus()
{
	// Audio
	while (BMenuItem* old = fAudioMenu->RemoveItem((int32)0))
		delete old;
	const std::vector<TrackInfo>& audio = fPlayer->AudioTracks();
	int currentAudio = fPlayer->CurrentAudioTrack();
	for (size_t i = 0; i < audio.size(); i++) {
		BMessage* message = new BMessage(kMsgSelectAudio);
		message->AddInt32("index", (int32)i);
		BMenuItem* menuItem = new BMenuItem(audio[i].Label((int)i + 1).String(),
			message);
		menuItem->SetMarked((int)i == currentAudio);
		fAudioMenu->AddItem(menuItem);
	}
	if (audio.empty()) {
		BMenuItem* none = new BMenuItem("No Sound", NULL);
		none->SetEnabled(false);
		fAudioMenu->AddItem(none);
	}
	fAudioMenu->AddSeparatorItem();
	fAudioMenu->AddItem(item("Volume Up", kMsgVolumeUp, B_UP_ARROW));
	fAudioMenu->AddItem(item("Volume Down", kMsgVolumeDown, B_DOWN_ARROW));
	BMenuItem* mute = item("Mute", kMsgToggleMute, 'M', B_SHIFT_KEY);
	mute->SetMarked(settings().muted);
	fAudioMenu->AddItem(mute);
	fAudioMenu->AddItem(_DelayMenu(true));

	// Subtitles
	while (BMenuItem* old = fSubtitleMenu->RemoveItem((int32)0))
		delete old;
	std::vector<TrackInfo> subtitles = fPlayer->SubtitleTracks();
	int currentSubtitle = fPlayer->CurrentSubtitleTrack();
	BMessage* off = new BMessage(kMsgSelectSubtitle);
	off->AddInt32("index", -1);
	BMenuItem* offItem = new BMenuItem("Off", off);
	offItem->SetMarked(currentSubtitle < 0);
	fSubtitleMenu->AddItem(offItem);
	for (size_t i = 0; i < subtitles.size(); i++) {
		BMessage* message = new BMessage(kMsgSelectSubtitle);
		message->AddInt32("index", (int32)i);
		BMenuItem* menuItem = new BMenuItem(
			subtitles[i].Label((int)i + 1).String(), message);
		menuItem->SetMarked((int)i == currentSubtitle);
		fSubtitleMenu->AddItem(menuItem);
	}
	fSubtitleMenu->AddSeparatorItem();
	BMenuItem* captions = item("Closed Captions", kMsgToggleCaptions, 'C',
		B_SHIFT_KEY);
	captions->SetEnabled(fPlayer->HasCaptions());
	captions->SetMarked(fPlayer->CaptionsEnabled());
	fSubtitleMenu->AddItem(captions);
	fSubtitleMenu->AddSeparatorItem();
	fSubtitleMenu->AddItem(item("Add Subtitle File…", kMsgAddSubtitleFile));
	fSubtitleMenu->AddItem(_DelayMenu(false));
}


void
PlayerWindow::_BuildRecentMenu()
{
	while (BMenuItem* old = fRecentMenu->RemoveItem((int32)0))
		delete old;
	BMessage refs;
	be_roster->GetRecentDocuments(&refs, 12, NULL, kAppSignature);
	entry_ref ref;
	for (int32 i = 0; refs.FindRef("refs", i, &ref) == B_OK; i++) {
		BEntry entry(&ref);
		if (!entry.Exists())
			continue;
		BMessage* message = new BMessage(B_REFS_RECEIVED);
		message->AddRef("refs", &ref);
		BMenuItem* menuItem = new BMenuItem(ref.name, message);
		menuItem->SetTarget(be_app);
		fRecentMenu->AddItem(menuItem);
	}
	fRecentMenu->SetEnabled(fRecentMenu->CountItems() > 0);
}


void
PlayerWindow::_BuildChapterMenu()
{
	while (BMenuItem* old = fChapterMenu->RemoveItem((int32)0))
		delete old;
	const std::vector<Chapter>& chapters = fPlayer->Chapters();
	bigtime_t position = fPlayer->Position();
	for (size_t i = 0; i < chapters.size(); i++) {
		BString label;
		label.SetToFormat("%s\t%s", chapters[i].title.String(),
			format_time(chapters[i].start).String());
		BMessage* message = new BMessage(kMsgChapter);
		message->AddInt32("index", (int32)i);
		BMenuItem* menuItem = new BMenuItem(chapters[i].title.String(),
			message);
		menuItem->SetMarked(position >= chapters[i].start
			&& (i + 1 == chapters.size() || position < chapters[i + 1].start));
		fChapterMenu->AddItem(menuItem);
	}
	fChapterMenu->SetEnabled(!chapters.empty());
}


void
PlayerWindow::_UpdateMenus()
{
	bool open = fHasFile;
	bool video = open && fPlayer->HasMovingVideo();
	bool playing = open && fPlayer->IsPlaying() && !fPlayer->IsScanning();
	fPlayItem->SetLabel(playing ? "Pause" : "Play");

	for (int32 i = 0; BMenuItem* menuItem = fViewMenu->ItemAt(i); i++) {
		BMessage* message = menuItem->Message();
		if (message == NULL)
			continue;
		switch (message->what) {
			case kMsgSize:
			case kMsgToggleFullScreen:
				menuItem->SetEnabled(video);
				if (message->what == kMsgToggleFullScreen)
					menuItem->SetMarked(fFullScreen);
				break;
			case kMsgToggleSnap:
				menuItem->SetMarked(settings().snapToAspect);
				break;
			case kMsgToggleDevicePixels:
				menuItem->SetMarked(settings().devicePixels);
				break;
			case kMsgToggleOnTop:
				menuItem->SetMarked(fAlwaysOnTop);
				break;
			case kMsgToggleHardware:
				menuItem->SetMarked(settings().hardwareDecoding
					&& !settings().noHardwareThisRun);
				break;
		}
	}
	for (int32 i = 0; BMenuItem* menuItem = fSubtitleSizeMenu->ItemAt(i); i++) {
		float scale;
		if (menuItem->Message()->FindFloat("scale", &scale) == B_OK)
			menuItem->SetMarked(fabsf(scale - settings().subtitleScale) < 0.01f);
	}
	for (int32 i = 0; BMenuItem* menuItem = fPlaybackMenu->ItemAt(i); i++) {
		BMessage* message = menuItem->Message();
		if (message != NULL) {
			menuItem->SetEnabled(open);
			if (message->what == kMsgMarkLoop) {
				menuItem->SetLabel(fLoopRange.start < 0 ? "Set Loop Start (A)"
					: fLoopRange.Active() ? "Clear A–B Loop" : "Set Loop End (B)");
				menuItem->SetEnabled(open && fPlayer->Duration() > 0);
			}
			if (message->what == kMsgRememberPlayback) {
				menuItem->SetEnabled(true);
				menuItem->SetMarked(settings().rememberPlayback);
			}
			if (message->what == kMsgToggleLoop)
				menuItem->SetMarked(fPlayer->IsLooping());
			if (message->what == kMsgToggleSkipLookup) {
				// A preference: there whether a film is open or not.
				menuItem->SetEnabled(true);
				menuItem->SetMarked(settings().skipLookup);
			}
			if (message->what == kMsgStepForward
				|| message->what == kMsgStepBackward) {
				menuItem->SetEnabled(video);
			}
		}
	}
	fSpeedMenu->SetEnabled(open);
	double rate = fPlayer->Rate();
	for (int32 i = 0; BMenuItem* menuItem = fSpeedMenu->ItemAt(i); i++) {
		double speed;
		if (menuItem->Message() != NULL
			&& menuItem->Message()->FindDouble("rate", &speed) == B_OK) {
			menuItem->SetMarked(!fPlayer->IsScanning()
				&& fabs(speed - rate) < 0.001);
		}
	}
	for (int32 i = 0; BMenuItem* menuItem = fFileMenu->ItemAt(i); i++) {
		BMessage* message = menuItem->Message();
		if (message != NULL && message->what == '360v')
			menuItem->SetEnabled(video);
		if (message != NULL && (message->what == kMsgSaveFrame
				|| message->what == kMsgEditFrame))
			menuItem->SetEnabled(video && !fExportThread.joinable());
		if (message != NULL && (message->what == kMsgAddSubtitleFile
				|| message->what == kMsgShowInTracker
				|| message->what == kMsgShowInspector)) {
			menuItem->SetEnabled(open);
		}
	}
	_BuildTrackMenus();
	_BuildChapterMenu();
	_BuildRecentMenu();
}


void
PlayerWindow::MenusBeginning()
{
	_UpdateMenus();
}


void
PlayerWindow::_ShowContextMenu(BPoint where)
{
	BPopUpMenu* menu = new BPopUpMenu("context", false, false);
	bool playing = fPlayer->IsPlaying() && !fPlayer->IsScanning();
	menu->AddItem(item(playing ? "Pause" : "Play", kMsgTogglePlay));
	menu->AddItem(item(fFullScreen ? "Exit Full Screen" : "Full Screen",
		kMsgToggleFullScreen));
	menu->AddSeparatorItem();

	BMenu* audio = new BMenu("Audio");
	int currentAudio = fPlayer->CurrentAudioTrack();
	const std::vector<TrackInfo>& audioTracks = fPlayer->AudioTracks();
	for (size_t i = 0; i < audioTracks.size(); i++) {
		BMessage* message = new BMessage(kMsgSelectAudio);
		message->AddInt32("index", (int32)i);
		BMenuItem* menuItem = new BMenuItem(
			audioTracks[i].Label((int)i + 1).String(), message);
		menuItem->SetMarked((int)i == currentAudio);
		audio->AddItem(menuItem);
	}
	audio->SetEnabled(audioTracks.size() > 1);
	menu->AddItem(audio);

	BMenu* subtitles = new BMenu("Subtitles");
	int currentSubtitle = fPlayer->CurrentSubtitleTrack();
	BMessage* off = new BMessage(kMsgSelectSubtitle);
	off->AddInt32("index", -1);
	BMenuItem* offItem = new BMenuItem("Off", off);
	offItem->SetMarked(currentSubtitle < 0);
	subtitles->AddItem(offItem);
	std::vector<TrackInfo> subtitleTracks = fPlayer->SubtitleTracks();
	for (size_t i = 0; i < subtitleTracks.size(); i++) {
		BMessage* message = new BMessage(kMsgSelectSubtitle);
		message->AddInt32("index", (int32)i);
		BMenuItem* menuItem = new BMenuItem(
			subtitleTracks[i].Label((int)i + 1).String(), message);
		menuItem->SetMarked((int)i == currentSubtitle);
		subtitles->AddItem(menuItem);
	}
	if (fPlayer->HasCaptions()) {
		subtitles->AddSeparatorItem();
		BMenuItem* captions = item("Closed Captions", kMsgToggleCaptions);
		captions->SetMarked(fPlayer->CaptionsEnabled());
		subtitles->AddItem(captions);
	}
	menu->AddItem(subtitles);

	BMenu* speed = _BuildSpeedMenu("Speed");
	double rate = fPlayer->Rate();
	for (int32 i = 0; BMenuItem* menuItem = speed->ItemAt(i); i++) {
		double value;
		if (menuItem->Message() != NULL
			&& menuItem->Message()->FindDouble("rate", &value) == B_OK) {
			menuItem->SetMarked(fabs(value - rate) < 0.001);
		}
	}
	menu->AddItem(speed);
	menu->AddSeparatorItem();
	menu->AddItem(_DelayMenu(true));
	menu->AddItem(_DelayMenu(false));
	if (fHasFile && fPlayer->Duration() > 0) {
		menu->AddItem(item(fLoopRange.start < 0 ? "Set Loop Start (A)"
			: fLoopRange.Active() ? "Clear A–B Loop" : "Set Loop End (B)", kMsgMarkLoop));
	}
	if (fPlayer->HasMovingVideo() && !fExportThread.joinable()) {
		menu->AddItem(item("Save Frame", kMsgSaveFrame));
		menu->AddItem(item("Edit Frame in airShot", kMsgEditFrame));
	}
	menu->AddItem(item("Movie Inspector", kMsgShowInspector));

	menu->SetTargetForItems(this);
	for (int32 i = 0; BMenuItem* menuItem = menu->ItemAt(i); i++) {
		if (menuItem->Submenu() != NULL)
			menuItem->Submenu()->SetTargetForItems(this);
	}
	menu->SetAsyncAutoDestruct(true);
	menu->Go(where, true, true, true);
}


// #pragma mark - layout and size


float
PlayerWindow::_MenuHeight() const
{
	if (fMenuBar == NULL || fMenuBar->IsHidden())
		return 0;
	return fMenuBar->Frame().Height() + 1;
}


float
PlayerWindow::_ControlsHeight() const
{
	return ControlBar::PreferredHeight(false);
}


/*!	Shows or hides `view` without unbalancing its hide count. */
static void
set_visible(BView* view, bool visible)
{
	if (view->IsHidden(view) == !visible)
		return;
	if (visible)
		view->Show();
	else
		view->Hide();
}


/*!	How much larger the full screen controls are in the mobile view: the
	controller's play button as large as Mobile Kit's touch targets. */
float
PlayerWindow::_TouchScale() const
{
	return std::max(1.0f, BMobileKit::TargetSize() / 34.0f);
}


/*!	The mobile view is the full screen view in the window the shell gives
	it: black, the controller and the top bar floating over the picture and
	going away while the film plays, and Open… in the middle until there is
	a film. */
void
PlayerWindow::_SetMobileView(bool mobile)
{
	if (fMobile == mobile)
		return;
	if (fSheet.IsValid()) {
		fSheet.SendMessage(B_QUIT_REQUESTED);
		fSheet = BMessenger();
	}
	if (mobile) {
		fDesktopFullScreen = fFullScreen;
		if (fFullScreen) {
			fDesktopVideoFrame = fSavedFrame;
			_SetFullScreen(false);
		}
		SetFeel(B_NORMAL_WINDOW_FEEL);
	}
	fMobile = mobile;
	fResizePending = false;
	if (!mobile)
		_ShowHud(false);

	float scale = mobile ? _TouchScale() : 1.0f;
	fHud->SetScale(scale);
	fTopBar->SetScale(scale);
	fHud->SetShowsFullScreenButton(!mobile);
	fVideo->SetFullScreen(mobile);
	if (mobile) {
		fControls->Hide();
		fMenuBar->Hide();
		_Layout();
		fLastActivity = system_time();
		_ShowHud(true);
	} else {
		fMenuBar->Show();
		fControls->Show();
		SetFeel(fAlwaysOnTop ? B_FLOATING_ALL_WINDOW_FEEL : B_NORMAL_WINDOW_FEEL);
		if (fDesktopFullScreen && fHasFile && fPlayer->HasMovingVideo()) {
			_SetFullScreen(true);
			fSavedFrame = fDesktopVideoFrame;
		}
	}
	_ApplySizeLimits();
	_Layout();
	fVideo->MakeFocus(true);
}


void
PlayerWindow::_Layout()
{
	fPreview->Dismiss();
	BRect bounds = Bounds();
	float menuHeight = _MenuHeight();
	fFrame->MoveTo(0, menuHeight);
	fFrame->ResizeTo(bounds.Width(), bounds.Height() - menuHeight);
	BRect surface = fFrame->Bounds();

	set_visible(fOpenButton, fMobile && !fHasFile);
	if (fFullScreen || fMobile) {
		fVideo->MoveTo(0, 0);
		fVideo->ResizeTo(surface.Width(), surface.Height());
		fFrame->SetGroove(BRect(0, 0, -1, -1));
		BRect video = fVideo->Bounds();
		float scale = fHud->Scale();
		// Closer to the edges on a tablet's smaller screen.
		float edge = roundf((fMobile ? 12 : 24) * scale);
		float hudWidth = std::min(720.0f * scale, std::max(480.0f * scale,
			video.Width() * 0.55f));
		hudWidth = std::min(hudWidth, video.Width() - 2 * edge);
		float hudHeight = fHud->Height();
		fHud->ResizeTo(hudWidth, hudHeight);
		fHud->MoveTo(floorf((video.Width() - hudWidth) / 2),
			video.bottom - hudHeight - (fMobile ? edge : 36));

		float topWidth = std::min(video.Width() - 2 * edge,
			std::max(hudWidth, 960.0f * scale));
		fTopBar->ResizeTo(topWidth, fTopBar->Height());
		fTopBar->MoveTo(floorf((video.Width() - topWidth) / 2), edge);

		BSize open = fOpenButton->PreferredSize(scale);
		fOpenButton->ResizeTo(open.width, open.height);
		fOpenButton->MoveTo(floorf((video.Width() - open.width) / 2),
			floorf((video.Height() - open.height) / 2));

		fVideo->SetSkipButtonFloor(fHud->Frame().top);
		fVideo->UpdateWindowOrigin();
		_UpdatePicture(fPictureMode);
		return;
	}
	fVideo->SetSkipButtonFloor(-1);

	float controlsHeight = _ControlsHeight();
	fControls->MoveTo(0, surface.bottom - controlsHeight + 1);
	fControls->ResizeTo(surface.Width(), controlsHeight - 1);

	bool audioOnly = fHasFile && !fPlayer->HasVideo();
	BRect video;
	if (audioOnly) {
		video.Set(0, 0, surface.right, surface.bottom - controlsHeight);
		fFrame->SetGroove(BRect(0, 0, -1, -1));
	} else {
		video.Set(kBorder, kBorder, surface.right - kBorder,
			surface.bottom - controlsHeight);
		fFrame->SetGroove(video);
	}
	fVideo->MoveTo(video.LeftTop());
	fVideo->ResizeTo(video.Width(), video.Height());
	fVideo->UpdateWindowOrigin();
	_UpdatePicture(fPictureMode);
}


void
PlayerWindow::_ApplySizeLimits()
{
	float minWidth = ControlBar::MinimumWidth(false) + 2 * kBorder;
	float chrome = _MenuHeight() + _ControlsHeight();
	float minHeight;
	if (fHasFile && !fPlayer->HasVideo())
		minHeight = chrome + kAudioInfoHeight;
	else
		minHeight = chrome + kBorder + 90;
	if (fMobile || fFullScreen)
		SetSizeLimits(0, 100000, 0, 100000);
	else
		SetSizeLimits(minWidth - 1, 100000, minHeight - 1, 100000);
}


BRect
PlayerWindow::_ScreenFrame() const
{
	return monitor_frame(fFullScreen ? fSavedFrame : Frame());
}


void
PlayerWindow::_ResizeToVideo(float scale)
{
	if (fMobile || fFullScreen)
		return;
	BRect screen = _ScreenFrame();
	float chrome = _MenuHeight() + _ControlsHeight();
	float width;
	float height;

	if (!fHasFile) {
		width = kEmptyVideoWidth + 2 * kBorder;
		height = chrome + kBorder + kEmptyVideoHeight;
	} else if (!fPlayer->HasVideo()) {
		width = std::max(420.0f, Bounds().Width() + 1);
		height = chrome + kAudioInfoHeight;
	} else {
		double aspect = fPlayer->DisplayAspect();
		float videoHeight = fPlayer->VideoHeight();
		VideoFramePtr cover = fPlayer->CoverArt();
		if (cover.get() != NULL && !fPlayer->HasMovingVideo()) {
			// Album art: a sensible square, not its full resolution.
			videoHeight = std::min(360, cover->frame->height);
		}
		if (videoHeight <= 0)
			videoHeight = 360;
		float videoWidth = roundf(videoHeight * aspect);

		float maxWidth = screen.Width() * 0.92f - 2 * kBorder;
		float maxHeight = screen.Height() * 0.88f - chrome - kBorder - 30;
		if (scale <= 0) {
			scale = std::min(maxWidth / videoWidth, maxHeight / videoHeight);
		} else {
			float fit = std::min(maxWidth / (videoWidth * scale),
				maxHeight / (videoHeight * scale));
			if (fit < 1)
				scale *= fit;
		}
		videoWidth = roundf(videoWidth * scale);
		videoHeight = roundf(videoHeight * scale);
		float minVideoWidth = ControlBar::MinimumWidth(false);
		if (videoWidth < minVideoWidth) {
			videoHeight = roundf(videoHeight * minVideoWidth / videoWidth);
			videoWidth = minVideoWidth;
		}
		width = videoWidth + 2 * kBorder;
		height = chrome + kBorder + videoHeight;
	}

	fIgnoreResize++;
	ResizeTo(width - 1, height - 1);
	fIgnoreResize--;
	fResizePending = false;

	// Keep the window on the screen.
	BRect frame = Frame();
	float x = frame.left;
	float y = frame.top;
	if (frame.right > screen.right - 4)
		x = std::max(screen.left + 4, screen.right - 4 - frame.Width());
	if (frame.bottom > screen.bottom - 4)
		y = std::max(screen.top + 28, screen.bottom - 4 - frame.Height());
	if (x != frame.left || y != frame.top)
		MoveTo(x, y);
	_Layout();
}


void
PlayerWindow::_SnapToAspect()
{
	if (fMobile || fFullScreen || !fHasFile || !fPlayer->HasMovingVideo()
		|| !settings().snapToAspect) {
		return;
	}
	BRect bounds = Bounds();
	float videoWidth = bounds.Width() + 1 - 2 * kBorder;
	double aspect = fPlayer->DisplayAspect();
	if (aspect <= 0 || videoWidth <= 0)
		return;
	float videoHeight = roundf(videoWidth / aspect);
	float height = _MenuHeight() + _ControlsHeight() + kBorder + videoHeight;
	if (fabsf(height - (bounds.Height() + 1)) < 2)
		return;
	fIgnoreResize++;
	ResizeTo(bounds.Width(), height - 1);
	fIgnoreResize--;
	_Layout();
}


void
PlayerWindow::FrameResized(float width, float height)
{
	BWindow::FrameResized(width, height);
	_Layout();
	if (fIgnoreResize == 0 && !fMobile && !fFullScreen) {
		fResizePending = true;
		fResizedAt = system_time();
	}
}


void
PlayerWindow::Zoom(BPoint origin, float width, float height)
{
	// The zoom button toggles between actual size and the screen.
	BRect screen = _ScreenFrame();
	if (Frame().Width() > screen.Width() * 0.8f)
		_ResizeToVideo(1.0f);
	else
		_ResizeToVideo(0);
}


void
PlayerWindow::SetFullScreen(bool fullScreen)
{
	_SetFullScreen(fullScreen);
}


void
PlayerWindow::_SetFullScreen(bool fullScreen)
{
	if (fMobile || fullScreen == fFullScreen)
		return;
	if (fullScreen && (!fHasFile || !fPlayer->HasMovingVideo()))
		return;
	fFullScreen = fullScreen;
	fIgnoreResize++;

	if (fullScreen) {
		fSavedFrame = Frame();
		BRect screen = _ScreenFrame();
		fMenuBar->Hide();
		fControls->Hide();
		_ApplySizeLimits();
		Hide();
		MoveTo(screen.LeftTop());
		ResizeTo(screen.Width(), screen.Height());
		Show();
		SetFeel(B_FLOATING_ALL_WINDOW_FEEL);
		Activate();
		fLastActivity = system_time();
		_ShowHud(true);
	} else {
		_ShowHud(false);
		SetFeel(fAlwaysOnTop ? B_FLOATING_ALL_WINDOW_FEEL
			: B_NORMAL_WINDOW_FEEL);
		Hide();
		fMenuBar->Show();
		fControls->Show();
		MoveTo(fSavedFrame.LeftTop());
		ResizeTo(fSavedFrame.Width(), fSavedFrame.Height());
		_ApplySizeLimits();
		Show();
	}
	bool resize = !fullScreen && fResizeAfterFullScreen;
	fResizeAfterFullScreen = false;
	fVideo->SetFullScreen(fullScreen);
	fControls->SetFullScreen(fullScreen);
	fHud->SetFullScreen(fullScreen);
	_Layout();
	fVideo->MakeFocus(true);
	fIgnoreResize--;
	fResizePending = false;
	// Another film was opened in full screen: the window was the last one's.
	if (resize && fHasFile)
		_ResizeToVideo(1.0f);
}


void
PlayerWindow::_ShowHud(bool show)
{
	if (show == fHudShown)
		return;
	fHudShown = show;
	if (show) {
		_Layout();
		_UpdateTopBar();
		fHud->Show();
		fTopBar->Show();
		fVideo->SetCovered(fTopBar->Frame().bottom, fHud->Frame().top);
		be_app->ShowCursor();
	} else {
		fPreview->Dismiss();
		fHud->Hide();
		fTopBar->Hide();
		fVideo->SetCovered(-1, -1);
		if (fFullScreen || fMobile)
			be_app->ObscureCursor();
	}
}


// #pragma mark - updates


void
PlayerWindow::_UpdateControls()
{
	_UpdateTopBar();
	if (!fHasFile) {
		fControls->SetMedia(false, false, false);
		return;
	}
	bigtime_t position = fPlayer->Position();
	bigtime_t duration = fPlayer->Duration();
	bool playing = fPlayer->IsPlaying();
	bool scanning = fPlayer->IsScanning();
	double rate = fPlayer->Rate();
	if (!fScrubbing) {
		fControls->SetPosition(position, duration);
		fHud->SetPosition(position, duration);
	}
	fControls->SetPlaying(playing);
	fHud->SetPlaying(playing);
	fControls->SetRate(rate, scanning);
	fHud->SetRate(rate, scanning);
}


void
PlayerWindow::_ApplyDevicePixels()
{
	// Called with the window locked. An app_server that does not know the
	// flag refuses it; the window then stays as it was.
	uint32 flags = (Flags() & ~kDirectDevicePixels) | device_pixels_flag();
	if (flags != Flags())
		SetFlags(flags);
}


void
PlayerWindow::_Pulse()
{
	fPulseCount++;
	if (fHasFile)
		_UpdateControls();

	bigtime_t now = system_time();
	fVideo->ExpireMessage(now);

	// AIRTIME_KILL_DIRECT_DAEMON=<seconds>: end the frame buffer access the
	// way the app_server's timeout does, to try what follows.
	static const char* sKillDaemon = getenv("AIRTIME_KILL_DIRECT_DAEMON");
	if (sKillDaemon != NULL && !fDaemonKilled
		&& now - fCreated > (bigtime_t)(atof(sKillDaemon) * 1000000)) {
		fDaemonKilled = true;
		fprintf(stderr, "airTime: ending the direct daemon for a test\n");
		kill_direct_daemon(this);
	}

	bool playing = fHasFile && fPlayer->IsPlaying() && fPlayer->HasMovingVideo()
		&& getenv("AIRTIME_NO_PERFORMANCE_REQUEST") == NULL;
	if (playing != fAskedForPerformance) {
		fAskedForPerformance = playing;
		ask_for_performance(playing);
	}

	// No screen saver while a film plays where it can be seen: putting the
	// pointer where it already is counts as using the computer, as Haiku's
	// MediaPlayer does it.
	if (fHasFile && fPlayer->IsPlaying() && fPlayer->HasMovingVideo()
		&& !IsHidden() && !IsMinimized()
		&& now - fScreenSaverKicked > kScreenSaverInterval) {
		fScreenSaverKicked = now;
		BPoint where;
		uint32 buttons;
		fVideo->GetMouse(&where, &buttons, false);
		if (buttons == 0) {
			fVideo->ConvertToScreen(&where);
			set_mouse_position((int32)where.x, (int32)where.y);
		}
	}

	// Fast forward and rewind held down speed up the longer they are held.
	if (fScanHeld) {
		bigtime_t held = now - fScanPressedAt;
		double rate = 2.0;
		if (held > 1200000)
			rate = 4.0;
		if (held > 2400000)
			rate = 8.0;
		if (held > 3600000)
			rate = 16.0;
		if (held > 5000000)
			rate = 32.0;
		rate *= fScanDirection;
		if (fabs(fPlayer->Rate() - rate) > 0.001)
			fPlayer->SetRate(rate);
	}

	// The full screen controls go away when the mouse rests, unless it
	// rests on them. In the mobile view they go while the film plays (a
	// finger leaves the pointer where it last touched).
	bool hides = fFullScreen || (fMobile && fHasFile && fPlayer->IsPlaying()
		&& fPlayer->HasMovingVideo());
	if (hides && fHudShown && !fHud->IsTracking() && !fTopBar->IsTracking()
		&& now - fLastActivity > kHudTimeout) {
		BPoint where;
		uint32 buttons;
		fHud->GetMouse(&where, &buttons, false);
		bool over = fHud->Bounds().Contains(where);
		fTopBar->GetMouse(&where, &buttons, false);
		over = over || fTopBar->Bounds().Contains(where);
		if (fMobile || !over)
			_ShowHud(false);
	}

	// QuickTime kept the window in the film's proportions; do it once the
	// user has let go of the resize corner.
	if (fResizePending && now - fResizedAt > 300000) {
		BPoint where;
		uint32 buttons;
		fFrame->GetMouse(&where, &buttons, false);
		if (buttons == 0) {
			fResizePending = false;
			_SnapToAspect();
		}
	}

	_UpdateSkipButton();

	if (fInspector.IsValid() && fPulseCount % 5 == 0)
		_UpdateInspector();
}


void
PlayerWindow::_UpdateInspector()
{
	BMessage update(kMsgInspectorUpdate);
	auto add = [&update](const char* label, const BString& value) {
		update.AddString("label", label);
		update.AddString("value", value);
	};
	if (!fHasFile) {
		add("Source", "No movie");
		fInspector.SendMessage(&update);
		return;
	}
	update.AddString("title", fRef.name);
	BPath path(&fRef);
	add("Source", path.Path());
	add("Format", fPlayer->FormatName());

	BString size;
	int64 bytes = fPlayer->FileSize();
	if (bytes > 1024LL * 1024 * 1024)
		size.SetToFormat("%.2f GB", bytes / (1024.0 * 1024 * 1024));
	else if (bytes > 0)
		size.SetToFormat("%.1f MB", bytes / (1024.0 * 1024));
	add("Data Size", size);
	BString rate;
	if (fPlayer->BitRate() > 0)
		rate.SetToFormat("%.2f Mbit/s", fPlayer->BitRate() / 1e6);
	add("Data Rate", rate);
	add("Duration", format_time(fPlayer->Duration(), true));
	add("Current Time", format_time(fPlayer->Position(), true));

	if (fPlayer->HasMovingVideo()) {
		const TrackInfo& video = fPlayer->VideoTrack();
		BString format;
		format.SetToFormat("%s, %d × %d", video.codec.String(), video.width,
			video.height);
		add("Video", format);
		BString frameRate;
		PlayerStats stats = fPlayer->Stats();
		frameRate.SetToFormat("%.3f fps (playing at %.1f)", video.frameRate,
			stats.displayRate);
		add("Movie FPS", frameRate);
		BString decoder = fPlayer->VideoDecoderName();
		decoder << (fPlayer->VideoDecoderIsHardware() ? " — hardware"
			: " — processor");
		add("Decoder", decoder);
		BString note = fPlayer->HardwareDecoderNote();
		if (note.Length() > 0 && !fPlayer->VideoDecoderIsHardware())
			add("Not in Hardware", note);
		BRect shown = fVideo->VideoFrame();
		BString current;
		current.SetToFormat("%d × %d", shown.IntegerWidth() + 1,
			shown.IntegerHeight() + 1);
		add("Current Size", current);
		BString frames;
		frames.SetToFormat("%" B_PRId64 " shown, %" B_PRId64 " dropped",
			stats.framesShown, stats.framesDropped);
		add("Frames", frames);
	}
	int audioIndex = fPlayer->CurrentAudioTrack();
	if (audioIndex >= 0) {
		const TrackInfo& audio = fPlayer->AudioTracks()[audioIndex];
		add("Audio", audio.Label(audioIndex + 1));
		BString detail;
		detail.SetToFormat("%d Hz, %s", audio.sampleRate,
			fPlayer->AudioDecoderName().String());
		add("Audio Decoder", detail);
	} else if (!fPlayer->HasAudio())
		add("Audio", fPlayer->AudioDecoderName());
	int subtitle = fPlayer->CurrentSubtitleTrack();
	if (subtitle >= 0) {
		std::vector<TrackInfo> tracks = fPlayer->SubtitleTracks();
		add("Subtitles", tracks[subtitle].Label(subtitle + 1));
	} else
		add("Subtitles", "Off");
	if (fPlayer->HasCaptions())
		add("Captions", fPlayer->CaptionsEnabled() ? "On" : "Available");
	BString speed;
	if (fPlayer->IsScanning())
		speed.SetToFormat("scanning at %g×", fPlayer->Rate());
	else
		speed.SetToFormat("%g×", fPlayer->Rate());
	add("Playback Speed", speed);
	fInspector.SendMessage(&update);
}


void
PlayerWindow::_ShowMessage(const char* format, ...)
{
	char text[256];
	va_list arguments;
	va_start(arguments, format);
	vsnprintf(text, sizeof(text), format, arguments);
	va_end(arguments);
	fVideo->ShowMessage(text);
}


// #pragma mark - actions


void
PlayerWindow::_RememberPlayback()
{
	if (!fHasFile || !settings().rememberPlayback)
		return;
	fMemory.position = PlaybackMemory::Resume(fPlayer->Position(),
		fPlayer->Duration(), fPlayer->AtEnd());
	fHistory.Save(fMemory);
}


BMenu*
PlayerWindow::_DelayMenu(bool audio)
{
	BString label;
	label.SetToFormat("%s Delay (%+.1f s)", audio ? "Audio" : "Subtitle",
		(audio ? fMemory.audio : fMemory.subtitles) / 1e6);
	BMenu* menu = new BMenu(label.String());
	menu->AddItem(item("Earlier by 0.1 s",
		audio ? kMsgAudioEarlier : kMsgSubtitleEarlier));
	menu->AddItem(item("Later by 0.1 s",
		audio ? kMsgAudioLater : kMsgSubtitleLater));
	menu->AddItem(item("Reset Delay", audio ? kMsgAudioReset : kMsgSubtitleReset));
	menu->SetEnabled(fHasFile && fPlayer->HasMovingVideo()
		&& (audio ? fPlayer->HasAudio() : !fPlayer->SubtitleTracks().empty()
			|| fPlayer->HasCaptions()));
	return menu;
}


void
PlayerWindow::_ChangeDelay(uint32 what)
{
	bool audio = what == kMsgAudioEarlier || what == kMsgAudioLater
		|| what == kMsgAudioReset;
	if (!fHasFile || !fPlayer->HasMovingVideo() || (audio && !fPlayer->HasAudio()))
		return;
	if (!audio && fPlayer->SubtitleTracks().empty() && !fPlayer->HasCaptions())
		return;
	bigtime_t& delay = audio ? fMemory.audio : fMemory.subtitles;
	if (what == kMsgAudioEarlier || what == kMsgSubtitleEarlier)
		delay -= PlaybackMemory::kStep;
	else if (what == kMsgAudioLater || what == kMsgSubtitleLater)
		delay += PlaybackMemory::kStep;
	else
		delay = 0;
	fMemory.Clamp();
	if (audio)
		fPlayer->SetAudioDelay(delay);
	else
		fPlayer->SetSubtitleDelay(delay);
	_ShowMessage("%s delay %+.1f s", audio ? "Audio" : "Subtitle", delay / 1e6);
}


void
PlayerWindow::_MarkLoop(bool clear)
{
	if (!fHasFile || fPlayer->Duration() <= 0)
		return;
	if (clear)
		fLoopRange = LoopRange();
	else if (!fLoopRange.Mark(fPlayer->Position())) {
		_ShowMessage("Choose an end after A");
		return;
	}
	fPlayer->SetLoopRange(fLoopRange);
	fControls->SetLoopRange(fLoopRange);
	fHud->SetLoopRange(fLoopRange);
	if (fLoopRange.Active())
		_ShowMessage("Loop %s – %s", format_time(fLoopRange.start, true).String(),
			format_time(fLoopRange.end, true).String());
	else if (fLoopRange.start >= 0)
		_ShowMessage("Loop start %s", format_time(fLoopRange.start, true).String());
	else
		_ShowMessage("A–B loop cleared");
}


void
PlayerWindow::_SaveFrame(bool edit)
{
	if (!fHasFile || !fPlayer->HasMovingVideo() || fExportThread.joinable())
		return;
	VideoFramePtr frame = fPlayer->DisplayedFrame();
	if (!frame) {
		_ShowMessage("No frame available yet");
		return;
	}
	fExportThread = std::thread(export_frame, frame, fPlayer->Path(),
		fPlayer->VideoTrack().stream, fPlayer->VideoWidth(), fPlayer->VideoHeight(),
		edit, BMessenger(this));
}


void
PlayerWindow::_HandleScanPress(int direction)
{
	if (!fHasFile)
		return;
	fScanHeld = true;
	fScanDirection = direction;
	fScanPressedAt = system_time();
	fScanWasScanning = fPlayer->IsScanning() || fabs(fPlayer->Rate() - 1) > 0.01;
	fScanStartRate = fPlayer->Rate();
	if (!fScanWasScanning)
		fScanWasPlaying = fPlayer->IsPlaying();
	fPlayer->SetRate(2.0 * direction);
	if (!fPlayer->IsPlaying())
		fPlayer->Play();
}


void
PlayerWindow::_HandleScanRelease(int direction, bigtime_t held)
{
	if (!fScanHeld)
		return;
	fScanHeld = false;
	if (held < 300000) {
		// A click: keep going, faster with each click in the same direction.
		double rate = 2.0 * direction;
		if (fScanWasScanning && fScanStartRate * direction > 0) {
			rate = fScanStartRate * 2;
			if (fabs(rate) > kMaxScanRate)
				rate = 2.0 * direction;
			if (fabs(rate) < 2)
				rate = 2.0 * direction;
		}
		fPlayer->SetRate(rate);
		if (!fPlayer->IsPlaying())
			fPlayer->Play();
		_ShowMessage(direction > 0 ? "Fast forward %g×" : "Rewind %g×",
			fabs(rate));
		return;
	}
	// Held down: back to how it was.
	fPlayer->SetRate(1.0);
	if (fScanWasPlaying)
		fPlayer->Play();
	else
		fPlayer->Pause();
}


void
PlayerWindow::_HandleJKL(int key)
{
	if (!fHasFile)
		return;
	double rate = fPlayer->Rate();
	bool playing = fPlayer->IsPlaying();
	if (key == 0) {
		fPlayer->Pause();
		fPlayer->SetRate(1.0);
		fPlayer->Pause();
		return;
	}
	double next;
	if (key > 0) {
		if (!playing || rate < 0)
			next = 1.0;
		else
			next = std::min(kMaxScanRate, rate < 1 ? 1.0 : rate * 2);
	} else {
		if (!playing || rate > 0)
			next = -1.0;
		else
			next = std::max(-kMaxScanRate, rate * 2);
	}
	fPlayer->SetRate(next);
	if (!fPlayer->IsPlaying())
		fPlayer->Play();
	if (next != 1.0)
		_ShowMessage("%s%g×", next < 0 ? "−" : "", fabs(next));
}


void
PlayerWindow::_StepSpeed(int direction)
{
	double rate = fPlayer->Rate();
	if (fPlayer->IsScanning())
		rate = 1.0;
	int index = 0;
	for (int i = 0; i < kSpeedCount; i++) {
		if (kSpeeds[i] <= rate + 0.001)
			index = i;
	}
	index += direction;
	if (index < 0)
		index = 0;
	if (index >= kSpeedCount)
		index = kSpeedCount - 1;
	fPlayer->SetRate(kSpeeds[index]);
	_ShowMessage("Speed %g×", kSpeeds[index]);
}


void
PlayerWindow::_SetVolume(float volume)
{
	volume = volume < 0 ? 0 : volume > 1 ? 1 : volume;
	settings().volume = volume;
	settings().muted = false;
	fPlayer->SetVolume(volume);
	fPlayer->SetMuted(false);
	fControls->SetVolume(volume, false);
	fHud->SetVolume(volume, false);
}


void
PlayerWindow::_HandleClick(int32 clicks)
{
	if (!fHasFile)
		return;
	if (fMobile) {
		// A tap on the picture shows the controls or puts them away; the
		// play button plays.
		fLastActivity = system_time();
		_ShowHud(!fHudShown);
		return;
	}
	if (clicks >= 2) {
		// The first click of the two toggled playing; undo that.
		fPlayer->TogglePlaying();
		_SetFullScreen(!fFullScreen);
		return;
	}
	if (fFullScreen && !fHudShown) {
		fLastActivity = system_time();
		_ShowHud(true);
	}
	fPlayer->TogglePlaying();
	_UpdateControls();
}


static bool
is_subtitle_file(const char* name)
{
	BString extension(name);
	int32 dot = extension.FindLast('.');
	if (dot < 0)
		return false;
	extension.Remove(0, dot + 1);
	extension.ToLower();
	return extension == "srt" || extension == "ass" || extension == "ssa"
		|| extension == "vtt" || extension == "idx" || extension == "smi"
		|| extension == "sami";
}


void
PlayerWindow::_HandleDrop(BMessage* message)
{
	entry_ref ref;
	for (int32 i = 0; message->FindRef("refs", i, &ref) == B_OK; i++) {
		if (is_subtitle_file(ref.name)) {
			if (fHasFile)
				_AddSubtitleFile(ref);
			continue;
		}
		// A film dropped on the window replaces this one.
		BString error;
		if (OpenFile(ref, settings().autoPlay, &error) != B_OK) {
			BString text;
			text.SetToFormat("“%s” cannot be played.\n\n%s", ref.name,
				error.String());
			BAlert* alert = new BAlert("airTime", text.String(), "OK", NULL,
				NULL, B_WIDTH_AS_USUAL, B_STOP_ALERT);
			alert->Go(NULL);
		}
		break;
	}
}


void
PlayerWindow::_AddSubtitleFile(const entry_ref& ref)
{
	BPath path(&ref);
	BString error;
	if (fPlayer->AddSubtitleFile(path.Path(), &error) != B_OK) {
		BString text;
		text.SetToFormat("The subtitles in “%s” cannot be used: %s.",
			ref.name, error.String());
		BAlert* alert = new BAlert("airTime", text.String(), "OK", NULL, NULL,
			B_WIDTH_AS_USUAL, B_WARNING_ALERT);
		alert->Go(NULL);
		return;
	}
	_ShowMessage("Subtitles: %s", ref.name);
	fVideo->Refresh();
}


void
PlayerWindow::_CycleSubtitles()
{
	std::vector<TrackInfo> tracks = fPlayer->SubtitleTracks();
	int current = fPlayer->CurrentSubtitleTrack();
	int next = current + 1;
	if (next >= (int)tracks.size())
		next = -1;
	fPlayer->SelectSubtitleTrack(next);
	if (next < 0)
		_ShowMessage("Subtitles off");
	else
		_ShowMessage("Subtitles: %s", tracks[next].Label(next + 1).String());
	fVideo->Refresh();
}


void
PlayerWindow::_CycleAudio()
{
	const std::vector<TrackInfo>& tracks = fPlayer->AudioTracks();
	if (tracks.size() < 2)
		return;
	int next = (fPlayer->CurrentAudioTrack() + 1) % (int)tracks.size();
	fPlayer->SelectAudioTrack(next);
	_ShowMessage("Audio: %s", tracks[next].Label(next + 1).String());
}


/*!	A choice in a track picker: a check mark on the one in use. */
static BString
choice_label(const BString& label, bool current)
{
	if (!current)
		return label;
	BString marked("✓ ");
	marked << label;
	return marked;
}


void
PlayerWindow::_ShowAudioPicker(BRect button)
{
	if (!fHasFile)
		return;
	const std::vector<TrackInfo>& tracks = fPlayer->AudioTracks();
	int current = fPlayer->CurrentAudioTrack();
	if (fMobile) {
		BMobileKit::ActionSheet* sheet
			= new BMobileKit::ActionSheet(this, "Audio");
		for (size_t i = 0; i < tracks.size(); i++) {
			BMessage message(kMsgSelectAudio);
			message.AddInt32("index", (int32)i);
			sheet->AddAction(choice_label(tracks[i].Label((int)i + 1),
				(int)i == current).String(), message);
		}
		fSheet = BMessenger(sheet);
		sheet->Open();
		return;
	}
	BPopUpMenu* menu = new BPopUpMenu("audio", false, false);
	for (size_t i = 0; i < tracks.size(); i++) {
		BMessage* message = new BMessage(kMsgSelectAudio);
		message->AddInt32("index", (int32)i);
		BMenuItem* menuItem = new BMenuItem(tracks[i].Label((int)i + 1)
			.String(), message);
		menuItem->SetMarked((int)i == current);
		menu->AddItem(menuItem);
	}
	menu->SetTargetForItems(this);
	menu->SetAsyncAutoDestruct(true);
	menu->Go(button.LeftBottom() + BPoint(0, 4), true, true, button, true);
}


/*!	Off, each subtitle track and the closed captions, one of them at a time,
	and a subtitle file to add. */
void
PlayerWindow::_ShowSubtitlePicker(BRect button)
{
	if (!fHasFile)
		return;
	std::vector<TrackInfo> tracks = fPlayer->SubtitleTracks();
	int current = fPlayer->CurrentSubtitleTrack();
	bool captions = fPlayer->CaptionsEnabled();
	struct Choice {
		BString label;
		bool current;
		BMessage message;
	};
	std::vector<Choice> choices;
	auto add = [&](const BString& label, bool marked, int32 index,
			bool withCaptions) {
		BMessage message(kMsgSelectSubtitle);
		message.AddInt32("index", index);
		message.AddBool("captions", withCaptions);
		choices.push_back({label, marked, message});
	};
	add("Off", current < 0 && !captions, -1, false);
	for (size_t i = 0; i < tracks.size(); i++)
		add(tracks[i].Label((int)i + 1), (int)i == current, (int32)i, false);
	if (fPlayer->HasCaptions())
		add("Closed Captions", captions, -1, true);

	if (fMobile) {
		BMobileKit::ActionSheet* sheet
			= new BMobileKit::ActionSheet(this, "Subtitles");
		for (const Choice& choice : choices) {
			sheet->AddAction(choice_label(choice.label, choice.current)
				.String(), choice.message);
		}
		sheet->AddAction("Add Subtitle File…", BMessage(kMsgAddSubtitleFile));
		fSheet = BMessenger(sheet);
		sheet->Open();
		return;
	}
	BPopUpMenu* menu = new BPopUpMenu("subtitles", false, false);
	for (const Choice& choice : choices) {
		BMenuItem* menuItem = new BMenuItem(choice.label.String(),
			new BMessage(choice.message));
		menuItem->SetMarked(choice.current);
		menu->AddItem(menuItem);
	}
	menu->AddSeparatorItem();
	menu->AddItem(item("Add Subtitle File…", kMsgAddSubtitleFile));
	menu->SetTargetForItems(this);
	menu->SetAsyncAutoDestruct(true);
	menu->Go(button.LeftBottom() + BPoint(0, 4), true, true, button, true);
}


/*!	The CC switch: whatever subtitles or captions are shown go away, and
	come back as they were; the first time, the track in the preferred
	language, else the first one, else the closed captions. */
void
PlayerWindow::_ToggleSubtitlesShown()
{
	if (!fHasFile)
		return;
	std::vector<TrackInfo> tracks = fPlayer->SubtitleTracks();
	int current = fPlayer->CurrentSubtitleTrack();
	bool hasCaptions = fPlayer->HasCaptions();
	bool captions = fPlayer->CaptionsEnabled();
	if (current >= 0 || captions) {
		fLastSubtitleTrack = current;
		fLastCaptions = captions;
		fPlayer->SelectSubtitleTrack(-1);
		if (captions)
			fPlayer->SetCaptionsEnabled(false);
		settings().subtitleLanguage = "off";
		_ShowMessage("Subtitles off");
	} else {
		int track = -1;
		bool showCaptions = false;
		if (fLastSubtitleTrack >= 0 && fLastSubtitleTrack < (int)tracks.size()) {
			track = fLastSubtitleTrack;
			showCaptions = fLastCaptions && hasCaptions;
		} else if (fLastCaptions && hasCaptions)
			showCaptions = true;
		else if (!tracks.empty()) {
			track = 0;
			BString preferred = fPlayer->AudioTracks().empty() ? BString()
				: fPlayer->AudioTracks()[std::max(0,
					fPlayer->CurrentAudioTrack())].language;
			for (size_t i = 0; i < tracks.size(); i++) {
				if (preferred.Length() > 0 && same_language(
						tracks[i].language.String(), preferred.String())) {
					track = (int)i;
					break;
				}
			}
		} else if (hasCaptions)
			showCaptions = true;
		else {
			_ShowMessage("No subtitles");
			return;
		}
		if (track >= 0) {
			fPlayer->SelectSubtitleTrack(track);
			if (tracks[track].language.Length() > 0)
				settings().subtitleLanguage = tracks[track].language;
		}
		if (showCaptions)
			fPlayer->SetCaptionsEnabled(true);
		if (track >= 0)
			_ShowMessage("Subtitles: %s", tracks[track].Label(track + 1).String());
		else
			_ShowMessage("Closed captions on");
	}
	fVideo->Refresh();
	_UpdateTopBar();
}


void
PlayerWindow::_UpdateTopBar()
{
	if (!fHasFile) {
		fTopBar->SetTracks(false, 0, 0, false);
		return;
	}
	bool captions = fPlayer->HasCaptions();
	int subtitles = (int)fPlayer->SubtitleTracks().size();
	fTopBar->SetTracks(true, (int)fPlayer->AudioTracks().size(),
		subtitles + (captions ? 1 : 0),
		fPlayer->CurrentSubtitleTrack() >= 0
			|| (captions && fPlayer->CaptionsEnabled()));
}


void
PlayerWindow::_GoToChapter(int step)
{
	const std::vector<Chapter>& chapters = fPlayer->Chapters();
	if (chapters.empty())
		return;
	bigtime_t position = fPlayer->Position();
	int current = 0;
	for (size_t i = 0; i < chapters.size(); i++) {
		if (chapters[i].start <= position + 500000)
			current = (int)i;
	}
	int target = current + step;
	// Going back from a few seconds into a chapter restarts it.
	if (step < 0 && position - chapters[current].start > 3000000)
		target = current;
	if (target < 0)
		target = 0;
	if (target >= (int)chapters.size())
		return;
	fPlayer->Seek(chapters[target].start, true);
	_ShowMessage("%s", chapters[target].title.String());
}


// #pragma mark - messages


bool
PlayerWindow::QuitRequested()
{
	settings().Save();
	if (fInspector.IsValid())
		fInspector.SendMessage(B_QUIT_REQUESTED);
	if (be_app->CountWindows() <= 1 + (fInspector.IsValid() ? 1 : 0))
		be_app->PostMessage(B_QUIT_REQUESTED);
	return true;
}


void
PlayerWindow::DirectConnected(direct_buffer_info* info)
{
	fVideo->DirectConnected(info);
	BDirectWindow::DirectConnected(info);
}


void
PlayerWindow::WindowActivated(bool active)
{
	BWindow::WindowActivated(active);
	if (active)
		fVideo->MakeFocus(true);
	else
		fPreview->Dismiss();
}


void
PlayerWindow::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case BMobileKit::B_MOBILE_WINDOW_QUERY:
		{
			BMessage reply(B_REPLY);
			reply.AddBool("primary", true);
			message->SendReply(&reply);
			break;
		}
		case BMobileKit::B_MOBILE_VIEW_CHANGED:
			_SetMobileView(message->GetBool("mobile", false));
			break;
		case kMsgPulse:
			_Pulse();
			break;

		case kMsgPlayerStateChanged:
		case kMsgPlayerEnded:
			_UpdateControls();
			if (message->what == kMsgPlayerEnded && (fFullScreen || fMobile))
				_ShowHud(true);
			break;
		case kMsgPlayerTracksChanged:
			fVideo->Refresh();
			break;
		case kMsgPlayerDecoderChanged:
			if (fInspector.IsValid())
				_UpdateInspector();
			break;
		case kMsgPlayerError:
		{
			BString error;
			message->FindString("error", &error);
			BAlert* alert = new BAlert("airTime", error.String(), "OK", NULL,
				NULL, B_WIDTH_AS_USUAL, B_WARNING_ALERT);
			alert->Go(NULL);
			break;
		}

		case kMsgPreview:
		{
			bigtime_t time = message->GetInt64("time", -1);
			bool hud = message->GetBool("hud", false);
			if (time < 0 || !fHasFile || !fPlayer->HasMovingVideo()
				|| hud != (fFullScreen || fMobile) || (hud && !fHudShown)) {
				fPreview->Dismiss();
				break;
			}
			float x = message->GetFloat("x", 0)
				+ (hud ? fHud->Frame().left : -fVideo->Frame().left);
			float bottom = hud ? fHud->Frame().top - 8 : fVideo->Bounds().bottom - 6;
			fPreview->Preview(fPlayer->Path(), fPlayer->VideoTrack().stream,
				fPlayer->DisplayAspect(), time, x, bottom);
			break;
		}
		case kMsgMarkLoop:
		case kMsgClearLoop:
			_MarkLoop(message->what == kMsgClearLoop);
			break;
		case kMsgRememberPlayback:
			settings().rememberPlayback = !settings().rememberPlayback;
			if (!settings().rememberPlayback)
				PlaybackHistory::Clear();
			settings().Save();
			break;
		case kMsgAudioEarlier:
		case kMsgAudioLater:
		case kMsgAudioReset:
		case kMsgSubtitleEarlier:
		case kMsgSubtitleLater:
		case kMsgSubtitleReset:
			_ChangeDelay(message->what);
			break;
#if __has_include(<SceneView.h>)
		case '360v':
		{
			VideoFramePtr frame = fHasFile ? fPlayer->DisplayedFrame() : VideoFramePtr();
			if (frame)
				(new PanoramaWindow(frame, Frame()))->Show();
			else
				_ShowMessage("No frame available yet");
			break;
		}
#endif
		case kMsgSaveFrame:
		case kMsgEditFrame:
			_SaveFrame(message->what == kMsgEditFrame);
			break;
		case kMsgFrameSaved:
			if (fExportThread.joinable())
				fExportThread.join();
			if (message->GetInt32("status", B_ERROR) != B_OK)
				_ShowMessage("Could not save the frame");
			else if (!message->GetBool("opened", true))
				_ShowMessage("airShot unavailable. Saved in Pictures/airTime");
			else
				_ShowMessage("Saved in Pictures/airTime");
			break;

		case kMsgTogglePlay:
			if (fHasFile) {
				if (fPlayer->IsScanning()) {
					fPlayer->SetRate(1.0);
					fPlayer->Play();
				} else
					fPlayer->TogglePlaying();
				_UpdateControls();
			}
			break;
		case kMsgPlay:
			fPlayer->Play();
			break;
		case kMsgPause:
			fPlayer->Pause();
			break;
		case kMsgGoToStart:
			if (fHasFile)
				fPlayer->Seek(0, true);
			break;
		case kMsgGoToEnd:
			if (fHasFile) {
				fPlayer->Pause();
				fPlayer->Seek(fPlayer->Duration(), true);
			}
			break;
		case kMsgScanPress:
			_HandleScanPress(message->GetInt32("direction", 1));
			break;
		case kMsgScanRelease:
			_HandleScanRelease(message->GetInt32("direction", 1),
				message->GetInt64("held", 0));
			break;
		case kMsgFastForward:
		case kMsgRewind:
		{
			int direction = message->what == kMsgFastForward ? 1 : -1;
			fScanHeld = true;
			fScanDirection = direction;
			fScanPressedAt = system_time();
			fScanWasScanning = fPlayer->IsScanning()
				|| fabs(fPlayer->Rate() - 1) > 0.01;
			fScanStartRate = fPlayer->Rate();
			if (!fScanWasScanning)
				fScanWasPlaying = fPlayer->IsPlaying();
			_HandleScanRelease(direction, 0);
			break;
		}
		case kMsgSeekTo:
		{
			if (!fHasFile)
				break;
			bigtime_t time = message->GetInt64("time", 0);
			bool final = message->GetBool("final", true);
			if (!final) {
				if (!fScrubbing) {
					fScrubbing = true;
					fScrubWasPlaying = fPlayer->IsPlaying()
						&& !fPlayer->IsScanning();
					if (fScrubWasPlaying)
						fPlayer->Pause();
				}
				fPlayer->Seek(time, false);
			} else {
				fPlayer->Seek(time, true);
				if (fScrubbing && fScrubWasPlaying)
					fPlayer->Play();
				fScrubbing = false;
			}
			break;
		}
		case kMsgSeekBy:
			if (fHasFile) {
				bigtime_t target = fPlayer->Position()
					+ message->GetInt64("delta", 0);
				fPlayer->Seek(std::max((bigtime_t)0, target), true);
				_ShowMessage("%s", format_time(std::max((bigtime_t)0,
					target)).String());
			}
			break;
		case kMsgStepForward:
			fPlayer->StepFrame(1);
			break;
		case kMsgStepBackward:
			fPlayer->StepFrame(-1);
			break;
		case kMsgGoToTime:
			if (fHasFile) {
				GoToTimeWindow* window = new GoToTimeWindow(this,
					fPlayer->Position(), fPlayer->Duration());
				window->Show();
			}
			break;
		case kMsgGoToTimeDone:
			fPlayer->Seek(message->GetInt64("time", 0), true);
			break;
		case kMsgChapter:
		{
			int32 index;
			if (message->FindInt32("index", &index) == B_OK) {
				const std::vector<Chapter>& chapters = fPlayer->Chapters();
				if (index >= 0 && index < (int32)chapters.size())
					fPlayer->Seek(chapters[index].start, true);
			} else
				_GoToChapter(message->GetInt32("step", 1));
			break;
		}
		case kMsgSetRate:
		{
			double rate = message->GetDouble("rate", 1.0);
			fPlayer->SetRate(rate);
			if (!fPlayer->IsPlaying() && rate != 1.0)
				fPlayer->Play();
			_ShowMessage(rate == 1.0 ? "Normal speed" : "Speed %g×", rate);
			break;
		}
		case kMsgFaster:
			_StepSpeed(1);
			break;
		case kMsgSlower:
			_StepSpeed(-1);
			break;
		case kMsgJKL:
			_HandleJKL(message->GetInt32("key", 0));
			break;
		case kMsgToggleLoop:
			settings().loop = !fPlayer->IsLooping();
			fPlayer->SetLooping(settings().loop);
			_ShowMessage(settings().loop ? "Loop on" : "Loop off");
			break;

		case kMsgSetVolume:
			_SetVolume(message->GetFloat("volume", 1.0f));
			break;
		case kMsgVolumeUp:
		case kMsgVolumeDown:
		{
			float volume = settings().muted ? 0 : settings().volume;
			volume += message->what == kMsgVolumeUp ? 0.1f : -0.1f;
			_SetVolume(volume);
			_ShowMessage("Volume %d%%", (int)roundf(settings().volume * 100));
			break;
		}
		case kMsgToggleMute:
			settings().muted = !settings().muted;
			fPlayer->SetMuted(settings().muted);
			fControls->SetVolume(settings().volume, settings().muted);
			fHud->SetVolume(settings().volume, settings().muted);
			_ShowMessage(settings().muted ? "Sound off" : "Sound on");
			break;
		case kMsgSelectAudio:
		{
			int32 index = message->GetInt32("index", 0);
			fPlayer->SelectAudioTrack(index);
			const std::vector<TrackInfo>& tracks = fPlayer->AudioTracks();
			if (index >= 0 && index < (int32)tracks.size()) {
				_ShowMessage("Audio: %s",
					tracks[index].Label(index + 1).String());
				if (tracks[index].language.Length() > 0)
					settings().audioLanguage = tracks[index].language;
			}
			break;
		}
		case kMsgCycleAudio:
			_CycleAudio();
			break;
		case kMsgShowAudioTracks:
			fLastActivity = system_time();
			_ShowAudioPicker(message->GetRect("button", BRect()));
			break;
		case kMsgShowSubtitleTracks:
			fLastActivity = system_time();
			_ShowSubtitlePicker(message->GetRect("button", BRect()));
			break;
		case kMsgToggleSubtitlesShown:
			fLastActivity = system_time();
			_ToggleSubtitlesShown();
			break;
		case kMsgSelectSubtitle:
		{
			int32 index = message->GetInt32("index", -1);
			fPlayer->SelectSubtitleTrack(index);
			// From a picker: the closed captions are one of its choices.
			bool captions;
			bool hasCaptions = message->FindBool("captions", &captions) == B_OK;
			if (hasCaptions && fPlayer->HasCaptions())
				fPlayer->SetCaptionsEnabled(captions);
			std::vector<TrackInfo> tracks = fPlayer->SubtitleTracks();
			if (index >= 0 && index < (int32)tracks.size()) {
				_ShowMessage("Subtitles: %s",
					tracks[index].Label(index + 1).String());
				if (tracks[index].language.Length() > 0)
					settings().subtitleLanguage = tracks[index].language;
			} else if (hasCaptions && captions)
				_ShowMessage("Closed captions on");
			else {
				_ShowMessage("Subtitles off");
				settings().subtitleLanguage = "off";
			}
			fVideo->Refresh();
			_UpdateTopBar();
			break;
		}
		case kMsgCycleSubtitle:
			_CycleSubtitles();
			break;
		case kMsgToggleCaptions:
			if (fPlayer->HasCaptions()) {
				fPlayer->SetCaptionsEnabled(!fPlayer->CaptionsEnabled());
				_ShowMessage(fPlayer->CaptionsEnabled()
					? "Closed captions on" : "Closed captions off");
				fVideo->Refresh();
			} else
				_ShowMessage("No closed captions");
			break;
		case kMsgAddSubtitleFile:
			if (fSubtitlePanel == NULL) {
				fSubtitlePanel = new BFilePanel(B_OPEN_PANEL,
					new BMessenger(this), NULL, B_FILE_NODE, false,
					new BMessage('subr'));
				fSubtitlePanel->Window()->SetTitle(
					"airTime: Add Subtitle File");
			}
			// Over a full screen window, which floats above the others.
			if (fSubtitlePanel->Window()->Lock()) {
				fSubtitlePanel->Window()->SetFeel(fFullScreen
					? B_FLOATING_ALL_WINDOW_FEEL : B_NORMAL_WINDOW_FEEL);
				fSubtitlePanel->Window()->Unlock();
			}
			if (fHasFile) {
				BEntry entry(&fRef);
				BEntry parent;
				entry_ref directory;
				if (entry.GetParent(&parent) == B_OK
					&& parent.GetRef(&directory) == B_OK) {
					fSubtitlePanel->SetPanelDirectory(&directory);
				}
			}
			fSubtitlePanel->Show();
			break;
		case 'subr':
		{
			entry_ref ref;
			if (message->FindRef("refs", &ref) == B_OK)
				_AddSubtitleFile(ref);
			break;
		}
		case kMsgSubtitleSize:
			settings().subtitleScale = message->GetFloat("scale", 1.0f);
			fVideo->SetSubtitleScale(settings().subtitleScale);
			break;

		case kMsgToggleFullScreen:
			_SetFullScreen(!fFullScreen);
			break;
		case kMsgExitFullScreen:
			_SetFullScreen(false);
			break;
		case kMsgControlsActivity:
			// The pointer moving over the picture means nothing on a touch
			// screen, where it only moves to where a finger lands; a tap
			// shows the controls (_HandleClick).
			if (fMobile && message->HasPoint("where"))
				break;
			fLastActivity = system_time();
			if ((fFullScreen || fMobile) && !fHudShown)
				_ShowHud(true);
			break;
		case kMsgSize:
			if (fHasFile && !fFullScreen)
				_ResizeToVideo(message->GetFloat("scale", 1.0f));
			break;
		case kMsgToggleOnTop:
			fAlwaysOnTop = !fAlwaysOnTop;
			if (!fFullScreen && !fMobile) {
				SetFeel(fAlwaysOnTop ? B_FLOATING_ALL_WINDOW_FEEL
					: B_NORMAL_WINDOW_FEEL);
			}
			break;
		case kMsgToggleSnap:
			settings().snapToAspect = !settings().snapToAspect;
			if (settings().snapToAspect)
				_SnapToAspect();
			break;
		case kMsgPictureMode:
			_UpdatePicture(message->GetInt32("mode", 0), true);
			break;
		case kMsgToggleDevicePixels:
			settings().devicePixels = !settings().devicePixels;
			settings().Save();
			_ApplyDevicePixels();
			fVideo->Refresh();
			break;
		case kMsgToggleHardware:
			settings().hardwareDecoding = !settings().hardwareDecoding
				|| settings().noHardwareThisRun;
			settings().noHardwareThisRun = false;
			fPlayer->SetHardwareDecoding(settings().hardwareDecoding);
			_ShowMessage(settings().hardwareDecoding
				? "Hardware decoding on" : "Hardware decoding off");
			break;
		case kMsgToggleTimeDisplay:
			settings().timeDisplay = message->GetInt32("mode", 0);
			fControls->SetTimeDisplay(settings().timeDisplay);
			fHud->SetTimeDisplay(settings().timeDisplay);
			break;
		case kMsgVideoClicked:
			_HandleClick(message->GetInt32("clicks", 1));
			break;
		case kMsgSkipSegment:
			_Skip();
			break;
		case kMsgSkipSegmentsFound:
			if (message->GetInt32("generation", -1) == fSkipGeneration) {
				fSkipSegments = find_skip_segments(*message);
				_UpdateSkipButton();
			}
			break;
		case kMsgToggleSkipLookup:
			settings().skipLookup = !settings().skipLookup;
			fSkipGeneration++;
			fSkipSegments = SkipSegments();
			_UpdateSkipButton();
			_LookUpSkipSegments();
			break;
		case 'ctxm':
		{
			BPoint where;
			if (message->FindPoint("where", &where) == B_OK && fHasFile)
				_ShowContextMenu(where);
			break;
		}

		case kMsgShowInspector:
			if (fInspector.IsValid()) {
				fInspector.SendMessage(B_QUIT_REQUESTED);
				fInspector = BMessenger();
			} else {
				BRect frame = settings().inspectorFrame;
				if (!frame.IsValid()) {
					frame.Set(0, 0, 440, 300);
					frame.OffsetTo(Frame().right + 12, Frame().top);
				}
				InspectorWindow* inspector = new InspectorWindow(frame,
					BMessenger(this));
				fInspector = BMessenger(inspector);
				_UpdateInspector();
				inspector->Show();
			}
			break;
		case kMsgInspectorClosed:
			message->FindRect("frame", &settings().inspectorFrame);
			fInspector = BMessenger();
			break;
		case kMsgShowInTracker:
			if (fHasFile) {
				BEntry entry(&fRef);
				BEntry parent;
				entry_ref directory;
				if (entry.GetParent(&parent) == B_OK
					&& parent.GetRef(&directory) == B_OK) {
					BMessage open(B_REFS_RECEIVED);
					open.AddRef("refs", &directory);
					BMessenger("application/x-vnd.Be-TRAK").SendMessage(&open);
				}
			}
			break;
		case kMsgOpenFile:
		case kMsgMakeDefault:
		{
			BMessage forward(*message);
			forward.AddMessenger("window", BMessenger(this));
			// The panel over a full screen window, which floats.
			forward.AddBool("floating", fFullScreen);
			// The mobile view has one window: the film replaces this one.
			if (fMobile && !forward.HasBool("replace"))
				forward.AddBool("replace", true);
			be_app->PostMessage(&forward);
			break;
		}
		case 'keys':
		{
			BAlert* alert = new BAlert("Keyboard Shortcuts",
				"Space\tPlay / pause (or click the picture)\n"
				"← →\tStep one frame (Shift: 10 seconds)\n"
				"Option ← →\tGo to the beginning / end\n"
				"↑ ↓\tVolume\n"
				"J K L\tReverse, pause, forward — press again for faster\n"
				"[ ]\tSlower / faster;  \\  normal speed\n"
				"F or double-click\tFull screen;  Esc  leaves it\n"
				"S, A\tNext subtitle track, next audio track\n"
				"C\tClosed captions on / off\n"
				"M\tMute\n"
				"Page Up / Down\tPrevious / next chapter\n"
				"G / H\tAudio earlier / later\n"
				"V / N\tSubtitles earlier / later\n"
				"B\tSet A, set B, clear loop (Shift+B cancels)\n"
				"P\tSave frame (Shift+P opens it in airShot)\n"
				"I\tMovie Inspector\n\n"
				"Hold the fast forward or rewind button to scan, faster the "
				"longer it is held; click it to keep scanning.",
				"OK");
			alert->SetFlags(alert->Flags() | B_CLOSE_ON_ESCAPE);
			alert->Go(NULL);
			break;
		}

		case B_SIMPLE_DATA:
		case B_REFS_RECEIVED:
			_HandleDrop(message);
			break;

		case B_GET_PROPERTY:
		case B_SET_PROPERTY:
		case B_EXECUTE_PROPERTY:
			if (!_HandleScripting(message))
				BWindow::MessageReceived(message);
			break;

		default:
			BWindow::MessageReceived(message);
	}
}


// #pragma mark - scripting


BHandler*
PlayerWindow::ResolveSpecifier(BMessage* message, int32 index,
	BMessage* specifier, int32 what, const char* property)
{
	BPropertyInfo info(sProperties);
	if (info.FindMatch(message, index, specifier, what, property) >= 0)
		return this;
	return BWindow::ResolveSpecifier(message, index, specifier, what, property);
}


status_t
PlayerWindow::GetSupportedSuites(BMessage* data)
{
	data->AddString("suites", "suite/vnd.airOS-airTime-player");
	BPropertyInfo info(sProperties);
	data->AddFlat("messages", &info);
	return BWindow::GetSupportedSuites(data);
}


static status_t
find_number(BMessage* message, double* value)
{
	int64 int64Value;
	int32 int32Value;
	float floatValue;
	if (message->FindDouble("data", value) == B_OK)
		return B_OK;
	if (message->FindFloat("data", &floatValue) == B_OK) {
		*value = floatValue;
		return B_OK;
	}
	if (message->FindInt64("data", &int64Value) == B_OK) {
		*value = (double)int64Value;
		return B_OK;
	}
	if (message->FindInt32("data", &int32Value) == B_OK) {
		*value = int32Value;
		return B_OK;
	}
	return B_BAD_TYPE;
}


bool
PlayerWindow::_HandleScripting(BMessage* message)
{
	int32 index;
	BMessage specifier;
	int32 what;
	const char* property;
	if (message->GetCurrentSpecifier(&index, &specifier, &what, &property)
			!= B_OK) {
		return false;
	}
	BPropertyInfo info(sProperties);
	if (info.FindMatch(message, index, &specifier, what, property) < 0)
		return false;

	bool get = message->what == B_GET_PROPERTY;
	BMessage reply(B_REPLY);
	status_t status = B_OK;
	BString name(property);

	if (name == "Position") {
		if (get)
			reply.AddInt64("result", fPlayer->Position());
		else {
			// Microseconds, or a time as the Go to Time panel takes it
			// ("1:10:00"): hey sends numbers as 32 bits, which ends at
			// 35 minutes in microseconds.
			double time;
			BString text;
			bigtime_t parsed;
			if (message->FindString("data", &text) == B_OK) {
				status = parse_time(text.String(), &parsed) ? B_OK : B_BAD_VALUE;
				if (status == B_OK)
					fPlayer->Seek(parsed, true);
			} else {
				status = find_number(message, &time);
				if (status == B_OK)
					fPlayer->Seek((bigtime_t)time, true);
			}
		}
	} else if (name == "Duration") {
		reply.AddInt64("result", fPlayer->Duration());
	} else if (name == "Playing") {
		if (get)
			reply.AddBool("result", fPlayer->IsPlaying());
		else {
			bool playing;
			status = message->FindBool("data", &playing);
			if (status == B_OK) {
				if (playing)
					fPlayer->Play();
				else
					fPlayer->Pause();
			}
		}
	} else if (name == "Rate") {
		if (get)
			reply.AddDouble("result", fPlayer->Rate());
		else {
			double rate;
			status = find_number(message, &rate);
			if (status == B_OK) {
				fPlayer->SetRate(rate);
				if (!fPlayer->IsPlaying())
					fPlayer->Play();
			}
		}
	} else if (name == "Volume") {
		if (get)
			reply.AddFloat("result", settings().volume);
		else {
			double volume;
			status = find_number(message, &volume);
			if (status == B_OK)
				_SetVolume((float)volume);
		}
	} else if (name == "Muted") {
		if (get)
			reply.AddBool("result", settings().muted);
		else {
			bool muted;
			status = message->FindBool("data", &muted);
			if (status == B_OK) {
				settings().muted = muted;
				fPlayer->SetMuted(muted);
				fControls->SetVolume(settings().volume, muted);
			}
		}
	} else if (name == "AudioTrack") {
		if (get)
			reply.AddInt32("result", fPlayer->CurrentAudioTrack());
		else {
			double track;
			status = find_number(message, &track);
			if (status == B_OK)
				fPlayer->SelectAudioTrack((int)track);
		}
	} else if (name == "Subtitle") {
		if (get)
			reply.AddInt32("result", fPlayer->CurrentSubtitleTrack());
		else {
			double track;
			status = find_number(message, &track);
			if (status == B_OK) {
				fPlayer->SelectSubtitleTrack((int)track);
				fVideo->Refresh();
			}
		}
	} else if (name == "Captions") {
		if (get)
			reply.AddBool("result", fPlayer->CaptionsEnabled());
		else {
			bool enabled;
			status = message->FindBool("data", &enabled);
			if (status == B_OK) {
				fPlayer->SetCaptionsEnabled(enabled);
				fVideo->Refresh();
			}
		}
	} else if (name == "FullScreen") {
		if (get)
			reply.AddBool("result", fFullScreen);
		else {
			bool fullScreen;
			status = message->FindBool("data", &fullScreen);
			if (status == B_OK)
				_SetFullScreen(fullScreen);
		}
	} else if (name == "File") {
		if (get) {
			BPath path(&fRef);
			reply.AddString("result", fHasFile ? path.Path() : "");
		} else {
			const char* path;
			status = message->FindString("data", &path);
			entry_ref ref;
			if (status == B_OK)
				status = get_ref_for_path(path, &ref);
			BString error;
			if (status == B_OK)
				status = OpenFile(ref, settings().autoPlay, &error);
			if (status != B_OK)
				reply.AddString("message", error);
		}
	} else if (name == "Decoder") {
		BString decoder = fPlayer->VideoDecoderName();
		decoder << (fPlayer->VideoDecoderIsHardware() ? " [hardware]"
			: " [software]");
		BString note = fPlayer->HardwareDecoderNote();
		if (note.Length() > 0)
			decoder << " (" << note << ")";
		decoder << "; audio: " << fPlayer->AudioDecoderName();
		reply.AddString("result", decoder);
	} else if (name == "Stats") {
		PlayerStats stats = fPlayer->Stats();
		BString text;
		text.SetToFormat("position=%.3f rate=%g playing=%d scanning=%d "
			"shown=%" B_PRId64 " dropped=%" B_PRId64 " fps=%.1f "
			"av=%.1fms audiobuf=%.0fms vq=%d aq=%d fq=%d "
			"decode=%.1fms compose=%.1fms draw=%.1fms phases=%d/%d/%d "
			"scanseeks=%d scanshown=%.3f awaiting=%d direct=%d hud=%d "
			"hurry=%d late=%.0fms",
			fPlayer->Position() / 1e6, fPlayer->Rate(), fPlayer->IsPlaying(),
			fPlayer->IsScanning(), stats.framesShown, stats.framesDropped,
			stats.displayRate, stats.avOffset / 1000.0,
			stats.audioBuffered / 1000.0, stats.videoQueued,
			stats.audioQueued, stats.framesQueued, stats.decodeTime / 1000.0,
			stats.composeTime / 1000.0, stats.drawTime / 1000.0,
			stats.demuxPhase, stats.decodePhase, stats.presentPhase,
			stats.scanSeeks, stats.scanShown / 1e6, stats.scanAwaiting,
			fVideo->DrawsDirectly(), fHudShown, stats.hurry,
			stats.lateness / 1000.0);
		reply.AddString("result", text);
	} else if (name == "Tracks") {
		BString text;
		const std::vector<TrackInfo>& audio = fPlayer->AudioTracks();
		for (size_t i = 0; i < audio.size(); i++) {
			text << "audio " << (int32)i << ": "
				<< audio[i].Label((int)i + 1) << "\n";
		}
		std::vector<TrackInfo> subtitles = fPlayer->SubtitleTracks();
		for (size_t i = 0; i < subtitles.size(); i++) {
			text << "subtitle " << (int32)i << ": "
				<< subtitles[i].Label((int)i + 1) << "\n";
		}
		text << "captions: " << (fPlayer->HasCaptions() ? "yes" : "no");
		reply.AddString("result", text);
	} else if (name == "SubtitleText") {
		std::vector<SubtitleEventPtr> events
			= fPlayer->ActiveSubtitles(fPlayer->Position());
		BString text;
		for (const SubtitleEventPtr& event : events) {
			if (text.Length() > 0)
				text << " | ";
			if (event->IsBitmap())
				text << "[picture " << (int32)event->bitmaps.size() << "]";
			else
				text << subtitle_plain_text(*event);
		}
		reply.AddString("result", text);
	} else if (name == "Size") {
		double scale;
		status = find_number(message, &scale);
		if (status == B_OK)
			_ResizeToVideo((float)scale);
	} else if (name == "SubtitleFile") {
		const char* path;
		status = message->FindString("data", &path);
		BString error;
		if (status == B_OK)
			status = fPlayer->AddSubtitleFile(path, &error);
		if (status != B_OK)
			reply.AddString("message", error);
		fVideo->Refresh();
	} else if (name == "HardwareDecoding") {
		if (get)
			reply.AddBool("result", settings().hardwareDecoding
				&& !settings().noHardwareThisRun);
		else {
			bool enabled;
			status = message->FindBool("data", &enabled);
			if (status == B_OK) {
				settings().hardwareDecoding = enabled;
				settings().noHardwareThisRun = false;
				fPlayer->SetHardwareDecoding(enabled);
			}
		}
	} else if (name == "DevicePixels") {
		if (get)
			reply.AddBool("result", settings().devicePixels);
		else {
			bool enabled;
			status = message->FindBool("data", &enabled);
			if (status == B_OK) {
				settings().devicePixels = enabled;
				settings().Save();
				_ApplyDevicePixels();
			}
		}
	} else if (name == "Frame") {
		if (get)
			reply.AddRect("result", Frame());
		else {
			BRect frame;
			status = message->FindRect("data", &frame);
			if (status == B_OK && !fFullScreen) {
				MoveTo(frame.LeftTop());
				ResizeTo(frame.Width(), frame.Height());
			}
		}
	} else if (name == "Skip") {
		if (get) {
			reply.AddString("result", fSkipShown == kSkipIntro ? "Skip Intro"
				: fSkipShown == kSkipCredits ? "Skip Credits" : "");
		} else if (fSkipShown != kSkipNone)
			_Skip();
		else
			status = B_NOT_ALLOWED;
	} else if (name == "SkipSegments") {
		BString text;
		for (const SkipSegment& segment : fSkipSegments.intros) {
			text << BString().SetToFormat("intro %s-%s; ",
				format_time(segment.start, true).String(),
				segment.end < 0 ? "end" : format_time(segment.end, true).String());
		}
		for (const SkipSegment& segment : fSkipSegments.credits) {
			text << BString().SetToFormat("credits %s-%s; ",
				format_time(segment.start, true).String(),
				segment.end < 0 ? "end" : format_time(segment.end, true).String());
		}
		reply.AddString("result", text);
	} else if (name == "Loop") {
		if (get)
			reply.AddBool("result", fPlayer->IsLooping());
		else {
			bool loop;
			status = message->FindBool("data", &loop);
			if (status == B_OK) {
				settings().loop = loop;
				fPlayer->SetLooping(loop);
			}
		}
	} else
		return false;

	reply.AddInt32("error", status);
	message->SendReply(&reply);
	return true;
}

}	// namespace airtime
