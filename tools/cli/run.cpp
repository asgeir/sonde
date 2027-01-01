/// @file run.cpp
/// @brief Running the application: `sonde start`, `stop`, `status` and `log` (design 0028).

#include "run.h"

#include "common.h"
#include "endpoints.h"
#include "processes.h"

#include "crashreport_p.h"
#include "localname_p.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QDeadlineTimer>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QProcess>
#include <QtCore/QRegularExpression>
#include <QtCore/QStandardPaths>
#include <QtCore/QThread>
#include <QtNetwork/QLocalSocket>

#include <array>
#include <optional>

namespace Sonde::Cli {

namespace {

/// @brief How long to wait for the application to stop before killing it: 50 checks, 0.1 s
///        apart.
constexpr int kStopChecks = 50;
/// @brief How long to wait between checks, in milliseconds.
constexpr int kCheckIntervalMs = 100;
/// @brief How long to wait for the relay to write the application's last lines: 10 checks,
///        0.1 s apart (design 0128, D5).
constexpr int kRelayChecks = 10;
/// @brief How long to wait for a connection to the local socket, in milliseconds.
constexpr int kLocalConnectTimeoutMs = 1000;
/// @brief How many lines of the log `sonde status` shows after a crash (design 0139).
constexpr int kCrashLogLines = 10;

/// @brief `.sonde/state/pid`: the pid `sonde` started, and when that process started.
QString pidFile(const Project &project)
{
    return project.state() + QStringLiteral("/pid");
}

/// @brief `.sonde/state/app.log`: the application's output.
QString appLog(const Project &project)
{
    return project.state() + QStringLiteral("/app.log");
}

/// @brief `.sonde/state/build.log`: the build's output.
QString buildLog(const Project &project)
{
    return project.state() + QStringLiteral("/build.log");
}

/// @brief @p path relative to the working directory, as Python's os.path.relpath() gives it.
QString relativePath(const QString &path)
{
    return nativePath(QDir::current().relativeFilePath(path));
}

/// @brief The program @p name names, for a process started in @p root with @p env: as
///        Python's subprocess finds it, a path relative to @p root, or else from the PATH
///        in @p env.
QString programFor(const QString &name, const QString &root, const QProcessEnvironment &env)
{
#ifdef Q_OS_WIN
    const bool hasDirectory = name.contains(u'/') || name.contains(u'\\');
#else
    const bool hasDirectory = name.contains(u'/');
#endif
    if (hasDirectory)
        return QDir(root).filePath(name);
    const QString found = QStandardPaths::findExecutable(
            name,
            env.value(QStringLiteral("PATH")).split(QDir::listSeparator(), Qt::SkipEmptyParts));
    return found.isEmpty() ? name : found;
}

/// @brief A finished process's exit status as Python reports it: its exit code, or minus
///        the signal that ended it (POSIX).
qint64 exitStatusOf(const QProcess &process)
{
#ifdef Q_OS_WIN
    return static_cast<quint32>(process.exitCode());
#else
    return process.exitStatus() == QProcess::NormalExit ? process.exitCode()
                                                        : -qint64{ process.exitCode() };
#endif
}

/// @brief `.sonde/state/relay.pid`: the relay writing the application's output to its log
///        (design 0128), and when it started.
QString relayPidFile(const Project &project)
{
    return project.state() + QStringLiteral("/relay.pid");
}

/// @brief Records @p pid, with when it started, in @p path.
void writePidTo(const QString &path, qint64 pid, const QStringList &args = { })
{
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        QJsonObject record{ { QStringLiteral("pid"), pid },
                            { QStringLiteral("started"), processStartTime(pid) } };
        if (!args.isEmpty())
            record.insert(QStringLiteral("args"), QJsonArray::fromStringList(args));
        f.write(pyJson(record).toUtf8());
    }
}

/// @brief The pid recorded in @p path, if that process is still the one running under it.
std::optional<qint64> readPidFrom(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return std::nullopt;
    const QJsonObject record = QJsonDocument::fromJson(f.readAll()).object();
    const QJsonValue value = record.value(QStringLiteral("pid"));
    bool ok = value.isDouble();
    qint64 pid = value.toInteger();
    if (value.isString())
        pid = value.toString().trimmed().toLongLong(&ok);
    if (!ok || !processAlive(pid))
        return std::nullopt;
    // Without a start time to compare, the pid may now be anyone's: never ours to stop.
    const QString started = record.value(QStringLiteral("started")).toString();
    if (!processStartedAt(pid, started))
        return std::nullopt; // the pid now belongs to another process
    return pid;
}

/// @brief Records @p pid, with when it started, as the one `sonde` started.
void writePid(const Project &project, qint64 pid, const QStringList &args)
{
    writePidTo(pidFile(project), pid, args);
}

/// @brief The arguments the copy `sonde` started was given after "run"'s (design 0175), as
///        its record keeps them.
QStringList recordedArgs(const Project &project)
{
    QFile f(pidFile(project));
    if (!f.open(QIODevice::ReadOnly))
        return { };
    QStringList args;
    const QJsonObject record = QJsonDocument::fromJson(f.readAll()).object();
    for (const auto &a : record.value(QStringLiteral("args")).toArray())
        args.append(a.toString());
    return args;
}

/// @brief @p args as a shell would take them back: each with a space, a quote or another
///        character a shell reads in single quotes.
QString shellText(const QStringList &args)
{
    static const QRegularExpression plain(QStringLiteral(R"(^[A-Za-z0-9_@%+=:,./-]+$)"));
    QStringList out;
    for (const QString &a : args) {
        if (plain.match(a).hasMatch()) {
            out.append(a);
        } else {
            QString quoted = a;
            quoted.replace(u'\'', QStringLiteral("'\\''"));
            out.append(u'\'' + quoted + u'\'');
        }
    }
    return out.join(u' ');
}

/// @brief The pid `sonde` started, if that process is still the one running under it.
std::optional<qint64> readPid(const Project &project)
{
    return readPidFrom(pidFile(project));
}

/// @brief Waits up to a second for the relay of an earlier start to write what is left and
///        exit, as it does once the application and everything that inherited its output have
///        closed the pipe (design 0128, D5). With @p kill, ends it if it hasn't by then: a child
///        that left the application's group may still hold the pipe, and `start` is about to
///        empty the log, so two runs' lines must not mix.
void finishRelay(const Project &project, bool kill)
{
    const std::optional<qint64> pid = readPidFrom(relayPidFile(project));
    if (!pid)
        return;
    for (int i = 0; i < kRelayChecks && processAlive(*pid); ++i)
        QThread::msleep(kCheckIntervalMs);
    if (kill && processAlive(*pid))
        signalGroup(*pid, true); // its own group; SIGKILL, which it doesn't ignore
}

/// @brief Whether something accepts connections on local socket @p name.
bool localSocketReady(const QString &name)
{
    QLocalSocket socket;
    socket.connectToServer(name);
    const bool connected = socket.waitForConnected(kLocalConnectTimeoutMs);
    socket.abort();
    return connected;
}

/// @brief The endpoints of @p ends that answer although the copy `sonde` started is stopped:
///        another process holds them.
QStringList alreadyAnswering(const Endpoints &ends)
{
    QStringList taken;
    if (!ends.local().isEmpty() && localSocketReady(ends.local()))
        taken.append(QStringLiteral("local socket ") + ends.local());
    // A port from {instance} that is taken isn't a reason to stop: the application takes the
    // next one.
    if (ends.port() && !ends.portRange() && httpReady(ends.port()))
        taken.append(QStringLiteral("port %1").arg(ends.port()));
    return taken;
}

/// @brief Which application holds the endpoints of @p ends, if it is a Sonde application
///        that answers; otherwise an empty string.
QString whoHolds(const Endpoints &ends)
{
    AppInfoReply reply;
    if (!ends.local().isEmpty())
        reply = askAppInfoOverSocket(ends.local());
    if ((!reply.info || reply.info->isEmpty()) && ends.port()) {
        const AppInfoReply overHttp = askAppInfoOverHttp(ends.port());
        if (overHttp.answered)
            reply = overHttp;
    }
    const std::optional<QJsonObject> &info = reply.info;
    if (reply.answered && !info) {
        return QStringLiteral("a Sonde application without app_info (built with an older Sonde "
                              "and no Sonde::Gui), so sonde can't tell which build it is. Stop it "
                              "first, or use another name or port.");
    }
    if (!info || info->isEmpty())
        return { };
    QString holder = info->value(QStringLiteral("executable")).toString();
    if (holder.isEmpty())
        holder = QStringLiteral("an unknown executable");
    const QString pid = pyStr(info->value(QStringLiteral("pid")));
    if (ends.executable() && holder == *ends.executable()) {
        return QStringLiteral("this checkout's build, already running (pid %1), perhaps started "
                              "from your IDE. Stop it first.")
                .arg(pid);
    }
    return QStringLiteral("%1 (pid %2), another build, perhaps another checkout's. Give this "
                          "checkout another \"local\" name or \"http\" port, or use {instance} "
                          "(see sonde --help).")
            .arg(holder, pid);
}

/// @brief Sonde's warnings about listeners that failed to start, from the application's
///        output.
QStringList listenErrors(const Project &project)
{
    static const std::array<QLatin1StringView, 3> markers{
        QLatin1StringView("Sonde: cannot listen"), QLatin1StringView("Sonde: local server name"),
        QLatin1StringView("Sonde: invalid")
    };
    QStringList errors;
    for (const QString &line : tail(appLog(project), 200).split(u'\n')) {
        for (const QLatin1StringView marker : markers) {
            if (line.startsWith(marker)) {
                // As Python's rstrip(): white space off the end.
                QString trimmed = line;
                while (!trimmed.isEmpty() && trimmed.back().isSpace())
                    trimmed.chop(1);
                errors.append(trimmed);
                break;
            }
        }
    }
    return errors;
}

/// @brief Runs the build in "build", if there is one; exits with 2 if it fails.
void build(const QJsonObject &config, const Project &project)
{
    const QJsonArray command = config.value(QStringLiteral("build")).toArray();
    if (command.isEmpty())
        return;
    QStringList args;
    for (const auto &a : command)
        args.append(a.toString());
    const QElapsedTimer started = [] {
        QElapsedTimer t;
        t.start();
        return t;
    }();
    const QString log = buildLog(project);
    QProcess process;
    process.setWorkingDirectory(project.root);
    process.setStandardInputFile(QProcess::nullDevice());
    process.setStandardOutputFile(log);
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.setProgram(
            programFor(args.first(), project.root, QProcessEnvironment::systemEnvironment()));
    process.setArguments(args.mid(1));
    {
        const StdHandlesNotInherited notInherited;
        process.start();
        if (!process.waitForStarted(-1)) {
            print(QStringLiteral("build failed (cannot start %1: %2)")
                          .arg(args.first(), process.errorString()));
            exitWith(2);
        }
    }
    process.waitForFinished(-1);
    const qint64 status = exitStatusOf(process);
    if (status != 0) {
        print(QStringLiteral("build failed (exit %1); last lines of %2:")
                      .arg(status)
                      .arg(relativePath(log)));
        write(tail(log, 60));
        exitWith(2);
    }
    print(QStringLiteral("built in %1 s")
                  .arg(QString::number(static_cast<double>(started.elapsed()) / 1000.0, 'f', 1)));
}

/// @brief libsonde-inject for "inject": true (design 0117): beside `sonde` in a build
///        directory, or in the library directory of the prefix it is installed in.
QString injectLibrary()
{
#if defined(Q_OS_MACOS)
    const QString name = QStringLiteral("libsonde-inject.dylib");
#else
    const QString name = QStringLiteral("libsonde-inject.so");
#endif
    const QDir here(QCoreApplication::applicationDirPath());
    for (const QString &dir : { QStringLiteral("."), QStringLiteral(SONDE_RELATIVE_LIBDIR) }) {
        const QFileInfo candidate(here.filePath(dir + QLatin1Char('/') + name));
        if (candidate.isFile())
            return candidate.canonicalFilePath();
    }
    fail(QStringLiteral("\"inject\" needs %1, beside %2 or in %3: build Sonde static "
                        "(not BUILD_SHARED_LIBS), with SONDE_BUILD_INJECT")
                 .arg(name, nativePath(here.path()),
                      nativePath(QDir::cleanPath(
                              here.filePath(QStringLiteral(SONDE_RELATIVE_LIBDIR))))));
}

/// @brief Puts @p library first in the loader's variable of @p env, before any it has.
void addInjection(QProcessEnvironment &env, const QString &library)
{
    // The loader splits the variable at ':' (and, on Linux, at spaces too), with no way to
    // quote: a path holding one can't be named there.
#if defined(Q_OS_MACOS)
    const QString variable = QStringLiteral("DYLD_INSERT_LIBRARIES");
    const QString separators = QStringLiteral(":");
#else
    const QString variable = QStringLiteral("LD_PRELOAD");
    const QString separators = QStringLiteral(": ");
#endif
    for (const QChar c : separators) {
        if (library.contains(c)) {
            fail(QStringLiteral("\"inject\": %1 can't go in %2, which splits paths at '%3': "
                                "move it, or name a copy elsewhere in \"inject\"")
                         .arg(library, variable, c));
        }
    }
    const QString before = env.value(variable);
    env.insert(variable, before.isEmpty() ? library : library + QLatin1Char(':') + before);
}

/// @brief The environment the application gets: `sonde`'s, with "env", the endpoints of
///        @p config and, if it says "inject", libsonde-inject.
QProcessEnvironment applicationEnvironment(const QJsonObject &config)
{
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    const QJsonObject vars = config.value(QStringLiteral("env")).toObject();
    for (auto it = vars.begin(); it != vars.end(); ++it)
        env.insert(it.key(), pyStr(it.value()));
    if (config.contains(QStringLiteral("local")))
        env.insert(QStringLiteral("SONDE_LOCAL"), pyStr(config.value(QStringLiteral("local"))));
    if (config.contains(QStringLiteral("http")))
        env.insert(QStringLiteral("SONDE_HTTP"), pyStr(config.value(QStringLiteral("http"))));
    if (const QJsonValue inject = config.value(QStringLiteral("inject"));
        inject.isString() || inject.toBool()) {
#ifdef Q_OS_WIN
        fail(QStringLiteral("\"inject\" needs LD_PRELOAD or DYLD_INSERT_LIBRARIES, which "
                            "Windows hasn't: link Sonde into the application (design 0117)"));
#else
        addInjection(env, inject.isString() ? inject.toString() : injectLibrary());
#endif
    }
#ifdef Q_OS_WIN
    // A Qt application on Windows writes its messages (qInfo(), Sonde's warnings) to stderr
    // only if it has a console window; otherwise they go to the debugger, not app.log. When
    // sonde has no console window itself, QProcess starts the application without one
    // (CREATE_NO_WINDOW), where Python's subprocess gave it a console. So ask for stderr.
    if (!env.contains(QStringLiteral("QT_FORCE_STDERR_LOGGING")))
        env.insert(QStringLiteral("QT_FORCE_STDERR_LOGGING"), QStringLiteral("1"));
#endif
    return env;
}

/// @brief Starts the application with its output in @p log, through a relay of `sonde`'s own
///        (design 0128), so the application waits on a pipe, never on the disk; exits with 1
///        if either can't start.
QProcess *startApplication(const QJsonObject &config, const Project &project, const QString &log,
                           const QStringList &command)
{
    const QProcessEnvironment env = applicationEnvironment(config);
    finishRelay(project, true);
    {
        QFile emptied(log); // even if the application doesn't start
        static_cast<void>(emptied.open(QIODevice::WriteOnly | QIODevice::Truncate));
    }
    // Neither is ever deleted: QProcess's destructor would kill them, and both must keep
    // running after sonde exits. New ones each time: a script's restart() starts the
    // application again after `stop` ended the earlier copy from outside, and the earlier
    // QProcess, not having noticed, would refuse to start and report that copy's pid and exit
    // as the new one's. The pipe between them is Qt's (D2): it outlives sonde, which keeps no
    // end of it, so the relay sees the end of the output when the application's is closed.
    auto *const relay = new QProcess;
    auto *const application = new QProcess;
    relay->setProgram(QCoreApplication::applicationFilePath());
    relay->setArguments({ QStringLiteral("__relay"), log });
    relay->setStandardOutputFile(QProcess::nullDevice());
    relay->setStandardErrorFile(QProcess::nullDevice());
    startInOwnGroup(*relay); // not stopped with the application (D5)
    application->setProgram(programFor(command.first(), project.root, env));
    application->setArguments(command.mid(1));
    application->setWorkingDirectory(project.root);
    application->setProcessEnvironment(env);
    application->setStandardInputFile(QProcess::nullDevice());
    application->setProcessChannelMode(QProcess::MergedChannels);
    application->setStandardOutputProcess(relay);
    startInOwnGroup(*application);
    const StdHandlesNotInherited notInherited;
    relay->start();
    if (!relay->waitForStarted(-1)) {
        fail(QStringLiteral("cannot start sonde's relay for the application's output: %1")
                     .arg(relay->errorString()),
             1);
    }
    writePidTo(relayPidFile(project), relay->processId());
    application->start();
    if (!application->waitForStarted(-1)) {
        fail(QStringLiteral("cannot start %1: %2")
                     .arg(config.value(QStringLiteral("run")).toArray().first().toString(),
                          application->errorString()),
             1);
    }
    return application;
}

/// @brief "readyTimeout": how long to wait for the application to listen, in seconds.
double readyTimeout(const QJsonObject &config)
{
    const QJsonValue value = config.value(QStringLiteral("readyTimeout"));
    if (value.isUndefined())
        return 30;
    bool ok = value.isDouble();
    double seconds = value.toDouble();
    if (value.isString())
        seconds = value.toString().trimmed().toDouble(&ok);
    if (!ok)
        fail(QStringLiteral("\"readyTimeout\": %1 is not a number").arg(pyRepr(value)));
    return seconds; // configError() checked its range
}

} // namespace

QString tail(const QString &path, int lines)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return { };
    QString text = QString::fromUtf8(f.readAll());
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    text.replace(u'\r', u'\n');
    QStringList all;
    qsizetype at = 0;
    while (at < text.size()) {
        const qsizetype end = text.indexOf(u'\n', at);
        const qsizetype next = end < 0 ? text.size() : end + 1;
        all.append(text.mid(at, next - at));
        at = next;
    }
    // Python's all[-lines:].
    const qsizetype size = all.size();
    qsizetype from = 0;
    if (lines > 0) {
        from = qMax<qsizetype>(0, size - lines);
    } else if (lines < 0) {
        from = qMin<qsizetype>(size, -qsizetype{ lines });
    }
    return all.mid(from).join(QString());
}

QStringList runCommand(const QJsonObject &config, const QString &root)
{
    QStringList command;
    for (const auto &a : config.value(QStringLiteral("run")).toArray())
        command.append(a.toString());
    const QString found = resolveProgram(command.first(), root);
    if (found.endsWith(QLatin1StringView(".app")) && QFileInfo(found).isDir()) {
        command.first() = bundleBinary(found);
    } else if (found.endsWith(QLatin1StringView(".exe"))
               && !command.first().endsWith(QLatin1StringView(".exe"))) {
        command.first() = found; // Windows, with .exe left out of "run"
    }
    return command;
}

namespace {

/// @brief Fails if another application of @p project's "apps" would listen where @p ends
///        does: on its local socket, or on its fixed port. {instance} comes from the
///        executable alone, which two applications may share (design 0159).
void refuseSharedEndpoint(const Project &project, const Endpoints &ends)
{
    if (project.app.isEmpty())
        return;
    for (const QString &name : appNames(project)) {
        if (name == project.app)
            continue;
        Project other = project;
        other.app = name;
        std::optional<Endpoints> theirs;
        try {
            theirs.emplace(loadConfig(other), project.root);
        } catch (const Exit &) {
            continue; // one that can't be set up yet, such as one not built, takes nothing
        }
        QString shared;
        if (!ends.local().isEmpty() && ends.local() == theirs->local()) {
            shared = QStringLiteral("the local socket ") + ends.local();
        } else if (ends.port() != 0 && !ends.portRange() && !theirs->portRange()
                   && ends.port() == theirs->port()) {
            shared = QStringLiteral("port %1").arg(ends.port());
        }
        if (shared.isEmpty())
            continue;
        const bool sameExecutable = ends.executable() && ends.executable() == theirs->executable();
        fail(QStringLiteral("applications '%1' and '%2' would both listen on %3%4: give each its "
                            "own \"local\" or \"http\" under \"apps\"")
                     .arg(project.app, name, shared,
                          sameExecutable ? QStringLiteral(" ({instance} comes from the "
                                                          "executable, which they share)")
                                         : QString()));
    }
}

} // namespace

void start(const QJsonObject &config, const Project &project, bool build, const QStringList &extra)
{
    project.makeState();
    // The images belong to the run that made them (design 0067).
    removeDirectory(project.images());
    if (build)
        Cli::build(config, project);
    // After the build, which may have made the executable {instance} comes from.
    refuseSharedEndpoint(project, Endpoints(config, project.root));
    // Replacing a running copy is what start is for (a script's start(), --bisect), but say
    // so: an agent that started it earlier may still be using it.
    if (const std::optional<qint64> earlier = stop(project, true))
        print(QStringLiteral("stopped pid %1, the copy started earlier").arg(*earlier));
    Endpoints ends(config, project.root); // after the build, which may have made the executable
    // Before it fails in another checkout, where {instance} is longer (design 0191).
    if (const QString warning = ends.lengthWarning(); !warning.isEmpty())
        printError(warning);
    if (const QStringList taken = alreadyAnswering(ends); !taken.isEmpty()) {
        const QString holder = whoHolds(ends);
        print(QStringLiteral("something else is already listening on %1: %2")
                      .arg(taken.join(QStringLiteral(" and ")),
                           holder.isEmpty() ? QStringLiteral("perhaps a copy started from your "
                                                             "IDE. Stop it first, or use another "
                                                             "name or port.")
                                            : holder));
        exitWith(1);
    }

    const double timeout = readyTimeout(config);
    const QString log = appLog(project);
    const QStringList command = runCommand(config, project.root) + extra;
    QProcess *process = startApplication(config, project, log, command);
    const qint64 pid = process->processId();
    writePid(project, pid, extra);
    // With arguments of its own, the whole command: what this copy was started with.
    print(extra.isEmpty() ? QStringLiteral("started pid %1").arg(pid)
                          : QStringLiteral("started pid %1: %2").arg(pid).arg(shellText(command)));

    const QDeadlineTimer deadline(static_cast<qint64>(timeout * 1000));
    while (!deadline.hasExpired()) {
        if (process->waitForFinished(0) || process->state() == QProcess::NotRunning) {
            finishRelay(project, false); // its last lines are the ones that say why
            print(QStringLiteral("the application exited with status %1; last lines of %2:")
                          .arg(exitStatusOf(*process))
                          .arg(relativePath(log)));
            write(tail(log, 30));
            exitWith(1);
        }
        if (const QStringList errors = listenErrors(project); !errors.isEmpty()) {
            print(QStringLiteral("the application is running, but Sonde could not listen:\n")
                  + errors.join(u'\n'));
            exitWith(1);
        }
        const bool local = ends.local().isEmpty() || localSocketReady(ends.local());
        if (local && (!ends.port() || ends.learnPort(pid))) {
            ends.write(project.endpointFile());
            print(QStringLiteral("ready: ") + ends.describe().join(QStringLiteral(", ")));
            return;
        }
        // Its local socket answers, but without app_info it can't say which port of the
        // range it took (design 0156): ready on the socket alone.
        if (local && !ends.local().isEmpty() && ends.withoutAppInfo()) {
            ends.write(project.endpointFile());
            print(QStringLiteral("ready: local socket ") + ends.local());
            print(QStringLiteral("Its Sonde has no app_info (built with an older Sonde and no "
                                 "Sonde::Gui), so sonde can't learn which port of %1 it took. "
                                 "Give \"http\" a fixed port, or build it with a newer Sonde.")
                          .arg(QStringLiteral("{instance}")));
            return;
        }
        process->waitForFinished(kCheckIntervalMs);
    }
    QString hint;
    if (!ends.instance().isEmpty()) {
        hint = QStringLiteral(" If it computed another instance key than %1, \"executable\" may "
                              "not be the application's path; app_info shows the one it uses.")
                       .arg(ends.instance());
    }
    if (ends.withoutAppInfo()) {
        hint += QStringLiteral(" A Sonde application answered on the range's ports, but without "
                               "app_info (built with an older Sonde and no Sonde::Gui), so sonde "
                               "can't tell whether it is this copy: give \"http\" a fixed port, "
                               "or a \"local\" name, or build it with a newer Sonde.");
    }
    const QJsonValue given = config.value(QStringLiteral("readyTimeout"));
    print(QStringLiteral(
                  "not listening on %1 after %2 s (does it call listenFromEnvironment()?).%3 "
                  "Last lines of %4:")
                  .arg(ends.describe().join(QStringLiteral(", ")),
                       given.isUndefined() ? QStringLiteral("30") : pyStr(given), hint,
                       relativePath(log)));
    write(tail(log, 30));
    exitWith(1);
}

namespace {

/// @brief After `sonde stop`: removes the record beside the project's own socket if the
///        process that listened there is gone. clearMarkersOf() doesn't find it when the
///        socket isn't in the temporary directory, or when the command `sonde` started was a
///        wrapper with the application as its child, which may end a little after it.
/// @param stopped The process that was stopped.
void clearOwnMarker(const Project &project, qint64 stopped)
{
    const Endpoints ends(loadConfig(project), project.root);
    if (ends.local().isEmpty())
        return;
    const QString socket = CrashReport::socketPathOf(ends.local());
    const qint64 marked = LocalName::markedPid(socket);
    if (marked <= 0)
        return;
    for (int i = 0; marked != stopped && processAlive(marked); ++i) {
        if (i == kStopChecks / 5)
            return; // another copy's, which wasn't stopped
        QThread::msleep(kCheckIntervalMs);
    }
    LocalName::clearMarker(socket, marked);
}

} // namespace

std::optional<qint64> stop(const Project &project, bool quiet)
{
    const std::optional<qint64> pid = readPid(project);
    QFile::remove(pidFile(project));
    if (!pid) {
        if (!quiet)
            print(QStringLiteral("not running"));
        return std::nullopt;
    }
    signalGroup(*pid, false);
    for (int i = 0; i < kStopChecks; ++i) {
        if (!processAlive(*pid)) {
            LocalName::clearMarkersOf(*pid); // stopped, not crashed (design 0139)
            clearOwnMarker(project, *pid);
            finishRelay(project, false); // its last lines, before the log is read or emptied
            if (!quiet)
                print(QStringLiteral("stopped pid %1").arg(*pid));
            return pid;
        }
        QThread::msleep(kCheckIntervalMs);
    }
    signalGroup(*pid, true);
    LocalName::clearMarkersOf(*pid);
    clearOwnMarker(project, *pid);
    finishRelay(project, false);
    print(QStringLiteral("stopped pid %1 (killed after 5 s)").arg(*pid));
    return pid;
}

/// @brief Who holds the local socket name of @p ends, whether it answers, and a copy that
///        couldn't listen on it (design 0105): lines for `sonde status`. Nothing about the
///        holder when it is @p started, the copy `sonde` started, and answers: the first
///        line has said so.
QStringList socketReport(const Endpoints &ends, std::optional<qint64> started)
{
    const QString name = ends.local();
    if (name.isEmpty())
        return { };
    const QString quoted = u'\'' + name + u'\'';
    QStringList lines;
    QLocalSocket socket;
    socket.connectToServer(name);
    if (socket.waitForConnected(kLocalConnectTimeoutMs)) {
        const qint64 holder = LocalName::listenerOf(socket.socketDescriptor());
        socket.abort();
        const QString who =
                holder > 0 ? LocalName::describe(holder) : QStringLiteral("another process");
        const AppInfoReply reply = askAppInfoOverSocket(name);
        const bool answers = reply.info && !reply.info->isEmpty();
        if (reply.answered && !reply.info) {
            lines << QStringLiteral("local socket %1: held by %2, which answers, but has no "
                                    "app_info: built with an older Sonde and no Sonde::Gui")
                             .arg(quoted, who);
        } else if (!answers) {
            lines << QStringLiteral("local socket %1: held by %2, which doesn't answer: it may be "
                                    "stopped in a debugger, paused, hung or busy")
                             .arg(quoted, who);
        } else if (!started || holder != *started) {
            lines << QStringLiteral("local socket %1: held by %2, which answers").arg(quoted, who);
        }
    } else {
        lines << QStringLiteral("local socket %1: nothing listens on it").arg(quoted);
        if (const QString ended = CrashReport::endedNote(name); !ended.isEmpty())
            lines << ended;
    }
    if (const auto refusal = LocalName::readRefusal(name))
        lines << LocalName::refusalSentence(*refusal, quoted);
    return lines;
}

namespace {

/// @brief How the log of the application `sonde start` started ends, if it ended without
///        shutting Sonde down (design 0139); else nothing.
QStringList crashLogLines(const Endpoints &ends, const Project &project)
{
    if (ends.local().isEmpty() || readPid(project))
        return { };
    const qint64 marked = LocalName::markedPid(CrashReport::socketPathOf(ends.local()));
    QFile started(pidFile(project));
    if (marked <= 0 || LocalName::isAlive(marked) || !started.open(QIODevice::ReadOnly)
        || QJsonDocument::fromJson(started.readAll())
                        .object()
                        .value(QStringLiteral("pid"))
                        .toInteger()
                != marked) {
        return { };
    }
    QStringList lines{ QStringLiteral("The end of its log (sonde log):") };
    QString end = tail(appLog(project), kCrashLogLines);
    if (end.endsWith(QLatin1Char('\n')))
        end.chop(1);
    lines << end.split(QLatin1Char('\n'));
    return lines;
}

/// @brief Whether "inject" put Sonde in, or the application has its own (design 0117); else
///        nothing.
QStringList injectLines(const QJsonObject &config, const Endpoints &ends)
{
    const QJsonValue inject = config.value(QStringLiteral("inject"));
    if (!(inject.isString() || inject.toBool()) || ends.local().isEmpty())
        return { };
    const std::optional<QJsonObject> info = appInfoOverSocket(ends.local());
    if (!info || info->isEmpty())
        return { };
    return { info->value(QStringLiteral("injected")).toBool()
                     ? QStringLiteral("Sonde injected (\"inject\")")
                     : QStringLiteral("not injected: the application embeds Sonde, and its "
                                      "own server answers") };
}

/// @brief A line saying the copy that answers on @p ends waits for an answer in a modal
///        window (design 0193); else nothing.
QStringList modalLines(const Endpoints &ends)
{
    AppInfoReply reply;
    if (!ends.local().isEmpty())
        reply = askAppInfoOverSocket(ends.local());
    if ((!reply.info || reply.info->isEmpty()) && ends.port())
        reply = askAppInfoOverHttp(ends.port());
    if (!reply.info)
        return { };
    const QJsonObject modal = reply.info->value(QStringLiteral("modalWindow")).toObject();
    if (modal.isEmpty())
        return { };
    const QString title = modal.value(QStringLiteral("title")).toString();
    return { QStringLiteral("waiting for an answer in a modal window: %1%2")
                     .arg(modal.value(QStringLiteral("window")).toString(),
                          title.isEmpty() ? QString() : QStringLiteral(" \"%1\"").arg(title)) };
}

} // namespace

void status(const QJsonObject &config, const Project &project, const QString &name)
{
    Endpoints ends(config, project.root);
    QStringList lines;
    if (const std::optional<qint64> pid = readPid(project)) {
        ends.learnPort(pid);
        lines << QStringLiteral("running, pid %1: %2")
                         .arg(*pid)
                         .arg(ends.describe().join(QStringLiteral(", ")));
        if (const QStringList args = recordedArgs(project); !args.isEmpty())
            lines << QStringLiteral("started with: ") + shellText(args);
    } else {
        lines << QStringLiteral("not running (as far as sonde knows; a copy started elsewhere, "
                                "e.g. by your IDE, isn't tracked)");
    }
    lines << socketReport(ends, readPid(project));
    lines << modalLines(ends);
    lines << crashLogLines(ends, project);
    lines << injectLines(config, ends);
    // With several applications, each one's lines start with its name (design 0159).
    for (qsizetype i = 0; i < lines.size(); ++i) {
        if (name.isEmpty()) {
            print(lines.at(i));
        } else {
            print((i == 0 ? name + QStringLiteral(": ") : QStringLiteral("  ")) + lines.at(i));
        }
    }
}

void showLog(const Project &project, int lines)
{
    write(tail(appLog(project), lines));
}

namespace {

/// @brief Whether something answers on @p project's endpoints, as a copy an IDE runs does.
///        A configuration whose endpoints can't be read answers nothing: the command that
///        reads it says why.
bool answersElsewhere(const Project &project)
{
    try {
        return !alreadyAnswering(Endpoints(loadConfig(project), project.root)).isEmpty();
    } catch (const Exit &) {
        return false;
    }
}

} // namespace

QString runningApp(const Project &project, bool newestLog)
{
    const QStringList names = appNames(project);
    const auto as = [&project](const QString &name) {
        Project p = project;
        p.app = name;
        return p;
    };
    QStringList running;
    for (const QString &name : names) {
        if (readPid(as(name)))
            running << name;
    }
    const QString &fallback = names.first();
    if (running.contains(fallback))
        return fallback;
    // A default that sonde didn't start, such as one an IDE runs, still answers on its
    // endpoint: as before, the command goes there.
    if (!running.isEmpty() && answersElsewhere(as(fallback)))
        return fallback;
    if (running.size() == 1) {
        printError(QStringLiteral("sonde: %1, the only application running (--app picks "
                                  "another)")
                           .arg(running.first()));
        return running.first();
    }
    if (running.size() > 1) {
        fail(QStringLiteral("%1, the default application, isn't running, and several others "
                            "are: %2. Give --app NAME")
                     .arg(fallback, running.join(QStringLiteral(", "))));
    }
    if (!newestLog)
        return fallback;
    QString newest = fallback;
    QDateTime newestTime = QFileInfo(appLog(as(fallback))).lastModified();
    for (const QString &name : names) {
        const QDateTime written = QFileInfo(appLog(as(name))).lastModified();
        if (written.isValid() && (!newestTime.isValid() || written > newestTime)) {
            newest = name;
            newestTime = written;
        }
    }
    if (newest != fallback) {
        printError(QStringLiteral("sonde: %1's log, the newest (--app picks another)").arg(newest));
    }
    return newest;
}

} // namespace Sonde::Cli
