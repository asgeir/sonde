#pragma once

/// @file inputchanges_p.h
/// @brief Private: what an input changed in its window (design 0130), for the input tools,
///        object_invoke and object_set.

#include <sonde/sonde_core_export.h>
#include <sonde/types.h>

#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QSet>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <memory>
#include <utility>

namespace Sonde::Detail {

struct Snapshot;

/// @brief Most objects an input compares; a window with more isn't compared (0130, D3).
constexpr int kMaxInputObjects = 500;
/// @brief Most changes in an input's text (0130, D4).
constexpr int kInputChangeLines = 10;
/// @brief How long object_invoke and object_set wait before comparing, as the input tools'
///        default settleMs.
constexpr int kInputSettleMs = 100;

/// @brief What the objects under some roots were before an input, to say afterwards what it
///        changed (design 0130). Copied cheaply: the record is shared.
class SONDE_CORE_EXPORT InputChanges
{
public:
    /// @brief Nothing recorded: report() says nothing.
    InputChanges() = default;

    /// @brief Records the objects under @p roots and their values, unless there are more
    ///        than kMaxInputObjects; @p where names them in the reply ("the window").
    static InputChanges record(const QObjectList &roots, const QString &where);

    /// @brief Records the window of @p o: its outermost ancestor in Sonde's tree, if that
    ///        is visible; else the visible roots of the tree, as for an object with no
    ///        window, such as a model.
    static InputChanges recordAround(QObject *o);

    /// @brief What the reply says.
    struct Report
    {
        QString text; ///< A "Changed:" block, "Nothing changed", or why it wasn't compared:
        ///< empty if nothing was recorded. Starts with a line break.
        int changes = 0; ///< How many change lines there are, the ten in text included.
        bool compared = false; ///< Whether there is a `changes` count to give.
    };

    /// @brief Compares the objects now with the record, ranked (0130, D4), leaving out
    ///        focus and the (object id, property) pairs in @p skip, which the reply gives
    ///        already; @p first comes before the changes, such as windows that opened.
    ///        Keeps the record as the snapshot "input" (D5).
    Report report(const QSet<std::pair<QString, QString>> &skip = { },
                  const QStringList &first = { }) const;

private:
    std::shared_ptr<const Snapshot> m_before; ///< The record, or null.
    QString m_where; ///< "the window", or "the visible windows".
    qsizetype m_tooMany = 0; ///< How many objects there were, if more than kMaxInputObjects.
};

/// @brief After kInputSettleMs, adds what changed since @p before to @p result, unless it is
///        an error, and finishes @p call with it: object_invoke and object_set.
SONDE_CORE_EXPORT void finishWithChanges(const ToolCall &call, const ToolResult &result,
                                         const InputChanges &before);

} // namespace Sonde::Detail
