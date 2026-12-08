/// @file mirrors.cpp
/// @brief Mirrors of the application's objects (design 0071).

#include "mirrors.h"

#include "daemonclient.h"

#include <sonde/objecttree.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QJsonArray>
#include <QtCore/QMetaMethod>

#include <algorithm>
#include <utility>

namespace Sonde::Viewer {

namespace {

/// @brief The text of a tool's answer @p response: its error, or its first text block.
QString answerText(const QJsonObject &response)
{
    if (response.contains(QStringLiteral("error"))) {
        return response.value(QStringLiteral("error"))
                .toObject()
                .value(QStringLiteral("message"))
                .toString();
    }
    const QJsonArray content = response.value(QStringLiteral("result"))
                                       .toObject()
                                       .value(QStringLiteral("content"))
                                       .toArray();
    return content.first().toObject().value(QStringLiteral("text")).toString();
}

/// @brief Whether @p response is a tool's answer that failed.
bool failed(const QJsonObject &response)
{
    return response.contains(QStringLiteral("error"))
            || response.value(QStringLiteral("result"))
                       .toObject()
                       .value(QStringLiteral("isError"))
                       .toBool();
}

/// @brief Whether QQmlPropertyMap keeps @p name for itself: a property or method of its own.
bool reserved(const QString &name)
{
    const QMetaObject &mo = QQmlPropertyMap::staticMetaObject;
    const QByteArray latin = name.toLatin1();
    if (mo.indexOfProperty(latin.constData()) >= 0)
        return true;
    for (int i = 0; i < mo.methodCount(); ++i) {
        if (mo.method(i).name() == latin)
            return true;
    }
    return name == QLatin1StringView("sondeDescribe");
}

} // namespace

Mirror::Mirror(QString spec, DaemonClient *client, QObject *parent)
    : QQmlPropertyMap(this, parent), m_spec(std::move(spec)), m_client(client)
{
}

void Mirror::update(const QJsonObject &structure)
{
    m_className = structure.value(QStringLiteral("class")).toString();
    setObjectName(structure.value(QStringLiteral("name")).toString());
    m_properties.clear();
    const QJsonArray properties = structure.value(QStringLiteral("properties")).toArray();
    for (const auto &v : properties) {
        const QJsonObject p = v.toObject();
        const QString name = p.value(QStringLiteral("name")).toString();
        Property property;
        property.type = p.value(QStringLiteral("type")).toString();
        property.declaredBy = p.value(QStringLiteral("class")).toString();
        property.writable = p.value(QStringLiteral("writable")).toBool();
        property.dynamic = p.value(QStringLiteral("dynamic")).toBool();
        property.shown = !reserved(name);
        m_properties.append({ name, property });
        if (!property.shown)
            continue;
        // Points, sizes and rects become maps, so QML reads geometry.width.
        const QVariant value = p.value(QStringLiteral("value")).toVariant();
        if (this->value(name) != value)
            insert(name, value);
    }
}

QVariantMap Mirror::sondeDescribe() const
{
    // In the order object_inspect lists them: the class's own first, its bases after.
    QStringList order;
    QHash<QString, QVariantList> byClass;
    for (const auto &[name, p] : m_properties) {
        const QString declaredBy = p.dynamic ? m_className : p.declaredBy;
        auto entry = byClass.find(declaredBy);
        if (entry == byClass.end()) {
            order << declaredBy;
            entry = byClass.insert(declaredBy, { });
        }
        *entry << QVariantMap{ { QStringLiteral("name"), name },
                               { QStringLiteral("type"), p.type },
                               { QStringLiteral("writable"), p.writable && p.shown },
                               { QStringLiteral("notifies"), true } };
    }
    // object_inspect lists a class's bases' properties first: the most derived class last.
    std::reverse(order.begin(), order.end());
    QVariantList classes;
    for (const QString &c : std::as_const(order)) {
        classes << QVariantMap{ { QStringLiteral("name"), c },
                                { QStringLiteral("properties"), byClass.value(c) } };
    }
    return { { QStringLiteral("className"), m_className }, { QStringLiteral("classes"), classes } };
}

QVariant Mirror::updateValue(const QString &key, const QVariant &input)
{
    QVariant before = value(key);
    if (!m_client)
        return before;
    const QJsonObject arguments{ { QStringLiteral("object"), m_spec },
                                 { QStringLiteral("property"), key },
                                 { QStringLiteral("value"), ObjectTree::variantToJson(input) } };
    const QPointer<Mirror> self(this);
    m_client->callTool(QStringLiteral("object_set"), arguments,
                       [self, key, before](const QJsonObject &response) {
                           if (!self || !failed(response))
                               return;
                           // The application keeps its value; so does the mirror.
                           const QString why = answerText(response);
                           self->insert(key, before);
                           self->m_failedWrites << key + QStringLiteral(": ") + why;
                           Q_EMIT self->writeFailed(key, why);
                       });
    return input; // shown at once; the next read says what the application has
}

Mirrors::Mirrors(DaemonClient *client, QObject *parent)
    : QObject(parent), m_client(client), m_root(new QObject(QCoreApplication::instance()))
{
    m_root->setObjectName(QStringLiteral("sondeMirrors"));
    connect(this, &QObject::destroyed, m_root, &QObject::deleteLater);
}

Mirror *Mirrors::mirror(const QString &spec, const QJsonObject &structure)
{
    auto found = m_entries.find(spec);
    if (found == m_entries.end())
        found = m_entries.insert(spec, Entry());
    Entry &e = *found;
    if (!e.mirror) {
        e.mirror = new Mirror(spec, m_client, m_root);
        e.timer = new QTimer(e.mirror);
        connect(e.timer, &QTimer::timeout, this, [this, spec] { read(spec); });
    }
    e.mirror->update(structure);
    return e.mirror;
}

void Mirrors::use(Mirror *mirror, QObject *window, int intervalMs)
{
    const QString spec = mirror->spec();
    const auto it = m_entries.find(spec);
    if (it == m_entries.end())
        return;
    if (!it->users.contains(window)) {
        connect(window, &QObject::destroyed, this, [this, spec, window] {
            const auto found = m_entries.find(spec);
            if (found == m_entries.end())
                return;
            found->users.remove(window);
            reschedule(spec);
        });
    }
    it->users.insert(window, std::max(1, intervalMs));
    reschedule(spec);
}

void Mirrors::dropUnused()
{
    const QStringList specs = m_entries.keys();
    for (const QString &spec : specs)
        reschedule(spec);
}

QList<Mirror *> Mirrors::all() const
{
    QList<Mirror *> out;
    for (const Entry &e : m_entries) {
        if (e.mirror)
            out << e.mirror;
    }
    return out;
}

void Mirrors::read(const QString &spec)
{
    const auto it = m_entries.find(spec);
    if (it == m_entries.end() || it->reading)
        return;
    it->reading = true;
    m_client->callTool(QStringLiteral("object_inspect"), { { QStringLiteral("object"), spec } },
                       [this, spec](const QJsonObject &response) {
                           const auto found = m_entries.find(spec);
                           if (found == m_entries.end())
                               return;
                           found->reading = false;
                           const QJsonObject structure =
                                   response.value(QStringLiteral("result"))
                                           .toObject()
                                           .value(QStringLiteral("structuredContent"))
                                           .toObject();
                           if (found->mirror && !failed(response) && !structure.isEmpty())
                               found->mirror->update(structure);
                       },
                       { { QStringLiteral("sonde/structured"), true } });
}

void Mirrors::reschedule(const QString &spec)
{
    const auto it = m_entries.find(spec);
    if (it == m_entries.end())
        return;
    if (it->users.isEmpty()) {
        // No window shows it any more.
        if (it->mirror)
            it->mirror->deleteLater();
        m_entries.erase(it);
        return;
    }
    const int fastest = *std::min_element(it->users.cbegin(), it->users.cend());
    if (it->timer->interval() != fastest || !it->timer->isActive())
        it->timer->start(fastest);
}

} // namespace Sonde::Viewer
