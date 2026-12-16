#include "ImageDecoding/ImageScaling.h"
#include "Core/CpuThreadPool.h"
#include "assert/advanced_assert.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include "resize/qimage_resize.h"
RESTORE_COMPILER_WARNINGS

static ImageProcessing::ResizeKernel resizeKernel(ScaleFilter filter)
{
	using ImageProcessing::ResizeKernel;
	switch (filter)
	{
	case ScaleFilter::Auto: return ResizeKernel::Auto;
	case ScaleFilter::NearestNeighbor: return ResizeKernel::NearestNeighbor;
	case ScaleFilter::Area: return ResizeKernel::Area;
	case ScaleFilter::Bicubic: return ResizeKernel::CatmullRom;
	case ScaleFilter::Lanczos3: return ResizeKernel::Lanczos3;
	}

	assert_unconditional_r("Unknown ScaleFilter");
	return ResizeKernel::Auto;
}

void scaleWithImageProcessing(QImage& dest, const QImage& source, const QRect& srcRect, ScaleFilter filter)
{
	ImageProcessing::resizeWithQtFallback(dest, source, srcRect, cpuParallelFor, resizeKernel(filter));
}
