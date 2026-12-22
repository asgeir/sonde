/// @file ehunwind.cpp
/// @brief Private: Sonde::Detail::EhUnwind, unwinding a copy of a stack with `.eh_frame`
///        (design 0093).

#include "ehunwind_p.h"

#if defined(SONDE_EH_UNWIND)

#  include <link.h>

#  include <algorithm>
#  include <mutex>
#  include <vector>

// This code reads unwind tables and a stack copy by address: these checks don't fit it.
// NOLINTBEGIN(performance-no-int-to-ptr, cppcoreguidelines-pro-type-reinterpret-cast, cppcoreguidelines-pro-bounds-pointer-arithmetic, cppcoreguidelines-pro-bounds-constant-array-index, cppcoreguidelines-pro-bounds-avoid-unchecked-container-access, cppcoreguidelines-avoid-non-const-global-variables, hicpp-signed-bitwise, bugprone-signed-bitwise, readability-function-cognitive-complexity, readability-function-size)

namespace Sonde::Detail::EhUnwind {

namespace {

/// @brief The loaded modules, by address; refreshed when the loader's counters move.
class Modules
{
public:
    /// @brief Brings the list up to date, given the loader's counters @p adds and @p subs.
    ///        Call it while holding the loader's lock (inside dl_iterate_phdr()).
    void refresh(unsigned long long adds, unsigned long long subs)
    {
        if (m_valid && adds == m_adds && subs == m_subs)
            return;
        m_modules.clear();
        dl_iterate_phdr(&Modules::add, &m_modules);
        std::sort(m_modules.begin(), m_modules.end(),
                  [](const Module &a, const Module &b) { return a.low < b.low; });
        m_adds = adds;
        m_subs = subs;
        m_valid = true;
    }
    /// @brief Forgets the list, for a loader too old to give its counters.
    void invalidate() { m_valid = false; }

    /// @brief The module whose code contains @p pc, or nullptr.
    const Module *find(quintptr pc) const
    {
        auto it = std::upper_bound(m_modules.cbegin(), m_modules.cend(), pc,
                                   [](quintptr p, const Module &m) { return p < m.low; });
        if (it == m_modules.cbegin())
            return nullptr;
        --it;
        return pc < it->high ? &*it : nullptr;
    }

private:
    /// @brief dl_iterate_phdr()'s callback: adds each executable segment of a module.
    static int add(dl_phdr_info *info, std::size_t /*size*/, void *data)
    {
        auto *modules = static_cast<std::vector<Module> *>(data);
        Module module;
        for (int i = 0; i < info->dlpi_phnum; ++i) {
            const ElfW(Phdr) &ph = info->dlpi_phdr[i];
            if (ph.p_type == PT_GNU_EH_FRAME) {
                module.header = info->dlpi_addr + ph.p_vaddr;
                module.headerSize = ph.p_memsz;
            }
        }
        for (int i = 0; i < info->dlpi_phnum; ++i) {
            const ElfW(Phdr) &ph = info->dlpi_phdr[i];
            const quintptr low = info->dlpi_addr + ph.p_vaddr;
            if (ph.p_type == PT_LOAD && module.header >= low && module.header < low + ph.p_memsz) {
                module.tablesLow = low;
                module.tablesHigh = low + ph.p_memsz;
            }
        }
        if (module.tablesHigh == 0)
            module.header = 0;
        for (int i = 0; i < info->dlpi_phnum; ++i) {
            const ElfW(Phdr) &ph = info->dlpi_phdr[i];
            if (ph.p_type == PT_LOAD && (ph.p_flags & PF_X) != 0) {
                module.low = info->dlpi_addr + ph.p_vaddr;
                module.high = module.low + ph.p_memsz;
                modules->push_back(module);
            }
        }
        return 0;
    }

    std::vector<Module> m_modules; ///< Sorted by low.
    unsigned long long m_adds = 0; ///< The loader's counters when the list was made.
    unsigned long long m_subs = 0; ///< As m_adds.
    bool m_valid = false; ///< The list was made at all.
};

/// @brief The state shared by unwind() and its dl_iterate_phdr() callback.
struct Request
{
    const Registers *regs = nullptr; ///< As unwind() takes them.
    const StackCopy *stack = nullptr; ///< As unwind() takes it.
    RawStack *out = nullptr; ///< As unwind() takes it.
    bool walked = false; ///< The walk has run.
};

std::mutex g_modulesMutex; // NOLINT: guards g_modules
Modules g_modules; // NOLINT: the module list, kept between samples

/// @brief dl_iterate_phdr()'s callback for the first module: with the loader's lock held,
///        so that no module is unloaded while its tables are read, brings the module list
///        up to date and unwinds.
int walkWithLoaderLocked(
        dl_phdr_info *info, // NOLINT(misc-const-correctness): dl_iterate_phdr's type
        std::size_t size, void *data)
{
    auto *walk = static_cast<Request *>(data);
    if (walk->walked)
        return 1;
    walk->walked = true;
    const std::scoped_lock lock(g_modulesMutex);
    if (size >= offsetof(dl_phdr_info, dlpi_subs) + sizeof info->dlpi_subs) {
        g_modules.refresh(info->dlpi_adds, info->dlpi_subs);
    } else {
        g_modules.invalidate(); // no counters: list the modules every time
        g_modules.refresh(0, 0);
    }
    EhUnwind::walk(
            *walk->regs, *walk->stack, [](quintptr pc) { return g_modules.find(pc); },
            walk->out->pcs.data(), RawStack::kCapacity, walk->out->count);
    return 1;
}

} // namespace

void unwind(const Registers &regs, const StackCopy &stack, RawStack &out)
{
    out.count = 0;
    out.linkRegisterIndex = -1;
    Request walk{ &regs, &stack, &out, false };
    dl_iterate_phdr(walkWithLoaderLocked, &walk);
}

} // namespace Sonde::Detail::EhUnwind

// NOLINTEND(performance-no-int-to-ptr, cppcoreguidelines-pro-type-reinterpret-cast, cppcoreguidelines-pro-bounds-pointer-arithmetic, cppcoreguidelines-pro-bounds-constant-array-index, cppcoreguidelines-pro-bounds-avoid-unchecked-container-access, cppcoreguidelines-avoid-non-const-global-variables, hicpp-signed-bitwise, bugprone-signed-bitwise, readability-function-cognitive-complexity, readability-function-size)

#endif
