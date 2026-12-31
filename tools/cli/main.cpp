/// @file main.cpp
/// @brief `sonde`: drive a Qt application with Sonde in it, for an AI agent (designs 0028
///        and 0030). The options before the command, and which command runs.

#include "arguments.h"
#include "bridgecommand.h"
#include "client.h"
#include "common.h"
#include "endpoints.h"
#include "commands.h"
#include "completion.h"
#include "manpage.h"
#include "migrate.h"
#include "project.h"
#include "run.h"
#include "marks.h"
#include "symbolize.h"
#include "trustcommand.h"
#include "record.h"
#include "relay.h"
#include "resources.h"
#include "replaceprocess.h"
#include "types.h"

#ifdef SONDE_SCRIPTING
#  include "script.h"
#endif

#include <QtCore/QCoreApplication>
#include <QtCore/QProcess>
#include <QtCore/QStandardPaths>

#include <cstdio>
#include <cstring>

using namespace Sonde::Cli;

namespace {

/// @brief Runs `sonde-<command>` from PATH with @p rest, as git does, and returns its exit
///        status. Fails if there is none.
int runExternal(const QString &command, const QStringList &rest)
{
    const QString program = QStandardPaths::findExecutable(QStringLiteral("sonde-") + command);
    if (program.isEmpty())
        fail(QStringLiteral("no command '%1' (see sonde --help)").arg(command));
    QProcess process;
    process.setProcessChannelMode(QProcess::ForwardedChannels);
    process.setInputChannelMode(QProcess::ForwardedInputChannel);
    process.start(program, rest);
    if (!process.waitForStarted(-1))
        fail(QStringLiteral("cannot start %1: %2").arg(program, process.errorString()), 1);
    process.waitForFinished(-1);
    return process.exitStatus() == QProcess::NormalExit ? process.exitCode() : 1;
}

/// @brief Takes `--app NAME` out of @p rest, anywhere in it before a `--`, into @p options:
///        what follows `--` is the application's (design 0175).
void takeAppOption(QStringList &rest, Options &options)
{
    for (qsizetype i = 0; i < rest.size(); ++i) {
        if (rest.at(i) == QLatin1StringView("--"))
            return;
        if (rest.at(i) != QLatin1StringView("--app"))
            continue;
        if (i + 1 >= rest.size())
            fail(QStringLiteral("--app needs a value"));
        options.app = rest.at(i + 1);
        rest.remove(i, 2);
        --i;
    }
}

/// @brief Whether @p command runs or watches the application, or says its endpoints.
bool isApplicationCommand(const QString &command)
{
    static const QStringList commands{ QStringLiteral("start"), QStringLiteral("restart"),
                                       QStringLiteral("stop"),  QStringLiteral("status"),
                                       QStringLiteral("log"),   QStringLiteral("endpoint") };
    return commands.contains(command);
}

/// @brief `sonde start`, `restart`, `stop`, `status`, `log` or `endpoint`, with the
///        arguments after it in @p rest, on the project of @p options.
void applicationCommand(const Options &options, const QString &command, const QStringList &rest)
{
    const bool starts =
            command == QLatin1StringView("start") || command == QLatin1StringView("restart");
    const ArgumentSpec &spec = Sonde::Cli::command(command)->spec;
    // The application's own arguments come after "--", and only there (design 0175): a word
    // before it, such as a mistyped option's value, is sonde's, and refused.
    const qsizetype dashes = starts ? rest.indexOf(QStringLiteral("--")) : -1;
    const Arguments arguments = parseArguments(spec, dashes < 0 ? rest : rest.first(dashes));
    if (starts && !arguments.positionals.isEmpty()) {
        usageError(spec,
                   QStringLiteral("unrecognized arguments: %1 (the application's arguments go "
                                  "after --)")
                           .arg(arguments.positionals.join(u' ')));
    }
    const QStringList extra = dashes < 0 ? QStringList() : rest.mid(dashes + 1);
    if (command == QLatin1StringView("status") && options.app.isEmpty()) {
        // Every application, the default first (design 0159).
        const Project here = findProject(options.config);
        const QStringList names = appNames(here);
        if (names.size() > 1) {
            for (const QString &name : names) {
                Project project = here;
                project.app = name;
                status(loadConfig(project), project, name);
            }
            return;
        }
    }
    const Project project = findProject(options.config, options.app);
    const QJsonObject config = loadConfig(project);
    if (starts) {
        start(config, project, !arguments.flags.contains(QStringLiteral("--no-build")), extra);
    } else if (command == QLatin1StringView("stop")) {
        stop(project);
    } else if (command == QLatin1StringView("status")) {
        status(config, project);
    } else if (command == QLatin1StringView("endpoint")) {
        showEndpoint(config, project);
    } else {
        const QString lines = arguments.values.value(QStringLiteral("-n"), QStringLiteral("50"));
        showLog(project, lines.trimmed().toInt());
    }
}

/// @brief `sonde view` (design 0071): becomes sonde-viewer, beside sonde or on PATH, with
///        the same arguments, the options before "view" included; @p after of them follow it.
[[noreturn]] void viewCommand(qsizetype after)
{
    QStringList args = QCoreApplication::arguments().mid(1);
    args.removeAt(args.size() - after - 1); // "view"
    const QString beside = QCoreApplication::applicationDirPath() + QStringLiteral("/sonde-viewer");
    QString program = QStandardPaths::findExecutable(QStringLiteral("sonde-viewer"),
                                                     { QCoreApplication::applicationDirPath() });
    if (program.isEmpty())
        program = QStandardPaths::findExecutable(QStringLiteral("sonde-viewer"));
    if (program.isEmpty()) {
        fail(QStringLiteral("`sonde view` needs sonde-viewer, beside %1 or on PATH: build Sonde "
                            "with Sonde::Quick and SONDE_BUILD_VIEWER")
                     .arg(beside));
    }
    replaceProcess(program, args);
}

/// @brief The hidden commands, which people don't type: `__man`, `__complete` and
///        `__relay`. Fails for any other name starting with two underscores.
void hiddenCommand(const Options &options, const QString &command, const QStringList &rest)
{
    if (command == QLatin1StringView("__man")) {
        // The build writes the man pages with it (design 0036).
        const auto page = manPage(rest.value(0));
        if (!page)
            fail(QStringLiteral("usage: sonde __man sonde|sonde-bridge|sonde-viewer"));
        write(*page);
    } else if (command == QLatin1StringView("__complete")) {
        // What the completion scripts ask for, quickly and quietly (design 0036).
        completeCommand(options, rest);
    } else if (command == QLatin1StringView("__relay")) {
        // What `sonde start` runs beside the application, to write its log (design 0128).
        if (rest.size() != 1)
            fail(QStringLiteral("usage: sonde __relay FILE"));
        relayCommand(rest.first());
    } else {
        fail(QStringLiteral("no command '%1' (see sonde --help)").arg(command));
    }
}

/// @brief Runs the command in @p args (the arguments after the program's name).
int run(QStringList args)
{
    Options options = takeOptions(args);
    if (args.isEmpty() || args.first() == QLatin1StringView("-h")
        || args.first() == QLatin1StringView("--help")
        || args.first() == QLatin1StringView("help")) {
        print(usageText());
        return 0;
    }
    if (args.first() == QLatin1StringView("--version")) {
        print(QStringLiteral("sonde %1 (Sonde for Qt)").arg(QStringLiteral(SONDE_VERSION_STRING)));
        return 0;
    }
    const QString command = args.first();
    QStringList rest = args.mid(1);
    // The commands that act on one application take --app after them too, as `sonde
    // bridge --app NAME` reads in .mcp.json (design 0159); the tool commands take every
    // option anywhere already.
    if (isApplicationCommand(command) || command == QLatin1StringView("bridge")
        || command == QLatin1StringView("record")) {
        takeAppOption(rest, options);
    }
    static const QStringList toolCommands{ QStringLiteral("tools"), QStringLiteral("describe"),
                                           QStringLiteral("call"), QStringLiteral("session"),
                                           QStringLiteral("settle") };
    // Without --app, the commands that use a running copy take the running application,
    // not the default (design 0170); those that start one, and the bridge, keep the default.
    static const QStringList usesRunning{ QStringLiteral("log"),       QStringLiteral("stop"),
                                          QStringLiteral("tools"),     QStringLiteral("describe"),
                                          QStringLiteral("call"),      QStringLiteral("session"),
                                          QStringLiteral("resources"), QStringLiteral("read"),
                                          QStringLiteral("types"),     QStringLiteral("marks"),
                                          QStringLiteral("symbolize"), QStringLiteral("settle") };
    if (usesRunning.contains(command)
        || (command.contains(u'_') && !command.startsWith(QLatin1StringView("__")))) {
        const bool newestLog = command == QLatin1StringView("log");
        setAppChooser(
                [newestLog](const Project &project) { return runningApp(project, newestLog); });
    }
    if (command.startsWith(QLatin1StringView("__"))) {
        hiddenCommand(options, command, rest);
    } else if (toolCommands.contains(command)) {
        toolsCommand(options, command, rest);
#ifdef SONDE_SCRIPTING
    } else if (command == QLatin1StringView("run")) {
        runScriptCommand(options, rest);
#else
    } else if (command == QLatin1StringView("run")) {
        fail(QString::fromLatin1(kNoScripting));
#endif
    } else if (command == QLatin1StringView("resources") || command == QLatin1StringView("read")) {
        resourcesCommand(options, command, rest);
    } else if (command == QLatin1StringView("record")) {
        recordCommand(options, rest);
    } else if (command == QLatin1StringView("types")) {
        typesCommand(options, rest);
    } else if (command == QLatin1StringView("completion")) {
        completionCommand(rest);
    } else if (command.contains(u'_')) {
        // sonde TOOL: tool names have an underscore
        toolsCommand(options, QStringLiteral("call"), args, true);
    } else if (command == QLatin1StringView("marks")) {
        marksCommand(options, rest);
    } else if (command == QLatin1StringView("symbolize")) {
        symbolizeCommand(options, rest);
    } else if (command == QLatin1StringView("trust")) {
        trustCommand(parseTrustArguments(rest));
    } else if (command == QLatin1StringView("migrate")) {
        migrate(options.config);
    } else if (isApplicationCommand(command)) {
        applicationCommand(options, command, rest);
    } else if (command == QLatin1StringView("bridge")) {
        bridgeCommand(options, rest);
    } else if (command == QLatin1StringView("view")) {
        viewCommand(rest.size());
    } else {
        return runExternal(command, rest);
    }
    return 0;
}

/// @brief The message handler in place before ours.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): set once, in main()
QtMessageHandler g_previousHandler = nullptr;

/// @brief Passes Qt's messages on, except its own about how logging is set up: with
///        QT_LOGGING_DEBUG in the environment (meant for the application, which sonde starts
///        with the same environment), they would mix with sonde's output.
void filterQtMessages(QtMsgType type, const QMessageLogContext &context, const QString &message)
{
    if (context.category && std::strcmp(context.category, "qt.core.logging") == 0)
        return;
    if (g_previousHandler) {
        g_previousHandler(type, context, message);
    } else {
        static_cast<void>(std::fprintf(stderr, "%s\n",
                                       qPrintable(qFormatLogMessage(type, context, message))));
    }
}

} // namespace

/// @brief The entry point: runs the command, and turns an Exit into its message and status.
int main(int argc, char **argv)
{
    g_previousHandler = qInstallMessageHandler(filterQtMessages);
    const QCoreApplication app(argc, argv);
    try {
        return run(QCoreApplication::arguments().mid(1));
    } catch (const Exit &exit) {
        if (!exit.message.isEmpty())
            printError(QStringLiteral("sonde: ") + exit.message);
        static_cast<void>(std::fflush(stdout));
        return exit.status;
    }
}
