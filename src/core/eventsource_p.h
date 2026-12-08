#pragma once

/// @file eventsource_p.h
/// @brief Private: the schema of an event source's `data`, which Sonde's own sources set
///        for the Events extension's `payloadSchema` (design 0075, decision 7).

#include <sonde/schema.h>
#include <sonde/sonde_core_export.h>

#include <QtCore/QJsonObject>
#include <QtCore/QStringList>

namespace Sonde {

class EventSource;

namespace Detail {

/// @brief Sets the JSON Schema of @p source's event `data`. Call it before the source is
///        added to a server: events/list reads it then.
SONDE_CORE_EXPORT void setEventDataSchema(EventSource *source, const QJsonObject &schema);

/// @brief The JSON Schema of @p source's event `data`: `{"type": "object"}` unless
///        setEventDataSchema() gave one.
SONDE_CORE_EXPORT QJsonObject eventDataSchema(const EventSource *source);

/// @brief An object schema with @p properties, of which @p required are always present, and
///        nothing else: Sonde's own sources list every field their `data` can have, and the
///        unit test (tests/core/test_eventschemas.cpp) holds them to it.
inline QJsonObject closedObject(const QJsonObject &properties, const QStringList &required = { },
                                const QString &description = { })
{
    QJsonObject o = Schema::described(Schema::object(properties, required), description);
    o.insert(QStringLiteral("additionalProperties"), false);
    return o;
}

} // namespace Detail

} // namespace Sonde
