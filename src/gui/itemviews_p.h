#pragma once

/// @file itemviews_p.h
/// @brief Private: a view's rows from a rows provider or from accessibility, in window
///        coordinates, for model_read (design 0101).

#include <sonde/itemviews.h>

#include "tablerows_p.h"

#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QRectF>
#include <QtCore/QStringList>

#include <optional>

class QObject;

namespace Sonde::ItemViews::Detail {

/// @brief Where rows came from: Sonde::Core's, which knows port objects too (design 0102).
using Source = Sonde::Detail::RowsSource;
/// @brief One row, with its rectangle in window coordinates.
using WindowRow = Sonde::Detail::TableRow;
/// @brief Rows read from a view, and what is known about all of them.
using ViewRows = Sonde::Detail::TableRows;

/// @brief Rows of @p view from @p first, at most @p count, from the first rows provider
///        that knows it; std::nullopt if none does. Main thread.
std::optional<ViewRows> fromProvider(QObject *view, int first, int count);

/// @brief Rows of @p view from @p first, at most @p count, from its accessible interface,
///        or one below it with rows; std::nullopt if it has none. Main thread.
std::optional<ViewRows> fromAccessibility(QObject *view, int first, int count);

} // namespace Sonde::ItemViews::Detail
