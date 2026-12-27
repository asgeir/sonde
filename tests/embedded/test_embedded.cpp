// Sonde in code that isn't Qt (design 0068): an EmbeddedServer starts Qt and Sonde's server
// on a thread of its own, in a process whose main() never touched Qt, and stops them; it
// does nothing without a place to listen, and refuses in a process that used Qt first.
// ctest runs each test in a process of its own, as each needs a process to itself.

#include <sonde/embedded.h>
#include <sonde/log.h>
#include <sonde/marks.h>
#include <sonde/threadport.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QThread>

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <cstdio>
#include <chrono>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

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

/// @brief Runs `sonde --local NAME ARGS` and returns what it prints.
std::string sondeOutput(const std::string &name, const std::string &args)
{
    const std::string command = std::string("\"") + SONDE_CLI + "\" --local " + name + " " + args;
#if defined(_WIN32)
    FILE *pipe = _popen(command.c_str(), "r"); // NOLINT(bugprone-command-processor): the CLI
#else
    // NOLINTNEXTLINE(cert-env33-c, bugprone-command-processor): the CLI
    FILE *pipe = popen(command.c_str(), "r");
#endif
    if (pipe == nullptr)
        return { };
    std::string out;
    std::array<char, 4096> buffer{ };
    while (std::fgets(buffer.data(), static_cast<int>(buffer.size()), pipe) != nullptr)
        out += buffer.data();
#if defined(_WIN32)
    _pclose(pipe);
#else
    pclose(pipe);
#endif
    return out;
}

TEST(Embedded, GivesItsInstructionsAndItsLog)
{
    const std::string name = socketName("log");
    Sonde::log(Sonde::LogLevel::Notice, "service", "started before Sonde");
    Sonde::EmbeddedServer server("embedded-test", "1.0");
    server.setLocalName(name);
    server.setInstructions("The endpoints table is the object called endpoints.");
    ASSERT_TRUE(server.start()) << server.lastError();

    const std::string described = sondeOutput(name, "describe");
    EXPECT_NE(described.find("The endpoints table is the object called endpoints."),
              std::string::npos)
            << described;
    const std::string events = sondeOutput(name, R"(event_read '{"contains":"started before"}')");
    EXPECT_NE(events.find("started before Sonde"), std::string::npos) << events;
    server.stop();
}

TEST(Embedded, AppInfoSaysWhichCopyItIs)
{
    // Without Sonde::Gui (design 0156): what `sonde start` and `sonde status` ask for.
    const std::string name = socketName("info");
    Sonde::EmbeddedServer server("embedded-test", "1.0");
    server.setLocalName(name);
    ASSERT_TRUE(server.start()) << server.lastError();

    const std::string info = sondeOutput(name, "call app_info --json");
    EXPECT_NE(info.find("\"applicationName\":\"embedded-test\""), std::string::npos) << info;
    EXPECT_NE(info.find("\"pid\":" + std::to_string(QCoreApplication::applicationPid())),
              std::string::npos)
            << info;
    // The socket's server name: its full path on Unix.
    EXPECT_NE(info.find(name + "\"}"), std::string::npos) << info;
    EXPECT_NE(info.find("\"executable\":"), std::string::npos) << info;
    EXPECT_EQ(info.find("\"screens\""), std::string::npos) << info;
    server.stop();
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

/// @brief An event a Surface took, and the frame (pump) it came in.
struct Took
{
    int frame = 0; ///< The pump it came in.
    Sonde::InputEvent event; ///< The event.
};

/// @brief Runs `sonde --local NAME ARGS` on another thread while this one pumps @p port once
///        a frame, counting frames in @p frame, as a game loop would; returns what it prints.
std::string callWhilePumping(Sonde::ThreadPort &port, int &frame, const std::string &name,
                             const std::string &args)
{
    std::atomic<bool> done{ false };
    std::string out;
    std::thread call([&] {
        out = sondeOutput(name, args);
        done.store(true);
    });
    while (!done.load()) {
        ++frame;
        port.pump();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    call.join();
    return out;
}

TEST(Embedded, ASurfaceTakesInputOneEventAFrame)
{
    // Design 0158: a window the application draws itself, such as a game's SDL window.
    const std::string name = socketName("surface");
    Sonde::ThreadPort port("game-loop");
    int frame = 0;
    std::vector<Took> took;
    Sonde::Surface surface;
    surface.name = "main";
    surface.size = [] { return Sonde::SurfaceSize{ 320, 200, 2 }; };
    surface.input = [&](const Sonde::InputEvent &e) {
        took.push_back({ frame, e });
        return e.kind != Sonde::InputEvent::Kind::Wheel; // it doesn't scroll
    };
    // World cells, 4 pixels each, drawn from (8, 4); and a button of the game's own UI.
    surface.spaces = { { "world", [](double x, double y) {
                            return Sonde::SurfacePoint{ 8 + x * 4, 4 + y * 4 };
                        } } };
    surface.places = [] {
        return std::vector<Sonde::SurfacePlace>{ { "start", 100, 150, 60, 20 } };
    };
    port.addSurface(surface);

    Sonde::EmbeddedServer server("embedded-test", "1.0");
    server.setLocalName(name);
    ASSERT_TRUE(server.start()) << server.lastError();
    using Kind = Sonde::InputEvent::Kind;

    const std::string windows = callWhilePumping(port, frame, name, "window_list");
    EXPECT_NE(windows.find("'main' (thread game-loop): 320 × 200 logical pixels, device pixel "
                           "ratio 2"),
              std::string::npos)
            << windows;
    EXPECT_NE(windows.find(R"(spaces ("space"): 'world')"), std::string::npos) << windows;
    EXPECT_NE(windows.find(R"(places ("object"): 'start' (100, 150) 60 × 20)"), std::string::npos)
            << windows;

    // A click held for 3 frames: a move, then the press, then the release 3 frames later.
    std::string out = callWhilePumping(
            port, frame, name, R"(input_click '{"x":10,"y":20,"frames":3,"modifiers":["shift"]}')");
    EXPECT_NE(out.find("The application took each"), std::string::npos) << out;
    ASSERT_EQ(took.size(), 3U) << out;
    EXPECT_EQ(took.at(0).event.kind, Kind::Move);
    EXPECT_EQ(took.at(1).event.kind, Kind::Press);
    EXPECT_EQ(took.at(2).event.kind, Kind::Release);
    EXPECT_EQ(took.at(1).frame, took.at(0).frame + 1);
    EXPECT_EQ(took.at(2).frame, took.at(1).frame + 3);
    EXPECT_EQ(took.at(1).event.button, 1);
    EXPECT_EQ(took.at(1).event.clicks, 1);
    EXPECT_DOUBLE_EQ(took.at(2).event.x, 10);
    EXPECT_DOUBLE_EQ(took.at(2).event.y, 20);
    EXPECT_TRUE(took.at(1).event.shift);

    // A drag: the button stays down through the moves, one a frame.
    took.clear();
    out = callWhilePumping(
            port, frame, name,
            R"(input_drag '{"x":10,"y":20,"toX":30,"toY":40,"steps":2,"button":"right"}')");
    ASSERT_EQ(took.size(), 5U) << out;
    EXPECT_EQ(took.at(1).event.kind, Kind::Press);
    EXPECT_EQ(took.at(2).event.kind, Kind::Move);
    EXPECT_EQ(took.at(2).event.button, 3);
    EXPECT_DOUBLE_EQ(took.at(2).event.x, 20);
    EXPECT_EQ(took.at(4).event.kind, Kind::Release);
    EXPECT_DOUBLE_EQ(took.at(4).event.y, 40);
    for (std::size_t i = 1; i < took.size(); ++i)
        EXPECT_EQ(took.at(i).frame, took.at(i - 1).frame + 1) << i;

    // The guide's example (without-qt.md, "Input for a window you draw"), word for word.
    out = callWhilePumping(
            port, frame, name,
            R"(input_drag '{"x":100,"y":80,"toX":300,"toY":80,"steps":20,"frames":5}')");
    EXPECT_EQ(out,
              "Dragged at (100, 80) to (300, 80) in surface 'main': 23 events over 27 pumps of "
              "its thread. The application took each. Sonde can't see where in the "
              "application an event went: check its effect in the surface's port objects.\n");

    // A wheel the application doesn't take is said, and turns away for a scroll up.
    took.clear();
    out = callWhilePumping(port, frame, name, R"(input_scroll '{"x":5,"y":5,"deltaY":-2}')");
    EXPECT_NE(out.find("didn't take: wheel"), std::string::npos) << out;
    ASSERT_EQ(took.size(), 2U) << out;
    EXPECT_DOUBLE_EQ(took.at(1).event.deltaY, 2);

    // A chord: its modifier down first and up last, one key event a frame.
    took.clear();
    out = callWhilePumping(port, frame, name, R"(input_keys '{"keys":"Ctrl+s"}')");
    EXPECT_NE(out.find("Pressed 'Ctrl+s' in surface 'main': 4 events over 4 pumps"),
              std::string::npos)
            << out;
    ASSERT_EQ(took.size(), 4U) << out;
    EXPECT_EQ(took.at(0).event.kind, Kind::KeyDown);
    EXPECT_EQ(took.at(0).event.key, "Left Ctrl"); // as SDL names it
    EXPECT_EQ(took.at(1).event.key, "S");
    EXPECT_EQ(took.at(2).event.kind, Kind::KeyUp);
    EXPECT_EQ(took.at(2).event.key, "S");
    EXPECT_EQ(took.at(3).event.key, "Left Ctrl");
    for (std::size_t i = 0; i < took.size(); ++i) {
        EXPECT_TRUE(took.at(i).event.control) << i;
        if (i > 0) { // braced: EXPECT_EQ is an if-else, and GCC warns
            EXPECT_EQ(took.at(i).frame, took.at(i - 1).frame + 1) << i;
        }
    }

    // A key held for 5 frames, under the name SDL_GetKeyFromName() takes.
    took.clear();
    out = callWhilePumping(port, frame, name, R"(input_keys '{"keys":"esc","frames":5}')");
    ASSERT_EQ(took.size(), 2U) << out;
    EXPECT_EQ(took.at(0).event.key, "Escape");
    EXPECT_EQ(took.at(1).frame, took.at(0).frame + 5);

    // Text, with Return pressed for a newline.
    took.clear();
    out = callWhilePumping(port, frame, name, R"(input_text '{"text":"hi
yo"}')");
    ASSERT_EQ(took.size(), 4U) << out;
    EXPECT_EQ(took.at(0).event.kind, Kind::Text);
    EXPECT_EQ(took.at(0).event.text, "hi");
    EXPECT_EQ(took.at(1).event.kind, Kind::KeyDown);
    EXPECT_EQ(took.at(1).event.key, "Return");
    EXPECT_EQ(took.at(3).event.text, "yo");

    // A modifier that isn't one delivers nothing.
    took.clear();
    out = callWhilePumping(port, frame, name, R"(input_keys '{"keys":"Hyper+A"}')");
    EXPECT_NE(out.find("Unknown modifier 'Hyper'"), std::string::npos) << out;
    EXPECT_TRUE(took.empty());

    // A world cell, wherever the world is drawn.
    took.clear();
    out = callWhilePumping(port, frame, name, R"(input_click '{"x":10,"y":5,"space":"world"}')");
    EXPECT_NE(out.find("Clicked at (10, 5) of space 'world', which was (48, 24) in surface"),
              std::string::npos)
            << out;
    ASSERT_EQ(took.size(), 3U) << out;
    EXPECT_DOUBLE_EQ(took.at(1).event.x, 48);
    EXPECT_DOUBLE_EQ(took.at(1).event.y, 24);

    // The guide's examples (without-qt.md, "Aiming in the game's own terms"), word for word.
    EXPECT_EQ(windows,
              "Surfaces, which input_* aim at in logical pixels, in a space, or at a "
              "place:\n'main' (thread game-loop): 320 × 200 logical pixels, device pixel "
              "ratio 2\n  spaces (\"space\"): 'world'\n  places (\"object\"): 'start' "
              "(100, 150) 60 × 20\n");
    EXPECT_EQ(out,
              "Clicked at (10, 5) of space 'world', which was (48, 24) in surface 'main': 3 "
              "events over 3 pumps of its thread. The application took each. Sonde can't "
              "see where in the application an event went: check its effect in the "
              "surface's port objects.\n");

    // A place's middle.
    took.clear();
    out = callWhilePumping(port, frame, name, R"(input_click '{"object":"start"}')");
    EXPECT_NE(out.find("Clicked at 'start', at (130, 160) in surface"), std::string::npos) << out;
    ASSERT_EQ(took.size(), 3U) << out;
    EXPECT_DOUBLE_EQ(took.at(2).event.x, 130);

    // From a place to a world cell, in a straight line on the surface.
    took.clear();
    out = callWhilePumping(
            port, frame, name,
            R"(input_drag '{"object":"start","toX":20,"toY":10,"space":"world","steps":2}')");
    ASSERT_EQ(took.size(), 5U) << out;
    EXPECT_DOUBLE_EQ(took.at(1).event.x, 130); // the press
    EXPECT_DOUBLE_EQ(took.at(2).event.x, 109); // halfway to (88, 44)
    EXPECT_DOUBLE_EQ(took.at(2).event.y, 102);
    EXPECT_DOUBLE_EQ(took.at(4).event.x, 88); // the release
    EXPECT_DOUBLE_EQ(took.at(4).event.y, 44);

    // Names that aren't there, and a cell off the surface, deliver nothing.
    took.clear();
    out = callWhilePumping(port, frame, name, R"(input_click '{"object":"stop"}')");
    EXPECT_NE(out.find("No place 'stop' on the surface: it names 'start'"), std::string::npos)
            << out;
    out = callWhilePumping(port, frame, name, R"(input_click '{"x":1,"y":1,"space":"screen"}')");
    EXPECT_NE(out.find("No space 'screen': the surface has 'world'"), std::string::npos) << out;
    out = callWhilePumping(port, frame, name, R"(input_click '{"x":100,"y":5,"space":"world"}')");
    EXPECT_NE(out.find("The point (408, 24) is outside the surface"), std::string::npos) << out;
    EXPECT_TRUE(took.empty());

    // A point outside the surface delivers nothing.
    took.clear();
    out = callWhilePumping(port, frame, name, R"(input_click '{"x":320,"y":20}')");
    EXPECT_NE(out.find("outside the surface, which is 320 × 200"), std::string::npos) << out;
    EXPECT_TRUE(took.empty());

    // A surface removed is gone from the tools.
    port.removeSurface("main");
    out = callWhilePumping(port, frame, name, R"(input_move '{"x":1,"y":1}')");
    EXPECT_NE(out.find("shows no surface"), std::string::npos) << out;
    EXPECT_TRUE(took.empty());
    server.stop();
}

TEST(Embedded, ASurfaceWhoseThreadStopsGetsNoMoreEvents)
{
    // A loop that stops pumping halfway through a click: the call fails after the time
    // limit, saying so, and the rest of the click never arrives, even when it pumps again.
    const std::string name = socketName("stalled");
    Sonde::ThreadPort port("game-loop");
    std::vector<Sonde::InputEvent> took;
    Sonde::Surface surface;
    surface.name = "main";
    surface.size = [] { return Sonde::SurfaceSize{ 320, 200, 1 }; };
    surface.input = [&](const Sonde::InputEvent &e) {
        took.push_back(e);
        return true;
    };
    port.addSurface(surface);
    Sonde::EmbeddedServer server("embedded-test", "1.0");
    server.setLocalName(name);
    ASSERT_TRUE(server.start()) << server.lastError();

    std::atomic<bool> done{ false };
    std::string out;
    std::thread call([&] {
        out = sondeOutput(name, R"(input_click '{"x":10,"y":20}')");
        done.store(true);
    });
    while (took.empty()) {
        port.pump();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    call.join(); // without a pump: the call gives up
    EXPECT_TRUE(done.load());
    EXPECT_NE(out.find("didn't pump its port within 5.0 s, after 1 of the events"),
              std::string::npos)
            << out;
    for (int i = 0; i < 10; ++i)
        port.pump();
    EXPECT_EQ(took.size(), 1U);
    server.stop();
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
