// A stall in the reply of the input that caused it (design 0189): a stall's event comes on the
// stalls source's tick once the sampler has named its samples, which may be after the reply
// would have been built; the reply waits for it, two ticks at most, and says it is coming when
// the wait runs out. These tests block the main thread for real.

#include "guifixture.h"

#include "inputchanges_p.h"
#include "server_p.h"
#include "stacksampler_p.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QRegularExpression>
#include <QtCore/QScopeGuard>
#include <QtCore/QThread>
#include <QtCore/QTimer>

#include <chrono>
#include <memory>

using namespace SondeTest;
using namespace std::chrono_literals;

namespace {

/// @brief The reply's text: its structured content's $message, else its text block.
QString messageOf(const QJsonObject &result)
{
    const QJsonObject s = result.value(QStringLiteral("structuredContent")).toObject();
    if (s.contains(QStringLiteral("$message")))
        return s.value(QStringLiteral("$message")).toString();
    return result.value(QStringLiteral("content"))
            .toArray()
            .at(0)
            .toObject()
            .value(QStringLiteral("text"))
            .toString();
}

/// @brief The structured content's @p key, as a number, or -1 if it has none.
qint64 fieldOf(const QJsonObject &result, const char *key)
{
    return result.value(QStringLiteral("structuredContent"))
            .toObject()
            .value(QLatin1StringView(key))
            .toInteger(-1);
}

/// @brief How long the main thread is blocked: well past the standard stalls source's 250 ms,
///        and long enough for its first sample, taken 350 ms after the tick before it.
constexpr unsigned long kBlockMs = 400;

/// @brief Words of an ended stall's line in a reply (0149's one-line form).
constexpr QLatin1StringView kStallLine("The main thread was blocked for about");
/// @brief Words of the line for a stall whose event is still owed (design 0189, D4).
constexpr QLatin1StringView kOwedLine("Timers on the main thread came about");

} // namespace

/// @brief The widget-only fixture, with the standard stalls source, sampling.
class InputStalls : public GuiTest
{
protected:
    /// @brief Without the QML window.
    bool withQuick() const override { return false; }

    /// @brief The fixture, after a first stall has been sampled and reported.
    void SetUp() override
    {
        GuiTest::SetUp();
        if (HasFatalFailure() || IsSkipped())
            return;
        // A first stall, reported with its samples before the test's: the sampler reads the
        // application's tables when it starts, and the first names can take far longer than
        // the rest (DbgHelp loads PDBs); these tests are about the usual case.
        for (int i = 0; i < 5; ++i) {
            QThread::msleep(kBlockMs);
            QTest::qWait(500);
            if (!sampling() || sampled())
                break;
        }
    }

    /// @brief Whether the newest stall's event has stack samples.
    bool sampled()
    {
        const QJsonObject r =
                call(QStringLiteral("event_read"),
                     { { QStringLiteral("sources"), QJsonArray{ QStringLiteral("stalls") } } });
        return QJsonDocument(r).toJson().contains("stack sample(s)");
    }

    /// @brief Whether the server's stalls source samples stacks: without it, a stall's event
    ///        is written on the tick that sees it, and none is ever owed.
    bool sampling() { return !Sonde::ServerPrivate::get(&server)->stackSamplers().first.empty(); }

    /// @brief Makes the button run @p f when clicked.
    void onPress(std::function<void()> f)
    {
        QObject::connect(button, &QPushButton::clicked, form.get(), std::move(f));
    }

    /// @brief Clicks the button.
    QJsonObject click()
    {
        return call(QStringLiteral("input_click"),
                    { { QStringLiteral("object"), QStringLiteral("button") } });
    }
};

TEST_F(InputStalls, AStallTheClickCausedIsInItsReply)
{
    // Before 0189, the stall's event came a tick after the reply in 35 runs of 40 (a Debug
    // build on macOS): its sample was still being named when the block ended.
    const auto block = std::make_shared<bool>(true);
    onPress([block] {
        if (*block)
            QThread::msleep(kBlockMs);
    });
    const QJsonObject r = click();
    const QString message = messageOf(r);
    EXPECT_TRUE(message.contains(kStallLine)) << message.toStdString();
    EXPECT_TRUE(message.contains(QStringLiteral("Inside Sonde's `input_click` call")))
            << message.toStdString();
    EXPECT_FALSE(message.contains(kOwedLine)) << message.toStdString();
    EXPECT_GE(fieldOf(r, "logged"), 1) << message.toStdString();

    // The next click's reply leaves it out: it was over before that click began.
    *block = false;
    const QJsonObject next = click();
    EXPECT_FALSE(messageOf(next).contains(kStallLine)) << messageOf(next).toStdString();
}

TEST_F(InputStalls, AStallStillOwedAfterTheWaitIsSaidToBeComing)
{
    if (!sampling())
        GTEST_SKIP() << "no stack samples here, so no stall waits for its samples";
    // Naming the click's sample outlasts the reply's wait, as DbgHelp's first PDB does.
    Sonde::Detail::StackSampler::setSampleNamingDelayForTests(1500ms);
    const auto restore =
            qScopeGuard([] { Sonde::Detail::StackSampler::setSampleNamingDelayForTests(0ms); });
    // Blocked until the sampler begins its sample, not for a fixed time: its first is due
    // 350 ms after the last tick, 50 to 150 ms before a 400 ms block ends, and a sampler
    // thread that wakes later than that on a loaded machine took none, so had none to name.
    onPress([] {
        const quint64 captures = Sonde::Detail::StackSampler::capturesBegunForTests();
        QThread::msleep(kBlockMs);
        for (int i = 0;
             i < 1000 && Sonde::Detail::StackSampler::capturesBegunForTests() == captures; ++i) {
            QThread::msleep(10);
        }
    });
    const quint64 polls = Sonde::Detail::InputEvents::stallWaitPolls();
    const QJsonObject r = click();
    const QString message = messageOf(r);
    EXPECT_FALSE(message.contains(kStallLine)) << message.toStdString();
    // The wait polled for it, as AClickWithNoStallTakesNoLonger counts.
    EXPECT_GT(Sonde::Detail::InputEvents::stallWaitPolls(), polls);
    const QRegularExpression owed(
            QStringLiteral("Timers on the main thread came about \\d+ ms late during this call; "
                           "its `stalls` event is still being written: event_wait "
                           "(\\{\"sources\": \\[\"stalls\"\\], \"sinceSequence\": (\\d+)\\})\\. "
                           "Inside Sonde's `input_click` call"));
    const QRegularExpressionMatch m = owed.match(message);
    ASSERT_TRUE(m.hasMatch()) << message.toStdString();
    EXPECT_GE(fieldOf(r, "logged"), 1) << message.toStdString();

    // The arguments are plain JSON, ready to pass, and find the stall's event.
    QJsonObject args = QJsonDocument::fromJson(m.captured(1).toUtf8()).object();
    ASSERT_FALSE(args.isEmpty()) << m.captured(1).toStdString();
    args.insert(QStringLiteral("timeoutMs"), 5000);
    const QJsonObject waited = call(QStringLiteral("event_wait"), args);
    const QString found = QString::fromUtf8(QJsonDocument(waited).toJson(QJsonDocument::Compact));
    EXPECT_TRUE(found.contains(QStringLiteral("blocked for about"))) << found.toStdString();
    EXPECT_TRUE(found.contains(QStringLiteral("input_click"))) << found.toStdString();
}

TEST_F(InputStalls, ABlockDuringTheSettleTimeIsInTheReply)
{
    // The block ends with both the reply's settle timer and the stalls source's tick overdue.
    // With a settle time of 10 ms, the settle timer is due first unless a tick falls in those
    // 10 ms, so the reply is built before the tick that sees the stall: nothing is pending
    // yet, but the tick is late (0189, D2).
    onPress([this] { QTimer::singleShot(0, form.get(), [] { QThread::msleep(kBlockMs); }); });
    const QJsonObject r = call(QStringLiteral("input_click"),
                               { { QStringLiteral("object"), QStringLiteral("button") },
                                 { QStringLiteral("settleMs"), 10 } });
    const QString message = messageOf(r);
    EXPECT_TRUE(message.contains(kStallLine)) << message.toStdString();
    EXPECT_FALSE(message.contains(kOwedLine)) << message.toStdString();
}

TEST_F(InputStalls, AClickWithNoStallTakesNoLonger)
{
    // The wait's only cost is its polls, kStallPollMs each: a reply with no stall owed makes
    // none. Counted, not timed: under load a click alone varies by more than a poll, with
    // the wait or without it, and the medians of seven each way were 10% apart with no
    // stall in any click. A click that did stall (the machine is busy) says so in its reply,
    // and may wait; the others may not.
    int unstalled = 0;
    for (int i = 0; i < 7; ++i) {
        const quint64 before = Sonde::Detail::InputEvents::stallWaitPolls();
        const QString message = messageOf(click());
        if (message.contains(kStallLine) || message.contains(kOwedLine))
            continue;
        ++unstalled;
        EXPECT_EQ(Sonde::Detail::InputEvents::stallWaitPolls(), before) << message.toStdString();
    }
    EXPECT_GT(unstalled, 0) << "every click stalled the main thread";
}
