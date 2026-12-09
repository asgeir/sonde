/// @file signalspy.cpp
/// @brief Qt's signal-spy callbacks, found at runtime (design 0086).

#include "signalspy_p.h"

#if defined(Q_OS_WIN)
#  include <qt_windows.h>
#else
#  include <dlfcn.h>
#endif

namespace Sonde::Detail {

namespace {

/// @brief Finds Qt's variable by its exported name.
///
/// Its header is private (Qt6::CorePrivate), which Sonde doesn't use, and a link-time
/// reference would stop the application starting if a Qt renamed it (as design 0079 does
/// for a QtGui function).
std::atomic<SignalSpyCallbacks *> *lookUp()
{
#if defined(Q_OS_WIN)
    // MSVC's name, for x64. Unchecked on Windows so far: if it is wrong, the lookup fails and
    // traces use connections.
    HMODULE core = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                                    | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&QObject::staticMetaObject), &core)) {
        return nullptr;
    }
    return reinterpret_cast<std::atomic<SignalSpyCallbacks *> *>(GetProcAddress(
            core,
            "?qt_signal_spy_callback_set@@3V?$QBasicAtomicPointer@UQSignalSpyCallbackSet@@@@A"));
#else
    // On Linux and macOS a variable's name isn't mangled (dlsym() adds macOS's underscore).
    return static_cast<std::atomic<SignalSpyCallbacks *> *>(
            dlsym(RTLD_DEFAULT, "qt_signal_spy_callback_set"));
#endif
}

} // namespace

std::atomic<SignalSpyCallbacks *> *signalSpyCallbackSet()
{
    static std::atomic<SignalSpyCallbacks *> *const found = lookUp();
    return found;
}

} // namespace Sonde::Detail
