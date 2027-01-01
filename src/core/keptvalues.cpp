// object_invoke's cut return values, kept as objects of Sonde's own (design 0195).

#include "keptvalues_p.h"

#include "standin_p.h"

#include <sonde/objecttree.h>

#include <QtCore/QHash>
#include <QtCore/QList>
#include <QtCore/QMutex>

namespace Sonde::Detail {

namespace {

/// @brief One kept value.
struct Kept
{
    QObject *object = nullptr; ///< Its stand-in, on the tools' thread until deleted there.
    QString id; ///< Its id, for the note when it goes.
};

/// @brief The values each server keeps, and the ids of those let go.
struct Store
{
    QMutex mutex; ///< Guards the rest.
    QHash<quintptr, QList<Kept>> byServer; ///< Each server's, oldest first.
    QList<QString> goneIds; ///< The last ids let go, oldest first.
};

/// @brief How many ids let go are remembered, to say why they no longer read.
constexpr qsizetype kGoneIdsRemembered = 64;

/// @brief The one Store.
Store &store()
{
    static Store s;
    return s;
}

/// @brief Lets go of @p kept: its id is remembered, and its object is deleted on its
///        thread. With the store's mutex held.
void letGo(Store &s, const Kept &kept)
{
    s.goneIds.append(kept.id);
    if (s.goneIds.size() > kGoneIdsRemembered)
        s.goneIds.removeFirst();
    kept.object->deleteLater();
}

} // namespace

QString keepValue(const Keeping &keeping, const QVariant &value)
{
    if (!keeping.home)
        return { };
    StandInFacts facts;
    facts.className = QStringLiteral("SondeValue");
    facts.objectName = keeping.method;
    facts.properties = [value] { return QVariantMap{ { QStringLiteral("value"), value } }; };
    auto *object = new StandIn(nullptr, 0);
    object->refresh(facts);
    object->moveToThread(keeping.home); // pushed from this thread, which made it
    const Kept kept{ object, ObjectTree::idFor(object) };
    Store &s = store();
    const QMutexLocker lock(&s.mutex);
    const auto key = reinterpret_cast<quintptr>(keeping.server);
    auto it = s.byServer.find(key);
    if (it == s.byServer.end())
        it = s.byServer.insert(key, { });
    QList<Kept> &list = it.value();
    list.append(kept);
    while (list.size() > kKeptValuesPerServer)
        letGo(s, list.takeFirst());
    return kept.id;
}

QObject *keptValueAt(quintptr address)
{
    Store &s = store();
    const QMutexLocker lock(&s.mutex);
    for (const QList<Kept> &list : std::as_const(s.byServer)) {
        for (const Kept &kept : list) {
            if (reinterpret_cast<quintptr>(kept.object) == address)
                return kept.object;
        }
    }
    return nullptr;
}

QString noLongerKept(const QString &id)
{
    Store &s = store();
    const QMutexLocker lock(&s.mutex);
    if (!s.goneIds.contains(id))
        return { };
    return QStringLiteral("The value %1 is no longer kept: Sonde keeps the last %2 cut return "
                          "values. Call the method again.")
            .arg(id)
            .arg(kKeptValuesPerServer);
}

void forgetKeptValues(const void *server)
{
    Store &s = store();
    const QMutexLocker lock(&s.mutex);
    const QList<Kept> list = s.byServer.take(reinterpret_cast<quintptr>(server));
    for (const Kept &kept : list)
        letGo(s, kept);
}

} // namespace Sonde::Detail
