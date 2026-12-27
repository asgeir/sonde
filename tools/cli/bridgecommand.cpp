/// @file bridgecommand.cpp
/// @brief `sonde bridge`: an MCP client's stdio connection to this checkout's application, or
///        to one in a container (`--docker`).

#include "bridgecommand.h"

#include "commands.h"

#include "arguments.h"
#include "bridge.h"
#include "common.h"
#include "endpoints.h"
#include "project.h"
#include "replaceprocess.h"

#include <QtCore/QDir>
#include <QtCore/QProcess>
#include <QtCore/QRegularExpression>
#include <QtCore/QStandardPaths>
#include <QtCore/QThread>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <optional>

namespace Sonde::Cli {

namespace {

/// @brief How often to look again for a container while waiting for one, in milliseconds.
constexpr qint64 kContainerPollMs = 1000;

/// @brief The IDs of the running containers that pass docker ps filter @p filter (all of
///        them if it is empty).
QStringList dockerPs(const QString &filter)
{
    QStringList args{ QStringLiteral("ps"), QStringLiteral("-q") };
    if (!filter.isEmpty())
        args << QStringLiteral("--filter") << filter;
    QProcess docker;
    docker.start(QStringLiteral("docker"), args);
    docker.waitForFinished(-1);
    return QString::fromLocal8Bit(docker.readAllStandardOutput())
            .split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
}

/// @brief Whether a local socket @p socket exists in container @p id, where the application
///        would create it: as given if it is a path, else in the container's temporary
///        directory, as QLocalServer does.
bool hasSocket(const QString &id, const QString &socket)
{
    QProcess docker;
    docker.start(QStringLiteral("docker"),
                 { QStringLiteral("exec"), id, QStringLiteral("sh"), QStringLiteral("-c"),
                   QStringLiteral("case \"$1\" in /*) p=\"$1\" ;; *) p=\"${TMPDIR:-/tmp}/$1\" ;; "
                                  "esac; test -S \"$p\""),
                   QStringLiteral("sh"), socket });
    docker.waitForFinished(-1);
    return docker.exitStatus() == QProcess::NormalExit && docker.exitCode() == 0;
}

/// @brief The running containers that @p target names: "auto" (those where @p socket
///        exists), a docker ps filter (anything with '=', such as label=KEY=VALUE or
///        ancestor=IMAGE), or a name or an id.
QStringList findContainers(const QString &target, const QString &socket)
{
    if (target == QLatin1StringView("auto")) {
        QStringList found;
        for (const QString &id : dockerPs({ })) {
            if (hasSocket(id, socket))
                found << id;
        }
        return found;
    }
    if (target.contains(u'='))
        return dockerPs(target);
    if (QStringList byName = dockerPs(QStringLiteral("name=^/%1$").arg(target)); !byName.isEmpty())
        return byName;
    return dockerPs(QStringLiteral("id=") + target).isEmpty() ? QStringList()
                                                              : QStringList{ target };
}

/// @brief The seconds in option @p name's value @p text (see Bridge::holdSeconds()); exits
///        with status 2 if it isn't a number from 0 to 3600.
int secondsOption(const QString &name, const QString &text)
{
    const std::optional<int> seconds = Bridge::holdSeconds(text);
    if (!seconds) {
        printError(
                QStringLiteral("sonde-bridge: %1 needs a number of seconds (0 to 3600)").arg(name));
        exitWith(2);
    }
    return *seconds;
}

/// @brief The value of --profile, @p text, checked (design 0081); exits with status 2 if it
///        isn't a profile's name.
QString profileOption(const QString &text)
{
    if (!text.isEmpty() && !Bridge::isProfileName(text)) {
        printError(QStringLiteral("sonde-bridge: --profile is monitor, observe or full"));
        exitWith(2);
    }
    return text;
}

/// @brief Seconds the sonde-bridge inside a container waits before answering the client
///        itself: never, in practice, since the relay outside does (design 0051).
constexpr int kInsideAnswerAfterSeconds = 3600;

/// @brief Relays the MCP client to `docker exec -i <container> sonde-bridge --reconnect
///        <socket>` in the running container that @p target matches (design 0051): it
///        answers the client while there is no container, and finds the container again when
///        it restarts. Waits for the first one up to @p timeout seconds (0: for ever), as
///        @p user if not empty, holding requests @p hold seconds (empty: the default).
[[noreturn]] void dockerBridge(const QString &target, const QString &socket, const QString &user,
                               int timeout, const QString &hold, const QString &answerAfter,
                               const QString &profile, Bridge::Extension *extension)
{
    if (QStandardPaths::findExecutable(QStringLiteral("docker")).isEmpty())
        fail(QStringLiteral("docker is not on PATH"), 1);
    Bridge::RetryPolicy policy;
    policy.retry = true;
    policy.reconnect = true;
    policy.seconds = timeout; // the first wait only; afterwards for as long as the client is there
    policy.profile = profileOption(profile); // narrowed outside: the bridge inside lists all
    if (!hold.isEmpty()) {
        policy.holdSeconds = secondsOption(QStringLiteral("--hold"), hold);
        policy.holdGiven = true;
    }
    if (!answerAfter.isEmpty())
        policy.answerAfterSeconds = secondsOption(QStringLiteral("--answer-after"), answerAfter);
    const QString what = target == QLatin1StringView("auto")
            ? QStringLiteral("a container with the socket '%1'").arg(socket)
            : QStringLiteral("a container matching '%1'").arg(target);
    const int holdInside = policy.holdSeconds;
    const auto find = [=] {
        Bridge::FoundCommand found;
        found.name = what;
        const QStringList ids = findContainers(target, socket);
        if (ids.isEmpty()) {
            found.why = QStringLiteral("none is running");
            return found;
        }
        // With "auto", several containers with the socket: which one is meant can't be told.
        if (target == QLatin1StringView("auto") && ids.size() > 1) {
            found.why = QStringLiteral("%1 running containers have the socket '%2' (%3); name "
                                       "one, or give a filter such as ancestor=IMAGE or "
                                       "label=KEY=VALUE")
                                .arg(ids.size())
                                .arg(socket, ids.join(QStringLiteral(", ")));
            found.fatal = true;
            return found;
        }
        found.name = QStringLiteral("%1 in container %2").arg(socket, ids.first().left(12));
        found.command = { QStringLiteral("docker"), QStringLiteral("exec"), QStringLiteral("-i") };
        if (!user.isEmpty())
            found.command << QStringLiteral("--user") << user;
        found.command << ids.first() << QStringLiteral("sonde-bridge")
                      << QStringLiteral("--reconnect") << QStringLiteral("--hold")
                      << QString::number(holdInside) << QStringLiteral("--answer-after")
                      << QString::number(kInsideAnswerAfterSeconds) << socket;
        return found;
    };
    const int status = Bridge::run(find, policy, extension);
    static_cast<void>(std::fflush(stdout));
    std::_Exit(status); // the thread reading stdin may still be blocked
}

/// @brief Runs the bridge on this checkout's socket, @p local, holding requests @p hold
///        seconds (empty: the default) while the application is away, and answering
///        initialize itself after @p answerAfter seconds (empty: the default) while it
///        isn't there yet: the program in "bridge", if set, otherwise in this process.
[[noreturn]] void runBridge(const QJsonObject &config, const Project &project, const QString &local,
                            const QString &hold, const QString &answerAfter, const QString &profile,
                            Bridge::Extension *extension)
{
    // A bridge program of the project's own can't run an extension: it is only a bridge.
    const QJsonValue program = config.value(QStringLiteral("bridge"));
    if (!extension && program.isString() && !program.toString().isEmpty()) {
        QStringList args{ QStringLiteral("--reconnect") };
        if (!hold.isEmpty())
            args << QStringLiteral("--hold") << hold;
        if (!answerAfter.isEmpty())
            args << QStringLiteral("--answer-after") << answerAfter;
        if (!profileOption(profile).isEmpty())
            args << QStringLiteral("--profile") << profile;
        replaceProcess(QDir(project.root).filePath(program.toString()), args << local);
    }
    Bridge::RetryPolicy policy;
    policy.retry = true;
    policy.reconnect = true;
    policy.profile = profileOption(profile);
    if (!hold.isEmpty()) {
        policy.holdSeconds = secondsOption(QStringLiteral("--hold"), hold);
        policy.holdGiven = true;
    }
    if (!answerAfter.isEmpty())
        policy.answerAfterSeconds = secondsOption(QStringLiteral("--answer-after"), answerAfter);
    const int status = Bridge::run(local, policy, extension);
    static_cast<void>(std::fflush(stdout));
    std::_Exit(status); // the thread reading stdin may still be blocked
}

} // namespace

QString waitForContainer(const QString &target, const QString &socket,
                         const QDeadlineTimer &deadline)
{
    if (QStandardPaths::findExecutable(QStringLiteral("docker")).isEmpty())
        fail(QStringLiteral("docker is not on PATH"), 1);
    const QString what = target == QLatin1StringView("auto")
            ? QStringLiteral("with the socket '%1'").arg(socket)
            : QStringLiteral("matching '%1'").arg(target);
    bool announced = false;
    QStringList found;
    while ((found = findContainers(target, socket)).isEmpty()) {
        if (deadline.hasExpired())
            fail(QStringLiteral("no running container %1").arg(what), 1);
        if (!announced) {
            printError(QStringLiteral("sonde: waiting for a running container %1").arg(what));
            announced = true;
        }
        QThread::msleep(static_cast<unsigned long>(
                deadline.isForever()
                        ? kContainerPollMs
                        : std::clamp<qint64>(deadline.remainingTime(), 0, kContainerPollMs)));
    }
    // With "auto", several containers with the socket is an error: which one is meant can't
    // be told.
    if (target == QLatin1StringView("auto") && found.size() > 1) {
        fail(QStringLiteral("%1 running containers have the socket '%2' (%3); name one, or "
                            "give a filter such as ancestor=IMAGE or label=KEY=VALUE")
                     .arg(found.size())
                     .arg(socket, found.join(QStringLiteral(", "))),
             1);
    }
    return found.first();
}

void bridgeCommand(const Options &options, const QStringList &rest, Bridge::Extension *extension)
{
    const Arguments arguments = parseArguments(command(QStringLiteral("bridge"))->spec, rest);
    QString docker = arguments.values.value(QStringLiteral("--docker"));
    QString socket = arguments.positionals.value(0);
    QString user = arguments.values.value(QStringLiteral("--user"));
    if (docker.isEmpty() && options.docker) {
        // `sonde --docker CONTAINER [SOCKET] bridge`, and `sonde view --docker ...`, whose
        // options sonde-viewer takes before the command's own.
        docker = *options.docker;
        if (socket.isEmpty())
            socket = options.dockerSocket;
        if (user.isEmpty())
            user = options.user;
    }
    if (!docker.isEmpty()) {
        if (socket.isEmpty()) {
            const Project project = findProject(options.config, options.app);
            const Endpoints ends(loadConfig(project), project.root);
            if (ends.local().isEmpty())
                fail(QStringLiteral("give the socket name, or set \"local\" in the configuration"));
            socket = ends.local();
        }
        dockerBridge(docker, socket, user,
                     arguments.values.value(QStringLiteral("--timeout"), QStringLiteral("0"))
                             .trimmed()
                             .toInt(),
                     arguments.values.value(QStringLiteral("--hold")),
                     arguments.values.value(QStringLiteral("--answer-after")),
                     arguments.values.value(QStringLiteral("--profile")), extension);
    }
    if (options.local) {
        // `sonde --local NAME bridge`: that socket, with no project.
        runBridge({ }, Project(), *options.local, arguments.values.value(QStringLiteral("--hold")),
                  arguments.values.value(QStringLiteral("--answer-after")),
                  arguments.values.value(QStringLiteral("--profile")), extension);
    }
    const Project project = findProject(options.config, options.app);
    const QJsonObject config = loadConfig(project);
    Endpoints ends(config, project.root);
    if (ends.local().isEmpty()) {
        fail(QStringLiteral(
                "`sonde bridge` needs \"local\": the bridge talks to the local socket"));
    }
    if (ends.portRange())
        ends.learnPort(); // if a copy is running, endpoint.json gets its port
    project.makeState();
    ends.write(project.endpointFile());
    runBridge(config, project, ends.local(), arguments.values.value(QStringLiteral("--hold")),
              arguments.values.value(QStringLiteral("--answer-after")),
              arguments.values.value(QStringLiteral("--profile")), extension);
}

} // namespace Sonde::Cli
