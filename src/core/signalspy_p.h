#pragma once

/// @file signalspy_p.h
/// @brief Private: Qt's signal-spy callbacks, found at runtime (design 0086).

#include <sonde/sonde_core_export.h>

#include <QtCore/QObject>

#include <atomic>

namespace Sonde::Detail {

/// @brief The layout of QtCore's private QSignalSpyCallbackSet (qobject_p.h), which has
///        had these four members since Qt 4. A test built against Qt6::CorePrivate checks
///        the layout where the private headers are installed.
struct SignalSpyCallbacks
{
    /// @brief Called as an emission, or a slot, begins.
    using BeginCallback = void (*)(QObject *caller, int signalOrMethodIndex, void **argv);
    /// @brief Called as it ends.
    using EndCallback = void (*)(QObject *caller, int signalOrMethodIndex);
    BeginCallback signalBegin = nullptr; ///< Before the first slot of a signal.
    BeginCallback slotBegin = nullptr; ///< Before a slot (unused by Sonde).
    EndCallback signalEnd = nullptr; ///< After the last slot of a signal.
    EndCallback slotEnd = nullptr; ///< After a slot (unused by Sonde).
};

/// @brief qt_signal_spy_callback_set, the set Qt calls: nullptr if none is installed.
///
/// A QBasicAtomicPointer, which holds a std::atomic of the pointer. Qt keeps the pointer,
/// not a copy, so an installed set must stay where it is. Sonde installs and removes its
/// set with a compare-and-swap on it, so it never replaces another tool's set, nor removes
/// one. Looked up once by its exported name; nullptr if this Qt doesn't export it (a static
/// build, or a renamed symbol).
SONDE_CORE_EXPORT std::atomic<SignalSpyCallbacks *> *signalSpyCallbackSet();

} // namespace Sonde::Detail
