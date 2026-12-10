/// @file mirrors.cpp
/// @brief Mirrors of the application's objects (design 0071).

#include "mirrors.h"

#include "daemonclient.h"

#include <sonde/objecttree.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QJsonArray>
#include <QtCore/QMetaMethod>

#include <QtCore/QPointer>

#include <algorithm>
#include <memory>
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

/// @brief Whether @p structure, object_inspect's answer for @p mirror's id, is still the
///        object @p mirror shows: the same class and name.
bool sameObject(const Mirror &mirror, const QJsonObject &structure)
{
    return structure.value(QStringLiteral("class")).toString() == mirror.className()
            && structure.value(QStringLiteral("name")).toString() == mirror.objectName();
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

Mirror::Mirror(QString spec, QString origin, DaemonClient *client, QObject *parent)
    : QQmlPropertyMap(this, parent),
      m_spec(std::move(spec)),
      m_origin(std::move(origin)),
      m_client(client)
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
                               { QStringLiteral("writable"),
                                 p.writable && p.shown && m_readOnly.isEmpty() },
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

QObject *Mirror::sondeModel(const QStringList &roles)
{
    const QStringList wanted = roles.isEmpty() ? QStringList{ QStringLiteral("display") } : roles;
    for (RemoteModel *m : std::as_const(m_models)) {
        if (m->roles() == wanted)
            return m;
    }
    auto *model = new RemoteModel(wanted, this);
    model->setObjectName(objectName());
    m_models << model;
    Q_EMIT modelMade();
    return model;
}

QVariant Mirror::updateValue(const QString &key, const QVariant &input)
{
    QVariant before = value(key);
    if (!m_client)
        return before;
    if (!m_readOnly.isEmpty()) {
        // Refused here, as the application would refuse object_set (design 0081).
        m_failedWrites << key + QStringLiteral(": ") + m_readOnly;
        Q_EMIT writeFailed(key, m_readOnly);
        return before;
    }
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

Mirror *Mirrors::mirror(const QString &spec, const QString &origin, const QJsonObject &structure)
{
    int key = -1;
    for (auto it = m_entries.cbegin(); it != m_entries.cend(); ++it) {
        if (it->mirror && it->mirror->spec() == spec)
            key = it.key();
    }
    auto e = m_entries.find(key);
    if (e == m_entries.end()) {
        key = ++m_nextKey;
        e = m_entries.insert(key, Entry());
        e->mirror = new Mirror(spec, origin, m_client, m_root);
        e->mirror->setReadOnly(m_readOnly);
        e->timer = new QTimer(e->mirror);
        connect(e->timer, &QTimer::timeout, this, [this, key] { read(key); });
        // A window asked for the model: read it now, not at the next tick.
        connect(e->mirror, &Mirror::modelMade, this, [this, key] { readModels(key); });
    }
    ++e->holds;
    e->mirror->update(structure);
    return e->mirror;
}

int Mirrors::keyOf(const Mirror *mirror) const
{
    for (auto it = m_entries.cbegin(); it != m_entries.cend(); ++it) {
        if (it->mirror == mirror)
            return it.key();
    }
    return -1;
}

void Mirrors::use(Mirror *mirror, QObject *window, int intervalMs)
{
    const int key = keyOf(mirror);
    const auto it = m_entries.find(key);
    if (it == m_entries.end())
        return;
    if (!it->users.contains(window)) {
        connect(window, &QObject::destroyed, this, [this, key, window] {
            const auto found = m_entries.find(key);
            if (found == m_entries.end())
                return;
            found->users.remove(window);
            reschedule(key);
        });
    }
    it->users.insert(window, std::max(1, intervalMs));
    reschedule(key);
}

void Mirrors::release(Mirror *mirror)
{
    const int key = keyOf(mirror);
    const auto it = m_entries.find(key);
    if (it == m_entries.end())
        return;
    it->holds = std::max(0, it->holds - 1);
    reschedule(key);
}

void Mirrors::findAgain()
{
    const QList<int> keys = m_entries.keys();
    for (const int key : keys) {
        const auto e = m_entries.find(key);
        if (e == m_entries.end() || !e->mirror)
            continue;
        e->finding = true;
        m_client->callTool(
                QStringLiteral("object_inspect"),
                { { QStringLiteral("object"), e->mirror->origin() } },
                [this, key](const QJsonObject &response) {
                    const auto found = m_entries.find(key);
                    if (found == m_entries.end())
                        return;
                    found->finding = false;
                    if (!found->mirror || response.contains(QStringLiteral("error")))
                        return; // gone again: the next findAgain() tries
                    const QJsonObject structure =
                            response.value(QStringLiteral("result"))
                                    .toObject()
                                    .value(QStringLiteral("structuredContent"))
                                    .toObject();
                    if (failed(response) || structure.isEmpty()) {
                        reportLost(key,
                                   QStringLiteral("not found again after the application "
                                                  "restarted: %1")
                                           .arg(answerText(response)));
                        return;
                    }
                    found->mirror->setSpec(structure.value(QStringLiteral("spec")).toString());
                    found->mirror->update(structure);
                    found->lost = false;
                },
                { { QStringLiteral("sonde/structured"), true } });
    }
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

void Mirrors::readModels(int key)
{
    const auto it = m_entries.find(key);
    if (it == m_entries.end() || it->readingModels || it->finding || it->lost || !it->mirror
        || it->mirror->models().isEmpty() || !m_client->isReady())
        return;
    it->readingModels = true;
    const QList<RemoteModel *> models = it->mirror->models();
    const auto waiting = std::make_shared<qsizetype>(models.size());
    for (RemoteModel *model : models) {
        m_client->callTool(
                QStringLiteral("model_read"), model->request(it->mirror->spec()),
                [this, key, model = QPointer<RemoteModel>(model),
                 waiting](const QJsonObject &response) {
                    const auto found = m_entries.find(key);
                    if (found == m_entries.end())
                        return;
                    if (--*waiting == 0)
                        found->readingModels = false;
                    if (!model || !found->mirror || response.contains(QStringLiteral("error")))
                        return; // the connection, not the model: see findAgain()
                    if (failed(response)) {
                        const QString why = answerText(response);
                        if (lost && std::exchange(found->modelError, why) != why) {
                            lost(QStringLiteral("The model of %1 (%2) can't be read: %3")
                                         .arg(found->mirror->origin(), found->mirror->spec(), why));
                        }
                        return;
                    }
                    found->modelError.clear();
                    model->update(response.value(QStringLiteral("result"))
                                          .toObject()
                                          .value(QStringLiteral("structuredContent"))
                                          .toObject());
                });
    }
}

void Mirrors::read(int key)
{
    readModels(key);
    const auto it = m_entries.find(key);
    // Not while the application is away: findAgain() comes first when it is back.
    if (it == m_entries.end() || it->reading || it->finding || !it->mirror || !m_client->isReady())
        return;
    it->reading = true;
    // A lost object is looked for by the spec that first found it: it may be back.
    const QString object = it->lost ? it->mirror->origin() : it->mirror->spec();
    m_client->callTool(
            QStringLiteral("object_inspect"), { { QStringLiteral("object"), object } },
            [this, key](const QJsonObject &response) {
                const auto found = m_entries.find(key);
                if (found == m_entries.end())
                    return;
                found->reading = false;
                if (!found->mirror)
                    return;
                if (response.contains(QStringLiteral("error")))
                    return; // the connection, not the object: see findAgain()
                const QJsonObject structure = response.value(QStringLiteral("result"))
                                                      .toObject()
                                                      .value(QStringLiteral("structuredContent"))
                                                      .toObject();
                if (failed(response) || structure.isEmpty()) {
                    reportLost(key, answerText(response));
                    return;
                }
                // An object's id is its address: another object made where this one was
                // answers to it. A lost object looked for by name may be a new one.
                if (!found->lost && !sameObject(*found->mirror, structure)) {
                    reportLost(key,
                               QStringLiteral("it is gone, and %1 \"%2\" is at its address now")
                                       .arg(structure.value(QStringLiteral("class")).toString(),
                                            structure.value(QStringLiteral("name")).toString()));
                    return;
                }
                found->lost = false;
                found->mirror->setSpec(structure.value(QStringLiteral("spec")).toString());
                found->mirror->update(structure);
            },
            { { QStringLiteral("sonde/structured"), true } });
}

void Mirrors::reportLost(int key, const QString &why)
{
    const auto it = m_entries.find(key);
    if (it == m_entries.end() || !it->mirror || std::exchange(it->lost, true))
        return;
    if (lost) {
        lost(QStringLiteral("%1 (%2) can't be read; the window shows its last values: %3")
                     .arg(it->mirror->origin(), it->mirror->spec(), why));
    }
}

void Mirrors::reschedule(int key)
{
    const auto it = m_entries.find(key);
    if (it == m_entries.end())
        return;
    if (it->users.isEmpty()) {
        if (it->holds > 0) {
            it->timer->stop(); // a ui_open still holds it
            return;
        }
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

void Mirrors::setReadOnly(const QString &why)
{
    m_readOnly = why;
    for (const Entry &e : std::as_const(m_entries)) {
        if (e.mirror)
            e.mirror->setReadOnly(why);
    }
}

} // namespace Sonde::Viewer
