#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QSettings>
RESTORE_COMPILER_WARNINGS

constexpr const char* DarkroomApplicationName = "Darkroom";
constexpr const char* QuickroomApplicationName = "Quickroom";

// Preferences that mean the same in both apps; everything else stays in each app's own store.
[[nodiscard]] QSettings sharedSettings();

// Must run at startup before the theme is first used: points CThemeController at the shared store.
// Also moves shared values left in the apps' own stores by earlier versions.
void initSharedSettings();

// Every key of the shared store except CThemeController's.
namespace Settings {
	constexpr const char* FfmpegPath                  = "settings/ffmpegPath";
	constexpr const char* UseTiff                     = "settings/useTiff";
	// Not "settings/jpegQuality": earlier versions stored ffmpeg's 1 to 31 scale under that key
	constexpr const char* JpegQuality                 = "settings/frameJpegQuality"; // 1 to 100
	constexpr const char* VideoPlayerPauseOnSeek      = "VideoPlayer/PauseOnSeek";
	constexpr const char* VideoPlayerVolume           = "VideoPlayer/Volume";
	constexpr const char* VideoPlayerMuted            = "VideoPlayer/Muted";
	constexpr const char* VideoPlayerOscillationCurve = "VideoPlayer/OscillationCurve";
	constexpr const char* PhotoCompareIgnoreRotation  = "photoCompare/ignoreRotation";
	constexpr const char* ImageViewerInfoPanelVisible = "ImageViewer/InfoPanelVisible";
	constexpr const char* ImageViewerInfoPanelWidth   = "ImageViewer/InfoPanelWidth";
	constexpr const char* RawRendering                = "settings/rawRendering"; // read through rawRenderingSetting()
	constexpr const char* ColorManagement             = "settings/colorManagement";
}

namespace Defaults {
	constexpr bool        UseTiff                     = false;
	constexpr int         JpegQuality                 = 80;
	constexpr bool        VideoPlayerPauseOnSeek      = true;
	constexpr int         VideoPlayerVolume           = 100;
	constexpr bool        VideoPlayerMuted            = false;
	constexpr const char* VideoPlayerOscillationCurve = "cosine";
	constexpr bool        PhotoCompareIgnoreRotation  = false;
	constexpr bool        ImageViewerInfoPanelVisible = false;
	constexpr int         ImageViewerInfoPanelWidth   = 360;
	constexpr const char* RawRendering                = "halfSize";
	constexpr bool        ColorManagement             = true;
}
