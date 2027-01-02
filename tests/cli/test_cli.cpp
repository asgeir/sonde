// The sonde command's pure parts (design 0030): the configuration, the library's file
// names, endpoints, and output written as the Python sonde wrote it.

#include "arguments.h"
#include "bridge.h"
#include "client.h"
#include "commands.h"
#include "common.h"
#include "completion.h"
#include "crashreport_p.h"
#include "describe.h"
#include "endpoints.h"
#include "manpage.h"
#include "marks.h"
#include "record.h"
#include "resources.h"
#include "types.h"
#include "instance_p.h"
#include "localname_p.h"
#include "migrate.h"
#include "processes.h"
#include "project.h"
#include "run.h"
#include "stackcapture_p.h"
#include "stream.h"
#include "symbolize.h"
#include "trust_p.h"
#include "trustcommand.h"

#include <sonde/instance.h>
#include <sonde/introspectiontools.h>
#include <sonde/marks.h>
#include <sonde/server.h>

#include "testsupport.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QProcess>
#include <QtCore/QStandardPaths>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>

#include <ctime>
#include <QtCore/QtEndian>
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QLocalServer>
#include <QtNetwork/QLocalSocket>
#include <QtNetwork/QTcpServer>

#include <gtest/gtest.h>

#include <atomic>
#include <functional>

#include <cstdio>
#include <string>
#include <thread>
#include <tuple>
#include <utility>

using namespace Sonde::Cli;

namespace {

/// @brief Writes @p data to @p path, creating its directory.
void writeFile(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly));
    f.write(data);
}

/// @brief The JSON object in @p json.
QJsonObject object(const char *json)
{
    return QJsonDocument::fromJson(json).object();
}

/// @brief The message of the Exit that @p f throws, or "(no exit)".
template <typename F>
QString failure(F f)
{
    try {
        f();
    } catch (const Exit &exit) {
        return exit.message;
    }
    return QStringLiteral("(no exit)");
}

} // namespace

TEST(Cli, LocalConfigReplacesKeysAndAddsToEnv)
{
    const QJsonObject merged = mergeConfig(
            object(R"({"run": ["app"], "http": 8000, "env": {"A": "1", "B": "2"}})"),
            object(R"({"http": "{instance}", "env": {"B": "3", "C": "4"}, "local": "x"})"));
    EXPECT_EQ(merged, object(R"({"run": ["app"], "http": "{instance}", "local": "x",
                                 "env": {"A": "1", "B": "3", "C": "4"}})"));
    // Without "env" anywhere, there is none afterwards.
    EXPECT_FALSE(mergeConfig(object(R"({"run": ["a"]})"), object(R"({"http": 1})"))
                         .contains(QStringLiteral("env")));
}

TEST(Cli, FieldsThatRepeatTheMessageAreLeftOut)
{
    // input_keys: both ids are in the message's focus line (design 0106).
    const QJsonObject keys{
        { QStringLiteral("$message"),
          QStringLiteral("Pressed Tab. Focus: @0x1 QSpinBox#quantity -> @0x2 QLineEdit") },
        { QStringLiteral("focusBefore"), QStringLiteral("@0x1") },
        { QStringLiteral("focusAfter"), QStringLiteral("@0x2") },
    };
    EXPECT_TRUE(fieldsToPrint(keys).isEmpty());

    // So is what a shortcut would trigger, and which actions clash (design 0154).
    const QJsonObject dryRun{
        { QStringLiteral("$message"), QStringLiteral("Ctrl+F would trigger @0x1 QAction#find.") },
        { QStringLiteral("dryRun"), true },
        { QStringLiteral("result"), QStringLiteral("triggers") },
        { QStringLiteral("others"),
          QJsonArray{ QJsonObject{ { QStringLiteral("object"), QStringLiteral("@0x2") } } } },
    };
    EXPECT_TRUE(fieldsToPrint(dryRun).isEmpty());

    // A still wait's input, whether it was still, and how long it waited: its message says
    // each (design 0179).
    const QJsonObject stillWait{
        { QStringLiteral("$message"),
          QStringLiteral("Still after 140 ms.\nReceived:\n  key Ctrl+F: @0x1 QLineEdit") },
        { QStringLiteral("met"), true },
        { QStringLiteral("waitedMs"), 140 },
        { QStringLiteral("received"),
          QJsonArray{ QJsonObject{ { QStringLiteral("object"), QStringLiteral("@0x1") } } } },
    };
    EXPECT_TRUE(fieldsToPrint(stillWait).isEmpty());

    // A timed object_invoke's duration, which the message ends with (design 0178).
    const QJsonObject timed{
        { QStringLiteral("$message"), QStringLiteral("Invoked run -> \"1\" in 48.2 ms") },
        { QStringLiteral("durationMs"), 48.2 },
    };
    EXPECT_TRUE(fieldsToPrint(timed).isEmpty());

    // An invoked method's value, which the message shows while it is short; a long one is only
    // in the field, which is kept (design 0180).
    const QJsonObject invoked{
        { QStringLiteral("$message"), QStringLiteral("Invoked origin() -> {\"x\":1,\"y\":2}") },
        { QStringLiteral("value"),
          QJsonObject{ { QStringLiteral("x"), 1 }, { QStringLiteral("y"), 2 } } },
    };
    EXPECT_TRUE(fieldsToPrint(invoked).isEmpty());
    const QJsonObject longValue{
        { QStringLiteral("$message"),
          QStringLiteral("Invoked rows -> 4,812 characters of JSON, in value") },
        { QStringLiteral("value"), QJsonArray{ 1, 2, 3 } },
    };
    EXPECT_TRUE(fieldsToPrint(longValue).contains(QStringLiteral("value")));

    // Empty values say nothing; data the message doesn't give is kept.
    const QJsonObject scroll{
        { QStringLiteral("$message"), QStringLiteral("Nothing scrolled.") },
        { QStringLiteral("scrolled"), QJsonArray{ } },
        { QStringLiteral("notes"), QJsonObject{ } },
        { QStringLiteral("hint"), QString() },
        { QStringLiteral("gone"), QJsonValue(QJsonValue::Null) },
        { QStringLiteral("window"), QStringLiteral("@0x9") },
        { QStringLiteral("count"), 0 },
        { QStringLiteral("met"), false },
    };
    const QJsonObject kept = fieldsToPrint(scroll);
    EXPECT_EQ(kept.keys(),
              (QStringList{ QStringLiteral("count"), QStringLiteral("met"),
                            QStringLiteral("window") }));

    // layout_explain: the notes are its message's lines; a list with one other is kept.
    const QJsonObject layout{
        { QStringLiteral("$message"), QStringLiteral("hidden\nhas no size") },
        { QStringLiteral("notes"),
          QJsonArray{ QStringLiteral("hidden"), QStringLiteral("has no size") } },
        { QStringLiteral("itemsAbove"),
          QJsonArray{ QStringLiteral("hidden"), QStringLiteral("@0x3") } },
    };
    EXPECT_EQ(fieldsToPrint(layout).keys(), QStringList{ QStringLiteral("itemsAbove") });

    // An input's count of changes, which its "Changed:" block gives (design 0130); not
    // state_diff's, whose message says less.
    const QJsonObject click{
        { QStringLiteral("$message"),
          QStringLiteral("Clicked at (1, 2).\nChanged:\n  ~ @0x4 QLabel: text \"a\" -> \"b\"") },
        { QStringLiteral("changes"), 1 },
    };
    EXPECT_TRUE(fieldsToPrint(click).isEmpty());
    const QJsonObject still{
        { QStringLiteral("$message"),
          QStringLiteral("Clicked at (1, 2).\nNothing changed in the window.") },
        { QStringLiteral("changes"), 0 },
    };
    EXPECT_TRUE(fieldsToPrint(still).isEmpty());
    // And its count of objects that moved or changed size, which its text gives (0199).
    const QJsonObject moved{
        { QStringLiteral("$message"),
          QStringLiteral("Clicked at (1, 2).\nChanged:\n  ~ @0x4 QLabel: text \"a\" -> \"b\"\n"
                         "Sizes and positions changed in 2 object(s): state_diff {\"from\": "
                         "\"input\"}") },
        { QStringLiteral("changes"), 9 },
        { QStringLiteral("geometryChanges"), 2 },
    };
    EXPECT_TRUE(fieldsToPrint(moved).isEmpty());
    const QJsonObject resized{
        { QStringLiteral("$message"),
          QStringLiteral("Clicked at (1, 2).\nOnly sizes and positions changed, in 2 object(s): "
                         "state_diff {\"from\": \"input\"}") },
        { QStringLiteral("changes"), 8 },
        { QStringLiteral("geometryChanges"), 2 },
    };
    EXPECT_TRUE(fieldsToPrint(resized).isEmpty());
    // And its count of events, with where they start, which its "Logged:" block gives
    // (design 0131).
    const QJsonObject logged{
        { QStringLiteral("$message"),
          QStringLiteral("Clicked at (1, 2).\nNothing changed in the window.\nLogged:\n  #5 "
                         "12:00:00.000 info log[a]: b") },
        { QStringLiteral("changes"), 0 },
        { QStringLiteral("logged"), 1 },
        { QStringLiteral("sinceSequence"), 4 },
    };
    EXPECT_TRUE(fieldsToPrint(logged).isEmpty());
    // And when a warning was moved first (tour run 17).
    QJsonObject warningFirst = logged;
    warningFirst.insert(QStringLiteral("$message"),
                        QStringLiteral("Clicked at (1, 2).\nNothing changed in the window.\n"
                                       "Logged, warnings first:\n  #6 12:00:00.000 warning "
                                       "log[a]: c\n  #5 12:00:00.000 info log[a]: b"));
    EXPECT_TRUE(fieldsToPrint(warningFirst).isEmpty());
    const QJsonObject read{
        { QStringLiteral("$message"), QStringLiteral("1 event(s)") },
        { QStringLiteral("sinceSequence"), 4 },
    };
    EXPECT_EQ(fieldsToPrint(read).keys(), QStringList{ QStringLiteral("sinceSequence") });
    const QJsonObject diff{
        { QStringLiteral("$message"), QStringLiteral("3 change(s) from s1 to now.") },
        { QStringLiteral("changes"), 3 },
    };
    EXPECT_EQ(fieldsToPrint(diff).keys(), QStringList{ QStringLiteral("changes") });

    // Without a message, every field prints, empty ones too.
    const QJsonObject info{ { QStringLiteral("pid"), 7 },
                            { QStringLiteral("arguments"), QJsonArray{ } } };
    EXPECT_EQ(fieldsToPrint(info), info);
}

TEST(Cli, ConfigValidation)
{
    const QString path = QStringLiteral("p/config.json");
    EXPECT_EQ(configError(object(R"({"run": ["a"], "local": "x"})"), path), QString());
    EXPECT_EQ(configError(object(R"({"run": ["a"], "http": null, "build": null})"), path),
              QString());
    EXPECT_EQ(configError(object(R"({"run": [], "local": "x"})"), path),
              QStringLiteral("p/config.json: \"run\" must be a non-empty list of strings"));
    EXPECT_EQ(configError(object(R"({"run": "a", "local": "x"})"), path),
              QStringLiteral("p/config.json: \"run\" must be a non-empty list of strings"));
    EXPECT_EQ(configError(object(R"({"run": ["a", 1], "local": "x"})"), path),
              QStringLiteral("p/config.json: \"run\" must be a non-empty list of strings"));
    EXPECT_EQ(configError(object(R"({"run": ["a"], "build": "make", "local": "x"})"), path),
              QStringLiteral("p/config.json: \"build\" must be a list of strings"));
    EXPECT_EQ(configError(object(R"({"run": ["a"]})"), path),
              QStringLiteral(
                      "p/config.json: set \"local\" (a socket name) and/or \"http\" (a port)"));
    EXPECT_EQ(configError(object(R"({"run": ["a"], "local": "x", "readyTimeout": "2.5"})"), path),
              QString());
    for (const char *bad : { R"("inf")", R"("nan")", "1e300", "-1", R"("soon")" }) {
        EXPECT_EQ(configError(object(QByteArray(R"({"run": ["a"], "local": "x", "readyTimeout": )")
                                     + bad + "}"),
                              path),
                  QStringLiteral("p/config.json: \"readyTimeout\" must be a number of seconds "
                                 "from 0 to 86400"))
                << bad;
    }
}

TEST(Cli, ReadJsonObjectFailsOnAnythingElse)
{
    const QTemporaryDir tmp;
    const QString path = tmp.filePath(QStringLiteral("c.json"));
    writeFile(path, "[1]");
    EXPECT_EQ(failure([&] { readJsonObject(path); }),
              QDir::toNativeSeparators(path) + QStringLiteral(": expected a JSON object"));
    writeFile(path, "{nope");
    EXPECT_TRUE(failure([&] { readJsonObject(path); }).startsWith(QStringLiteral("cannot read ")));
    writeFile(path, R"({"a": 1})");
    EXPECT_EQ(readJsonObject(path), object(R"({"a": 1})"));
}

TEST(Cli, FindProjectLooksUpwards)
{
    const QTemporaryDir tmp;
    const QString root = Sonde::Instance::canonicalPath(tmp.path());
    writeFile(root + QStringLiteral("/.sonde/config.json"), "{}");
    QDir().mkpath(root + QStringLiteral("/a/b"));
    const QString before = QDir::currentPath();
    QDir::setCurrent(root + QStringLiteral("/a/b"));
    EXPECT_EQ(findProject(QString()).root, root);
    EXPECT_EQ(findProject(QStringLiteral("../../.sonde/config.json")).root, root);
    EXPECT_EQ(failure([] { findProject(QStringLiteral("../../nope.json")); }),
              QStringLiteral("no configuration file ../../nope.json"));
    QDir::setCurrent(before);
}

TEST(Cli, ApplicationsAreNamedUnderAppsInTheFilesOrder)
{
    // QJsonObject sorts its keys; the default is the first in the file (design 0159).
    EXPECT_EQ(orderedKeys(R"({"env": {"z": "\"}"}, "apps": {"zeta": {"run": ["a", "}"]},
                             "alpha": {}, "m\u0069d": [1, {"x": 2}]}, "after": 1})",
                          QLatin1StringView("apps")),
              QStringList(
                      { QStringLiteral("zeta"), QStringLiteral("alpha"), QStringLiteral("mid") }));
    EXPECT_TRUE(orderedKeys(R"({"run": ["a"]})", QLatin1StringView("apps")).isEmpty());

    const QTemporaryDir tmp;
    const QString root = Sonde::Instance::canonicalPath(tmp.path());
    writeFile(root + QStringLiteral("/.sonde/config.json"),
              R"({"build": ["make"], "env": {"A": "1"}, "readyTimeout": 5,
                  "apps": {"server": {"run": ["srv"], "local": "s", "env": {"B": "2"}},
                           "client": {"run": ["cli"], "http": 9000, "build": ["make", "cli"]}}})");
    writeFile(root + QStringLiteral("/.sonde/local.json"),
              R"({"env": {"C": "3"}, "apps": {"client": {"http": 9001}}})");
    const QString before = QDir::currentPath();
    QDir::setCurrent(root);

    const Project server = findProject(QString());
    EXPECT_EQ(server.app, QStringLiteral("server")); // the first, not the first sorted
    EXPECT_EQ(server.state(), root + QStringLiteral("/.sonde/state/server"));
    EXPECT_EQ(appNames(server),
              QStringList({ QStringLiteral("server"), QStringLiteral("client") }));
    const QJsonObject s = loadConfig(server);
    EXPECT_EQ(s.value(QStringLiteral("run")).toArray(), QJsonArray({ QStringLiteral("srv") }));
    EXPECT_EQ(s.value(QStringLiteral("build")).toArray(), QJsonArray({ QStringLiteral("make") }));
    EXPECT_EQ(s.value(QStringLiteral("env")).toObject(),
              (QJsonObject{ { QStringLiteral("A"), QStringLiteral("1") },
                            { QStringLiteral("B"), QStringLiteral("2") },
                            { QStringLiteral("C"), QStringLiteral("3") } }));
    EXPECT_EQ(s.value(QStringLiteral("readyTimeout")).toInt(), 5);
    EXPECT_FALSE(s.contains(QStringLiteral("apps")));

    const QJsonObject c = loadConfig(findProject(QString(), QStringLiteral("client")));
    EXPECT_EQ(c.value(QStringLiteral("build")).toArray().size(), 2); // its own over the shared
    EXPECT_EQ(c.value(QStringLiteral("http")).toInt(), 9001); // local.json's, by name

    EXPECT_EQ(failure([] { findProject(QString(), QStringLiteral("nope")); }),
              QStringLiteral("--app nope: %1 names server, client")
                      .arg(nativePath(root + QStringLiteral("/.sonde/config.json"))));

    writeFile(root + QStringLiteral("/.sonde/config.json"), R"({"run": ["a"], "local": "x"})");
    EXPECT_TRUE(findProject(QString()).app.isEmpty());
    EXPECT_EQ(findProject(QString()).state(), root + QStringLiteral("/.sonde/state"));
    EXPECT_TRUE(failure([] {
                    findProject(QString(), QStringLiteral("a"));
                }).contains(QStringLiteral("names no applications")));
    writeFile(
            root + QStringLiteral("/.sonde/config.json"),
            R"({"apps": {"one": {"run": ["a"]}, "two": {"run": ["b"]}}, "local": "shared-socket"})");
    // Two applications on one socket can't run side by side: start says so, before it
    // stops or starts anything.
    const Project one = findProject(QString());
    EXPECT_EQ(failure([&one] { start(loadConfig(one), one, false); }),
              QStringLiteral("applications 'one' and 'two' would both listen on the local socket "
                             "shared-socket: give each its own \"local\" or \"http\" under "
                             "\"apps\""));
    writeFile(root + QStringLiteral("/.sonde/config.json"), R"({"apps": {"../up": {}}})");
    EXPECT_TRUE(failure([] {
                    findProject(QString());
                }).contains(QStringLiteral("can't name an application")));
    QDir::setCurrent(before);
}

TEST(Cli, ACommandWithoutAppTakesTheRunningApplication)
{
    // Design 0170: the default if it runs, else the only one running; with none, the
    // default, or for log the newest log; several others and not the default fail.
    const QTemporaryDir tmp;
    const QString root = Sonde::Instance::canonicalPath(tmp.path());
    writeFile(root + QStringLiteral("/.sonde/config.json"),
              R"({"apps": {"one": {"run": ["a"]}, "two": {"run": ["b"]},
                           "three": {"run": ["c"]}}})");
    const Project project{ root, { } };
    const qint64 self = QCoreApplication::applicationPid();
    const QByteArray alive =
            QJsonDocument(QJsonObject{ { QStringLiteral("pid"), self },
                                       { QStringLiteral("started"), processStartTime(self) } })
                    .toJson();
    const auto state = [&root](const char *app) {
        return root + QStringLiteral("/.sonde/state/") + QLatin1StringView(app);
    };
    const auto running = [&](const char *app) {
        writeFile(state(app) + QStringLiteral("/pid"), alive);
    };
    const auto ended = [&](const char *app) { QFile::remove(state(app) + QStringLiteral("/pid")); };

    EXPECT_EQ(runningApp(project, false), QStringLiteral("one")); // none: the default
    // A log written last, as a crash leaves it, is the one sonde log reads.
    writeFile(state("one") + QStringLiteral("/app.log"), "old\n");
    writeFile(state("two") + QStringLiteral("/app.log"), "crashed\n");
    QFile two(state("two") + QStringLiteral("/app.log"));
    ASSERT_TRUE(two.open(QIODevice::ReadWrite));
    ASSERT_TRUE(two.setFileTime(QDateTime::currentDateTime().addSecs(60),
                                QFileDevice::FileModificationTime));
    two.close();
    EXPECT_EQ(runningApp(project, true), QStringLiteral("two"));
    EXPECT_EQ(runningApp(project, false), QStringLiteral("one"));

    running("two");
    running("two");
    EXPECT_EQ(runningApp(project, false), QStringLiteral("two")); // the only one running
    running("one");
    EXPECT_EQ(runningApp(project, false), QStringLiteral("one")); // the default, running
    ended("one");
    running("three");
    EXPECT_EQ(failure([&] { runningApp(project, false); }),
              QStringLiteral("one, the default application, isn't running, and several others "
                             "are: two, three. Give --app NAME"));

    // Through findProject(), once the chooser is set; --app still wins, and so does the
    // default where the endpoint isn't an application's (--docker, SONDE_LOCAL).
    ended("three");
    const QString before = QDir::currentPath();
    QDir::setCurrent(root);
    setAppChooser([](const Project &p) { return runningApp(p, false); });
    EXPECT_EQ(findProject(QString()).app, QStringLiteral("two"));
    EXPECT_EQ(findProject(QString(), QStringLiteral("three")).app, QStringLiteral("three"));
    EXPECT_EQ(findProject(QString(), QString(), Pick::Default).app, QStringLiteral("one"));
    const std::optional<Project> here = projectHere(QString(), QString(), Pick::Default);
    ASSERT_TRUE(here.has_value());
    EXPECT_EQ(here->app, QStringLiteral("one"));
    setAppChooser({ });
    EXPECT_EQ(findProject(QString()).app, QStringLiteral("one"));
    QDir::setCurrent(before);

    // A default that sonde didn't start, as an IDE runs it, answers on its endpoint: it stays
    // the choice, as before, though another that sonde started runs.
    const QString socket = QStringLiteral("sonde-test-ide-%1").arg(self);
    writeFile(root + QStringLiteral("/.sonde/config.json"),
              QStringLiteral(R"({"apps": {"one": {"run": ["a"], "local": "%1"},
                                         "two": {"run": ["b"], "local": "%1-two"}}})")
                      .arg(socket)
                      .toUtf8());
    QLocalServer::removeServer(socket);
    QLocalServer ide;
    ASSERT_TRUE(ide.listen(socket)) << ide.errorString().toStdString();
    EXPECT_EQ(runningApp(project, false), QStringLiteral("one"));
    ide.close();
    EXPECT_EQ(runningApp(project, false), QStringLiteral("two"));
}

TEST(Cli, LibraryFilesAreNamedAsTheApplicationNamesThem)
{
    EXPECT_EQ(libraryRelativePath(QStringLiteral("frame-times")),
              QStringLiteral("frame-times.qml"));
    EXPECT_EQ(libraryRelativePath(QStringLiteral("Plot")), QStringLiteral("components/Plot.qml"));
    EXPECT_EQ(libraryRelativePath(QStringLiteral("components/Plot.qml")),
              QStringLiteral("components/Plot.qml"));
    EXPECT_EQ(libraryRelativePath(QStringLiteral("lib/util.js")), QStringLiteral("lib/util.js"));

    EXPECT_EQ(libraryFileName(QStringLiteral("frame-times.qml")), QStringLiteral("frame-times"));
    EXPECT_EQ(libraryFileName(QStringLiteral("components/Plot.qml")),
              QStringLiteral("components/Plot.qml"));
    EXPECT_EQ(libraryFileName(QStringLiteral("qmldir")), QStringLiteral("qmldir"));
    EXPECT_EQ(libraryFileName(QStringLiteral("util.js")), QStringLiteral("util.js"));
}

TEST(Cli, TrustArgumentsAsArgparseReadThem)
{
    TrustRequest r = parseTrustArguments(
            { QStringLiteral("--rev"), QStringLiteral("a"), QStringLiteral("b") });
    EXPECT_TRUE(r.revoke);
    EXPECT_FALSE(r.list);
    EXPECT_EQ(r.names, QStringList({ QStringLiteral("a"), QStringLiteral("b") }));
    r = parseTrustArguments({ QStringLiteral("--"), QStringLiteral("--list") });
    EXPECT_FALSE(r.list);
    EXPECT_EQ(r.names, QStringList({ QStringLiteral("--list") }));
    // A second run of names isn't taken, as argparse doesn't.
    try {
        parseTrustArguments({ QStringLiteral("a"), QStringLiteral("--all"), QStringLiteral("b") });
        ADD_FAILURE() << "no exit";
    } catch (const Exit &exit) {
        EXPECT_EQ(exit.status, 2);
    }
}

TEST(Cli, ArgumentHelpIsArgparses)
{
    const ArgumentSpec spec{ QStringLiteral("sonde trust"),
                             { { QStringLiteral("--user"), QStringLiteral("the user library") } },
                             QStringLiteral("names"),
                             { },
                             false,
                             { } };
    EXPECT_EQ(helpText(spec),
              QStringLiteral("usage: sonde trust [-h] [--user] [names ...]\n\n"
                             "positional arguments:\n  names\n\noptions:\n"
                             "  -h, --help  show this help message and exit\n"
                             "  --user      the user library\n"));
}

TEST(Cli, ValuesAsPythonWritesThem)
{
    const QJsonValue v = object(R"({"b": [1, 2.5, true, null], "a": "it's \"q\"\n"})")
                                 .value(QStringLiteral("b"));
    EXPECT_EQ(pyRepr(v), QStringLiteral("[1, 2.5, True, None]"));
    EXPECT_EQ(pyJson(v), QStringLiteral("[1, 2.5, true, null]"));
    EXPECT_EQ(pyRepr(QJsonValue(QStringLiteral("it's"))), QStringLiteral("\"it's\""));
    EXPECT_EQ(pyRepr(QJsonValue(QStringLiteral("a\\b\n"))), QStringLiteral("'a\\\\b\\n'"));
    EXPECT_EQ(pyRepr(object(R"({"b": 1, "a": "x"})")), QStringLiteral("{'a': 'x', 'b': 1}"));
    EXPECT_EQ(pyJson(QJsonValue(QStringLiteral("café \"x\""))),
              QStringLiteral("\"caf\\u00e9 \\\"x\\\"\""));
    EXPECT_EQ(pyStr(QJsonValue(8765)), QStringLiteral("8765"));
    EXPECT_EQ(pyStr(QJsonValue(QStringLiteral("{instance}"))), QStringLiteral("{instance}"));

    QString error;
    EXPECT_EQ(parseJson("\"x\"", &error), QJsonValue(QStringLiteral("x")));
    EXPECT_EQ(parseJson("[1]", &error), QJsonValue(QJsonArray{ 1 }));
    EXPECT_FALSE(parseJson("{bad", &error).has_value());
    EXPECT_FALSE(parseJson("1, 2", &error).has_value());
}

TEST(Cli, WrapsAsTextwrap)
{
    // Python's textwrap.wrap() gives these.
    EXPECT_EQ(wrap(QStringLiteral("Capture a window, or one object in it, as an image. Long-winded "
                                  "well-known text with a-b hyphens and "
                                  "averyveryveryveryveryverylongwordthatwillnotfitonanylineatall"
                                  "becauseitistoolong end."),
                   30, QStringLiteral("  "), QStringLiteral("  ")),
              QStringList({ QStringLiteral("  Capture a window, or one"),
                            QStringLiteral("  object in it, as an image."),
                            QStringLiteral("  Long-winded well-known text"),
                            QStringLiteral("  with a-b hyphens and averyve"),
                            QStringLiteral("  ryveryveryveryverylongwordth"),
                            QStringLiteral("  atwillnotfitonanylineatallbe"),
                            QStringLiteral("  causeitistoolong end.") }));
    EXPECT_EQ(wrap(QStringLiteral("    name (string, required): the object-name of a top-level "
                                  "window to look in"),
                   40, QString(), QStringLiteral("        ")),
              QStringList({ QStringLiteral("    name (string, required): the object-"),
                            QStringLiteral("        name of a top-level window to"),
                            QStringLiteral("        look in") }));
    EXPECT_EQ(wrap(QString(), 78, QStringLiteral("  "), QStringLiteral("  ")), QStringList());
}

TEST(Cli, DescribesATool)
{
    EXPECT_EQ(firstSentence(QStringLiteral("Does a thing.  Then\n another. ")),
              QStringLiteral("Does a thing."));
    const QJsonObject tool = object(R"({
        "name": "do_it", "title": "Do it", "description": "Does it.",
        "inputSchema": {"required": ["who"], "properties": {
            "a": {"type": "array", "items": {"enum": ["x", "y"]}},
            "how": {"enum": ["fast", 2]},
            "who": {"type": "string", "description": "Who does it."}}}})");
    EXPECT_EQ(describeTool(tool),
              QStringLiteral("do_it: Do it\n  Does it.\n  Arguments:\n"
                             "    who (string, required): Who does it.\n"
                             "    a (array of \"x\" | \"y\")\n"
                             "    how (\"fast\" | 2)"));
}

TEST(Cli, EndpointsResolveTheInstance)
{
    const QTemporaryDir tmp;
    const QString root = Sonde::Instance::canonicalPath(tmp.path());
    writeFile(root + QStringLiteral("/build/app"), "binary");
    const QString exe = root + QStringLiteral("/build/app");
    const QString key = Sonde::instanceKeyFor(exe);
    const Endpoints ends(object(R"({"run": ["build/app"], "local": "app-{instance}",
                              "http": "{instance:21000-21999}"})"),
                         root);
    EXPECT_EQ(ends.instance(), key);
    EXPECT_EQ(ends.executable(), exe);
    EXPECT_EQ(ends.local(), QStringLiteral("app-") + key);
    EXPECT_EQ(ends.port(), 21000 + Sonde::Instance::keyBits(exe) % 1000);
    ASSERT_TRUE(ends.portRange().has_value());
    EXPECT_EQ(ends.candidatePorts().size(), 1000);
    EXPECT_EQ(ends.candidatePorts().first(), ends.port());

    // Nothing confirmed the first choice: endpoint.json leaves the URL out.
    ends.write(root + QStringLiteral("/endpoint.json"));
    QFile f(root + QStringLiteral("/endpoint.json"));
    ASSERT_TRUE(f.open(QIODevice::ReadOnly | QIODevice::Text));
    EXPECT_EQ(QString::fromUtf8(f.readAll()),
              QStringLiteral("{\n  \"instance\": \"%1\",\n  \"executable\": \"%2\",\n"
                             "  \"local\": \"app-%1\",\n  \"profile\": \"full\"\n}\n")
                      .arg(key, exe));

    const Endpoints fixed(object(R"({"run": ["nowhere-to-be-found"], "http": "0.0.0.0:8123"})"),
                          root);
    EXPECT_EQ(fixed.instance(), QString());
    EXPECT_EQ(fixed.url(), QStringLiteral("http://127.0.0.1:8123/mcp"));
    EXPECT_EQ(fixed.describe(), QStringList({ QStringLiteral("http://127.0.0.1:8123/mcp") }));
    // A profile below full, from the configuration's "env" (design 0081), is said.
    const Endpoints watched(object(R"({"run": ["a"], "http": 8123,
                                "env": {"SONDE_PROFILE": "Monitor"}})"),
                            root);
    EXPECT_EQ(watched.profile(), QStringLiteral("monitor"));
    EXPECT_EQ(watched.describe(),
              QStringList({ QStringLiteral("http://127.0.0.1:8123/mcp"),
                            QStringLiteral("profile monitor") }));

    EXPECT_EQ(failure([&] { Endpoints(object(R"({"run": ["a"], "http": "x"})"), root); }),
              QStringLiteral("\"http\": 'x' is not a port, \"<host>:<port>\", or an {instance} "
                             "placeholder"));
    EXPECT_EQ(failure([&] { Endpoints(object(R"({"run": ["a"], "http": 70000})"), root); }),
              QStringLiteral("\"http\": 70000 is not a port, \"<host>:<port>\", or an {instance} "
                             "placeholder"));
    EXPECT_EQ(failure([&] {
                  Endpoints(object(R"({"run": ["build/app"], "http": "{instance:9-1}"})"), root);
              }),
              QStringLiteral("\"http\": invalid port range in {instance:9-1}"));
    EXPECT_TRUE(failure([&] {
                    Endpoints(object(R"({"run": ["nowhere-to-be-found"], "local": "{instance}"})"),
                              root);
                }).startsWith(QStringLiteral("cannot find the executable nowhere-to-be-found")));
}

TEST(Cli, RealPathResolvesTheExistingPart)
{
    const QTemporaryDir tmp;
    const QString canonical = Sonde::Instance::canonicalPath(tmp.path());
    EXPECT_EQ(realPath(tmp.path() + QStringLiteral("/not/yet")),
              canonical + QStringLiteral("/not/yet"));
    EXPECT_EQ(realPath(tmp.path()), canonical);
}

TEST(Cli, BundleBinaryReadsInfoPlist)
{
    const QTemporaryDir tmp;
    const QString bundle = tmp.filePath(QStringLiteral("Fake.app"));
    QDir().mkpath(bundle + QStringLiteral("/Contents/MacOS"));
    EXPECT_EQ(bundleBinary(bundle), bundle + QStringLiteral("/Contents/MacOS/Fake"));
    writeFile(bundle + QStringLiteral("/Contents/Info.plist"),
              R"(<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleName</key><string>Other</string>
<key>CFBundleExecutable</key><string>fakedemo</string>
</dict></plist>
)");
    EXPECT_EQ(bundleBinary(bundle), bundle + QStringLiteral("/Contents/MacOS/fakedemo"));
    EXPECT_EQ(bundleBinary(tmp.path()), tmp.path());
}

TEST(Cli, TailIsPythonsReadlinesSlice)
{
    const QTemporaryDir tmp;
    const QString path = tmp.filePath(QStringLiteral("app.log"));
    EXPECT_EQ(tail(path, 5), QString()); // no file
    writeFile(path, "one\r\ntwo\nthree\nfour");
    EXPECT_EQ(tail(path, 2), QStringLiteral("three\nfour"));
    EXPECT_EQ(tail(path, 10), QStringLiteral("one\ntwo\nthree\nfour"));
    EXPECT_EQ(tail(path, 0), QStringLiteral("one\ntwo\nthree\nfour")); // [-0:] is everything
    EXPECT_EQ(tail(path, -3), QStringLiteral("four"));
}

TEST(Cli, ValueOptionsAsArgparseReadThem)
{
    const ArgumentSpec spec{ QStringLiteral("sonde log"),
                             { },
                             { },
                             { { QStringLiteral("-n"), QStringLiteral("N"), QString(), true } },
                             false,
                             { } };
    EXPECT_EQ(parseArguments(spec, { QStringLiteral("-n"), QStringLiteral("7") })
                      .values.value(QStringLiteral("-n")),
              QStringLiteral("7"));
    EXPECT_EQ(parseArguments(spec, { QStringLiteral("-n12") }).values.value(QStringLiteral("-n")),
              QStringLiteral("12"));
    EXPECT_EQ(parseArguments(spec, { QStringLiteral("-n"), QStringLiteral("-3") })
                      .values.value(QStringLiteral("-n")),
              QStringLiteral("-3"));
    EXPECT_FALSE(parseArguments(spec, { }).values.contains(QStringLiteral("-n")));
    EXPECT_EQ(helpText(spec),
              QStringLiteral("usage: sonde log [-h] [-n N]\n\noptions:\n"
                             "  -h, --help  show this help message and exit\n"
                             "  -n N\n"));
    for (const QStringList &bad : { QStringList{ QStringLiteral("-n"), QStringLiteral("x") },
                                    QStringList{ QStringLiteral("-n") } }) {
        try {
            parseArguments(spec, bad);
            ADD_FAILURE() << "no exit";
        } catch (const Exit &exit) {
            EXPECT_EQ(exit.status, 2);
        }
    }
}

TEST(Cli, RunCommandRunsABundlesBinary)
{
    const QTemporaryDir tmp;
    const QString root = Sonde::Instance::canonicalPath(tmp.path());
    QDir().mkpath(root + QStringLiteral("/Fake.app/Contents/MacOS"));
    EXPECT_EQ(runCommand(object(R"({"run": ["Fake.app", "--x"]})"), root),
              QStringList({ root + QStringLiteral("/Fake.app/Contents/MacOS/Fake"),
                            QStringLiteral("--x") }));
    EXPECT_EQ(runCommand(object(R"({"run": ["build/app"]})"), root),
              QStringList({ QStringLiteral("build/app") }));
}

TEST(Cli, ThisProcessIsAliveAndHasAStartTime)
{
    const qint64 self = QCoreApplication::applicationPid();
    EXPECT_TRUE(processAlive(self));
    const QString started = processStartTime(self);
    EXPECT_FALSE(started.isEmpty());
    EXPECT_EQ(processStartTime(self), started); // the same every time
    EXPECT_FALSE(processAlive(0));
}

#ifndef Q_OS_WIN
/// @brief Sets TZ for the life of the object, and puts it back after.
class TimeZoneSet
{
public:
    /// @brief Sets TZ to @p zone.
    explicit TimeZoneSet(const char *zone) : m_had(qEnvironmentVariableIsSet("TZ"))
    {
        m_was = qgetenv("TZ");
        qputenv("TZ", zone);
        tzset();
    }
    /// @brief Puts TZ back as it was.
    ~TimeZoneSet()
    {
        if (m_had) {
            qputenv("TZ", m_was);
        } else {
            qunsetenv("TZ");
        }
        tzset();
    }
    Q_DISABLE_COPY_MOVE(TimeZoneSet)

private:
    bool m_had; ///< Whether TZ was set before.
    QByteArray m_was; ///< What it was.
};

TEST(Cli, AStartTimeIsTheSameInAnotherTimeZone)
{
    // `sonde start` and `sonde stop` may run in shells with different time zones.
    const qint64 self = QCoreApplication::applicationPid();
    QString east;
    QString west;
    {
        const TimeZoneSet zone("XST-5");
        east = processStartTime(self);
    }
    {
        const TimeZoneSet zone("YST7");
        west = processStartTime(self);
    }
    EXPECT_FALSE(east.isEmpty());
    EXPECT_EQ(east, west);
    EXPECT_TRUE(processStartedAt(self, east));
    EXPECT_FALSE(processStartedAt(self, QString()));
    EXPECT_FALSE(processStartedAt(self, QStringLiteral("something else")));
}

TEST(Cli, AStartTimeRecordedTheOldWayStillMatches)
{
    // Before 1.15 the pid file held the start as `ps -o lstart=` gives it, in local time.
    const qint64 self = QCoreApplication::applicationPid();
    QProcess ps;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
    ps.setProcessEnvironment(env);
    ps.start(QStringLiteral("ps"),
             { QStringLiteral("-o"), QStringLiteral("lstart="), QStringLiteral("-p"),
               QString::number(self) });
    ASSERT_TRUE(ps.waitForFinished(10000));
    const QString old = QString::fromLocal8Bit(ps.readAllStandardOutput()).trimmed();
    ASSERT_FALSE(old.isEmpty());
    EXPECT_TRUE(processStartedAt(self, old)) << qPrintable(old);
}
#endif

TEST(Cli, HoldSecondsAreBetween0And3600)
{
    EXPECT_EQ(Sonde::Bridge::holdSeconds(QStringLiteral("0")), 0);
    EXPECT_EQ(Sonde::Bridge::holdSeconds(QStringLiteral("3600")), 3600);
    EXPECT_FALSE(Sonde::Bridge::holdSeconds(QStringLiteral("3601")).has_value());
    EXPECT_FALSE(Sonde::Bridge::holdSeconds(QStringLiteral("-1")).has_value());
    EXPECT_FALSE(Sonde::Bridge::holdSeconds(QStringLiteral("soon")).has_value());
}

TEST(Cli, LongUsageIsWrappedAsArgparseWrapsIt)
{
    const QByteArray columns = qgetenv("COLUMNS");
    qunsetenv("COLUMNS");
    const ArgumentSpec spec{
        QStringLiteral("sonde bridge"),
        { },
        QStringLiteral("socket"),
        { { QStringLiteral("--hold"), QStringLiteral("HOLD"), QStringLiteral("passed on"), false },
          { QStringLiteral("--docker"), QStringLiteral("CONTAINER"), QString(), false },
          { QStringLiteral("--user"), QStringLiteral("USER"), QString(), false },
          { QStringLiteral("--timeout"), QStringLiteral("TIMEOUT"), QString(), true } },
        true,
        QStringLiteral("the socket")
    };
    EXPECT_TRUE(helpText(spec).startsWith(QStringLiteral(
            "usage: sonde bridge [-h] [--hold HOLD] [--docker CONTAINER] [--user USER]\n"
            "                    [--timeout TIMEOUT]\n"
            "                    [socket]\n\n"
            "positional arguments:\n"
            "  socket              the socket\n")));
    if (!columns.isNull())
        qputenv("COLUMNS", columns);
}

TEST(Cli, MigrateMovesTheGrantsOfTheMovedLibrary)
{
    // The working directory as the temporary directory spells it, which may not be the
    // canonical spelling grants record (/var on macOS is a link; Windows may give 8.3 names).
    const QTemporaryDir tmp;
    const QString work = tmp.filePath(QStringLiteral("project"));
    writeFile(work + QStringLiteral("/.qtmcp-run.json"), R"({"run": ["app"], "local": "x"})");
    writeFile(work + QStringLiteral("/.qtmcp/qml/hello.qml"), "Item {}\n");
    const QString trustFile = tmp.filePath(QStringLiteral("trust.json"));
    const Sonde::Trust::TrustStore store(trustFile);
    QString error;
    ASSERT_TRUE(store.trust(
            { { QStringLiteral("hello"),
                Sonde::Instance::canonicalPath(work + QStringLiteral("/.qtmcp/qml/hello.qml")),
                Sonde::Trust::sha256("Item {}\n") } },
            true, QString(), QStringLiteral("user"), &error))
            << error.toStdString();

    const QByteArray savedTrustFile = qgetenv("SONDE_TRUST_FILE");
    qputenv("SONDE_TRUST_FILE", trustFile.toLocal8Bit());
    const QString before = QDir::currentPath();
    QDir::setCurrent(work);
    migrate(QString());
    QDir::setCurrent(before);
    if (savedTrustFile.isNull()) {
        qunsetenv("SONDE_TRUST_FILE");
    } else {
        qputenv("SONDE_TRUST_FILE", savedTrustFile);
    }

    const auto entries = store.entries(&error);
    ASSERT_TRUE(entries.has_value()) << error.toStdString();
    ASSERT_EQ(entries->size(), 1);
    EXPECT_EQ(entries->first().path,
              Sonde::Instance::canonicalPath(work + QStringLiteral("/.sonde/qml/hello.qml")));
}

TEST(Cli, MigrateRemovesALinkedStateDirectoryButNotWhatItPointsAt)
{
#ifdef Q_OS_WIN
    GTEST_SKIP() << "QFile::link makes a shortcut on Windows, not a link";
#endif
    const QTemporaryDir tmp;
    const QString work = tmp.filePath(QStringLiteral("project"));
    const QString precious = tmp.filePath(QStringLiteral("precious/keep.txt"));
    writeFile(work + QStringLiteral("/.qtmcp-run.json"), R"({"run": ["app"]})");
    writeFile(precious, "mine\n");
    // A checkout can hold a link where the old state directory was.
    ASSERT_TRUE(QFile::link(tmp.filePath(QStringLiteral("precious")),
                            work + QStringLiteral("/.qtmcp-run")));

    const QString before = QDir::currentPath();
    QDir::setCurrent(work);
    migrate(QString());
    QDir::setCurrent(before);

    EXPECT_TRUE(QFile::exists(precious)) << "migrate removed what the link points at";
    EXPECT_FALSE(QFileInfo(work + QStringLiteral("/.qtmcp-run")).isSymLink());
}

TEST(Cli, ALinkedStateDirectoryIsRefused)
{
#ifdef Q_OS_WIN
    GTEST_SKIP() << "QFile::link makes a shortcut on Windows, not a link";
#endif
    // A checkout can commit .sonde/state as a link: sonde start would empty its images
    // directory, wherever it leads.
    const QTemporaryDir tmp;
    const QString root = tmp.filePath(QStringLiteral("project"));
    const QString precious = tmp.filePath(QStringLiteral("precious/images/keep.png"));
    writeFile(root + QStringLiteral("/.sonde/config.json"), R"({"run": ["app"]})");
    writeFile(precious, "mine\n");
    ASSERT_TRUE(QFile::link(tmp.filePath(QStringLiteral("precious")),
                            root + QStringLiteral("/.sonde/state")));
    const Project project{ root };
    EXPECT_EQ(failure([&project] { project.makeState(); }),
              QDir::toNativeSeparators(root + QStringLiteral("/.sonde/state"))
                      + QStringLiteral(" is a link: sonde keeps this machine's state there, in "
                                       "a directory of its own. Remove the link."));
    EXPECT_TRUE(QFile::exists(precious));

    // An application's directory is inside the link (design 0159).
    const Project app{ root, QStringLiteral("server") };
    EXPECT_TRUE(failure([&app] { app.makeState(); }).contains(QStringLiteral(" is a link")));
    EXPECT_FALSE(QFileInfo::exists(tmp.filePath(QStringLiteral("precious/server"))));
}

/// @brief The URL clientFrom() picks, with no option or variable naming one, in @p dir.
QString urlChosenIn(const QString &dir)
{
    const QByteArray url = qgetenv("SONDE_URL");
    const QByteArray local = qgetenv("SONDE_LOCAL");
    qunsetenv("SONDE_URL");
    qunsetenv("SONDE_LOCAL");
    const QString before = QDir::currentPath();
    QDir::setCurrent(dir);
    QString chosen;
    const QString failed = failure([&chosen] { chosen = clientFrom(Options{ }).url(); });
    QDir::setCurrent(before);
    if (!url.isNull())
        qputenv("SONDE_URL", url);
    if (!local.isNull())
        qputenv("SONDE_LOCAL", local);
    return failed == QLatin1StringView("(no exit)") ? chosen : failed;
}

TEST(Cli, TheEndpointFileIsReadOnlyInTheProjectAndOnlyForThisMachine)
{
    const QTemporaryDir tmp;
    const QString project = tmp.filePath(QStringLiteral("app"));
    writeFile(project + QStringLiteral("/.sonde/config.json"), R"({"run": ["app"]})");
    const QString record = project + QStringLiteral("/.sonde/state/endpoint.json");
    writeFile(record, R"({"url": "http://127.0.0.1:9318/mcp"})");
    EXPECT_EQ(urlChosenIn(project + QStringLiteral("/.sonde")),
              QStringLiteral("http://127.0.0.1:9318/mcp"));

    // A checkout can commit one that sends SONDE_TOKEN elsewhere.
    writeFile(record, R"({"url": "http://evil.example/mcp"})");
    EXPECT_EQ(urlChosenIn(project),
              QDir::toNativeSeparators(QStringLiteral(".sonde/state/endpoint.json"))
                      + QStringLiteral(" names http://evil.example/mcp, which isn't on this "
                                       "machine: sonde writes only 127.0.0.1 there. Delete the "
                                       "file, or give --url."));
    writeFile(record, R"({"url": "http://[::1]:9318/mcp"})");
    EXPECT_EQ(urlChosenIn(project), QStringLiteral("http://[::1]:9318/mcp"));

    // A project inside it reads its own, not the one above.
    const QString nested = project + QStringLiteral("/worktrees/x");
    writeFile(nested + QStringLiteral("/.sonde/config.json"), R"({"run": ["app"]})");
    EXPECT_EQ(urlChosenIn(nested), QStringLiteral("http://127.0.0.1:8765/mcp"));
    // Outside any project, none is read.
    writeFile(tmp.filePath(QStringLiteral("loose/.sonde/state/endpoint.json")),
              R"({"url": "http://127.0.0.1:9318/mcp"})");
    EXPECT_EQ(urlChosenIn(tmp.filePath(QStringLiteral("loose"))),
              QStringLiteral("http://127.0.0.1:8765/mcp"));
}

// --- sonde symbolize (design 0016) --------------------------------------------------------

// Not static, never inlined: a function of this program for `sonde symbolize` to name.
Q_NEVER_INLINE int sondeCliTestNamedFunction(int x);

int sondeCliTestNamedFunction(int x)
{
    return x * 3 + 1;
}

namespace {

/// @brief A stall with one sample of one frame, inside sondeCliTestNamedFunction, without
///        the name the application may have given it.
QJsonObject unnamedStall()
{
    Sonde::Detail::RawStack raw;
    raw.pcs.at(0) = reinterpret_cast<quintptr>(&sondeCliTestNamedFunction) + 4;
    raw.count = 1;
    Sonde::Detail::FrameNamer namer;
    QJsonArray frames = namer.frames(raw);
    QJsonObject frame = frames.at(0).toObject();
    frame.remove(QStringLiteral("name"));
    frames.replace(0, frame);
    return { { QStringLiteral("samples"),
               QJsonArray{ QJsonObject{ { QStringLiteral("atMs"), 300 },
                                        { QStringLiteral("frames"), frames } } } },
             { QStringLiteral("modules"), namer.modules() } };
}

/// @brief The name of the first frame of @p stall.
QString firstName(const QJsonObject &stall)
{
    return stall.value(QStringLiteral("samples"))
            .toArray()
            .at(0)
            .toObject()
            .value(QStringLiteral("frames"))
            .toArray()
            .at(0)
            .toObject()
            .value(QStringLiteral("name"))
            .toString();
}

/// @brief Whether this platform's naming tool is installed.
bool haveNamingTool()
{
#if defined(Q_OS_MACOS)
    return !QStandardPaths::findExecutable(QStringLiteral("atos")).isEmpty();
#elif defined(Q_OS_WIN)
    return false;
#else
    return !QStandardPaths::findExecutable(QStringLiteral("addr2line")).isEmpty()
            || !QStandardPaths::findExecutable(QStringLiteral("llvm-symbolizer")).isEmpty();
#endif
}

} // namespace

TEST(Symbolize, NamesAFrameOfThisProgram)
{
    if (!haveNamingTool())
        GTEST_SKIP() << "no addr2line, llvm-symbolizer or atos";
    const QJsonObject stall = unnamedStall();
    const QJsonObject module = stall.value(QStringLiteral("modules")).toArray().at(0).toObject();
    EXPECT_EQ(Sonde::Cli::binaryFacts(module.value(QStringLiteral("path")).toString()).buildId,
              module.value(QStringLiteral("buildId")).toString());
    QStringList notes;
    const QJsonObject named = Sonde::Cli::nameFrames(stall, notes);
    EXPECT_TRUE(firstName(named).contains(QStringLiteral("sondeCliTestNamedFunction")))
            << firstName(named).toStdString() << " " << notes.join(u'\n').toStdString();
}

TEST(Symbolize, SaysThatNoToolIsInstalled)
{
#if defined(Q_OS_WIN)
    GTEST_SKIP() << "on Windows the application names frames itself";
#endif
    const QByteArray path = qgetenv("PATH");
    const QTemporaryDir empty;
    qputenv("PATH", QFile::encodeName(empty.path()));
    QStringList notes;
    const QJsonObject named = Sonde::Cli::nameFrames(unnamedStall(), notes);
    qputenv("PATH", path);
    EXPECT_TRUE(notes.join(u'\n').contains(QStringLiteral("no tool to")))
            << notes.join(u'\n').toStdString();
#if defined(Q_OS_LINUX)
    // From the program's own symbols: only the lines are missing.
    EXPECT_TRUE(firstName(named).contains(QStringLiteral("sondeCliTestNamedFunction")));
    EXPECT_TRUE(notes.join(u'\n').contains(QStringLiteral("files and lines")))
            << notes.join(u'\n').toStdString();
#endif
}

TEST(Symbolize, LeavesFramesOfARebuiltModuleUnnamed)
{
#if defined(Q_OS_WIN)
    GTEST_SKIP() << "on Windows the application names frames itself";
#endif
    QJsonObject stall = unnamedStall();
    QJsonArray modules = stall.value(QStringLiteral("modules")).toArray();
    QJsonObject module = modules.at(0).toObject();
    module.insert(QStringLiteral("buildId"), QStringLiteral("00112233"));
    modules.replace(0, module);
    stall.insert(QStringLiteral("modules"), modules);
    QStringList notes;
    const QJsonObject named = Sonde::Cli::nameFrames(stall, notes);
    EXPECT_TRUE(firstName(named).isEmpty());
    ASSERT_EQ(notes.size(), 1);
    EXPECT_TRUE(notes.first().contains(QStringLiteral("rebuilt"))) << notes.first().toStdString();
}

TEST(Symbolize, TellsAStrippedElfFileFromOneWithASymbolTable)
{
    // A 64-bit little-endian ELF header and two section headers, the second of type
    // @p secondType: 2 is a full symbol table (SHT_SYMTAB), 11 only exported ones (SHT_DYNSYM).
    const auto elf = [](quint32 secondType) {
        QByteArray bytes(64 + 2 * 64, '\0');
        bytes.replace(0, 4,
                      QByteArray("\x7f"
                                 "ELF",
                                 4));
        bytes.replace(4, 2, QByteArray("\x02\x01", 2)); // ELFCLASS64, little-endian
        qToLittleEndian<quint64>(64, bytes.data() + 40); // e_shoff
        qToLittleEndian<quint16>(64, bytes.data() + 58); // e_shentsize
        qToLittleEndian<quint16>(2, bytes.data() + 60); // e_shnum
        qToLittleEndian<quint32>(secondType, bytes.data() + 64 + 64 + 4); // sh_type
        return bytes;
    };
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const auto write = [&](const QString &name, const QByteArray &bytes) {
        QFile f(dir.filePath(name));
        EXPECT_TRUE(f.open(QIODevice::WriteOnly));
        f.write(bytes);
        return f.fileName();
    };
    EXPECT_FALSE(
            Sonde::Cli::binaryFacts(write(QStringLiteral("stripped.so"), elf(11))).symbolTable);
    EXPECT_TRUE(Sonde::Cli::binaryFacts(write(QStringLiteral("full.so"), elf(2))).symbolTable);
}

TEST(Symbolize, FindsTheStallsInAppStatus)
{
    const QJsonObject stall{ { QStringLiteral("samples"), QJsonArray() },
                             { QStringLiteral("modules"), QJsonArray() } };
    const QJsonObject status{
        { QStringLiteral("currentStall"), stall },
        { QStringLiteral("recentStalls"),
          QJsonArray{
                  QJsonObject{ { QStringLiteral("sequence"), 7 },
                               { QStringLiteral("timestamp"), QStringLiteral("12:00") },
                               { QStringLiteral("data"),
                                 QJsonObject{ { QStringLiteral("blockedMs"), 900 },
                                              { QStringLiteral("samples"), QJsonArray() },
                                              { QStringLiteral("modules"), QJsonArray() } } } } } },
    };
    const auto found = Sonde::Cli::findStalls(status);
    ASSERT_EQ(found.size(), 2);
    QStringList titles;
    for (const auto &f : found)
        titles << f.first;
    EXPECT_TRUE(titles.contains(QStringLiteral("The stall in progress")));
    EXPECT_TRUE(titles.contains(QStringLiteral("Stall #7, 12:00, blocked for about 900 ms")))
            << titles.join(u'|').toStdString();
}

// Design 0152, D1: app_status has the samples of one stall only.
TEST(Symbolize, TheOtherStallsComeFromEventRead)
{
    const auto stall = [](int sequence, bool sampled) {
        QJsonObject data{ { QStringLiteral("blockedMs"), 900 } };
        if (sampled) {
            data.insert(QStringLiteral("samples"), QJsonArray());
            data.insert(QStringLiteral("modules"), QJsonArray());
        }
        return QJsonObject{ { QStringLiteral("sequence"), sequence },
                            { QStringLiteral("timestamp"), QStringLiteral("12:00") },
                            { QStringLiteral("data"), data } };
    };
    const QJsonObject status{ { QStringLiteral("recentStalls"),
                                QJsonArray{ stall(7, false), stall(9, true) } } };
    const QJsonObject events{ { QStringLiteral("events"),
                                QJsonArray{ stall(7, true), stall(9, true) } } };
    EXPECT_EQ(Sonde::Cli::findStalls(status).size(), 1);
    const auto all = Sonde::Cli::findStalls(Sonde::Cli::withRecentStalls(status, events));
    ASSERT_EQ(all.size(), 2);
    EXPECT_TRUE(all.first().first.startsWith(QStringLiteral("Stall #7")));
    // An application that doesn't answer event_read: what app_status has.
    EXPECT_EQ(Sonde::Cli::withRecentStalls(status, { }), status);
}

// Design 0150: event_read's reply with an event's stack.
TEST(Symbolize, FindsTheStackOfAnyEvent)
{
    const QJsonObject sample{ { QStringLiteral("frames"), QJsonArray() } };
    const QJsonObject reply{
        { QStringLiteral("events"),
          QJsonArray{
                  QJsonObject{ { QStringLiteral("sequence"), 12 },
                               { QStringLiteral("timestamp"), QStringLiteral("12:00") },
                               { QStringLiteral("message"),
                                 QStringLiteral("edit; by save(); the stack:\n  save()") },
                               { QStringLiteral("data"),
                                 QJsonObject{ { QStringLiteral("samples"), QJsonArray{ sample } },
                                              { QStringLiteral("modules"), QJsonArray() } } } } } }
    };
    const auto found = Sonde::Cli::findStalls(reply);
    ASSERT_EQ(found.size(), 1);
    EXPECT_EQ(found.first().first.toStdString(), "Event #12, 12:00, edit; by save()");
}

TEST(Symbolize, LastIsTheStallInProgressOrTheNewest)
{
    using Stalls = QList<std::pair<QString, QJsonObject>>;
    const auto stall = [](const char *title) {
        return std::pair<QString, QJsonObject>(QLatin1StringView(title), QJsonObject());
    };
    const Stalls ended{ stall("Stall #7"), stall("Stall #9") };
    EXPECT_EQ(Sonde::Cli::lastStall(ended), Stalls{ stall("Stall #9") });
    const Stalls inProgress{ stall("The stall in progress"), stall("Stall #7") };
    EXPECT_EQ(Sonde::Cli::lastStall(inProgress), Stalls{ stall("The stall in progress") });
    EXPECT_TRUE(Sonde::Cli::lastStall({ }).isEmpty());
}

// --- The command catalogue, the man pages and the completions (design 0036) ----------------

TEST(Catalogue, EverythingMadeFromItHasEveryCommandAndOption)
{
    const QString help = Sonde::Cli::usageText();
    const QString man = Sonde::Cli::manPage(QStringLiteral("sonde")).value_or(QString());
    const QString bash = Sonde::Cli::completionScript(QStringLiteral("bash")).value_or(QString());
    const QString zsh = Sonde::Cli::completionScript(QStringLiteral("zsh")).value_or(QString());
    ASSERT_FALSE(man.isEmpty());
    // The man page escapes hyphens.
    const auto inMan = [&man](QString text) {
        return man.contains(text.replace(u'-', QStringLiteral("\\-")));
    };
    for (const Sonde::Cli::CommandDoc &c : Sonde::Cli::commands()) {
        EXPECT_TRUE(help.contains(QStringLiteral("sonde ") + c.name)) << c.name.toStdString();
        EXPECT_TRUE(inMan(QStringLiteral("sonde ") + c.name)) << c.name.toStdString();
        if (c.name.startsWith(u'-'))
            continue;
        EXPECT_TRUE(bash.contains(QStringLiteral("        %1)\n").arg(c.name)))
                << c.name.toStdString();
        EXPECT_TRUE(zsh.contains(QStringLiteral("        %1)\n").arg(c.name)))
                << c.name.toStdString();
        for (const auto &flag : c.spec.flags) {
            EXPECT_TRUE(inMan(flag.first))
                    << c.name.toStdString() << " " << flag.first.toStdString();
            EXPECT_TRUE(bash.contains(flag.first)) << flag.first.toStdString();
            EXPECT_TRUE(zsh.contains(flag.first)) << flag.first.toStdString();
        }
        for (const Sonde::Cli::ValueOption &v : c.spec.values) {
            EXPECT_TRUE(inMan(v.name)) << c.name.toStdString() << " " << v.name.toStdString();
            EXPECT_TRUE(bash.contains(v.name) && zsh.contains(v.name)) << v.name.toStdString();
        }
    }
    for (const Sonde::Cli::GlobalOptionDoc &o : Sonde::Cli::globalOptions()) {
        EXPECT_TRUE(help.contains(o.name) && inMan(o.name)) << o.name.toStdString();
        EXPECT_TRUE(bash.contains(o.name) && zsh.contains(o.name)) << o.name.toStdString();
    }
}

TEST(Catalogue, TheBridgesManPageHasEveryOption)
{
    const QString man = Sonde::Cli::manPage(QStringLiteral("sonde-bridge")).value_or(QString());
    ASSERT_TRUE(man.startsWith(QStringLiteral(".TH SONDE\\-BRIDGE 1")));
    const QString bash = Sonde::Cli::completionScript(QStringLiteral("bash")).value_or(QString());
    for (const Sonde::Bridge::OptionDoc &o : Sonde::Bridge::commandLineOptions()) {
        const QString name = QStringLiteral("--") + o.name;
        EXPECT_TRUE(man.contains(QString(name).replace(u'-', QStringLiteral("\\-"))))
                << name.toStdString();
        EXPECT_TRUE(bash.contains(name)) << name.toStdString();
    }
}

TEST(Catalogue, TheViewersManPageHasViewsOptions)
{
    const QString man = Sonde::Cli::manPage(QStringLiteral("sonde-viewer")).value_or(QString());
    ASSERT_TRUE(man.startsWith(QStringLiteral(".TH SONDE\\-VIEWER 1")));
    const Sonde::Cli::CommandDoc *view = Sonde::Cli::command(QStringLiteral("view"));
    ASSERT_NE(view, nullptr);
    for (const auto &[flag, help] : view->spec.flags) {
        EXPECT_TRUE(man.contains(QString(flag).replace(u'-', QStringLiteral("\\-"))))
                << flag.toStdString();
    }
    for (const Sonde::Cli::ValueOption &v : view->spec.values) {
        EXPECT_TRUE(man.contains(QString(v.name).replace(u'-', QStringLiteral("\\-"))))
                << v.name.toStdString();
    }
    EXPECT_TRUE(man.contains(QStringLiteral("model_read"))) << "what sonde view does, in full";
}

TEST(Catalogue, BashOffersANameFromTheApplicationWithoutRunningIt)
{
#ifdef Q_OS_WIN
    GTEST_SKIP() << "no bash to run the script";
#else
    const QString bash = QStandardPaths::findExecutable(QStringLiteral("bash"));
    if (bash.isEmpty())
        GTEST_SKIP() << "no bash on PATH";
    const QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    const QString marker = tmp.filePath(QStringLiteral("ran"));
    // A sonde whose tools have names a cloned checkout or a hostile server could give.
    QFile fake(tmp.filePath(QStringLiteral("sonde")));
    ASSERT_TRUE(fake.open(QIODevice::WriteOnly));
    fake.write(QStringLiteral("#!/bin/sh\n"
                              "printf '%s\\n' object_tree '$(touch %1)' '`touch %1`'\n")
                       .arg(marker)
                       .toUtf8());
    fake.close();
    fake.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    QFile script(tmp.filePath(QStringLiteral("completion.bash")));
    ASSERT_TRUE(script.open(QIODevice::WriteOnly));
    script.write(Sonde::Cli::completionScript(QStringLiteral("bash")).value_or(QString()).toUtf8());
    script.close();

    // Completes `sonde call <cur>` and prints what is offered, one per line.
    const auto offered = [&](const QString &cur) {
        QProcess shell;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("PATH"), tmp.path() + u':' + env.value(QStringLiteral("PATH")));
        env.insert(QStringLiteral("CUR"), cur);
        shell.setProcessEnvironment(env);
        shell.start(bash,
                    { QStringLiteral("--norc"), QStringLiteral("-c"),
                      QStringLiteral("source \"$1\"; COMP_WORDS=(sonde call \"$CUR\"); "
                                     "COMP_CWORD=2; _sonde; printf '%s\\n' "
                                     "\"${COMPREPLY[@]}\""),
                      QStringLiteral("bash"), script.fileName() });
        EXPECT_TRUE(shell.waitForFinished(10000));
        return QString::fromUtf8(shell.readAllStandardOutput()).split(u'\n', Qt::SkipEmptyParts);
    };
    EXPECT_EQ(offered(QStringLiteral("ob")), QStringList{ QStringLiteral("object_tree") });
    EXPECT_EQ(offered(QString()).size(), 3);
    EXPECT_EQ(offered(QStringLiteral("$")),
              QStringList{ QStringLiteral("$(touch %1)").arg(marker) });
    EXPECT_FALSE(QFile::exists(marker)) << "completion ran a command from a name";
#endif
}

TEST(Catalogue, OnlyBashAndZshHaveScripts)
{
    EXPECT_FALSE(Sonde::Cli::completionScript(QStringLiteral("fish")));
    EXPECT_FALSE(Sonde::Cli::manPage(QStringLiteral("other")));
}

// --- sonde types (design 0035) -------------------------------------------------------------

TEST(ScriptTypes, DeclaresEachToolFromItsSchema)
{
    const QJsonArray tools = QJsonDocument::fromJson(R"([
        {"name": "input_click", "description": "Click.\nTwo lines, and a */ inside.",
         "inputSchema": {"type": "object", "required": ["object"], "properties": {
            "object": {"type": "string", "description": "Object spec."},
            "count": {"type": "integer"},
            "button": {"type": "string", "enum": ["left", "right"]},
            "modifiers": {"type": "array", "items": {"type": "string", "enum": ["shift", "ctrl"]}},
            "parent": {"type": "array", "items": {"type": "integer"}},
            "params": {"type": "object"},
            "value": {}}}},
        {"name": "app_info", "description": "Info.", "inputSchema": {"type": "object"}}
    ])")
                                     .array();
    const QString d = Sonde::Cli::scriptDeclarations(tools);
    EXPECT_TRUE(d.contains(QStringLiteral("interface InputClickArgs {\n")));
    EXPECT_TRUE(d.contains(QStringLiteral("    /** Object spec. */\n    object: string;\n")));
    EXPECT_TRUE(d.contains(QStringLiteral("    count?: number;\n")));
    EXPECT_TRUE(d.contains(QStringLiteral("    button?: \"left\" | \"right\";\n")));
    EXPECT_TRUE(d.contains(QStringLiteral("    modifiers?: (\"shift\" | \"ctrl\")[];\n")));
    EXPECT_TRUE(d.contains(QStringLiteral("    parent?: number[];\n")));
    EXPECT_TRUE(d.contains(QStringLiteral("    params?: { [key: string]: unknown };\n")));
    EXPECT_TRUE(d.contains(QStringLiteral("    value?: unknown;\n")));
    // A required argument makes the argument object required.
    EXPECT_TRUE(d.contains(
            QStringLiteral("declare function input_click(args: InputClickArgs): SondeResult;")));
    EXPECT_TRUE(d.contains(
            QStringLiteral("declare function app_info(args?: AppInfoArgs): SondeResult;")));
    EXPECT_TRUE(
            d.contains(QStringLiteral("/**\n * Click.\n * Two lines, and a *\\/ inside.\n */\n")));
    EXPECT_TRUE(d.contains(
            QStringLiteral("declare function check<T>(value: T, message?: string): T;")));
}

// --- sonde record's script (design 0035, phase 2) ---------------------------------------

TEST(RecordedScript, WritesEachStepAsTheCallThatDoesIt)
{
    const QJsonObject recording = QJsonDocument::fromJson(R"({
        "steps": [
            {"call": "input_text", "args": {"object": "#couponEdit", "text": "SAVE10"}},
            {"call": "input_click", "args": {"object": "#applyCoupon"}},
            {"call": "input_click", "args": {"object": "#placeOrder"}, "pauseMs": 2140},
            {"call": "input_click", "args": {"object": "#dialog/QPushButton[text=OK]"}, "waitFor": "#dialog/QPushButton[text=OK]"},
            {"call": "cell_click", "args": {"object": "#table", "row": 3, "column": 1, "count": 2}},
            {"call": "input_click", "args": {"object": "#form", "x": 120, "y": 64}, "note": "No unique spec for this QLineEdit"},
            {"call": "input_text", "args": {"object": "#passwordEdit", "text": ""}, "secret": 0}
        ],
        "loggedAfterLastStep": ["Order placed: quantity 1"],
        "secrets": ["#passwordEdit"]
    })")
                                          .object();
    const QString script =
            Sonde::Cli::recordedScript(recording, QStringLiteral("2026-12-03"), true);
    const QStringList expected{
        QStringLiteral("// Recorded by `sonde record` on 2026-12-03."),
        QStringLiteral("// Run it with the password typed while recording, in this order: sonde "
                       "run SCRIPT PASSWORD1"),
        QStringLiteral("start();"),
        QStringLiteral(R"(input_text({ object: "#couponEdit", text: "SAVE10" });)"),
        QStringLiteral(R"(input_click({ object: "#applyCoupon" });)"),
        QStringLiteral("// sleep(2140);  // paused 2.1 s here while recording"),
        QStringLiteral(R"(input_click({ object: "#placeOrder" });)"),
        QStringLiteral(
                R"(state_wait({ exists: "#dialog/QPushButton[text=OK]", timeoutMs: 10000 });)"),
        QStringLiteral(R"(input_click({ object: "#dialog/QPushButton[text=OK]" });)"),
        QStringLiteral(
                R"({ const cell = model_locate({ object: "#table", column: 1, row: 3 }); input_click({ count: 2, window: cell.window, x: cell.centerX, y: cell.centerY }); })"),
        QStringLiteral("// No unique spec for this QLineEdit"),
        QStringLiteral(R"(input_click({ object: "#form", x: 120, y: 64 });)"),
        QStringLiteral(
                R"(input_text({ object: "#passwordEdit", text: args[0] /* the password for #passwordEdit */ });)"),
        QString(),
        QStringLiteral("// TODO: check what should be true now. The application logged, after the "
                       "last step:"),
        QStringLiteral(
                R"(// check(event_wait({ contains: "Order placed: quantity 1", sinceSequence: 0, timeoutMs: 2000 }));)"),
    };
    EXPECT_EQ(script, expected.join(u'\n') + u'\n') << script.toStdString();
}

TEST(RecordedScript, WithoutARestartOrLogLines)
{
    const QString script =
            Sonde::Cli::recordedScript(QJsonObject(), QStringLiteral("2026-12-03"), false);
    EXPECT_FALSE(script.contains(QStringLiteral("start();")));
    EXPECT_TRUE(
            script.contains(QStringLiteral("// TODO: check what should be true now, for example")));
}

TEST(Bridge, ServersSpeakEveryProtocolVersionTheBridgeAnswersWith)
{
    // A bridge that answers initialize itself (design 0038) promises the client a version
    // the application must then speak too.
    Sonde::Server server;
    const QString name = SondeTest::uniqueName(QStringLiteral("bridge-versions"));
    ASSERT_TRUE(server.listenLocal(name));
    for (const QString &version : Sonde::Bridge::protocolVersions()) {
        SondeTest::LocalClient client(name);
        const QJsonObject r = client.initialize(version);
        EXPECT_EQ(r.value(QStringLiteral("result"))
                          .toObject()
                          .value(QStringLiteral("protocolVersion"))
                          .toString()
                          .toStdString(),
                  version.toStdString());
    }
}

// --- The calling commands over a local socket (design 0047) --------------------------------

namespace {

/// @brief What @p f prints on stdout; its Exit's message if it fails.
template <typename F>
std::string printed(F f)
{
    testing::internal::CaptureStdout();
    std::string failed;
    try {
        f();
    } catch (const Exit &exit) {
        failed = "(failed: " + exit.message.toStdString() + ")";
    }
    static_cast<void>(std::fflush(stdout));
    return testing::internal::GetCapturedStdout() + failed;
}

/// @brief Makes @p server listen on local socket @p name, with a tool, test_echo, that gives
///        its arguments back as its structured content.
bool listenWithATool(Sonde::Server &server, const QString &name)
{
    Sonde::ToolDefinition echo;
    echo.name = QStringLiteral("test_echo");
    echo.description = QStringLiteral("Gives its arguments back.");
    if (!server.hasTool(echo.name)) {
        server.addTool(echo, [](const QJsonObject &arguments) {
            return Sonde::ToolResult::structured(arguments);
        });
    }
    return server.listenLocal(name);
}

/// @brief Sets an environment variable, or unsets it, for the object's lifetime, and then
///        puts back what it was.
class EnvironmentVariable
{
public:
    /// @brief Sets @p name to @p value, or unsets it if @p value is null.
    EnvironmentVariable(const char *name, const QByteArray &value)
        : m_name(name), m_was(qgetenv(name)), m_wasSet(qEnvironmentVariableIsSet(name))
    {
        if (value.isNull()) {
            qunsetenv(name);
        } else {
            qputenv(name, value);
        }
    }
    /// @brief Puts back what the variable was.
    ~EnvironmentVariable()
    {
        if (m_wasSet) {
            qputenv(m_name, m_was);
        } else {
            qunsetenv(m_name);
        }
    }
    EnvironmentVariable(const EnvironmentVariable &) = delete;
    EnvironmentVariable &operator=(const EnvironmentVariable &) = delete;
    EnvironmentVariable(EnvironmentVariable &&) = delete;
    EnvironmentVariable &operator=(EnvironmentVariable &&) = delete;

private:
    const char *m_name; ///< The variable.
    QByteArray m_was; ///< Its value before.
    bool m_wasSet; ///< Whether it was set before.
};

/// @brief Options with --local @p name.
Options localOptions(const QString &name)
{
    Options options;
    options.local = name;
    return options;
}

/// @brief The options takeOptions() takes from @p args, and the words it leaves.
std::pair<Options, QStringList> takenFrom(QStringList args)
{
    const Options options = takeOptions(args);
    return { options, args };
}

} // namespace

#if !defined(Q_OS_WIN)
TEST(Cli, ALocalNameTooLongForSomeCheckoutsIsWarnedOf)
{
    // Design 0191: a "local" name that fits with this checkout's key and not with the
    // longest. An executable whose key is short enough to leave room between the two.
    const QTemporaryDir tmp;
    const QString root = Sonde::Instance::canonicalPath(tmp.path());
    const qsizetype longest = Sonde::Instance::longestKey().size();
    QString program;
    QString key;
    for (int i = 0; i < 100 && program.isEmpty(); ++i) {
        const QString candidate = QStringLiteral("build/app%1").arg(i);
        writeFile(root + u'/' + candidate, "binary");
        key = Sonde::instanceKeyFor(root + u'/' + candidate);
        if (key.size() <= longest - 4)
            program = candidate;
    }
    ASSERT_FALSE(program.isEmpty());
    // The rest of the name, so that this checkout's path is exactly as long as it can be.
    const qsizetype directory = QFile::encodeName(QDir::tempPath() + u'/').size();
    const qsizetype rest = Sonde::LocalName::kMaxPath - directory - key.size();
    ASSERT_GT(rest, 0);
    const QString name = QString(rest, u'n') + QStringLiteral("{instance}");
    const auto config = [&](const QString &local) {
        return object(QStringLiteral(R"({"run": ["%1"], "local": "%2"})")
                              .arg(program, local)
                              .toUtf8()
                              .constData());
    };

    const Endpoints fits(config(name), root);
    EXPECT_EQ(QFile::encodeName(QDir::tempPath() + u'/' + fits.local()).size(),
              Sonde::LocalName::kMaxPath);
    const QString warning = fits.lengthWarning();
    EXPECT_TRUE(warning.startsWith(
            QStringLiteral("sonde: warning: the local name \"%1\" fits").arg(name)))
            << warning.toStdString();
    EXPECT_TRUE(warning.contains(QStringLiteral("Cut %1 characters").arg(longest - key.size())))
            << warning.toStdString();

    // sonde endpoint: the warning on stderr, stdout as before.
    const Project project{ root };
    testing::internal::CaptureStderr();
    const std::string out = printed([&] { showEndpoint(config(name), project); });
    const std::string err = testing::internal::GetCapturedStderr();
    EXPECT_EQ(err, warning.toStdString() + "\n");
    EXPECT_EQ(out,
              QStringLiteral("instance: %1\nlocal: %2\n").arg(key, fits.local()).toStdString());

    // Short enough for every key, or too long even here (the application says why): nothing.
    const QString shorter =
            QString(rest - (longest - key.size()), u'n') + QStringLiteral("{instance}");
    EXPECT_EQ(Endpoints(config(shorter), root).lengthWarning(), QString());
    EXPECT_EQ(Endpoints(config(u'n' + name), root).lengthWarning(), QString());
    // Without {instance}, the name is the same in every checkout.
    EXPECT_EQ(Endpoints(config(QString(rest + longest, u'n')), root).lengthWarning(), QString());
}
#endif

TEST(LocalCalls, StatusSaysTheCopyWaitsInAModalWindow)
{
    // Design 0193: the copy that answers has a modal window open, as its app_info says. Its
    // tool runs on this thread, so status() runs on another, as in a separate process.
    Sonde::Server server;
    const QString name = SondeTest::uniqueName(QStringLiteral("cli-modal"));
    QJsonObject info{ { QStringLiteral("pid"), QCoreApplication::applicationPid() } };
    Sonde::ToolDefinition appInfo;
    appInfo.name = QStringLiteral("app_info");
    server.addTool(appInfo,
                   [&info](const QJsonObject &) { return Sonde::ToolResult::structured(info); });
    ASSERT_TRUE(server.listenLocal(name));
    const QTemporaryDir tmp;
    const Project project{ Sonde::Instance::canonicalPath(tmp.path()) };
    const QJsonObject config = object(
            QStringLiteral(R"({"run": ["app"], "local": "%1"})").arg(name).toUtf8().constData());
    const auto statusText = [&] {
        return printed([&] {
            std::atomic<bool> done{ false };
            std::thread asking([&] {
                status(config, project);
                done = true;
            });
            while (!done)
                QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            asking.join();
        });
    };
    std::string out = statusText();
    EXPECT_EQ(out.find("modal window"), std::string::npos) << out;

    info.insert(QStringLiteral("modalWindow"),
                QJsonObject{ { QStringLiteral("window"), QStringLiteral("@0x1") },
                             { QStringLiteral("title"), QStringLiteral("Save Document") },
                             { QStringLiteral("modality"), QStringLiteral("ApplicationModal") } });
    out = statusText();
    EXPECT_NE(out.find("\nwaiting for an answer in a modal window: @0x1 \"Save Document\"\n"),
              std::string::npos)
            << out;
}

TEST(LocalCalls, ToolsListsTheServersTools)
{
    Sonde::Server server;
    const QString name = SondeTest::uniqueName(QStringLiteral("cli-local-tools"));
    ASSERT_TRUE(listenWithATool(server, name));
    const std::string out =
            printed([&] { toolsCommand(localOptions(name), QStringLiteral("tools"), { }); });
    EXPECT_NE(out.find("test_echo              Gives its arguments back."), std::string::npos)
            << out;
}

TEST(LocalCalls, AServerWithoutAppInfoAnswersWithoutIt)
{
    // A Sonde::Core or Sonde::Embedded application built before design 0156: it answers, but
    // has no app_info. The sessions on a worker thread answer while this one waits.
    Sonde::Server server(Sonde::ServerThreading::WorkerThread);
    const QString name = SondeTest::uniqueName(QStringLiteral("cli-no-app-info"));
    ASSERT_TRUE(listenWithATool(server, name));
    const AppInfoReply reply = askAppInfoOverSocket(name);
    EXPECT_TRUE(reply.answered);
    EXPECT_FALSE(reply.info.has_value());
    // Nothing listening: no answer at all.
    const AppInfoReply none = askAppInfoOverSocket(name + QStringLiteral("-none"));
    EXPECT_FALSE(none.answered);
    EXPECT_FALSE(none.info.has_value());
}

TEST(LocalCalls, CallCallsATool)
{
    Sonde::Server server;
    const QString name = SondeTest::uniqueName(QStringLiteral("cli-local-call"));
    ASSERT_TRUE(listenWithATool(server, name));
    const std::string out = printed([&] {
        toolsCommand(localOptions(name), QStringLiteral("call"),
                     { QStringLiteral("test_echo"), QStringLiteral(R"({"word": "hello"})"),
                       QStringLiteral("--json") });
    });
    EXPECT_EQ(out, "{\"word\":\"hello\"}\n");
    // A tool that isn't there: the server's error, as over HTTP.
    EXPECT_EQ(failure([&] {
                  toolsCommand(localOptions(name), QStringLiteral("call"),
                               { QStringLiteral("no_such_tool") });
              }),
              QStringLiteral("Unknown tool: no_such_tool"));
}

TEST(LocalCalls, DescribeGivesTheInstructionsFromItsOwnSession)
{
    Sonde::Server server;
    const QString name = SondeTest::uniqueName(QStringLiteral("cli-local-describe"));
    ASSERT_TRUE(listenWithATool(server, name));
    server.setInstructions(QStringLiteral("Read this first."));
    const std::string out =
            printed([&] { toolsCommand(localOptions(name), QStringLiteral("describe"), { }); });
    EXPECT_EQ(out.rfind("What the server tells every client when it connects:\n\nRead this first.",
                        0),
              0U)
            << out;
    // Nothing is remembered between runs, so there is nothing to forget.
    EXPECT_EQ(failure([&] {
                  toolsCommand(localOptions(name), QStringLiteral("session"),
                               { QStringLiteral("--reset") });
              }),
              QStringLiteral("(no exit)"));
}

TEST(LocalCalls, SondeLocalIsTheServerWithoutAUrl)
{
    Sonde::Server server;
    const QString name = SondeTest::uniqueName(QStringLiteral("cli-local-env"));
    ASSERT_TRUE(listenWithATool(server, name));
    const EnvironmentVariable url("SONDE_URL", QByteArray());
    const EnvironmentVariable local("SONDE_LOCAL", name.toUtf8());
    const std::string out = printed([&] { toolsCommand(Options(), QStringLiteral("tools"), { }); });
    EXPECT_NE(out.find("test_echo "), std::string::npos) << out;
}

#if !defined(Q_OS_WIN)
TEST(LocalCalls, TheDefaultUrlsRefusalNamesSondesSockets)
{
    // Design 0136: with nothing configured, the refusal says where `sonde` looked, and names
    // the local socket a Sonde server listens on, with the --local that reaches it. A closed
    // port stands in for the default URL, which another copy on this machine may be using.
    Sonde::Server server;
    const QString name = SondeTest::uniqueName(QStringLiteral("cli-hint"));
    ASSERT_TRUE(listenWithATool(server, name));
    QTcpServer probe;
    ASSERT_TRUE(probe.listen(QHostAddress::LocalHost));
    const quint16 port = probe.serverPort();
    probe.close();
    Client client(QStringLiteral("http://127.0.0.1:%1/mcp").arg(port), { }, std::nullopt, 0, true);
    const QString why =
            failure([&] { client.request(QStringLiteral("tools/list"), QJsonObject()); });
    EXPECT_TRUE(why.contains(QStringLiteral("the default when there's no --url, SONDE_URL, "
                                            "SONDE_LOCAL or .sonde/config.json.")))
            << why.toStdString();
    EXPECT_TRUE(why.contains(QStringLiteral("\n  %1 ").arg(name))) << why.toStdString();
    EXPECT_TRUE(why.contains(QStringLiteral("pid %1").arg(QCoreApplication::applicationPid())))
            << why.toStdString();
    EXPECT_TRUE(why.contains(QStringLiteral("SONDE_LOCAL="))) << why.toStdString();

    // Without a project, the project commands point to it too.
    const QTemporaryDir tmp;
    const QString before = QDir::currentPath();
    QDir::setCurrent(tmp.path());
    const QString noProject = failure([] { findProject(QString()); });
    QDir::setCurrent(before);
    EXPECT_TRUE(noProject.startsWith(QStringLiteral("no .sonde/config.json here")))
            << noProject.toStdString();
    EXPECT_TRUE(noProject.contains(QStringLiteral("use --local NAME"))) << noProject.toStdString();
    EXPECT_TRUE(noProject.contains(QStringLiteral("\n  %1 ").arg(name))) << noProject.toStdString();
}

TEST(LocalCalls, AUrlTheCallerGaveIsNotExplained)
{
    // Only the default is explained: a URL the caller named refuses as before.
    QTcpServer probe;
    ASSERT_TRUE(probe.listen(QHostAddress::LocalHost));
    const quint16 port = probe.serverPort();
    probe.close();
    const QString url = QStringLiteral("http://127.0.0.1:%1/mcp").arg(port);
    Client client(url, { }, std::nullopt);
    EXPECT_EQ(failure([&] { client.request(QStringLiteral("tools/list"), QJsonObject()); }),
              QStringLiteral("nothing is listening at %1").arg(url));
}
#endif

TEST(LocalCalls, TheDefaultUrlNamesTheApplicationThatAnswers)
{
    // Design 0197: with nothing configured, whatever answers at the default URL may be
    // another's, so sonde names it on standard error, once a session. A port of the test's
    // own stands in for the default, which another copy on this machine may be using.
    const auto withAppInfo = [](Sonde::Server &server, const QJsonObject &info) {
        Sonde::ToolDefinition tool;
        tool.name = QStringLiteral("app_info");
        tool.description = QStringLiteral("Says which application this is.");
        server.addTool(tool,
                       [info](const QJsonObject &) { return Sonde::ToolResult::structured(info); });
    };
    Sonde::Server server;
    withAppInfo(server,
                { { QStringLiteral("executable"), QStringLiteral("/builds/app") },
                  { QStringLiteral("pid"), 4242 } });
    ASSERT_TRUE(server.listenHttp(QHostAddress::LocalHost, 0));
    const QString url = server.httpUrl().toString();
    Client client(url, { }, std::nullopt, 0, true);
    testing::internal::CaptureStderr();
    client.request(QStringLiteral("tools/list"), QJsonObject());
    EXPECT_EQ(testing::internal::GetCapturedStderr(),
              QStringLiteral("sonde: nothing configured here, so the default %1: /builds/app "
                             "(pid 4242)\n")
                      .arg(url)
                      .toStdString());
    // The same session: said once.
    testing::internal::CaptureStderr();
    client.request(QStringLiteral("tools/list"), QJsonObject());
    EXPECT_EQ(testing::internal::GetCapturedStderr(), "");

    // A server without app_info is still named as one.
    Sonde::Server bare;
    ASSERT_TRUE(bare.listenHttp(QHostAddress::LocalHost, 0));
    Client toBare(bare.httpUrl().toString(), { }, std::nullopt, 0, true);
    testing::internal::CaptureStderr();
    toBare.request(QStringLiteral("tools/list"), QJsonObject());
    EXPECT_EQ(testing::internal::GetCapturedStderr(),
              QStringLiteral("sonde: nothing configured here, so the default %1: an "
                             "application without app_info\n")
                      .arg(bare.httpUrl().toString())
                      .toStdString());

    // A URL the caller named isn't explained (D3).
    Sonde::Server named;
    withAppInfo(named, { { QStringLiteral("executable"), QStringLiteral("/builds/named") } });
    ASSERT_TRUE(named.listenHttp(QHostAddress::LocalHost, 0));
    Client toNamed(named.httpUrl().toString(), { }, std::nullopt);
    testing::internal::CaptureStderr();
    toNamed.request(QStringLiteral("tools/list"), QJsonObject());
    EXPECT_EQ(testing::internal::GetCapturedStderr(), "");
}

TEST(LocalCalls, WaitsForAServerThatComesLater)
{
    Sonde::Server server;
    const QString name = SondeTest::uniqueName(QStringLiteral("cli-local-later"));
    // The client waits in an event loop, where the server starts listening.
    bool listening = false;
    QTimer::singleShot(300, &server,
                       [&server, &listening, name] { listening = listenWithATool(server, name); });
    Options options = localOptions(name);
    options.wait = 30;
    const std::string out = printed([&] { toolsCommand(options, QStringLiteral("tools"), { }); });
    EXPECT_TRUE(listening);
    EXPECT_NE(out.find("test_echo "), std::string::npos) << out;
}

#if !defined(Q_OS_WIN)
TEST(LocalCalls, ANameNoSocketCanHaveIsRefusedAtOnceSayingWhy)
{
    // Qt reports a path too long for a socket's address as one nothing listens on: this
    // says why, before any wait (with one, a wait's end says "(waited 30 s)").
    const QString name = QString(200, u'x');
    Options options = localOptions(name);
    options.wait = 30;
    const QString why = failure([&] { toolsCommand(options, QStringLiteral("tools"), { }); });
    EXPECT_TRUE(why.startsWith(
            QStringLiteral("cannot connect to the local socket '%1': its path, ").arg(name)))
            << why.toStdString();
    EXPECT_TRUE(why.contains(QStringLiteral("a local socket's path can have")))
            << why.toStdString();
}
#endif

TEST(LocalCalls, WaitGivesUpWithAClearError)
{
    const QString name = SondeTest::uniqueName(QStringLiteral("cli-local-nobody"));
    Options options = localOptions(name);
    EXPECT_EQ(failure([&] { toolsCommand(options, QStringLiteral("tools"), { }); }),
              QStringLiteral("nothing is listening at the local socket '%1'").arg(name));
    options.wait = 1;
    QElapsedTimer waited;
    waited.start();
    EXPECT_EQ(
            failure([&] { toolsCommand(options, QStringLiteral("tools"), { }); }),
            QStringLiteral("nothing is listening at the local socket '%1' (waited 1 s)").arg(name));
    EXPECT_GE(waited.elapsed(), 1000);
}

TEST(LocalCalls, OptionsAfterTheCommand)
{
    // Design 0067: an option after the JSON used to be dropped without a word.
    Options options;
    QStringList words{ QStringLiteral("window_screenshot"), QStringLiteral("{}"),
                       QStringLiteral("--image"), QStringLiteral("shot.png") };
    takeOptionsAnywhere(words, options);
    EXPECT_EQ(options.image, QStringLiteral("shot.png"));
    EXPECT_EQ(words, (QStringList{ QStringLiteral("window_screenshot"), QStringLiteral("{}") }));

    // A JSON argument after --docker CONTAINER is not its SOCKET.
    Options docker;
    words = { QStringLiteral("app_info"), QStringLiteral("--docker"), QStringLiteral("c"),
              QStringLiteral("{\"a\": 1}") };
    takeOptionsAnywhere(words, docker);
    EXPECT_EQ(docker.docker, QStringLiteral("c"));
    EXPECT_EQ(docker.dockerSocket, QString());
    EXPECT_EQ(words, (QStringList{ QStringLiteral("app_info"), QStringLiteral("{\"a\": 1}") }));

    // sonde run: before the script's name only; the words after it are the script's.
    Options run;
    QStringList args{ QStringLiteral("--bisect"), QStringLiteral("--image-dir"),
                      QStringLiteral("shots"),    QStringLiteral("repro.js"),
                      QStringLiteral("--image"),  QStringLiteral("mine") };
    takeOptionsBeforePositional(args, run);
    EXPECT_EQ(run.imageDir, QStringLiteral("shots"));
    EXPECT_EQ(run.image, QString());
    EXPECT_EQ(args,
              (QStringList{ QStringLiteral("--bisect"), QStringLiteral("repro.js"),
                            QStringLiteral("--image"), QStringLiteral("mine") }));
}

TEST(LocalCalls, EveryCommandThatTalksToAnApplicationTakesTheOptionsAfterIt)
{
    // Design 0167: `sonde marks --local NAME` was refused, though `sonde --local NAME marks`
    // and `sonde call --local NAME` worked. Each command is called with --local after its
    // name and nothing listening there: it must try that socket, not refuse the option.
    const QString nobody = SondeTest::uniqueName(QStringLiteral("nobody"));
    const QStringList local{ QStringLiteral("--local"), nobody };
    const Options none;
    const QHash<QString, std::function<void()>> calls{
        { QStringLiteral("tools"), [&] { toolsCommand(none, QStringLiteral("tools"), local); } },
        { QStringLiteral("describe"),
          [&] {
              toolsCommand(none, QStringLiteral("describe"),
                           QStringList{ QStringLiteral("app_info") } + local);
          } },
        { QStringLiteral("call"),
          [&] {
              toolsCommand(none, QStringLiteral("call"),
                           QStringList{ QStringLiteral("app_info") } + local);
          } },
        { QStringLiteral("resources"),
          [&] { resourcesCommand(none, QStringLiteral("resources"), local); } },
        { QStringLiteral("read"),
          [&] {
              resourcesCommand(none, QStringLiteral("read"),
                               QStringList{ QStringLiteral("sonde://x") } + local);
          } },
        { QStringLiteral("types"), [&] { typesCommand(none, local); } },
        { QStringLiteral("marks"),
          [&] {
              marksCommand(none,
                           QStringList{ QStringLiteral("--legs"), QStringLiteral("a,b") } + local);
          } },
    };
    // run reads them only before the script's name (0067; OptionsAfterTheCommand), and
    // session over a socket has nothing to forget, so neither connects.
    const QStringList checkedElsewhere{ QStringLiteral("run"), QStringLiteral("session") };
    for (const QString &command : endpointCommands()) {
        if (checkedElsewhere.contains(command))
            continue;
        ASSERT_TRUE(calls.contains(command)) << "no check for " << command.toStdString();
        try {
            calls.value(command)();
            ADD_FAILURE() << command.toStdString() << " reached a socket nothing listens at";
        } catch (const Exit &exit) {
            EXPECT_TRUE(exit.message.contains(QStringLiteral("nothing is listening at the local "
                                                             "socket '%1'")
                                                      .arg(nobody)))
                    << command.toStdString() << ": " << exit.message.toStdString() << " (status "
                    << exit.status << ")";
        }
    }
}

TEST(LocalCalls, MarksLeaveOutIdsThatRepeatAndLegsThatRunBackwards)
{
    // From Mote: marks that all had the id 0 gave a leg of -57 ms, a frame's end paired
    // with another's start, and nothing said why. Here "0" has its end, a start and an end
    // again, as when reading began mid-frame; "1" ends before it starts, as when the names
    // are given in the wrong order; "2" is a plain pass.
    Sonde::Server server;
    installIntrospectionTools(server);
    const QString name = SondeTest::uniqueName(QStringLiteral("cli-marks"));
    ASSERT_TRUE(server.listenLocal(name));
    const std::string start = name.toStdString() + ".start";
    const std::string end = name.toStdString() + ".end";
    Sonde::mark(end, "0");
    Sonde::mark(start, "0");
    Sonde::mark(end, "0");
    Sonde::mark(end, "1");
    Sonde::mark(start, "1");
    Sonde::mark(start, "2");
    Sonde::mark(end, "2");
    const QDeadlineTimer deadline(5000);
    while (!server.hasTool(QStringLiteral("mark_read")) && !deadline.hasExpired())
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    ASSERT_TRUE(server.hasTool(QStringLiteral("mark_read")));

    const QString legs = QString::fromStdString(start + "," + end);
    const std::string table =
            printed([&] { marksCommand(localOptions(name), { QStringLiteral("--legs"), legs }); });
    // One leg, of "2" alone: neither a negative time nor a pairing across ids.
    EXPECT_NE(table.find(" → " + end + "        1 "), std::string::npos) << table;
    EXPECT_NE(table.find("backwards: 1 ids reached " + end + " before " + start), std::string::npos)
            << table;
    EXPECT_NE(table.find("repeated: 1 ids had a mark of the same name more than once"),
              std::string::npos)
            << table;
    EXPECT_EQ(table.find(" -"), std::string::npos) << table;

    const QJsonObject json =
            QJsonDocument::fromJson(QByteArray::fromStdString(printed([&] {
                marksCommand(localOptions(name),
                             { QStringLiteral("--legs"), legs, QStringLiteral("--json") });
            }))).object();
    const QJsonObject leg = json.value(QStringLiteral("legs")).toArray().at(0).toObject();
    const std::string text = QJsonDocument(json).toJson(QJsonDocument::Compact).toStdString();
    EXPECT_EQ(leg.value(QStringLiteral("count")).toInt(), 1) << text;
    EXPECT_EQ(leg.value(QStringLiteral("backwards")).toInt(), 1) << text;
    EXPECT_GE(leg.value(QStringLiteral("p50Ns")).toInteger(), 0) << text;
    EXPECT_EQ(json.value(QStringLiteral("repeatedIds")).toInt(), 1) << text;
}

TEST(LocalCalls, MarksTakeAnApplicationsNameInTheProject)
{
    // Design 0188, from Mote: `sonde marks roguelike` was refused, though every other command
    // names one of the project's applications so, with --app.
    const QTemporaryDir tmp;
    const QString root = Sonde::Instance::canonicalPath(tmp.path());
    const QString one = SondeTest::uniqueName(QStringLiteral("cli-marks-one"));
    const QString two = SondeTest::uniqueName(QStringLiteral("cli-marks-two"));
    writeFile(root + QStringLiteral("/.sonde/config.json"),
              QStringLiteral(R"({"apps": {"one": {"run": ["a"], "local": "%1"},
                                         "two": {"run": ["b"], "local": "%2"}}})")
                      .arg(one, two)
                      .toUtf8());
    Sonde::Server first;
    Sonde::Server second;
    installIntrospectionTools(first);
    installIntrospectionTools(second);
    ASSERT_TRUE(first.listenLocal(one));
    ASSERT_TRUE(second.listenLocal(two));
    Sonde::mark(one.toStdString() + ".frame", "1");
    const QDeadlineTimer deadline(5000);
    while ((!first.hasTool(QStringLiteral("mark_read"))
            || !second.hasTool(QStringLiteral("mark_read")))
           && !deadline.hasExpired()) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }
    ASSERT_TRUE(second.hasTool(QStringLiteral("mark_read")));
    // Started, as `sonde start --app NAME` records it.
    for (const auto &[app, socket] : { std::pair{ "one", one }, std::pair{ "two", two } }) {
        writeFile(
                root + QStringLiteral("/.sonde/state/%1/endpoint.json").arg(QLatin1StringView(app)),
                QJsonDocument(QJsonObject{ { QStringLiteral("local"), socket } }).toJson());
    }
    const QString before = QDir::currentPath();
    QDir::setCurrent(root);

    // Each by its name, labelled so, or by the label given; --local before it is overruled,
    // as by local:NAME.
    Options elsewhere;
    elsewhere.local = SondeTest::uniqueName(QStringLiteral("nobody"));
    const std::string out = printed([&] {
        marksCommand(elsewhere,
                     { QStringLiteral("one"), QStringLiteral("b=two"), QStringLiteral("--json") });
    });
    QSet<QString> labels;
    const QJsonArray names = QJsonDocument::fromJson(QByteArray::fromStdString(out))
                                     .object()
                                     .value(QStringLiteral("names"))
                                     .toArray();
    for (const auto &n : names)
        labels.insert(n.toObject().value(QStringLiteral("app")).toString());
    EXPECT_EQ(labels, QSet<QString>({ QStringLiteral("one"), QStringLiteral("b") })) << out;

    // A name that isn't one is refused, naming those that are.
    testing::internal::CaptureStderr();
    int status = 0;
    try {
        marksCommand({ }, { QStringLiteral("three") });
    } catch (const Exit &exit) {
        status = exit.status;
    }
    const std::string refused = testing::internal::GetCapturedStderr();
    EXPECT_EQ(status, 2) << refused;
    EXPECT_NE(refused.find("names one, two), local:NAME"), std::string::npos) << refused;
    EXPECT_NE(refused.find("not 'three'"), std::string::npos) << refused;
    QDir::setCurrent(before);
}

TEST(LocalCalls, ImagesTakeTheNextNumberInTheirDirectory)
{
    const QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    QFile old(dir.filePath(QStringLiteral("sonde-3.jpg")));
    ASSERT_TRUE(old.open(QIODevice::WriteOnly));
    old.close();
    const QJsonObject result{
        { QStringLiteral("content"),
          QJsonArray{ QJsonObject{ { QStringLiteral("type"), QStringLiteral("image") },
                                   { QStringLiteral("mimeType"), QStringLiteral("image/png") },
                                   { QStringLiteral("data"), QStringLiteral("AAAA") } } } }
    };
    const ToolOutput output = saveToolOutput(result, QString(), dir.path());
    ASSERT_EQ(output.images.size(), 1);
    // One more than the highest, of either kind; absolute, as it isn't below the working
    // directory.
    const QString expected =
            QFileInfo(dir.filePath(QStringLiteral("sonde-4.png"))).absoluteFilePath();
    EXPECT_EQ(output.images.first(), expected);
    EXPECT_TRUE(QFileInfo::exists(expected));
}

TEST(LocalCalls, AResultWithoutImagesNeedsNoImageDirectory)
{
    // A project may be read-only: text alone is printed without making the directory.
    const QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    Options options;
    options.imageDir = dir.filePath(QStringLiteral("not/made"));
    const QJsonObject result{
        { QStringLiteral("content"),
          QJsonArray{ QJsonObject{ { QStringLiteral("type"), QStringLiteral("text") },
                                   { QStringLiteral("text"), QStringLiteral("hello") } } } }
    };
    const ToolOutput output = saveToolOutput(result, options);
    EXPECT_EQ(output.text, QStringLiteral("hello"));
    EXPECT_TRUE(output.images.isEmpty());
    EXPECT_FALSE(QFileInfo::exists(options.imageDir));
}

// --- sonde resources and sonde read (design 0112) ----------------------------------------

namespace {

/// @brief Makes @p server listen on local socket @p name, with a text resource, a binary
///        one and a template.
bool listenWithResources(Sonde::Server &server, const QString &name)
{
    Sonde::ResourceDefinition text;
    text.uri = QStringLiteral("test://notes");
    text.title = QStringLiteral("Notes");
    text.mimeType = QStringLiteral("text/plain");
    server.addResource(text, [](const QString &) {
        return Sonde::ResourceContents::fromText(QStringLiteral("first line\nsecond line\n"));
    });
    Sonde::ResourceDefinition binary;
    binary.uri = QStringLiteral("test://logo");
    binary.name = QStringLiteral("logo");
    binary.mimeType = QStringLiteral("image/png");
    server.addResource(binary, [](const QString &) {
        return Sonde::ResourceContents::fromBlob(QByteArray("\x89PNG", 4),
                                                 QStringLiteral("image/png"));
    });
    Sonde::ResourceTemplateDefinition orders;
    orders.uriTemplate = QStringLiteral("test://orders/{id}");
    orders.title = QStringLiteral("Order");
    orders.mimeType = QStringLiteral("application/json");
    server.addResourceTemplate(
            orders,
            [](const QString &,
               const QHash<QString, QString> &values) -> Sonde::Expected<Sonde::ResourceContents> {
                if (values.value(QStringLiteral("id")) == QLatin1StringView("0"))
                    return Sonde::failure(QStringLiteral("no order 0"));
                return Sonde::ResourceContents::fromText(
                        QStringLiteral("order %1").arg(values.value(QStringLiteral("id"))),
                        QStringLiteral("application/json"));
            });
    return server.listenLocal(name);
}

} // namespace

TEST(Resources, ListsResourcesThenTemplates)
{
    Sonde::Server server;
    const QString name = SondeTest::uniqueName(QStringLiteral("cli-resources"));
    ASSERT_TRUE(listenWithResources(server, name));
    const QString out = QString::fromStdString(printed(
            [&] { resourcesCommand(localOptions(name), QStringLiteral("resources"), { }); }));
    const QStringList lines = out.split(u'\n');
    // Each URI with its title or name and its type, in columns as wide as the longest URI.
    EXPECT_TRUE(lines.contains(
            QStringLiteral("test://notes       Notes                         text/plain")))
            << out.toStdString();
    EXPECT_TRUE(lines.contains(
            QStringLiteral("test://logo        logo                          image/png")))
            << out.toStdString();
    const auto templates = lines.indexOf(QStringLiteral("Templates:"));
    ASSERT_GT(templates, 0) << out.toStdString();
    EXPECT_EQ(lines.value(templates + 1),
              QStringLiteral("test://orders/{id} Order                         application/json"));

    // --json: both lists, as the server gives them; the options may follow the command.
    const QString json = QString::fromStdString(printed([&] {
        resourcesCommand(Options(), QStringLiteral("resources"),
                         { QStringLiteral("--json"), QStringLiteral("--local"), name });
    }));
    const QJsonObject both = QJsonDocument::fromJson(json.toUtf8()).object();
    EXPECT_EQ(both.value(QStringLiteral("resources")).toArray().size(), 2) << json.toStdString();
    EXPECT_EQ(both.value(QStringLiteral("resourceTemplates"))
                      .toArray()
                      .first()
                      .toObject()
                      .value(QStringLiteral("uriTemplate"))
                      .toString(),
              QStringLiteral("test://orders/{id}"));
}

TEST(Resources, ReadPrintsTextAndSavesBinaryContents)
{
    Sonde::Server server;
    const QString name = SondeTest::uniqueName(QStringLiteral("cli-read"));
    ASSERT_TRUE(listenWithResources(server, name));
    const auto read = [&](const QStringList &words) {
        return printed(
                [&] { resourcesCommand(localOptions(name), QStringLiteral("read"), words); });
    };
    // Text as it is, without a blank line after it.
    EXPECT_EQ(read({ QStringLiteral("test://notes") }), "first line\nsecond line\n");
    // A template's URI, read by its reader; a reason it gives is the error.
    EXPECT_EQ(read({ QStringLiteral("test://orders/7") }), "order 7\n");
    EXPECT_EQ(failure([&] {
                  resourcesCommand(localOptions(name), QStringLiteral("read"),
                                   { QStringLiteral("test://orders/0") });
              }),
              QStringLiteral("Resource not found: no order 0"));

    // Binary contents go to a file, named as images are, with their type's extension.
    const QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::string saved =
            read({ QStringLiteral("test://logo"), QStringLiteral("--image-dir"), dir.path() });
    const QString file = QFileInfo(dir.filePath(QStringLiteral("sonde-1.png"))).absoluteFilePath();
    EXPECT_EQ(saved.rfind("[image/png saved to " + file.toStdString() + " at ", 0), 0) << saved;
    QFile png(file);
    ASSERT_TRUE(png.open(QIODevice::ReadOnly));
    EXPECT_EQ(png.readAll(), QByteArray("\x89PNG", 4));

    // --json: the result as the server sent it, the blob as base64.
    const QJsonObject result =
            QJsonDocument::fromJson(QByteArray::fromStdString(read({ QStringLiteral("test://logo"),
                                                                     QStringLiteral("--json") })))
                    .object();
    EXPECT_EQ(result.value(QStringLiteral("contents"))
                      .toArray()
                      .first()
                      .toObject()
                      .value(QStringLiteral("blob"))
                      .toString(),
              QStringLiteral("iVBORw=="));
}

TEST(Resources, SeveralItemsAreEachIntroduced)
{
    const QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QJsonObject result{
        { QStringLiteral("contents"),
          QJsonArray{ QJsonObject{ { QStringLiteral("uri"), QStringLiteral("a://1") },
                                   { QStringLiteral("mimeType"), QStringLiteral("text/plain") },
                                   { QStringLiteral("text"), QStringLiteral("one") } },
                      QJsonObject{ { QStringLiteral("uri"), QStringLiteral("a://2") },
                                   { QStringLiteral("mimeType"),
                                     QStringLiteral("application/x-sonde-unknown") },
                                   { QStringLiteral("blob"), QStringLiteral("AAAA") } } } }
    };
    const ResourceOutput output =
            saveResourceContents(result, QString(), [&] { return dir.path(); });
    ASSERT_EQ(output.lines.size(), 4);
    EXPECT_EQ(output.lines.at(0), QStringLiteral("[a://1, text/plain]"));
    EXPECT_EQ(output.lines.at(1), QStringLiteral("one"));
    EXPECT_EQ(output.lines.at(2), QStringLiteral("[a://2, application/x-sonde-unknown]"));
    // A type with no known extension is saved as .bin.
    ASSERT_EQ(output.files.size(), 1);
    EXPECT_TRUE(output.files.first().endsWith(QLatin1StringView("sonde-1.bin")))
            << output.files.first().toStdString();
    EXPECT_EQ(extensionFor(QStringLiteral("image/jpeg")), QStringLiteral("jpg"));
    EXPECT_EQ(extensionFor(QString()), QStringLiteral("bin"));
}

TEST(Resources, BashCompletesAUriAcrossItsColon)
{
#ifdef Q_OS_WIN
    GTEST_SKIP() << "no bash to run the script";
#else
    const QString bash = QStandardPaths::findExecutable(QStringLiteral("bash"));
    if (bash.isEmpty())
        GTEST_SKIP() << "no bash on PATH";
    const QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    QFile fake(tmp.filePath(QStringLiteral("sonde")));
    ASSERT_TRUE(fake.open(QIODevice::WriteOnly));
    fake.write("#!/bin/sh\nprintf '%s\\n' events://signals events://log app://orders\n");
    fake.close();
    fake.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    QFile script(tmp.filePath(QStringLiteral("completion.bash")));
    ASSERT_TRUE(script.open(QIODevice::WriteOnly));
    script.write(Sonde::Cli::completionScript(QStringLiteral("bash")).value_or(QString()).toUtf8());
    script.close();

    // Completes the line `sonde read <typed>` as bash splits it, at the colons too, and
    // prints what is offered for the word after the last one.
    const auto offered = [&](const QString &typed) {
        QProcess shell;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("PATH"), tmp.path() + u':' + env.value(QStringLiteral("PATH")));
        env.insert(QStringLiteral("TYPED"), typed);
        shell.setProcessEnvironment(env);
        shell.start(bash,
                    { QStringLiteral("--norc"), QStringLiteral("-c"),
                      QStringLiteral("source \"$1\"; COMP_LINE=\"sonde read $TYPED\"; "
                                     "COMP_POINT=${#COMP_LINE}; COMP_WORDS=(sonde read); "
                                     "rest=$TYPED; while [[ $rest == *:* ]]; do "
                                     "COMP_WORDS+=(\"${rest%%:*}\" :); rest=${rest#*:}; done; "
                                     "COMP_WORDS+=(\"$rest\"); COMP_CWORD=$(( ${#COMP_WORDS[@]} - "
                                     "1 )); _sonde; printf '%s\\n' \"${COMPREPLY[@]}\""),
                      QStringLiteral("bash"), script.fileName() });
        EXPECT_TRUE(shell.waitForFinished(10000));
        return QString::fromUtf8(shell.readAllStandardOutput()).split(u'\n', Qt::SkipEmptyParts);
    };
    EXPECT_EQ(offered(QStringLiteral("ev")),
              (QStringList{ QStringLiteral("events://signals"), QStringLiteral("events://log") }));
    // After the colon, bash replaces only what follows it.
    EXPECT_EQ(offered(QStringLiteral("events:")),
              (QStringList{ QStringLiteral("//signals"), QStringLiteral("//log") }));
    EXPECT_EQ(offered(QStringLiteral("events://s")), QStringList{ QStringLiteral("//signals") });
    EXPECT_EQ(offered(QString()).size(), 3);
#endif
}

TEST(LocalCalls, OptionsBeforeTheCommand)
{
    auto [docker, rest] = takenFrom({ QStringLiteral("--docker"), QStringLiteral("label=a=b"),
                                      QStringLiteral("app-mcp"), QStringLiteral("tools") });
    EXPECT_EQ(docker.docker, QStringLiteral("label=a=b"));
    EXPECT_EQ(docker.dockerSocket, QStringLiteral("app-mcp"));
    EXPECT_EQ(rest, QStringList{ QStringLiteral("tools") });
    // Without the SOCKET: the next word is the command, or a tool's name.
    std::tie(docker, rest) = takenFrom(
            { QStringLiteral("--docker"), QStringLiteral("c"), QStringLiteral("describe") });
    EXPECT_EQ(docker.dockerSocket, QString());
    EXPECT_EQ(rest, QStringList{ QStringLiteral("describe") });
    std::tie(docker, rest) = takenFrom({ QStringLiteral("--docker"), QStringLiteral("c"),
                                         QStringLiteral("app_info"), QStringLiteral("{}") });
    EXPECT_EQ(docker.dockerSocket, QString());
    EXPECT_EQ(rest, (QStringList{ QStringLiteral("app_info"), QStringLiteral("{}") }));
    // A socket with an underscore, as a tool's name has: only when a tool's name follows.
    std::tie(docker, rest) = takenFrom({ QStringLiteral("--docker"), QStringLiteral("c"),
                                         QStringLiteral("my_app"), QStringLiteral("app_info") });
    EXPECT_EQ(docker.dockerSocket, QStringLiteral("my_app"));
    EXPECT_EQ(rest, QStringList{ QStringLiteral("app_info") });
    std::tie(docker, rest) =
            takenFrom({ QStringLiteral("--docker"), QStringLiteral("c"), QStringLiteral("app"),
                        QStringLiteral("--user"), QStringLiteral("u"), QStringLiteral("--wait"),
                        QStringLiteral("5"), QStringLiteral("tools") });
    EXPECT_EQ(docker.dockerSocket, QStringLiteral("app"));
    EXPECT_EQ(docker.user, QStringLiteral("u"));
    EXPECT_EQ(docker.wait, 5);
    EXPECT_EQ(rest, QStringList{ QStringLiteral("tools") });
    EXPECT_EQ(failure([] { takenFrom({ QStringLiteral("--wait"), QStringLiteral("soon") }); }),
              QStringLiteral("--wait needs a number of seconds (0 to 3600)"));
    EXPECT_EQ(failure([] {
                  Options both = localOptions(QStringLiteral("a"));
                  both.url = QStringLiteral("http://127.0.0.1:1/mcp");
                  static_cast<void>(clientFrom(both));
              }),
              QStringLiteral("give only one of --url, --local and --docker"));
    // The token is never sent in plain text to a URL that asked for TLS.
    EXPECT_EQ(failure([] {
                  Options secure;
                  secure.url = QStringLiteral("https://127.0.0.1:1/mcp");
                  secure.token = QStringLiteral("t");
                  static_cast<void>(clientFrom(secure).request(QStringLiteral("tools/list"), { }));
              }),
              QStringLiteral("https://127.0.0.1:1/mcp: only http:// URLs are supported"));
}

// --- A project with only a socket (design 0109) --------------------------------------------

namespace {

/// @brief Runs @p f in project directory @p dir, with neither SONDE_URL nor SONDE_LOCAL set,
///        as `sonde` runs with no option naming a server.
template <typename F>
void inProject(const QString &dir, F f)
{
    const EnvironmentVariable url("SONDE_URL", QByteArray());
    const EnvironmentVariable local("SONDE_LOCAL", QByteArray());
    const QString before = QDir::currentPath();
    QDir::setCurrent(dir);
    try {
        f();
    } catch (...) {
        QDir::setCurrent(before);
        throw;
    }
    QDir::setCurrent(before);
}

/// @brief Writes a project in @p tmp whose endpoint.json holds @p record. @return Its root.
QString projectWith(const QTemporaryDir &tmp, const QByteArray &record)
{
    const QString project = tmp.filePath(QStringLiteral("app"));
    writeFile(project + QStringLiteral("/.sonde/config.json"), R"({"run": ["app"]})");
    writeFile(project + QStringLiteral("/.sonde/state/endpoint.json"), record);
    return project;
}

/// @brief The endpoint.json of a copy listening on local socket @p name only, built as
///        @p executable.
QByteArray socketRecord(const QString &name, const QString &executable)
{
    return QJsonDocument(QJsonObject{ { QStringLiteral("executable"), executable },
                                      { QStringLiteral("local"), name } })
            .toJson();
}

/// @brief Gives @p server an app_info whose executable is @p executable, as the GUI
///        library's is.
void giveAppInfo(Sonde::Server &server, const QString &executable)
{
    Sonde::ToolDefinition info;
    info.name = QStringLiteral("app_info");
    info.description = QStringLiteral("Says which build this is.");
    server.addTool(info, [executable](const QJsonObject &) {
        return Sonde::ToolResult::structured(
                QJsonObject{ { QStringLiteral("executable"), executable } });
    });
}

} // namespace

TEST(ProjectSocket, AProjectWithOnlyASocketIsReachedThroughIt)
{
    Sonde::Server server;
    const QString name = SondeTest::uniqueName(QStringLiteral("cli-project-socket"));
    ASSERT_TRUE(listenWithATool(server, name));
    giveAppInfo(server, QStringLiteral("/builds/app"));
    const QTemporaryDir tmp;
    const QString project = projectWith(tmp, socketRecord(name, QStringLiteral("/builds/app")));
    std::string out;
    inProject(project, [&] {
        out = printed([&] {
            toolsCommand(Options{ }, QStringLiteral("call"),
                         { QStringLiteral("test_echo"), QStringLiteral(R"({"word": "here"})"),
                           QStringLiteral("--json") });
        });
    });
    EXPECT_EQ(out, "{\"word\":\"here\"}\n");
}

TEST(ProjectSocket, AProjectWithBothKeepsItsUrl)
{
    const QTemporaryDir tmp;
    const QString project = projectWith(
            tmp, R"({"local": "app-mcp", "url": "http://127.0.0.1:9318/mcp", "executable": null})");
    EXPECT_EQ(urlChosenIn(project), QStringLiteral("http://127.0.0.1:9318/mcp"));
}

TEST(ProjectSocket, AnotherBuildsCopyOnTheSocketIsRefused)
{
    // A fixed name another checkout's copy holds (designs 0105, 0109).
    Sonde::Server server;
    const QString name = SondeTest::uniqueName(QStringLiteral("cli-project-other"));
    ASSERT_TRUE(listenWithATool(server, name));
    giveAppInfo(server, QStringLiteral("/other/checkout/app"));
    const QTemporaryDir tmp;
    const QString project = projectWith(tmp, socketRecord(name, QStringLiteral("/builds/app")));
    QString failed;
    inProject(project, [&] {
        failed = failure([] { toolsCommand(Options{ }, QStringLiteral("tools"), { }); });
    });
    const QString shown = QDir::toNativeSeparators(QStringLiteral(".sonde/state/endpoint.json"));
    EXPECT_EQ(failed,
              QStringLiteral("the local socket '%1' (this project's, from %2) is "
                             "/other/checkout/app, not this checkout's /builds/app. Run `sonde "
                             "endpoint` to find this checkout's copy.")
                      .arg(name, shown));
}

TEST(ProjectSocket, NothingAtTheProjectsSocketSaysWhereItsNameCameFrom)
{
    const QTemporaryDir tmp;
    const QString name = SondeTest::uniqueName(QStringLiteral("cli-project-none"));
    const QString project = projectWith(tmp, socketRecord(name, QStringLiteral("/builds/app")));
    QString failed;
    inProject(project, [&] {
        failed = failure([] { toolsCommand(Options{ }, QStringLiteral("tools"), { }); });
    });
    const QString shown = QDir::toNativeSeparators(QStringLiteral(".sonde/state/endpoint.json"));
    EXPECT_EQ(failed,
              QStringLiteral("nothing is listening at the local socket '%1' (this project's, "
                             "from %2); `sonde status` says whether it is running")
                      .arg(name, shown));
}

TEST(ProjectSocket, SondeLocalThatWinsOverTheProjectSaysSo)
{
    // SONDE_LOCAL comes before the project's endpoint: when nothing listens at it, the
    // failure says where the name came from, and that the project's own application lost.
    const QTemporaryDir tmp;
    const QString ours = SondeTest::uniqueName(QStringLiteral("cli-project-ours"));
    const QString project = projectWith(tmp, socketRecord(ours, QStringLiteral("/builds/app")));
    const QString theirs = SondeTest::uniqueName(QStringLiteral("cli-project-theirs"));
    QString failed;
    inProject(project, [&] {
        const EnvironmentVariable variable("SONDE_LOCAL", theirs.toUtf8());
        failed = failure([] { toolsCommand(Options{ }, QStringLiteral("tools"), { }); });
    });
    EXPECT_EQ(failed,
              QStringLiteral("nothing is listening at the local socket '%1' (from SONDE_LOCAL); "
                             "SONDE_LOCAL comes before this checkout's endpoint: unset it to "
                             "call the application `sonde start` started here")
                      .arg(theirs));
}

TEST(LocalCalls, SondeLocalOutsideAProjectNamesOnlyTheVariable)
{
    const QTemporaryDir tmp;
    const QString name = SondeTest::uniqueName(QStringLiteral("cli-local-none"));
    QString failed;
    inProject(tmp.path(), [&] {
        const EnvironmentVariable variable("SONDE_LOCAL", name.toUtf8());
        failed = failure([] { toolsCommand(Options{ }, QStringLiteral("tools"), { }); });
    });
    EXPECT_EQ(failed,
              QStringLiteral("nothing is listening at the local socket '%1' (from SONDE_LOCAL)")
                      .arg(name));
}

#if !defined(Q_OS_WIN)
// Design 0153: a call that the application's crash cuts off says so. The server here is this
// process, which leaves a crash's record and closes the connection.
TEST(StreamClient, ACallThatACrashCutsOffSaysSo)
{
    const QString name = SondeTest::uniqueName(QStringLiteral("cut"));
    QLocalServer listener;
    ASSERT_TRUE(listener.listen(name));
    const QString path = listener.fullServerName();
    Sonde::LocalName::writeMarker(path, QCoreApplication::applicationPid());
    QObject::connect(&listener, &QLocalServer::newConnection, &listener, [&listener, &path] {
        QLocalSocket *const peer = listener.nextPendingConnection();
        QObject::connect(peer, &QLocalSocket::readyRead, peer, [peer, &path] {
            while (peer->canReadLine()) {
                const QJsonObject message = QJsonDocument::fromJson(peer->readLine()).object();
                if (message.value(QStringLiteral("method")) == QLatin1String("tools/call")) {
                    QFile record(Sonde::CrashReport::path(path));
                    ASSERT_TRUE(record.open(QIODevice::WriteOnly));
                    record.write(QByteArray(Sonde::CrashReport::kHeader) + "\npid "
                                 + QByteArray::number(QCoreApplication::applicationPid())
                                 + "\nsignal 11\ntime 1\n");
                    record.close();
                    peer->disconnectFromServer();
                    return;
                }
                const QJsonObject reply{ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                                         { QStringLiteral("id"),
                                           message.value(QStringLiteral("id")) },
                                         { QStringLiteral("result"), QJsonObject() } };
                if (message.contains(QStringLiteral("id")))
                    peer->write(QJsonDocument(reply).toJson(QJsonDocument::Compact) + '\n');
            }
        });
    });
    StreamTarget target;
    target.local = name;
    const QString said = failure([&target] {
        Stream(target).request(QStringLiteral("tools/call"),
                               { { QStringLiteral("name"), QStringLiteral("crash") } }, 5000);
    });
    EXPECT_TRUE(said.contains(QStringLiteral("closed the connection before answering")))
            << said.toStdString();
    EXPECT_TRUE(said.contains(QStringLiteral("crashed during this call: SIGSEGV")))
            << said.toStdString();
    QFile::remove(Sonde::CrashReport::path(path));
    QFile::remove(Sonde::LocalName::markerPath(path));
}
#endif
