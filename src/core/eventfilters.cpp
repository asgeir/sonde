// The event filters installed on an object (design 0194): QtCore's private
// QObjectPrivate::ExtraData, read through a copied layout, as design 0125 reads connections.

#include "eventfilters_p.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QMutex>
#include <QtCore/QPointer>
#include <QtCore/QSet>

namespace Sonde::Detail {

namespace {

/// @brief Reaches QObject's protected d_ptr.
struct DataAccess : QObject
{
    /// @brief The member pointer to QObject::d_ptr.
    static auto data() { return &DataAccess::d_ptr; }
};

/// @brief The event filter list of @p object, or nullptr if it has no extra data yet.
const QList<QPointer<QObject>> *filterListOf(const QObject *object)
{
    const auto *d = reinterpret_cast<const char *>((object->*DataAccess::data()).data());
    // NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast,cppcoreguidelines-pro-bounds-pointer-arithmetic)
    const char *extra = *reinterpret_cast<const char *const *>(d + kExtraDataOffset);
    if (!extra)
        return nullptr;
    // A QList<QPointer<QObject>> is there, as Qt made it: no cast to a type it isn't.
    return reinterpret_cast<const QList<QPointer<QObject>> *>(extra + kEventFiltersOffset);
    // NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast,cppcoreguidelines-pro-bounds-pointer-arithmetic)
}

/// @brief Sonde's own filters, and what the check forces.
struct State
{
    QMutex mutex; ///< Guards the rest.
    QSet<const QObject *> sondes; ///< Filters installed with installSondesEventFilter().
    QString forced; ///< Reported instead of the check's own result when not empty.
};

/// @brief The one State.
State &state()
{
    static State s;
    return s;
}

/// @brief The check: installs filters of its own on an object of its own and reads them
///        back, the later first; and reads none from an object with no extra data.
QString check()
{
    const QObject plain;
    if (filterListOf(&plain))
        return QStringLiteral("a new object has extra data where Sonde expected none");
    QObject target;
    QObject first;
    QObject second;
    target.installEventFilter(&first);
    target.installEventFilter(&second);
    const QList<QPointer<QObject>> *list = filterListOf(&target);
    if (!list || list->size() != 2 || list->at(0) != &second || list->at(1) != &first)
        return QStringLiteral("this Qt's event filters aren't laid out as Sonde expects");
    return { };
}

} // namespace

QString eventFiltersProblem()
{
    {
        const QMutexLocker lock(&state().mutex);
        if (!state().forced.isEmpty())
            return state().forced;
    }
    static const QString problem = check();
    return problem;
}

QList<QObject *> eventFiltersOf(const QObject *object)
{
    QList<QObject *> filters;
    if (const QList<QPointer<QObject>> *list = filterListOf(object)) {
        for (const QPointer<QObject> &filter : *list) {
            if (filter)
                filters << filter.data();
        }
    }
    return filters;
}

void installSondesEventFilter(QObject *target, QObject *filter)
{
    {
        const QMutexLocker lock(&state().mutex);
        state().sondes.insert(filter);
    }
    // Only its address is kept, as a key, and it goes when the filter does.
    QObject::connect(filter, &QObject::destroyed, [filter] {
        const QMutexLocker lock(&state().mutex);
        state().sondes.remove(filter);
    });
    target->installEventFilter(filter);
}

bool isSondesEventFilter(const QObject *filter)
{
    const QMutexLocker lock(&state().mutex);
    return state().sondes.contains(filter);
}

QString eventFiltersLine(const QObject *object,
                         const std::function<QString(const QObject *)> &describe)
{
    if (const QString problem = eventFiltersProblem(); !problem.isEmpty()) {
        return QStringLiteral("event filters: unknown: Sonde can't read them in Qt %1 (%2)")
                .arg(QString::fromLatin1(qVersion()), problem);
    }
    QStringList names;
    int sondes = 0;
    for (const QObject *filter : eventFiltersOf(object)) {
        if (isSondesEventFilter(filter)) {
            ++sondes;
        } else {
            names << describe(filter);
        }
    }
    if (names.isEmpty() && sondes == 0)
        return { };
    if (names.isEmpty())
        return QStringLiteral("event filters: only Sonde's own (%1)").arg(sondes);
    QString line = QStringLiteral("event filters (run first to last): ")
            + names.join(QStringLiteral(", "));
    if (sondes > 0)
        line += QStringLiteral(", and %1 of Sonde's").arg(sondes);
    return line;
}

void forceEventFiltersProblemForTest(const QString &problem)
{
    const QMutexLocker lock(&state().mutex);
    state().forced = problem;
}

} // namespace Sonde::Detail
