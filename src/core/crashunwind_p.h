#pragma once

/// @file crashunwind_p.h
/// @brief Private: unwinding the stack that a crash's record holds, with the unwind tables of
///        the files that the crashed process had mapped (design 0147).
///
/// Header-only, and QtCore only: `sonde` and the bridge both read records. The record and the
/// files are untrusted: every read is checked against what there is.

#include "ehframe_p.h"

#include <QtCore/QByteArray>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QIODevice>
#include <QtCore/QList>
#include <QtCore/QPair>
#include <QtCore/QString>

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <optional>
#include <utility>

#if defined(SONDE_EH_UNWIND)
#  include <elf.h>
#  include <sys/stat.h>
#endif

namespace Sonde::CrashReport::Detail {

/// @brief A Linux mapping: [start, end), its offset in the file, and the file.
struct Mapping
{
    quint64 start = 0; ///< First address.
    quint64 end = 0; ///< One past the last.
    quint64 offset = 0; ///< Where in the file it starts.
    quint64 inode = 0; ///< The file's inode.
    bool executable = false; ///< Whether it holds code.
    QString path; ///< The file, or empty.
};

/// @brief What a record gives to unwind the crashed thread's stack from.
struct StackWords
{
    QList<QPair<int, quint64>> registers; ///< DWARF number and value.
    QList<QPair<quint64, quint64>> words; ///< Address and value, lowest address first.
};

/// @brief The frames found.
struct Unwound
{
    QList<quint64> frames; ///< Innermost first; empty if there was nothing to unwind.
    bool lost = false; ///< It ended before the thread's outermost frame, for want of tables
    ///< or of the stack.
    QString missing; ///< The file whose tables were needed and couldn't be had, at whose code
    ///< the frames then end: it isn't here, or isn't the one mapped.
};

#if defined(SONDE_EH_UNWIND)

// This code reads files and a stack copy by address: these checks don't fit it.
// NOLINTBEGIN(performance-no-int-to-ptr, cppcoreguidelines-pro-type-reinterpret-cast)

/// @brief The most frames kept, as in a sample of a stall.
inline constexpr int kMaxFrames = 64;
/// @brief The most of a file's unwind tables read: more is taken for damage.
inline constexpr quint64 kMaxTables = quint64{ 512 } * 1024 * 1024;
/// @brief The most of the stack a record is taken to have, with what an overflow left out.
inline constexpr quint64 kMaxStack = quint64{ 4 } * 1024 * 1024;

/// @brief A module's unwind tables, read from its file.
struct Tables
{
    QByteArray bytes; ///< What module's addresses are in.
    Sonde::Detail::EhUnwind::Module module; ///< As the unwinder takes it.
};

/// @brief The value of type T at @p offset in @p file, or nothing.
template <typename T>
std::optional<T> readAt(QIODevice &file, quint64 offset)
{
    T value{ };
    if (offset > static_cast<quint64>(file.size()) || !file.seek(static_cast<qint64>(offset))
        || file.read(reinterpret_cast<char *>(&value), sizeof value) != sizeof value) {
        return std::nullopt;
    }
    return value;
}

/// @brief Reads the unwind tables of the ELF file @p file into @p tables.
/// @param pc An address in the module's code, in the crashed process.
/// @param offset Where in the file @p pc is.
/// @return Whether it has tables that can be read.
inline bool readTables(QIODevice &file, quint64 pc, quint64 offset, Tables &tables)
{
    namespace Eh = Sonde::Detail::EhUnwind;
#  if defined(Q_PROCESSOR_X86_64)
    constexpr quint16 kMachine = EM_X86_64;
#  else
    constexpr quint16 kMachine = EM_AARCH64;
#  endif
    const auto elf = readAt<Elf64_Ehdr>(file, 0);
    if (!elf || std::memcmp(&elf->e_ident, ELFMAG, SELFMAG) != 0
        || elf->e_ident[EI_CLASS] != ELFCLASS64 || elf->e_ident[EI_DATA] != ELFDATA2LSB
        || elf->e_machine != kMachine || elf->e_phentsize != sizeof(Elf64_Phdr)) {
        return false;
    }
    QList<Elf64_Phdr> loaded;
    std::optional<Elf64_Phdr> header;
    std::optional<quint64> bias; // where it was loaded, less where the file says
    for (quint64 i = 0; i < elf->e_phnum; ++i) {
        const auto segment = readAt<Elf64_Phdr>(file, elf->e_phoff + i * sizeof(Elf64_Phdr));
        if (!segment)
            return false;
        if (segment->p_type == PT_GNU_EH_FRAME)
            header = segment;
        if (segment->p_type != PT_LOAD)
            continue;
        loaded << *segment;
        if ((segment->p_flags & PF_X) != 0 && offset >= segment->p_offset
            && offset - segment->p_offset < segment->p_filesz) {
            bias = pc - (segment->p_vaddr + (offset - segment->p_offset));
        }
    }
    if (!header || !bias)
        return false;
    const auto segment =
            std::find_if(loaded.cbegin(), loaded.cend(), [&header](const Elf64_Phdr &s) {
                return header->p_vaddr >= s.p_vaddr && header->p_vaddr - s.p_vaddr < s.p_filesz;
            });
    if (segment == loaded.cend())
        return false;
    // The header says where the tables are, usually right after it: what comes before both,
    // such as the file's constants, needn't be read.
    const quint64 headerAt = header->p_vaddr - segment->p_vaddr;
    const quint64 headerSize = std::min<quint64>(header->p_filesz, segment->p_filesz - headerAt);
    const auto start = readAt<std::array<unsigned char, 12>>(file, segment->p_offset + headerAt);
    if (!start || headerSize < start->size())
        return false;
    Eh::Reader reader(start->data(), start->data() + start->size());
    reader.skip(1);
    const quint8 encoding = reader.u8();
    reader.skip(2);
    const quint64 framesAt = headerAt
            + (reader.pointer(encoding, reinterpret_cast<quintptr>(start->data()))
               - reinterpret_cast<quintptr>(start->data()));
    if (!reader.ok() || framesAt >= segment->p_filesz)
        return false;
    const quint64 low = std::min(headerAt, framesAt);
    const quint64 at = segment->p_offset + low;
    const auto fileSize = static_cast<quint64>(file.size());
    if (at >= fileSize)
        return false;
    const quint64 size = std::min(segment->p_filesz - low, fileSize - at);
    if (size > kMaxTables || headerAt - low + headerSize > size
        || !file.seek(static_cast<qint64>(at))) {
        return false;
    }
    tables.bytes = file.read(static_cast<qint64>(size));
    if (static_cast<quint64>(tables.bytes.size()) != size)
        return false;
    const auto bytes = reinterpret_cast<quintptr>(tables.bytes.constData());
    tables.module.header = bytes + (headerAt - low);
    tables.module.headerSize = headerSize;
    tables.module.tablesLow = bytes;
    tables.module.tablesHigh = bytes + size;
    tables.module.shift = bytes - (segment->p_vaddr + low + *bias);
    return true;
}

/// @brief Opens @p file if it is still the one, with @p inode, that a process which crashed at
///        @p crashed (in seconds since 1970) had mapped: unchanged since.
inline bool openAsMapped(QFile &file, quint64 inode, qint64 crashed)
{
    // Looked at before it is opened too: opening a pipe waits, and a device may do more.
    if (!QFileInfo(file.fileName()).isFile() || !file.open(QIODevice::ReadOnly))
        return false;
    struct stat facts = { };
    return ::fstat(file.handle(), &facts) == 0 && S_ISREG(facts.st_mode) && facts.st_ino == inode
            && facts.st_ctime <= crashed;
}

/// @brief Finds modules' unwind tables in the files that a crashed process had mapped.
class FileTables
{
public:
    /// @brief For the mappings @p maps of a process that crashed at @p crashed, in seconds
    ///        since 1970.
    FileTables(const QList<Mapping> &maps, qint64 crashed) : m_maps(maps), m_crashed(crashed) { }

    /// @brief The tables for the code at @p pc, or nullptr if it has none; marked unreadable
    ///        if its file isn't here or isn't the one that was mapped.
    const Sonde::Detail::EhUnwind::Module *find(quint64 pc)
    {
        const Mapping *const mapping = mappingOf(pc);
        // Code made at run time has no tables; Qt's JIT keeps its own in a memory file.
        if (mapping == nullptr || mapping->path.isEmpty()
            || mapping->path.startsWith(QLatin1String("/memfd:"))) {
            return nullptr;
        }
        const auto [it, added] = m_tables.try_emplace(mapping->start);
        std::optional<Tables> &tables = it->second;
        if (added) {
            QFile file(mapping->path);
            if (openAsMapped(file, mapping->inode, m_crashed)) {
                tables.emplace();
                if (!readTables(file, pc, pc - mapping->start + mapping->offset, *tables))
                    tables.reset(); // it has none: code in it goes by the frame pointer
            } else {
                tables.emplace().module.unreadable = true;
                m_missing = mapping->path;
            }
        }
        return tables ? &tables->module : nullptr;
    }
    /// @brief Whether @p pc is in code.
    bool isCode(quint64 pc) const { return mappingOf(pc) != nullptr; }
    /// @brief The file that find() couldn't use, or empty.
    QString missing() const { return m_missing; }

private:
    /// @brief The executable mapping that @p pc is in, or nullptr.
    const Mapping *mappingOf(quint64 pc) const
    {
        const auto it = std::find_if(m_maps.cbegin(), m_maps.cend(), [pc](const Mapping &m) {
            return m.executable && pc >= m.start && pc < m.end;
        });
        return it == m_maps.cend() ? nullptr : &*it;
    }

    QList<Mapping> m_maps; ///< As given.
    qint64 m_crashed; ///< As given.
    QString m_missing; ///< As missing() returns.
    /// @brief By a mapping's start; a map, as find()'s results point into it.
    std::map<quint64, std::optional<Tables>> m_tables;
};

/// @brief The registers in the caller of @p regs if the thread jumped to something that isn't
///        code, as by calling a null function: the call left the return address in the link
///        register, or on top of the stack.
inline std::optional<Sonde::Detail::EhUnwind::Registers>
callerOfBadJump(const Sonde::Detail::EhUnwind::Registers &regs,
                const Sonde::Detail::EhUnwind::StackCopy &stack, const FileTables &tables)
{
    namespace Eh = Sonde::Detail::EhUnwind;
    if (tables.isCode(regs.pc))
        return std::nullopt;
    Eh::Registers caller = regs;
#  if defined(Q_PROCESSOR_X86_64)
    quintptr &sp = caller.values.at(Eh::kStackPointer);
    if (!Eh::readStack(stack, sp, caller.pc))
        return std::nullopt;
    sp += sizeof(quintptr);
#  else
    Q_UNUSED(stack)
    caller.pc = caller.values.at(Eh::kReturnAddress);
#  endif
    if (!tables.isCode(caller.pc))
        return std::nullopt;
    return caller;
}

/// @brief Unwinds the stack in @p given from @p pc, where the thread stopped, with the tables
///        that @p tables finds.
inline Unwound unwind(const StackWords &given, quint64 pc, FileTables &tables)
{
    namespace Eh = Sonde::Detail::EhUnwind;
    Eh::Registers regs;
    regs.pc = pc;
    for (const auto &[number, value] : given.registers) {
        if (number >= 0 && number < Eh::kRegisters)
            regs.values.at(static_cast<std::size_t>(number)) = value;
    }
    // The words the record has, where they were; between them 0, for what it leaves out.
    constexpr quint64 kWord = sizeof(quintptr);
    const quint64 low = regs.values.at(Eh::kStackPointer) / kWord * kWord;
    if (low == 0 || given.words.isEmpty())
        return { };
    const auto inRange = [low](quint64 address) {
        return address >= low && address - low < kMaxStack && address % kWord == 0;
    };
    quint64 size = 0;
    for (const auto &[address, value] : given.words) {
        if (inRange(address))
            size = std::max(size, address - low + kWord);
    }
    QByteArray copy(static_cast<qsizetype>(size), '\0');
    for (const auto &[address, value] : given.words) {
        if (inRange(address))
            std::memcpy(copy.data() + (address - low), &value, kWord);
    }
    const Eh::StackCopy stack{ low, reinterpret_cast<const unsigned char *>(copy.constData()),
                               static_cast<std::size_t>(size) };
    const auto find = [&tables](quintptr address) { return tables.find(address); };
    std::array<quintptr, kMaxFrames> frames{ };
    int count = 0;
    Eh::WalkEnd end = Eh::WalkEnd::Lost;
    Unwound result;
    if (const auto caller = callerOfBadJump(regs, stack, tables)) {
        result.frames << pc;
        end = Eh::walk(*caller, stack, find, frames.data(), kMaxFrames - 1, count, false);
    } else {
        end = Eh::walk(regs, stack, find, frames.data(), kMaxFrames, count);
    }
    for (int i = 0; i < count; ++i)
        result.frames << frames.at(static_cast<std::size_t>(i));
    result.lost = end == Eh::WalkEnd::Lost;
    result.missing = tables.missing();
    return result;
}

// NOLINTEND(performance-no-int-to-ptr, cppcoreguidelines-pro-type-reinterpret-cast)

/// @brief Unwinds the stack in @p given of a process that crashed at @p pc, @p crashed seconds
///        after 1970, with the mappings @p maps.
inline Unwound unwind(const StackWords &given, quint64 pc, const QList<Mapping> &maps,
                      qint64 crashed)
{
    FileTables tables(maps, crashed);
    return unwind(given, pc, tables);
}

#else

/// @brief Nothing: only Linux on x86_64 and aarch64 has an unwinder (design 0147).
inline Unwound unwind(const StackWords & /*given*/, quint64 /*pc*/, const QList<Mapping> & /*maps*/,
                      qint64 /*crashed*/)
{
    return { };
}

#endif

} // namespace Sonde::CrashReport::Detail
