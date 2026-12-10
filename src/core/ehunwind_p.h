#pragma once

/// @file ehunwind_p.h
/// @brief Private: unwinding a copy of a thread's stack with the modules' `.eh_frame`
///        tables, on Linux x86_64 and aarch64 (design 0093).

#include "stackcapture_p.h"

#include <QtCore/QtGlobal>

#include <array>
#include <cstddef>

#if defined(Q_OS_LINUX) && (defined(Q_PROCESSOR_X86_64) || defined(Q_PROCESSOR_ARM_64))
/// @brief Defined where Sonde unwinds a copy of the stack on Linux (design 0093).
#  define SONDE_EH_UNWIND 1
#endif

#if defined(SONDE_EH_UNWIND)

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

/// @brief The return addresses of the stack that @p regs and @p stack describe, innermost
///        first, into @p out. Reads nothing of the thread's own memory but the modules'
///        unwind tables, which it reads while holding the loader's lock: call it while the
///        thread runs, never in a signal handler. Allocates.
/// @details Each frame is unwound with its module's `.eh_frame`, found through
///          `.eh_frame_hdr`; a frame with none (code made at run time) by its frame pointer.
///          The sample ends at the first frame neither can unwind, or that would read
///          outside @p stack.
SONDE_CORE_EXPORT void unwind(const Registers &regs, const StackCopy &stack, RawStack &out);

} // namespace Sonde::Detail::EhUnwind

#endif
