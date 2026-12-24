#pragma once

/// @file elftable_p.h
/// @brief Private: the functions that an ELF file's symbol tables name (designs 0150, 0153).
///
/// Header-only, and QtCore only: Sonde::Core names a running application's functions with it,
/// and `sonde` and the bridge a crashed one's. The file is untrusted: every read is checked
/// against what there is.

#include <QtCore/QByteArray>
#include <QtCore/QIODevice>
#include <QtCore/QString>

#if defined(Q_OS_LINUX)

#  include <elf.h>
#  include <link.h>

#  include <algorithm>
#  include <cstring>
#  include <optional>
#  include <vector>

// NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast): the file's bytes, read as they are

namespace Sonde::Detail::ElfTable {

using Header = ElfW(Ehdr); ///< The file's header.
using Section = ElfW(Shdr); ///< A section's header.
using Segment = ElfW(Phdr); ///< A segment's header.
using Symbol = ElfW(Sym); ///< An entry of a symbol table.
using Note = ElfW(Nhdr); ///< A note's header.

/// @brief The most of one section that is read: a table larger than this isn't worth its memory.
inline constexpr quint64 kMostRead = quint64{ 256 } * 1024 * 1024;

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
    bool whole = false; ///< Whether they are from the file's own table, which a stripped file
    ///< doesn't have, rather than only those it exports.
};

/// @brief Whether the @p size bytes from @p offset are all in @p file, and not too many.
inline bool holds(const QIODevice &file, quint64 offset, quint64 size)
{
    const auto length = static_cast<quint64>(file.size());
    return size <= kMostRead && offset <= length && size <= length - offset;
}

/// @brief @p size bytes of @p file from @p offset, or nothing if they aren't all there.
inline std::optional<QByteArray> read(QIODevice &file, quint64 offset, quint64 size)
{
    if (!holds(file, offset, size) || !file.seek(static_cast<qint64>(offset)))
        return std::nullopt;
    QByteArray bytes = file.read(static_cast<qint64>(size));
    if (static_cast<quint64>(bytes.size()) != size)
        return std::nullopt;
    return bytes;
}

/// @brief The records of type T in a table of @p count entries of @p entrySize bytes each at
///        @p offset of @p file; none if its entries are of another size, or aren't all there.
template <typename T>
std::vector<T> table(QIODevice &file, quint64 offset, quint64 count, quint64 entrySize)
{
    if (entrySize != sizeof(T) || count > kMostRead / sizeof(T)
        || !holds(file, offset, count * sizeof(T)) || !file.seek(static_cast<qint64>(offset))) {
        return { };
    }
    std::vector<T> out(static_cast<std::size_t>(count));
    const auto size = static_cast<qint64>(count * sizeof(T));
    if (file.read(reinterpret_cast<char *>(out.data()), size) != size)
        return { };
    return out;
}

/// @brief The GNU build ID among the notes @p bytes, as hex, or an empty string.
inline QString buildIdIn(const QByteArray &bytes)
{
    qsizetype at = 0;
    const auto padded = [](quint32 size) { return static_cast<qsizetype>((size + 3U) & ~3U); };
    while (at + static_cast<qsizetype>(sizeof(Note)) <= bytes.size()) {
        Note note{ };
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic): within bytes
        std::memcpy(&note, bytes.constData() + at, sizeof(note));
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

/// @brief The header of @p file, if it is an ELF file of this program's kind (32 or 64 bits).
inline std::optional<Header> headerOf(QIODevice &file)
{
    const std::vector<Header> start = table<Header>(file, 0, 1, sizeof(Header));
    constexpr unsigned char kClass = sizeof(void *) == 8 ? ELFCLASS64 : ELFCLASS32;
    if (start.empty() || std::memcmp(&start.front().e_ident, ELFMAG, SELFMAG) != 0
        || start.front().e_ident[EI_CLASS] != kClass) {
        return std::nullopt;
    }
    return start.front();
}

/// @brief The build ID of @p file, whose header is @p header, as hex, or an empty string. It is
///        in a segment, which a file keeps even without section headers.
inline QString buildIdOf(QIODevice &file, const Header &header)
{
    for (const Segment &s :
         table<Segment>(file, header.e_phoff, header.e_phnum, header.e_phentsize)) {
        if (s.p_type != PT_NOTE)
            continue;
        if (const auto notes = read(file, s.p_offset, s.p_filesz)) {
            if (QString id = buildIdIn(*notes); !id.isEmpty())
                return id;
        }
    }
    return { };
}

/// @brief The functions in the table @p symbols of @p file, among its @p sections; @p low is the
///        file's first loaded address.
inline Table functionsIn(QIODevice &file, const Section &symbols,
                         const std::vector<Section> &sections, quint64 low)
{
    Table out;
    if (symbols.sh_link >= sections.size() || symbols.sh_entsize == 0)
        return out;
    const Section &strings = sections.at(symbols.sh_link);
    const auto names = read(file, strings.sh_offset, strings.sh_size);
    if (!names)
        return out;
    for (const Symbol &s :
         table<Symbol>(file, symbols.sh_offset, symbols.sh_size / symbols.sh_entsize,
                       symbols.sh_entsize)) {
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

/// @brief The functions of @p file, whose header is @p header: from its own symbol table; from
///        the table of what it exports if it is stripped and @p exportedToo; or else none.
inline Table functionsOf(QIODevice &file, const Header &header, bool exportedToo)
{
    quint64 low = ~quint64{ 0 };
    for (const Segment &s :
         table<Segment>(file, header.e_phoff, header.e_phnum, header.e_phentsize)) {
        if (s.p_type == PT_LOAD)
            low = std::min(low, static_cast<quint64>(s.p_vaddr));
    }
    const auto sections = table<Section>(file, header.e_shoff, header.e_shnum, header.e_shentsize);
    const auto ofType = [&sections](quint32 type) {
        return std::find_if(sections.cbegin(), sections.cend(),
                            [type](const Section &s) { return s.sh_type == type; });
    };
    if (const auto own = ofType(SHT_SYMTAB); own != sections.cend()) {
        Table out = functionsIn(file, *own, sections, low);
        out.whole = !out.functions.empty();
        return out;
    }
    const auto exported = ofType(SHT_DYNSYM);
    if (!exportedToo || exported == sections.cend())
        return { };
    return functionsIn(file, *exported, sections, low);
}

/// @brief The mangled name of the function of @p table that @p at is in, counted from the
///        file's first loaded address; empty if it is in none, going by their sizes.
inline QByteArray nameAt(const Table &table, quint64 at)
{
    auto it = std::upper_bound(table.functions.cbegin(), table.functions.cend(), at,
                               [](quint64 value, const Function &f) { return value < f.start; });
    if (it == table.functions.cbegin())
        return { };
    --it;
    if (at - it->start >= it->size)
        return { };
    return { table.names.sliced(it->name).constData() }; // up to its zero
}

} // namespace Sonde::Detail::ElfTable

// NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)

#endif
