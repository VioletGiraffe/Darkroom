#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QtTypes>
RESTORE_COMPILER_WARNINGS

#include <optional>

// Finds the frame before a given one by seeking a paused player, where the seek to just before that frame shows the same frame again:
// - after a gap between frames: the player shows the first frame that ends at or after the position, and the previous one ends before it;
// - at a keyframe of an AVI: the seek starts decoding at that keyframe.
// Seeks further back until an earlier frame shows, then narrows down to within half a frame of the latest position that shows one.
class PreviousFrameSearch final
{
public:
	// The caller makes the first seek, to firstPositionMs.
	PreviousFrameSearch(qint64 frameStartUs, qint64 firstPositionMs, qint64 frameDurationMs);

	// shownFrameStartUs is the start of the frame that the latest seek shows.
	// Returns the position to seek to next. Empty once the search is over: the previous frame is on screen, or no seek shows an earlier one.
	[[nodiscard]] std::optional<qint64> nextPosition(qint64 shownFrameStartUs);
	// The first seek did not show the previous frame.
	[[nodiscard]] bool retrying() const { return _retrying; }

private:
	qint64 _frameStartUs;
	qint64 _halfFrameMs;
	qint64 _positionMs; // of the latest seek
	qint64 _missedMs;   // the earliest position known not to show an earlier frame
	std::optional<qint64> _foundMs; // the latest position known to show one
	qint64 _stepMs;
	bool _retrying = false;
	int _evenStepsLeft = 8; // then each step is twice the one before
};
