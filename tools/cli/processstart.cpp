/// @file processstart.cpp
/// @brief Starting the application in a process group of its own (design 0030).

#include "processes.h"

#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>

#  include <algorithm>
#  include <cstddef>
#  include <memory>
#  include <vector>
#endif

namespace Sonde::Cli {

#ifdef Q_OS_WIN

namespace {

/// @brief sonde's standard input, output and error.
std::array<HANDLE, 3> stdHandles()
{
    return { GetStdHandle(STD_INPUT_HANDLE), GetStdHandle(STD_OUTPUT_HANDLE),
             GetStdHandle(STD_ERROR_HANDLE) };
}

/// @brief What a child inherits, limited to its standard handles: the attribute list that
///        CreateProcess reads, kept alive from the modifier that fills it until QProcess has
///        called CreateProcess, which it does as soon as the modifier returns.
class InheritedHandles
{
public:
    InheritedHandles() = default;
    ~InheritedHandles() { clear(); }
    Q_DISABLE_COPY_MOVE(InheritedHandles)

    /// @brief Makes @p args start the child with only its standard input, output and error
    ///        inherited, those of them that are inheritable; leaves @p args as it is if
    ///        Windows refuses the list.
    void limit(QProcess::CreateProcessArguments *args)
    {
        clear();
        const STARTUPINFOW &startup = *args->startupInfo;
        for (HANDLE h : { startup.hStdInput, startup.hStdOutput, startup.hStdError }) {
            DWORD flags = 0;
            if (h != nullptr && h != INVALID_HANDLE_VALUE && GetHandleInformation(h, &flags)
                && (flags & HANDLE_FLAG_INHERIT) != 0
                && std::find(m_handles.begin(), m_handles.end(), h) == m_handles.end()) {
                m_handles.push_back(h); // stdout and stderr are one handle when merged
            }
        }
        if (m_handles.empty())
            return;
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        m_storage = std::make_unique<std::byte[]>(size);
        auto *const list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(m_storage.get());
        if (!InitializeProcThreadAttributeList(list, 1, 0, &size)) {
            m_storage.reset();
            return;
        }
        m_list = list;
        if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, m_handles.data(),
                                       m_handles.size() * sizeof(HANDLE), nullptr, nullptr)) {
            return;
        }
        m_info = { };
        m_info.StartupInfo = startup;
        m_info.StartupInfo.cb = sizeof(STARTUPINFOEXW);
        m_info.lpAttributeList = list;
        args->startupInfo = &m_info.StartupInfo;
        args->flags |= EXTENDED_STARTUPINFO_PRESENT;
    }

private:
    /// @brief Frees the attribute list of an earlier start.
    void clear()
    {
        if (m_list != nullptr)
            DeleteProcThreadAttributeList(m_list);
        m_list = nullptr;
        m_storage.reset();
        m_handles.clear();
    }

    std::vector<HANDLE> m_handles; ///< The handles the child inherits.
    std::unique_ptr<std::byte[]> m_storage; ///< The attribute list's memory.
    LPPROC_THREAD_ATTRIBUTE_LIST m_list = nullptr; ///< The attribute list, once initialised.
    STARTUPINFOEXW m_info{ }; ///< What CreateProcess gets in place of Qt's STARTUPINFOW.
};

} // namespace

void startInOwnGroup(QProcess &process)
{
    // Ctrl+C in sonde's console doesn't reach it, as a new session on POSIX. It inherits
    // only its standard handles: QProcess lets a child inherit every inheritable handle, and
    // when one process's output goes to another's input (the application's to the relay's,
    // design 0128) both ends of that pipe are inheritable, so the relay, started first,
    // would hold the end the application writes to, and never see the end of its input.
    auto handles = std::make_shared<InheritedHandles>();
    process.setCreateProcessArgumentsModifier([handles](QProcess::CreateProcessArguments *args) {
        args->flags |= CREATE_NEW_PROCESS_GROUP;
        handles->limit(args);
    });
}

StdHandlesNotInherited::StdHandlesNotInherited()
{
    const auto handles = stdHandles();
    for (size_t i = 0; i < handles.size(); ++i) {
        DWORD flags = 0;
        if (handles.at(i) != nullptr && handles.at(i) != INVALID_HANDLE_VALUE
            && GetHandleInformation(handles.at(i), &flags)) {
            m_flags.at(i) = flags;
            SetHandleInformation(handles.at(i), HANDLE_FLAG_INHERIT, 0);
        }
    }
}

StdHandlesNotInherited::~StdHandlesNotInherited()
{
    const auto handles = stdHandles();
    for (size_t i = 0; i < handles.size(); ++i) {
        if ((m_flags.at(i) & HANDLE_FLAG_INHERIT) != 0)
            SetHandleInformation(handles.at(i), HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    }
}

#else

void startInOwnGroup(QProcess &process)
{
    // A session of its own: it keeps running when sonde exits, isn't stopped by Ctrl+C in
    // sonde's terminal, and its process group is its pid, which stop() signals.
    process.setUnixProcessParameters(QProcess::UnixProcessFlag::CreateNewSession
                                     | QProcess::UnixProcessFlag::ResetSignalHandlers);
}

StdHandlesNotInherited::StdHandlesNotInherited() = default;

#endif

} // namespace Sonde::Cli
