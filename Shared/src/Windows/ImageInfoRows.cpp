#include "Windows/ImageInfoRows.h"
#include "CaptureMetadata.h" // image-metadata

DISABLE_COMPILER_WARNINGS
#include <QDir>
#include <QFileInfo>
#include <QLocale>
#include <QObject>
RESTORE_COMPILER_WARNINGS

#include <cstdint>
#include <utility>

using namespace ImageMetadata;

namespace ImageInfoRows {

namespace {

QString fileSizeText(int64_t size)
{
	const QLocale locale;
	return QObject::tr("%1 (%2 bytes)").arg(locale.formattedDataSize(size), locale.toString(size));
}

std::vector<Row> fileRows(const QString& path, const ImageInfo& info)
{
	const QFileInfo file{ path };
	std::vector<Row> rows{
		{ QObject::tr("Name"), file.fileName() },
		{ QObject::tr("Folder"), QDir::toNativeSeparators(file.absolutePath()) },
	};
	if (!info.error.isEmpty())
	{
		rows.push_back({ QObject::tr("Error"), info.error });
		return rows;
	}

	rows.push_back({ QObject::tr("Size"), fileSizeText(info.fileSize) });
	if (info.lastModified.isValid())
		rows.push_back({ QObject::tr("Modified"), QLocale{}.toString(info.lastModified, QLocale::ShortFormat) });
	return rows;
}

Row colorProfileRow(const ColorProfile& profile)
{
	const QString name = !profile.name ? QObject::tr("Unreadable") : profile.name->isEmpty() ? QObject::tr("Unnamed") : *profile.name;
	if (profile.source == ColorProfile::Source::CameraRaw)
		return { QObject::tr("Embedded profile"), name, QObject::tr("A profile the raw file carries, for its sensor data or a preview. The rendered image does not use it.") };
	return { QObject::tr("Color profile"), profile.source == ColorProfile::Source::ExifAdobeRgb ? QObject::tr("%1 (declared in EXIF)").arg(name) : name };
}

std::vector<Row> imageRows(const ImageInfo& info)
{
	const CaptureMetadata& capture = info.capture;
	std::vector<Row> rows;
	if (!info.format.isEmpty())
		rows.push_back({ QObject::tr("Format"), QString::fromLatin1(info.format).toUpper() });
	if (!info.uprightSize.isEmpty())
	{
		const QSize size = info.uprightSize;
		const double megapixels = static_cast<double>(size.width()) * size.height() / 1e6;
		rows.push_back({ QObject::tr("Dimensions"), QObject::tr("%1 × %2 (%3 MP)").arg(size.width()).arg(size.height()).arg(megapixels, 0, 'f', 1) });
	}
	if (info.bitDepth)
		rows.push_back({ QObject::tr("Bit depth"), bitDepthText(*info.bitDepth) });
	if (info.channels)
		rows.push_back({ QObject::tr("Channels"), channelsText(*info.channels) });
	if (info.pageCount > 1)
		rows.push_back({ QObject::tr("Pages"), QObject::tr("%1 (the first shown and described)").arg(info.pageCount) });
	if (capture.orientation)
		rows.push_back({ QObject::tr("Orientation"), exifCodeText(*capture.orientation, orientationName) });
	if (info.colorProfile)
		rows.push_back(colorProfileRow(*info.colorProfile));
	if (capture.colorSpace)
		rows.push_back({ QObject::tr("Color space"), exifCodeText(*capture.colorSpace, colorSpaceName) });
	if (capture == CaptureMetadata{} && info.otherExif.entries.empty())
		rows.push_back({ QObject::tr("EXIF"), QObject::tr("None") });
	return rows;
}

} // namespace

std::vector<Group> groups(const QString& path, const ImageInfo& info)
{
	std::vector<Group> groups;
	const auto add = [&](QString title, std::vector<Row> rows) {
		if (!rows.empty())
			groups.push_back({ std::move(title), std::move(rows) });
	};

	add(QObject::tr("File"), fileRows(path, info));
	if (!info.error.isEmpty())
		return groups;

	add(QObject::tr("Image"), imageRows(info));
	if (info.jpegTraits)
	{
		Group jpeg = jpegParametersGroup(*info.jpegTraits);
		add(std::move(jpeg.title), std::move(jpeg.rows));
	}
	for (Group& group : captureGroups(info.capture))
		add(std::move(group.title), std::move(group.rows));

	std::vector<Row> texts;
	for (const auto& [key, value] : info.texts)
		texts.push_back({ key, value });
	add(QObject::tr("Texts"), std::move(texts));

	for (Group& group : exifGroups(info.otherExif))
		add(QObject::tr("Other tags: %1").arg(group.title), std::move(group.rows));
	return groups;
}

} // namespace ImageInfoRows
