// The stream-player example (examples/stream-player/, design 0057): pipeline descriptions,
// and sessions that run, take inserted stages, cross the sequence-number wrap and stop all
// their threads when they close. The example has no planted bugs; these tests keep it so.

#include "pipeline.h"
#include "stages.h"
#include "supervisor.h"

#include <QtTest/QTest>

#include <gtest/gtest.h>

using namespace Player;

namespace {

/// @brief How long a running session is given to get somewhere. Generous: it is a deadline
///        for something that happens in a second or two, not a measurement.
constexpr int Patience = 20000;

/// @brief The description @p text, parsed; fails the test if it doesn't parse.
PipelineSpec parsed(const QString &text)
{
    QString error;
    const std::optional<PipelineSpec> spec = PipelineSpec::parse(text, &error);
    EXPECT_TRUE(spec.has_value()) << error.toStdString();
    return spec.value_or(PipelineSpec());
}

/// @brief Why @p text doesn't parse, or empty if it does.
QString whyNot(const QString &text)
{
    QString error;
    const std::optional<PipelineSpec> spec = PipelineSpec::parse(text, &error);
    return spec ? QString() : error;
}

/// @brief A supervisor whose sessions lose nothing and have no jitter.
class SessionTest : public ::testing::Test
{
protected:
    /// @brief No loss and no jitter, and the network thread running.
    void SetUp() override
    {
        supervisor.setProperty("lossPercent", 0.0);
        supervisor.setProperty("jitterMs", 0);
        // The network service's thread counts itself once it runs.
        ASSERT_TRUE(QTest::qWaitFor([] { return ThreadCount::running() == 1; }, Patience));
    }

    /// @brief Waits until session @p id has shown @p frames frames and played @p audioMs of
    ///        audio.
    bool plays(int id, qint64 frames, qint64 audioMs)
    {
        return QTest::qWaitFor(
                [&] {
                    const SessionHandle *s = supervisor.session(id);
                    return s != nullptr && s->framesShown() >= frames
                            && s->audioPlayedMs() >= audioMs;
                },
                Patience);
    }

    Supervisor supervisor; ///< Under test.
};

} // namespace

TEST(PipelineSpecTest, TheDefaultsParseAndReadBack)
{
    for (const QString &text : { Supervisor::defaultAudio(), Supervisor::defaultVideo() })
        EXPECT_EQ(parsed(text).text(), text);
    EXPECT_TRUE(parsed(Supervisor::defaultAudio()).audio);
    EXPECT_FALSE(parsed(Supervisor::defaultVideo()).audio);
}

TEST(PipelineSpecTest, OverlayTakesTheRestAsItsText)
{
    const PipelineSpec spec = parsed(
            QStringLiteral("video: depacketize ! decode ! overlay Camera  two ! buffer ! render"));
    ASSERT_EQ(spec.stages.size(), 5);
    EXPECT_EQ(spec.stages.at(2).args, QStringList{ QStringLiteral("Camera two") });
}

TEST(PipelineSpecTest, SaysWhatIsWrong)
{
    EXPECT_TRUE(
            whyNot(QStringLiteral("depacketize ! decode")).contains(QStringLiteral("\"audio:\"")));
    EXPECT_TRUE(whyNot(QStringLiteral("audio: depacketize ! decode ! wobble ! queue ! device"))
                        .contains(QStringLiteral("no stage is called \"wobble\"")));
    EXPECT_TRUE(whyNot(QStringLiteral("audio: depacketize ! decode ! deinterlace ! queue ! device"))
                        .contains(QStringLiteral("deinterlace is not a stage of audio pipelines")));
    EXPECT_TRUE(whyNot(QStringLiteral("audio: depacketize ! decode ! queue"))
                        .contains(QStringLiteral("one device")));
    EXPECT_TRUE(whyNot(QStringLiteral("audio: depacketize ! decode ! device ! queue"))
                        .contains(QStringLiteral("device must be the last stage")));
    EXPECT_TRUE(whyNot(QStringLiteral("audio: depacketize ! gain -6 ! decode ! queue ! device"))
                        .contains(QStringLiteral("gain takes decoded audio")));
    EXPECT_TRUE(whyNot(QStringLiteral("audio: decode ! depacketize ! queue ! device"))
                        .contains(QStringLiteral("depacketize must come before decode")));
    EXPECT_TRUE(
            whyNot(QStringLiteral("audio: depacketize ! decode ! resample fast ! queue ! device"))
                    .contains(QStringLiteral("resample takes a rate")));
    EXPECT_TRUE(whyNot(QStringLiteral("video: depacketize ! decode ! scale big ! buffer ! render"))
                        .contains(QStringLiteral("scale takes a size")));
    EXPECT_TRUE(whyNot(QStringLiteral("video: depacketize ! decode ! tap 3 ! buffer ! render"))
                        .contains(QStringLiteral("tap takes no arguments")));
    // A tap takes anything, packets too.
    EXPECT_TRUE(whyNot(QStringLiteral(
                               "video: tap ! depacketize ! tap ! decode ! buffer ! tap ! render"))
                        .isEmpty());
}

TEST_F(SessionTest, ASessionPlaysAudioAndVideo)
{
    const int id = supervisor.openSession();
    ASSERT_EQ(id, 1) << supervisor.lastError().toStdString();
    ASSERT_TRUE(plays(id, 30, 1000));
    const SessionHandle *s = supervisor.session(id);
    EXPECT_EQ(s->misordered(), 0);
    EXPECT_GT(s->audioLevel(), 0.1); // a tone at 0.3: an RMS of about 0.21
    EXPECT_EQ(s->packetsLost(), 0);
}

TEST_F(SessionTest, ASessionWhoseNetworkStartsLateStillPlays)
{
    // The network thread is busy for longer than the playout delay and the lateness the
    // stages allow, so the session's network starts that long after the session opened.
    QObject *service = supervisor.workerObjects().constFirst();
    QMetaObject::invokeMethod(service, [] { QThread::msleep(300); }, Qt::QueuedConnection);
    const int id = supervisor.openSession();
    ASSERT_NE(id, 0);
    EXPECT_TRUE(plays(id, 10, 500));
}

TEST_F(SessionTest, ASessionWhoseNetworkStallsStillPlaysAfterIt)
{
    const int id = supervisor.openSession();
    ASSERT_NE(id, 0);
    ASSERT_TRUE(plays(id, 5, 200));
    // The network thread stalls for longer than the stages allow a packet to be late, as a
    // loaded machine stalls it: the sender's timers miss their ticks. What it sends after the
    // stall is captured then, so it plays; what was due during the stall is lost.
    QObject *service = supervisor.workerObjects().constFirst();
    QMetaObject::invokeMethod(service, [] { QThread::msleep(400); }, Qt::QueuedConnection);
    const SessionHandle *s = supervisor.session(id);
    EXPECT_TRUE(plays(id, s->framesShown() + 30, s->audioPlayedMs() + 1000))
            << s->framesShown() << " frames shown, " << s->audioPlayedMs() << " ms played";
}

TEST_F(SessionTest, ClosingASessionStopsEveryThreadItStarted)
{
    const int before = ThreadCount::running();
    const int id = supervisor.openSession();
    ASSERT_NE(id, 0) << supervisor.lastError().toStdString();
    // Two decoders, the audio queue, the audio device and the video buffer.
    EXPECT_TRUE(QTest::qWaitFor([&] { return ThreadCount::running() == before + 5; }, Patience))
            << ThreadCount::running() << " threads, " << before << " before";
    ASSERT_TRUE(supervisor.closeSession(id));
    // closeSession() waits for each thread, so they have all stopped once it returns.
    EXPECT_EQ(ThreadCount::running(), before);
    EXPECT_EQ(supervisor.session(id), nullptr);
}

TEST_F(SessionTest, ASessionThatCantKeepUpStillCloses)
{
    // Each packet takes 30 ms to decode, so the decoders' queues fill and stay full: closing
    // must not wait on a full queue.
    supervisor.setProperty("decodeCostUs", 30000);
    const int before = ThreadCount::running();
    const int id = supervisor.openSession();
    ASSERT_NE(id, 0);
    const Stage *decoder = supervisor.session(id)->audio()->find(QStringLiteral("decode"));
    ASSERT_TRUE(QTest::qWaitFor([&] { return decoder->dropped() > 0; }, Patience));
    ASSERT_TRUE(supervisor.closeSession(id));
    EXPECT_EQ(ThreadCount::running(), before);
}

TEST_F(SessionTest, StagesGoIntoARunningPipeline)
{
    const int id = supervisor.openSession();
    ASSERT_NE(id, 0);
    SessionHandle *s = supervisor.session(id);
    ASSERT_TRUE(plays(id, 5, 200));

    EXPECT_EQ(s->insertStage(QStringLiteral("video"), 2, QStringLiteral("tap")), QString());
    EXPECT_EQ(s->insertStage(QStringLiteral("audio"), 3, QStringLiteral("gain -6")), QString());
    EXPECT_EQ(s->insertStage(QStringLiteral("audio"), 4, QStringLiteral("tap")), QString());
    EXPECT_EQ(s->videoPipeline(),
              QStringLiteral("video: depacketize ! decode ! tap ! deinterlace ! scale 640x360 ! "
                             "buffer ! render"));
    EXPECT_EQ(s->audioPipeline(),
              QStringLiteral("audio: depacketize ! decode ! resample 48000 ! gain -6 ! tap ! "
                             "queue ! device"));

    // What goes in passes through the new stages, and on to the end of the line: to the
    // video buffer, which shows a frame or, if it came too late, drops it. Whether it comes
    // in time depends on keeping up in real time (not so under a sanitizer).
    const Stage *tap = s->video()->find(QStringLiteral("tap"));
    const Stage *buffer = s->video()->find(QStringLiteral("buffer"));
    ASSERT_NE(buffer, nullptr);
    const auto reached = [buffer] { return buffer->processed() + buffer->dropped(); };
    const qint64 before = reached();
    EXPECT_TRUE(QTest::qWaitFor([&] { return tap->processed() >= 10 && reached() >= before + 10; },
                                Patience));
    // At 6 dB less, the tone's RMS is about 0.21 / 2. Read where it leaves the gain, not at
    // the device, whose level depends on keeping up in real time (not so under a sanitizer).
    // The audio pipeline's only tap, so a Tap (no RTTI here, and Tap has no metaobject).
    const Stage *audioTap = s->audio()->find(QStringLiteral("tap"));
    ASSERT_NE(audioTap, nullptr);
    const auto *level = static_cast<const Tap *>(audioTap);
    EXPECT_TRUE(QTest::qWaitFor([&] { return level->level() > 0.05 && level->level() < 0.15; },
                                Patience))
            << level->level();

    EXPECT_TRUE(s->insertStage(QStringLiteral("audio"), 2, QStringLiteral("queue"))
                        .contains(QStringLiteral("can't be inserted")));
    EXPECT_TRUE(s->insertStage(QStringLiteral("video"), 9, QStringLiteral("tap"))
                        .contains(QStringLiteral("before stages 0 to 6")));
    EXPECT_TRUE(s->insertStage(QStringLiteral("video"), 1, QStringLiteral("deinterlace"))
                        .contains(QStringLiteral("must come after decode")));
    EXPECT_TRUE(s->insertStage(QStringLiteral("video"), 2, QStringLiteral("gain -6"))
                        .contains(QStringLiteral("not a stage of video pipelines")));
    EXPECT_TRUE(s->insertStage(QStringLiteral("radio"), 2, QStringLiteral("tap"))
                        .contains(QStringLiteral("\"audio\" or \"video\"")));
}

TEST_F(SessionTest, AudioPlaysInOrderAcrossTheSequenceWrap)
{
    // The audio sequence numbers go from 65500 past 65535 to 0 after 36 packets, 0.7 s.
    supervisor.setFirstSequence(65500);
    const int id = supervisor.openSession();
    ASSERT_NE(id, 0);
    ASSERT_TRUE(plays(id, 10, 1500));
    const SessionHandle *s = supervisor.session(id);
    EXPECT_EQ(s->misordered(), 0);
    // No buffer dropped as old, which a wrong wrap would make them: those dropped for being
    // late depend on keeping up in real time, which a loaded machine doesn't.
    const auto *queue = qobject_cast<const AudioQueue *>(s->audio()->find(QStringLiteral("queue")));
    ASSERT_NE(queue, nullptr);
    EXPECT_EQ(queue->dropped() - queue->droppedLate(), 0)
            << queue->droppedLate() << " dropped late";
}

TEST_F(SessionTest, LostVideoIsRecoveredWithAKeyFrame)
{
    supervisor.setProperty("lossPercent", 20.0);
    const int id = supervisor.openSession();
    ASSERT_NE(id, 0);
    const SessionHandle *s = supervisor.session(id);
    // A lost packet spoils the frames after it until a key frame, which the decoder asks for.
    ASSERT_TRUE(QTest::qWaitFor([&] { return s->keyFrameRequests() > 0; }, Patience));
    const qint64 frames = s->framesShown();
    EXPECT_TRUE(QTest::qWaitFor([&] { return s->framesShown() > frames + 5; }, Patience));
}
