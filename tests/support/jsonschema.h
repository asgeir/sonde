#pragma once

/// @file jsonschema.h
/// @brief A small JSON Schema checker for the tests: the keywords Sonde's own event data
///        schemas use (type, properties, required, items, enum, additionalProperties,
///        description), and no others (design 0075, decision 7).

#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonValue>
#include <QtCore/QSet>
#include <QtCore/QStringList>

#include <cmath>

namespace SondeTest {

/// @brief Whether @p value is of the JSON Schema @p type ("integer": a number without a
///        fraction).
inline bool hasSchemaType(const QJsonValue &value, const QString &type)
{
    if (type == QLatin1StringView("object"))
        return value.isObject();
    if (type == QLatin1StringView("array"))
        return value.isArray();
    if (type == QLatin1StringView("string"))
        return value.isString();
    if (type == QLatin1StringView("boolean"))
        return value.isBool();
    if (type == QLatin1StringView("number"))
        return value.isDouble();
    if (type == QLatin1StringView("integer"))
        return value.isDouble() && std::trunc(value.toDouble()) == value.toDouble();
    if (type == QLatin1StringView("null"))
        return value.isNull();
    return false;
}

/// @brief What is wrong with @p schema itself: a keyword the checker doesn't know, a type it
///        doesn't know, or a property without a description. Empty if nothing. @p path names
///        where it is, for the messages.
inline QStringList schemaProblems(const QJsonObject &schema,
                                  const QString &path = QStringLiteral("schema"))
{
    static const QSet<QString> known{
        QStringLiteral("type"),       QStringLiteral("properties"),
        QStringLiteral("required"),   QStringLiteral("items"),
        QStringLiteral("enum"),       QStringLiteral("additionalProperties"),
        QStringLiteral("description")
    };
    QStringList problems;
    for (auto it = schema.constBegin(); it != schema.constEnd(); ++it) {
        if (!known.contains(it.key()))
            problems << path + QStringLiteral(": unknown keyword ") + it.key();
    }
    if (schema.contains(QStringLiteral("type"))
        && !QSet<QString>{ QStringLiteral("object"), QStringLiteral("array"),
                           QStringLiteral("string"), QStringLiteral("boolean"),
                           QStringLiteral("number"), QStringLiteral("integer"),
                           QStringLiteral("null") }
                    .contains(schema.value(QStringLiteral("type")).toString())) {
        problems << path + QStringLiteral(": unknown type");
    }
    if (schema.contains(QStringLiteral("additionalProperties"))
        && !schema.value(QStringLiteral("additionalProperties")).isBool()) {
        problems << path + QStringLiteral(": additionalProperties is not a boolean");
    }
    const QJsonObject properties = schema.value(QStringLiteral("properties")).toObject();
    for (auto it = properties.constBegin(); it != properties.constEnd(); ++it) {
        const QJsonObject property = it.value().toObject();
        const QString at = path + u'.' + it.key();
        if (property.value(QStringLiteral("description")).toString().isEmpty())
            problems << at + QStringLiteral(": no description");
        problems << schemaProblems(property, at);
    }
    for (const auto &name : schema.value(QStringLiteral("required")).toArray()) {
        if (!properties.contains(name.toString())) {
            problems << path + QStringLiteral(": required ") + name.toString()
                            + QStringLiteral(" is not a property");
        }
    }
    if (schema.contains(QStringLiteral("items"))) {
        problems << schemaProblems(schema.value(QStringLiteral("items")).toObject(),
                                   path + QStringLiteral("[]"));
    }
    return problems;
}

/// @brief Where @p value doesn't match @p schema, one line each; empty if it does. @p path
///        names the value, for the messages.
inline QStringList schemaMismatches(const QJsonValue &value, const QJsonObject &schema,
                                    const QString &path = QStringLiteral("data"))
{
    QStringList out;
    if (schema.contains(QStringLiteral("type"))) {
        const QString type = schema.value(QStringLiteral("type")).toString();
        if (!hasSchemaType(value, type))
            return { path + QStringLiteral(": not of type ") + type };
    }
    if (schema.contains(QStringLiteral("enum"))
        && !schema.value(QStringLiteral("enum")).toArray().contains(value)) {
        out << path + QStringLiteral(": not one of the enum's values");
    }
    if (value.isObject()) {
        const QJsonObject object = value.toObject();
        const QJsonObject properties = schema.value(QStringLiteral("properties")).toObject();
        for (const auto &name : schema.value(QStringLiteral("required")).toArray()) {
            if (!object.contains(name.toString()))
                out << path + QStringLiteral(": no ") + name.toString();
        }
        const bool closed = schema.value(QStringLiteral("additionalProperties")) == false;
        for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
            const QString at = path + u'.' + it.key();
            if (properties.contains(it.key())) {
                out << schemaMismatches(it.value(), properties.value(it.key()).toObject(), at);
            } else if (closed) {
                out << at + QStringLiteral(": not in the schema");
            }
        }
    }
    if (value.isArray() && schema.contains(QStringLiteral("items"))) {
        const QJsonArray array = value.toArray();
        const QJsonObject items = schema.value(QStringLiteral("items")).toObject();
        for (qsizetype i = 0; i < array.size(); ++i) {
            out << schemaMismatches(array.at(i), items, path + u'[' + QString::number(i) + u']');
        }
    }
    return out;
}

} // namespace SondeTest
