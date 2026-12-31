// state_wait / state_snapshot / state_diff.

#include <sonde/introspectiontools.h>
#include <sonde/objecttree.h>
#include <sonde/server.h>

#include "testobject.h"
#include "testsupport.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QJsonDocument>
#include <QtCore/QPointer>
#include <QtCore/QTimer>

#include <gtest/gtest.h>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief Fixture with the introspection tools and a small TestObject tree under the application.
class StateTest : public ::testing::Test
{
protected:
    /// @brief Installs the tools and builds the tree.
    void SetUp() override
    {
        name = uniqueName(QStringLiteral("state"));
        installIntrospectionTools(server);
        ASSERT_TRUE(server.listenLocal(name));
        root = new TestObject(QCoreApplication::instance(), QStringLiteral("stateRoot"));
        target = new TestObject(root, QStringLiteral("stateTarget"));
        target->m_text = QStringLiteral("loading");
        client = std::make_unique<LocalClient>(name);
        client->initialize();
    }

    /// @brief Deletes the tree.
    void TearDown() override { delete root; }

    /// @brief Calls a tool and returns its result.
    QJsonObject call(const QString &tool, const QJsonObject &args)
    {
        return client->callTool(tool, args, 10000);
    }
    /// @brief Calls a tool and returns its text.
    QString text(const QString &tool, const QJsonObject &args)
    {
        return resultText(call(tool, args));
    }
    /// @brief Calls a tool and returns its structured content.
    QJsonObject structured(const QString &tool, const QJsonObject &args)
    {
        return call(tool, args).value(QStringLiteral("structuredContent")).toObject();
    }

    Server server; ///< Server under test.
    QString name; ///< Local socket name.
    TestObject *root = nullptr; ///< "stateRoot", child of the application.
    TestObject *target = nullptr; ///< "stateTarget", text "loading".
    std::unique_ptr<LocalClient> client; ///< Initialized client.
};

} // namespace

namespace {

/// @brief @p o as text, for a failed expectation.
std::string dump(const QJsonObject &o)
{
    return QJsonDocument(o).toJson().toStdString();
}

/// @brief The whole reply to a tools/call, its error text included, for a failed expectation.
std::string replyOf(const QJsonObject &result)
{
    return resultText(result).toStdString();
}

} // namespace

TEST_F(StateTest, RecordFlagsAHitchAndAJump)
{
    // Design 0042: a number that steps by 1 every 20 ms, with one pause and one jump. The
    // number has no change signal, so it is read every 10 ms: a busy machine can merge a few
    // steps into one, so the test looks for the planted jump, the largest, not for one only.
    auto *ticker = new QTimer(target);
    int ticks = 0;
    QObject::connect(ticker, &QTimer::timeout, target, [this, &ticks, ticker] {
        ++ticks;
        if (ticks == 10) {
            ticker->setInterval(150); // one late change: a hitch
            return;
        }
        ticker->setInterval(20);
        target->m_number += ticks == 20 ? 100 : 1; // one large step: a jump
    });
    ticker->start(20);
    const QJsonObject reply =
            call(QStringLiteral("state_record"),
                 { { QStringLiteral("objects"),
                     QJsonObject{ { QStringLiteral("t"), QStringLiteral("stateTarget") } } },
                   { QStringLiteral("series"), QJsonArray{ QStringLiteral("t.number") } },
                   { QStringLiteral("durationMs"), 900 } });
    ticker->stop();
    ASSERT_FALSE(reply.value(QStringLiteral("isError")).toBool()) << replyOf(reply);
    const QJsonObject r = reply.value(QStringLiteral("structuredContent")).toObject();
    const QJsonObject series = r.value(QStringLiteral("series")).toArray().at(0).toObject();
    EXPECT_GT(series.value(QStringLiteral("changes")).toInt(), 20) << dump(r);
    double largest = 0;
    for (const auto &j : series.value(QStringLiteral("jumps")).toArray())
        largest = qMax(largest, j.toObject().value(QStringLiteral("step")).toDouble());
    EXPECT_GE(largest, 100) << dump(r);
    EXPECT_GE(series.value(QStringLiteral("hitches")).toArray().size(), 1) << dump(r);
    EXPECT_TRUE(r.value(QStringLiteral("$message")).toString().contains(QStringLiteral("t.number")))
            << dump(r);
}

// Design 0092: when an object along a path changes, the new one's changes are heard, and the
// old one's are not. Every step has a change signal, so nothing is read at an interval.
TEST_F(StateTest, RecordFollowsAPathWhoseObjectChanges)
{
    auto *holder = new SondeTest::MoverHolder(target);
    holder->setObjectName(QStringLiteral("holder"));
    auto *first = new SondeTest::Mover(target);
    auto *second = new SondeTest::Mover(target);
    holder->setMover(first);
    // All at once, once the recording runs: the first mover moves 10 times while held, then
    // the second is held and moves 40 times, while the first moves on 60 times, unheard.
    QTimer::singleShot(100, target, [&] {
        for (int i = 1; i <= 10; ++i)
            first->setX(i);
        holder->setMover(second);
        for (int i = 1; i <= 40; ++i)
            second->setX(i);
        for (int i = 1; i <= 60; ++i)
            first->setX(1000 + i);
    });
    const QJsonObject reply =
            call(QStringLiteral("state_record"),
                 { { QStringLiteral("objects"),
                     QJsonObject{ { QStringLiteral("h"), QStringLiteral("holder") } } },
                   { QStringLiteral("series"), QJsonArray{ QStringLiteral("h.mover.x") } },
                   { QStringLiteral("durationMs"), 400 } });
    ASSERT_FALSE(reply.value(QStringLiteral("isError")).toBool()) << replyOf(reply);
    const QJsonObject r = reply.value(QStringLiteral("structuredContent")).toObject();
    const QJsonObject series = r.value(QStringLiteral("series")).toArray().at(0).toObject();
    // 10 moves, the switch, 40 moves: 51 changes. Hearing the first after the switch would
    // add 60.
    EXPECT_EQ(series.value(QStringLiteral("changes")).toInt(), 51) << dump(r);
}

TEST_F(StateTest, RecordJoinsALatitudeAndLongitudeIntoMetres)
{
    // A coordinate gadget moving about 1.2 m each change, once about 110 m: the largest jump,
    // in metres (read every 10 ms, as the number above).
    SondeTest::Coordinate where{ 64.0, -22.0 };
    target->setProperty("where", QVariant::fromValue(where));
    auto *mover = new QTimer(target);
    int moves = 0;
    QObject::connect(mover, &QTimer::timeout, target, [this, &moves, &where] {
        ++moves;
        where.latitude += moves == 15 ? 0.001 : 0.00001;
        where.longitude += 0.00001;
        target->setProperty("where", QVariant::fromValue(where));
    });
    mover->start(20);
    // One join of two paths, built with append(): QJsonArray{ QJsonArray{...} } is a copy of
    // the inner array on some compilers (a single braced element of the same type), not a
    // list holding it.
    QJsonArray join;
    join.append(
            QJsonArray{ QStringLiteral("t.where.latitude"), QStringLiteral("t.where.longitude") });
    const QJsonObject reply =
            call(QStringLiteral("state_record"),
                 { { QStringLiteral("objects"),
                     QJsonObject{ { QStringLiteral("t"), QStringLiteral("stateTarget") } } },
                   { QStringLiteral("join"), join },
                   { QStringLiteral("durationMs"), 700 } });
    mover->stop();
    ASSERT_FALSE(reply.value(QStringLiteral("isError")).toBool()) << replyOf(reply);
    const QJsonObject r = reply.value(QStringLiteral("structuredContent")).toObject();
    const QJsonObject series = r.value(QStringLiteral("series")).toArray().at(0).toObject();
    // Named by what the paths share, once, then their ends; the paths themselves are kept.
    EXPECT_EQ(series.value(QStringLiteral("series")).toString(),
              QStringLiteral("t.where.latitude+longitude"));
    EXPECT_EQ(series.value(QStringLiteral("paths")).toArray(),
              (QJsonArray{ QStringLiteral("t.where.latitude"),
                           QStringLiteral("t.where.longitude") }));
    EXPECT_EQ(series.value(QStringLiteral("stepUnit")).toString(), QStringLiteral("metres"));
    EXPECT_NEAR(series.value(QStringLiteral("medianStep")).toDouble(), 1.24, 0.1) << dump(r);
    double largest = 0;
    for (const auto &j : series.value(QStringLiteral("jumps")).toArray())
        largest = qMax(largest, j.toObject().value(QStringLiteral("step")).toDouble());
    EXPECT_GT(largest, 100) << dump(r);
}

TEST_F(StateTest, RecordRefusesWhatItCantRead)
{
    const auto fails = [this](const QJsonObject &args) {
        return call(QStringLiteral("state_record"), args).value(QStringLiteral("isError")).toBool();
    };
    const QJsonObject t{ { QStringLiteral("t"), QStringLiteral("stateTarget") } };
    EXPECT_TRUE(fails({ { QStringLiteral("objects"), t },
                        { QStringLiteral("series"), QJsonArray{ QStringLiteral("u.number") } } }));
    EXPECT_TRUE(fails({ { QStringLiteral("objects"), t },
                        { QStringLiteral("series"), QJsonArray{ QStringLiteral("t.nothing") } } }));
    EXPECT_TRUE(fails({ { QStringLiteral("objects"), t } }));
}

TEST_F(StateTest, WaitsForAPropertyValue)
{
    QTimer::singleShot(150, target, [this] { target->m_text = QStringLiteral("done"); });
    const QJsonObject r = structured(QStringLiteral("state_wait"),
                                     { { QStringLiteral("object"), QStringLiteral("stateTarget") },
                                       { QStringLiteral("property"), QStringLiteral("text") },
                                       { QStringLiteral("equals"), QStringLiteral("done") } });
    EXPECT_TRUE(r.value(QStringLiteral("met")).toBool());
    EXPECT_GE(r.value(QStringLiteral("waitedMs")).toInt(), 100);
    EXPECT_EQ(r.value(QStringLiteral("value")).toString(), QStringLiteral("done"));

    // Already true: met on the first check. With no time to wait, a condition that wasn't
    // would be answered unmet; the time the check took isn't the point (it was 1 ms under
    // ThreadSanitizer).
    EXPECT_TRUE(structured(QStringLiteral("state_wait"),
                           { { QStringLiteral("object"), QStringLiteral("stateTarget") },
                             { QStringLiteral("property"), QStringLiteral("text") },
                             { QStringLiteral("contains"), QStringLiteral("on") },
                             { QStringLiteral("timeoutMs"), 0 } })
                        .value(QStringLiteral("met"))
                        .toBool());
}

TEST_F(StateTest, TruthyNotEqualsAndListContains)
{
    target->m_number = 3;
    EXPECT_TRUE(structured(QStringLiteral("state_wait"),
                           { { QStringLiteral("object"), QStringLiteral("stateTarget") },
                             { QStringLiteral("property"), QStringLiteral("number") } })
                        .value(QStringLiteral("met"))
                        .toBool()); // non-zero is true
    EXPECT_TRUE(structured(QStringLiteral("state_wait"),
                           { { QStringLiteral("object"), QStringLiteral("stateTarget") },
                             { QStringLiteral("property"), QStringLiteral("number") },
                             { QStringLiteral("notEquals"), 4 } })
                        .value(QStringLiteral("met"))
                        .toBool());
    target->m_list = { QStringLiteral("a"), QStringLiteral("b") };
    EXPECT_TRUE(structured(QStringLiteral("state_wait"),
                           { { QStringLiteral("object"), QStringLiteral("stateTarget") },
                             { QStringLiteral("property"), QStringLiteral("list") },
                             { QStringLiteral("contains"), QStringLiteral("b") } })
                        .value(QStringLiteral("met"))
                        .toBool());
    target->m_enabled = false;
    EXPECT_FALSE(structured(QStringLiteral("state_wait"),
                            { { QStringLiteral("object"), QStringLiteral("stateTarget") },
                              { QStringLiteral("property"), QStringLiteral("enabled") },
                              { QStringLiteral("timeoutMs"), 0 } })
                         .value(QStringLiteral("met"))
                         .toBool());
}

// Design 0092: a spec that doesn't parse fails the call, rather than being "gone" at once.
TEST_F(StateTest, ASpecThatDoesNotParseFails)
{
    for (const QString &key : { QStringLiteral("gone"), QStringLiteral("exists") }) {
        for (const QJsonValue &spec : { QJsonValue(QStringLiteral("QPushButton[text=Ok")),
                                        QJsonValue(QString()), QJsonValue(42) }) {
            const QJsonObject r = call(QStringLiteral("state_wait"),
                                       { { key, spec }, { QStringLiteral("timeoutMs"), 0 } });
            EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool())
                    << key.toStdString() << ' ' << replyOf(r);
        }
    }
    EXPECT_TRUE(call(QStringLiteral("state_wait"),
                     { { QStringLiteral("object"), QStringLiteral("a[b") },
                       { QStringLiteral("property"), QStringLiteral("text") } })
                        .value(QStringLiteral("isError"))
                        .toBool());
    // A spec that parses but matches nothing is still "gone".
    EXPECT_TRUE(structured(QStringLiteral("state_wait"),
                           { { QStringLiteral("gone"), QStringLiteral("#noSuchObject") } })
                        .value(QStringLiteral("met"))
                        .toBool());
}

TEST_F(StateTest, TimeoutIsAResultNotAnError)
{
    const QJsonObject r = call(QStringLiteral("state_wait"),
                               { { QStringLiteral("object"), QStringLiteral("stateTarget") },
                                 { QStringLiteral("property"), QStringLiteral("text") },
                                 { QStringLiteral("equals"), QStringLiteral("never") },
                                 { QStringLiteral("timeoutMs"), 200 } });
    EXPECT_FALSE(r.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("Timed out after")))
            << resultText(r).toStdString();
    EXPECT_TRUE(resultText(r).contains(QStringLiteral("text = \"loading\"")))
            << resultText(r).toStdString();
}

TEST_F(StateTest, WaitsForObjectsToAppearAndGo)
{
    QTimer::singleShot(100, root, [this] { new TestObject(root, QStringLiteral("lateComer")); });
    EXPECT_TRUE(structured(QStringLiteral("state_wait"),
                           { { QStringLiteral("exists"), QStringLiteral("lateComer") } })
                        .value(QStringLiteral("met"))
                        .toBool());
    // A property of an object that appears later.
    QTimer::singleShot(100, root, [this] {
        (new TestObject(root, QStringLiteral("later")))->m_text = QStringLiteral("x");
    });
    EXPECT_TRUE(structured(QStringLiteral("state_wait"),
                           { { QStringLiteral("object"), QStringLiteral("later") },
                             { QStringLiteral("property"), QStringLiteral("text") },
                             { QStringLiteral("equals"), QStringLiteral("x") } })
                        .value(QStringLiteral("met"))
                        .toBool());

    const QPointer<TestObject> doomed = new TestObject(root, QStringLiteral("doomed"));
    QTimer::singleShot(100, root, [doomed] { delete doomed.data(); });
    EXPECT_TRUE(structured(QStringLiteral("state_wait"),
                           { { QStringLiteral("gone"), QStringLiteral("doomed") } })
                        .value(QStringLiteral("met"))
                        .toBool());
}

TEST_F(StateTest, WaitUntilErrors)
{
    EXPECT_TRUE(call(QStringLiteral("state_wait"), { }).value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(call(QStringLiteral("state_wait"),
                     { { QStringLiteral("exists"), QStringLiteral("a") },
                       { QStringLiteral("gone"), QStringLiteral("b") } })
                        .value(QStringLiteral("isError"))
                        .toBool());
    EXPECT_TRUE(call(QStringLiteral("state_wait"),
                     { { QStringLiteral("property"), QStringLiteral("text") } })
                        .value(QStringLiteral("isError"))
                        .toBool());
    EXPECT_TRUE(call(QStringLiteral("state_wait"),
                     { { QStringLiteral("object"), QStringLiteral("stateTarget") },
                       { QStringLiteral("property"), QStringLiteral("text") },
                       { QStringLiteral("equals"), 1 },
                       { QStringLiteral("contains"), 2 } })
                        .value(QStringLiteral("isError"))
                        .toBool());
    const QString missing = text(QStringLiteral("state_wait"),
                                 { { QStringLiteral("object"), QStringLiteral("stateTarget") },
                                   { QStringLiteral("property"), QStringLiteral("nosuch") } });
    EXPECT_TRUE(missing.contains(QStringLiteral("has no property 'nosuch'")))
            << missing.toStdString();
}

TEST_F(StateTest, StillWithoutAGuiSeesNoInput)
{
    // Without the GUI module nothing delivers input: "still" waits settleMs (design 0179).
    QElapsedTimer whole;
    whole.start();
    const QJsonObject r =
            call(QStringLiteral("state_wait"),
                 { { QStringLiteral("still"), true }, { QStringLiteral("settleMs"), 60 } });
    const QJsonObject fields = r.value(QStringLiteral("structuredContent")).toObject();
    EXPECT_TRUE(fields.value(QStringLiteral("met")).toBool()) << resultText(r).toStdString();
    EXPECT_GE(static_cast<double>(whole.elapsed()), 60.0) << resultText(r).toStdString();
    EXPECT_TRUE(resultText(r).startsWith(QStringLiteral("No input arrived; still after")))
            << resultText(r).toStdString();
    // It waits for no condition, so one is refused.
    const QJsonObject both = call(QStringLiteral("state_wait"),
                                  { { QStringLiteral("still"), true },
                                    { QStringLiteral("exists"), QStringLiteral("stateTarget") } });
    EXPECT_TRUE(both.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(resultText(both).contains(QStringLiteral("not 'exists'")))
            << resultText(both).toStdString();
}

TEST_F(StateTest, DiffShowsChangesNewAndGoneObjects)
{
    const QPointer<TestObject> leaving = new TestObject(root, QStringLiteral("leaving"));
    const QString snap = structured(QStringLiteral("state_snapshot"),
                                    { { QStringLiteral("root"), QStringLiteral("stateRoot") } })
                                 .value(QStringLiteral("snapshot"))
                                 .toString();
    EXPECT_EQ(snap, QStringLiteral("s1"));
    EXPECT_TRUE(text(QStringLiteral("state_diff"), { { QStringLiteral("from"), snap } })
                        .startsWith(QStringLiteral("No changes")));

    target->m_text = QStringLiteral("ready");
    target->m_number = 7;
    new TestObject(root, QStringLiteral("arrived"));
    delete leaving.data();
    const QString t = text(QStringLiteral("state_diff"), { { QStringLiteral("from"), snap } });
    EXPECT_TRUE(t.contains(QStringLiteral("#stateTarget: text \"loading\" -> \"ready\"")))
            << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("#stateTarget: number 0 -> 7"))) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("+ "))) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("#arrived (new)"))) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("#leaving (gone)"))) << t.toStdString();

    const QString ignored =
            text(QStringLiteral("state_diff"),
                 { { QStringLiteral("from"), snap },
                   { QStringLiteral("ignore"), QJsonArray{ QStringLiteral("number") } } });
    EXPECT_FALSE(ignored.contains(QStringLiteral("number 0"))) << ignored.toStdString();
    const QString capped =
            text(QStringLiteral("state_diff"),
                 { { QStringLiteral("from"), snap }, { QStringLiteral("maxChanges"), 1 } });
    EXPECT_TRUE(capped.contains(QStringLiteral("more not listed (raise maxChanges")))
            << capped.toStdString();
}

TEST_F(StateTest, DiffLeavesOutPropertiesThatChangeWithTime)
{
    auto *timer = new QTimer(root);
    timer->setObjectName(QStringLiteral("ticking"));
    timer->setTimerType(Qt::PreciseTimer);
    timer->start(60000);
    const QString snap = structured(QStringLiteral("state_snapshot"),
                                    { { QStringLiteral("root"), QStringLiteral("stateRoot") } })
                                 .value(QStringLiteral("snapshot"))
                                 .toString();
    // Wait until the remaining time has gone down since the snapshot, so it differs.
    const int atSnapshot = timer->remainingTime();
    while (timer->remainingTime() == atSnapshot)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    const QString t = text(QStringLiteral("state_diff"), { { QStringLiteral("from"), snap } });
    EXPECT_TRUE(t.startsWith(QStringLiteral("No changes"))) << t.toStdString();
}

TEST_F(StateTest, CompareTwoSnapshotsAndKeepTheLatestFive)
{
    const QString a = structured(QStringLiteral("state_snapshot"),
                                 { { QStringLiteral("root"), QStringLiteral("stateRoot") } })
                              .value(QStringLiteral("snapshot"))
                              .toString();
    target->m_real = 2.5;
    const QString b = structured(QStringLiteral("state_snapshot"),
                                 { { QStringLiteral("root"), QStringLiteral("stateRoot") } })
                              .value(QStringLiteral("snapshot"))
                              .toString();
    target->m_real = 9;
    const QString t = text(QStringLiteral("state_diff"),
                           { { QStringLiteral("from"), a }, { QStringLiteral("to"), b } });
    EXPECT_TRUE(t.contains(QStringLiteral("real 0 -> 2.5"))) << t.toStdString(); // not the later 9
    EXPECT_TRUE(t.contains(QStringLiteral("from s1 to s2"))) << t.toStdString();

    for (int i = 0; i < 5; ++i) {
        call(QStringLiteral("state_snapshot"),
             { { QStringLiteral("root"), QStringLiteral("stateRoot") } });
    }
    const QString gone = text(QStringLiteral("state_diff"), { { QStringLiteral("from"), a } });
    EXPECT_TRUE(
            gone.contains(QStringLiteral("No snapshot 's1'. Snapshots kept: s3, s4, s5, s6, s7")))
            << gone.toStdString();
    EXPECT_TRUE(call(QStringLiteral("state_diff"),
                     { { QStringLiteral("from"), QStringLiteral("s7") },
                       { QStringLiteral("to"), QStringLiteral("x") } })
                        .value(QStringLiteral("isError"))
                        .toBool());
}

TEST_F(StateTest, SnapshotRoots)
{
    EXPECT_TRUE(call(QStringLiteral("state_snapshot"),
                     { { QStringLiteral("root"), QStringLiteral("nobody") } })
                        .value(QStringLiteral("isError"))
                        .toBool());
    const auto *temp = new TestObject(root, QStringLiteral("tempRoot"));
    const QString snap = structured(QStringLiteral("state_snapshot"),
                                    { { QStringLiteral("root"), QStringLiteral("tempRoot") } })
                                 .value(QStringLiteral("snapshot"))
                                 .toString();
    delete temp;
    EXPECT_TRUE(text(QStringLiteral("state_diff"), { { QStringLiteral("from"), snap } })
                        .contains(QStringLiteral("root is gone")));
    // The whole tree, with a small limit.
    EXPECT_TRUE(text(QStringLiteral("state_snapshot"), { { QStringLiteral("maxObjects"), 1 } })
                        .contains(QStringLiteral("Stopped at 1")));
}

TEST_F(StateTest, DiffAgainstNowUsesTheSnapshotsLimit)
{
    // Regression: "now" was taken with a larger limit, so every object past the
    // snapshot's limit showed as new.
    for (int i = 0; i < 20; ++i)
        new TestObject(root, QStringLiteral("filler%1").arg(i));
    const QString snap = structured(QStringLiteral("state_snapshot"),
                                    { { QStringLiteral("root"), QStringLiteral("stateRoot") },
                                      { QStringLiteral("maxObjects"), 5 } })
                                 .value(QStringLiteral("snapshot"))
                                 .toString();
    const QString t = text(QStringLiteral("state_diff"), { { QStringLiteral("from"), snap } });
    EXPECT_TRUE(t.startsWith(QStringLiteral("No changes"))) << t.toStdString();
    EXPECT_TRUE(t.contains(QStringLiteral("Snapshots stop at 5 objects"))) << t.toStdString();
}
