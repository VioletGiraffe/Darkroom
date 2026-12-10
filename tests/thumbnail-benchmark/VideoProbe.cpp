#include "VideoProbe.h"
#include "VideoDecoding/VideoDecoding.h"

DISABLE_COMPILER_WARNINGS
#include <QByteArray>
#include <QFile>
#include <QStringList>
#include <QtEndian>
RESTORE_COMPILER_WARNINGS

#include <cstdint>

namespace {

// Whether mdat comes before moov among the file's top-level ISO BMFF boxes
bool moovAfterMediaData(const QString& path)
{
	QFile file{ path };
	if (!file.open(QIODevice::ReadOnly))
		return false;

	while (file.size() - file.pos() >= 8)
	{
		const QByteArray header = file.read(8);
		const QByteArray type = header.mid(4, 4);
		if (type == "moov")
			return false;
		if (type == "mdat")
			return true;

		uint64_t size = qFromBigEndian<uint32_t>(header.constData());
		if (size == 1) // the 64-bit size follows the type
		{
			const QByteArray largeSize = file.read(8);
			if (largeSize.size() < 8)
				return false;
			size = qFromBigEndian<uint64_t>(largeSize.constData()) - 8;
		}
		// Size 0: the box runs to the end of the file
		if (size < 8 || !file.seek(file.pos() - 8 + static_cast<qint64>(size)))
			return false;
	}
	return false;
}

} // namespace

std::expected<VideoInfo, QString> probeVideo(const QString& path)
{
	const auto properties = VideoDecoding::readVideoProperties(path);
	if (!properties)
		return std::unexpected{ properties.error() };
	if (properties->durationS <= 0)
		return std::unexpected{ QStringLiteral("no duration") };

	VideoInfo info;
	info.path = path;
	info.codec = properties->codec;
	info.bitDepth = properties->bitDepth;
	if (info.bitDepth > 8)
		info.codec += QStringLiteral(" %1-bit").arg(info.bitDepth);
	info.interlaced = properties->interlaced;
	info.rotated = properties->rotation != 0;
	info.displaySize = properties->displaySize;
	if (properties->containerFormat.split(',').contains(QStringLiteral("mov")))
		info.moovAtEnd = moovAfterMediaData(path);
	return info;
}
