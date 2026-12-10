/// @file signalspy.cpp
/// @brief Qt's signal-spy callbacks (design 0086), and QtCore's call into QML (design 0095),
///        found at runtime.

#include "signalspy_p.h"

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

} // namespace Sonde::Detail
