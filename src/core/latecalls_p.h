#pragma once

/// @file latecalls_p.h
/// @brief Private: calls that Sonde answered itself while the main thread was blocked, and
///        that finished afterwards (design 0058). The stalls event that ends the block
///        reports them.

#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QString>

#include <mutex>
#include <utility>

namespace Sonde::Detail {

/// @brief Calls answered early that finished later, waiting to be reported. Thread-safe:
///        a call finishes on the main thread, and a resource read is noted from the
///        server's worker thread.
class LateCallLog
{
public:
    /// @brief One call that finished after Sonde had answered it.
    struct Entry
    {
        QString what; ///< The tool's name, or "reading URI".
        qint64 answeredAfterMs = 0; ///< From its start to Sonde's answer.
        qint64 tookMs = 0; ///< From its start to its end.
        QString outcome; ///< The first line of its result, or "error: " and its message.
    };

    /// @brief Most entries kept: an application without a stalls source never takes them.
    static constexpr int kMaxEntries = 16;

    /// @brief Notes @p entry; the oldest goes when the log is full.
    void add(const Entry &entry)
    {
        const std::scoped_lock lock(m_mutex);
        if (m_entries.size() >= kMaxEntries)
            m_entries.removeFirst();
        m_entries.append(entry);
    }

    /// @brief Takes every entry, oldest first.
    QList<Entry> take()
    {
        const std::scoped_lock lock(m_mutex);
        return std::exchange(m_entries, { });
    }

    /// @brief @p entries as the stalls event's "calls" field.
    static QJsonArray toJson(const QList<Entry> &entries)
    {
        QJsonArray calls;
        for (const Entry &e : entries) {
            calls.append(QJsonObject{ { QStringLiteral("call"), e.what },
                                      { QStringLiteral("answeredAfterMs"), e.answeredAfterMs },
                                      { QStringLiteral("tookMs"), e.tookMs },
                                      { QStringLiteral("outcome"), e.outcome } });
        }
        return calls;
    }

    /// @brief @p entries in words, one line each, for the stalls event's message.
    static QString describe(const QList<Entry> &entries)
    {
        QString text;
        for (const Entry &e : entries) {
            text += QStringLiteral("\n%1, answered after %2 s, finished after %3 s: %4")
                            .arg(e.what)
                            .arg(static_cast<double>(e.answeredAfterMs) / 1000.0, 0, 'f', 1)
                            .arg(static_cast<double>(e.tookMs) / 1000.0, 0, 'f', 1)
                            .arg(e.outcome);
        }
        return text;
    }

private:
    std::mutex m_mutex; ///< Guards m_entries.
    QList<Entry> m_entries; ///< Oldest first.
};

} // namespace Sonde::Detail
