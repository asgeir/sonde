// Stack samples through code that Qt's QML JIT compiled (design 0093).

#include "crashreport_p.h"
#include "ehunwind_p.h"
#include "stackcapture_p.h"
#include "testsupport.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QScopeGuard>
#include <QtQml/QJSEngine>

#include <atomic>
#include <chrono>
#include <thread>

#include <gtest/gtest.h>

#if defined(SONDE_EH_UNWIND)
#  include <sys/syscall.h>
#  include <unistd.h>
#endif

using namespace Sonde;

namespace {

/// @brief Whether this test runs under ThreadSanitizer, which delivers a signal only when
///        the thread enters one of its interceptors: JIT-compiled code never does.
[[maybe_unused]] constexpr bool kUnderThreadSanitizer =
#if defined(__SANITIZE_THREAD__)
        true;
#elif defined(__has_feature)
#  if __has_feature(thread_sanitizer)
        true;
#  else
        false;
#  endif
#else
        false;
#endif

} // namespace
using namespace std::chrono_literals;

#if defined(SONDE_EH_UNWIND)

namespace {

/// @brief Whether @p frames has a frame in no module (code made at run time) with a frame
///        of QJSEngine::evaluate() below it.
bool reachesPastJitCode(const QJsonArray &frames)
{
    bool jit = false;
    for (const auto &value : frames) {
        const QJsonObject frame = value.toObject();
        if (!frame.contains(QStringLiteral("module"))) {
            jit = true;
        } else if (jit
                   && frame.value(QStringLiteral("name"))
                              .toString()
                              .startsWith(QStringLiteral("QJSEngine::evaluate"))) {
            return true;
        }
    }
    return false;
}

} // namespace

// Design 0093: Qt's JIT keeps frame records, so a sample of a thread running JavaScript the
// JIT compiled goes on past it, by the frame pointer, to the C++ that called it.
TEST(JitStacks, ASampleReachesPastCodeTheJitCompiled)
{
    if (kUnderThreadSanitizer) {
        // It delivers the signal only when the thread calls one of its interceptors, which
        // JIT-compiled code never does: samples there time out, as the other tests check.
        GTEST_SKIP() << "ThreadSanitizer can't interrupt JIT-compiled code";
    }
    // Compile every function on its first call (read when the engine is made).
    qputenv("QV4_JIT_CALL_THRESHOLD", "0");
    std::atomic<pid_t> tid{ 0 };
    std::atomic<QJSEngine *> running{ nullptr };
    std::thread worker([&] {
        QJSEngine engine;
        tid.store(static_cast<pid_t>(syscall(SYS_gettid)));
        running.store(&engine);
        engine.evaluate(
                QStringLiteral("(function spin() { let n = 0; for (;;) n = (n + 1) % 7; })()"));
        running.store(nullptr);
    });
    while (running.load() == nullptr)
        std::this_thread::yield();
    qunsetenv("QV4_JIT_CALL_THRESHOLD");
    // Whatever the test finds, the script stops and the thread ends.
    const auto stop = qScopeGuard([&] {
        running.load()->setInterrupted(true);
        worker.join();
    });

    const QString why = Detail::StackCapture::prepare();
    ASSERT_TRUE(why.isEmpty()) << why.toStdString();
    Detail::StackCapture::release();
    const Detail::StackCapture::OtherThread thread{ static_cast<quint64>(tid.load()),
                                                    QStringLiteral("javascript"), 0 };
    // Until a sample finds the thread in the compiled loop rather than starting it.
    Detail::FrameNamer namer;
    QJsonArray frames;
    bool reached = false;
    for (int i = 0; i < 200 && !reached; ++i) {
        Detail::RawStack raw;
        const QString error = Detail::StackCapture::captureOther(thread, raw, 2s);
        ASSERT_TRUE(error.isEmpty()) << error.toStdString();
        frames = namer.frames(raw);
        reached = reachesPastJitCode(frames);
        std::this_thread::sleep_for(5ms);
    }
    EXPECT_TRUE(reached) << "the last sample: "
                         << QJsonDocument(frames).toJson(QJsonDocument::Compact).toStdString();
}

// Design 0147: libgcc's unwinder, which has no tables for such code, ended the stack there.
TEST(JitStacks, ACrashsStackReachesPastCodeTheJitCompiled)
{
    const QString name = SondeTest::uniqueName(QStringLiteral("jitcrash"));
    ASSERT_TRUE(SondeTest::runToCrash(QStringLiteral(SONDE_JIT_CRASH_CHILD), { name },
                                      { QStringLiteral("QV4_JIT_CALL_THRESHOLD=0") }));
    const QString socket = CrashReport::socketPathOf(name);
    const auto report = CrashReport::read(CrashReport::path(socket));
    const QString note = CrashReport::endedNote(name);
    for (const QString &path :
         { socket, LocalName::markerPath(socket), CrashReport::path(socket) }) {
        QFile::remove(path);
    }
    ASSERT_TRUE(report);
    EXPECT_TRUE(report->missing.isEmpty()) << report->missing.toStdString();
    // Compiled code is in no module, or in the memory file that Qt makes for it; the program itself is above it, and below it again.
    QStringList modules;
    for (const int m : report->frameModules)
        modules << (m < 0 ? QString() : QFileInfo(report->modules.at(m).path).fileName());
    const QString program = QFileInfo(QStringLiteral(SONDE_JIT_CRASH_CHILD)).fileName();
    const std::string shown = modules.join(u' ').toStdString() + '\n' + note.toStdString();
    EXPECT_EQ(modules.value(0), program) << shown;
    qsizetype jit = 0;
    while (jit < modules.size() && !modules.at(jit).isEmpty()
           && !modules.at(jit).startsWith(QStringLiteral("memfd:"))) {
        ++jit;
    }
    ASSERT_LT(jit, modules.size()) << shown;
    EXPECT_GT(modules.lastIndexOf(program), jit) << shown;
    EXPECT_FALSE(report->gaveUp) << shown;
}

#endif
