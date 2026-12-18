/// @file signalspy.cpp
/// @brief Qt's signal-spy callbacks (design 0086), and QtCore's call into QML (design 0095),
///        found at runtime.

#include "signalspy_p.h"

#include <cstddef>
#include <cstring>

#if defined(Q_OS_WIN)
#  include <qt_windows.h>
#else
#  include <dlfcn.h>
#endif

namespace Sonde::Detail {

namespace {

/// @brief Finds a variable of QtCore's by its exported name: @p msvc on Windows, @p other
///        elsewhere.
///
/// Its header is private (Qt6::CorePrivate), which Sonde doesn't use, and a link-time
/// reference would stop the application starting if a Qt renamed it (as design 0079 does
/// for a QtGui function).
void *lookUp([[maybe_unused]] const char *msvc, [[maybe_unused]] const char *other)
{
#if defined(Q_OS_WIN)
    // MSVC's names, for x64. If one is wrong, the lookup fails and Sonde does without it; the
    // layout test checks them in CI.
    HMODULE core = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                                    | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&QObject::staticMetaObject), &core)) {
        return nullptr;
    }
    return reinterpret_cast<void *>(GetProcAddress(core, msvc));
#else
    // dlsym() adds macOS's underscore.
    return dlsym(RTLD_DEFAULT, other);
#endif
}

} // namespace

std::atomic<SignalSpyCallbacks *> *signalSpyCallbackSet()
{
    // A global variable's name isn't mangled on Linux and macOS.
    static auto *const found = static_cast<std::atomic<SignalSpyCallbacks *> *>(lookUp(
            "?qt_signal_spy_callback_set@@3V?$QBasicAtomicPointer@UQSignalSpyCallbackSet@@@@A",
            "qt_signal_spy_callback_set"));
    return found;
}

DeclarativeSignalEmitted *declarativeSignalEmitted()
{
    static auto *const found = static_cast<DeclarativeSignalEmitted *>(
            lookUp("?signalEmitted@QAbstractDeclarativeData@@2P6AXPEAV1@PEAVQObject@@HPEAPEAX@ZEA",
                   "_ZN24QAbstractDeclarativeData13signalEmittedE"));
    return found;
}

namespace {

/// @brief The MetaCallEventLayout whose fields' addresses give their offsets.
const MetaCallEventLayout &layoutMap()
{
    static const MetaCallEventLayout map;
    return map;
}

/// @brief Copies the field @p member of MetaCallEventLayout out of @p event.
template <typename T>
T fieldOf(const QEvent *event, T MetaCallEventLayout::*member)
{
    const MetaCallEventLayout &map = layoutMap();
    // NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast,cppcoreguidelines-pro-bounds-pointer-arithmetic): QtCore's private layout, read as bytes
    const quintptr offset = reinterpret_cast<quintptr>(&(map.*member))
            - reinterpret_cast<quintptr>(static_cast<const QEvent *>(&map));
    T value{ };
    std::memcpy(static_cast<void *>(&value), reinterpret_cast<const char *>(event) + offset,
                sizeof(T));
    // NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast,cppcoreguidelines-pro-bounds-pointer-arithmetic)
    return value;
}

} // namespace

MetaCallFields readMetaCall(const QEvent *event)
{
    MetaCallFields fields;
    fields.signalId = fieldOf(event, &MetaCallEventLayout::signalId);
    fields.sender = fieldOf(event, &MetaCallEventLayout::sender);
    fields.latch = fieldOf(event, &MetaCallEventLayout::latch);
    fields.slotObj = fieldOf(event, &MetaCallEventLayout::slotObj);
    fields.args = fieldOf(event, &MetaCallEventLayout::args);
    fields.callFunction = fieldOf(event, &MetaCallEventLayout::callFunction);
    fields.methodOffset = fieldOf(event, &MetaCallEventLayout::methodOffset);
    fields.methodRelative = fieldOf(event, &MetaCallEventLayout::methodRelative);
    return fields;
}

const void *vtableOf(const QEvent *event)
{
    // A QEvent is polymorphic: with one base, its first word is the table's address.
    const void *vtable = nullptr;
    std::memcpy(static_cast<void *>(&vtable), static_cast<const void *>(event), sizeof(vtable));
    return vtable;
}

std::array<const void *, 2> metaCallVtables()
{
    static const std::array<const void *, 2> found = [] {
        const auto at = [](void *symbol) -> const void * {
            if (!symbol)
                return nullptr;
#if defined(Q_OS_WIN)
            return symbol; // MSVC's `vftable' symbol is where objects point
#else
            // The Itanium ABI's table starts with the offset to the top and the type
            // information; objects point past them.
            // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic): the ABI's layout
            return static_cast<const char *>(symbol) + 2 * sizeof(void *);
#endif
        };
        return std::array<const void *, 2>{
            at(lookUp("??_7QMetaCallEvent@@6B@", "_ZTV14QMetaCallEvent")),
            at(lookUp("??_7QQueuedMetaCallEvent@@6B@", "_ZTV20QQueuedMetaCallEvent")),
        };
    }();
    return found;
}

MemberFunctionWords readMemberFunction(const void *slotObject)
{
    MemberFunctionWords words;
    const auto *bytes = static_cast<const char *>(slotObject);
    // NOLINTBEGIN(cppcoreguidelines-pro-bounds-pointer-arithmetic): QtCore's layout, read as bytes
    std::memcpy(&words.ptr, bytes + offsetof(MemberSlotLayout, function), sizeof(words.ptr));
#if !defined(_MSC_VER) && defined(Q_PROCESSOR_ARM)
    std::memcpy(&words.adj, bytes + offsetof(MemberSlotLayout, function) + sizeof(words.ptr),
                sizeof(words.adj));
#endif
    // NOLINTEND(cppcoreguidelines-pro-bounds-pointer-arithmetic)
    return words;
}

bool isVirtualMemberFunction(const MemberFunctionWords &words)
{
#if defined(_MSC_VER)
    Q_UNUSED(words);
    return false;
#elif defined(Q_PROCESSOR_ARM)
    return (words.adj & 1U) != 0;
#else
    return (words.ptr & 1U) != 0;
#endif
}

} // namespace Sonde::Detail
