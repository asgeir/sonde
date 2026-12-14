// Sonde's copy of Qt's signal-spy callback set has Qt's layout (design 0086), the call
// into QML Sonde wraps is the one it declares (design 0095), and Sonde's copy of
// QMetaCallEvent's layout reads a real one back (design 0103). Built only
// where Qt's private headers are installed (Qt6::CorePrivate); CI builds it.

#include "signalspy_p.h"

#include <QtCore/private/qobject_p.h>

#include <array>
#include <cstddef>
#include <cstring>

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

// Design 0103: what Sonde reads from a queued call, read back from real ones. By behaviour,
// not by member names, which are private and differ between Qt versions.
// Sonde reads only the start. Qt 6.8 keeps an argument buffer after it, in the class itself;
// Qt 6.12 has moved it to QQueuedMetaCallEvent.
static_assert(sizeof(Sonde::Detail::MetaCallEventLayout) <= sizeof(QMetaCallEvent));

namespace {

/// @brief A static metacall function, only for its address.
void callFunction(QObject * /*object*/, QMetaObject::Call /*call*/, int /*id*/, void ** /*argv*/) {
}

} // namespace

TEST(SignalSpyLayout, AMethodsQueuedCallReadsBack)
{
    const QObject sender;
    std::array<void *, 1> args{ nullptr };
    const QMetaCallEvent event(3, 5, &callFunction, &sender, 7, args.data(), nullptr);
    const Sonde::Detail::MetaCallFields view = Sonde::Detail::readMetaCall(&event);
    EXPECT_EQ(view.sender, event.sender());
    EXPECT_EQ(view.signalId, event.signalId());
    EXPECT_EQ(view.methodOffset + view.methodRelative, event.id());
    EXPECT_EQ(view.methodOffset, 3);
    EXPECT_EQ(view.methodRelative, 5);
    EXPECT_EQ(view.callFunction, reinterpret_cast<void *>(&callFunction));
    EXPECT_EQ(static_cast<void *>(view.args), static_cast<void *>(args.data()));
    EXPECT_EQ(view.slotObj, nullptr);
    EXPECT_EQ(view.latch, nullptr);
}

TEST(SignalSpyLayout, AFunctorsQueuedCallReadsBack)
{
    const QObject sender;
    std::array<void *, 1> args{ nullptr };
    const auto lambda = [] { };
    auto *slot = new QtPrivate::QCallableObject<decltype(lambda), QtPrivate::List<>, void>(lambda);
    {
        const QMetaCallEvent event(slot, &sender, 9, args.data(), nullptr);
        const Sonde::Detail::MetaCallFields view = Sonde::Detail::readMetaCall(&event);
        EXPECT_EQ(view.sender, &sender);
        EXPECT_EQ(view.signalId, 9);
        EXPECT_EQ(view.slotObj, static_cast<void *>(slot));
        EXPECT_EQ(view.latch, nullptr);
        // The function that calls the slot comes after the reference count.
        const auto *base = static_cast<const Sonde::Detail::SlotObjectLayout *>(view.slotObj);
        EXPECT_NE(base->impl, nullptr);
    }
    slot->destroyIfLastRef();
}

// Design 0113: the member-function pointer a slot object stores, read back from real ones.
TEST(SignalSpyLayout, AMemberFunctionPointerReadsBack)
{
    const auto member = &QObject::deleteLater;
    auto *slot = new QtPrivate::QCallableObject<decltype(member), QtPrivate::List<>, void>(member);
    quintptr expected = 0;
    std::memcpy(&expected, &member, sizeof(expected));
    const Sonde::Detail::MemberFunctionWords words = Sonde::Detail::readMemberFunction(slot);
    EXPECT_EQ(words.ptr, expected);
    EXPECT_FALSE(Sonde::Detail::isVirtualMemberFunction(words));
    slot->destroyIfLastRef();
}

#if !defined(_MSC_VER)
// Itanium's pointer is two words; on ARM the second says whether the function is virtual.
static_assert(sizeof(void (QObject::*)()) == sizeof(Sonde::Detail::MemberFunctionWords));

TEST(SignalSpyLayout, AVirtualMemberFunctionIsToldApart)
{
    const auto member = &QObject::event;
    auto *slot = new QtPrivate::QCallableObject<decltype(member), QtPrivate::List<QEvent *>, bool>(
            member);
    EXPECT_TRUE(Sonde::Detail::isVirtualMemberFunction(Sonde::Detail::readMemberFunction(slot)));
    slot->destroyIfLastRef();
}
#endif
