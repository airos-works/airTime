/*
 * Copyright 2026, air/OS contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef AIRTIME_MESSAGES_H
#define AIRTIME_MESSAGES_H


#include <SupportDefs.h>


namespace airtime {

enum {
	// Per-file playback and stills
	kMsgPreview				= 'prvw',
	kMsgMarkLoop			= 'mkab',
	kMsgClearLoop			= 'clab',
	kMsgAudioEarlier		= 'aear',
	kMsgAudioLater			= 'alat',
	kMsgAudioReset			= 'arst',
	kMsgSubtitleEarlier		= 'sear',
	kMsgSubtitleLater		= 'slat',
	kMsgSubtitleReset		= 'srst',
	kMsgRememberPlayback	= 'rmbp',
	kMsgSaveFrame			= 'svfr',
	kMsgEditFrame			= 'edfr',
	kMsgFrameSaved			= 'frsv',

	// Transport
	kMsgTogglePlay			= 'tply',
	kMsgPlay				= 'play',
	kMsgPause				= 'paus',
	kMsgGoToStart			= 'gsta',
	kMsgGoToEnd				= 'gend',
	kMsgScanPress			= 'scnp',	// int32 "direction"
	kMsgScanRelease			= 'scnr',	// int32 "direction", int64 "held"
	kMsgFastForward			= 'ffwd',
	kMsgRewind				= 'rwnd',
	kMsgSeekTo				= 'seek',	// int64 "time", bool "final"
	kMsgSeekBy				= 'skby',	// int64 "delta"
	kMsgStepForward			= 'stpf',
	kMsgStepBackward		= 'stpb',
	kMsgGoToTime			= 'gtim',
	kMsgGoToTimeDone		= 'gtdn',	// int64 "time"
	kMsgChapter				= 'chap',	// int32 "index"
	kMsgSetRate				= 'rate',	// double "rate"
	kMsgFaster				= 'fast',
	kMsgSlower				= 'slow',
	kMsgToggleLoop			= 'loop',
	kMsgJKL					= 'jkl ',	// int32 "key": -1 J, 0 K, 1 L
	kMsgSkipSegment			= 'skip',	// the Skip Intro / Credits button
	kMsgSkipSegmentsFound	= 'skpf',	// int32 "generation", int64 "intro",
										// "credits" (start, end pairs)
	kMsgToggleSkipLookup	= 'tskp',

	// Sound
	kMsgSetVolume			= 'volm',	// float "volume", bool "final"
	kMsgVolumeUp			= 'vol+',
	kMsgVolumeDown			= 'vol-',
	kMsgToggleMute			= 'mute',
	kMsgSelectAudio			= 'saud',	// int32 "index"
	kMsgCycleAudio			= 'caud',
	kMsgShowAudioTracks		= 'saut',	// BRect "button": the picker

	// Subtitles
	kMsgSelectSubtitle		= 'ssub',	// int32 "index", -1 off; optional
										// bool "captions" (closed captions
										// on or off with it)
	kMsgShowSubtitleTracks	= 'ssut',	// BRect "button": the picker
	kMsgToggleSubtitlesShown = 'cctg',	// the CC switch: subtitles off, or
										// back to what was shown
	kMsgCycleSubtitle		= 'csub',
	kMsgToggleCaptions		= 'cc  ',
	kMsgAddSubtitleFile		= 'asub',
	kMsgSubtitleSize		= 'ssiz',	// float "scale"

	// Window and view
	kMsgToggleFullScreen	= 'fuls',
	kMsgExitFullScreen		= 'exfs',
	kMsgSize				= 'size',	// float "scale", 0 = fit screen
	kMsgToggleOnTop			= 'ontp',
	kMsgToggleHardware		= 'hwdc',
	kMsgToggleTimeDisplay	= 'tdsp',
	kMsgToggleSnap			= 'snap',
	kMsgPictureMode			= 'pict',
	kMsgToggleDevicePixels	= 'dpix',
	kMsgShowInspector		= 'insp',
	kMsgPulse				= 'puls',
	kMsgOpenFile			= 'open',
	kMsgOpenRecent			= 'orec',
	kMsgShowInTracker		= 'trak',
	kMsgMakeDefault			= 'mdef',
	kMsgControlsActivity	= 'cact',	// the mouse is over the controller
	kMsgVideoClicked		= 'vclk',	// int32 "clicks"
	kMsgInspectorClosed		= 'iclo',
	kMsgSettingsChanged		= 'setc'
};

}	// namespace airtime

#endif	// AIRTIME_MESSAGES_H
