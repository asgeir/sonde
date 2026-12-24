/// @file elfsymbols.cpp
/// @brief Private: Sonde::Detail::ElfSymbols (design 0150).

#include "elfsymbols_p.h"

#if defined(Q_OS_LINUX)

#  include <QtCore/QFile>
#  include <QtCore/QHash>

#  include <elf.h>
#  include <link.h>

#  include <algorithm>
#  include <cstring>
#  include <memory>
#  include <mutex>
#  include <optional>
#  include <vector>

namespace Sonde::Detail::ElfSymbols {

namespace {

using Header = ElfW(Ehdr); ///< The file's header.
using Section = ElfW(Shdr); ///< A section's header.
using Segment = ElfW(Phdr); ///< A segment's header.
using Symbol = ElfW(Sym); ///< An entry of the symbol table.
using Note = ElfW(Nhdr); ///< A note's header.

/// @brief The most of one section that is read: a table larger than this isn't worth its memory.
constexpr quint64 kMostRead = quint64{ 256 } * 1024 * 1024;

/// @brief A function in the file.
struct Function
{
    quint64 start = 0; ///< Its address, counted from the file's first loaded address.
    quint64 size = 0; ///< Its length.
    quint32 name = 0; ///< Where its name starts in the string table.
};

/// @brief A file's functions.
struct Table
{
    std::vector<Function> functions; ///< By start.
    QByteArray names; ///< The string table, ending in a zero.
};

/// @brief @p size bytes of @p file from @p offset, or nothing if they aren't all there.
std::optional<QByteArray> read(QFile &file, quint64 offset, quint64 size)
{
    const auto length = static_cast<quint64>(file.size());
    if (size > kMostRead || offset > length || size > length - offset
        || !file.seek(static_cast<qint64>(offset))) {
        return std::nullopt;
    }
    QByteArray bytes = file.read(static_cast<qint64>(size));
    if (static_cast<quint64>(bytes.size()) != size)
        return std::nullopt;
    return bytes;
}

/// @brief The records of type T that @p bytes holds.
template <typename T>
std::vector<T> records(const QByteArray &bytes)
{
    std::vector<T> out(static_cast<std::size_t>(bytes.size()) / sizeof(T));
    if (!out.empty())
        std::memcpy(out.data(), bytes.constData(), out.size() * sizeof(T));
    return out;
}

/// @brief The records of type T in a table of @p count entries of @p entrySize bytes each at
///        @p offset of @p file; none if its entries are of another size.
template <typename T>
std::vector<T> table(QFile &file, quint64 offset, quint64 count, quint64 entrySize)
{
    if (entrySize != sizeof(T))
        return { };
    const auto bytes = read(file, offset, count * sizeof(T));
    return bytes ? records<T>(*bytes) : std::vector<T>();
}

/// @brief The GNU build ID among the notes @p bytes, as hex, or an empty string.
QString buildIdIn(const QByteArray &bytes)
{
    qsizetype at = 0;
    const auto padded = [](quint32 size) { return static_cast<qsizetype>((size + 3U) & ~3U); };
    while (at + static_cast<qsizetype>(sizeof(Note)) <= bytes.size()) {
        Note note{ };
        std::memcpy(
                &note, bytes.constData() + at,
                sizeof(note)); // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic): within bytes
        const qsizetype name = at + static_cast<qsizetype>(sizeof(Note));
        const qsizetype description = name + padded(note.n_namesz);
        const qsizetype end = description + padded(note.n_descsz);
        if (end > bytes.size() || end <= at)
            break;
        if (note.n_type == NT_GNU_BUILD_ID && bytes.mid(name, 4) == QByteArrayView("GNU\0", 4))
            return QString::fromLatin1(bytes.mid(description, note.n_descsz).toHex());
        at = end;
    }
    return { };
}

/// @brief The functions of @p path, if its build ID is @p buildId; else, or if it is stripped or
///        can't be read, none.
Table readTable(const QString &path, const QString &buildId)
{
    Table out;
    QFile file(path);
    if (buildId.isEmpty() || !file.open(QIODevice::ReadOnly))
        return out;
    const auto start = read(file, 0, sizeof(Header));
    if (!start || !start->startsWith(QByteArrayView(ELFMAG, SELFMAG)))
        return out;
    const Header header = records<Header>(*start).front();
    // The build ID is in a segment, which a file keeps even without section headers.
    QString found;
    quint64 low = ~quint64{ 0 };
    for (const Segment &s :
         table<Segment>(file, header.e_phoff, header.e_phnum, header.e_phentsize)) {
        if (s.p_type == PT_LOAD) {
            low = qMin(low, static_cast<quint64>(s.p_vaddr));
        } else if (s.p_type == PT_NOTE && found.isEmpty()) {
            if (const auto notes = read(file, s.p_offset, s.p_filesz))
                found = buildIdIn(*notes);
        }
    }
    if (found != buildId)
        return out; // rebuilt since it was loaded
    const auto sections = table<Section>(file, header.e_shoff, header.e_shnum, header.e_shentsize);
    const auto symtab = std::find_if(sections.cbegin(), sections.cend(),
                                     [](const Section &s) { return s.sh_type == SHT_SYMTAB; });
    if (symtab == sections.cend() || symtab->sh_link >= sections.size())
        return out;
    const Section &strings = sections.at(symtab->sh_link);
    const auto names = read(file, strings.sh_offset, strings.sh_size);
    if (!names || symtab->sh_entsize == 0)
        return out;
    for (const Symbol &s :
         table<Symbol>(file, symtab->sh_offset, symtab->sh_size / symtab->sh_entsize,
                       symtab->sh_entsize)) {
        const bool function = (s.st_info & 0xfU) == STT_FUNC && s.st_shndx != SHN_UNDEF;
        if (function && s.st_size > 0 && s.st_value >= low
            && s.st_name < static_cast<quint64>(names->size())) {
            out.functions.push_back({ s.st_value - low, s.st_size, s.st_name });
        }
    }
    std::stable_sort(out.functions.begin(), out.functions.end(),
                     [](const Function &a, const Function &b) { return a.start < b.start; });
    out.functions.shrink_to_fit();
    out.names = *names + '\0';
    return out;
}

/// @brief A file's table, read by the first thread that asks for it.
struct Entry
{
    std::once_flag once; ///< Set once it is read.
    Table table; ///< The table, after that.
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
    const std::shared_ptr<const Entry> entry = entryOf(path, loadedBuildId);
    const Table *const table = &entry->table;
    const quint64 at = address - base;
    auto it = std::upper_bound(table->functions.cbegin(), table->functions.cend(), at,
                               [](quint64 value, const Function &f) { return value < f.start; });
    if (it == table->functions.cbegin())
        return { };
    --it;
    if (at - it->start >= it->size)
        return { };
    return { table->names.sliced(it->name).constData() }; // up to its zero
}

bool hasNames(const QString &path, const std::function<QString()> &loadedBuildId)
{
    return !entryOf(path, loadedBuildId)->table.functions.empty();
}

} // namespace Sonde::Detail::ElfSymbols

#endif
