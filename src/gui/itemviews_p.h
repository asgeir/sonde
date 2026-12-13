#pragma once

/// @file itemviews_p.h
/// @brief Private: a view's rows from a rows provider or from accessibility, in window
///        coordinates, for model_read (design 0101).

#include <sonde/itemviews.h>

#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QRectF>
#include <QtCore/QStringList>

#include <optional>

class QObject;

namespace Sonde::ItemViews::Detail {

/// @brief Where rows came from.
enum class Source {
    Provider, ///< A rows provider the application registered.
    Accessibility, ///< What the view tells screen readers.
};

/// @brief One row, with its rectangle in window coordinates.
struct WindowRow
{
    QStringList cells; ///< Each column's text.
    std::optional<QRectF> rect; ///< Where it is in the window; empty if it isn't shown.
    bool selected = false; ///< Whether it is selected.
    bool current = false; ///< Whether it is the current row.
    QJsonObject
            data; ///< Anything else: the provider's data, or accessibility's description and state.
};

/// @brief Rows read from a view, and what is known about all of them.
struct ViewRows
{
    Source source = Source::Provider; ///< Where they came from.
    int total = 0; ///< How many rows the view has.
    int columns = 1; ///< How many columns.
    QStringList headers; ///< Column headers, if any.
    QList<WindowRow> rows; ///< The rows asked for.
    bool tree = false; ///< The rows are a tree's first level only.
};

/// @brief Rows of @p view from @p first, at most @p count, from the first rows provider
///        that knows it; std::nullopt if none does. Main thread.
std::optional<ViewRows> fromProvider(QObject *view, int first, int count);

/// @brief Rows of @p view from @p first, at most @p count, from its accessible interface,
///        or one below it with rows; std::nullopt if it has none. Main thread.
std::optional<ViewRows> fromAccessibility(QObject *view, int first, int count);

} // namespace Sonde::ItemViews::Detail
