/// @file freeze.cpp
/// @brief A thread blocked on purpose by app_freeze (design 0063).

#include "freeze_p.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QThread>

#include <atomic>
#include <thread>

namespace Sonde::Detail {

namespace {

/// @brief app_freeze blocks the main thread now.
std::atomic<bool> &mainFrozen()
{
    static std::atomic<bool> frozen{ false };
    return frozen;
}

/// @brief Times app_freeze has started to block the main thread.
std::atomic<std::uint64_t> &mainFreezes()
{
    static std::atomic<std::uint64_t> freezes{ 0 };
    return freezes;
}

} // namespace

void freezeFor(std::chrono::milliseconds duration)
{
    const auto *app = QCoreApplication::instance();
    const bool main = app && QThread::currentThread() == app->thread();
    if (main) {
        mainFreezes().fetch_add(1);
        mainFrozen().store(true);
    }
    // A wait, as on a lock or a slow call: no CPU, and the samples show this function on top.
    std::this_thread::sleep_until(std::chrono::steady_clock::now() + duration);
    if (main)
        mainFrozen().store(false);
}

void freezeMainThreadUntilForTest(const std::function<bool()> &done,
                                  std::chrono::milliseconds limit)
{
    mainFreezes().fetch_add(1);
    mainFrozen().store(true);
    const auto end = std::chrono::steady_clock::now() + limit;
    while (std::chrono::steady_clock::now() < end && !done())
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    mainFrozen().store(false);
}

bool mainThreadFrozen()
{
    return mainFrozen().load();
}

std::uint64_t mainThreadFreezes()
{
    return mainFreezes().load();
}

} // namespace Sonde::Detail
