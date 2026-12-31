#pragma once

/// @file screenshotregion_p.h
/// @brief window_screenshot's region arguments, shared by a Qt application's tool and a
///        surface's (design 0182). Header only: both libraries read them the same way.

#include <QtCore/QJsonObject>
#include <QtCore/QRectF>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <optional>

namespace Sonde::Detail {

/// @brief What window_screenshot's arguments ask for besides the window: a rectangle, an
///        object, and a margin around either (design 0182).
struct ScreenshotRegion
{
    /// @brief The rectangle "x", "y", "width", "height", if given: in the window's logical
    ///        pixels, or in a surface's "space".
    std::optional<QRectF> rect;
    QString object; ///< "object": a Qt object's spec, or a surface's place; empty if none.
    double margin = 0; ///< "margin": logical pixels around the rectangle or the object.
    bool hasMargin = false; ///< Whether "margin" was given.
    /// @brief Whether the image is of a region, at the frame's own pixels: a rectangle, or
    ///        an object with a margin. An object alone keeps logical pixels, as before.
    [[nodiscard]] bool isRegion() const { return rect.has_value() || hasMargin; }
};

/// @brief @p r grown by @p margin on each side.
inline QRectF withMargin(const QRectF &r, double margin)
{
    return r.adjusted(-margin, -margin, margin, margin);
}

/// @brief The region @p args ask for; std::nullopt, with @p error, if they don't go together.
inline std::optional<ScreenshotRegion> screenshotRegion(const QJsonObject &args, QString *error)
{
    ScreenshotRegion region;
    region.object = args.value(QStringLiteral("object")).toString();
    const QStringList keys{ QStringLiteral("x"), QStringLiteral("y"), QStringLiteral("width"),
                            QStringLiteral("height") };
    int given = 0;
    for (const QString &key : keys)
        given += args.contains(key) ? 1 : 0;
    if (given != 0 && given != keys.size()) {
        *error = QStringLiteral("x, y, width and height go together: give all four, or none");
        return std::nullopt;
    }
    if (given == keys.size()) {
        const double width = args.value(QStringLiteral("width")).toDouble();
        const double height = args.value(QStringLiteral("height")).toDouble();
        if (width <= 0 || height <= 0) {
            *error = QStringLiteral("width and height must be above 0");
            return std::nullopt;
        }
        if (!region.object.isEmpty()) {
            *error = QStringLiteral("Give x, y, width and height, or object, not both");
            return std::nullopt;
        }
        region.rect = QRectF(args.value(QStringLiteral("x")).toDouble(),
                             args.value(QStringLiteral("y")).toDouble(), width, height);
    }
    if (args.contains(QStringLiteral("margin"))) {
        region.margin = args.value(QStringLiteral("margin")).toDouble();
        region.hasMargin = true;
        if (region.margin < 0) {
            *error = QStringLiteral("margin must be 0 or more");
            return std::nullopt;
        }
        if (!region.rect && region.object.isEmpty()) {
            *error = QStringLiteral("margin is around object, or around x, y, width and "
                                    "height: give one");
            return std::nullopt;
        }
    }
    return region;
}

/// @brief What a reply says of @p asked cut to @p bounds, as @p cut: empty if nothing was cut.
inline QString cutNote(const QRectF &asked, const QRectF &cut, const QString &edge)
{
    if (cut == asked)
        return { };
    return QStringLiteral("\nCut to %1: the region asked was (%2, %3) %4 × %5.")
            .arg(edge)
            .arg(asked.x())
            .arg(asked.y())
            .arg(asked.width())
            .arg(asked.height());
}

} // namespace Sonde::Detail
