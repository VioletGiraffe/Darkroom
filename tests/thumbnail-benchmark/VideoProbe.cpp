#include "VideoProbe.h"

DISABLE_COMPILER_WARNINGS
#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QProcess>
#include <QRegularExpression>
#include <QStringList>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace {

std::expected<QByteArray, QString> runFfprobe(const QString& ffprobe, const QStringList& arguments)
{
	QProcess process;
	process.start(ffprobe, QStringList{ "-v", "error" } + arguments);
	if (!process.waitForFinished(60'000))
	{
		process.kill();
		process.waitForFinished();
		return std::unexpected{ QStringLiteral("ffprobe did not finish: %1").arg(process.errorString()) };
	}
	if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
		return std::unexpected{ QString::fromUtf8(process.readAllStandardError()).trimmed() };
	return process.readAllStandardOutput();
}

// The digits after the last 'p' of an FFmpeg pixel format name: yuv420p10le, p010le
int bitDepth(const QString& pixelFormat)
{
	static const QRegularExpression depth{ R"(p0?(\d{2})(le|be)?$)" };
	const QRegularExpressionMatch match = depth.match(pixelFormat);
	return match.hasMatch() ? match.captured(1).toInt() : 8;
}

} // namespace

std::expected<VideoInfo, QString> probeVideo(const QString& ffprobe, const QString& path)
{
	const auto streamJson = runFfprobe(ffprobe, { "-select_streams", "v:0",
		"-show_entries", "stream=codec_name,width,height,sample_aspect_ratio,pix_fmt:stream_side_data=rotation:format=duration,start_time",
		"-of", "json", path });
	if (!streamJson)
		return std::unexpected{ streamJson.error() };

	const QJsonObject root = QJsonDocument::fromJson(*streamJson).object();
	const QJsonArray streams = root["streams"].toArray();
	if (streams.empty())
		return std::unexpected{ QStringLiteral("no video stream") };
	const QJsonObject stream = streams.first().toObject(); // QJsonArray has no front()
	const QJsonObject format = root["format"].toObject();

	VideoInfo info;
	info.path = path;
	// ffprobe writes durations and times as strings
	info.durationS = format["duration"].toString().toDouble();
	if (info.durationS <= 0)
		return std::unexpected{ QStringLiteral("no duration") };

	info.codec = stream["codec_name"].toString();
	if (const int depth = bitDepth(stream["pix_fmt"].toString()); depth > 8)
		info.codec += QStringLiteral(" %1-bit").arg(depth);

	QSize size{ stream["width"].toInt(), stream["height"].toInt() };
	const QStringList aspect = stream["sample_aspect_ratio"].toString().split(':');
	if (aspect.size() == 2 && aspect[0].toInt() > 0 && aspect[1].toInt() > 0)
		size.setWidth(static_cast<int>(std::lround(size.width() * aspect[0].toDouble() / aspect[1].toDouble())));
	for (const QJsonValue& sideData : stream["side_data_list"].toArray())
	{
		if (std::abs(sideData.toObject()["rotation"].toInt()) % 180 == 90)
			size.transpose();
	}
	info.displaySize = size;

	const auto packets = runFfprobe(ffprobe, { "-select_streams", "v:0", "-show_entries", "packet=pts_time,flags", "-of", "csv=p=0", path });
	if (!packets)
		return std::unexpected{ packets.error() };

	const double startS = format["start_time"].toString().toDouble();
	for (const QByteArray& line : packets->split('\n'))
	{
		const QList<QByteArray> fields = line.trimmed().split(',');
		bool isTime = false;
		const double ptsS = fields.front().toDouble(&isTime);
		if (isTime && fields.size() >= 2 && fields[1].contains('K'))
			info.keyframesS.push_back(ptsS - startS);
	}
	std::ranges::sort(info.keyframesS);
	if (info.keyframesS.empty())
		return std::unexpected{ QStringLiteral("no keyframe") };

	return info;
}
