#include "UiComponents/MediaGrid.h"
#include "UiComponents/ThumbnailWidget.h"
#include "TestHelpers.h"

#include <algorithm>
#include <functional>
#include <ranges>
#include <vector>

namespace {

// Starts with size, then lists every size that repeated zooming by step gives, up to the limit
[[nodiscard]] std::vector<int> zoomPath(int size, int step, int minSize, int maxSize)
{
	std::vector<int> path{ size };
	for (int next = MediaGrid::zoomedSize(size, step, minSize, maxSize); next != path.back(); next = MediaGrid::zoomedSize(next, step, minSize, maxSize))
		path.push_back(next);
	return path;
}

} // namespace

TEST_CASE("MediaGrid::zoomedSize: zooming out and in again passes the same sizes", "[gridzoom]")
{
	const std::vector<int> up = zoomPath(80, 1, 80, 800);
	CHECK(up.back() == 800);
	CHECK(std::ranges::adjacent_find(up, std::greater_equal<>{}) == up.end());
	CHECK(std::ranges::equal(zoomPath(800, -1, 80, 800), up | std::views::reverse));

	for (const int size : { 97, 109, 160 })
		CHECK(std::ranges::contains(up, size));

	CHECK(MediaGrid::zoomedSize(109, 3, 80, 800) == 145);
	CHECK(MediaGrid::zoomedSize(109, -3, 80, 800) == 80);
}

TEST_CASE("MediaGrid::zoomedSize: an unlisted size goes to the nearest listed one in that direction", "[gridzoom]")
{
	CHECK(MediaGrid::zoomedSize(107, 1, 80, 800) == 109);
	CHECK(MediaGrid::zoomedSize(107, -1, 80, 800) == 97);
}

TEST_CASE("MediaGrid::zoomedSize: stays within the limits", "[gridzoom]")
{
	CHECK(MediaGrid::zoomedSize(80, -1, 80, 800) == 80);
	CHECK(MediaGrid::zoomedSize(800, 1, 80, 800) == 800);
	CHECK(MediaGrid::zoomedSize(360, 1, 60, 360) == 360);
	CHECK(MediaGrid::zoomedSize(60, -1, 60, 600) == 60);
	CHECK(MediaGrid::zoomedSize(109, -100, 60, 600) == 60);
	CHECK(MediaGrid::zoomedSize(109, 100, 60, 600) == 600);
}

TEST_CASE("ThumbnailWidget::captionPixelSizeFor: one size on 109 to 180 px tiles; smaller below and larger above", "[gridzoom]")
{
	for (const int width : { 109, 132, 160, 180 })
		CHECK(ThumbnailWidget::captionPixelSizeFor(width) == 12);

	CHECK(ThumbnailWidget::captionPixelSizeFor(97) == 11);
	CHECK(ThumbnailWidget::captionPixelSizeFor(60) == 10);
	CHECK(ThumbnailWidget::captionPixelSizeFor(200) == 13);
	CHECK(ThumbnailWidget::captionPixelSizeFor(360) == 17);
	CHECK(ThumbnailWidget::captionPixelSizeFor(800) == 17);
}
