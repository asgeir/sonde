#pragma once

/// @file inputchanges_p.h
/// @brief Private: what an input changed in its window (design 0130) and what it logged
///        (design 0131), for the input tools, object_invoke and object_set.

#include "stalleventsource_p.h"

#include <sonde/server.h>
#include <sonde/sonde_core_export.h>
#include <sonde/types.h>

#include <QtCore/QDateTime>
#include <QtCore/QJsonObject>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QSet>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <functional>
#include <memory>
#include <utility>

namespace Sonde {

class EventBuffer;

namespace Detail {

struct Snapshot;

/// @brief Most objects an input compares; a window with more isn't compared (0130, D3).
constexpr int kMaxInputObjects = 500;
/// @brief How long the walk before an input may take; past it, the input isn't compared
///        (design 0138, D2).
constexpr int kInputBudgetMs = 100;
/// @brief Most changes in an input's text (0130, D4).
constexpr int kInputChangeLines = 10;
/// @brief How long object_invoke and object_set wait before comparing, as the input tools'
///        default settleMs.
constexpr int kInputSettleMs = 100;
/// @brief Longest a reply waits, past its settle time, for the event of a stall that ended
///        during it: two of the stalls source's ticks (design 0189, D3).
constexpr int kStallWaitMs = 200;
/// @brief How often a reply checks whether a stall's event is still owed (design 0189).
constexpr int kStallPollMs = 16;

/// @brief What the objects under some roots were before an input, to say afterwards what it
///        changed (design 0130). Copied cheaply: the record is shared.
class SONDE_CORE_EXPORT InputChanges
{
public:
    /// @brief Nothing recorded: report() says nothing.
    InputChanges() = default;

    /// @brief Records the objects under @p roots and their values, unless there are more
    ///        than kMaxInputObjects or reading them takes longer than the budget; @p where
    ///        names them in the reply ("the window").
    static InputChanges record(const QObjectList &roots, const QString &where);

    /// @brief Sets the budget of the walk before an input to @p ms, for tests: 0 has passed
    ///        before the walk starts. On the GUI thread only.
    static void setBudgetForTests(int ms);

    /// @brief Records the window of @p o: its outermost ancestor in Sonde's tree, if that
    ///        is visible; else the visible roots of the tree, as for an object with no
    ///        window, such as a model.
    static InputChanges recordAround(QObject *o);

    /// @brief What the reply says.
    struct Report
    {
        QString text; ///< A "Changed:" block, "Nothing changed", or why it wasn't compared:
        ///< empty if nothing was recorded. Starts with a line break.
        int changes = 0; ///< How many changes there are, those listed and geometry included.
        /// How many objects moved or changed size (design 0199): counted, not listed.
        int geometryObjects = 0;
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
    int m_overBudget = -1; ///< The budget in ms, if reading the objects took longer; else -1.
};

/// @brief Most events an input's reply lists (0131, D2).
constexpr int kInputEventLines = 5;
/// @brief How long before an input a category is looked at, to tell whether it logs
///        steadily (0131, D3).
constexpr int kSteadyLoggingMs = 2000;
/// @brief How many events in kSteadyLoggingMs make a category steady: more than one action
///        logs in a few seconds of an agent's calls.
constexpr int kSteadyLoggingEvents = 3;

/// @brief Where the server's event buffer was before an input, to say afterwards what the
///        input logged (design 0131). Copied cheaply.
class SONDE_CORE_EXPORT InputEvents
{
public:
    /// @brief Nothing recorded: report() says nothing.
    InputEvents() = default;

    /// @brief Notes the buffer's newest event, and the categories that logged at least
    ///        kSteadyLoggingEvents times in the kSteadyLoggingMs before, of @p call's server.
    ///        On the server's thread.
    static InputEvents record(const ToolCall &call);

    /// @brief What the reply says.
    struct Report
    {
        QString text; ///< A "Logged:" block starting with a line break, or empty.
        int logged = 0; ///< How many events since the record, steady ones included.
        quint64 since = 0; ///< The buffer's newest sequence at the record.
    };

    /// @brief The events since the record, `focus` left out (the reply gives focus): up
    ///        to kInputEventLines, warnings and errors first, those of steady categories
    ///        counted, not listed. Then a line for each stall that ended since the record
    ///        and whose event is still to come (design 0189, D4). On the server's thread.
    Report report() const;

    /// @brief Whether a stall that ended since the record is still to get its event
    ///        (design 0189, D2). On the server's thread.
    bool stallOwed() const;
    /// @brief Calls @p done once no stall is owed, polling every kStallPollMs, or once
    ///        kStallWaitMs have passed (design 0189); at once if none is owed. Nothing runs
    ///        if @p call ends first. On the server's thread.
    void whenNoStallOwed(const ToolCall &call, std::function<void()> done) const;

    /// @brief How many polls replies have made, in this process, because a stall's event
    ///        was owed: each one is kStallPollMs more. For tests, which count polls rather
    ///        than time a reply (design 0189).
    static quint64 stallWaitPolls();
    /// @brief Counts a poll made because a stall's event was owed (stallWaitPolls()).
    static void countStallWaitPoll();

private:
    /// @brief The stalls owed that ended since the record.
    QList<StallEventSourcePrivate::OwedStall> owedSince() const;

    std::shared_ptr<const EventBuffer> m_buffer; ///< The server's buffer, or null.
    QPointer<Server> m_server; ///< The server, for the stalls it is owed.
    quint64 m_since = 0; ///< The newest sequence at the record.
    qint64 m_beganSteadyMs = 0; ///< When the record was made, on MainThreadCalls' clock.
    QDateTime m_began; ///< When the record was made.
    QSet<std::pair<QString, QString>> m_steady; ///< (source, category) logging before.
};

/// @brief After kInputSettleMs, adds what changed since @p before and what was logged since
///        @p events to @p result, unless it is an error, and finishes @p call with it:
///        object_invoke and object_set.
SONDE_CORE_EXPORT void finishWithChanges(const ToolCall &call, const ToolResult &result,
                                         const InputChanges &before, const InputEvents &events);

/// @brief state_wait's "still" (design 0179): finishes @p call once the input the application
///        receives has settled for @p settleMs and nothing scrolls, or at @p timeoutMs.
using StillWait = std::function<void(const ToolCall &call, int settleMs, int timeoutMs)>;

/// @brief Sets how state_wait's "still" waits: the GUI module's, which sees input. Without
///        one, it answers after settleMs that no input arrived. On the GUI thread.
SONDE_CORE_EXPORT void setStillWait(StillWait wait);

/// @brief Adds `logged` and `sinceSequence` to @p structured, if anything was logged.
SONDE_CORE_EXPORT void addLogged(QJsonObject *structured, const InputEvents::Report &logged);

} // namespace Detail

} // namespace Sonde
