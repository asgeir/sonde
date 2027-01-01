#pragma once

/// @file eventfilters_p.h
/// @brief Private: the event filters installed on an object, read from QtCore's private
///        QObjectPrivate::ExtraData through a copied layout (design 0194).

#include <sonde/sonde_core_export.h>

#include <QtCore/QList>
#include <QtCore/QObject>
#include <QtCore/QString>

#include <cstddef>
#include <functional>

namespace Sonde::Detail {

/// @brief Where QObjectPrivate keeps its extra data pointer: first after QObjectData.
inline constexpr std::size_t kExtraDataOffset = sizeof(QObjectData);

/// @brief Where ExtraData keeps its event filters: after propertyNames, propertyValues
///        and runningTimers, three QLists, each as large as any other.
inline constexpr std::size_t kEventFiltersOffset = 3 * sizeof(QList<int>);

/// @brief Why this Qt's event filters can't be read, or empty if they can: checked once,
///        with filters of Sonde's own on an object of its own (design 0194, D4).
SONDE_CORE_EXPORT QString eventFiltersProblem();

/// @brief The event filters on @p object, in the order they run (the last installed
///        first), without those that were deleted. On @p object's thread, and only once
///        eventFiltersProblem() is empty.
SONDE_CORE_EXPORT QList<QObject *> eventFiltersOf(const QObject *object);

/// @brief Installs @p filter on @p target as one of Sonde's own, which the lists leave out
///        and count (design 0194, D3). Sonde installs every filter of its own with this.
SONDE_CORE_EXPORT void installSondesEventFilter(QObject *target, QObject *filter);

/// @brief Whether @p filter was installed with installSondesEventFilter().
SONDE_CORE_EXPORT bool isSondesEventFilter(const QObject *filter);

/// @brief @p object's event filters, as object_inspect's line says them: "event filters
///        (run first to last): ...", each as @p describe says it, or empty if it has none
///        (design 0194). On @p object's thread.
SONDE_CORE_EXPORT QString eventFiltersLine(const QObject *object,
                                           const std::function<QString(const QObject *)> &describe);

/// @brief Makes eventFiltersProblem() say @p problem, or check again if it is empty: for
///        tests of what Sonde says when the layout isn't as it expects.
SONDE_CORE_EXPORT void forceEventFiltersProblemForTest(const QString &problem);

} // namespace Sonde::Detail
