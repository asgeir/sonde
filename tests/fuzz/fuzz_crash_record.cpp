/// @file fuzz_crash_record.cpp
/// @brief Fuzzes what reads a crash's record (design 0147): the record itself, and the unwind
///        tables and function names of an ELF file, with a stack to unwind.

#include "crashreport_p.h"
#include "elftable_p.h"

#include <QtCore/QBuffer>

#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace {

/// @brief Aborts (so libFuzzer reports the input) if @p condition is false.
void require(bool condition)
{
    if (!condition)
        std::abort();
}

/// @brief Reads @p data as a record, and writes it as it would be kept.
void readRecord(const QByteArray &data)
{
    const auto report = Sonde::CrashReport::parse(data);
    if (!report)
        return;
    require(report->frameModules.size() == report->frames.size());
    require(!report->unwound || report->frames.size() <= 64);
    for (qsizetype i = 0; i < report->frames.size(); ++i)
        require(!Sonde::CrashReport::frameText(*report, i).isEmpty());
    (void)Sonde::CrashReport::asSamples(*report, QStringLiteral("crash"));
}

/// @brief Reads the names of the functions of the ELF file @p file, and the one at @p offset.
void readNames(QIODevice &file, quint64 offset)
{
    namespace ElfTable = Sonde::Detail::ElfTable;
    const auto header = ElfTable::headerOf(file);
    if (!header)
        return;
    (void)ElfTable::buildIdOf(file, *header);
    for (const bool exportedToo : { false, true }) {
        const ElfTable::Table table = ElfTable::functionsOf(file, *header, exportedToo);
        (void)ElfTable::nameAt(table, offset);
        for (const ElfTable::Function &function : table.functions)
            (void)ElfTable::nameAt(table, function.start);
    }
}

/// @brief Unwinds the stack in the first bytes of @p data with the tables of the ELF file that
///        the rest is, whose first bytes are made those of this machine's.
void readFile(QByteArray data)
{
    using namespace Sonde::Detail;
    constexpr qsizetype kWords = 64;
    constexpr qsizetype kWord = sizeof(quint64);
    constexpr quint64 kBase = 0x10000;
    constexpr quint64 kStack = 0x7ff000000000;
    if (data.size() < (kWords + 1) * kWord + qsizetype(sizeof(Elf64_Ehdr)))
        return;
    quint64 offset = 0;
    std::memcpy(&offset, data.constData(), sizeof offset);
    const QByteArray words = data.mid(kWord, kWords * kWord);
    data.remove(0, (kWords + 1) * kWord);
    offset %= static_cast<quint64>(data.size());
    Elf64_Ehdr elf;
    std::memcpy(&elf, data.constData(), sizeof elf);
    std::memcpy(&elf.e_ident, ELFMAG, SELFMAG);
    elf.e_ident[EI_CLASS] = ELFCLASS64;
    elf.e_ident[EI_DATA] = ELFDATA2LSB;
    elf.e_phentsize = sizeof(Elf64_Phdr);
    elf.e_shentsize = sizeof(Elf64_Shdr);
#if defined(Q_PROCESSOR_X86_64)
    elf.e_machine = EM_X86_64;
#else
    elf.e_machine = EM_AARCH64;
#endif
    std::memcpy(data.data(), &elf, sizeof elf);
    QBuffer file(&data);
    require(file.open(QIODevice::ReadOnly));
    readNames(file, offset);
    Sonde::CrashReport::Detail::Tables tables;
    if (!Sonde::CrashReport::Detail::readTables(file, kBase + offset, offset, tables))
        return;
    // Half the words of the stack point into the file, half into the stack.
    std::array<quintptr, kWords> stack{ };
    std::memcpy(stack.data(), words.constData(), sizeof stack);
    for (std::size_t i = 0; i < stack.size(); ++i) {
        quintptr &word = stack.at(i);
        word = word % 2 == 0 ? kBase + word / 2 % static_cast<quint64>(data.size())
                             : kStack + word / 2 % sizeof stack / 8 * 8;
    }
    EhUnwind::Registers regs;
    for (std::size_t i = 0; i < regs.values.size(); ++i)
        regs.values.at(i) = stack.at(stack.size() - 1 - i);
    regs.values.at(EhUnwind::kStackPointer) = kStack;
    regs.pc = kBase + offset;
    std::array<quintptr, 64> frames{ };
    int count = 0;
    EhUnwind::walk(
            regs, { kStack, reinterpret_cast<const unsigned char *>(stack.data()), sizeof stack },
            [&tables, &data](quintptr pc) {
                return pc >= kBase && pc - kBase < static_cast<quint64>(data.size())
                        ? &tables.module
                        : nullptr;
            },
            frames.data(), 64, count);
    require(count >= 1 && count <= 64);
}

} // namespace

/// @brief libFuzzer entry point: the first byte of @p data says which of the two the rest is.
extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size == 0)
        return 0;
    const QByteArray rest(reinterpret_cast<const char *>(data + 1),
                          static_cast<qsizetype>(size - 1));
    if (data[0] == 's') {
        readRecord(rest);
    } else {
        readFile(rest);
    }
    return 0;
}
