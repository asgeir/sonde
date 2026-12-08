/// @file eventsource.cpp
/// @brief Implementation of EventSource.

#include <sonde/eventsource.h>

#include "eventsource_p.h"

#include <utility>

namespace Sonde {

/// @brief EventSource's private part.
class EventSourcePrivate
{
public:
    QString name; ///< Source name; fixed, so emitEvent() may read it from any thread.
    QString description; ///< Description for tools; fixed.
    QJsonObject dataSchema; ///< Schema of the events' data (design 0075); empty: an object.
};

EventSource::EventSource(QString name, QString description, QObject *parent)
    : QObject(parent), d(new EventSourcePrivate{ std::move(name), std::move(description), { } })
{
    static const int id = qRegisterMetaType<Sonde::Event>();
    Q_UNUSED(id);
}

EventSource::~EventSource() = default;

QString EventSource::name() const
{
    return d->name;
}

QString EventSource::description() const
{
    return d->description;
}

void EventSource::emitEvent(LogLevel level, const QString &message, const QString &category,
                            const QJsonObject &data)
{
    Event e;
    e.timestamp = QDateTime::currentDateTime();
    e.source = d->name;
    e.level = level;
    e.category = category;
    e.message = message;
    e.data = data;
    // On the calling thread: a Server records the event right away, so events from
    // other threads arrive even while the source's thread is blocked. Receivers
    // that connect with a context object get it on their own thread, as usual.
    Q_EMIT eventOccurred(e);
}

/// @brief Reaches a source's private part for the functions in eventsource_p.h.
struct Detail::EventSourceAccess
{
    /// @brief The private part of @p source.
    static EventSourcePrivate *get(EventSource *source) { return source->d.get(); }
    /// @brief The private part of @p source.
    static const EventSourcePrivate *get(const EventSource *source) { return source->d.get(); }
};

void Detail::setEventDataSchema(EventSource *source, const QJsonObject &schema)
{
    EventSourceAccess::get(source)->dataSchema = schema;
}

QJsonObject Detail::eventDataSchema(const EventSource *source)
{
    const QJsonObject &schema = EventSourceAccess::get(source)->dataSchema;
    if (schema.isEmpty())
        return QJsonObject{ { QStringLiteral("type"), QStringLiteral("object") } };
    return schema;
}

} // namespace Sonde
