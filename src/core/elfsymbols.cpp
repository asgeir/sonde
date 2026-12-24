/// @file elfsymbols.cpp
/// @brief Private: Sonde::Detail::ElfSymbols (design 0150).

#include "elfsymbols_p.h"

#if defined(Q_OS_LINUX)

#  include "elftable_p.h"

#  include <QtCore/QFile>
#  include <QtCore/QHash>

#  include <memory>
#  include <mutex>
#  include <utility>

namespace Sonde::Detail::ElfSymbols {

namespace {

/// @brief The functions of @p path, if its build ID is @p buildId; else, or if it is stripped or
///        can't be read, none.
ElfTable::Table readTable(const QString &path, const QString &buildId)
{
    QFile file(path);
    if (buildId.isEmpty() || !file.open(QIODevice::ReadOnly))
        return { };
    const auto header = ElfTable::headerOf(file);
    // Another ID: it was rebuilt since it was loaded.
    if (!header || ElfTable::buildIdOf(file, *header) != buildId)
        return { };
    // What it exports dladdr() names.
    return ElfTable::functionsOf(file, *header, false);
}

/// @brief A file's table, read by the first thread that asks for it.
struct Entry
{
    std::once_flag once; ///< Set once it is read.
    ElfTable::Table table; ///< The table, after that.
};

/// @brief The tables asked for so far, by the file and build they are of.
struct Tables
{
    std::mutex mutex; ///< Held while an entry is looked up, not while its table is read.
    QHash<std::pair<QString, QString>, std::shared_ptr<Entry>> entries; ///< By path and ID.
};

/// @brief The process's tables.
Tables &tables()
{
    static Tables all;
    return all;
}

/// @brief The table of @p path (empty: the program's own file), read now if it wasn't yet.
std::shared_ptr<const Entry> entryOf(const QString &path,
                                     const std::function<QString()> &loadedBuildId)
{
    // The program's own file by the link the system keeps, which holds if it was moved.
    const QString file = path.isEmpty() ? QStringLiteral("/proc/self/exe") : path;
    const auto key = std::pair(file, loadedBuildId());
    std::shared_ptr<Entry> entry;
    {
        Tables &all = tables();
        const std::scoped_lock lock(all.mutex);
        entry = all.entries.value(key);
        if (!entry) {
            entry = std::make_shared<Entry>();
            all.entries.insert(key, entry);
        }
    }
    std::call_once(entry->once, [&] { entry->table = readTable(key.first, key.second); });
    return entry;
}

} // namespace

QByteArray nameAt(quintptr base, const QString &path, quintptr address,
                  const std::function<QString()> &loadedBuildId)
{
    return ElfTable::nameAt(entryOf(path, loadedBuildId)->table, address - base);
}

bool hasNames(const QString &path, const std::function<QString()> &loadedBuildId)
{
    return !entryOf(path, loadedBuildId)->table.functions.empty();
}

} // namespace Sonde::Detail::ElfSymbols

#endif
