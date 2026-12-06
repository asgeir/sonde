/// @file qmlbindingtools.cpp
/// @brief The qml_binding tool: which properties of an object are bound now (design 0022).

#include <sonde/objecttree.h>
#include <sonde/qmltools.h>
#include <sonde/schema.h>

#include "qmldebugclient_p.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMetaProperty>
#include <QtCore/QPointer>
#include <QtCore/QProperty>
#include <QtCore/QThread>
#include <QtQml/QQmlContext>
#include <QtQml/qqml.h>

namespace Sonde {

using namespace ObjectTree;

namespace {

/// @brief @p value as compact JSON text.
QString jsonText(const QJsonValue &value)
{
    return QString::fromUtf8(QJsonDocument(QJsonArray{ value }).toJson(QJsonDocument::Compact))
            .mid(1)
            .chopped(1);
}

/// @brief Where broken bindings are reported, for the tool's answers.
QString brokenBindingsHint()
{
    return QStringLiteral(
            "Bindings broken by an assignment are reported as they happen: event_read with "
            "sources=['log'] and contains='qt.qml.binding.removal' gives, for each, the "
            "property, where it was assigned and where the binding was declared.");
}

/// @brief One property's binding state, as the tool reports it.
struct PropertyState
{
    QString name; ///< Property name.
    QString typeName; ///< Its type.
    QJsonValue value; ///< Its value.
    bool bound = false; ///< Whether a binding sets it now.
};

/// @brief The properties of @p object, each bound if a BINDABLE binding or (from the
///        service, @p service) a QML binding sets it.
QList<PropertyState> propertyStates(QObject *object, const QmlDebug::ServiceObject *service)
{
    QHash<QString, bool> boundByService;
    if (service) {
        for (const QmlDebug::ServiceProperty &p : service->properties)
            boundByService.insert(p.name, p.bound);
    }
    QList<PropertyState> states;
    const QMetaObject *mo = object->metaObject();
    for (int i = 0; i < mo->propertyCount(); ++i) {
        const QMetaProperty p = mo->property(i);
        PropertyState state;
        state.name = QString::fromLatin1(p.name());
        state.typeName = QString::fromLatin1(p.typeName());
        state.value = variantToJson(p.read(object));
        state.bound = (p.isBindable() && p.bindable(object).hasBinding())
                || boundByService.value(state.name);
        states << state;
    }
    return states;
}

/// @brief The answer, from @p states and what the service said about the object (if anything).
ToolResult answer(const QObject *object, const QString &property,
                  const QList<PropertyState> &states, const QmlDebug::ServiceObject *service,
                  const QString &serviceError)
{
    QStringList lines{ describe(object) };
    QJsonObject json{ { QStringLiteral("object"), idFor(object) } };
    if (service && service->url.isValid()) {
        const QString where = QStringLiteral("%1:%2:%3")
                                      .arg(service->url.toString())
                                      .arg(service->line)
                                      .arg(service->column);
        lines << QStringLiteral("declared at %1%2")
                         .arg(where,
                              service->idString.isEmpty()
                                      ? QString()
                                      : QStringLiteral(" (id: %1)").arg(service->idString));
        json.insert(QStringLiteral("declaredAt"), where);
    }
    if (!service) {
        lines << QStringLiteral("Only C++ BINDABLE properties are covered: bindings of "
                                "properties declared in QML can't be seen (%1).")
                         .arg(serviceError);
        json.insert(QStringLiteral("qmlBindings"), serviceError);
    }

    if (!property.isEmpty()) {
        for (const PropertyState &s : states) {
            if (s.name != property)
                continue;
            lines << QStringLiteral("%1: %2; value %3 (%4)")
                             .arg(s.name,
                                  s.bound ? QStringLiteral("bound") : QStringLiteral("not bound"),
                                  jsonText(s.value), s.typeName);
            if (!s.bound)
                lines << brokenBindingsHint();
            json.insert(QStringLiteral("property"), s.name);
            json.insert(QStringLiteral("bound"), s.bound);
            json.insert(QStringLiteral("value"), s.value);
            return ToolResult::structured(json).setMessage(lines.join(QLatin1Char('\n')));
        }
        QStringList names;
        for (const PropertyState &s : states)
            names << s.name;
        return ToolResult::error(
                QStringLiteral("%1 has no property '%2'. Its properties: %3")
                        .arg(describeBrief(object), property, names.join(QStringLiteral(", "))));
    }

    QStringList bound;
    QJsonArray boundJson;
    for (const PropertyState &s : states) {
        if (!s.bound)
            continue;
        bound << QStringLiteral("  %1: %2 = %3").arg(s.name, s.typeName, jsonText(s.value));
        boundJson.append(s.name);
    }
    lines << (bound.isEmpty() ? QStringLiteral("No property is bound now.")
                              : QStringLiteral("Bound now (%1 of %2 properties):")
                                        .arg(bound.size())
                                        .arg(states.size()));
    lines << bound;
    lines << brokenBindingsHint();
    json.insert(QStringLiteral("bound"), boundJson);
    return ToolResult::structured(json).setMessage(lines.join(QLatin1Char('\n')));
}

/// @brief The qml_binding tool.
void qmlBinding(const ToolCall &call)
{
    const QJsonObject args = call.arguments();
    const auto found = find(args.value(QStringLiteral("object")).toString());
    if (!found) {
        call.fail(found.error().message);
        return;
    }
    QObject *object = *found;
    if (object->thread() != QThread::currentThread()) {
        // Its properties and bindings are its thread's to read (design 0059).
        call.fail(QStringLiteral("%1: qml_binding reads an object from the main thread; "
                                 "object_inspect reads one of another thread on its thread")
                          .arg(describe(object)));
        return;
    }
    const QString property = args.value(QStringLiteral("property")).toString();
    if (!qmlContext(object)) {
        call.finish(answer(object, property, propertyStates(object, nullptr), nullptr,
                           QStringLiteral("this object wasn't created by QML")));
        return;
    }
    const QPointer<QObject> target(object);
    QmlDebug::fetchProperties(
            object, call.context(),
            [call, target, property](const QmlDebug::ServiceObject *service, const QString &why) {
                if (!target) {
                    call.fail(QStringLiteral("The object was destroyed"));
                    return;
                }
                call.finish(
                        answer(target, property, propertyStates(target, service), service, why));
            });
}

} // namespace

void installQmlBindingTool(Server &server)
{
    ToolDefinition def;
    def.name = QStringLiteral("qml_binding");
    def.title = QStringLiteral("QML bindings");
    def.description = QStringLiteral(
            "Which properties of an object are bound now (set by a binding such as 'enabled: "
            "form.valid') and which aren't: to find a binding an assignment broke.");
    def.inputSchema = Schema::object(
            {
                    { QStringLiteral("object"),
                      Schema::property(JsonType::String, QStringLiteral("Object spec.")) },
                    { QStringLiteral("property"),
                      Schema::property(JsonType::String, QStringLiteral("One property.")) },
            },
            { QStringLiteral("object") });
    def.annotations = QJsonObject{ { QStringLiteral("readOnlyHint"), true } };
    server.addAsyncTool(def, qmlBinding);
}

} // namespace Sonde
