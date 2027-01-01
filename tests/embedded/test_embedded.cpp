// Sonde in code that isn't Qt (design 0068): an EmbeddedServer starts Qt and Sonde's server
// on a thread of its own, in a process whose main() never touched Qt, and stops them; it
// does nothing without a place to listen, and refuses in a process that used Qt first.
// ctest runs each test in a process of its own, as each needs a process to itself.

#include <sonde/embedded.h>
#include <sonde/log.h>
#include <sonde/marks.h>
#include <sonde/threadport.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QThread>
#include <QtCore/QtEndian>

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <cstdio>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <regex>
#include <functional>
#include <iterator>
#include <string>
#include <stdexcept>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#  include <sys/wait.h>
#endif

// The no-rtti CI job builds everything without exceptions: there is nothing to throw, and
// Sonde catches nothing (design 0102).
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
#  define SONDE_TEST_EXCEPTIONS 1
#else
#  define SONDE_TEST_EXCEPTIONS 0
#endif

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

/// @brief Runs `sonde --local NAME ARGS` and returns what it prints; its exit status in
///        @p status, if given.
std::string sondeOutput(const std::string &name, const std::string &args, int *status = nullptr)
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
    const int closed = _pclose(pipe);
    if (status != nullptr)
        *status = closed;
#else
    const int closed = pclose(pipe);
    if (status != nullptr)
        *status = WIFEXITED(closed) ? WEXITSTATUS(closed) : -1;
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
///        a frame, counting frames in @p frame, as a game loop would; returns what it prints,
///        and its exit status in @p status, if given.
std::string callWhilePumping(Sonde::ThreadPort &port, int &frame, const std::string &name,
                             const std::string &args, int *status = nullptr,
                             const std::function<void()> &afterPump = { })
{
    std::atomic<bool> done{ false };
    std::string out;
    std::thread call([&] {
        out = sondeOutput(name, args, status);
        done.store(true);
    });
    while (!done.load()) {
        ++frame;
        port.pump();
        if (afterPump)
            afterPump(); // the game's own event handling, as SDL's after SDL_PollEvent()
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    call.join();
    return out;
}

/// @brief A PNG's pixels, as RGB rows, top first; empty if it isn't an 8-bit RGB PNG
///        without filters, as Sonde writes them.
struct Png
{
    int width = 0; ///< Pixels.
    int height = 0; ///< Pixels.
    QByteArray rows; ///< Each row: a filter byte, then RGB.

    /// @brief The RGB of pixel @p x, @p y, as 0xRRGGBB.
    unsigned rgb(int x, int y) const
    {
        const qsizetype at = (static_cast<qsizetype>(y) * (1 + (static_cast<qsizetype>(width) * 3)))
                + 1 + (static_cast<qsizetype>(x) * 3);
        return static_cast<unsigned>(static_cast<unsigned char>(rows.at(at))) << 16U
                | static_cast<unsigned>(static_cast<unsigned char>(rows.at(at + 1))) << 8U
                | static_cast<unsigned>(static_cast<unsigned char>(rows.at(at + 2)));
    }
};

/// @brief The PNG in file @p path.
Png readPng(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return { };
    const QByteArray data = file.readAll();
    if (!data.startsWith(QByteArray("\x89PNG\r\n\x1a\n", 8)))
        return { };
    Png png;
    QByteArray zlib;
    for (qsizetype at = 8; at + 8 <= data.size();) {
        const auto length = static_cast<qsizetype>(qFromBigEndian<quint32>(data.constData() + at));
        const QByteArray type = data.mid(at + 4, 4);
        const QByteArray body = data.mid(at + 8, length);
        if (type == "IHDR") {
            png.width = static_cast<int>(qFromBigEndian<quint32>(body.constData()));
            png.height = static_cast<int>(qFromBigEndian<quint32>(body.constData() + 4));
        } else if (type == "IDAT") {
            zlib += body;
        }
        at += 12 + length;
    }
    // qUncompress wants the size first, as qCompress writes it.
    QByteArray sized(4, '\0');
    qToBigEndian(static_cast<quint32>(png.height * (1 + png.width * 3)), sized.data());
    png.rows = qUncompress(sized + zlib);
    return png;
}

TEST(Embedded, ASurfaceTakesInputOneEventAFrame)
{
    // Design 0158: a window the application draws itself, such as a game's SDL window.
    const std::string name = socketName("surface");
    Sonde::ThreadPort port("game-loop");
    int frame = 0;
    std::vector<Took> took;
    int presses = 0;
    bool logPresses = false;
    Sonde::Surface surface;
    surface.name = "main";
    surface.size = [] { return Sonde::SurfaceSize{ 320, 200, 2 }; };
    surface.input = [&](const Sonde::InputEvent &e) {
        took.push_back({ frame, e });
        if (e.kind == Sonde::InputEvent::Kind::Press) {
            ++presses;
            if (logPresses)
                Sonde::log(Sonde::LogLevel::Warning, "game", "pressed");
        }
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

    // Design 0163: two keys held at once, and left down after the call.
    took.clear();
    out = callWhilePumping(port, frame, name, R"(input_keys '{"keys":"W+D","hold":true}')");
    EXPECT_NE(out.find("Held 'W+D' down in surface 'main': 2 events"), std::string::npos) << out;
    EXPECT_NE(out.find("Keys still held: W, D (input_keys with release lets go)."),
              std::string::npos)
            << out;
    ASSERT_EQ(took.size(), 2U) << out;
    EXPECT_EQ(took.at(0).event.kind, Kind::KeyDown);
    EXPECT_EQ(took.at(0).event.key, "W");
    EXPECT_EQ(took.at(1).event.key, "D");
    out = callWhilePumping(port, frame, name, "window_list");
    EXPECT_NE(out.find("keys held: W, D"), std::string::npos) << out;

    // A held Shift is in a later click's modifiers, and the reply says what is held.
    out = callWhilePumping(port, frame, name, R"(input_keys '{"keys":"Shift","hold":true}')");
    took.clear();
    out = callWhilePumping(port, frame, name, R"(input_click '{"x":5,"y":5}')");
    ASSERT_EQ(took.size(), 3U) << out;
    EXPECT_TRUE(took.at(1).event.shift);
    EXPECT_NE(out.find("Keys still held: W, D, Left Shift"), std::string::npos) << out;

    // Letting go of one, of one that isn't held, then of the rest, last first.
    took.clear();
    // With frames, the pumps between the events are steps too, with no key.
    out = callWhilePumping(port, frame, name,
                           R"(input_keys '{"keys":"W","release":true,"frames":3}')");
    ASSERT_EQ(took.size(), 1U) << out;
    EXPECT_EQ(took.at(0).event.kind, Kind::KeyUp);
    EXPECT_EQ(took.at(0).event.key, "W");
    EXPECT_TRUE(took.at(0).event.shift); // Shift is still down
    EXPECT_NE(out.find("Keys still held: D, Left Shift"), std::string::npos) << out;
    took.clear();
    out = callWhilePumping(port, frame, name, R"(input_keys '{"keys":"Q","release":true}')");
    EXPECT_NE(out.find("'Q' isn't held: D, Left Shift are"), std::string::npos) << out;
    EXPECT_TRUE(took.empty());
    auto started = std::chrono::steady_clock::now();
    out = callWhilePumping(port, frame, name, R"(input_keys '{"release":true}')");
    const auto releasing = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - started)
                                   .count();
    EXPECT_NE(out.find("Released D, Left Shift"), std::string::npos) << out;
    EXPECT_EQ(out.find("Keys still held"), std::string::npos) << out;
    ASSERT_EQ(took.size(), 2U) << out;
    EXPECT_EQ(took.at(0).event.key, "Left Shift");
    EXPECT_EQ(took.at(1).event.key, "D");
    // With none held, nothing to deliver: answered at once, not when the watch for a thread
    // that stopped pumping gives up, as `sonde run` found at the end of a script that held
    // keys and let them go.
    started = std::chrono::steady_clock::now();
    out = callWhilePumping(port, frame, name, R"(input_keys '{"release":true}')");
    EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()
                                                                    - started)
                      .count(),
              releasing * 5 + 1)
            << out;
    EXPECT_NE(out.find("Released no keys: none were held"), std::string::npos) << out;
    out = callWhilePumping(port, frame, name, "window_list");
    EXPECT_EQ(out.find("keys held"), std::string::npos) << out;

    // A held key pressed again: a second key down, then up, and it is no longer held.
    callWhilePumping(port, frame, name, R"(input_keys '{"keys":"W","hold":true}')");
    took.clear();
    out = callWhilePumping(port, frame, name, R"(input_keys '{"keys":"W"}')");
    ASSERT_EQ(took.size(), 2U) << out;
    EXPECT_EQ(took.at(0).event.kind, Kind::KeyDown);
    EXPECT_EQ(took.at(1).event.kind, Kind::KeyUp);
    EXPECT_EQ(out.find("Keys still held"), std::string::npos) << out;

    // Design 0185: a mouse button held across calls, moved with, and let go where it is.
    took.clear();
    out = callWhilePumping(port, frame, name,
                           R"(input_click '{"x":40,"y":50,"button":"right","hold":true}')");
    EXPECT_NE(out.find("Held the right button down at (40, 50) in surface 'main': 2 events"),
              std::string::npos)
            << out;
    EXPECT_NE(out.find("Buttons still held: right (input_click with release lets go)."),
              std::string::npos)
            << out;
    ASSERT_EQ(took.size(), 2U) << out;
    EXPECT_EQ(took.at(1).event.kind, Kind::Press);
    EXPECT_EQ(took.at(1).event.button, 3);
    out = callWhilePumping(port, frame, name, "window_list");
    EXPECT_NE(out.find("buttons held: right"), std::string::npos) << out;
    EXPECT_EQ(out.find("keys held"), std::string::npos) << out;
    took.clear();
    out = callWhilePumping(port, frame, name, R"(input_move '{"x":60,"y":50}')");
    ASSERT_EQ(took.size(), 1U) << out;
    EXPECT_EQ(took.at(0).event.button, 3); // a move with it down
    EXPECT_NE(out.find("Buttons still held: right"), std::string::npos) << out;
    // A key carries it too, in the reply; a click of it, or a hold and release at once, is refused.
    out = callWhilePumping(port, frame, name, R"(input_keys '{"keys":"A"}')");
    EXPECT_NE(out.find("Buttons still held: right"), std::string::npos) << out;
    took.clear();
    out = callWhilePumping(port, frame, name, R"(input_click '{"x":1,"y":1,"button":"right"}')");
    EXPECT_NE(out.find("The right button is held: input_click with release lets go of it"),
              std::string::npos)
            << out;
    out = callWhilePumping(port, frame, name,
                           R"(input_click '{"x":1,"y":1,"hold":true,"release":true}')");
    EXPECT_NE(out.find("Give hold or release, not both"), std::string::npos) << out;
    EXPECT_TRUE(took.empty());
    out = callWhilePumping(port, frame, name, R"(input_click '{"release":true,"button":"right"}')");
    EXPECT_NE(out.find("Released the right button in surface 'main': 1 events"), std::string::npos)
            << out;
    EXPECT_EQ(out.find("Buttons still held"), std::string::npos) << out;
    ASSERT_EQ(took.size(), 1U) << out;
    EXPECT_EQ(took.at(0).event.kind, Kind::Release);
    EXPECT_EQ(took.at(0).event.button, 3);
    EXPECT_DOUBLE_EQ(took.at(0).event.x, 60); // where the move left it
    took.clear();
    out = callWhilePumping(port, frame, name, R"(input_click '{"release":true}')");
    EXPECT_NE(out.find("Released no button: left isn't held"), std::string::npos) << out;
    EXPECT_TRUE(took.empty());
    // Let go at another point: moved there with it down.
    callWhilePumping(port, frame, name, R"(input_click '{"x":10,"y":10,"hold":true}')");
    took.clear();
    out = callWhilePumping(port, frame, name, R"(input_click '{"x":30,"y":10,"release":true}')");
    ASSERT_EQ(took.size(), 2U) << out;
    EXPECT_EQ(took.at(0).event.kind, Kind::Move);
    EXPECT_EQ(took.at(0).event.button, 1);
    EXPECT_EQ(took.at(1).event.kind, Kind::Release);
    EXPECT_DOUBLE_EQ(took.at(1).event.x, 30);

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
              "Surfaces, which input_* aim at with \"window\": in logical pixels, in a "
              "space, or at a place:\n'main' (thread game-loop): 320 × 200 logical pixels, device "
              "pixel "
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

    // A surface without a frame function has no screenshot, and says what to do instead.
    out = callWhilePumping(port, frame, name, "window_screenshot");
    EXPECT_NE(out.find("The surface gives no frames"), std::string::npos) << out;

    // A frame as glReadPixels gives one: device pixels, rows from the bottom up, red over
    // blue; ready at the second ask, as a game that pumps before it draws has it.
    int asks = 0;
    surface.frame = [&asks](Sonde::SurfaceFrame &f) {
        if (++asks == 1)
            return false;
        f.width = 640;
        f.height = 400;
        f.bottomUp = true;
        f.rgba.resize(std::size_t{ 640 } * 400 * 4);
        for (std::size_t row = 0; row < 400; ++row) {
            const bool top = row >= 200; // bottom up: the last rows are the top
            for (std::size_t x = 0; x < 640; ++x) {
                const std::size_t at = (row * 640 + x) * 4;
                f.rgba.at(at) = top ? 255 : 0;
                f.rgba.at(at + 2) = top ? 0 : 255;
                f.rgba.at(at + 3) = 0; // a back buffer's alpha: ignored
            }
        }
        return true;
    };
    port.addSurface(surface); // replaces it
    const QString image = QDir::temp().filePath(
            QStringLiteral("sonde-surface-%1.png").arg(QCoreApplication::applicationPid()));
    out = callWhilePumping(port, frame, name,
                           "--image " + image.toStdString() + " window_screenshot");
    EXPECT_NE(out.find("Surface 'main', 320x200 px, from a frame of 640x400 device pixels. Image "
                       "pixels are the surface's logical pixels, which input_* takes."),
              std::string::npos)
            << out;
    EXPECT_EQ(asks, 2);
    Png png = readPng(image);
    ASSERT_EQ(png.width, 320) << out;
    ASSERT_EQ(png.height, 200);
    EXPECT_EQ(png.rgb(10, 10), 0xFF0000U);
    EXPECT_EQ(png.rgb(310, 190), 0x0000FFU);
    EXPECT_EQ(png.rgb(0, 99), 0xFF0000U);
    EXPECT_EQ(png.rgb(0, 100), 0x0000FFU);

    // Smaller, with how its pixels map to the surface's.
    out = callWhilePumping(port, frame, name,
                           "--image " + image.toStdString()
                                   + R"( window_screenshot '{"maxSize":160}')");
    EXPECT_NE(out.find("160x100 px, from a frame of 640x400 device pixels. Surface pixel = (px / "
                       "0.5, py / 0.5) for image pixel (px, py)."),
              std::string::npos)
            << out;
    png = readPng(image);
    EXPECT_EQ(png.width, 160);
    EXPECT_EQ(png.rgb(80, 20), 0xFF0000U);
    QFile::remove(image);

    // The application's clock, at the first event and the last: a click's three frames.
    surface.now = [&frame] { return Sonde::Values{ { "frame", frame } }; };
    port.addSurface(surface);
    took.clear();
    out = callWhilePumping(port, frame, name, R"(input_click '{"x":1,"y":1}')");
    ASSERT_EQ(took.size(), 3U) << out;
    EXPECT_NE(out.find("The application's clock: frame=" + std::to_string(took.at(0).frame)
                       + " at the first event, frame=" + std::to_string(took.at(2).frame)
                       + " at the last."),
              std::string::npos)
            << out;
    EXPECT_EQ(took.at(2).frame, took.at(0).frame + 2);

    // What the input changed in the port's objects, read on its thread before the first
    // event and after the last, and what it logged meanwhile (designs 0130, 0131).
    port.addObject(
            { "Stats", "stats", [&presses] { return Sonde::Values{ { "presses", presses } }; } });
    logPresses = true;
    const int pressesBefore = presses;
    out = callWhilePumping(port, frame, name, R"(input_click '{"x":1,"y":1}')");
    EXPECT_NE(out.find("Changed in thread game-loop's port objects:\n  stats.presses: "
                       + std::to_string(pressesBefore) + " → " + std::to_string(pressesBefore + 1)),
              std::string::npos)
            << out;
    EXPECT_NE(out.find("pressed"), std::string::npos) << out;
    out = callWhilePumping(port, frame, name, R"(input_move '{"x":2,"y":2}')");
    EXPECT_NE(out.find("Nothing changed in thread game-loop's port objects."), std::string::npos)
            << out;

    // A point outside the surface delivers nothing.
    took.clear();
    out = callWhilePumping(port, frame, name, R"(input_click '{"x":320,"y":20}')");
    EXPECT_NE(out.find("outside the surface, which is 320 × 200"), std::string::npos) << out;
    EXPECT_TRUE(took.empty());

    // A surface removed is gone from the tools.
    // A call's events are capped, before any is delivered.
    std::string chords = "A";
    for (int i = 0; i < 199; ++i)
        chords += ", A";
    out = sondeOutput(name,
                      R"(input_keys '{"keys":")" + chords + R"(","repeat":100,"frames":600}')");
    EXPECT_NE(out.find("more than 100000 events and pumps"), std::string::npos) << out;

    // No surface takes gamepads, so there is no input_gamepad (design 0176).
    out = sondeOutput(name, R"(input_gamepad '{"buttons":"south"}' 2>&1)");
    EXPECT_NE(out.find("Unknown tool: input_gamepad"), std::string::npos) << out;
    EXPECT_TRUE(took.empty());

    port.removeSurface("main");
    out = callWhilePumping(port, frame, name, R"(input_move '{"x":1,"y":1}')");
    EXPECT_NE(out.find("shows no surface"), std::string::npos) << out;
    EXPECT_TRUE(took.empty());
    server.stop();
}

TEST(Embedded, ASurfaceInputsChangeIsReadOnceTheGameHandledIt)
{
    // A game that pumps just before it polls its events, as the guide says, handles an event
    // after the pump that delivered it: SDL_PushEvent() queues it for SDL_PollEvent(). What
    // the input changed is read a pump after the last event, so it includes the last one's
    // effect (rough edges, 2026-12-30).
    const std::string name = socketName("changedlate");
    Sonde::ThreadPort port("game-loop");
    int frame = 0;
    int queued = 0; // pushed, not yet polled
    int handled = 0; // polled and handled
    Sonde::Surface surface;
    surface.name = "main";
    surface.size = [] { return Sonde::SurfaceSize{ 320, 200, 1 }; };
    surface.input = [&](const Sonde::InputEvent &) {
        ++queued;
        return true;
    };
    port.addSurface(surface);
    port.addObject(
            { "Game", "game", [&handled] { return Sonde::Values{ { "handled", handled } }; } });
    Sonde::EmbeddedServer server("embedded-test", "1.0");
    server.setLocalName(name);
    ASSERT_TRUE(server.start()) << server.lastError();

    const auto poll = [&] {
        handled += queued;
        queued = 0;
    };
    const std::string out =
            callWhilePumping(port, frame, name, R"(input_click '{"x":10,"y":10}')", nullptr, poll);
    // A move, a press and a release: all three handled when the reply reads the objects.
    EXPECT_NE(out.find("Changed in thread game-loop's port objects:\n  game.handled: 0 → 3"),
              std::string::npos)
            << out;
    server.stop();
}

TEST(Embedded, ASurfaceInputThatThrewFailsItsCall)
{
    // Design 0168: an event the input function throws on fails the call, with the first
    // reason first; one it returns false for is the application's answer, not an error.
#if !SONDE_TEST_EXCEPTIONS
    GTEST_SKIP() << "Built without exceptions: nothing can throw";
#else
    const std::string name = socketName("threw");
    Sonde::ThreadPort port("game-loop");
    int frame = 0;
    std::vector<Sonde::InputEvent> took;
    Sonde::Surface surface;
    surface.name = "world";
    surface.size = [] { return Sonde::SurfaceSize{ 320, 200, 1 }; };
    surface.input = [&](const Sonde::InputEvent &e) {
        using Kind = Sonde::InputEvent::Kind;
        // In view: x below 100. The press alone throws, so a click out of view has a move
        // and a release that were taken.
        if (e.kind == Kind::Press && e.x >= 100)
            throw std::runtime_error("cell out of the camera's view");
        if (e.kind == Kind::KeyDown && e.key == "Q")
            throw std::runtime_error("no quitting here");
        took.push_back(e);
        return e.kind != Kind::Wheel; // it doesn't scroll
    };
    port.addSurface(surface);
    Sonde::EmbeddedServer server("embedded-test", "1.0");
    server.setLocalName(name);
    ASSERT_TRUE(server.start()) << server.lastError();

    int status = -1;
    std::string out =
            callWhilePumping(port, frame, name, R"(input_click '{"x":120,"y":20}')", &status);
    EXPECT_EQ(status, 1) << out;
    EXPECT_EQ(out.rfind("The input function threw on press at (120, 20) in surface 'world': "
                        "cell out of the camera's view. 3 events over 3 pumps of its thread.",
                        0),
              0U)
            << out;
    EXPECT_NE(out.find("Its input function threw on: press (cell out of the camera's view)."),
              std::string::npos)
            << out;
    EXPECT_EQ(out.find("Clicked"), std::string::npos) << out;
    // The events after the throw were still delivered: the release came (D3).
    ASSERT_EQ(took.size(), 2U) << out;
    EXPECT_EQ(took.at(1).kind, Sonde::InputEvent::Kind::Release);

    // A key: named where the mouse has a position.
    out = callWhilePumping(port, frame, name, R"(input_keys '{"keys":"Q"}')", &status);
    EXPECT_EQ(status, 1) << out;
    EXPECT_EQ(out.rfind("The input function threw on key down of 'Q' in surface 'world': no "
                        "quitting here.",
                        0),
              0U)
            << out;

    // In view, the click succeeds; a wheel the application doesn't take does too.
    out = callWhilePumping(port, frame, name, R"(input_click '{"x":20,"y":20}')", &status);
    EXPECT_EQ(status, 0) << out;
    EXPECT_NE(out.find("Clicked at (20, 20) in surface 'world'"), std::string::npos) << out;
    out = callWhilePumping(port, frame, name, R"(input_scroll '{"x":5,"y":5,"deltaY":-2}')",
                           &status);
    EXPECT_EQ(status, 0) << out;
    EXPECT_NE(out.find("didn't take: wheel"), std::string::npos) << out;
    server.stop();
#endif
}

TEST(Embedded, ASurfaceWithoutInputIsForScreenshotsOnly)
{
    // Design 0169: a surface without an input function is listed as taking no input, the
    // input tools refuse it before delivering anything, and with no window named they take
    // the one surface that does take input.
    const std::string name = socketName("shotsonly");
    Sonde::ThreadPort port("game-loop");
    int frame = 0;
    std::vector<Sonde::InputEvent> took;
    Sonde::Surface world;
    world.name = "world";
    world.size = [] { return Sonde::SurfaceSize{ 320, 200, 1 }; };
    world.input = [&](const Sonde::InputEvent &e) {
        took.push_back(e);
        return true;
    };
    port.addSurface(world);
    Sonde::Surface cells; // a renderer's buffer: to look at, not to click
    cells.name = "cells";
    cells.size = [] { return Sonde::SurfaceSize{ 4, 4, 1 }; };
    cells.frame = [](Sonde::SurfaceFrame &f) {
        f.width = 4;
        f.height = 4;
        f.rgba.assign(std::size_t{ 4 } * 4 * 4, 255);
        return true;
    };
    port.addSurface(cells);
    Sonde::EmbeddedServer server("embedded-test", "1.0");
    server.setLocalName(name);
    ASSERT_TRUE(server.start()) << server.lastError();

    std::string out = callWhilePumping(port, frame, name, "window_list");
    EXPECT_NE(out.find("'cells' (thread game-loop): 4 × 4 logical pixels, device pixel ratio 1; "
                       "takes no input: for window_screenshot only"),
              std::string::npos)
            << out;
    EXPECT_NE(out.find("'world' (thread game-loop): 320 × 200 logical pixels, device pixel "
                       "ratio 1\n"),
              std::string::npos)
            << out;

    int status = -1;
    out = callWhilePumping(port, frame, name, R"(input_click '{"window":"cells","x":1,"y":1}')",
                           &status);
    EXPECT_EQ(status, 1) << out;
    EXPECT_EQ(out,
              "Surface 'cells' takes no input: it is for window_screenshot only. The surfaces "
              "that take input are 'world'.\n");
    EXPECT_TRUE(took.empty());

    // Unnamed, the click goes to the one surface that takes input.
    out = callWhilePumping(port, frame, name, R"(input_click '{"x":10,"y":10}')", &status);
    EXPECT_EQ(status, 0) << out;
    EXPECT_NE(out.find("Clicked at (10, 10) in surface 'world'"), std::string::npos) << out;
    EXPECT_EQ(took.size(), 3U);

    // A screenshot of it works as for any surface.
    const QString image = QDir::temp().filePath(
            QStringLiteral("sonde-cells-%1.png").arg(QCoreApplication::applicationPid()));
    out = callWhilePumping(port, frame, name,
                           "--image " + image.toStdString()
                                   + R"( window_screenshot '{"window":"cells"}')",
                           &status);
    EXPECT_EQ(status, 0) << out;
    EXPECT_NE(out.find("Surface 'cells', 4x4 px"), std::string::npos) << out;
    QFile::remove(image);

    // With only it left, nothing takes input, and the error says so.
    port.removeSurface("world");
    out = callWhilePumping(port, frame, name, R"(input_keys '{"keys":"A"}')", &status);
    EXPECT_EQ(status, 1) << out;
    EXPECT_EQ(out,
              "No surface takes input; the surfaces are for window_screenshot only: "
              "'cells'\n");
    server.stop();
}

TEST(Embedded, ASurfaceIsRemovedByItsId)
{
    // Design 0192: addSurface() returns an id for removeSurface(), so an application needn't
    // keep its own list of names. A surface replaced by one of the same name takes a new id,
    // and the old one names nothing.
    const std::string name = socketName("surface-ids");
    Sonde::ThreadPort port("game-loop");
    int frame = 0;
    const auto surface = [](const std::string &surfaceName) {
        Sonde::Surface s;
        s.name = surfaceName;
        s.size = [] { return Sonde::SurfaceSize{ 8, 8, 1 }; };
        s.input = [](const Sonde::InputEvent &) { return true; };
        return s;
    };
    const Sonde::SurfaceId world = port.addSurface(surface("world"));
    const Sonde::SurfaceId cloud = port.addSurface(surface("cloud"));
    EXPECT_NE(world, cloud);
    EXPECT_NE(world, Sonde::SurfaceId());
    const Sonde::SurfaceId cloudAgain = port.addSurface(surface("cloud"));
    EXPECT_NE(cloudAgain, cloud);
    Sonde::EmbeddedServer server("embedded-test", "1.0");
    server.setLocalName(name);
    ASSERT_TRUE(server.start()) << server.lastError();

    port.removeSurface(cloud); // replaced: names nothing
    port.removeSurface(Sonde::SurfaceId());
    std::string out = callWhilePumping(port, frame, name, "window_list");
    EXPECT_NE(out.find("'cloud'"), std::string::npos) << out;
    port.removeSurface(cloudAgain);
    port.removeSurface(world);
    out = callWhilePumping(port, frame, name, "window_list");
    EXPECT_EQ(out.find("'cloud'"), std::string::npos) << out;
    EXPECT_EQ(out.find("'world'"), std::string::npos) << out;
    server.stop();
}

TEST(Embedded, ASurfaceSaysWhatItsPixelsStandFor)
{
    // Design 0181: window_list shows a surface's description after its size, and a space's
    // after its name.
    const std::string name = socketName("described");
    Sonde::ThreadPort port("game-loop");
    int frame = 0;
    Sonde::Surface world;
    world.name = "world";
    world.size = [] { return Sonde::SurfaceSize{ 640, 384, 8 }; };
    world.input = [](const Sonde::InputEvent &) { return true; };
    world.description = "a logical pixel is a world cell";
    Sonde::SurfaceSpace tiles{ "tiles", [](double x, double y) {
                                  return Sonde::SurfacePoint{ x * 16, y * 16 };
                              } };
    tiles.description = "a tile is 16 cells";
    world.spaces = { tiles, Sonde::SurfaceSpace{ "screen", [](double x, double y) {
                                                    return Sonde::SurfacePoint{ x / 8, y / 8 };
                                                } } };
    port.addSurface(world);
    Sonde::EmbeddedServer server("embedded-test", "1.0");
    server.setLocalName(name);
    ASSERT_TRUE(server.start()) << server.lastError();

    const std::string out = callWhilePumping(port, frame, name, "window_list");
    EXPECT_NE(out.find("'world' (thread game-loop): 640 × 384 logical pixels, device pixel "
                       "ratio 8: a logical pixel is a world cell\n"
                       "  spaces (\"space\"): 'tiles' (a tile is 16 cells), 'screen'"),
              std::string::npos)
            << out;
    server.stop();
}

TEST(Embedded, AScreenshotOfARegionIsAtTheFramesOwnPixels)
{
    // Design 0182: a rectangle, in pixels or in a space, or a place with a margin, at the
    // frame's device pixels: 8 a logical pixel here.
    const std::string name = socketName("region");
    Sonde::ThreadPort port("game-loop");
    int frame = 0;
    Sonde::Surface world;
    world.name = "world";
    world.size = [] { return Sonde::SurfaceSize{ 40, 20, 8 }; };
    world.frame = [](Sonde::SurfaceFrame &f) {
        f.width = 320;
        f.height = 160;
        f.rgba.assign(std::size_t{ 320 } * 160 * 4, 255);
        return true;
    };
    world.spaces = { { "cells", [](double x, double y) {
                          return Sonde::SurfacePoint{ x * 2, y * 2 }; // 2 logical pixels a cell
                      } } };
    world.places = [] { return std::vector<Sonde::SurfacePlace>{ { "player", 10, 5, 4, 4 } }; };
    port.addSurface(world);
    Sonde::EmbeddedServer server("embedded-test", "1.0");
    server.setLocalName(name);
    ASSERT_TRUE(server.start()) << server.lastError();
    const QString image = QDir::temp().filePath(
            QStringLiteral("sonde-region-%1.png").arg(QCoreApplication::applicationPid()));
    const auto shot = [&](const std::string &args, int *status = nullptr) {
        return callWhilePumping(
                port, frame, name,
                "--image " + image.toStdString() + " window_screenshot '" + args + "'", status);
    };

    std::string out = shot(R"({"x":2,"y":3,"width":6,"height":4})");
    EXPECT_NE(out.find("Surface 'world', region (2, 3) 6 × 4 logical pixels, 48x32 px. Surface "
                       "pixel = (2 + px / 8, 3 + py / 8) for image pixel (px, py)."),
              std::string::npos)
            << out;
    // The PNG's own size, from its header: width and height, big-endian, at bytes 16 and 20.
    QFile png(image);
    ASSERT_TRUE(png.open(QIODevice::ReadOnly));
    const QByteArray header = png.read(24);
    ASSERT_EQ(header.size(), 24);
    const auto at = [&header](int i) {
        return (static_cast<unsigned>(static_cast<unsigned char>(header.at(i))) << 24U)
                | (static_cast<unsigned>(static_cast<unsigned char>(header.at(i + 1))) << 16U)
                | (static_cast<unsigned>(static_cast<unsigned char>(header.at(i + 2))) << 8U)
                | static_cast<unsigned>(static_cast<unsigned char>(header.at(i + 3)));
    };
    EXPECT_EQ(at(16), 48U);
    EXPECT_EQ(at(20), 32U);
    png.close();

    out = shot(R"({"object":"player","margin":1})");
    EXPECT_NE(out.find("region (9, 4) 6 × 6 logical pixels, 48x48 px"), std::string::npos) << out;

    out = shot(R"({"x":1,"y":1,"width":2,"height":2,"space":"cells"})");
    EXPECT_NE(out.find("region (2, 2) 4 × 4 logical pixels, 32x32 px"), std::string::npos) << out;

    // Past the edge: cut; and down to maxSize.
    out = shot(R"({"x":30,"y":0,"width":20,"height":4,"maxSize":64})");
    EXPECT_NE(out.find("region (30, 0) 10 × 4 logical pixels, 64x26 px"), std::string::npos) << out;
    EXPECT_NE(out.find("Cut to the surface's edge: the region asked was (30, 0) 20 × 4."),
              std::string::npos)
            << out;

    int status = -1;
    out = shot(R"({"x":100,"y":0,"width":2,"height":2})", &status);
    EXPECT_EQ(status, 1) << out;
    EXPECT_EQ(out,
              "The region (100, 0) 2 × 2 is outside surface 'world', which is 40 × 20 logical "
              "pixels\n");
    out = shot(R"({"object":"enemy"})", &status);
    EXPECT_EQ(status, 1) << out;
    EXPECT_EQ(out, "No place 'enemy' on the surface: it names 'player'\n");
    QFile::remove(image);
    server.stop();
}

TEST(Embedded, ASurfaceTakesGamepads)
{
    // Design 0176: a surface that takes gamepads gets input_gamepad's events, one a pump: the
    // gamepad connected at its first use, buttons by position, axes with their values, held
    // across calls until released, and unplugged with connect false. A surface that doesn't
    // take gamepads gets none.
    const std::string name = socketName("gamepad");
    Sonde::ThreadPort port("game-loop");
    int frame = 0;
    using Kind = Sonde::InputEvent::Kind;
    std::vector<Took> took;
    Sonde::Surface menu;
    menu.name = "menu";
    menu.size = [] { return Sonde::SurfaceSize{ 320, 200, 1 }; };
    std::vector<Sonde::InputEvent> menuTook;
    menu.input = [&](const Sonde::InputEvent &e) {
        menuTook.push_back(e);
        return true;
    };
    port.addSurface(menu);
    Sonde::Surface game;
    game.name = "game";
    game.size = [] { return Sonde::SurfaceSize{ 320, 200, 1 }; };
    game.gamepads = 2;
    game.input = [&](const Sonde::InputEvent &e) {
        took.push_back({ frame, e });
        return true;
    };
    port.addSurface(game);
    Sonde::EmbeddedServer server("embedded-test", "1.0");
    server.setLocalName(name);
    ASSERT_TRUE(server.start()) << server.lastError();

    std::string out = callWhilePumping(port, frame, name, "window_list");
    EXPECT_NE(out.find("'game' (thread game-loop): 320 × 200 logical pixels, device pixel ratio "
                       "1; takes 2 gamepads (input_gamepad)"),
              std::string::npos)
            << out;
    EXPECT_EQ(out.find("connected:"), std::string::npos) << out;

    // A press, with no window named: the one surface that takes gamepads. The gamepad is
    // connected first, a pump before its button; the button stays down 2 pumps.
    out = callWhilePumping(port, frame, name, R"(input_gamepad '{"buttons":"south","frames":2}')");
    EXPECT_NE(out.find("Pressed south on gamepad 0, connecting it first in surface 'game': 3 "
                       "events over 4 pumps"),
              std::string::npos)
            << out;
    EXPECT_NE(out.find("Connected: gamepad 0 holds nothing (input_gamepad with release lets "
                       "go, with connect false unplugs)."),
              std::string::npos)
            << out;
    ASSERT_EQ(took.size(), 3U) << out;
    EXPECT_EQ(took.at(0).event.kind, Kind::GamepadAdded);
    EXPECT_EQ(took.at(0).event.gamepad, 0);
    EXPECT_EQ(took.at(1).event.kind, Kind::GamepadDown);
    EXPECT_EQ(took.at(1).event.gamepadControl, "a"); // SDL's name for the bottom button
    EXPECT_EQ(took.at(1).frame, took.at(0).frame + 1);
    EXPECT_EQ(took.at(2).event.kind, Kind::GamepadUp);
    EXPECT_EQ(took.at(2).event.gamepadControl, "a");
    EXPECT_EQ(took.at(2).frame, took.at(1).frame + 2);

    // Held across calls: a button and a stick. SDL's names and a binding's "pad:" are taken.
    took.clear();
    out = callWhilePumping(
            port, frame, name,
            R"(input_gamepad '{"buttons":"pad:b","axes":{"leftx":-0.5},"hold":true}')");
    EXPECT_NE(out.find("Holding east, left_x -0.50 on gamepad 0 in surface 'game'"),
              std::string::npos)
            << out;
    EXPECT_NE(out.find("Connected: gamepad 0 holds east, left_x -0.50"), std::string::npos) << out;
    ASSERT_EQ(took.size(), 2U) << out;
    EXPECT_EQ(took.at(0).event.kind, Kind::GamepadDown);
    EXPECT_EQ(took.at(0).event.gamepadControl, "b");
    EXPECT_EQ(took.at(1).event.kind, Kind::GamepadAxis);
    EXPECT_EQ(took.at(1).event.gamepadControl, "leftx");
    EXPECT_DOUBLE_EQ(took.at(1).event.value, -0.5);
    out = callWhilePumping(port, frame, name, "window_list");
    EXPECT_NE(out.find("connected: gamepad 0 holds east, left_x -0.50"), std::string::npos) << out;
    // Another tool's reply says so too.
    out = callWhilePumping(port, frame, name, R"(input_move '{"window":"game","x":1,"y":1}')");
    EXPECT_NE(out.find("Connected: gamepad 0 holds east, left_x -0.50"), std::string::npos) << out;

    // Releasing one, then the rest.
    took.clear();
    out = callWhilePumping(port, frame, name,
                           R"(input_gamepad '{"axes":{"left_x":0},"release":true}')");
    EXPECT_NE(out.find("Released left_x on gamepad 0"), std::string::npos) << out;
    ASSERT_EQ(took.size(), 1U) << out;
    EXPECT_EQ(took.at(0).event.kind, Kind::GamepadAxis);
    EXPECT_DOUBLE_EQ(took.at(0).event.value, 0);
    out = callWhilePumping(port, frame, name,
                           R"(input_gamepad '{"buttons":"south","release":true}')");
    EXPECT_NE(out.find("'south' isn't held: gamepad 0 holds east"), std::string::npos) << out;
    took.clear();
    out = callWhilePumping(port, frame, name, R"(input_gamepad '{"release":true}')");
    EXPECT_NE(out.find("Released east on gamepad 0"), std::string::npos) << out;
    ASSERT_EQ(took.size(), 1U) << out;
    EXPECT_EQ(took.at(0).event.kind, Kind::GamepadUp);
    out = callWhilePumping(port, frame, name, R"(input_gamepad '{"release":true}')");
    EXPECT_NE(out.find("Gamepad 0 holds nothing to release"), std::string::npos) << out;

    // A trigger, pressed: set, then back to 0.
    took.clear();
    out = callWhilePumping(port, frame, name, R"(input_gamepad '{"axes":{"right_trigger":1}}')");
    ASSERT_EQ(took.size(), 2U) << out;
    EXPECT_EQ(took.at(0).event.gamepadControl, "righttrigger");
    EXPECT_DOUBLE_EQ(took.at(0).event.value, 1);
    EXPECT_DOUBLE_EQ(took.at(1).event.value, 0);

    // What isn't allowed delivers nothing.
    took.clear();
    out = callWhilePumping(port, frame, name, R"(input_gamepad '{"buttons":"jump"}')");
    EXPECT_NE(out.find("'jump' isn't a gamepad button: the buttons are south, east"),
              std::string::npos)
            << out;
    out = callWhilePumping(port, frame, name, R"(input_gamepad '{"buttons":"left_x"}')");
    EXPECT_NE(out.find("'left_x' is an axis: give it in axes"), std::string::npos) << out;
    out = callWhilePumping(port, frame, name, R"(input_gamepad '{"axes":{"left_x":2}}')");
    EXPECT_NE(out.find("left_x is from -1 to 1, not 2"), std::string::npos) << out;
    out = callWhilePumping(port, frame, name, R"(input_gamepad '{"axes":{"left_trigger":-0.5}}')");
    EXPECT_NE(out.find("left_trigger is from 0 to 1, not -0.5"), std::string::npos) << out;
    out = callWhilePumping(port, frame, name, R"(input_gamepad '{"gamepad":2,"buttons":"south"}')");
    EXPECT_NE(out.find("gamepad is from 0 to 1: the surface takes 2 gamepads"), std::string::npos)
            << out;
    out = callWhilePumping(port, frame, name,
                           R"(input_gamepad '{"window":"menu","buttons":"south"}')");
    EXPECT_NE(out.find("Surface 'menu' takes no gamepads. The surfaces that take gamepads are "
                       "'game'."),
              std::string::npos)
            << out;
    out = callWhilePumping(port, frame, name, R"(input_gamepad '{"gamepad":1,"release":true}')");
    EXPECT_NE(out.find("Gamepad 1 isn't connected: it holds nothing"), std::string::npos) << out;
    EXPECT_TRUE(took.empty());

    // A second gamepad, connected on its own; then unplugged while it holds a button, which is
    // let go first.
    out = callWhilePumping(port, frame, name, R"(input_gamepad '{"gamepad":1,"connect":true}')");
    EXPECT_NE(out.find("Connected gamepad 1"), std::string::npos) << out;
    out = callWhilePumping(port, frame, name, R"(input_gamepad '{"gamepad":1,"connect":true}')");
    EXPECT_NE(out.find("Gamepad 1 is already connected"), std::string::npos) << out;
    out = callWhilePumping(port, frame, name,
                           R"(input_gamepad '{"gamepad":1,"buttons":"start","hold":true}')");
    EXPECT_NE(out.find("gamepad 0 holds nothing; gamepad 1 holds start"), std::string::npos) << out;
    took.clear();
    out = callWhilePumping(port, frame, name, R"(input_gamepad '{"gamepad":1,"connect":false}')");
    EXPECT_NE(out.find("Disconnected gamepad 1"), std::string::npos) << out;
    ASSERT_EQ(took.size(), 2U) << out;
    EXPECT_EQ(took.at(0).event.kind, Kind::GamepadUp);
    EXPECT_EQ(took.at(0).event.gamepadControl, "start");
    EXPECT_EQ(took.at(1).event.kind, Kind::GamepadRemoved);
    EXPECT_EQ(took.at(1).event.gamepad, 1);
    out = callWhilePumping(port, frame, name, R"(input_gamepad '{"connect":false}')");
    out = callWhilePumping(port, frame, name, "window_list");
    EXPECT_EQ(out.find("connected:"), std::string::npos) << out;

    // A repro script unplugs, at its end, the gamepads it plugged in, letting go first.
    const QString script = QDir::temp().filePath(
            QStringLiteral("sonde-gamepad-%1.js").arg(QCoreApplication::applicationPid()));
    {
        QFile f(script);
        ASSERT_TRUE(f.open(QIODevice::WriteOnly));
        f.write(R"(input_gamepad({ buttons: "north", hold: true });)"
                "\n");
    }
    took.clear();
    out = callWhilePumping(port, frame, name, "run \"" + script.toStdString() + "\" 2>&1");
    QFile::remove(script);
    ASSERT_EQ(took.size(), 4U) << out;
    EXPECT_EQ(took.at(0).event.kind, Kind::GamepadAdded);
    EXPECT_EQ(took.at(1).event.kind, Kind::GamepadDown);
    EXPECT_EQ(took.at(2).event.kind, Kind::GamepadUp);
    EXPECT_EQ(took.at(2).event.gamepadControl, "y");
    EXPECT_EQ(took.at(3).event.kind, Kind::GamepadRemoved);

    for (const Sonde::InputEvent &e : menuTook)
        EXPECT_NE(e.kind, Kind::GamepadAdded); // only the move went to the other surface
    server.stop();
}

/// @brief An InputEvent of @p kind at @p x, @p y.
Sonde::InputEvent userEvent(Sonde::InputEvent::Kind kind, double x = 0, double y = 0)
{
    Sonde::InputEvent e;
    e.kind = kind;
    e.x = x;
    e.y = y;
    return e;
}

/// @brief What a file holds; empty if it can't be read.
std::string fileText(const std::filesystem::path &path)
{
    std::ifstream file(path, std::ios::binary);
    return { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
}

TEST(Embedded, ARecordingOfASurfaceIsTheInputToolsCalls)
{
    // Design 0183: the application reports its user's input; sonde record writes it as the
    // surface's input tools' calls, without Sonde's own input, which comes back the same way.
    const std::string name = socketName("recorded");
    Sonde::ThreadPort port("game-loop");
    int frame = 0;
    std::vector<Sonde::InputEvent> queued; // the application's own event queue
    Sonde::Surface surface;
    surface.name = "main";
    surface.size = [] { return Sonde::SurfaceSize{ 320, 200, 1 }; };
    surface.input = [&queued](const Sonde::InputEvent &e) {
        queued.push_back(e);
        return true;
    };
    surface.places = [] {
        return std::vector<Sonde::SurfacePlace>{ { "start", 100, 150, 60, 20 } };
    };
    surface.gamepads = 1;
    port.addSurface(surface);
    // As SDL_PollEvent() would: what Sonde gave comes back with the user's.
    const auto pollEvents = [&] {
        for (const Sonde::InputEvent &e : queued)
            port.reportInput("main", e);
        queued.clear();
    };
    Sonde::EmbeddedServer server("embedded-test", "1.0");
    server.setLocalName(name);
    ASSERT_TRUE(server.start()) << server.lastError();

    // Without a handover function, no app_handover.
    const std::string tools = callWhilePumping(port, frame, name, "tools");
    EXPECT_NE(tools.find("input_click"), std::string::npos) << tools;
    EXPECT_EQ(tools.find("app_handover"), std::string::npos) << tools;

    // Not Qt's files: Qt is the server's, on its own thread.
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / (name + "-files");
    std::filesystem::create_directories(dir);
    const std::filesystem::path script = dir / "recorded.js";
    const std::filesystem::path printed = dir / "printed.txt";
    const std::string command = std::string("\"") + SONDE_CLI + "\" --local " + name
            + " record --no-restart \"" + script.string() + "\" > \"" + printed.string() + "\"";
#if defined(_WIN32)
    FILE *record = _popen(command.c_str(), "w"); // NOLINT(bugprone-command-processor): the CLI
#else
    // NOLINTNEXTLINE(cert-env33-c, bugprone-command-processor): the CLI
    FILE *record = popen(command.c_str(), "w");
#endif
    ASSERT_NE(record, nullptr);
    // It prints "Recording." once the application records.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (fileText(printed).find("Recording.") == std::string::npos
           && std::chrono::steady_clock::now() < deadline) {
        port.pump();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    ASSERT_NE(fileText(printed).find("Recording."), std::string::npos);

    // Sonde's own click, reported back: not the user's.
    const std::string clicked = callWhilePumping(
            port, frame, name, R"(input_click '{"x":10,"y":20}')", nullptr, pollEvents);
    EXPECT_NE(clicked.find("The application took each"), std::string::npos) << clicked;
    EXPECT_TRUE(queued.empty());

    using Kind = Sonde::InputEvent::Kind;
    // The user's: a click in the middle of a place, which is the place alone...
    port.reportInput("main", userEvent(Kind::Move, 129, 161));
    port.reportInput("main", userEvent(Kind::Press, 130, 160));
    port.reportInput("main", userEvent(Kind::Release, 131, 160));
    // ... a right click near its edge, at a point of it ...
    Sonde::InputEvent right = userEvent(Kind::Press, 102, 152);
    right.button = 3;
    port.reportInput("main", right);
    right.kind = Kind::Release;
    port.reportInput("main", right);
    // ... a drag, in the surface's pixels ...
    port.reportInput("main", userEvent(Kind::Press, 10, 20));
    port.reportInput("main", userEvent(Kind::Move, 30, 40));
    port.reportInput("main", userEvent(Kind::Release, 50, 60));
    // ... typing: the key that types text gives way to its text ...
    Sonde::InputEvent key = userEvent(Kind::KeyDown);
    key.key = "Left Shift";
    key.shift = true;
    port.reportInput("main", key);
    key.key = "H";
    port.reportInput("main", key);
    Sonde::InputEvent text = userEvent(Kind::Text);
    text.text = "H";
    port.reportInput("main", text);
    text.text = "i";
    port.reportInput("main", text);
    // ... a letter that types nothing, as in a game that takes no text input, is a key ...
    key = userEvent(Kind::KeyDown);
    key.key = "W";
    port.reportInput("main", key);
    key.kind = Kind::KeyUp;
    port.reportInput("main", key);
    // ... keys, merged into a sequence ...
    key = userEvent(Kind::KeyDown);
    key.key = "Return";
    port.reportInput("main", key);
    key.key = "S";
    key.control = true;
    port.reportInput("main", key);
    // ... and the wheel, turned towards the user: scrolling down.
    Sonde::InputEvent wheel = userEvent(Kind::Wheel, 10, 20);
    wheel.deltaY = -2;
    port.reportInput("main", wheel);
    // A gamepad's button, by position.
    Sonde::InputEvent pad = userEvent(Kind::GamepadAdded);
    port.reportInput("main", pad);
    pad.kind = Kind::GamepadDown;
    pad.gamepadControl = "a";
    port.reportInput("main", pad);
    pad.kind = Kind::GamepadUp;
    port.reportInput("main", pad);
    // A hold (design 0184): W down for 300 ms, Space tapped under it ...
    key = userEvent(Kind::KeyDown);
    key.key = "W";
    port.reportInput("main", key);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    port.reportInput("main", key); // the key repeats while held
    key.key = "Space";
    port.reportInput("main", key);
    key.kind = Kind::KeyUp;
    port.reportInput("main", key);
    key.key = "W";
    port.reportInput("main", key);
    // ... and a stick flicked right and back: its turn and its rest.
    pad = userEvent(Kind::GamepadAxis);
    pad.gamepadControl = "leftx";
    for (const double v : { 0.5, 1.0, 0.98, 0.4, 0.05 }) {
        pad.value = v;
        port.reportInput("main", pad);
    }
    // A mouse button held still for 300 ms, the wheel turned under it (design 0185).
    port.reportInput("main", userEvent(Kind::Press, 130, 160));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    wheel = userEvent(Kind::Wheel, 130, 160);
    wheel.deltaY = -1;
    port.reportInput("main", wheel);
    port.reportInput("main", userEvent(Kind::Release, 131, 160));

    (void)std::fputs("\n", record);
#if defined(_WIN32)
    const int status = _pclose(record);
#else
    const int status = pclose(record);
#endif
    EXPECT_EQ(status, 0) << fileText(printed);
    EXPECT_NE(fileText(printed).find("15 steps"), std::string::npos) << fileText(printed);
    const std::string written = fileText(script);
    EXPECT_NE(written.find("input_click({ object: \"start\" });\n"
                           "input_click({ object: \"start\", button: \"right\", x: 2, y: 2 });\n"
                           "input_drag({ toX: 50, toY: 60, x: 10, y: 20 });\n"
                           "input_text({ text: \"Hi\" });\n"
                           "input_keys({ keys: \"W, Return, Ctrl+S\" });\n"
                           "input_scroll({ deltaY: 2, x: 10, y: 20 });\n"
                           "input_gamepad({ buttons: \"south\" });\n"),
              std::string::npos)
            << written;
    // The hold and the flick (design 0184): the wait under the hold is kept, as a real
    // sleep(); one between steps that come in the same moment may be kept too.
    const std::regex held(R"(input_keys\(\{ hold: true, keys: "W" \}\);\n)"
                          R"(sleep\((\d+)\);  // held while recording\n)"
                          R"(input_keys\(\{ keys: "Space" \}\);\n)"
                          R"((sleep\(\d+\);  // held while recording\n)?)"
                          R"(input_keys\(\{ keys: "W", release: true \}\);\n)"
                          R"(input_gamepad\(\{ axes: \{ left_x: 1 \}, hold: true \}\);\n)"
                          R"((sleep\(\d+\);  // held while recording\n)?)"
                          R"(input_gamepad\(\{ axes: \{ left_x: 0 \}, hold: true \}\);\n)");
    std::smatch match;
    ASSERT_TRUE(std::regex_search(written, match, held)) << written;
    EXPECT_GE(std::stoi(match.str(1)), 300) << written;
    // The mouse button held still (design 0185): a hold, the wheel under it, and a release
    // where the pointer is.
    const std::regex button(R"(input_click\(\{ object: "start", hold: true \}\);\n)"
                            R"(sleep\((\d+)\);  // held while recording\n)"
                            R"(input_scroll\(\{ object: "start", deltaY: 1 \}\);\n)"
                            R"((sleep\(\d+\);  // held while recording\n)?)"
                            R"(input_click\(\{ release: true \}\);\n)");
    ASSERT_TRUE(std::regex_search(written, match, button)) << written;
    EXPECT_GE(std::stoi(match.str(1)), 300) << written;

    // sonde run replays it.
    queued.clear();
    int ran = 0;
    const std::string run =
            callWhilePumping(port, frame, name, "run \"" + script.string() + "\"", &ran);
    EXPECT_EQ(ran, 0) << run;
    std::vector<Sonde::InputEvent> presses;
    std::string typed;
    std::string keys;
    for (const Sonde::InputEvent &e : queued) {
        if (e.kind == Kind::Press || e.kind == Kind::Release || e.kind == Kind::Wheel
            || e.kind == Kind::GamepadDown) {
            presses.push_back(e);
        }
        typed += e.text;
        if (e.kind == Kind::KeyDown)
            keys += e.key + ";";
        if (e.kind == Kind::KeyUp)
            keys += "^" + e.key + ";";
    }
    ASSERT_EQ(presses.size(), 11U) << run;
    EXPECT_DOUBLE_EQ(presses.at(0).x, 130);
    EXPECT_DOUBLE_EQ(presses.at(0).y, 160);
    EXPECT_EQ(presses.at(2).button, 3);
    EXPECT_DOUBLE_EQ(presses.at(2).x, 102);
    EXPECT_DOUBLE_EQ(presses.at(5).x, 50); // the drag's release
    EXPECT_EQ(presses.at(6).kind, Kind::Wheel);
    EXPECT_DOUBLE_EQ(presses.at(6).deltaY, -2);
    EXPECT_EQ(presses.at(7).gamepadControl, "a");
    // The button held, the wheel under it, and its release.
    EXPECT_EQ(presses.at(8).kind, Kind::Press);
    EXPECT_EQ(presses.at(9).kind, Kind::Wheel);
    EXPECT_EQ(presses.at(10).kind, Kind::Release);
    EXPECT_DOUBLE_EQ(presses.at(10).x, 130);
    EXPECT_EQ(typed, "Hi");
    // W is held across Space.
    EXPECT_EQ(keys, "W;^W;Return;^Return;Left Ctrl;S;^S;^Left Ctrl;W;Space;^Space;^W;");
    std::filesystem::remove_all(dir);
    server.stop();
}

TEST(Embedded, AHandOverIsShownByTheApplicationThatDrawsItsWindow)
{
    // Design 0183: app_handover without Qt GUI, for an application that shows the turns in
    // its own UI.
    const std::string name = socketName("handover");
    Sonde::ThreadPort port("game-loop");
    int frame = 0;
    Sonde::Surface surface;
    surface.name = "main";
    surface.size = [] { return Sonde::SurfaceSize{ 320, 200, 1 }; };
    surface.input = [](const Sonde::InputEvent &) { return true; };
    surface.places = [] {
        return std::vector<Sonde::SurfacePlace>{ { "start", 100, 150, 60, 20 } };
    };
    port.addSurface(surface);
    // A second surface: the steps name their window.
    surface.name = "map";
    surface.places = nullptr;
    port.addSurface(surface);
    std::vector<Sonde::PortHandover> turns;
    port.setHandover([&turns](const Sonde::PortHandover &turn) { turns.push_back(turn); });
    Sonde::EmbeddedServer server("embedded-test", "1.0");
    server.setLocalName(name);
    ASSERT_TRUE(server.start()) << server.lastError();

    int status = 0;
    std::string out = callWhilePumping(
            port, frame, name, R"(app_handover '{"to":"show","message":"Show me"}')", &status);
    EXPECT_EQ(status, 0) << out;
    EXPECT_NE(out.find("what they do is recorded"), std::string::npos) << out;
    port.pump(); // the handover function runs in the pump after the call was answered
    ASSERT_EQ(turns.size(), 1U) << out;
    EXPECT_TRUE(turns.at(0).userHasControl);
    EXPECT_TRUE(turns.at(0).recording);
    EXPECT_EQ(turns.at(0).message, "Show me");
    EXPECT_FALSE(turns.at(0).tookControl);

    // The agent's acting tools wait for their turn.
    out = callWhilePumping(port, frame, name, R"(input_click '{"window":"main","x":10,"y":20}')",
                           &status);
    EXPECT_NE(status, 0) << out;
    EXPECT_NE(out.find("The user has control"), std::string::npos) << out;

    using Kind = Sonde::InputEvent::Kind;
    // A double click: one step, though the steps name their window.
    port.reportInput("main", userEvent(Kind::Press, 130, 160));
    port.reportInput("main", userEvent(Kind::Release, 130, 160));
    Sonde::InputEvent second = userEvent(Kind::Press, 130, 160);
    second.clicks = 2;
    port.reportInput("main", second);
    second.kind = Kind::Release;
    port.reportInput("main", second);
    port.handBack("that one");

    out = callWhilePumping(
            port, frame, name,
            R"(event_wait '{"sources":["handover"],"sinceSequence":0,"timeoutMs":10000}')");
    // As JSON: the event's message, with the steps in the data too.
    EXPECT_NE(
            out.find(
                    R"(The user handed control to the agent: \"that one\", and showed you 1 )"
                    R"(step(s):\n  input_click({\"count\":2,\"object\":\"start\",\"window\":\"main\"}))"),
            std::string::npos)
            << out;
    EXPECT_NE(out.find(R"("call": "input_click")"), std::string::npos) << out;
    out = callWhilePumping(port, frame, name, R"(input_click '{"window":"main","x":10,"y":20}')",
                           &status);
    EXPECT_EQ(status, 0) << out;
    // The application is told it is the agent's turn now, as at each change of turn.
    ASSERT_EQ(turns.size(), 2U) << out;
    EXPECT_FALSE(turns.at(1).userHasControl);
    EXPECT_FALSE(turns.at(1).recording);
    EXPECT_FALSE(turns.at(1).closed);

    // An application that stops showing turns gives the agent control back, and
    // app_handover then refuses.
    out = callWhilePumping(port, frame, name, R"(app_handover '{"to":"user"}')", &status);
    EXPECT_EQ(status, 0) << out;
    port.setHandover({ });
    out = callWhilePumping(port, frame, name, R"(input_click '{"window":"main","x":10,"y":20}')",
                           &status);
    EXPECT_EQ(status, 0) << out;
    out = callWhilePumping(port, frame, name, R"(app_handover '{"to":"user"}')", &status);
    EXPECT_NE(status, 0) << out;
    EXPECT_NE(out.find("No thread shows the turns now"), std::string::npos) << out;
    out = callWhilePumping(port, frame, name, R"(event_read '{"sources":["handover"]}')");
    EXPECT_NE(out.find("The application stopped showing turns, so control went back to the "
                       "agent"),
              std::string::npos)
            << out;
    server.stop();
}

TEST(Embedded, AHandOverCalledBeforeTheGameSetsUpItsTurnsWaitsForThem)
{
    // Design 0198: the server listens before the game thread sets up its turns, so a call
    // to app_handover right after "ready" waits for the tool rather than being unknown.
    const std::string name = socketName("earlyhandover");
    Sonde::ThreadPort port("game-loop");
    int frame = 0;
    Sonde::EmbeddedServer server("embedded-test", "1.0");
    server.setLocalName(name);
    ASSERT_TRUE(server.start()) << server.lastError();

    std::vector<Sonde::PortHandover> turns;
    const int setUpAt = frame + 50; // about 100 ms in: the loop starting
    int status = 0;
    const std::string out =
            callWhilePumping(port, frame, name,
                             R"(app_handover '{"to":"user","message":"Your turn"}')", &status, [&] {
                                 if (frame == setUpAt) {
                                     port.setHandover([&turns](const Sonde::PortHandover &turn) {
                                         turns.push_back(turn);
                                     });
                                 }
                             });
    EXPECT_EQ(status, 0) << out;
    EXPECT_EQ(out.find("Unknown tool"), std::string::npos) << out;
    port.pump(); // the handover function runs in the pump after the call was answered
    ASSERT_EQ(turns.size(), 1U) << out;
    EXPECT_TRUE(turns.at(0).userHasControl);
    EXPECT_EQ(turns.at(0).message, "Your turn");
    port.setHandover({ });
    server.stop();
}

TEST(Embedded, TheUserTakesControlWithTheApplicationsOwnButton)
{
    // Design 0186: ThreadPort::takeControl(), the Qt panel's "Take back" for an application
    // that shows the turns in its own UI.
    const std::string name = socketName("takecontrol");
    Sonde::ThreadPort port("game-loop");
    int frame = 0;
    Sonde::Surface surface;
    surface.name = "main";
    surface.size = [] { return Sonde::SurfaceSize{ 320, 200, 1 }; };
    surface.input = [](const Sonde::InputEvent &) { return true; };
    port.addSurface(surface);
    std::vector<Sonde::PortHandover> turns;
    port.setHandover([&turns](const Sonde::PortHandover &turn) { turns.push_back(turn); });
    Sonde::EmbeddedServer server("embedded-test", "1.0");
    server.setLocalName(name);
    ASSERT_TRUE(server.start()) << server.lastError();
    // Before any app_handover, in the agent's turn.
    EXPECT_TRUE(port.takeControl());
    port.pump();
    ASSERT_EQ(turns.size(), 1U);
    EXPECT_TRUE(turns.at(0).userHasControl);
    EXPECT_FALSE(turns.at(0).recording);
    EXPECT_TRUE(turns.at(0).tookControl);
    EXPECT_TRUE(turns.at(0).message.empty());
    int status = 0;
    std::string out = callWhilePumping(port, frame, name,
                                       R"(input_click '{"window":"main","x":10,"y":20}')", &status);
    EXPECT_NE(status, 0) << out;
    EXPECT_NE(out.find("they took it back at"), std::string::npos) << out;
    EXPECT_NE(out.find("in the application"), std::string::npos) << out;
    out = callWhilePumping(port, frame, name, R"(app_handover '{"to":"user"}')", &status);
    EXPECT_NE(status, 0) << out;
    out = callWhilePumping(port, frame, name, R"(event_read '{"sources":["handover"]}')");
    EXPECT_NE(out.find("The user took control back"), std::string::npos) << out;
    EXPECT_NE(out.find(R"("to": "user")"), std::string::npos) << out;

    // In the user's turn already.
    EXPECT_FALSE(port.takeControl());
    port.handBack("go on");
    const auto handedBack = std::chrono::steady_clock::now();
    // The second press of a double click on "Hand back".
    EXPECT_FALSE(port.takeControl());
    // The hand-back was queued before this call came, so the agent has the turn.
    out = callWhilePumping(port, frame, name, R"(input_click '{"window":"main","x":10,"y":20}')",
                           &status);
    EXPECT_EQ(status, 0) << out;
    out = callWhilePumping(port, frame, name, R"(event_read '{"sources":["handover"]}')");
    EXPECT_NE(out.find(R"(The user handed control to the agent: \"go on\")"), std::string::npos)
            << out;
    std::this_thread::sleep_until(handedBack + std::chrono::milliseconds(500));
    EXPECT_TRUE(port.takeControl());
    port.handBack();

    // Without a handover function, no turns are shown; past the guard, so that is why.
    port.setHandover({ });
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    EXPECT_FALSE(port.takeControl());
    server.stop();
}

TEST(Embedded, ASurfaceWhoseThreadStopsGetsNoMoreEvents)
{
    // A loop that stops pumping halfway through a click: the call fails after the time
    // limit, saying so, and the rest of the click never arrives, even when it pumps again,
    // but for the button it left down, let up at the next pump.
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
        out = sondeOutput(name, R"(input_click '{"x":10,"y":20,"frames":50}')");
        done.store(true);
    });
    while (took.size() < 2) { // the move, and the press
        port.pump();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    // Another tool waits its turn, rather than mix its events with the click's.
    const std::string second = sondeOutput(name, R"(input_move '{"x":1,"y":1}')");
    EXPECT_NE(second.find("Surface 'main' is still taking input_click's events"), std::string::npos)
            << second;
    call.join(); // without a pump: the call gives up
    EXPECT_TRUE(done.load());
    EXPECT_NE(out.find("didn't pump its port within 5.0 s, after 2 of the events"),
              std::string::npos)
            << out;
    for (int i = 0; i < 10; ++i)
        port.pump();
    ASSERT_EQ(took.size(), 3U);
    EXPECT_EQ(took.at(2).kind, Sonde::InputEvent::Kind::Release);
    EXPECT_EQ(took.at(2).button, 1);

    // The surface is free again.
    int frame = 0;
    const std::string after = callWhilePumping(port, frame, name, R"(input_move '{"x":1,"y":1}')");
    EXPECT_NE(after.find("The application took each"), std::string::npos) << after;
    server.stop();
}

TEST(Embedded, ASurfaceWhoseThreadStopsAfterTheLastEventIsAnswered)
{
    // A loop that stops pumping just after the last event, as one that loads a level on that
    // key would: every event was delivered, so the call is answered after the time limit,
    // without what changed, and the key it held stays held, rather than given up.
    const std::string name = socketName("stalledlast");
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
    port.addObject({ "Game", "game", [&took] {
                        return Sonde::Values{ { "events", static_cast<int>(took.size()) } };
                    } });
    Sonde::EmbeddedServer server("embedded-test", "1.0");
    server.setLocalName(name);
    ASSERT_TRUE(server.start()) << server.lastError();

    std::atomic<bool> done{ false };
    std::string out;
    std::thread call([&] {
        out = sondeOutput(name, R"(input_keys '{"keys":"w","hold":true}')");
        done.store(true);
    });
    while (took.empty()) { // the key down, the only event
        port.pump();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    call.join(); // without another pump
    EXPECT_TRUE(done.load());
    EXPECT_EQ(out.find("didn't pump"), std::string::npos) << out;
    EXPECT_NE(out.find("Keys still held: W (input_keys with release lets go)."), std::string::npos)
            << out;
    EXPECT_NE(out.find("What changed in thread game-loop's port objects isn't known: it hasn't "
                       "pumped since the last event."),
              std::string::npos)
            << out;
    for (int i = 0; i < 10; ++i)
        port.pump();
    ASSERT_EQ(took.size(), 1U); // not let up
    EXPECT_EQ(took.at(0).kind, Sonde::InputEvent::Kind::KeyDown);

    // The key is still held, and the surface is free.
    int frame = 0;
    const std::string listed = callWhilePumping(port, frame, name, "window_list");
    EXPECT_NE(listed.find("keys held: W"), std::string::npos) << listed;
    const std::string released =
            callWhilePumping(port, frame, name, R"(input_keys '{"release":true}')");
    EXPECT_NE(released.find("The application took each"), std::string::npos) << released;
    ASSERT_EQ(took.size(), 2U);
    EXPECT_EQ(took.at(1).kind, Sonde::InputEvent::Kind::KeyUp);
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
