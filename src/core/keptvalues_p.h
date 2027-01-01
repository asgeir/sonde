#pragma once

/// @file keptvalues_p.h
/// @brief Private: object_invoke's cut return values, kept for a while as objects of
///        Sonde's own that object_inspect reads a part at a time (design 0195).

#include <sonde/sonde_core_export.h>

#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtCore/QThread>
#include <QtCore/QVariant>

namespace Sonde::Detail {

/// @brief How many cut values a server keeps, whichever session asked: one more pushes out
///        the oldest (design 0195). Not per session: each `sonde` command is a session of
///        its own, which ends before the next command could read on.
inline constexpr int kKeptValuesPerServer = 32;

/// @brief Where a cut value is kept: its server, and the thread the tools run on, where
///        object_inspect reads it.
struct Keeping
{
    const void *server = nullptr; ///< The server called.
    QThread *home = nullptr; ///< The tools' thread; nullptr keeps nothing.
    QString method; ///< The method called, which names what is kept.
};

/// @brief Keeps @p value, which @p keeping's method returned, for its server, as a
///        stand-in of class SondeValue named after the method, whose one value is "value".
///        Plain data only, as ObjectTree::variantToJson() makes it: no pointer that could
///        outlive what it points at.
///        Callable from any thread: the object is moved to @p keeping's home. @return its
///        id, or empty if @p keeping has no home.
SONDE_CORE_EXPORT QString keepValue(const Keeping &keeping, const QVariant &value);

/// @brief The kept value at @p address, or nullptr. On the tools' thread, where a kept
///        value is deleted, so the object returned is alive there.
QObject *keptValueAt(quintptr address);

/// @brief Why @p id, once a kept value's, no longer reads, or empty if it wasn't one.
QString noLongerKept(const QString &id);

/// @brief Lets go of the values @p server kept: when it goes.
SONDE_CORE_EXPORT void forgetKeptValues(const void *server);

} // namespace Sonde::Detail
