#include "Windows/OscillationRequest.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace {

// With VideoPlayerWindow's interval limit, these keep the cache's worst-case memory acceptable; no separate byte cap is needed
constexpr qreal MaxOscillationFrameRate = 60.0;
constexpr QSize MaxOscillationFrameSize{ 2560, 1440 }; // for a landscape frame; transposed for a portrait one

} // namespace

int OscillationRequest::expectedFrameCount() const
{
	return static_cast<int>(std::ceil((endMs - startMs) * frameRate / 1000.0));
}

OscillationRequest makeOscillationRequest(qint64 startMs, qint64 endMs, QSize videoSize, qreal videoFrameRate, QSize screenSize)
{
	const QSize sizeLimit = videoSize.height() > videoSize.width() ? MaxOscillationFrameSize.transposed() : MaxOscillationFrameSize;
	QSize frameSize = videoSize;
	for (const QSize box : { sizeLimit, screenSize })
	{
		if (frameSize.width() > box.width() || frameSize.height() > box.height())
			frameSize.scale(box, Qt::KeepAspectRatio);
	}
	frameSize = { frameSize.width() / 2 * 2, frameSize.height() / 2 * 2 };
	if (frameSize.width() < 2 || frameSize.height() < 2)
		frameSize = {};

	const qreal frameRate = std::isfinite(videoFrameRate) && videoFrameRate > 0 ? std::min(videoFrameRate, MaxOscillationFrameRate) : MaxOscillationFrameRate;
	return { .startMs = startMs, .endMs = endMs, .frameSize = frameSize, .frameRate = frameRate };
}
