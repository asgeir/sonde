#pragma once

/// @file itemviews.h
/// @brief Rows of a view that has no item model, given by the application (design 0101).
///
/// model_read reads a view's rows from the first of: a rows provider registered here, the
/// QAbstractItemModel the view shows, and what the view tells screen readers through
/// QAccessible. A view that paints its items from data of its own can register a provider
/// so that model_read reads them, with their text and where each is.

#include <sonde/global.h>
#include <sonde/sonde_gui_export.h>

#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QRectF>
#include <QtCore/QStringList>

#include <functional>
#include <optional>

class QObject;

namespace Sonde::ItemViews {

/// @brief One row as the view shows it.
struct Row
{
    QStringList cells; ///< Each column's text, as shown.
    QRectF rect; ///< Where it is, in the view's own coordinates; empty if it isn't shown.
    ///< For a scroll area, the view itself, not its viewport: map a visualRect() with
    ///< viewport()->mapTo(view, ...), or the rows are off by the frame and header.
    bool selected = false; ///< Whether it is selected.
    bool current = false; ///< Whether it is the current row (the one keys act on).
    QJsonObject data; ///< Anything else worth reading, as JSON.
};

/// @brief The rows asked for, and what model_read says about the whole view.
struct Rows
{
    int total = 0; ///< How many rows the view has.
    QStringList headers; ///< Column headers, if it has any.
    QList<Row> rows; ///< The rows from the first asked for, at most as many as asked for.
};

/// @brief Rows of @p view from @p first, at most @p count of them; std::nullopt if this
///        provider doesn't know the view. Called on the main thread.
using RowsProvider = std::function<std::optional<Rows>(QObject *view, int first, int count)>;

/// @brief Adds @p provider under @p key; a second one with the same key replaces it, and
///        an empty one removes it. Call it on the main thread.
SONDE_GUI_EXPORT void addRowsProvider(const QString &key, RowsProvider provider);
/// @brief Removes the provider under @p key, if there is one: before what it reads goes
///        (design 0102). Call it on the main thread.
SONDE_GUI_EXPORT void removeRowsProvider(const QString &key);

} // namespace Sonde::ItemViews
