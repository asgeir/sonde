#pragma once

/// @file pngwriter_p.h
/// @brief A PNG writer and a box-filter scaler for RGBA pixels, for Sonde::Core, which has no
///        Qt GUI: a surface's frame as window_screenshot gives it (design 0158).

#include <QtCore/QByteArray>

#include <cstdint>
#include <vector>

namespace Sonde::Detail {

/// @brief 8-bit RGBA pixels, rows top first.
struct RgbaImage
{
    int width = 0; ///< Pixels.
    int height = 0; ///< Pixels.
    std::vector<std::uint8_t> pixels; ///< width × height × 4 bytes.
};

/// @brief @p image scaled to @p width × @p height, each pixel the average of the pixels it
///        covers (or the nearest, when it is made larger).
RgbaImage scaledImage(const RgbaImage &image, int width, int height);

/// @brief @p image as a PNG, opaque: its alpha is left out, as a window's frame often has 0
///        there. Empty if @p image has no pixels or its pixels don't match its size.
QByteArray encodePng(const RgbaImage &image);

} // namespace Sonde::Detail
