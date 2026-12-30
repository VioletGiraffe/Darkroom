#pragma once

#include "VideoDecoding/VideoDecoding.h"
#include "VideoSplitting.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QString>
RESTORE_COMPILER_WARNINGS

#include <optional>

class QWidget;

// Interactive extraction of a video's frames, all of them or a range, into a folder of their own.
namespace FrameSeriesExtraction
{
	// Asks for a folder, then for confirmation, and writes every frame of the video, or of range, in the shared frame format into a new subfolder
	// of that folder: named after the video, and after the range's ends when there is one.
	// Blocks the calling thread under a modal progress dialog that can cancel, then reports the outcome.
	// Processes events while it runs, so videoPath is a copy: the caller's string may change meanwhile.
	void extractInteractive(QString videoPath, std::optional<VideoDecoding::TimeRange> range, QWidget* dialogParent);

	// The message box for a failed split; none for Ok and Cancelled.
	void reportSplitFailure(QWidget* parent, const VideoSplitting::SplitResult& result, const QString& videoFilePath, const QString& outputFolder);
}
