#pragma once

/// @file eventsource.h
/// @brief Sonde::EventSource, the base class of event streams.

#include <sonde/privateptr.h>
#include <sonde/types.h>

#include <QtCore/QObject>

namespace Sonde {

class EventSourcePrivate;
namespace Detail {
struct EventSourceAccess;
} // namespace Detail

/// @brief Base class for anything that produces a stream of events for MCP clients.
///
/// Events emitted by sources added to a Server are kept in a ring buffer and
/// made available through:
///   - MCP log notifications (notifications/message, filtered by logging/setLevel)
///   - the event_read / event_wait tools
///   - a subscribable resource, `events://<name>`
///
/// Use it directly or subclass it:
/// @code
/// auto *net = new Sonde::EventSource("network", "requests to the API server");
/// server.addEventSource(net);
/// net->emitEvent(Sonde::LogLevel::Warning, "Request timed out", "api");
/// @endcode
class SONDE_CORE_EXPORT EventSource : public QObject
{
    Q_OBJECT
public:
    /// @brief Creates a source called @p name (used in filters and resource URIs), described
    ///        by @p description in the events tools' descriptions.
    ///
    /// Both are fixed: the server builds the tools' descriptions from them when the
    /// source is added.
    explicit EventSource(QString name, QString description = { }, QObject *parent = nullptr);
    /// @brief Destroys the source; the server forgets it.
    ~EventSource() override;

    /// @brief The source's name.
    QString name() const;
    /// @brief Human-readable description shown in tool descriptions.
    QString description() const;

    /// @brief Emits an event. Thread-safe: eventOccurred() is emitted on the
    ///        calling thread, and a Server records the event there, so it is
    ///        buffered even while the source's own thread is blocked. Don't
    ///        destroy the source while another thread may call this.
    void emitEvent(LogLevel level, const QString &message, const QString &category = { },
                   const QJsonObject &data = { });

Q_SIGNALS:
    /// @brief An event was emitted (sequence is still 0; the server assigns it).
    ///
    /// Emitted on the thread that called emitEvent(). Connect with a context
    /// object (the usual automatic connection) to receive it on that object's thread.
    void eventOccurred(const Sonde::Event &event);

private:
    friend struct Detail::EventSourceAccess; // Sonde's own sources' data schemas (0075)
    PrivatePtr<EventSourcePrivate> d; ///< Implementation.
};

} // namespace Sonde
