#pragma once

/// @file elfsymbols_p.h
/// @brief Private: function names from an ELF file's own symbol table, for the functions a
///        module doesn't export (design 0150).

#include <sonde/sonde_core_export.h>

#include <QtCore/QByteArray>
#include <QtCore/QString>

#include <functional>

#if defined(Q_OS_LINUX)

namespace Sonde::Detail::ElfSymbols {

/// @brief The mangled name of the function that contains @p address, in the module loaded at
///        @p base from the file @p path (empty: the program's own), or an empty array.
/// @details Only a name that can't be wrong (design 0016): the file's build ID must be the
///          loaded module's, which @p loadedBuildId gives, and the address within the function's
///          recorded size. A file's table is read once, when first asked for, and kept: that
///          takes milliseconds, or tens of them for a large file.
///          Any thread may call it.
SONDE_CORE_EXPORT QByteArray nameAt(quintptr base, const QString &path, quintptr address,
                                    const std::function<QString()> &loadedBuildId);

/// @brief Whether the file @p path has names for its functions: it isn't stripped, and is the one
///        that was loaded, by the build ID that @p loadedBuildId gives.
/// @details Reads the file's table if nameAt() hasn't, and keeps it. A stripped file has none, so
///          only its headers are read. Any thread may call it.
SONDE_CORE_EXPORT bool hasNames(const QString &path, const std::function<QString()> &loadedBuildId);

} // namespace Sonde::Detail::ElfSymbols

#endif
