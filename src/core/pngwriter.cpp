/// @file pngwriter.cpp
/// @brief A PNG writer and a box-filter scaler for RGBA pixels, without Qt GUI (design 0158).

#include "pngwriter_p.h"

#include <QtCore/QtEndian>

#include <algorithm>
#include <array>
#include <cstddef>

namespace Sonde::Detail {

namespace {

/// @brief The CRC-32 of PNG's chunks (ISO 3309), by table.
std::uint32_t crc32(const QByteArray &data)
{
    static const std::array<std::uint32_t, 256> table = [] {
        std::array<std::uint32_t, 256> t{ };
        for (std::uint32_t n = 0; n < 256; ++n) {
            std::uint32_t c = n;
            for (int k = 0; k < 8; ++k)
                c = (c & 1U) != 0 ? 0xEDB88320U ^ (c >> 1U) : c >> 1U;
            t.at(n) = c;
        }
        return t;
    }();
    std::uint32_t c = 0xFFFFFFFFU;
    for (const char byte : data)
        c = table.at((c ^ static_cast<std::uint8_t>(byte)) & 0xFFU) ^ (c >> 8U);
    return c ^ 0xFFFFFFFFU;
}

/// @brief @p value as 4 big-endian bytes.
QByteArray bigEndian(std::uint32_t value)
{
    QByteArray out(4, '\0');
    qToBigEndian(value, out.data());
    return out;
}

/// @brief A PNG chunk: length, type, data, and the CRC of type and data.
QByteArray chunk(const char *type, const QByteArray &data)
{
    const QByteArray typed = QByteArray(type) + data;
    return bigEndian(static_cast<std::uint32_t>(data.size())) + typed + bigEndian(crc32(typed));
}

} // namespace

RgbaImage scaledImage(const RgbaImage &image, int width, int height)
{
    RgbaImage out;
    if (width <= 0 || height <= 0 || image.width <= 0 || image.height <= 0)
        return out;
    out.width = width;
    out.height = height;
    out.pixels.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U);
    const double sx = static_cast<double>(image.width) / width;
    const double sy = static_cast<double>(image.height) / height;
    for (int y = 0; y < height; ++y) {
        // The source rows this row covers; at least one.
        const int y0 = std::min(image.height - 1, static_cast<int>(y * sy));
        const int y1 = std::max(y0 + 1, std::min(image.height, static_cast<int>((y + 1) * sy)));
        for (int x = 0; x < width; ++x) {
            const int x0 = std::min(image.width - 1, static_cast<int>(x * sx));
            const int x1 = std::max(x0 + 1, std::min(image.width, static_cast<int>((x + 1) * sx)));
            std::array<std::uint32_t, 4> sum{ };
            for (int v = y0; v < y1; ++v) {
                for (int u = x0; u < x1; ++u) {
                    const std::size_t at =
                            (static_cast<std::size_t>(v) * static_cast<std::size_t>(image.width)
                             + static_cast<std::size_t>(u))
                            * 4U;
                    for (std::size_t c = 0; c < 4; ++c)
                        sum.at(c) += image.pixels.at(at + c);
                }
            }
            const auto count = static_cast<std::uint32_t>((y1 - y0) * (x1 - x0));
            const std::size_t to = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width)
                                    + static_cast<std::size_t>(x))
                    * 4U;
            for (std::size_t c = 0; c < 4; ++c)
                out.pixels.at(to + c) = static_cast<std::uint8_t>((sum.at(c) + count / 2) / count);
        }
    }
    return out;
}

QByteArray encodePng(const RgbaImage &image)
{
    const auto w = static_cast<std::size_t>(std::max(0, image.width));
    const auto h = static_cast<std::size_t>(std::max(0, image.height));
    if (w == 0 || h == 0 || image.pixels.size() != w * h * 4U)
        return { };
    // Each row: filter type 0 (none), then RGB.
    QByteArray raw;
    raw.reserve(static_cast<qsizetype>(h) * static_cast<qsizetype>(1 + (w * 3)));
    for (std::size_t y = 0; y < h; ++y) {
        raw.append('\0');
        for (std::size_t x = 0; x < w; ++x) {
            const std::size_t at = (y * w + x) * 4U;
            raw.append(static_cast<char>(image.pixels.at(at)));
            raw.append(static_cast<char>(image.pixels.at(at + 1)));
            raw.append(static_cast<char>(image.pixels.at(at + 2)));
        }
    }
    // qCompress gives a zlib stream after 4 bytes of length, which PNG doesn't have.
    const QByteArray zlib = qCompress(raw, 6).mid(4);
    QByteArray header =
            bigEndian(static_cast<std::uint32_t>(w)) + bigEndian(static_cast<std::uint32_t>(h));
    header.append(static_cast<char>(8)); // bits a channel
    header.append(static_cast<char>(2)); // colour type: RGB
    header.append(3, '\0'); // compression, filter, interlace
    return QByteArray("\x89PNG\r\n\x1a\n", 8) + chunk("IHDR", header) + chunk("IDAT", zlib)
            + chunk("IEND", { });
}

} // namespace Sonde::Detail
