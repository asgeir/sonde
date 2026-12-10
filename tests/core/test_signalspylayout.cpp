// Sonde's copy of Qt's signal-spy callback set has Qt's layout (design 0086), and the call
// into QML Sonde wraps is the one it declares (design 0095). Built only
// where Qt's private headers are installed (Qt6::CorePrivate); CI builds it.

#include "signalspy_p.h"

#include <QtCore/private/qobject_p.h>

#include <cstddef>

#include <gtest/gtest.h>

using Sonde::Detail::SignalSpyCallbacks;

static_assert(sizeof(SignalSpyCallbacks) == sizeof(QSignalSpyCallbackSet));
static_assert(alignof(SignalSpyCallbacks) == alignof(QSignalSpyCallbackSet));
static_assert(offsetof(SignalSpyCallbacks, signalBegin)
              == offsetof(QSignalSpyCallbackSet, signal_begin_callback));
static_assert(offsetof(SignalSpyCallbacks, slotBegin)
              == offsetof(QSignalSpyCallbackSet, slot_begin_callback));
static_assert(offsetof(SignalSpyCallbacks, signalEnd)
              == offsetof(QSignalSpyCallbackSet, signal_end_callback));
static_assert(offsetof(SignalSpyCallbacks, slotEnd)
              == offsetof(QSignalSpyCallbackSet, slot_end_callback));
static_assert(
        std::is_same_v<SignalSpyCallbacks::BeginCallback, QSignalSpyCallbackSet::BeginCallback>);
static_assert(std::is_same_v<SignalSpyCallbacks::EndCallback, QSignalSpyCallbackSet::EndCallback>);
// Sonde reads and swaps qt_signal_spy_callback_set as a std::atomic of the pointer.
static_assert(sizeof(qt_signal_spy_callback_set) == sizeof(std::atomic<SignalSpyCallbacks *>));
static_assert(std::is_same_v<Sonde::Detail::DeclarativeSignalEmitted,
                             decltype(QAbstractDeclarativeData::signalEmitted)>);

TEST(SignalSpyLayout, TheLookupFindsQtsVariable)
{
    // Looked up by name, it is the variable the private header declares.
    EXPECT_EQ(static_cast<void *>(Sonde::Detail::signalSpyCallbackSet()),
              static_cast<void *>(&qt_signal_spy_callback_set));
}

TEST(SignalSpyLayout, TheLookupFindsQtsCallIntoQml)
{
    EXPECT_EQ(static_cast<void *>(Sonde::Detail::declarativeSignalEmitted()),
              static_cast<void *>(&QAbstractDeclarativeData::signalEmitted));
}
