// Timing marks (design 0068). Each thread writes its marks into a ring of its own, so a
// writer never meets another writer: it claims its next slot, marks it odd while it writes
// and even when done (a seqlock), and never waits. A global counter numbers the marks, so
// a reader can put them in order and tell which it lost. The reader, on any other thread,
// copies a slot and keeps it only if the slot's sequence didn't change meanwhile. Every
// field is an atomic, read and written relaxed, so that the copy is well-defined.

#include <sonde/marks.h>

#include "marks_p.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#if defined(_WIN32)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <pthread.h>
#endif
#if defined(__linux__)
#  include <fstream>
#endif
#if defined(__APPLE__)
#  include <sys/sysctl.h>
#  include <sys/time.h>
#endif

namespace Sonde {
namespace {

constexpr std::size_t kNameWords = 4; ///< A name's room: 32 bytes.
constexpr std::size_t kIdWords = 5; ///< An id's room: 40 bytes.
constexpr std::size_t kDefaultCapacity =
        8192; ///< A thread's ring, unless setMarkCapacity() says otherwise.
constexpr std::size_t kMinimumCapacity = 64; ///< The smallest ring.
/// The largest ring SONDE_MARK_CAPACITY asks for: about 100 MB a thread (design 0166).
constexpr std::size_t kMaximumCapacity = 1048576; // 2^20
constexpr std::size_t kMaxThreadNames = 65536; ///< Older threads' names are forgotten.

/// @brief One mark's room in a ring. Every field is atomic: see the file's comment.
struct Slot
{
    std::atomic<std::uint64_t> seq{ 0 }; ///< Odd while written; 0 while never written.
    std::atomic<std::uint64_t> number{ 0 }; ///< The mark's number, from 1.
    std::atomic<std::int64_t> ns{ 0 }; ///< Its time.
    /// @brief The name's length (bits 0-7), the id's (8-15), whether either was cut (16),
    ///        and the thread's ordinal (32-63).
    std::atomic<std::uint64_t> meta{ 0 };
    std::array<std::atomic<std::uint64_t>, kNameWords> name{ }; ///< The name's bytes.
    std::array<std::atomic<std::uint64_t>, kIdWords> id{ }; ///< The id's bytes.
};

/// @brief A thread's marks. Rings are never freed; a ring whose thread ended is given to a
///        new thread that wants one of its size.
struct Ring
{
    /// @brief A ring of @p size slots.
    explicit Ring(std::size_t size) : capacity(size), slots(size) { }

    const std::size_t capacity; ///< How many marks it keeps.
    std::vector<Slot> slots; ///< The marks, written round and round; never resized.
    std::uint64_t written = 0; ///< How many marks it has had; only its thread touches it.
    std::uint32_t ordinal = 0; ///< The thread writing it now, for its name.
    std::atomic<bool> inUse{ true }; ///< False once its thread has ended.
};

/// @brief Every ring, the threads' names and the numbering. Never destroyed: a thread may
///        take a mark while the process exits.
struct MarkRegistry
{
    std::mutex mutex; ///< Guards rings, threadNames and nextOrdinal.
    std::vector<std::unique_ptr<Ring>> rings; ///< Only grows.
    std::map<std::uint32_t, std::string> threadNames; ///< By ordinal.
    std::uint32_t nextOrdinal = 1; ///< The next thread's ordinal.
    std::atomic<std::size_t> capacity{ kDefaultCapacity }; ///< For new rings.
    /// Whether setMarkCapacity() was called: SONDE_MARK_CAPACITY then counts for nothing.
    /// Set, and read with the capacity's store, under the mutex.
    bool capacitySet = false;
    std::atomic<std::uint64_t> last{ 0 }; ///< The last mark's number.
    bool marked = false; ///< Whether a thread has taken a mark.
    std::vector<std::function<void()>> whenMarked; ///< Called at the first mark.
};

/// @brief The registry of rings; leaked, so threads may mark during exit.
MarkRegistry &registry()
{
    // Leaked on purpose: see MarkRegistry.
    static auto *const r = new MarkRegistry; // NOLINT(cppcoreguidelines-owning-memory)
    return *r;
}

/// @brief Applies SONDE_MARK_CAPACITY, once, at the process's first ring, unless
///        setMarkCapacity() was called (design 0166).
void capacityFromEnvironment()
{
    // Without Qt, as the rest of this file: a process without Qt marks too.
    static const bool once = [] {
        // Read once, under the static's guard; Sonde sets no variable.
        const char *value = std::getenv("SONDE_MARK_CAPACITY"); // NOLINT(concurrency-mt-unsafe)
        if (value == nullptr || *value == '\0')
            return true;
        const std::optional<std::size_t> n = Detail::markCapacityFrom(value);
        if (!n) {
            // Nothing to do if stderr can't be written.
            static_cast<void>(std::fprintf(
                    stderr,
                    "Sonde: SONDE_MARK_CAPACITY=%s isn't a whole number from %zu to %zu: "
                    "it is ignored\n",
                    value, kMinimumCapacity, kMaximumCapacity));
            return true;
        }
        // Under the mutex, so that a setMarkCapacity() on another thread can't come between
        // the test and the store.
        MarkRegistry &r = registry();
        const std::scoped_lock lock(r.mutex);
        if (!r.capacitySet)
            r.capacity.store(*n, std::memory_order_relaxed);
        return true;
    }();
    static_cast<void>(once);
}

/// @brief The calling thread's ring, given back when the thread ends.
struct ThreadRing
{
    ThreadRing() = default;
    ThreadRing(const ThreadRing &) = delete;
    ThreadRing &operator=(const ThreadRing &) = delete;
    ~ThreadRing();

    Ring *ring = nullptr; ///< Null until the thread's first mark.
};

/// @brief This thread's ring, made at its first mark.
thread_local ThreadRing t_ring; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
/// @brief Set once this thread has given its ring back, as it ends: a mark taken later, by
///        a destructor that runs after t_ring's, is dropped. Another thread may have the ring
///        by then. Trivially destructible, so it is still there to read.
thread_local bool t_ended = false; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

ThreadRing::~ThreadRing()
{
    t_ended = true;
    if (ring != nullptr)
        ring->inUse.store(false, std::memory_order_release);
    ring = nullptr;
}
/// @brief The name setMarkThreadName() gave a thread that hasn't marked yet.
thread_local std::string
        t_pendingName; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

/// @brief The system's name for the calling thread, or "" if it has none.
std::string systemThreadName()
{
#if defined(_WIN32)
    PWSTR description = nullptr;
    std::string out;
    if (SUCCEEDED(GetThreadDescription(GetCurrentThread(), &description))
        && description != nullptr) {
        const int size =
                WideCharToMultiByte(CP_UTF8, 0, description, -1, nullptr, 0, nullptr, nullptr);
        if (size > 1) {
            out.resize(static_cast<std::size_t>(size));
            WideCharToMultiByte(CP_UTF8, 0, description, -1, out.data(), size, nullptr, nullptr);
            out.resize(static_cast<std::size_t>(size) - 1);
        }
        LocalFree(description);
    }
    return out;
#else
    std::array<char, 64> name{ };
    if (pthread_getname_np(pthread_self(), name.data(), name.size()) != 0)
        return { };
    return name.data();
#endif
}

/// @brief A ring of @p r's capacity for a new thread: one whose thread ended, else a new one;
///        null if there is no room for it. @p r's mutex is held.
Ring *takeRing(MarkRegistry &r)
{
    const std::size_t capacity = r.capacity.load(std::memory_order_relaxed);
    for (const auto &candidate : r.rings) {
        if (candidate->capacity == capacity && !candidate->inUse.load(std::memory_order_acquire)) {
            candidate->inUse.store(true, std::memory_order_relaxed);
            return candidate.get();
        }
    }
    // mark() is noexcept: a ring too large to make (setMarkCapacity() has no upper limit)
    // drops the thread's marks rather than end the process. Built without exceptions, as
    // threadport.cpp's guarded(), it can't be caught.
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
    try {
        auto made = std::make_unique<Ring>(capacity);
        r.rings.push_back(std::move(made));
    } catch (const std::exception &) {
        return nullptr;
    }
#else
    r.rings.push_back(std::make_unique<Ring>(capacity));
#endif
    return r.rings.back().get();
}

/// @brief The calling thread's ring, made or reused at its first mark; null once the
///        thread is ending.
Ring *threadRing()
{
    if (t_ended)
        return nullptr;
    if (t_ring.ring != nullptr)
        return t_ring.ring;
    capacityFromEnvironment();
    MarkRegistry &r = registry();
    std::vector<std::function<void()>> callbacks;
    std::unique_lock lock(r.mutex);
    Ring *ring = takeRing(r);
    if (ring == nullptr) {
        t_ended = true; // no room: this thread's marks are dropped
        return nullptr;
    }
    ring->ordinal = r.nextOrdinal++;
    std::string name = t_pendingName.empty() ? systemThreadName() : t_pendingName;
    if (name.empty())
        name = "thread-" + std::to_string(ring->ordinal);
    r.threadNames[ring->ordinal] = std::move(name);
    if (r.threadNames.size() > kMaxThreadNames) {
        // Forget the oldest names of threads that have ended: a thread still marking keeps
        // its name, however long it has run.
        std::vector<std::uint32_t> live;
        for (const auto &candidate : r.rings) {
            if (candidate->inUse.load(std::memory_order_relaxed))
                live.push_back(candidate->ordinal);
        }
        for (auto it = r.threadNames.begin();
             it != r.threadNames.end() && r.threadNames.size() > kMaxThreadNames;) {
            if (std::find(live.begin(), live.end(), it->first) == live.end()) {
                it = r.threadNames.erase(it);
            } else {
                ++it;
            }
        }
    }
    t_ring.ring = ring;
    if (!r.marked) {
        r.marked = true;
        callbacks.swap(r.whenMarked);
    }
    lock.unlock();
    for (const auto &callback : callbacks)
        callback();
    return ring;
}

/// @brief Stores @p text, cut to @p words words, into @p out; returns its stored length.
template <std::size_t N>
std::size_t store(std::array<std::atomic<std::uint64_t>, N> &out, std::string_view text)
{
    const std::size_t length = std::min(text.size(), N * sizeof(std::uint64_t));
    std::size_t at = 0;
    for (auto &stored : out) {
        std::uint64_t word = 0;
        if (at < length)
            std::memcpy(&word, text.substr(at).data(), std::min(sizeof(word), length - at));
        stored.store(word, std::memory_order_relaxed);
        at += sizeof(word);
    }
    return length;
}

/// @brief The first @p length bytes stored in @p in.
template <std::size_t N>
std::string load(const std::array<std::atomic<std::uint64_t>, N> &in, std::size_t length)
{
    std::string bytes(N * sizeof(std::uint64_t), '\0');
    std::size_t at = 0;
    for (const auto &stored : in) {
        const std::uint64_t word = stored.load(std::memory_order_relaxed);
        bytes.replace(
                at, sizeof(word), reinterpret_cast<const char *>(&word),
                sizeof(word)); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): bytes of a word
        at += sizeof(word);
    }
    bytes.resize(std::min(length, bytes.size()));
    return bytes;
}

/// @brief Writes a mark to this thread's ring.
void write(std::int64_t ns, std::string_view name, std::string_view id)
{
    Ring *const ring = threadRing();
    if (ring == nullptr)
        return;
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access): in range
    Slot &slot = ring->slots[ring->written % ring->capacity];
    ++ring->written;
    const std::uint64_t seq = slot.seq.load(std::memory_order_relaxed);
    slot.seq.store(seq + 1, std::memory_order_relaxed);
    // A reader that sees any of what follows sees the odd sequence too: this pairs with
    // the acquire fence in copy() (a seqlock's writer).
    std::atomic_thread_fence(std::memory_order_release);
    // The release also makes the odd sequence visible to a reader that sees this number.
    slot.number.store(registry().last.fetch_add(1, std::memory_order_acq_rel) + 1,
                      std::memory_order_relaxed);
    slot.ns.store(ns, std::memory_order_relaxed);
    const std::size_t nameLength = store(slot.name, name);
    const std::size_t idLength = store(slot.id, id);
    const bool cut = nameLength < name.size() || idLength < id.size();
    slot.meta.store(nameLength | (idLength << 8U) | (cut ? (1ULL << 16U) : 0)
                            | (std::uint64_t{ ring->ordinal } << 32U),
                    std::memory_order_relaxed);
    slot.seq.store(seq + 2, std::memory_order_release);
}

/// @brief Nanoseconds on the steady clock.
std::int64_t now()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
}

/// @brief A slot's mark, if it was steady while copied and numbered from @p from to
///        @p last.
struct Copy
{
    bool steady = false; ///< Whether nothing wrote the slot while it was copied.
    bool wanted = false; ///< Whether steady, and numbered in the range asked for.
    /// @brief If not steady: a number the mark being written has, or is above. A missing
    ///        number below it can't be this mark: it was lost.
    std::uint64_t atLeast = 0;
    std::uint64_t ordinal = 0; ///< The thread's ordinal.
    Detail::MarkRecord mark; ///< The mark, if wanted.
};

/// @brief A copy of @p slot's mark if it is numbered from @p from to @p last, checked
///        against its sequence; a slot being written is not steady. The number is checked
///        first, so that a mark that isn't wanted costs no copy of its text.
Copy copy(const Slot &slot, std::uint64_t from, std::uint64_t last)
{
    Copy out;
    const std::uint64_t before = slot.seq.load(std::memory_order_acquire);
    // A mark's number only grows as its slot is written again, so whatever this reads,
    // the mark being written, if any, has it or a higher one.
    out.mark.number = slot.number.load(std::memory_order_relaxed);
    if ((before & 1U) != 0) {
        out.atLeast = out.mark.number;
        return out;
    }
    if (before == 0 || out.mark.number < from || out.mark.number > last) {
        std::atomic_thread_fence(std::memory_order_acquire);
        out.steady = slot.seq.load(std::memory_order_relaxed) == before;
        out.atLeast = out.mark.number;
        return out; // never written, or not wanted
    }
    out.mark.ns = slot.ns.load(std::memory_order_relaxed);
    const std::uint64_t meta = slot.meta.load(std::memory_order_relaxed);
    out.mark.name = load(slot.name, meta & 0xffU);
    out.mark.id = load(slot.id, (meta >> 8U) & 0xffU);
    out.mark.cut = ((meta >> 16U) & 1U) != 0;
    out.ordinal = meta >> 32U;
    std::atomic_thread_fence(std::memory_order_acquire);
    out.steady = slot.seq.load(std::memory_order_relaxed) == before;
    out.wanted = out.steady;
    out.atLeast = out.mark.number;
    return out;
}

} // namespace

void mark(std::string_view name, std::string_view id) noexcept
{
    write(now(), name, id);
}

void mark(std::string_view name, std::uint64_t id) noexcept
{
    const std::int64_t ns = now();
    std::array<char, 24> text{ };
    const auto result = std::to_chars(text.data(), text.data() + text.size(), id);
    write(ns, name,
          std::string_view(text.data(), static_cast<std::size_t>(result.ptr - text.data())));
}

void setMarkCapacity(std::size_t marksPerThread)
{
    MarkRegistry &r = registry();
    const std::scoped_lock lock(r.mutex); // see capacityFromEnvironment()
    r.capacitySet = true;
    r.capacity.store(std::max(marksPerThread, kMinimumCapacity), std::memory_order_relaxed);
}

namespace Detail {

std::optional<std::size_t> markCapacityFrom(const char *value)
{
    if (value == nullptr)
        return std::nullopt;
    const char *end = value + std::strlen(value);
    std::size_t n = 0;
    const auto [at, error] = std::from_chars(value, end, n);
    if (value == end || error != std::errc() || at != end || n < kMinimumCapacity
        || n > kMaximumCapacity) {
        return std::nullopt;
    }
    return n;
}

std::size_t markCapacity()
{
    return registry().capacity.load(std::memory_order_relaxed);
}

MarkBatch readMarks(std::uint64_t from)
{
    MarkRegistry &r = registry();
    // Every mark numbered up to last has its slot odd or written: see write().
    const std::uint64_t last = r.last.load(std::memory_order_acquire);
    std::vector<Ring *> rings;
    {
        const std::scoped_lock lock(r.mutex);
        for (const auto &ring : r.rings)
            rings.push_back(ring.get());
    }

    std::map<std::uint64_t, std::pair<MarkRecord, std::uint64_t>> found; // by number
    std::vector<std::pair<const Slot *, std::uint64_t>> busy; // and the number it has, at least
    const auto take = [&](const Slot &slot) {
        Copy c = copy(slot, from, last);
        if (!c.steady) {
            busy.emplace_back(&slot, c.atLeast);
            return;
        }
        if (c.wanted)
            found.emplace(c.mark.number, std::make_pair(std::move(c.mark), c.ordinal));
    };
    for (const Ring *ring : rings) {
        for (const Slot &slot : ring->slots)
            take(slot);
    }

    // A slot being written is finished in a moment, unless its thread was preempted.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2);
    while (!busy.empty() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
        std::vector<std::pair<const Slot *, std::uint64_t>> again;
        again.swap(busy);
        for (const auto &slot : again)
            take(*slot.first);
    }

    MarkBatch out;
    out.last = last;
    out.complete = std::max(from, last + 1);
    if (!busy.empty()) {
        // Stop at the first number missing that may be a mark still being written: none
        // below what a slot being written has at least, which were lost.
        std::uint64_t floor = std::numeric_limits<std::uint64_t>::max();
        for (const auto &slot : busy)
            floor = std::min(floor, slot.second);
        for (std::uint64_t n = std::max(from, floor); n <= last; ++n) {
            if (found.count(n) == 0) {
                out.complete = n;
                break;
            }
        }
    }
    std::map<std::uint32_t, std::string> names;
    {
        const std::scoped_lock lock(r.mutex);
        names = r.threadNames;
    }
    for (auto &[number, entry] : found) {
        if (number >= out.complete)
            break;
        auto &[record, ordinal] = entry;
        const auto name = names.find(static_cast<std::uint32_t>(ordinal));
        record.thread = name != names.end() ? name->second : "thread-" + std::to_string(ordinal);
        out.marks.push_back(std::move(record));
    }
    return out;
}

void whenMarked(std::function<void()> callback)
{
    MarkRegistry &r = registry();
    std::unique_lock lock(r.mutex);
    if (!r.marked) {
        r.whenMarked.push_back(std::move(callback));
        return;
    }
    lock.unlock();
    callback();
}

void setMarkThreadName(const std::string &name)
{
    if (t_ended)
        return;
    // A thread that hasn't marked gets no ring here: it may never mark.
    t_pendingName = name;
    if (t_ring.ring == nullptr)
        return;
    MarkRegistry &r = registry();
    const std::scoped_lock lock(r.mutex);
    r.threadNames[t_ring.ring->ordinal] = name;
}

std::string callingThreadName()
{
    if (!t_pendingName.empty())
        return t_pendingName;
    return systemThreadName();
}

std::string markClock()
{
#if defined(__linux__)
    std::string boot;
    std::ifstream bootFile("/proc/sys/kernel/random/boot_id");
    std::getline(bootFile, boot);
    long long offsetNs = 0;
    std::ifstream offsets("/proc/self/timens_offsets");
    std::string clock;
    long long seconds = 0;
    long long nanoseconds = 0;
    while (offsets >> clock >> seconds >> nanoseconds) {
        if (clock == "monotonic" || clock == "1")
            offsetNs = seconds * 1000000000LL + nanoseconds;
    }
    return "linux boot=" + (boot.empty() ? std::string("unknown") : boot)
            + " timens=" + std::to_string(offsetNs);
#elif defined(__APPLE__)
    timeval boot{ };
    std::size_t size = sizeof(boot);
    std::array<int, 2> name{ CTL_KERN, KERN_BOOTTIME };
    if (sysctl(name.data(), 2, &boot, &size, nullptr, 0) != 0)
        return "macos boot=unknown";
    return "macos boot=" + std::to_string(boot.tv_sec * 1000LL + boot.tv_usec / 1000);
#elif defined(_WIN32)
    FILETIME ft{ };
    GetSystemTimeAsFileTime(&ft);
    const std::uint64_t ticks100ns = (std::uint64_t{ ft.dwHighDateTime } << 32U) | ft.dwLowDateTime;
    const std::uint64_t unixMs = ticks100ns / 10000ULL - 11644473600000ULL;
    return "windows boot=" + std::to_string(unixMs - GetTickCount64());
#else
    return "unknown";
#endif
}

} // namespace Detail
} // namespace Sonde
