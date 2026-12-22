#pragma once

/// @file ehunwind_p.h
/// @brief Private: unwinding a copy of a thread's stack with the modules' `.eh_frame`
///        tables, on Linux x86_64 and aarch64 (design 0093).

#include "ehframe_p.h"
#include "stackcapture_p.h"

#if defined(SONDE_EH_UNWIND)

namespace Sonde::Detail::EhUnwind {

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
