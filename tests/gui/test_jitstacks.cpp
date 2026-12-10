// Stack samples through code that Qt's QML JIT compiled (design 0093).

#include "ehunwind_p.h"
#include "stackcapture_p.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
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
    running.load()->setInterrupted(true);
    worker.join();
    EXPECT_TRUE(reached) << "the last sample: "
                         << QJsonDocument(frames).toJson(QJsonDocument::Compact).toStdString();
}

#endif
