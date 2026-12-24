#pragma once

/// @file librarymodule_p.h
/// @brief Private, header-only and QtCore only: whether a module is Qt's or the system's, by its
///        name and where it is installed. For stack samples, and for a crash's frames.

#include <QtCore/QDir>
#include <QtCore/QLatin1StringView>
#include <QtCore/QRegularExpression>
#include <QtCore/QString>

#include <algorithm>
#include <array>

namespace Sonde::Detail {

/// @brief Whether @p path (lower case, with '/') is a library that Homebrew or MacPorts has
///        installed, as Linux's package managers do in /usr/lib. A program there isn't one.
inline bool isPackagedLibrary(const QString &path)
{
    static const std::array<QLatin1StringView, 4> prefixes{
        QLatin1StringView("/opt/homebrew/"),
        QLatin1StringView("/usr/local/cellar/"),
        QLatin1StringView("/usr/local/opt/"),
        QLatin1StringView("/opt/local/"),
    };
    return path.contains(QLatin1StringView("/lib/"))
            && std::any_of(prefixes.cbegin(), prefixes.cend(),
                           [&path](QLatin1StringView p) { return path.startsWith(p); });
}

/// @brief Whether the module with the file name @p fileName is by it Qt's, Sonde's or a runtime
///        of the compiler's, wherever it is installed.
inline bool isKnownLibrary(const QString &fileName)
{
    const QString name = fileName.toLower();
    // Qt: libQt6Core.so.6, Qt6Core.dll, QtCore (in QtCore.framework).
    static const QRegularExpression qt(QStringLiteral("^(lib)?qt\\d*[a-z]"));
    if (qt.match(name).hasMatch())
        return true;
    // Sonde's own libraries (design 0085): libSondeCore.so.1, SondeCore.dll and so on, and
    // libsonde-inject.so.
    static const QRegularExpression sonde(
            QStringLiteral("^(lib)?sonde(core|gui|widgets|quick|embedded|-inject)([._-]|$)"));
    if (sonde.match(name).hasMatch())
        return true;
    // The C and C++ runtimes, wherever they are installed.
    static const QRegularExpression runtime(QStringLiteral(
            "^(libc\\+\\+|libc\\+\\+abi|libstdc\\+\\+|libgcc_s|libc|libm|libpthread|ld-linux|"
            "msvcp\\d+|vcruntime\\d+|ucrtbase|libunwind|lib(a|hwa|l|t|ub)san)[._-]"));
    return runtime.match(name).hasMatch();
}

/// @brief Whether the module at @p file is where the system's libraries are installed.
inline bool isInSystemFolder(const QString &file)
{
    const QString path = QDir::fromNativeSeparators(file).toLower();
    static const std::array<QLatin1StringView, 6> systemDirs{
        QLatin1StringView("/usr/lib/"),   QLatin1StringView("/lib/"),
        QLatin1StringView("/lib64/"),     QLatin1StringView("/system/"),
        QLatin1StringView("c:/windows/"), QLatin1StringView("/usr/lib64/"),
    };
    return isPackagedLibrary(path)
            || std::any_of(systemDirs.cbegin(), systemDirs.cend(),
                           [&path](QLatin1StringView dir) { return path.startsWith(dir); });
}

} // namespace Sonde::Detail
