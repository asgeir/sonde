#pragma once

/// @file standin_p.h
/// @brief Private: the QObject behind each stand-in, and the registry that keeps one per
///        thing (design 0052).

#include <sonde/standin.h>

#include <QtCore/QPointer>

namespace Sonde::Detail {

/// @brief A stand-in: the facts of the thing it stands for, its properties as dynamic
///        properties, refreshed on each walk, and writes passed on to the thing.
class StandIn : public QObject
{
    Q_OBJECT

public:
    /// @brief The stand-in for @p key below @p owner.
    StandIn(QObject *owner, quintptr key);

    /// @brief Takes @p facts, and reads the properties again.
    void refresh(const StandInFacts &facts);
    /// @brief Reads the properties again, with the facts it has.
    void reread() { readProperties(); }

    /// @brief What it shows.
    const StandInFacts &facts() const { return m_facts; }
    /// @brief The object it stands below.
    QObject *owner() const { return m_owner; }
    /// @brief What identifies it below its owner.
    quintptr key() const { return m_key; }

    /// @brief Passes a write of a property (object_set) on to the thing.
    bool event(QEvent *event) override;

private:
    /// @brief Sets the dynamic properties from the facts, without passing them on.
    void readProperties();

    QPointer<QObject> m_owner; ///< The object it stands below.
    quintptr m_key = 0; ///< What identifies it below m_owner.
    StandInFacts m_facts; ///< What it shows.
    bool m_reading = false; ///< While readProperties() sets them.
};

/// @brief A number that changes whenever the application's code may have run since it was
///        last read: on every event the application receives, and when a tool calls into it
///        (applicationMayHaveRun()). What was learnt about the application's objects without
///        a QObject to watch, such as which Graphics View items exist, is kept only while it
///        stays the same (design 0052).
SONDE_CORE_EXPORT quint64 applicationTick();

/// @brief A tool is about to call the application's code (a property setter, a method, a
///        script): applicationTick() changes.
SONDE_CORE_EXPORT void applicationMayHaveRun();

/// @brief The stand-in @p object is, or nullptr.
const StandIn *asStandIn(const QObject *object);

/// @brief Why the signal tools refuse stand-in @p object: what it stands for has no
///        signals, and a change shows in its values (design 0165).
QString hasNoSignals(const QObject *object);

/// @brief Deletes the stand-ins below @p owner that aren't in @p children: what the children
///        providers no longer give.
void forgetStandInsNotIn(const QObject *owner, const QObjectList &children);

/// @brief Deletes the stand-in for @p key below @p owner, if there is one.
void forgetStandIn(const QObject *owner, quintptr key);

} // namespace Sonde::Detail
