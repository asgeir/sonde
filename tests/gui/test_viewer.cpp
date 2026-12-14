// sonde-viewer's extension (design 0071): the window tools it adds, mirrors of the
// application's objects, writes through them, and the application's events. The
// "application" is a Server in this process, with Sonde::Core's tools only.

#include "daemonclient.h"
#include "mirrors.h"
#include "remotemodel.h"
#include "upstream.h"
#include "viewer.h"

#include <sonde/eventsource.h>
#include <sonde/guitools.h>
#include <sonde/introspectiontools.h>
#include <sonde/objecttree.h>
#include <sonde/schema.h>
#include <sonde/server.h>
#include <sonde/session.h>

#include "testobject.h"
#include "testsupport.h"

#include <QtCore/QDeadlineTimer>
#include <QtCore/QEventLoop>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QTimer>
#include <QtGui/QGuiApplication>
#include <QtGui/QStandardItemModel>
#include <QtGui/QWindow>

#include <array>
#include <cstddef>
#include <new>
#include <gtest/gtest.h>

#include <memory>
#include <optional>

using namespace Sonde;
using namespace SondeTest;

namespace {

/// @brief How long a test waits for the viewer: a deadline, not a measurement.
constexpr int kDeadlineMs = 10000;

/// @brief Runs the event loop until @p done or the deadline. @return Whether it was done.
template <typename Done>
bool waitFor(Done done)
{
    const QDeadlineTimer deadline(kDeadlineMs);
    while (!done()) {
        if (deadline.hasExpired())
            return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    return true;
}

/// @brief The text of tool result @p result.
QString textOf(const QJsonObject &result)
{
    QString text;
    for (const auto &c : result.value(QStringLiteral("content")).toArray())
        text += c.toObject().value(QStringLiteral("text")).toString();
    return text;
}

/// @brief The titles of the windows ui_open made.
QStringList ownTitles()
{
    QStringList titles;
    for (const QWindow *w : QGuiApplication::allWindows()) {
        if (w->property("sondeCreatedWindow").toBool())
            titles << w->title();
    }
    return titles;
}

/// @brief A daemon (a Server with Core's tools, an event source and a TestObject) and a
///        viewer connected to it.
class ViewerTest : public ::testing::Test
{
protected:
    /// @brief Starts the daemon and the viewer, and connects them.
    void SetUp() override
    {
        name = uniqueName(QStringLiteral("viewer"));
        installIntrospectionTools(daemon);
        installModelTools(daemon);
        feed = new EventSource(QStringLiteral("feed"), QStringLiteral("Test events"), &daemon);
        daemon.addEventSource(feed);
        ASSERT_TRUE(daemon.listenLocal(name));
        target = new TestObject(QCoreApplication::instance(), QStringLiteral("vtarget"));

        QString error;
        ASSERT_TRUE(viewer.start(&error)) << error.toStdString();
        viewer.setUpstreamFactory(
                [n = name] { return std::make_unique<Bridge::LocalUpstream>(n); });
        viewer.connected();
        // What a client's tools/list of an application without windows gives.
        added = viewer.toolsToAdd(QJsonArray{
                QJsonObject{ { QStringLiteral("name"), QStringLiteral("object_inspect") } } });
    }

    /// @brief Closes the viewer's windows and deletes the target.
    void TearDown() override
    {
        call(QStringLiteral("ui_close"), { { QStringLiteral("all"), true } });
        delete target;
    }

    /// @brief Calls tool @p tool through the viewer and waits for its result; empty if the
    ///        viewer didn't take it or didn't answer.
    QJsonObject call(const QString &tool, const QJsonObject &args)
    {
        std::optional<QJsonObject> result;
        const bool taken = viewer.call(
                { { QStringLiteral("name"), tool }, { QStringLiteral("arguments"), args } },
                [&result](const QJsonObject &r) { result = r; });
        if (!taken || !waitFor([&] { return result.has_value(); }))
            return { };
        return result.value_or(QJsonObject());
    }

    /// @brief Opens a window of @p qml over the objects @p objects.
    QJsonObject open(const QString &qml, const QJsonObject &objects, int intervalMs = 50)
    {
        return call(QStringLiteral("ui_open"),
                    { { QStringLiteral("qml"), qml },
                      { QStringLiteral("objects"), objects },
                      { QStringLiteral("intervalMs"), intervalMs } });
    }

    Server daemon; ///< The application.
    QString name; ///< Its socket.
    EventSource *feed = nullptr; ///< Its events.
    TestObject *target = nullptr; ///< "vtarget", an object of the application.
    Viewer::ViewerExtension viewer; ///< Under test.
    QJsonArray added; ///< The tools it added.
};

} // namespace

TEST_F(ViewerTest, AddsTheWindowToolsTheApplicationLacks)
{
    QStringList names;
    QJsonObject openSchema;
    for (const auto &t : std::as_const(added)) {
        names << t.toObject().value(QStringLiteral("name")).toString();
        if (names.constLast() == QLatin1StringView("ui_open"))
            openSchema = t.toObject().value(QStringLiteral("inputSchema")).toObject();
    }
    EXPECT_EQ(names,
              (QStringList{ QStringLiteral("ui_open"), QStringLiteral("ui_close"),
                            QStringLiteral("ui_template_list"), QStringLiteral("ui_template_save"),
                            QStringLiteral("ui_template_delete"), QStringLiteral("window_list"),
                            QStringLiteral("window_screenshot") }));
    EXPECT_TRUE(openSchema.value(QStringLiteral("properties"))
                        .toObject()
                        .contains(QStringLiteral("intervalMs")));
    // The application's own tools stay the application's.
    EXPECT_FALSE(viewer.call({ { QStringLiteral("name"), QStringLiteral("object_inspect") } },
                             [](const QJsonObject &) { }));
}

TEST_F(ViewerTest, AnApplicationWithWindowsGetsNothingAdded)
{
    const QJsonArray none = viewer.toolsToAdd(
            QJsonArray{ QJsonObject{ { QStringLiteral("name"), QStringLiteral("ui_open") } },
                        QJsonObject{ { QStringLiteral("name"), QStringLiteral("window_list") } } });
    EXPECT_TRUE(none.isEmpty());
    EXPECT_FALSE(viewer.call({ { QStringLiteral("name"), QStringLiteral("ui_open") } },
                             [](const QJsonObject &) { }));
}

TEST_F(ViewerTest, AWidgetsApplicationsWindowToolsReachTheViewersWindowsToo)
{
    // Design 0114: an application with window_list and window_screenshot but no ui_open,
    // as a widgets application without Qt Quick. Its window_list lists one window.
    ToolDefinition list;
    list.name = QStringLiteral("window_list");
    list.description = QStringLiteral("The application's windows.");
    list.inputSchema = Schema::object({ });
    daemon.addTool(list, [](const QJsonObject &) {
        return ToolResult::structured(QJsonObject{
                { QStringLiteral("windows"),
                  QJsonArray{ QJsonObject{
                          { QStringLiteral("id"), QStringLiteral("@0x1") },
                          { QStringLiteral("title"), QStringLiteral("Chores") } } } } });
    });
    const QJsonArray more = viewer.toolsToAdd(QJsonArray{
            QJsonObject{ { QStringLiteral("name"), QStringLiteral("object_inspect") } },
            QJsonObject{ { QStringLiteral("name"), QStringLiteral("window_list") } },
            QJsonObject{ { QStringLiteral("name"), QStringLiteral("window_screenshot") } } });
    QStringList names;
    for (const auto &t : more)
        names << t.toObject().value(QStringLiteral("name")).toString();
    // Listed once, as the application's.
    EXPECT_EQ(names,
              (QStringList{ QStringLiteral("ui_open"), QStringLiteral("ui_close"),
                            QStringLiteral("ui_template_list"), QStringLiteral("ui_template_save"),
                            QStringLiteral("ui_template_delete") }));

    const QJsonObject opened =
            open(QStringLiteral("import QtQuick\nWindow { visible: true; width: 60; height: 40; "
                                "title: 'Viewer window' }"),
                 { });
    ASSERT_FALSE(opened.value(QStringLiteral("isError")).toBool())
            << QJsonDocument(opened).toJson().toStdString();
    EXPECT_TRUE(textOf(opened).contains(
            QStringLiteral("object_tree and the other tools are the application's")))
            << textOf(opened).toStdString();

    const QJsonArray windows = call(QStringLiteral("window_list"), { })
                                       .value(QStringLiteral("structuredContent"))
                                       .toObject()
                                       .value(QStringLiteral("windows"))
                                       .toArray();
    ASSERT_EQ(windows.size(), 2) << QJsonDocument(windows).toJson().toStdString();
    EXPECT_EQ(windows.at(0).toObject().value(QStringLiteral("title")).toString(),
              QStringLiteral("Chores"));
    EXPECT_FALSE(windows.at(0).toObject().contains(QStringLiteral("viewer")));
    EXPECT_EQ(windows.at(1).toObject().value(QStringLiteral("title")).toString(),
              QStringLiteral("Viewer window"));
    EXPECT_TRUE(windows.at(1).toObject().value(QStringLiteral("viewer")).toBool());

    // The viewer's window, by its title and by its id, is the viewer's to capture.
    for (const QString &spec :
         { QStringLiteral("Viewer window"),
           windows.at(1).toObject().value(QStringLiteral("id")).toString() }) {
        const QJsonObject shot =
                call(QStringLiteral("window_screenshot"), { { QStringLiteral("window"), spec } });
        EXPECT_FALSE(shot.value(QStringLiteral("isError")).toBool()) << textOf(shot).toStdString();
        EXPECT_EQ(shot.value(QStringLiteral("content"))
                          .toArray()
                          .at(0)
                          .toObject()
                          .value(QStringLiteral("type"))
                          .toString(),
                  QStringLiteral("image"))
                << spec.toStdString();
    }
    // Any other window, or none, is the application's.
    const auto relayed = [this](const QJsonObject &args) {
        return !viewer.call({ { QStringLiteral("name"), QStringLiteral("window_screenshot") },
                              { QStringLiteral("arguments"), args } },
                            [](const QJsonObject &) { });
    };
    EXPECT_TRUE(relayed({ { QStringLiteral("window"), QStringLiteral("Chores") } }));
    EXPECT_TRUE(relayed({ }));
}

TEST_F(ViewerTest, AWindowListWithoutTheApplicationsSaysWhy)
{
    // The application lists window_list but doesn't answer it: the viewer's windows are
    // still listed, with a note.
    viewer.toolsToAdd(
            QJsonArray{ QJsonObject{ { QStringLiteral("name"), QStringLiteral("window_list") } } });
    const QJsonObject listed = call(QStringLiteral("window_list"), { });
    const QJsonObject content = listed.value(QStringLiteral("structuredContent")).toObject();
    EXPECT_TRUE(content.value(QStringLiteral("note"))
                        .toString()
                        .startsWith(QStringLiteral("The application's windows aren't listed: ")))
            << QJsonDocument(listed).toJson().toStdString();
    EXPECT_TRUE(content.value(QStringLiteral("windows")).toArray().isEmpty());
}

TEST_F(ViewerTest, AWindowShowsTheApplicationsValuesAsTheyChange)
{
    const QJsonObject r = open(QStringLiteral("import QtQuick\nWindow { visible: true; title: "
                                              "'number ' + target.number + ' ' + "
                                              "target.point.x }"),
                               { { QStringLiteral("target"), QStringLiteral("vtarget") } });
    ASSERT_FALSE(r.value(QStringLiteral("isError")).toBool())
            << QJsonDocument(r).toJson().toStdString();
    // The reply names the application's object, not the viewer's mirror.
    EXPECT_TRUE(textOf(r).contains(ObjectTree::idFor(target)
                                   + QStringLiteral(" SondeTest::TestObject#vtarget")))
            << textOf(r).toStdString();
    EXPECT_FALSE(textOf(r).contains(QStringLiteral("Mirror"))) << textOf(r).toStdString();

    target->m_number = 7;
    target->m_point = QPoint(3, 4);
    EXPECT_TRUE(waitFor([] { return ownTitles() == QStringList{ QStringLiteral("number 7 3") }; }))
            << ownTitles().join(QLatin1Char('|')).toStdString();
}

TEST_F(ViewerTest, AMirrorNoWindowShowsIsDropped)
{
    const QJsonObject r = open(QStringLiteral("import QtQuick\nWindow { visible: true }"),
                               { { QStringLiteral("target"), QStringLiteral("vtarget") } });
    ASSERT_FALSE(r.value(QStringLiteral("isError")).toBool())
            << QJsonDocument(r).toJson().toStdString();
    ASSERT_EQ(viewer.mirrors()->all().size(), 1);
    call(QStringLiteral("ui_close"), { { QStringLiteral("all"), true } });
    EXPECT_TRUE(waitFor([this] { return viewer.mirrors()->all().isEmpty(); }));
}

TEST_F(ViewerTest, AWindowWritesThroughToTheApplication)
{
    const QJsonObject r = open(QStringLiteral("import QtQuick\nWindow { visible: true; "
                                              "Component.onCompleted: target.text = 'written' }"),
                               { { QStringLiteral("target"), QStringLiteral("vtarget") } });
    ASSERT_FALSE(r.value(QStringLiteral("isError")).toBool())
            << QJsonDocument(r).toJson().toStdString();
    EXPECT_TRUE(waitFor([this] { return target->m_text == QLatin1StringView("written"); }))
            << target->m_text.toStdString();
}

TEST_F(ViewerTest, AFailedWriteLeavesTheApplicationsValue)
{
    const QJsonObject r = open(QStringLiteral("import QtQuick\nWindow { visible: true; "
                                              "Component.onCompleted: target.readOnly = 5 }"),
                               { { QStringLiteral("target"), QStringLiteral("vtarget") } });
    ASSERT_FALSE(r.value(QStringLiteral("isError")).toBool())
            << QJsonDocument(r).toJson().toStdString();
    ASSERT_EQ(viewer.mirrors()->all().size(), 1);
    const Viewer::Mirror *mirror = viewer.mirrors()->all().constFirst();
    EXPECT_TRUE(waitFor([mirror] { return !mirror->failedWrites().isEmpty(); }));
    EXPECT_EQ(mirror->value(QStringLiteral("readOnly")).toInt(), 42);
}

TEST_F(ViewerTest, DescribeGivesTheApplicationsClass)
{
    const QJsonObject r = open(QStringLiteral("import QtQuick\nWindow { visible: true; "
                                              "title: sonde.describe(target).className + ' ' + "
                                              "sonde.describe(target).classes[0].name }"),
                               { { QStringLiteral("target"), QStringLiteral("vtarget") } });
    ASSERT_FALSE(r.value(QStringLiteral("isError")).toBool())
            << QJsonDocument(r).toJson().toStdString();
    EXPECT_EQ(ownTitles(),
              QStringList{ QStringLiteral("SondeTest::TestObject SondeTest::TestObject") });
}

TEST_F(ViewerTest, AnObjectTheApplicationLacksFailsTheCall)
{
    const QJsonObject r = open(QStringLiteral("import QtQuick\nWindow { visible: true }"),
                               { { QStringLiteral("target"), QStringLiteral("nothing-here") } });
    EXPECT_TRUE(r.value(QStringLiteral("isError")).toBool()) << textOf(r).toStdString();
    EXPECT_TRUE(textOf(r).contains(QStringLiteral("in the application")))
            << textOf(r).toStdString();
    EXPECT_TRUE(ownTitles().isEmpty());
    EXPECT_TRUE(viewer.mirrors()->all().isEmpty());
}

TEST_F(ViewerTest, TheApplicationsEventsReachTheWindowInOrder)
{
    const QJsonObject r = open(
            QStringLiteral("import QtQuick\nWindow { id: w; visible: true; Timer { interval: 20; "
                           "repeat: true; running: true; onTriggered: w.title = "
                           "sonde.recentEvents(600).filter(e => e.source === 'feed')"
                           ".map(e => e.message).join(',') } }"),
            { });
    ASSERT_FALSE(r.value(QStringLiteral("isError")).toBool())
            << QJsonDocument(r).toJson().toStdString();
    for (const char *message : { "one", "two", "three" })
        feed->emitEvent(LogLevel::Info, QString::fromLatin1(message));
    EXPECT_TRUE(waitFor([] {
        return ownTitles() == QStringList{ QStringLiteral("one,two,three") };
    })) << ownTitles().join(QLatin1Char('|')).toStdString();
}

namespace {

/// @brief A window whose title is the messages of source @p source in recentEvents(), joined
///        with commas.
QString eventsWindow(const QString &source)
{
    return QStringLiteral("import QtQuick\nWindow { id: w; visible: true; Timer { interval: 20; "
                          "repeat: true; running: true; onTriggered: w.title = "
                          "sonde.recentEvents(600).filter(e => e.source === '%1')"
                          ".map(e => e.message).join(',') } }")
            .arg(source);
}

} // namespace

TEST_F(ViewerTest, TwoWindowsOpeningAtOnceKeepTheirObjects)
{
    TestObject second(QCoreApplication::instance(), QStringLiteral("vsecond"));
    std::optional<QJsonObject> first;
    std::optional<QJsonObject> other;
    // The first resolves two objects; the second opens in between, and must not drop the
    // mirror the first holds.
    ASSERT_TRUE(viewer.call(
            { { QStringLiteral("name"), QStringLiteral("ui_open") },
              { QStringLiteral("arguments"),
                QJsonObject{ { QStringLiteral("qml"),
                               QStringLiteral("import QtQuick\nWindow { visible: true; title: "
                                              "'a ' + a.number + ' ' + b.number }") },
                             { QStringLiteral("objects"),
                               QJsonObject{ { QStringLiteral("a"), QStringLiteral("vtarget") },
                                            { QStringLiteral("b"), QStringLiteral("vsecond") } } },
                             { QStringLiteral("intervalMs"), 50 } } } },
            [&first](const QJsonObject &r) { first = r; }));
    ASSERT_TRUE(viewer.call(
            { { QStringLiteral("name"), QStringLiteral("ui_open") },
              { QStringLiteral("arguments"),
                QJsonObject{ { QStringLiteral("qml"),
                               QStringLiteral("import QtQuick\nWindow { visible: true; title: "
                                              "'c ' + c.number }") },
                             { QStringLiteral("objects"),
                               QJsonObject{ { QStringLiteral("c"), QStringLiteral("vsecond") } } },
                             { QStringLiteral("intervalMs"), 50 } } } },
            [&other](const QJsonObject &r) { other = r; }));
    ASSERT_TRUE(waitFor([&] { return first.has_value() && other.has_value(); }));
    const QJsonObject a = first.value_or(QJsonObject());
    const QJsonObject c = other.value_or(QJsonObject());
    ASSERT_FALSE(a.value(QStringLiteral("isError")).toBool()) << textOf(a).toStdString();
    ASSERT_FALSE(c.value(QStringLiteral("isError")).toBool()) << textOf(c).toStdString();
    target->m_number = 5;
    second.m_number = 6;
    EXPECT_TRUE(waitFor([] {
        QStringList titles = ownTitles();
        titles.sort();
        return titles == QStringList{ QStringLiteral("a 5 6"), QStringLiteral("c 6") };
    })) << ownTitles().join(QLatin1Char('|')).toStdString();
    EXPECT_EQ(viewer.mirrors()->all().size(), 2);
    call(QStringLiteral("ui_close"), { { QStringLiteral("all"), true } });
}

TEST_F(ViewerTest, AnObjectThatGoesIsReported)
{
    QJsonObject r = open(QStringLiteral("import QtQuick\nWindow { visible: true }"),
                         { { QStringLiteral("target"), QStringLiteral("vtarget") } });
    ASSERT_FALSE(r.value(QStringLiteral("isError")).toBool()) << textOf(r).toStdString();
    r = open(eventsWindow(QStringLiteral("sonde-viewer")), { });
    ASSERT_FALSE(r.value(QStringLiteral("isError")).toBool()) << textOf(r).toStdString();
    delete target;
    target = nullptr;
    EXPECT_TRUE(waitFor([] {
        return ownTitles().join(QLatin1Char('|')).contains(QStringLiteral("vtarget ("));
    })) << ownTitles().join(QLatin1Char('|')).toStdString();
}

// Another object made where a lost one was, at the same address, isn't taken for it: the
// window's object is reported gone (an object's id is its address).
TEST_F(ViewerTest, AnObjectMadeWhereTheLostOneWasIsNotTakenForIt)
{
    alignas(TestObject) std::array<std::byte, sizeof(TestObject)> storage{ };
    auto *original = new (storage.data())
            TestObject(QCoreApplication::instance(), QStringLiteral("vreused"));
    QJsonObject r = open(QStringLiteral("import QtQuick\nWindow { visible: true }"),
                         { { QStringLiteral("target"), QStringLiteral("vreused") } });
    ASSERT_FALSE(r.value(QStringLiteral("isError")).toBool()) << textOf(r).toStdString();
    r = open(eventsWindow(QStringLiteral("sonde-viewer")), { });
    ASSERT_FALSE(r.value(QStringLiteral("isError")).toBool()) << textOf(r).toStdString();
    original->~TestObject();
    auto *other = new (storage.data()) QObject(QCoreApplication::instance());
    other->setObjectName(QStringLiteral("somethingElse"));
    EXPECT_TRUE(waitFor([] {
        return ownTitles().join(QLatin1Char('|')).contains(QStringLiteral("vreused ("));
    })) << ownTitles().join(QLatin1Char('|')).toStdString();
    other->~QObject();
}

TEST_F(ViewerTest, AfterTheApplicationRestartsTheWindowFollowsTheNewOne)
{
    QJsonObject r = open(QStringLiteral("import QtQuick\nWindow { visible: true; title: "
                                        "'number ' + target.number }"),
                         { { QStringLiteral("target"), QStringLiteral("vtarget") } });
    ASSERT_FALSE(r.value(QStringLiteral("isError")).toBool()) << textOf(r).toStdString();
    r = open(eventsWindow(QStringLiteral("feed")), { });
    ASSERT_FALSE(r.value(QStringLiteral("isError")).toBool()) << textOf(r).toStdString();
    for (const char *message : { "one", "two", "three" })
        feed->emitEvent(LogLevel::Info, QString::fromLatin1(message));
    ASSERT_TRUE(waitFor([] { return ownTitles().contains(QStringLiteral("one,two,three")); }))
            << ownTitles().join(QLatin1Char('|')).toStdString();

    // The application restarts: a new server, numbering its events from the start, and a
    // new object of the same name, at another address.
    daemon.close();
    viewer.disconnected();
    auto *fresh = new TestObject(QCoreApplication::instance(), QStringLiteral("vtarget"));
    delete target;
    target = fresh;
    target->m_number = 9;
    Server restarted;
    installIntrospectionTools(restarted);
    auto *again =
            new EventSource(QStringLiteral("feed"), QStringLiteral("Test events"), &restarted);
    restarted.addEventSource(again);
    ASSERT_TRUE(restarted.listenLocal(name));
    viewer.connected();
    EXPECT_TRUE(waitFor([] { return ownTitles().contains(QStringLiteral("number 9")); }))
            << ownTitles().join(QLatin1Char('|')).toStdString();
    // Its first event is copied, though its number is below the old server's last.
    EXPECT_TRUE(waitFor([] { return ownTitles().contains(QStringLiteral("one,two,three")); }));
    QTimer::singleShot(0, again,
                       [again] { again->emitEvent(LogLevel::Info, QStringLiteral("four")); });
    EXPECT_TRUE(waitFor([] { return ownTitles().contains(QStringLiteral("one,two,three,four")); }))
            << ownTitles().join(QLatin1Char('|')).toStdString();
    call(QStringLiteral("ui_close"), { { QStringLiteral("all"), true } });
    viewer.disconnected();
}

TEST_F(ViewerTest, ARefusedSessionIsReported)
{
    viewer.disconnected();
    daemon.close();
    Server strict;
    installIntrospectionTools(strict);
    strict.setSessionApproval(
            [](const SessionRequest &request) { request.deny(QStringLiteral("not you")); });
    ASSERT_TRUE(strict.listenLocal(name));
    viewer.connected();
    const QJsonObject r = open(eventsWindow(QStringLiteral("sonde-viewer")), { });
    ASSERT_FALSE(r.value(QStringLiteral("isError")).toBool()) << textOf(r).toStdString();
    EXPECT_TRUE(waitFor([] {
        return ownTitles().join(QLatin1Char('|')).contains(QStringLiteral("not you"));
    })) << ownTitles().join(QLatin1Char('|')).toStdString();
    // A window over an object of the application fails with why.
    const QJsonObject failed = open(QStringLiteral("import QtQuick\nWindow { visible: true }"),
                                    { { QStringLiteral("target"), QStringLiteral("vtarget") } });
    EXPECT_TRUE(failed.value(QStringLiteral("isError")).toBool());
    EXPECT_TRUE(textOf(failed).contains(QStringLiteral("refused"))) << textOf(failed).toStdString();
    call(QStringLiteral("ui_close"), { { QStringLiteral("all"), true } });
    viewer.disconnected();
}

TEST_F(ViewerTest, BelowFullAWindowCantWriteAndSaysWhy)
{
    // What app_info says of the session's profile (design 0081): the viewer asks it.
    ToolDefinition info;
    info.name = QStringLiteral("app_info");
    info.profile = ToolProfile::Monitor;
    daemon.addAsyncTool(info, [](const ToolCall &c) {
        c.finish(ToolResult::structured(
                { { QStringLiteral("profile"), toolProfileName(c.profile()) } }));
    });
    const QString monitor = uniqueName(QStringLiteral("viewer-monitor"));
    ASSERT_TRUE(daemon.listenLocal(monitor, ToolProfile::Monitor));
    viewer.disconnected();
    viewer.setUpstreamFactory(
            [monitor] { return std::make_unique<Bridge::LocalUpstream>(monitor); });
    viewer.connected();

    const QJsonObject r = open(QStringLiteral("import QtQuick\nWindow { visible: true; title: "
                                              "sonde.describe(target).classes[0].properties"
                                              ".find(p => p.name === 'text').writable }"),
                               { { QStringLiteral("target"), QStringLiteral("vtarget") } });
    ASSERT_FALSE(r.value(QStringLiteral("isError")).toBool())
            << QJsonDocument(r).toJson().toStdString();
    EXPECT_TRUE(waitFor([] { return ownTitles() == QStringList{ QStringLiteral("false") }; }))
            << ownTitles().join(u',').toStdString();
    ASSERT_EQ(viewer.mirrors()->all().size(), 1);
    Viewer::Mirror *mirror = viewer.mirrors()->all().constFirst();
    // Through the meta-object, as a window's assignment is.
    mirror->setProperty("text", QStringLiteral("written"));
    EXPECT_EQ(mirror->failedWrites(),
              QStringList{ QStringLiteral(
                      "text: object_set isn't available: this endpoint is for monitoring.") });
    EXPECT_NE(target->m_text, QLatin1StringView("written"));
}

namespace {

/// @brief The window ui_open made, by its title's start @p title, or nullptr.
QWindow *ownWindow(const QString &title)
{
    for (QWindow *w : QGuiApplication::allWindows()) {
        if (w->property("sondeCreatedWindow").toBool() && w->title().startsWith(title))
            return w;
    }
    return nullptr;
}

/// @brief An application's model: two columns with headers, and @p rows rows.
QStandardItemModel *makeModel(int rows)
{
    auto *model = new QStandardItemModel(0, 2, QCoreApplication::instance());
    model->setObjectName(QStringLiteral("vmodel"));
    model->setHorizontalHeaderLabels({ QStringLiteral("Name"), QStringLiteral("Size") });
    for (int r = 0; r < rows; ++r) {
        auto *name = new QStandardItem(QStringLiteral("item %1").arg(r));
        name->setToolTip(QStringLiteral("tip %1").arg(r));
        model->appendRow({ name, new QStandardItem(QString::number(r * 10)) });
    }
    return model;
}

} // namespace

TEST_F(ViewerTest, ModelTableShowsTheApplicationsModelAsItChanges)
{
    const std::unique_ptr<QStandardItemModel> model(makeModel(3));
    const QJsonObject r =
            call(QStringLiteral("ui_open"),
                 { { QStringLiteral("template"), QStringLiteral("model-table") },
                   { QStringLiteral("objects"),
                     QJsonObject{ { QStringLiteral("model"), QStringLiteral("vmodel") } } },
                   { QStringLiteral("params"),
                     QJsonObject{ { QStringLiteral("roles"),
                                    QJsonArray{ QStringLiteral("display"),
                                                QStringLiteral("toolTip") } } } },
                   { QStringLiteral("intervalMs"), 50 } });
    ASSERT_FALSE(r.value(QStringLiteral("isError")).toBool())
            << QJsonDocument(r).toJson().toStdString();
    QWindow *w = ownWindow(QStringLiteral("Model: vmodel"));
    ASSERT_NE(w, nullptr) << ownTitles().join(u',').toStdString();
    EXPECT_TRUE(waitFor([w] { return w->property("rows").toInt() == 3; }));
    EXPECT_EQ(w->property("columns").toInt(), 2);

    // The window's model is the viewer's copy, with the application's headers and roles.
    ASSERT_EQ(viewer.mirrors()->all().size(), 1);
    const QList<Viewer::RemoteModel *> copies = viewer.mirrors()->all().constFirst()->models();
    ASSERT_EQ(copies.size(), 1);
    const Viewer::RemoteModel *copy = copies.constFirst();
    EXPECT_EQ(copy->headerData(1, Qt::Horizontal, Qt::DisplayRole).toString(),
              QLatin1StringView("Size"));
    EXPECT_EQ(copy->data(copy->index(2, 0), Qt::ToolTipRole).toString(),
              QLatin1StringView("tip 2"));

    model->appendRow({ new QStandardItem(QStringLiteral("item 3")),
                       new QStandardItem(QStringLiteral("30")) });
    EXPECT_TRUE(waitFor([w] { return w->property("rows").toInt() == 4; }));
    model->item(0, 1)->setText(QStringLiteral("changed"));
    EXPECT_TRUE(waitFor([copy] {
        return copy->data(copy->index(0, 1), Qt::DisplayRole).toString()
                == QLatin1StringView("changed");
    }));
    EXPECT_EQ(copy->totalRows(), 4);
}

TEST_F(ViewerTest, AnObjectWithoutAModelIsSaidSo)
{
    QJsonObject r = open(eventsWindow(QStringLiteral("sonde-viewer")), { });
    ASSERT_FALSE(r.value(QStringLiteral("isError")).toBool()) << textOf(r).toStdString();
    r = call(QStringLiteral("ui_open"),
             { { QStringLiteral("template"), QStringLiteral("model-table") },
               { QStringLiteral("objects"),
                 QJsonObject{ { QStringLiteral("model"), QStringLiteral("vtarget") } } },
               { QStringLiteral("intervalMs"), 50 } });
    ASSERT_FALSE(r.value(QStringLiteral("isError")).toBool()) << textOf(r).toStdString();
    // The viewer's own log says why the table is empty, once.
    EXPECT_TRUE(waitFor([] {
        return ownTitles().join(QLatin1Char('|')).contains(QStringLiteral("The model of vtarget"));
    })) << ownTitles().join(QLatin1Char('|')).toStdString();
}
