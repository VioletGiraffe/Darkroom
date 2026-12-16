#pragma once

#include "utils/imagescaling.h" // qtutils

// The apps' ImageScaleFunction: image-processing's resize on the CPU pool, QImage::scaled where it refuses the images.
// Bicubic is Catmull-Rom.
void scaleWithImageProcessing(QImage& dest, const QImage& source, const QRect& srcRect, ScaleFilter filter);
