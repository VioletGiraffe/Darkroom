#include "UiComponents/FolderSource.h"
#include "Core/IoThreadPool.h"
#include "FolderPreviewFiles.h"
#include "UiComponents/ImageFilesSource.h"
#include "UiComponents/VideoFrameSource.h"
#include "assert/advanced_assert.h"
#include "compiler/compiler_warnings_control.h"
#include "theme/colorutils.h"

DISABLE_COMPILER_WARNINGS
#include <QHash>
#include <QPainter>
#include <QPainterPath>
#include <QRect>
#include <QSet>
#include <QStringList>
#include <QtMath>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <iterator>
#include <memory>
#include <utility>
#include <vector>

// Per tile: a folder can hold thousands of files in a format that never loads
static constexpr qsizetype MAX_FAILED_FILES = 10;

namespace {

struct Grid
{
	int columns = 1;
	int rows = 1;
};

Grid smallestGridFor(size_t imageCount)
{
	if (imageCount <= 1)
		return { 1, 1 };
	if (imageCount == 2)
		return { 2, 1 };
	if (imageCount <= 4)
		return { 2, 2 };
	return imageCount <= 6 ? Grid{ 3, 2 } : Grid{ 3, 3 };
}

// By the width of a Quickroom tile's image area: the tile's width less its 6 px frame
size_t maxThumbnailCount(int boxWidth)
{
	if (boxWidth < 94)
		return 1;
	if (boxWidth < 124)
		return 2;
	return boxWidth < 314 ? 4 : 9;
}

// The folder's parts, in device pixels
struct FolderShape
{
	explicit FolderShape(QSize box)
	{
		constexpr double MinHeightPerWidth = 0.66, MaxHeightPerWidth = 0.85;
		const double width = std::min(box.width() * 0.96, box.height() * 0.96 / MinHeightPerWidth);
		const double height = std::min(box.height() * 0.96, width * MaxHeightPerWidth);
		outline = QRectF{ (box.width() - width) / 2, (box.height() - height) / 2, width, height };
		tabHeight = height * 0.09;
		radius = width * 0.04;
	}

	[[nodiscard]] QPainterPath back() const
	{
		QPainterPath path;
		path.setFillRule(Qt::WindingFill);
		path.addRoundedRect(outline.adjusted(0, tabHeight, 0, 0), radius, radius);
		path.addRoundedRect(QRectF{ outline.topLeft(), QSizeF{ outline.width() * 0.4, tabHeight + 2 * radius } }, radius, radius);
		return path;
	}

	// A pocket with a notch in its top edge
	[[nodiscard]] QPainterPath front(bool open) const
	{
		const auto x = [this](double fraction) { return outline.left() + outline.width() * fraction; };
		const double top = outline.top() + outline.height() * (open ? 0.79 : 0.27);
		const double notch = top + outline.height() * 0.09;
		const double diameter = 2 * radius;

		QPainterPath path{ QPointF{ x(0), top + radius } };
		path.quadTo(x(0), top, x(0) + radius, top);
		path.lineTo(x(0.33), top);
		path.cubicTo(x(0.38), top, x(0.38), notch, x(0.44), notch);
		path.lineTo(x(0.56), notch);
		path.cubicTo(x(0.62), notch, x(0.62), top, x(0.67), top);
		path.lineTo(x(1) - radius, top);
		path.quadTo(x(1), top, x(1), top + radius);
		path.arcTo(QRectF{ x(1) - diameter, outline.bottom() - diameter, diameter, diameter }, 0, -90);
		path.arcTo(QRectF{ x(0), outline.bottom() - diameter, diameter, diameter }, -90, -90);
		path.closeSubpath();
		return path;
	}

	// The thumbnails' area; the open folder's front covers its lowest corners
	[[nodiscard]] QRect contents() const
	{
		const double side = outline.width() * 0.05;
		return outline.adjusted(side, outline.height() * 0.13, -side, -outline.height() * 0.13).toAlignedRect();
	}

	[[nodiscard]] QRect cell(Grid grid, int index) const
	{
		const QRect area = contents();
		const int gap = std::max(1, qRound(outline.width() * 0.02));
		const int width = std::max(1, (area.width() - (grid.columns - 1) * gap) / grid.columns);
		const int height = std::max(1, (area.height() - (grid.rows - 1) * gap) / grid.rows);
		return { area.left() + index % grid.columns * (width + gap), area.top() + index / grid.columns * (height + gap), width, height };
	}

	QRectF outline;
	double tabHeight = 0;
	double radius = 0;
};

QSize toDevicePixels(QSize box, qreal dpr)
{
	// Floored: the delivered logical size must not exceed the box
	return { qFloor(box.width() * dpr), qFloor(box.height() * dpr) };
}

// The images fill the grid's cells in order. The folder is closed when there are none.
QImage drawFolder(QSize boxPx, qreal dpr, const QColor& color, Grid grid = {}, const std::vector<QImage>& images = {})
{
	QImage canvas{ boxPx, QImage::Format_ARGB32_Premultiplied };
	canvas.fill(Qt::transparent);

	const FolderShape shape{ boxPx };
	const bool open = !images.empty();

	QPainter painter{ &canvas }; // ends before the pixel ratio is set
	painter.setRenderHint(QPainter::Antialiasing);
	painter.fillPath(shape.back(), ColorUtils::mix(color, Qt::black, 0.35f));

	for (size_t i = 0; i < images.size(); ++i)
	{
		QRect target{ QPoint{}, images[i].size() };
		target.moveCenter(shape.cell(grid, static_cast<int>(i)).center());
		painter.drawImage(target, images[i]);
	}

	painter.fillPath(shape.front(open), color);
	painter.end();

	canvas.setDevicePixelRatio(dpr);
	return canvas;
}

struct ListingJob
{
	AsyncDelivery<std::optional<std::vector<FolderPreviewFile>>> _delivery;
	const QString _folder;
	const size_t _maxFiles;
	const QSet<QString> _failedPaths;
};

// Lists the folder, renders each picked file through its own source, then draws the folder with the images inside.
// Files that fail to load are replaced: the folder is listed again without them, until the picked files have all loaded or
// MAX_FAILED_FILES have failed.
// Used on the GUI thread only. Its destruction cancels its requests, whose callbacks capture it.
class FolderJob final : public std::enable_shared_from_this<FolderJob>
{
public:
	FolderJob(QString folder, const QColor& color, QSize box, qreal dpr, QObject* context, std::function<void(ImageSource::Result)> done)
		: _delivery{ context, std::move(done) }, _folder{ std::move(folder) }, _color{ color }, _box{ box }, _dpr{ dpr }, _context{ context }
	{
	}

	void listFiles()
	{
		std::shared_ptr<ListingJob> listing{ new ListingJob{
			{ _context, [this](std::optional<std::vector<FolderPreviewFile>> files) { renderFiles(std::move(files)); } },
			_folder, maxThumbnailCount(_box.width()), _failedPaths } };
		_requests.emplace_back(std::shared_ptr<AsyncDeliveryState>{ listing, &listing->_delivery });
		IoThreadPool::enqueue(_folder, [listing] {
			const auto isCancelled = [&listing] { return listing->_delivery.isCancelled(); };
			if (!isCancelled())
				listing->_delivery.deliver(pickFolderPreviewFiles(listing->_folder, listing->_maxFiles, listing->_failedPaths, isCancelled), listing);
		});
	}

	AsyncDelivery<ImageSource::Result> _delivery;

private:
	void renderFiles(std::optional<std::vector<FolderPreviewFile>> files)
	{
		if (!files)
			return finish({ .state = ImageSource::ResultState::Blocked });

		_files = std::move(*files);
		const QSize cellPx = FolderShape{ toDevicePixels(_box, _dpr) }.cell(smallestGridFor(_files.size()), 0).size();
		const QSize cellBox = QSize{ qFloor(cellPx.width() / _dpr), qFloor(cellPx.height() / _dpr) }.expandedTo({ 1, 1 });
		if (cellBox != _cellBox)
			_imagesByPath.clear();
		_cellBox = cellBox;
		renderMissingFiles();
	}

	void renderMissingFiles()
	{
		std::vector<FolderPreviewFile> filesToRender;
		for (const FolderPreviewFile& file : _files)
		{
			// No more than may still fail; the rest follow once these have loaded
			if (!_imagesByPath.contains(file.path) && std::ssize(filesToRender) < MAX_FAILED_FILES - _failedPaths.size())
				filesToRender.push_back(file);
		}

		_rendersPending = filesToRender.size();
		for (const FolderPreviewFile& file : filesToRender)
		{
			if (file.kind == EntryKind::Video)
				renderFile(VideoFrameSource{ file.path, {} }, file.path);
			else
				renderFile(ImageFilesSource{ QStringList{ file.path } }, file.path);
		}
		if (_rendersPending == 0)
			finishOrContinue();
	}

	template <typename Source>
	void renderFile(const Source& source, const QString& path)
	{
		if (std::optional<ImageSource::Result> result = source.renderNow(_cellBox, _dpr))
		{
			storeResult(path, std::move(*result));
			return;
		}
		_requests.push_back(source.renderAsync(_cellBox, _dpr, _context, [this, path](ImageSource::Result result) {
			if (result.state == ImageSource::ResultState::Blocked)
				return finish(std::move(result));
			storeResult(path, std::move(result));
			if (_rendersPending == 0)
				finishOrContinue();
		}));
	}

	void storeResult(const QString& path, ImageSource::Result result)
	{
		--_rendersPending;
		if (result.image.isNull())
			_failedPaths.insert(path);
		else
			_imagesByPath.insert(path, std::move(result.image));
	}

	void finishOrContinue()
	{
		std::vector<QImage> images;
		for (const FolderPreviewFile& file : _files)
		{
			if (const auto image = _imagesByPath.constFind(file.path); image != _imagesByPath.cend())
				images.push_back(*image);
		}
		if (images.size() == _files.size() || _failedPaths.size() >= MAX_FAILED_FILES)
			finish({ .image = drawFolder(toDevicePixels(_box, _dpr), _dpr, _color, smallestGridFor(_files.size()), images) });
		// Listed again only after a failure: this bounds the listings even in a folder that keeps changing
		else if (std::ranges::any_of(_files, [this](const FolderPreviewFile& file) { return _failedPaths.contains(file.path); }))
			listFiles();
		else
			renderMissingFiles();
	}

	void finish(ImageSource::Result result)
	{
		_requests.clear(); // no callback may follow
		_imagesByPath.clear();
		_delivery.deliver(std::move(result), shared_from_this());
	}

private:
	const QString _folder;
	const QColor _color;
	const QSize _box;
	const qreal _dpr;
	QObject* const _context;

	std::vector<AsyncRequest> _requests; // the listings' and the files'
	std::vector<FolderPreviewFile> _files; // the last listing's
	QSize _cellBox; // the images are rendered for it
	QHash<QString, QImage> _imagesByPath;
	QSet<QString> _failedPaths;
	size_t _rendersPending = 0;
};

} // namespace

FolderSource::FolderSource(QString folder, const QColor& color)
	: _folder{ std::move(folder) }, _color{ color }
{
}

std::optional<ImageSource::Result> FolderSource::renderNow(QSize box, qreal dpr) const
{
	using enum ImageSource::ResultState;
	return ImageSource::Result{ .image = drawFolder(toDevicePixels(box, dpr), dpr, _color), .state = _folder.isEmpty() ? Final : Provisional };
}

AsyncRequest FolderSource::renderAsync(QSize box, qreal dpr, QObject* context, std::function<void(ImageSource::Result)> done) const
{
	assert_and_return_r(!_folder.isEmpty(), {});
	const auto job = std::make_shared<FolderJob>(_folder, _color, box, dpr, context, std::move(done));
	job->listFiles();
	return AsyncRequest{ std::shared_ptr<AsyncDeliveryState>{ job, &job->_delivery } };
}
