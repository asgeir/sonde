/// @file standin.cpp
/// @brief Stand-ins for things that aren't QObjects (design 0052).

#include "standin_p.h"
#include "eventfilters_p.h"

#include <sonde/objecttree.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDynamicPropertyChangeEvent>
#include <QtCore/QHash>
#include <QtCore/QSet>

#include <atomic>

namespace Sonde {

namespace Detail {

namespace {

/// @brief The stand-ins, by owner, then by key.
QHash<const QObject *, QHash<quintptr, StandIn *>> &registry()
{
    static QHash<const QObject *, QHash<quintptr, StandIn *>> stands;
    return stands;
}

/// @brief The owners whose destroyed() is connected to forget their stand-ins.
QSet<const QObject *> &watchedOwners()
{
    static QSet<const QObject *> owners;
    return owners;
}

/// @brief The count behind applicationTick().
std::atomic<quint64> &ticks()
{
    static std::atomic<quint64> count{ 0 };
    return count;
}

/// @brief Counts the application's events, the moments its code may run.
class EventCounter : public QObject
{
public:
    /// @brief Counts @p event, and lets it through. Events to stand-ins are Sonde's own (their
    ///        properties being refreshed), and run none of the application's code.
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        Q_UNUSED(event);
        if (!qobject_cast<StandIn *>(watched))
            ++ticks();
        return false;
    }
};

} // namespace

quint64 applicationTick()
{
    // Installed on first use: before, nothing has been learnt that could go stale.
    static const EventCounter *counter = [] {
        auto *c = new EventCounter;
        if (QCoreApplication *app = QCoreApplication::instance()) {
            c->moveToThread(app->thread());
            c->setParent(app);
            Detail::installSondesEventFilter(app, c);
        }
        return c;
    }();
    Q_UNUSED(counter);
    return ticks();
}

void applicationMayHaveRun()
{
    ++ticks();
}

StandIn::StandIn(QObject *owner, quintptr key) : m_owner(owner), m_key(key) { }

void StandIn::refresh(const StandInFacts &facts)
{
    m_facts = facts;
    setObjectName(facts.objectName);
    readProperties();
}

void StandIn::readProperties()
{
    if (!m_facts.properties)
        return;
    m_reading = true;
    const QVariantMap values = m_facts.properties();
    for (auto it = values.cbegin(); it != values.cend(); ++it)
        setProperty(it.key().toUtf8().constData(), it.value());
    m_reading = false;
}

bool StandIn::event(QEvent *event)
{
    if (event->type() == QEvent::DynamicPropertyChange && !m_reading) {
        // object_set wrote it: pass it on, then show what the thing has now.
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): type() was checked
        const QByteArray name = static_cast<QDynamicPropertyChangeEvent *>(event)->propertyName();
        applicationMayHaveRun();
        if (m_facts.setProperty)
            m_facts.setProperty(QString::fromUtf8(name), property(name.constData()));
        readProperties();
        return true;
    }
    return QObject::event(event);
}

const StandIn *asStandIn(const QObject *object)
{
    return qobject_cast<const StandIn *>(object);
}

QString hasNoSignals(const QObject *object)
{
    return QStringLiteral("%1 stands for something that isn't a QObject, which has no signals: "
                          "wait for one of its values with state_wait")
            .arg(ObjectTree::describeBrief(object));
}

void forgetStandInsNotIn(const QObject *owner, const QObjectList &children)
{
    const auto it = registry().find(owner);
    if (it == registry().end())
        return;
    // A set, not children.contains(): a view of n items has n stand-ins, and searching the
    // list for each made every walk of a large scene quadratic.
    const QSet<const QObject *> current(children.cbegin(), children.cend());
    for (auto s = it->begin(); s != it->end();) {
        if (current.contains(s.value())) {
            ++s;
            continue;
        }
        s.value()->deleteLater();
        s = it->erase(s);
    }
    if (it->isEmpty())
        registry().erase(it);
}

void forgetStandIn(const QObject *owner, quintptr key)
{
    const auto it = registry().find(owner);
    if (it == registry().end())
        return;
    if (StandIn *s = it->take(key))
        s->deleteLater();
    if (it->isEmpty())
        registry().erase(it);
}

} // namespace Detail

namespace ObjectTree {

QObject *standIn(QObject *parent, quintptr key, const StandInFacts &facts)
{
    auto found = Detail::registry().find(parent);
    if (found == Detail::registry().end())
        found = Detail::registry().insert(parent, { });
    auto &below = *found;
    Detail::StandIn *stand = below.value(key);
    if (!stand) {
        stand = new Detail::StandIn(parent, key);
        below.insert(key, stand);
        // Its stand-ins go with it. Connected once per owner: its entry goes when its
        // stand-ins do, and comes back with the next (design 0092).
        if (!Detail::watchedOwners().contains(parent)) {
            Detail::watchedOwners().insert(parent);
            QObject::connect(parent, &QObject::destroyed, [parent] {
                Detail::watchedOwners().remove(parent);
                const auto gone = Detail::registry().take(parent);
                for (Detail::StandIn *s : gone)
                    s->deleteLater();
            });
        }
    }
    stand->refresh(facts);
    return stand;
}

bool isStandIn(const QObject *object)
{
    return Detail::asStandIn(object) != nullptr;
}

std::optional<quintptr> standInKey(const QObject *object)
{
    if (const auto *s = Detail::asStandIn(object))
        return s->key();
    return std::nullopt;
}

std::optional<QRectF> standInRect(const QObject *object)
{
    const auto *s = Detail::asStandIn(object);
    if (!s || !s->facts().rect)
        return std::nullopt;
    return s->facts().rect();
}

QStringList standInClasses(const QObject *object)
{
    const auto *s = Detail::asStandIn(object);
    if (!s)
        return { };
    return QStringList{ s->facts().className } + s->facts().bases;
}

QObject *standInParent(const QObject *object)
{
    const auto *s = Detail::asStandIn(object);
    return s ? s->owner() : nullptr;
}

} // namespace ObjectTree

} // namespace Sonde
