#pragma once

/// @file signalspy_p.h
/// @brief Private: Qt's signal-spy callbacks (design 0086), and QtCore's call into QML
///        (design 0095), found at runtime.

#include <sonde/sonde_core_export.h>

#include <QtCore/QEvent>
#include <QtCore/QObject>

#include <array>
#include <atomic>

QT_BEGIN_NAMESPACE
class QAbstractDeclarativeData;
QT_END_NAMESPACE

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

/// @brief The type of QtCore's QAbstractDeclarativeData::signalEmitted (qobject_p.h): the
///        function QMetaObject::activate() calls, before the signal-spy begin callback, for
///        a signal with a QML connection. QtQml sets it to the function that runs the
///        signal's handlers and updates the bindings that depend on it.
using DeclarativeSignalEmitted = void (*)(QAbstractDeclarativeData *data, QObject *sender,
                                          int signalIndex, void **argv);

/// @brief QAbstractDeclarativeData::signalEmitted, the variable: nullptr if this Qt doesn't
///        export it (a static build, a namespaced Qt, or a renamed symbol).
///
/// A plain function pointer, which QtCore reads and QtQml writes without synchronisation.
/// Looked up once by its exported name.
SONDE_CORE_EXPORT DeclarativeSignalEmitted *declarativeSignalEmitted();

/// @brief The layout of QtCore's private QAbstractMetaCallEvent and QMetaCallEvent
///        (qobject_p.h), as far as Sonde reads it: the same in Qt 6.8 to 6.12 (design
///        0103, spike 3), with more after it in some versions. Checked against
///        the private header where it is installed, and at run time before it is relied on.
///
/// Only a map of where the fields are: a QMetaCallEvent is never read through it, since a
/// cast to a class it isn't is undefined, and UBSan reports it. readMetaCall() copies the
/// fields out at the places this gives them.
struct MetaCallEventLayout : QEvent
{
    MetaCallEventLayout() : QEvent(QEvent::None) { }
    int signalId = 0; ///< The signal's index, as the signal-spy callbacks give it.
    const QObject *sender = nullptr; ///< The sender; nullptr for a call not made by a signal.
    void *latch = nullptr; ///< Non-null for a blocking-queued call (QSemaphore or QLatch).
    void *slotObj = nullptr; ///< The slot object, for a functor; nullptr for a method.
    void **args = nullptr; ///< The arguments.
    void *callFunction = nullptr; ///< The receiver's static metacall, for a method.
    int nargs = 0; ///< How many arguments.
    ushort methodOffset = 0; ///< The method's class's offset.
    ushort methodRelative = 0; ///< The method's index within its class.
};

/// @brief What Sonde reads of a queued call: MetaCallEventLayout's fields, as values.
struct MetaCallFields
{
    int signalId = 0; ///< The signal's index, as the signal-spy callbacks give it.
    const QObject *sender = nullptr; ///< The sender; nullptr for a call not made by a signal.
    void *latch = nullptr; ///< Non-null for a blocking-queued call.
    void *slotObj = nullptr; ///< The slot object, for a functor; nullptr for a method.
    void **args = nullptr; ///< The arguments.
    void *callFunction = nullptr; ///< The receiver's static metacall, for a method.
    ushort methodOffset = 0; ///< The method's class's offset.
    ushort methodRelative = 0; ///< The method's index within its class.
};

/// @brief Copies the fields Sonde reads out of @p event, a QMetaCallEvent (or, from Qt 6.11,
///        a QQueuedMetaCallEvent, which adds to it), byte by byte from where
///        MetaCallEventLayout puts them. Other QEvent::MetaCall events, such as QtDBus's,
///        aren't laid out so: check with metaCallVtables() first.
SONDE_CORE_EXPORT MetaCallFields readMetaCall(const QEvent *event);

/// @brief The address of @p event's virtual function table, as the event holds it: equal
///        for two events of the same class.
SONDE_CORE_EXPORT const void *vtableOf(const QEvent *event);

/// @brief The virtual function tables of QMetaCallEvent and QQueuedMetaCallEvent (Qt 6.11
///        on), as their events hold them, found by their exported names; nullptr for each one
///        not found. Looked up once.
SONDE_CORE_EXPORT std::array<const void *, 2> metaCallVtables();

/// @brief The start of QtPrivate::QSlotObjectBase: a reference count and the function that
///        calls the slot.
struct SlotObjectLayout
{
    int ref; ///< QAtomicInt.
    void (*impl)(); ///< The function, as it is in the module that made the connection.
};

/// @brief The start of a member-function pointer (design 0113). Itanium: the function's
///        address, or 1 plus a v-table offset, and the adjustment of `this` (on ARM, twice it,
///        plus 1 for a virtual function). MSVC: a code address, then adjustments only for
///        multiple or virtual inheritance, so only `ptr` is read there.
struct MemberFunctionWords
{
    quintptr ptr = 0; ///< The function's address, or what stands for a virtual one.
    quintptr adj = 0; ///< The adjustment, read only where it says whether it's virtual.
};

/// @brief A QtPrivate::QCallableObject of a member-function pointer: the header, then the
///        pointer, which QtPrivate::CompactStorage stores as a member, at its alignment. Only
///        a map of where the pointer is; the layout check (design 0113) confirms it.
struct MemberSlotLayout
{
    SlotObjectLayout header{ }; ///< QtPrivate::QSlotObjectBase.
    MemberFunctionWords function; ///< The member-function pointer.
};

/// @brief Copies the member-function pointer out of @p slotObject, a QCallableObject of a
///        member-function pointer, byte by byte from where MemberSlotLayout puts it.
SONDE_CORE_EXPORT MemberFunctionWords readMemberFunction(const void *slotObject);

/// @brief Whether @p words stand for a virtual function, by the ABI's bit; never on MSVC,
///        whose pointer to a virtual function is a thunk's address.
SONDE_CORE_EXPORT bool isVirtualMemberFunction(const MemberFunctionWords &words);

} // namespace Sonde::Detail
