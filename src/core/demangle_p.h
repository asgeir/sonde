#pragma once

/// @file demangle_p.h
/// @brief Private, header-only and QtCore only: C++ names as they are written in the source.

#include <QtCore/QString>

#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)

#  include <cstdlib>
#  include <cxxabi.h>

namespace Sonde::Detail {

/// @brief @p name demangled, or as it is if it isn't a mangled C++ name.
inline QString demangled(const char *name)
{
    int status = 0;
    char *plain = abi::__cxa_demangle(name, nullptr, nullptr, &status);
    const QString result = QString::fromUtf8(status == 0 && plain ? plain : name);
    std::free(plain); // NOLINT(cppcoreguidelines-no-malloc): __cxa_demangle's buffer
    return result;
}

} // namespace Sonde::Detail

#endif
