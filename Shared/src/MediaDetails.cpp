#include "MediaDetails.h"
#include "VideoDecoding/VideoDecoding.h"
#include "qtcore_helpers/displayformatting.hpp"

DISABLE_COMPILER_WARNINGS
#include <QDateTime>
#include <QLocale>
#include <QObject>
#include <QSize>
RESTORE_COMPILER_WARNINGS

#include <cmath>

using VideoDecoding::TransferFunction, VideoDecoding::VideoProperties;

namespace MediaDetails {

namespace {

QString bitRateText(int64_t bitsPerSecond)
{
	const double kilobits = static_cast<double>(bitsPerSecond) / 1000;
	return kilobits < 1000 ? QObject::tr("%1 kbit/s").arg(kilobits, 0, 'f', 0) : QObject::tr("%1 Mbit/s").arg(kilobits / 1000, 0, 'f', 1);
}

QString videoStreamText(const VideoProperties& video)
{
	QStringList parts;
	if (!video.codec.isEmpty())
		parts.push_back(video.codec.toUpper());
	if (video.bitDepth > 0)
		parts.push_back(QObject::tr("%1-bit").arg(video.bitDepth));
	if (video.transfer == TransferFunction::Pq)
		parts.push_back(QObject::tr("HDR (PQ)"));
	else if (video.transfer == TransferFunction::Hlg)
		parts.push_back(QObject::tr("HDR (HLG)"));
	if (video.interlaced)
		parts.push_back(QObject::tr("interlaced"));
	if (video.frameRate > 0)
		parts.push_back(QObject::tr("%1 fps").arg(std::round(video.frameRate * 100) / 100));
	if (video.bitRate > 0)
		parts.push_back(bitRateText(video.bitRate));
	return parts.join(QStringLiteral(", "));
}

QString audioStreamText(const VideoProperties& video)
{
	QStringList parts;
	if (!video.audioCodec.isEmpty())
		parts.push_back(video.audioCodec.toUpper());
	if (video.audioChannels == 1)
		parts.push_back(QObject::tr("mono"));
	else if (video.audioChannels == 2)
		parts.push_back(QObject::tr("stereo"));
	else if (video.audioChannels > 2)
		parts.push_back(QObject::tr("%1 channels").arg(video.audioChannels));
	return parts.join(QStringLiteral(", "));
}

QString cameraText(const VideoProperties& video)
{
	// Some models start with the make
	if (video.cameraModel.startsWith(video.cameraMake, Qt::CaseInsensitive))
		return video.cameraModel;
	return (video.cameraMake + u' ' + video.cameraModel).trimmed();
}

} // namespace

QString fileSizeText(int64_t size)
{
	const QLocale locale;
	return QObject::tr("%1 (%2 bytes)").arg(locale.formattedDataSize(size), locale.toString(size));
}

QString dateText(const QDateTime& date)
{
	return QLocale{}.toString(date.timeSpec() == Qt::UTC ? date.toLocalTime() : date, QLocale::ShortFormat);
}

QString dimensionsText(QSize size)
{
	const double megapixels = static_cast<double>(size.width()) * size.height() / 1e6;
	return QObject::tr("%1 × %2 (%3 MP)").arg(size.width()).arg(size.height()).arg(megapixels, 0, 'f', 1);
}

QString line(const QString& name, const QString& value)
{
	return QObject::tr("%1: %2").arg(name, value);
}

QStringList videoLines(const VideoProperties& video)
{
	QStringList lines;
	const auto addIfKnown = [&lines](const QString& name, const QString& value) {
		if (!value.isEmpty())
			lines.push_back(line(name, value));
	};
	if (const int64_t durationMs = video.durationMs(); durationMs > 0)
		addIfKnown(QObject::tr("Duration"), millisecondsToClockString(durationMs));
	addIfKnown(QObject::tr("Video"), videoStreamText(video));
	addIfKnown(QObject::tr("Audio"), audioStreamText(video));
	// The tag's time is of the recording or of the encoding
	if (video.creationTime.isValid())
		addIfKnown(QObject::tr("Media created"), dateText(video.creationTime));
	addIfKnown(QObject::tr("Camera"), cameraText(video));
	addIfKnown(QObject::tr("Location"), video.location);
	return lines;
}

} // namespace MediaDetails
