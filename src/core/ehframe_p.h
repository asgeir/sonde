#pragma once

/// @file ehframe_p.h
/// @brief Private: reading `.eh_frame` tables and unwinding a copy of a stack with them, on
///        Linux x86_64 and aarch64 (design 0093).
///
/// Header-only, and QtCore only, because the bridge includes it too, for a crash's record
/// (design 0147), and runs in containers without Sonde::Core.

#include <QtCore/QtGlobal>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>

#if defined(Q_OS_LINUX) && (defined(Q_PROCESSOR_X86_64) || defined(Q_PROCESSOR_ARM_64))
/// @brief Defined where Sonde unwinds a copy of the stack on Linux (design 0093).
#  define SONDE_EH_UNWIND 1
#endif

#if defined(SONDE_EH_UNWIND)

// This code reads unwind tables and a stack copy by address: these checks don't fit it.
// NOLINTBEGIN(performance-no-int-to-ptr, cppcoreguidelines-pro-type-reinterpret-cast, cppcoreguidelines-pro-bounds-pointer-arithmetic, cppcoreguidelines-pro-bounds-constant-array-index, cppcoreguidelines-pro-bounds-avoid-unchecked-container-access, cppcoreguidelines-avoid-non-const-global-variables, hicpp-signed-bitwise, bugprone-signed-bitwise, readability-function-cognitive-complexity, readability-function-size)

namespace Sonde::Detail::EhUnwind {

#  if defined(Q_PROCESSOR_X86_64)
/// @brief Registers kept, by DWARF number: rax, rdx, rcx, rbx, rsi, rdi, rbp, rsp, r8-r15,
///        and the return address column (16).
inline constexpr int kRegisters = 17;
inline constexpr int kStackPointer = 7; ///< rsp.
inline constexpr int kFramePointer = 6; ///< rbp.
#  else
/// @brief Registers kept, by DWARF number: x0-x30 (x30 is the link register) and sp.
inline constexpr int kRegisters = 32;
inline constexpr int kStackPointer = 31; ///< sp.
inline constexpr int kFramePointer = 29; ///< x29.
#  endif

/// @brief A thread's registers where it was interrupted.
struct Registers
{
    std::array<quintptr, kRegisters> values{ }; ///< By DWARF number.
    quintptr pc = 0; ///< Where the thread was.
};

/// @brief A copy of part of a thread's stack: the bytes that were at @c address and up.
struct StackCopy
{
    quintptr address = 0; ///< Where the copy's first byte was in the thread's stack.
    const unsigned char *bytes = nullptr; ///< The copy.
    std::size_t size = 0; ///< Its length.
};

/// @brief The pointer encodings of `.eh_frame` (DW_EH_PE_*), as far as Sonde reads them.
enum PointerEncoding : quint8 {
    PeAbsolute = 0x00,
    PeUleb128 = 0x01,
    PeUdata2 = 0x02,
    PeUdata4 = 0x03,
    PeUdata8 = 0x04,
    PeSleb128 = 0x09,
    PeSdata2 = 0x0a,
    PeSdata4 = 0x0b,
    PeSdata8 = 0x0c,
    PePcRelative = 0x10,
    PeDataRelative = 0x30,
    PeIndirect = 0x80,
    PeOmit = 0xff,
};

/// @brief The return address column, where the CIE doesn't say otherwise.
#  if defined(Q_PROCESSOR_X86_64)
inline constexpr int kReturnAddress = 16;
#  else
inline constexpr int kReturnAddress = 30;
#  endif

/// @brief @p p without its pointer-authentication signature (aarch64); @p p elsewhere.
///        Async-signal-safe, and not instrumented by a sanitizer, as signal handlers use it.
__attribute__((no_sanitize("address", "thread", "undefined"))) inline quintptr
stripSignature(quintptr p)
{
#  if defined(Q_PROCESSOR_ARM_64)
    // XPACLRI, as a hint so that any assembler takes it; a no-op where there is no PAC.
    // The asm writes lr, and is the only way to strip the signature.
    register quintptr lr asm("x30") = p; // NOLINT(misc-const-correctness, portability-no-assembler)
    asm("hint #7" : "+r"(lr)); // NOLINT(portability-no-assembler)
    return lr;
#  else
    return p;
#  endif
}

/// @brief Reads values from a module's unwind tables, never past @c end.
class Reader
{
public:
    Reader(const unsigned char *at, const unsigned char *end) : m_at(at), m_end(end) { }

    /// @brief Whether every read so far stayed within bounds.
    bool ok() const { return m_ok; }
    /// @brief Whether there is more to read.
    bool more() const { return m_ok && m_at < m_end; }
    /// @brief Where the next read starts.
    const unsigned char *at() const { return m_at; }

    /// @brief The next @p n bytes as a little-endian unsigned value (n <= 8).
    quint64 fixed(std::size_t n)
    {
        if (!take(n))
            return 0;
        quint64 value = 0;
        std::memcpy(&value, m_at - n, n); // Linux on x86_64 and aarch64 is little-endian
        return value;
    }
    quint8 u8() { return static_cast<quint8>(fixed(1)); } ///< One byte.

    /// @brief An unsigned LEB128.
    quint64 uleb()
    {
        quint64 value = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            const quint8 byte = u8();
            value |= static_cast<quint64>(byte & 0x7f) << shift;
            if ((byte & 0x80) == 0 || !m_ok)
                return value;
        }
        m_ok = false;
        return 0;
    }
    /// @brief A signed LEB128.
    qint64 sleb()
    {
        quint64 value = 0;
        int shift = 0;
        quint8 byte = 0;
        do {
            if (shift >= 64) {
                m_ok = false;
                return 0;
            }
            byte = u8();
            value |= static_cast<quint64>(byte & 0x7f) << shift;
            shift += 7;
        } while ((byte & 0x80) != 0 && m_ok);
        if (shift < 64 && (byte & 0x40) != 0)
            value |= ~quint64{ 0 } << shift;
        return static_cast<qint64>(value);
    }

    /// @brief A pointer in @p encoding; @p dataBase for data-relative ones. Fails on what
    ///        Sonde doesn't read: text- and function-relative, aligned, and indirect unless
    ///        @p allowIndirect (whose target is then not read: a personality routine's).
    quintptr pointer(quint8 encoding, quintptr dataBase = 0, bool allowIndirect = false)
    {
        if (encoding == PeOmit)
            return 0;
        const auto here = reinterpret_cast<quintptr>(m_at);
        quint64 value = 0;
        switch (encoding & 0x0f) {
        case PeAbsolute:
            value = fixed(sizeof(quintptr));
            break;
        case PeUleb128:
            value = uleb();
            break;
        case PeUdata2:
            value = fixed(2);
            break;
        case PeUdata4:
            value = fixed(4);
            break;
        case PeUdata8:
            value = fixed(8);
            break;
        case PeSleb128:
            value = static_cast<quint64>(sleb());
            break;
        case PeSdata2:
            value = static_cast<quint64>(static_cast<qint16>(fixed(2)));
            break;
        case PeSdata4:
            value = static_cast<quint64>(static_cast<qint32>(fixed(4)));
            break;
        case PeSdata8:
            value = fixed(8);
            break;
        default:
            m_ok = false;
            return 0;
        }
        switch (encoding & 0x70) {
        case 0:
            break;
        case PePcRelative:
            value += here;
            break;
        case PeDataRelative:
            value += dataBase;
            break;
        default:
            m_ok = false;
            return 0;
        }
        if ((encoding & PeIndirect) != 0 && !allowIndirect)
            m_ok = false;
        return static_cast<quintptr>(value);
    }

    /// @brief Skips @p n bytes.
    void skip(quint64 n)
    {
        if (n > static_cast<quint64>(m_end - m_at)) {
            m_ok = false;
        } else {
            m_at += n;
        }
    }

private:
    /// @brief Moves past @p n bytes if they are within bounds.
    bool take(std::size_t n)
    {
        if (!m_ok || static_cast<std::size_t>(m_end - m_at) < n) {
            m_ok = false;
            return false;
        }
        m_at += n;
        return true;
    }

    const unsigned char *m_at; ///< The next byte.
    const unsigned char *m_end; ///< One past the last byte that may be read.
    bool m_ok = true; ///< No read has gone past m_end.
};

/// @brief A loaded module's code, and where its unwind tables are.
struct Module
{
    quintptr low = 0; ///< First byte of an executable segment.
    quintptr high = 0; ///< One past its last.
    quintptr header = 0; ///< `.eh_frame_hdr`, or 0.
    quintptr headerSize = 0; ///< Its length.
    quintptr tablesLow = 0; ///< The segment that holds the tables: reads stay inside it.
    quintptr tablesHigh = 0; ///< One past its end.
    /// @brief What to add to an address of the module as it was loaded to have it as the
    ///        tables here give it: 0 but for tables read from a file (design 0147).
    quintptr shift = 0;
    /// @brief It has tables that can't be had: the stack ends at its code, as going on by the
    ///        frame pointer may give wrong frames (design 0147).
    bool unreadable = false;
};

/// @brief A CIE's and FDE's facts, for one frame.
struct Entry
{
    quint64 codeAlign = 1; ///< Code alignment factor.
    qint64 dataAlign = 1; ///< Data alignment factor.
    int returnAddress = kReturnAddress; ///< The return address column.
    quint8 fdeEncoding = PeAbsolute; ///< How the FDE's addresses are encoded.
    bool signalFrame = false; ///< The 'S' augmentation: a signal trampoline.
    bool augmentationData = false; ///< The 'z' augmentation: FDEs carry data's length.
    const unsigned char *cieBegin = nullptr; ///< The CIE's initial instructions.
    const unsigned char *cieEnd = nullptr; ///< Their end.
    quintptr pcBegin = 0; ///< The first address the FDE covers.
    quintptr pcEnd = 0; ///< One past its last.
    const unsigned char *fdeBegin = nullptr; ///< The FDE's instructions.
    const unsigned char *fdeEnd = nullptr; ///< Their end.
    quintptr shift = 0; ///< The module's.
};

/// @brief What to add to a code address that @p entry's FDE gives: its module's shift if the
///        address is absolute, as in an executable that isn't position-independent. A
///        relative one has it already.
inline quintptr absoluteShift(const Entry &entry)
{
    return (entry.fdeEncoding & 0x70) == PeAbsolute ? entry.shift : 0;
}

/// @brief How to find a register's value in the caller.
struct Rule
{
    enum Kind : quint8 {
        Same, ///< Unchanged (also what an unmentioned register is taken to be).
        Undefined, ///< Lost.
        Offset, ///< Saved at CFA + value.
        ValueOffset, ///< Is CFA + value.
        Register, ///< Is in register value.
        Unsupported, ///< A DWARF expression, which Sonde doesn't evaluate.
    };
    Kind kind = Same; ///< What the rule is.
    qint64 value = 0; ///< Its operand.
};

/// @brief A row of the call-frame table.
struct Row
{
    int cfaRegister = kStackPointer; ///< The CFA is this register...
    qint64 cfaOffset = 0; ///< ... plus this.
    bool cfaUnsupported = false; ///< Or a DWARF expression, which Sonde doesn't evaluate.
    bool returnAddressSigned = false; ///< aarch64: the return address carries a PAC.
    std::array<Rule, kRegisters> rules{ }; ///< By DWARF number.
};

/// @brief The deepest DW_CFA_remember_state nesting read; deeper fails the frame.
inline constexpr int kRememberedRows = 8;

/// @brief @p factored, an operand of a call-frame instruction, times @p align: wrapping, as
///        damaged tables may have any value.
inline qint64 scaled(quint64 factored, qint64 align)
{
    return static_cast<qint64>(factored * static_cast<quint64>(align));
}

/// @brief Runs call-frame instructions in [@p begin, @p end) from @p row at @p location,
///        stopping before the first that applies past @p pc. @p initial is the row after
///        the CIE's instructions (for DW_CFA_restore). Returns false on what Sonde can't read.
inline bool execute(const Entry &entry, const unsigned char *begin, const unsigned char *end,
                    quintptr location, quintptr pc, const Row &initial, Row &row)
{
    std::array<Row, kRememberedRows> remembered;
    int depth = 0;
    Reader in(begin, end);
    const auto setRule = [&row](quint64 reg, Rule::Kind kind, qint64 value) {
        if (reg < static_cast<quint64>(kRegisters))
            row.rules[reg] = { kind, value };
    };
    const auto restore = [&row, &initial](quint64 reg) {
        if (reg < static_cast<quint64>(kRegisters))
            row.rules[reg] = initial.rules[reg];
    };
    const auto defineCfa = [&row](quint64 reg) {
        row.cfaUnsupported = reg >= static_cast<quint64>(kRegisters);
        row.cfaRegister = static_cast<int>(row.cfaUnsupported ? 0 : reg);
    };
    const auto advance = [&](quint64 delta) {
        location += delta * entry.codeAlign;
        return location <= pc;
    };
    while (in.more()) {
        const quint8 op = in.u8();
        const quint8 low = op & 0x3f;
        switch (op & 0xc0) {
        case 0x40: // DW_CFA_advance_loc
            if (!advance(low))
                return in.ok();
            continue;
        case 0x80: // DW_CFA_offset
            setRule(low, Rule::Offset, scaled(in.uleb(), entry.dataAlign));
            continue;
        case 0xc0: // DW_CFA_restore
            restore(low);
            continue;
        default:
            break;
        }
        switch (op) {
        case 0x00:
            break; // DW_CFA_nop
        case 0x01: // DW_CFA_set_loc
            location = in.pointer(entry.fdeEncoding) + absoluteShift(entry);
            if (location > pc)
                return in.ok();
            break;
        case 0x02: // DW_CFA_advance_loc1
            if (!advance(in.fixed(1)))
                return in.ok();
            break;
        case 0x03: // DW_CFA_advance_loc2
            if (!advance(in.fixed(2)))
                return in.ok();
            break;
        case 0x04: // DW_CFA_advance_loc4
            if (!advance(in.fixed(4)))
                return in.ok();
            break;
        case 0x05: { // DW_CFA_offset_extended
            const quint64 reg = in.uleb();
            setRule(reg, Rule::Offset, scaled(in.uleb(), entry.dataAlign));
            break;
        }
        case 0x06:
            restore(in.uleb());
            break; // DW_CFA_restore_extended
        case 0x07:
            setRule(in.uleb(), Rule::Undefined, 0);
            break; // DW_CFA_undefined
        case 0x08:
            setRule(in.uleb(), Rule::Same, 0);
            break; // DW_CFA_same_value
        case 0x09: { // DW_CFA_register
            const quint64 reg = in.uleb();
            const quint64 from = in.uleb();
            setRule(reg, from < static_cast<quint64>(kRegisters) ? Rule::Register : Rule::Undefined,
                    static_cast<qint64>(from));
            break;
        }
        case 0x0a: // DW_CFA_remember_state
            if (depth == kRememberedRows)
                return false;
            remembered[static_cast<std::size_t>(depth++)] = row;
            break;
        case 0x0b: // DW_CFA_restore_state
            if (depth == 0)
                return false;
            row = remembered[static_cast<std::size_t>(--depth)];
            break;
        case 0x0c: // DW_CFA_def_cfa
            defineCfa(in.uleb());
            row.cfaOffset = static_cast<qint64>(in.uleb());
            break;
        case 0x0d:
            defineCfa(in.uleb());
            break; // DW_CFA_def_cfa_register
        case 0x0e:
            row.cfaOffset = static_cast<qint64>(in.uleb());
            break; // DW_CFA_def_cfa_offset
        case 0x0f: // DW_CFA_def_cfa_expression
            in.skip(in.uleb());
            row.cfaUnsupported = true;
            break;
        case 0x10: // DW_CFA_expression
        case 0x16: { // DW_CFA_val_expression
            const quint64 reg = in.uleb();
            in.skip(in.uleb());
            setRule(reg, Rule::Unsupported, 0);
            break;
        }
        case 0x11: { // DW_CFA_offset_extended_sf
            const quint64 reg = in.uleb();
            setRule(reg, Rule::Offset, scaled(static_cast<quint64>(in.sleb()), entry.dataAlign));
            break;
        }
        case 0x12: // DW_CFA_def_cfa_sf
            defineCfa(in.uleb());
            row.cfaOffset = scaled(static_cast<quint64>(in.sleb()), entry.dataAlign);
            break;
        case 0x13:
            row.cfaOffset = scaled(static_cast<quint64>(in.sleb()), entry.dataAlign);
            break; // DW_CFA_def_cfa_offset_sf
        case 0x14: { // DW_CFA_val_offset
            const quint64 reg = in.uleb();
            setRule(reg, Rule::ValueOffset, scaled(in.uleb(), entry.dataAlign));
            break;
        }
        case 0x15: { // DW_CFA_val_offset_sf
            const quint64 reg = in.uleb();
            setRule(reg, Rule::ValueOffset,
                    scaled(static_cast<quint64>(in.sleb()), entry.dataAlign));
            break;
        }
#  if defined(Q_PROCESSOR_ARM_64)
        case 0x2d: // DW_CFA_AARCH64_negate_ra_state
            row.returnAddressSigned = !row.returnAddressSigned;
            break;
#  endif
        case 0x2e:
            in.uleb();
            break; // DW_CFA_GNU_args_size
        case 0x2f: { // DW_CFA_GNU_negative_offset_extended
            const quint64 reg = in.uleb();
            setRule(reg, Rule::Offset, scaled(quint64{ 0 } - in.uleb(), entry.dataAlign));
            break;
        }
        default:
            return false;
        }
    }
    return in.ok();
}

/// @brief Reads the CIE at @p cie into @p entry; @p high bounds the reads.
inline bool readCie(const unsigned char *cie, const unsigned char *high, Entry &entry)
{
    Reader in(cie, high);
    quint64 length = in.fixed(4);
    if (length == 0xffffffff)
        length = in.fixed(8);
    if (!in.ok() || length > static_cast<quint64>(high - in.at()))
        return false;
    const unsigned char *const end = in.at() + length;
    in = Reader(in.at(), end);
    if (in.fixed(4) != 0) // the CIE id, 0 in .eh_frame
        return false;
    const quint8 version = in.u8();
    if (version != 1 && version != 3)
        return false;
    std::array<char, 16> augmentation{ };
    std::size_t n = 0;
    for (char c = static_cast<char>(in.u8()); c != 0 && in.ok(); c = static_cast<char>(in.u8())) {
        if (n + 1 == augmentation.size())
            return false;
        augmentation[n++] = c;
    }
    if (augmentation[0] == 'e' && augmentation[1] == 'h')
        return false; // GCC 2's form
    entry.codeAlign = in.uleb();
    entry.dataAlign = in.sleb();
    // Checked before it is narrowed, so that a corrupt column can't wrap to a negative index.
    const quint64 returnAddress = version == 1 ? in.u8() : in.uleb();
    if (returnAddress >= static_cast<quint64>(kRegisters))
        return false;
    entry.returnAddress = static_cast<int>(returnAddress);
    if (augmentation[0] == 'z') {
        entry.augmentationData = true;
        const quint64 size = in.uleb();
        const unsigned char *const after =
                in.at() + std::min<quint64>(size, static_cast<quint64>(end - in.at()));
        for (std::size_t i = 1; i < n && in.ok(); ++i) {
            switch (augmentation[i]) {
            case 'L':
                in.u8();
                break;
            case 'P':
                in.pointer(in.u8(), 0, true);
                break;
            case 'R':
                entry.fdeEncoding = in.u8();
                break;
            case 'S':
                entry.signalFrame = true;
                break;
            default:
                i = n;
                break; // the rest are skipped by size
            }
        }
        in = Reader(after, end);
    } else if (n != 0) {
        return false;
    }
    entry.cieBegin = in.at();
    entry.cieEnd = end;
    return in.ok();
}

/// @brief Reads the FDE at @p fde, and its CIE, into @p entry.
inline bool readFde(const Module &module, quintptr fde, Entry &entry)
{
    const auto *const high = reinterpret_cast<const unsigned char *>(module.tablesHigh);
    if (fde < module.tablesLow || fde >= module.tablesHigh)
        return false;
    Reader in(reinterpret_cast<const unsigned char *>(fde), high);
    quint64 length = in.fixed(4);
    if (length == 0xffffffff)
        length = in.fixed(8);
    if (!in.ok() || length > static_cast<quint64>(high - in.at()))
        return false;
    const unsigned char *const end = in.at() + length;
    in = Reader(in.at(), end);
    const unsigned char *const idField = in.at();
    const quint64 cieOffset = in.fixed(4);
    const auto cie = reinterpret_cast<quintptr>(idField) - cieOffset;
    if (cieOffset == 0 || cie < module.tablesLow || cie >= module.tablesHigh
        || !readCie(reinterpret_cast<const unsigned char *>(cie), high, entry)) {
        return false;
    }
    entry.shift = module.shift;
    entry.pcBegin = in.pointer(entry.fdeEncoding) + absoluteShift(entry);
    entry.pcEnd = entry.pcBegin + in.pointer(entry.fdeEncoding & 0x0f);
    if (entry.augmentationData)
        in.skip(in.uleb()); // the FDE's own augmentation data
    entry.fdeBegin = in.at();
    entry.fdeEnd = end;
    return in.ok();
}

/// @brief The FDE for @p pc in @p module, from its `.eh_frame_hdr` table.
inline bool findFde(const Module &module, quintptr pc, Entry &entry)
{
    if (module.header == 0)
        return false;
    const auto *const header = reinterpret_cast<const unsigned char *>(module.header);
    Reader in(header, header + module.headerSize);
    if (in.u8() != 1)
        return false;
    const quint8 framesEncoding = in.u8();
    const quint8 countEncoding = in.u8();
    const quint8 tableEncoding = in.u8();
    in.pointer(framesEncoding, module.header);
    const quint64 count = in.pointer(countEncoding, module.header);
    if (!in.ok() || count == 0 || tableEncoding != (PeDataRelative | PeSdata4))
        return false;
    const unsigned char *const table = in.at();
    if (count > static_cast<quint64>(header + module.headerSize - table) / 8)
        return false;
    const auto at = [table, &module](quint64 i, int field) {
        qint32 value = 0;
        std::memcpy(&value, table + i * 8 + static_cast<quint64>(field) * 4, 4);
        return module.header + static_cast<quintptr>(static_cast<qint64>(value));
    };
    // The last entry that starts at or before pc.
    quint64 lo = 0;
    quint64 hi = count;
    while (hi - lo > 1) {
        const quint64 mid = lo + (hi - lo) / 2;
        if (at(mid, 0) <= pc) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    if (at(lo, 0) > pc || !readFde(module, at(lo, 1), entry))
        return false;
    return pc >= entry.pcBegin && pc < entry.pcEnd;
}

/// @brief A frame being unwound: its registers, and which of them are known.
struct Frame
{
    Registers regs; ///< Values, by DWARF number.
    std::array<bool, kRegisters> known{ }; ///< Whether each value is known.
};

/// @brief The word at @p address in @p stack into @p value; false outside the copy.
inline bool readStack(const StackCopy &stack, quintptr address, quintptr &value)
{
    if (address < stack.address || address - stack.address > stack.size
        || stack.size - (address - stack.address) < sizeof value || address % sizeof value != 0) {
        return false;
    }
    std::memcpy(&value, stack.bytes + (address - stack.address), sizeof value);
    return true;
}

/// @brief Whether stepping @p frame produced a caller, reached the bottom, or failed.
enum class Step { Caller, Bottom, Failed };

/// @brief Moves @p frame to its caller with the call-frame information in @p entry.
inline Step stepWithTables(const Entry &entry, quintptr lookup, const StackCopy &stack,
                           Frame &frame)
{
    Row initial;
    if (!execute(entry, entry.cieBegin, entry.cieEnd, 0, ~quintptr{ 0 }, initial, initial))
        return Step::Failed;
    Row row = initial;
    if (!execute(entry, entry.fdeBegin, entry.fdeEnd, entry.pcBegin, lookup, initial, row))
        return Step::Failed;
    if (row.cfaUnsupported || !frame.known[static_cast<std::size_t>(row.cfaRegister)])
        return Step::Failed;
    const quintptr cfa = frame.regs.values[static_cast<std::size_t>(row.cfaRegister)]
            + static_cast<quintptr>(row.cfaOffset);
    Frame caller = frame;
    for (std::size_t r = 0; r < static_cast<std::size_t>(kRegisters); ++r) {
        const Rule &rule = row.rules[r];
        switch (rule.kind) {
        case Rule::Same:
            break;
        case Rule::Undefined:
        case Rule::Unsupported:
            caller.known[r] = false;
            break;
        case Rule::Offset:
            caller.known[r] = readStack(stack, cfa + static_cast<quintptr>(rule.value),
                                        caller.regs.values[r]);
            break;
        case Rule::ValueOffset:
            caller.regs.values[r] = cfa + static_cast<quintptr>(rule.value);
            caller.known[r] = true;
            break;
        case Rule::Register:
            caller.regs.values[r] = frame.regs.values[static_cast<std::size_t>(rule.value)];
            caller.known[r] = frame.known[static_cast<std::size_t>(rule.value)];
            break;
        }
    }
    const auto ra = static_cast<std::size_t>(entry.returnAddress);
    if (row.rules[ra].kind == Rule::Undefined)
        return Step::Bottom; // the outermost frame says so (_start, clone)
    if (!caller.known[ra])
        return Step::Failed;
    const quintptr sp = frame.regs.values[static_cast<std::size_t>(kStackPointer)];
    quintptr pc = caller.regs.values[ra];
    if (row.returnAddressSigned)
        pc = stripSignature(pc);
    if (cfa < sp || (cfa == sp && pc == frame.regs.pc))
        return Step::Failed; // no progress: a loop
    caller.regs.values[static_cast<std::size_t>(kStackPointer)] = cfa;
    caller.known[static_cast<std::size_t>(kStackPointer)] = true;
    caller.regs.pc = pc;
    frame = caller;
    return Step::Caller;
}

/// @brief Moves @p frame to its caller by its frame pointer: a frame record of the saved
///        frame pointer and the return address, as Qt's JIT and most code lay it out.
inline bool stepWithFramePointer(const StackCopy &stack, Frame &frame)
{
    const auto fpIndex = static_cast<std::size_t>(kFramePointer);
    const auto spIndex = static_cast<std::size_t>(kStackPointer);
    if (!frame.known[fpIndex] || !frame.known[spIndex])
        return false;
    const quintptr fp = frame.regs.values[fpIndex];
    quintptr savedFp = 0;
    quintptr returnAddress = 0;
    if (fp < frame.regs.values[spIndex] || !readStack(stack, fp, savedFp)
        || !readStack(stack, fp + sizeof(quintptr), returnAddress) || returnAddress == 0) {
        return false;
    }
    // Only the frame and stack pointers are known in the caller: what code without tables
    // saved elsewhere can't be found.
    Frame caller;
    caller.regs.values[fpIndex] = savedFp;
    caller.known[fpIndex] = true;
    caller.regs.values[spIndex] = fp + 2 * sizeof(quintptr);
    caller.known[spIndex] = true;
    caller.regs.pc = stripSignature(returnAddress);
    frame = caller;
    return true;
}

/// @brief Why a walk ended.
enum class WalkEnd : quint8 {
    Bottom, ///< At the thread's outermost frame, whose tables say so.
    Full, ///< There was no room for more.
    Lost, ///< At a frame that can't be unwound.
};

/// @brief Unwinds from @p regs through @p stack into @p out, innermost first, at most
///        @p capacity return addresses (1 or more), and sets @p count.
/// @details Each frame is unwound with its module's `.eh_frame`; a frame with none (code made
///          at run time) by its frame pointer.
/// @param find Gives the Module whose code has an address, as a pointer, or nullptr.
/// @param interrupted Whether @p regs are of where the thread was interrupted, not of the
///        return from a call.
template <typename Find>
WalkEnd walk(const Registers &regs, const StackCopy &stack, const Find &find, quintptr *out,
             int capacity, int &count, bool interrupted = true)
{
    Frame frame;
    frame.regs = regs;
    frame.known.fill(true);
    out[0] = frame.regs.pc;
    count = 1;
    bool afterSignal = interrupted; // the pc is where it was, not a return address
    while (count < capacity) {
        // A return address is after its call: look up the call, unless the frame is
        // where the thread was, or the caller of a signal trampoline.
        const quintptr lookup = afterSignal ? frame.regs.pc : frame.regs.pc - 1;
        Entry entry;
        const Module *module = find(lookup);
        if (module != nullptr && module->unreadable)
            return WalkEnd::Lost;
        Step step = Step::Failed;
        if (module != nullptr && findFde(*module, lookup + module->shift, entry)) {
            step = stepWithTables(entry, lookup + module->shift, stack, frame);
            afterSignal = entry.signalFrame;
        }
        if (step == Step::Bottom)
            return WalkEnd::Bottom;
        if (step == Step::Failed) {
            if (!stepWithFramePointer(stack, frame))
                return WalkEnd::Lost;
            afterSignal = false;
        }
        if (frame.regs.pc == 0)
            return WalkEnd::Lost; // an overwritten frame, or one whose caller nothing says
        out[count++] = frame.regs.pc;
    }
    return WalkEnd::Full;
}

} // namespace Sonde::Detail::EhUnwind

// NOLINTEND(performance-no-int-to-ptr, cppcoreguidelines-pro-type-reinterpret-cast, cppcoreguidelines-pro-bounds-pointer-arithmetic, cppcoreguidelines-pro-bounds-constant-array-index, cppcoreguidelines-pro-bounds-avoid-unchecked-container-access, cppcoreguidelines-avoid-non-const-global-variables, hicpp-signed-bitwise, bugprone-signed-bitwise, readability-function-cognitive-complexity, readability-function-size)

#endif
