/// @file commands.cpp
/// @brief The catalogue of `sonde`'s commands (design 0036), and `--help` made from it.

#include "commands.h"

namespace Sonde::Cli {

namespace {

/// @brief Where --help puts the summaries of the commands.
constexpr qsizetype kSummaryColumn = 38;
/// @brief The width --help wraps the summaries to.
constexpr qsizetype kWidth = 94;
/// @brief Where --help puts what each option before the command does.
constexpr qsizetype kOptionColumn = 20;

/// @brief A spec with nothing but its name: a command with no options.
ArgumentSpec bare(const QString &command)
{
    return { QStringLiteral("sonde ") + command, { }, { }, { }, false, { } };
}

/// @brief @p spec with option @p flag, described by @p help.
ArgumentSpec withFlag(ArgumentSpec spec, const QString &flag, const QString &help)
{
    spec.flags.append({ flag, help });
    return spec;
}

/// @brief The commands that run the application, appended to @p list.
void addRunCommands(QList<CommandDoc> &list)
{
    const QString run = QStringLiteral("Run the application");
    ArgumentSpec start = bare(QStringLiteral("start"));
    start.flags.append(
            { QStringLiteral("--no-build"), QStringLiteral("start without building first") });
    // Only after "--" (design 0175): applicationCommand() refuses a bare word before it.
    start.positional = QStringLiteral("-- ARGS");
    start.positionalHelp = QStringLiteral("after --, arguments for the application, after "
                                          "\"run\"'s, for this start only");
    ArgumentSpec restart = start;
    restart.prog = QStringLiteral("sonde restart");
    ArgumentSpec log = bare(QStringLiteral("log"));
    log.values.append({ QStringLiteral("-n"), QStringLiteral("N"),
                        QStringLiteral("how many lines (default 50; 0 for all)"), true });

    const auto add = [&list](CommandDoc doc) { list.append(std::move(doc)); };
    add({ QStringLiteral("start"),
          run,
          { { QStringLiteral("start [--no-build] [-- ARGS ...]"),
              QStringLiteral("build, stop any copy started earlier, start, wait until Sonde "
                             "listens; ARGS go to the application") } },
          start,
          Completion::None,
          { },
          { },
          QStringLiteral("Builds with \"build\", stops the copy started before, starts \"run\" "
                         "with \"env\" and the endpoints in SONDE_LOCAL and SONDE_HTTP, and waits "
                         "until each endpoint accepts connections (\"readyTimeout\" seconds, 30 "
                         "by default). On a build error it prints the end of the build's output "
                         "and exits with 2. Arguments after -- are added after \"run\"'s, for "
                         "this start only: sonde start -- --scene demo.") });
    add({ QStringLiteral("restart"),
          run,
          { { QStringLiteral("restart [--no-build] [-- ARGS ...]"),
              QStringLiteral("the same as start") } },
          restart,
          Completion::None,
          { },
          { },
          { } });
    add({ QStringLiteral("stop"),
          run,
          { { QStringLiteral("stop"), QStringLiteral("stop the copy started by sonde") } },
          bare(QStringLiteral("stop")),
          Completion::None,
          { },
          { },
          { } });
    add({ QStringLiteral("status"),
          run,
          { { QStringLiteral("status"),
              QStringLiteral("whether it is running, its pid and endpoints") } },
          bare(QStringLiteral("status")),
          Completion::None,
          { },
          { },
          { } });
    add({ QStringLiteral("log"),
          run,
          { { QStringLiteral("log [-n N]"),
              QStringLiteral("the last N lines (default 50) of the application's output") } },
          log,
          Completion::None,
          { },
          { },
          { } });
    add({ QStringLiteral("endpoint"),
          run,
          { { QStringLiteral("endpoint"),
              QStringLiteral("this checkout's endpoints (no application needed)") } },
          bare(QStringLiteral("endpoint")),
          Completion::None,
          { },
          { },
          { } });
}

/// @brief The commands that call the application's tools, appended to @p list.
void addCallCommands(QList<CommandDoc> &list)
{
    const QString tools = QStringLiteral("Call tools and read resources from the command line "
                                         "(HTTP; --local or --docker for a socket)");
    ArgumentSpec describe = bare(QStringLiteral("describe"));
    describe.positional = QStringLiteral("tools");
    describe.positionalHelp = QStringLiteral("the tools to describe; all if none");
    ArgumentSpec call = withFlag(bare(QStringLiteral("call")), QStringLiteral("--json"),
                                 QStringLiteral("print the result's structured content as JSON; "
                                                "for a result without it, its text and image "
                                                "files"));
    call.positional = QStringLiteral("tool");
    call.positionalHelp = QStringLiteral("the tool, then its arguments as JSON");
    ArgumentSpec read = withFlag(bare(QStringLiteral("read")), QStringLiteral("--json"),
                                 QStringLiteral("print the result as the server sent it, as "
                                                "JSON"));
    read.positional = QStringLiteral("uri");
    read.positionalOptional = true;
    read.positionalHelp = QStringLiteral("the resource's URI; for a template, with its variables "
                                         "filled in");
    const ArgumentSpec session =
            withFlag(bare(QStringLiteral("session")), QStringLiteral("--reset"),
                     QStringLiteral("forget the MCP session and start a new one"));
    ArgumentSpec settle = withFlag(bare(QStringLiteral("settle")), QStringLiteral("--json"),
                                   QStringLiteral("print the result's structured content as "
                                                  "JSON"));
    settle.values.append({ QStringLiteral("--ms"), QStringLiteral("N"),
                           QStringLiteral("how long no input must arrive (default 100)"), true });
    settle.values.append({ QStringLiteral("--timeout"), QStringLiteral("N"),
                           QStringLiteral("the longest wait, in ms (default 5000)"), true });

    const auto add = [&list](CommandDoc doc) { list.append(std::move(doc)); };
    add({ QStringLiteral("tools"),
          tools,
          { { QStringLiteral("tools [--json]"),
              QStringLiteral("the application's tools, one line each; with --json, as the "
                             "server lists them") } },
          withFlag(bare(QStringLiteral("tools")), QStringLiteral("--json"),
                   QStringLiteral("print the tools as the server lists them, as JSON")),
          Completion::None,
          { },
          { },
          { } });
    add({ QStringLiteral("describe"),
          tools,
          { { QStringLiteral("describe [TOOL ...]"),
              QStringLiteral("what the server tells every client, then each tool's description and "
                             "arguments") } },
          describe,
          Completion::Tool,
          { },
          { },
          { } });
    add({ QStringLiteral("call"),
          tools,
          { { QStringLiteral("call TOOL ['JSON'] [--json]"),
              QStringLiteral("call a tool; or just: sonde TOOL ['JSON']") } },
          call,
          Completion::Tool,
          { },
          { },
          QStringLiteral("A tool's name has an underscore, so `sonde window_screenshot` is "
                         "`sonde call window_screenshot`. Images in the reply are saved as files: "
                         "--image, or sonde-N.png in .sonde/state/images/ (--image-dir), with N "
                         "one more than the highest there; sonde start empties it. The line "
                         "that says where gives the time it was saved. The options may also "
                         "follow the command.") });
    add({ QStringLiteral("settle"),
          tools,
          { { QStringLiteral("settle [--ms N] [--timeout N]"),
              QStringLiteral("wait until input sent from elsewhere (xdotool, a test driver) has "
                             "been handled; instead of sleep") } },
          settle,
          Completion::None,
          { },
          { },
          QStringLiteral("Calls state_wait with \"still\": true (design 0179): it returns once "
                         "no input has reached the application's windows for --ms and nothing "
                         "scrolls, and says what input arrived and which object it went to. It "
                         "exits with 4 if the application wasn't still by --timeout. Use it in a "
                         "script that drives the application with another tool: "
                         "xdotool key ctrl+f; sonde settle.") });
    add({ QStringLiteral("resources"),
          tools,
          { { QStringLiteral("resources [--json]"),
              QStringLiteral("the application's resources and resource templates, one line "
                             "each; with --json, as the server lists them") } },
          withFlag(bare(QStringLiteral("resources")), QStringLiteral("--json"),
                   QStringLiteral("print both lists as the server gives them, as JSON")),
          Completion::None,
          { },
          { },
          { } });
    add({ QStringLiteral("read"),
          tools,
          { { QStringLiteral("read URI [--json]"),
              QStringLiteral("read a resource: its text, or the file its binary contents are "
                             "saved to") } },
          read,
          Completion::Resource,
          { },
          { },
          QStringLiteral("Binary contents are saved as `sonde call` saves images: --image, or "
                         "sonde-N in .sonde/state/images/ (--image-dir), with the extension of "
                         "their MIME type (design 0112). The options may also follow the "
                         "command.") });
    add({ QStringLiteral("session"),
          tools,
          { { QStringLiteral("session --reset"),
              QStringLiteral("forget the MCP session and start a new one") } },
          session,
          Completion::None,
          { },
          { },
          { } });
}

/// @brief The commands that connect a client and call tools, appended to @p list.
void addToolCommands(QList<CommandDoc> &list)
{
    const QString connect = QStringLiteral("Connect an MCP client (for .mcp.json)");
    const ArgumentSpec bridge{
        QStringLiteral("sonde bridge"),
        { },
        QStringLiteral("socket"),
        { { QStringLiteral("--hold"), QStringLiteral("HOLD"),
            QStringLiteral("passed on to sonde-bridge --hold"), false },
          { QStringLiteral("--answer-after"), QStringLiteral("SECONDS"),
            QStringLiteral("passed on to sonde-bridge --answer-after"), false },
          { QStringLiteral("--profile"), QStringLiteral("PROFILE"),
            QStringLiteral("monitor or observe: list only that profile's tools (design 0081)"),
            false },
          { QStringLiteral("--docker"), QStringLiteral("CONTAINER"), QString(), false },
          { QStringLiteral("--user"), QStringLiteral("USER"),
            QStringLiteral("with --docker: the user the application runs as"), false },
          { QStringLiteral("--timeout"), QStringLiteral("TIMEOUT"),
            QStringLiteral("with --docker: seconds to wait for the first container"), true } },
        true,
        QStringLiteral("with --docker: the socket name")
    };

    ArgumentSpec view = bridge;
    view.prog = QStringLiteral("sonde view");

    const auto add = [&list](CommandDoc doc) { list.append(std::move(doc)); };
    add({ QStringLiteral("bridge"),
          connect,
          { { QStringLiteral("bridge"),
              QStringLiteral("sonde-bridge --reconnect on this checkout's socket") },
            { QStringLiteral(
                      "bridge --docker CONTAINER [SOCKET] [--user USER] [--timeout SECONDS]"),
              QStringLiteral("sonde-bridge inside a container: CONTAINER is a name, an id, a "
                             "docker ps filter (label=KEY=VALUE, ancestor=IMAGE), or auto (the "
                             "one with the socket); SOCKET defaults to the configuration's "
                             "\"local\"") } },
          bridge,
          Completion::None,
          { },
          { { QStringLiteral("--docker"), Completion::Container } },
          QStringLiteral("An MCP client starts it, as a stdio server, in .mcp.json: it keeps "
                         "running when the application restarts, and holds requests while it "
                         "is away (--hold seconds). With --docker it runs sonde-bridge inside "
                         "the container with docker exec, answers the client while there is "
                         "no container, and finds it again when it restarts.") });

    add({ QStringLiteral("view"),
          connect,
          { { QStringLiteral("view"),
              QStringLiteral("sonde bridge that can draw: adds the window tools (ui_open and the "
                             "rest) an application without windows lacks") },
            { QStringLiteral("view --docker CONTAINER [SOCKET] [--user USER] [--timeout SECONDS]"),
              QStringLiteral("the same, to an application in a container") } },
          view,
          Completion::None,
          { },
          { { QStringLiteral("--docker"), Completion::Container } },
          QStringLiteral("Runs sonde-viewer, a Qt Quick program that relays as `sonde bridge` "
                         "does. If the application lists no ui_open (a daemon, a service), "
                         "it adds ui_open, ui_close, the ui_template tools, window_list and "
                         "window_screenshot: their windows open in sonde-viewer, over copies "
                         "of the application's objects read with object_inspect every intervalMs "
                         "and written with object_set, its models read with model_read, and "
                         "with the application's events. An "
                         "application with windows of its own gets nothing added (design "
                         "0071).") });

    addCallCommands(list);
}

/// @brief The other commands, appended to @p list.
void addOtherCommands(QList<CommandDoc> &list)
{
    const QString samples = QStringLiteral("Stack samples of stalls (design 0016)");
    const QString qml = QStringLiteral("QML templates (design 0023)");
    const QString shell = QStringLiteral("Your shell (design 0036)");
    ArgumentSpec symbolize = bare(QStringLiteral("symbolize"));
    symbolize.flags.append({ QStringLiteral("--last"),
                             QStringLiteral("only the stall in progress, or else the newest") });
    symbolize.flags.append(
            { QStringLiteral("--json"), QStringLiteral("print the named samples as JSON") });
    symbolize.positional = QStringLiteral("file");
    symbolize.positionalOptional = true;
    symbolize.positionalHelp = QStringLiteral("stall events as JSON ('-': standard input); the "
                                              "application's if none");

    const ArgumentSpec trust{
        QStringLiteral("sonde trust"),
        { { QStringLiteral("--user"), QStringLiteral("the user library") },
          { QStringLiteral("--all"), QStringLiteral("every file in the library") },
          { QStringLiteral("--list"), QStringLiteral("show what is trusted") },
          { QStringLiteral("--revoke"), QStringLiteral("stop trusting the named files") } },
        QStringLiteral("names"),
        { },
        false,
        { }
    };

    ArgumentSpec completion = bare(QStringLiteral("completion"));
    completion.positional = QStringLiteral("shell");
    completion.positionalOptional = true;
    completion.positionalHelp = QStringLiteral("bash or zsh");

    ArgumentSpec marks = bare(QStringLiteral("marks"));
    marks.flags.append({ QStringLiteral("--json"),
                         QStringLiteral("print the legs, and each id's times, as JSON") });
    marks.positional = QStringLiteral("app");
    marks.positionalHelp = QStringLiteral(
            "[LABEL=]WHERE: here (as --local, --url or --docker say), an app's NAME in the "
            "project (as --app), local:NAME, url:URL or docker:CONTAINER[:SOCKET]; here if none");
    marks.values.append({ QStringLiteral("--legs"), QStringLiteral("A,B,..."),
                          QStringLiteral("mark names in order: time each step, and the whole") });
    marks.values.append({ QStringLiteral("--for"), QStringLiteral("SECONDS"),
                          QStringLiteral("read the marks taken from now on, for this long"),
                          true });

    const auto add = [&list](CommandDoc doc) { list.append(std::move(doc)); };
    add({ QStringLiteral("marks"),
          QStringLiteral("Timing marks (design 0068)"),
          { { QStringLiteral("marks [APP...] --legs A,B,... [--for SECONDS] [--json]"),
              QStringLiteral("match timing marks (Sonde::mark) by id across applications, and "
                             "time each leg: count, p50, p90, p99, max") },
            { QStringLiteral("marks [APP...]"),
              QStringLiteral("how many marks of each name each application has") } },
          marks,
          Completion::None,
          { },
          { },
          QStringLiteral("Marks are compared only on one clock: one machine, one kernel, "
                         "containers included; others are refused. Without --for, the marks "
                         "kept now (each thread's latest 8192, or SONDE_MARK_CAPACITY); with "
                         "it, every mark from now on.") });
    add({ QStringLiteral("symbolize"),
          samples,
          { { QStringLiteral("symbolize [FILE] [--last] [--json]"),
              QStringLiteral("name the frames the application couldn't, with addr2line or atos: "
                             "in the current and recent stalls (app_status), or in the JSON in "
                             "FILE ('-': standard input)") } },
          symbolize,
          Completion::Path,
          { },
          { },
          QStringLiteral("Each module's build ID is checked against its file first: frames of "
                         "a module rebuilt since the sample stay unnamed.") });

    add({ QStringLiteral("trust"),
          qml,
          { { QStringLiteral("trust NAME..."),
              QStringLiteral("trust these templates or components (read them first)") },
            { QStringLiteral("trust --all"),
              QStringLiteral("trust every file in the project's QML library") },
            { QStringLiteral("trust --list"),
              QStringLiteral("what is trusted, and whether the files still match") },
            { QStringLiteral("trust --revoke NAME..."), QString() } },
          trust,
          Completion::Template,
          { },
          { },
          { } });

    add({ QStringLiteral("completion"),
          shell,
          { { QStringLiteral("completion bash|zsh"),
              QStringLiteral("a completion script for the shell") } },
          completion,
          Completion::Choices,
          { QStringLiteral("bash"), QStringLiteral("zsh") },
          { },
          QStringLiteral("Prints a script that completes commands, options, paths, and tool "
                         "names from the running application (waiting at most a second). The "
                         "package installs it where bash and zsh find it; this command is for "
                         "a sonde that isn't installed: add `eval \"$(sonde completion bash)\"` "
                         "to ~/.bashrc, or `eval \"$(sonde completion zsh)\"` to ~/.zshrc "
                         "after compinit.") });

    add({ QStringLiteral("migrate"),
          { },
          { { QStringLiteral("migrate"),
              QStringLiteral("move a project's files from the names before 0.5") } },
          bare(QStringLiteral("migrate")),
          Completion::None,
          { },
          { },
          { } });
    add({ QStringLiteral("--version"),
          { },
          { { QStringLiteral("--version"), QString() } },
          bare(QStringLiteral("--version")),
          Completion::None,
          { },
          { },
          { } });
}

/// @brief The commands for repro scripts (design 0035), appended to @p list.
void addScriptCommands(QList<CommandDoc> &list)
{
    const QString scripts = QStringLiteral("Repro scripts (design 0035)");
    [[maybe_unused]] ArgumentSpec run = bare(QStringLiteral("run"));
    run.flags.append({ QStringLiteral("--bisect"),
                       QStringLiteral("exit as git bisect run expects: 0, 1 if a check failed, 125 "
                                      "for anything else") });
    run.positional = QStringLiteral("script");
    run.positionalHelp = QStringLiteral("the script ('-': standard input), then its own arguments");
    const auto add = [&list](CommandDoc doc) { list.append(std::move(doc)); };
#ifdef SONDE_SCRIPTING
    add({ QStringLiteral("run"),
          scripts,
          { { QStringLiteral("run [--bisect] SCRIPT [ARG ...]"),
              QStringLiteral("run a JavaScript repro script against the application") } },
          run,
          Completion::Path,
          { },
          { },
          QStringLiteral("Each tool is a function of the same name, taking its arguments as an "
                         "object and returning its result; check(result) fails the script if "
                         "result.met is false. Helpers: check, log, sleep, args, start, restart, "
                         "stop. Exits with 0 when the script finishes, 1 if it threw, 2 if a "
                         "build failed, 4 if a check failed. "
                         "git bisect run sonde run --bisect repro.js finds the commit that broke "
                         "something.") });
#endif
    ArgumentSpec record = bare(QStringLiteral("record"));
    record.flags.append(
            { QStringLiteral("--no-restart"),
              QStringLiteral("record from the application as it is, without start()") });
    record.positional = QStringLiteral("script");
    record.positionalOptional = true;
    record.positionalHelp = QStringLiteral("the script to write");
    add({ QStringLiteral("record"),
          scripts,
          { { QStringLiteral("record [--no-restart] SCRIPT"),
              QStringLiteral("record what you do in the application as a repro script") } },
          record,
          Completion::Path,
          { },
          { },
          QStringLiteral("Restarts the application (unless --no-restart), records your clicks, "
                         "typing and keys until you press Enter, and writes them as a script for "
                         "sonde run. A pause of a second or more is a commented-out sleep, a "
                         "password is a script argument, and the end says where to add a "
                         "check.") });
    const ArgumentSpec types = bare(QStringLiteral("types"));
    add({ QStringLiteral("types"),
          scripts,
          { { QStringLiteral("types"),
              QStringLiteral("TypeScript declarations of the tools and helpers, for an editor") } },
          types,
          Completion::None,
          { },
          { },
          QStringLiteral("Save them next to the scripts as sonde.d.ts: an editor with a "
                         "TypeScript service then completes and checks a plain .js script.") });
}

/// @brief The catalogue's commands.
QList<CommandDoc> buildCommands()
{
    QList<CommandDoc> list;
    addRunCommands(list);
    addToolCommands(list);
    addScriptCommands(list);
    addOtherCommands(list);
    return list;
}

/// @brief @p text wrapped to @p width columns, each line after the first indented by
///        @p indent spaces.
QString wrap(const QString &text, qsizetype width, qsizetype indent)
{
    QStringList lines;
    QString line;
    for (const QString &word : text.split(u' ', Qt::SkipEmptyParts)) {
        if (!line.isEmpty() && line.size() + 1 + word.size() > width) {
            lines << line;
            line.clear();
        }
        line += line.isEmpty() ? word : u' ' + word;
    }
    if (!line.isEmpty())
        lines << line;
    return lines.join(u'\n' + QString(indent, u' '));
}

} // namespace

const QList<CommandDoc> &commands()
{
    static const QList<CommandDoc> list = buildCommands();
    return list;
}

const CommandDoc *command(const QString &name)
{
    for (const CommandDoc &c : commands()) {
        if (c.name == name)
            return &c;
    }
    return nullptr;
}

const QStringList &endpointCommands()
{
    static const QStringList list{ QStringLiteral("tools"), QStringLiteral("describe"),
                                   QStringLiteral("call"),  QStringLiteral("session"),
                                   QStringLiteral("run"),   QStringLiteral("resources"),
                                   QStringLiteral("read"),  QStringLiteral("types"),
                                   QStringLiteral("marks") };
    return list;
}

const QList<GlobalOptionDoc> &globalOptions()
{
    static const QList<GlobalOptionDoc> list{
        { QStringLiteral("--config"), QStringLiteral("PATH"),
          QStringLiteral("the configuration (default: .sonde/config.json in this directory or "
                         "above)"),
          Completion::Path },
        { QStringLiteral("--app"), QStringLiteral("NAME"),
          QStringLiteral("the application, of those the configuration names under \"apps\" "
                         "(default: the first, or for a command that needs it running, the "
                         "one running)"),
          Completion::None },
        { QStringLiteral("--url"), QStringLiteral("URL"),
          QStringLiteral("server for tools/describe/call (default: $SONDE_URL, else "
                         "$SONDE_LOCAL as --local, else this checkout's endpoint, its URL "
                         "or else its socket, else http://127.0.0.1:8765/mcp)"),
          Completion::None },
        { QStringLiteral("--local"), QStringLiteral("NAME"),
          QStringLiteral("instead of --url: the server's local socket, spoken to directly; "
                         "each command is a session of its own"),
          Completion::None },
        { QStringLiteral("--docker"), QStringLiteral("CONTAINER [SOCKET]"),
          QStringLiteral("instead of --url: the server in a container, through sonde-bridge "
                         "run with docker exec; CONTAINER as for bridge --docker, SOCKET by "
                         "default the configuration's \"local\"; each command is a session of "
                         "its own"),
          Completion::Container },
        { QStringLiteral("--user"), QStringLiteral("USER"),
          QStringLiteral("with --docker: the user to run sonde-bridge as (the application's)"),
          Completion::None },
        { QStringLiteral("--wait"), QStringLiteral("SECONDS"),
          QStringLiteral("for tools/describe/call: wait up to SECONDS (at most 3600) for the "
                         "server, and the container, to be there"),
          Completion::None },
        { QStringLiteral("--token"), QStringLiteral("TOKEN"),
          QStringLiteral("bearer token, if the server requires one (default: $SONDE_TOKEN)"),
          Completion::None },
        { QStringLiteral("--image"), QStringLiteral("PATH"),
          QStringLiteral("where `call` saves the first image (default: sonde-<n>.png in "
                         "--image-dir)"),
          Completion::Path },
        { QStringLiteral("--image-dir"), QStringLiteral("DIR"),
          QStringLiteral("where `call` and `run` save images (default: the project's "
                         ".sonde/state/images/, or the working directory outside a project)"),
          Completion::Path },
    };
    return list;
}

const QList<TopicDoc> &topics()
{
    static const QList<TopicDoc> list{
        { QStringLiteral("FILES"),
          QStringLiteral(R"(A project keeps its files in .sonde/ at its root:
    .sonde/config.json   how to build and run the application (in git)
    .sonde/local.json    this machine's settings: its keys replace config.json's, and
                         its "env" adds to it (not in git)
    .sonde/state/        pid, logs, endpoint.json and images/ (not in git)
    .sonde/qml/          the project's QML templates (in git)
sonde writes .sonde/.gitignore, which leaves out local.json and state/.)") },
        { QStringLiteral("CONFIGURATION"),
          QStringLiteral(
                  R"(The configuration is JSON. Paths and commands are relative to the project's root:

    {
      "build": ["cmake", "--build", "build", "--target", "myapp"],
      "run": ["build/myapp", "--some-option"],
      "env": {"QT_LOGGING_RULES": "myapp.*=true"},
      "local": "myapp-mcp",
      "http": 8765,
      "readyTimeout": 30
    }

"local" and "http" set SONDE_LOCAL and SONDE_HTTP, so the application must call
Server::listenFromEnvironment(). At least one of them is needed. sonde waits
until each one accepts connections. "build" and "env" are optional.

"inject": true starts Sonde inside an application that doesn't embed it, with
libsonde-inject from beside sonde or its library directory, or the path given
(Linux and macOS; design 0117). Then the application needn't call anything.

On Windows the program in "run" may leave out .exe, so one configuration serves
every platform.

Several checkouts (development builds only; see release.md): "{instance}" in
"local" becomes this build's instance key, three words such as amber-falcon-tide,
and "http": "{instance}" (or "{instance:9000-9099}") a port chosen by it, so
each checkout gets endpoints of its own from the same configuration:

      "local": "myapp-mcp-{instance}",
      "http": "{instance}"

The key comes from the executable's path; the application computes the same.
If "run" starts a wrapper rather than the application, set "executable" to the
application's path (an .app bundle is run and hashed as the binary inside it).
With {instance}, a port that is taken is skipped: the application takes the
next free one in the range (default 28600-29599), and sonde asks it which.
"bridge" is the path of a bridge program for `sonde bridge` to run instead of
its own (optional: by default sonde runs the bridge itself).

Several applications (design 0159): name them under "apps", each with the keys
above; the keys outside "apps" are shared, and an application's replace them
("env" is added to). The first is the default; --app NAME picks another, for
every command and the bridge. Without it, a command that uses a running copy
(log, stop, call, tools and the like) takes the default if it runs, else the
only one running, and says so (design 0170). Each keeps its state in
.sonde/state/NAME/, so they run side by side, and `sonde status` lists them all:

      "build": ["cmake", "--build", "build"],
      "apps": {
        "server": {"run": ["build/server"], "local": "myapp-server"},
        "client": {"run": ["build/client"], "local": "myapp-client"}
      }

local.json may have "apps" too, by the same names.)") },
        { QStringLiteral("OUTPUT"),
          QStringLiteral(
                  R"(Output is kept short, for agents: one line per step, and the end of the build
or application output only when something failed. Full output is kept in
.sonde/state/.)") },
        { QStringLiteral("TRUST"),
          QStringLiteral(
                  R"(`trust`: a template opens only if the user trusts its files' content. NAME is a
template's name (frame-times), a component's (Plot, or components/Plot.qml).
The project library is .sonde/qml/ in this checkout, or SONDE_QML_LIBRARY;
--user uses the user library (~/.config/sonde/qml/) instead. The trust file is
~/.config/sonde/trust.json, or SONDE_TRUST_FILE, from this shell's environment:
not the configuration's "env", which may name paths inside a container.)") },
        { QStringLiteral("PROJECTS BEFORE 0.5"),
          QStringLiteral(R"(A project set up before 0.5 (.qtmcp-run.json, .qtmcp-run.local.json,
.qtmcp-run/, .qtmcp/qml/): `sonde migrate` moves its files to .sonde/.)") },
        { QStringLiteral("EXIT STATUS"),
          QStringLiteral(
                  R"(Exit status: 0 on success, 1 if the application failed to start or become
ready, 2 if the build failed, 3 for a configuration error.)") },
    };
    return list;
}

const QList<std::pair<QString, QString>> &environment()
{
    static const QList<std::pair<QString, QString>> list{
        { QStringLiteral("SONDE_URL"),
          QStringLiteral("The server for tools, describe and call, unless --url, --local or "
                         "--docker is given.") },
        { QStringLiteral("SONDE_TOKEN"),
          QStringLiteral("The bearer token for that server, unless --token is given.") },
        { QStringLiteral("SONDE_QML_LIBRARY"),
          QStringLiteral("The project's QML library, for trust, in place of .sonde/qml/.") },
        { QStringLiteral("SONDE_TRUST_FILE"),
          QStringLiteral("The trust file, in place of ~/.config/sonde/trust.json.") },
        { QStringLiteral("SONDE_LOCAL, SONDE_HTTP"),
          QStringLiteral("Set by start for the application, from \"local\" and \"http\"; it "
                         "listens where they say. SONDE_LOCAL set for sonde is also the "
                         "server for tools, describe and call, as --local is, when neither "
                         "--url nor SONDE_URL is given.") },
    };
    return list;
}

const QList<std::pair<QString, QString>> &examples()
{
    static const QList<std::pair<QString, QString>> list{
        { QStringLiteral("sonde restart"),
          QStringLiteral("Build the application, replace the running copy, and wait until it "
                         "is ready.") },
        { QStringLiteral("sonde window_screenshot '{\"window\": \"mainWindow\"}'"),
          QStringLiteral("Call a tool; the screenshot is saved in .sonde/state/images/.") },
        { QStringLiteral("sonde describe object_inspect"),
          QStringLiteral("Read a tool's description and arguments.") },
        { QStringLiteral("sonde --docker auto --wait 30 app_info"),
          QStringLiteral("Call a tool of the application in a container, through sonde-bridge "
                         "there, waiting up to 30 seconds for it.") },
        { QStringLiteral("sonde log -n 100"),
          QStringLiteral("The last 100 lines of the application's output.") },
        { QStringLiteral("claude mcp add myapp -- sonde bridge"),
          QStringLiteral("Connect Claude Code to this checkout's application, through restarts.") },
    };
    return list;
}

QString usageText()
{
    QString out = QStringLiteral(
            "sonde: drive a Qt application with Sonde in it, for an AI agent (design 0028).\n");
    QString group = QStringLiteral("(none)");
    for (const CommandDoc &c : commands()) {
        if (c.group != group) {
            group = c.group;
            out += u'\n';
            if (!group.isEmpty())
                out += group + QStringLiteral(":\n");
        }
        for (const FormDoc &form : c.forms) {
            const QString synopsis = QStringLiteral("    sonde ") + form.synopsis;
            const QString summary = wrap(form.summary, kWidth - kSummaryColumn, kSummaryColumn);
            if (summary.isEmpty()) {
                out += synopsis + u'\n';
            } else if (synopsis.size() < kSummaryColumn) {
                out += synopsis.leftJustified(kSummaryColumn) + summary + u'\n';
            } else {
                out += synopsis + u'\n' + QString(kSummaryColumn, u' ') + summary + u'\n';
            }
        }
    }
    out += QStringLiteral("\nAnother NAME runs sonde-NAME from PATH, as git does.\n\n"
                          "Options, before the command:\n");
    for (const GlobalOptionDoc &o : globalOptions()) {
        const QString name = QStringLiteral("    %1 %2").arg(o.name, o.metavar);
        const QString help = wrap(o.help, kWidth - kOptionColumn, kOptionColumn);
        if (name.size() < kOptionColumn) {
            out += name.leftJustified(kOptionColumn) + help + u'\n';
        } else {
            out += name + u'\n' + QString(kOptionColumn, u' ') + help + u'\n';
        }
    }
    for (const TopicDoc &t : topics())
        out += u'\n' + t.text + u'\n';
    return out;
}

} // namespace Sonde::Cli
