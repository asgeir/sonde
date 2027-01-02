// What an input logged (design 0131): the input tools, object_invoke and object_set end their
// replies with the events since the input began, warnings first, the steady categories
// counted, and their count and start in `logged` and `sinceSequence`.

#include "guifixture.h"

#include <sonde/eventsource.h>
#include <sonde/stalleventsource.h>

#include <QtCore/QDateTime>
#include <QtCore/QJsonArray>
#include <QtCore/QLoggingCategory>
#include <QtCore/QRegularExpression>

#include <chrono>

using namespace SondeTest;

namespace {

Q_LOGGING_CATEGORY(lcClick, "test.click")
Q_LOGGING_CATEGORY(lcSteady, "test.steady")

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

/// @brief The lines of the reply's "Logged:" block, without their indent.
QStringList loggedOf(const QJsonObject &result)
{
    const QString message = messageOf(result);
    const QRegularExpressionMatch m =
            QRegularExpression(QStringLiteral("\nLogged(, warnings first)?:\n")).match(message);
    if (!m.hasMatch())
        return { };
    QStringList lines;
    for (const QString &line : message.mid(m.capturedEnd()).split(u'\n')) {
        if (!line.startsWith(QStringLiteral("  ")))
            break;
        lines << line.mid(2);
    }
    return lines;
}

/// @brief The structured content's @p key, as a number, or -1 if it has none.
qint64 fieldOf(const QJsonObject &result, const char *key)
{
    return result.value(QStringLiteral("structuredContent"))
            .toObject()
            .value(QLatin1StringView(key))
            .toInteger(-1);
}

} // namespace

/// @brief The widget-only fixture, whose button logs what @p onPress says.
class InputLogged : public GuiTest
{
protected:
    /// @brief With a stalls source that reports no real stall, before installStandardTools()
    ///        would add one that does. These tests count the events an input logged, and
    ///        emit their own stalls; a real one on a busy machine, whose process was paused
    ///        for 300 ms during the input, is rightly logged too, and was counted.
    void SetUp() override
    {
        auto *stalls = new Sonde::StallEventSource(std::chrono::hours(1));
        stalls->setOngoingAfter(std::chrono::milliseconds::zero());
        server.addEventSource(stalls);
        GuiTest::SetUp();
    }

    /// @brief Without the QML window.
    bool withQuick() const override { return false; }

    /// @brief Makes the button run @p log when pressed.
    void onPress(std::function<void()> log)
    {
        QObject::connect(button, &QPushButton::clicked, form.get(), std::move(log));
    }

    /// @brief Clicks the button.
    QJsonObject click()
    {
        return call(QStringLiteral("input_click"),
                    { { QStringLiteral("object"), QStringLiteral("button") } });
    }
};

TEST_F(InputLogged, AClickSaysWhatItLogged)
{
    onPress([] { qCInfo(lcClick) << "Order placed"; });
    const QJsonObject r = click();
    const QStringList lines = loggedOf(r);
    ASSERT_EQ(lines.size(), 1) << messageOf(r).toStdString();
    EXPECT_TRUE(messageOf(r).contains(QStringLiteral("\nLogged:\n"))) << messageOf(r).toStdString();
    EXPECT_TRUE(lines.at(0).contains(QStringLiteral("info log[test.click]: Order placed (")))
            << lines.at(0).toStdString();
    EXPECT_TRUE(lines.at(0).contains(QStringLiteral(" (test_inputlogged.cpp:")))
            << "where it was logged, by file name, not the data's full path: "
            << lines.at(0).toStdString();
    EXPECT_EQ(fieldOf(r, "logged"), 1);
    const qint64 since = fieldOf(r, "sinceSequence");
    // sinceSequence is before it: the focus event the click caused may come between.
    const qint64 sequence = lines.at(0).section(u' ', 0, 0).mid(1).toLongLong();
    EXPECT_GT(sequence, since) << lines.at(0).toStdString();
    EXPECT_GT(since, 0);
}

TEST_F(InputLogged, NothingLoggedSaysNothing)
{
    const QJsonObject r = click();
    EXPECT_FALSE(messageOf(r).contains(QStringLiteral("Logged:"))) << messageOf(r).toStdString();
    EXPECT_EQ(fieldOf(r, "logged"), -1);
    EXPECT_EQ(fieldOf(r, "sinceSequence"), -1);
}

TEST_F(InputLogged, WarningsComeFirstAndTheRestAreInEventRead)
{
    onPress([] {
        for (int i = 0; i < 6; ++i)
            qCInfo(lcClick) << "step" << i;
        qCWarning(lcClick) << "the disk is full";
    });
    const QJsonObject r = click();
    const QStringList lines = loggedOf(r);
    ASSERT_EQ(lines.size(), 6) << messageOf(r).toStdString();
    // Said, as the warning's number then comes before the others' (tour run 17).
    EXPECT_TRUE(messageOf(r).contains(QStringLiteral("\nLogged, warnings first:\n")))
            << messageOf(r).toStdString();
    EXPECT_TRUE(lines.at(0).contains(QStringLiteral("warning log[test.click]: the disk is full")))
            << lines.at(0).toStdString();
    EXPECT_TRUE(lines.at(1).contains(QStringLiteral(": step 0"))) << lines.at(1).toStdString();
    const qint64 since = fieldOf(r, "sinceSequence");
    EXPECT_EQ(lines.at(5),
              QStringLiteral("(2 more: event_read {\"sinceSequence\": %1})").arg(since));
    EXPECT_EQ(fieldOf(r, "logged"), 7);
    const QJsonObject read =
            call(QStringLiteral("event_read"),
                 { { QStringLiteral("sinceSequence"), since },
                   { QStringLiteral("sources"), QJsonArray{ QStringLiteral("log") } } })
                    .value(QStringLiteral("structuredContent"))
                    .toObject();
    EXPECT_EQ(read.value(QStringLiteral("events")).toArray().size(), 7);
}

TEST_F(InputLogged, AStallOverBeforeTheClickIsLeftOut)
{
    // A stall's event comes once the block is over, after the sampler's next tick: one that
    // ended just before the click is added during it, as the stall source's events are.
    Sonde::EventSource *stalls = nullptr;
    for (Sonde::EventSource *source : server.eventSources()) {
        if (source->name() == QLatin1StringView("stalls"))
            stalls = source;
    }
    ASSERT_NE(stalls, nullptr);
    const auto stall = [stalls](qint64 beganMsAgo, qint64 blockedMs, const QString &what) {
        stalls->emitEvent(Sonde::LogLevel::Warning, what, QString(),
                          { { QStringLiteral("blockedMs"), blockedMs },
                            { QStringLiteral("beganAt"),
                              QDateTime::currentDateTime()
                                      .addMSecs(-beganMsAgo)
                                      .toString(Qt::ISODateWithMs) } });
    };
    onPress([stall] {
        stall(2000, 300, QStringLiteral("blocked before the click"));
        // Within a tick of the click: the click may have caused it.
        stall(50, 30, QStringLiteral("blocked by the click"));
    });
    const QJsonObject r = click();
    const QString message = messageOf(r);
    EXPECT_FALSE(message.contains(QStringLiteral("blocked before the click")))
            << message.toStdString();
    EXPECT_TRUE(message.contains(QStringLiteral("blocked by the click"))) << message.toStdString();
    EXPECT_EQ(fieldOf(r, "logged"), 1) << message.toStdString();
}

TEST_F(InputLogged, AStallIsOneLineWithHowToGetItsStacks)
{
    // Design 0149, D4: its stacks were 7 kB of a click's reply.
    Sonde::EventSource *stalls = nullptr;
    for (Sonde::EventSource *source : server.eventSources()) {
        if (source->name() == QLatin1StringView("stalls"))
            stalls = source;
    }
    ASSERT_NE(stalls, nullptr);
    onPress([stalls] {
        const QJsonArray frames{ QJsonObject{ { QStringLiteral("module"), 0 },
                                              { QStringLiteral("offset"), 0x40 } } };
        stalls->emitEvent(Sonde::LogLevel::Warning,
                          QStringLiteral("The main thread was blocked for about 900 ms; 1 stack "
                                         "sample(s):\n  at 300 ms:\n    app+0x40\n"
                                         "Inside Sonde's `input_click` call (ran 1.0 s)."),
                          QString(),
                          { { QStringLiteral("blockedMs"), 900 },
                            { QStringLiteral("beganAt"),
                              QDateTime::currentDateTime().toString(Qt::ISODateWithMs) },
                            { QStringLiteral("samples"),
                              QJsonArray{ QJsonObject{ { QStringLiteral("atMs"), 300 },
                                                       { QStringLiteral("frames"), frames } } } },
                            { QStringLiteral("modules"),
                              QJsonArray{ QJsonObject{
                                      { QStringLiteral("name"), QStringLiteral("app") } } } } });
    });
    const QJsonObject r = click();
    const QStringList lines = loggedOf(r);
    ASSERT_EQ(lines.size(), 1) << messageOf(r).toStdString();
    EXPECT_TRUE(lines.at(0).endsWith(
            QStringLiteral("blocked for about 900 ms; 1 stack sample(s): event_read "
                           "{\"sources\": [\"stalls\"], \"sinceSequence\": %1}. Inside "
                           "Sonde's `input_click` call (ran 1.0 s).")
                    .arg(fieldOf(r, "sinceSequence"))))
            << lines.at(0).toStdString();
}

TEST_F(InputLogged, ACategoryThatLogsSteadilyIsCounted)
{
    // Three lines in the two seconds before, as a poller writes, and one during the click.
    for (int i = 0; i < 3; ++i)
        qCInfo(lcSteady) << "poll" << i;
    onPress([] {
        qCInfo(lcSteady) << "poll 3";
        qCInfo(lcClick) << "Order placed";
    });
    const QJsonObject r = click();
    const QStringList lines = loggedOf(r);
    ASSERT_EQ(lines.size(), 2) << messageOf(r).toStdString();
    EXPECT_TRUE(lines.at(0).contains(QStringLiteral("log[test.click]: Order placed")))
            << lines.at(0).toStdString();
    EXPECT_EQ(lines.at(1),
              QStringLiteral("(and 1 from categories that were logging before: log[test.steady])"));
    EXPECT_EQ(fieldOf(r, "logged"), 2);
}

TEST_F(InputLogged, AWarningInASteadyCategoryIsListed)
{
    // A category that logs steadily, as uncategorized qDebug()s often do, still has its
    // warnings listed: they say what went wrong.
    for (int i = 0; i < 3; ++i)
        qCInfo(lcSteady) << "poll" << i;
    onPress([] {
        qCInfo(lcSteady) << "poll 3";
        qCWarning(lcSteady) << "save failed";
    });
    const QJsonObject r = click();
    const QStringList lines = loggedOf(r);
    ASSERT_EQ(lines.size(), 2) << messageOf(r).toStdString();
    // Nothing listed moved ahead of another, so the header doesn't say "warnings first".
    EXPECT_TRUE(messageOf(r).contains(QStringLiteral("\nLogged:\n"))) << messageOf(r).toStdString();
    EXPECT_TRUE(lines.at(0).contains(QStringLiteral("warning log[test.steady]: save failed")))
            << lines.at(0).toStdString();
    EXPECT_EQ(lines.at(1),
              QStringLiteral("(and 1 from categories that were logging before: log[test.steady])"));
}

TEST_F(InputLogged, OneLineBeforeIsNotSteady)
{
    // The agent's previous action logged once in the same category: that isn't a poller.
    qCInfo(lcClick) << "Order placed";
    onPress([] { qCInfo(lcClick) << "Order placed"; });
    const QStringList lines = loggedOf(click());
    ASSERT_EQ(lines.size(), 1);
    EXPECT_TRUE(lines.at(0).contains(QStringLiteral("log[test.click]: Order placed")))
            << lines.at(0).toStdString();
}

TEST_F(InputLogged, FocusIsLeftOutSinceTheReplyGivesItAlready)
{
    // The click moves focus from the edit to the button, which the focus source records.
    const QJsonObject r = click();
    for (const QString &line : loggedOf(r))
        EXPECT_FALSE(line.contains(QStringLiteral(" focus"))) << line.toStdString();
}

TEST_F(InputLogged, ObjectInvokeAndObjectSetSayWhatTheyLogged)
{
    onPress([] { qCInfo(lcClick) << "Order placed"; });
    QObject::connect(check, &QCheckBox::toggled, form.get(),
                     [](bool on) { qCInfo(lcClick) << "checked" << on; });
    const QJsonObject invoked = call(QStringLiteral("object_invoke"),
                                     { { QStringLiteral("object"), QStringLiteral("button") },
                                       { QStringLiteral("method"), QStringLiteral("click") } });
    EXPECT_EQ(loggedOf(invoked).size(), 1) << messageOf(invoked).toStdString();
    const QJsonObject set = call(QStringLiteral("object_set"),
                                 { { QStringLiteral("object"), QStringLiteral("check") },
                                   { QStringLiteral("property"), QStringLiteral("checked") },
                                   { QStringLiteral("value"), true } });
    ASSERT_EQ(loggedOf(set).size(), 1) << messageOf(set).toStdString();
    EXPECT_TRUE(loggedOf(set).at(0).contains(QStringLiteral(": checked true")))
            << loggedOf(set).at(0).toStdString();
}
