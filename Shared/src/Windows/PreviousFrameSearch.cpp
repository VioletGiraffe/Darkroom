#include "Windows/PreviousFrameSearch.h"

#include <algorithm>
#include <numeric>

PreviousFrameSearch::PreviousFrameSearch(qint64 frameStartUs, qint64 firstPositionMs, qint64 frameDurationMs)
	: _frameStartUs{ frameStartUs }, _halfFrameMs{ std::max<qint64>(frameDurationMs / 2, 1) }, _positionMs{ firstPositionMs }, _missedMs{ firstPositionMs },
	_stepMs{ _halfFrameMs }
{
}

std::optional<qint64> PreviousFrameSearch::nextPosition(qint64 shownFrameStartUs)
{
	if (shownFrameStartUs < _frameStartUs)
		_foundMs = _positionMs;
	else
		_missedMs = _positionMs;

	if (_foundMs)
	{
		if (_missedMs - *_foundMs > _halfFrameMs)
			_positionMs = std::midpoint(*_foundMs, _missedMs);
		else if (_positionMs != *_foundMs)
			_positionMs = *_foundMs; // the latest seek missed: back to the frame found
		else
			return std::nullopt;
		return _positionMs;
	}

	if (_positionMs <= 0)
		return std::nullopt;
	_retrying = true;
	_positionMs = std::max<qint64>(_positionMs - _stepMs, 0);
	if (_evenStepsLeft > 0)
		--_evenStepsLeft;
	else
		_stepMs *= 2;
	return _positionMs;
}
