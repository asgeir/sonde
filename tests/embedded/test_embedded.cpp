// Sonde in code that isn't Qt (design 0068): an EmbeddedServer starts Qt and Sonde's server
// on a thread of its own, in a process whose main() never touched Qt, and stops them; it
// does nothing without a place to listen, and refuses in a process that used Qt first.
// ctest runs each test in a process of its own, as each needs a process to itself.

#include <sonde/embedded.h>
#include <sonde/marks.h>
#include <sonde/threadport.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QThread>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <string>
#include <thread>

namespace {

/// @brief A local socket name of this test's own.
std::string socketName(const char *test)
{
    return std::string("sonde-embedded-") + test + "-"
            + std::to_string(QCoreApplication::applicationPid());
}

/// @brief Runs `sonde --local NAME ARGS` and returns its exit status.
int sonde(const std::string &name, const std::string &args)
{
    const std::string command = std::string("\"") + SONDE_CLI + "\" --local " + name + " " + args
#if defined(_WIN32)
            + " > NUL";
#else
            + " > /dev/null";
#endif
    // NOLINTNEXTLINE(concurrency-mt-unsafe, cert-env33-c, bugprone-command-processor): the CLI
    return std::system(command.c_str());
}

TEST(Embedded, RunsOnAThreadOfItsOwnAndStops)
{
    const std::string name = socketName("runs");
    // A port made before Sonde starts doesn't touch Qt (design 0068), so Qt is Sonde's.
    Sonde::ThreadPort port("main-loop");
    port.addObject({ "Loop", "loop", [] { return Sonde::Values{ { "ticks", 7 } }; }, { } });

    // A port on another thread pumps all along, as Qt starts and stops: it must learn that
    // Qt runs without reading Qt's own pointer to the application as Qt writes it.
    std::atomic<bool> working{ true };
    std::thread worker([&] {
        Sonde::ThreadPort workerPort("worker-loop");
        while (working.load()) {
            workerPort.pump();
            std::this_thread::sleep_for(std::chrono::microseconds(100));
        }
    });

    Sonde::EmbeddedServer server("embedded-test", "1.0");
    server.setLocalName(name);
    ASSERT_TRUE(server.start()) << server.lastError();
    EXPECT_TRUE(server.isRunning());

    // The call is answered while this thread pumps its port, as a loop would.
    std::atomic<int> status{ -1 };
    std::thread call([&] { status.store(sonde(name, R"(object_inspect '{"object":"loop"}')")); });
    while (call.joinable()) {
        port.pump();
        if (status.load() != -1) {
            call.join();
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    EXPECT_EQ(status.load(), 0);

    Sonde::mark("test.mark", "1");
    EXPECT_EQ(sonde(name, "marks"), 0);

    server.stop();
    working = false;
    worker.join();
    EXPECT_FALSE(server.isRunning());
    EXPECT_NE(sonde(name, "object_tree"), 0) << "still listening after stop()";

    // Qt stays with the thread it ran on: a process starts Sonde once, and says so.
    Sonde::EmbeddedServer again("embedded-test", "1.0");
    again.setLocalName(name);
    EXPECT_FALSE(again.start());
    EXPECT_NE(again.lastError().find("starts once per process"), std::string::npos)
            << again.lastError();
}

TEST(Embedded, DoesNothingWithoutAPlaceToListen)
{
#if defined(_WIN32)
    _putenv_s("SONDE_LOCAL", "");
    _putenv_s("SONDE_HTTP", "");
#else
    unsetenv("SONDE_LOCAL"); // NOLINT(concurrency-mt-unsafe)
    unsetenv("SONDE_HTTP"); // NOLINT(concurrency-mt-unsafe)
#endif
    Sonde::EmbeddedServer server("embedded-test", "1.0");
    EXPECT_TRUE(server.start());
    EXPECT_FALSE(server.isRunning());
    EXPECT_EQ(QCoreApplication::instance(), nullptr);
}

TEST(Embedded, RefusesInAQtApplication)
{
    int argc = 1;
    char arg0[] = "test"; // NOLINT(*-avoid-c-arrays)
    char *argv[] = { arg0, nullptr }; // NOLINT(*-avoid-c-arrays)
    const QCoreApplication app(argc, argv);
    Sonde::EmbeddedServer server("embedded-test", "1.0");
    server.setLocalName(socketName("refuses"));
    EXPECT_FALSE(server.start());
    EXPECT_NE(server.lastError().find("Qt application"), std::string::npos) << server.lastError();
}

TEST(Embedded, RefusesWhenQtWasUsedOnAnotherThreadFirst)
{
    QThread::currentThread(); // this thread meets Qt first: Qt takes it as its main one
    Sonde::EmbeddedServer server("embedded-test", "1.0");
    server.setLocalName(socketName("qt-first"));
    EXPECT_FALSE(server.start());
    EXPECT_NE(server.lastError().find("start Sonde first"), std::string::npos)
            << server.lastError();
    EXPECT_FALSE(server.isRunning());
}

} // namespace
