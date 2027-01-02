/// @file client.cpp
/// @brief Calling tools from the command line over HTTP (was mcpcall.py), or over a local
///        socket or a container's sonde-bridge (design 0047).

#include "client.h"

#include "bridge.h"
#include "commands.h"
#include "crashreport_p.h"
#include "common.h"
#include "describe.h"
#include "endpoints.h"
#include "project.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QThread>
#include <QtCore/QTime>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QRandomGenerator>
#include <QtCore/QRegularExpression>
#include <QtNetwork/QHostAddress>

#include <algorithm>
#include <chrono>
#include <functional>
#include <optional>
#include <limits>
#include <utility>

#ifdef Q_OS_UNIX
#  include <unistd.h>
#endif

namespace Sonde::Cli {

namespace {

/// @brief The server `sonde` calls when nothing else names one.
constexpr QLatin1StringView kDefaultUrl{ "http://127.0.0.1:8765/mcp" };

/// @brief How often to try the URL again while waiting for it (--wait), in milliseconds.
constexpr unsigned long kRetryIntervalMs = 500;

/// @brief Whether @p word is one of `sonde`'s commands, the hidden ones included.
bool isCommand(const QString &word)
{
    if (word == QLatin1StringView("help") || word == QLatin1StringView("__complete")
        || word == QLatin1StringView("__man")) {
        return true;
    }
    const CommandDoc *c = command(word);
    return c != nullptr && !c->name.startsWith(u'-');
}

/// @brief Whether @p word, after `--docker CONTAINER`, is the SOCKET rather than the command:
///        not an option or a command, and without an underscore (a tool's name has one)
///        unless a command or a tool's name, @p next, follows it.
bool isDockerSocket(const QString &word, const std::optional<QString> &next)
{
    // A JSON argument isn't a socket: options may come after the command (design 0067).
    if (word.startsWith(u'-') || word.startsWith(u'{') || word.startsWith(u'[') || isCommand(word))
        return false;
    if (!word.contains(u'_'))
        return true;
    return next && !next->startsWith(u'-') && (isCommand(*next) || next->contains(u'_'));
}

/// @brief An id for a request: unique among the requests in flight on the session, which
///        every `sonde` of a checkout shares, so a call made while another runs (app_status
///        while a call hangs) isn't taken for it and refused.
int requestId()
{
    return QRandomGenerator::global()->bounded(1, std::numeric_limits<int>::max());
}

/// @brief A JSON-RPC request.
QJsonObject rpc(int id, const QString &method, const QJsonObject &params)
{
    return { { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
             { QStringLiteral("id"), id },
             { QStringLiteral("method"), method },
             { QStringLiteral("params"), params } };
}

/// @brief Whether @p url is on this machine: a loopback address, or localhost.
bool onThisMachine(const QUrl &url)
{
    const QString host = url.host();
    return host.compare(QLatin1StringView("localhost"), Qt::CaseInsensitive) == 0
            || QHostAddress(host).isLoopback();
}

/// @brief What endpoint.json says about this checkout's copy (designs 0069, 0109).
struct EndpointRecord
{
    QString url; ///< Its URL, or empty.
    QString local; ///< Its local socket, or empty.
    std::optional<QString> executable; ///< Its executable, if the file names one.
    QString path; ///< The file, as messages show it.
};

/// @brief The "url", "local" and "executable" in the endpoint.json of the project
///        @p explicitConfig names, or the one here or above (design 0069): `sonde` writes
///        it with this checkout's endpoints, so with several checkouts each reaches its own
///        copy. Nothing if there is no project, or no file with a URL or a socket (0109).
///        Fails for a file another user owns, or one with a URL that isn't on this machine:
///        `sonde` writes neither, and SONDE_TOKEN goes to that URL.
std::optional<EndpointRecord> endpointRecord(const QString &explicitConfig, const QString &app)
{
    const std::optional<Project> project = projectHere(explicitConfig, app);
    if (!project)
        return std::nullopt;
    const QString path = project->endpointFile();
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return std::nullopt;
    const QString shown = nativePath(QDir::current().relativeFilePath(path));
#ifdef Q_OS_UNIX
    if (QFileInfo(f).ownerId() != ::geteuid()) {
        fail(QStringLiteral("%1 belongs to another user: sonde writes it for you alone. "
                            "Delete the file, or give --url.")
                     .arg(shown));
    }
#endif
    const QJsonObject record = QJsonDocument::fromJson(f.readAll()).object();
    const QString url = record.value(QStringLiteral("url")).toString();
    const QString local = record.value(QStringLiteral("local")).toString();
    if (url.isEmpty() && local.isEmpty())
        return std::nullopt;
    if (!url.isEmpty() && !onThisMachine(QUrl(url))) {
        fail(QStringLiteral("%1 names %2, which isn't on this machine: sonde writes only "
                            "127.0.0.1 there. Delete the file, or give --url.")
                     .arg(shown, url));
    }
    const QJsonValue executable = record.value(QStringLiteral("executable"));
    return EndpointRecord{ url, local,
                           executable.isString() ? std::optional(executable.toString())
                                                 : std::nullopt,
                           shown };
}

/// @brief Why @p error ended a call to the application that also listens on the local socket
///        @p local (empty if it doesn't), as a line of its own: that it crashed, or was stopped
///        (design 0153). Empty if nothing says.
QString whyCutOff(QNetworkReply::NetworkError error, const QString &local)
{
    if (error != QNetworkReply::RemoteHostClosedError || local.isEmpty())
        return { };
    const QString why = CrashReport::cutOff(local, -1).text;
    return why.isEmpty() ? QString() : u'\n' + why;
}

} // namespace

QString freeImagePath(const QString &dir, const QString &ext)
{
    static const QRegularExpression name(QStringLiteral(R"(^sonde-(\d+)\.\w+$)"));
    const QDir directory(dir.isEmpty() ? QStringLiteral(".") : dir);
    int highest = 0;
    const QStringList files = directory.entryList({ QStringLiteral("sonde-*") }, QDir::Files);
    for (const QString &file : files) {
        if (const auto m = name.match(file); m.hasMatch())
            highest = qMax(highest, m.captured(1).toInt());
    }
    const QString file = QStringLiteral("sonde-%1.%2").arg(highest + 1).arg(ext);
    return dir.isEmpty() ? file : directory.filePath(file);
}

QString shownPath(const QString &path)
{
    if (QDir::isRelativePath(path) && !path.startsWith(QLatin1StringView("..")))
        return path;
    const QString relative = QDir::current().relativeFilePath(QFileInfo(path).absoluteFilePath());
    return relative.startsWith(QLatin1StringView("..")) ? QFileInfo(path).absoluteFilePath()
                                                        : relative;
}

namespace {

/// @brief saveToolOutput(), with the directory for images from @p imageDir, asked only
///        if the result has an image to save there.
ToolOutput saveToolOutputTo(const QJsonObject &result, const QString &image,
                            const std::function<QString()> &imageDir)
{
    std::optional<QString> dir;
    ToolOutput out;
    QStringList texts;
    for (const auto &v : result.value(QStringLiteral("content")).toArray()) {
        const QJsonObject block = v.toObject();
        const QString type = block.value(QStringLiteral("type")).toString();
        if (type == QLatin1StringView("text")) {
            const QString text = block.value(QStringLiteral("text")).toString();
            out.lines << text;
            texts << text;
        } else if (type == QLatin1StringView("image")) {
            const QString ext = block.value(QStringLiteral("mimeType")).toString()
                            == QLatin1StringView("image/jpeg")
                    ? QStringLiteral("jpg")
                    : QStringLiteral("png");
            QString path = image;
            if (image.isEmpty() || !out.images.isEmpty()) {
                if (!dir)
                    dir = imageDir();
                path = freeImagePath(*dir, ext);
            }
            QFile f(path);
            if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                fail(QStringLiteral("cannot write %1: %2").arg(path, f.errorString()), 1);
            }
            f.write(QByteArray::fromBase64(
                    block.value(QStringLiteral("data")).toString().toLatin1()));
            out.images << shownPath(path);
            out.lines << QStringLiteral("[image saved to %1 at %2]")
                                 .arg(shownPath(path),
                                      QTime::currentTime().toString(
                                              QStringLiteral("HH:mm:ss.zzz")));
        }
    }
    out.text = texts.join(u'\n');
    return out;
}

} // namespace

ToolOutput saveToolOutput(const QJsonObject &result, const QString &image, const QString &imageDir)
{
    return saveToolOutputTo(result, image, [&] { return imageDir; });
}

ToolOutput saveToolOutput(const QJsonObject &result, const Options &options)
{
    return saveToolOutputTo(result, options.image, [&] { return imageDirectory(options); });
}

bool notMet(const QJsonObject &result)
{
    const QJsonValue met = result.value(QStringLiteral("structuredContent"))
                                   .toObject()
                                   .value(QStringLiteral("met"));
    return met.isBool() && !met.toBool();
}

namespace {

/// @brief Whether field @p key, @p value, of an object_invoke's reply is one its @p message
///        shows: how long the method ran (design 0178), or its value, unless it was long
///        (design 0180).
bool shownByInvoke(const QString &key, const QJsonValue &value, const QString &message)
{
    if (key == QLatin1StringView("durationMs")) {
        return value.isDouble()
                && message.contains(QStringLiteral(" in %1 ms").arg(value.toDouble(), 0, 'f', 1));
    }
    return key == QLatin1StringView("value") && message.startsWith(QLatin1StringView("Invoked "))
            && !message.contains(QLatin1StringView(" characters of JSON, in value"));
}

/// @brief Whether @p message has an input's "Logged:" block (design 0131), which says "warnings
///        first" when it moved one (tour run 17).
bool hasLoggedBlock(const QString &message)
{
    return message.contains(QLatin1StringView("\nLogged:\n"))
            || message.contains(QLatin1StringView("\nLogged, warnings first:\n"));
}

} // namespace

QJsonObject fieldsToPrint(QJsonObject fields)
{
    const QString message = fields.take(QStringLiteral("$message")).toString();
    if (message.isEmpty())
        return fields;
    // A dry run of keys, and an ambiguous shortcut, are said in full (design 0154).
    const bool dryRun = fields.value(QStringLiteral("dryRun")).toBool();
    // A state_wait for "still" says whether it was still, and after how long, in its first
    // line (design 0179).
    const bool stillWait = fields.contains(QStringLiteral("received"));
    for (auto it = fields.begin(); it != fields.end();) {
        const QJsonValue value = it.value();
        const bool empty = value.isNull() || (value.isArray() && value.toArray().isEmpty())
                || (value.isObject() && value.toObject().isEmpty())
                || (value.isString() && value.toString().isEmpty());
        // A string the message contains, or a list of strings it contains each of, such as
        // layout_explain's notes.
        const auto inMessage = [&message](const QJsonValue &v) {
            return v.isString() && message.contains(v.toString());
        };
        const QJsonArray list = value.toArray();
        const bool repeated = inMessage(value)
                || (value.isArray() && !list.isEmpty()
                    && std::all_of(list.begin(), list.end(), inMessage));
        // An input's count of changes and of objects that moved or changed size, which its
        // "Changed:" block gives (designs 0130 and 0199), and
        // of events, with where they start, which its "Logged:" block gives (design 0131).
        const bool counted = value.isDouble()
                && (((it.key() == QLatin1StringView("changes")
                      || it.key() == QLatin1StringView("geometryChanges"))
                     && (message.contains(QLatin1StringView("\nChanged:\n"))
                         || message.contains(QLatin1StringView("\nOnly sizes and positions "))
                         || message.contains(QLatin1StringView("\nNothing changed in "))
                         || message.contains(QLatin1StringView("\nNothing else changed in "))))
                    || ((it.key() == QLatin1StringView("logged")
                         || it.key() == QLatin1StringView("sinceSequence"))
                        && hasLoggedBlock(message)));
        const bool invoked = shownByInvoke(it.key(), value, message);
        // The input a state_wait for "still" received, which its "Received:" block lists (0179).
        const bool received = (it.key() == QLatin1StringView("received")
                               && message.contains(QLatin1StringView("\nReceived:\n")))
                || (stillWait
                    && (it.key() == QLatin1StringView("met")
                        || it.key() == QLatin1StringView("waitedMs")));
        const bool shortcut = dryRun || it.key() == QLatin1StringView("ambiguousShortcut");
        if (empty || repeated || counted || invoked || received || shortcut) {
            it = fields.erase(it);
        } else {
            ++it;
        }
    }
    return fields;
}

namespace {

/// @brief Prints a result's structured content @p fields: its `$message`, then the other
///        fields fieldsToPrint() keeps, as indented JSON (designs 0040 and 0106); or, with
///        @p json, as it is.
void printStructured(const QJsonObject &all, bool json)
{
    if (json) {
        print(QString::fromUtf8(QJsonDocument(all).toJson(QJsonDocument::Compact)));
        return;
    }
    const QString message = all.value(QStringLiteral("$message")).toString();
    if (!message.isEmpty())
        print(message);
    const QJsonObject fields = fieldsToPrint(all);
    if (!fields.isEmpty())
        print(QString::fromUtf8(QJsonDocument(fields).toJson(QJsonDocument::Indented)).trimmed());
}

/// @brief After a tool refused an argument that names a file for its output (in @p error,
///        its text): that is sonde's to choose, not the tool's, and how.
void hintAtImageOptions(const QString &error)
{
    static const QRegularExpression fileArgument(
            QStringLiteral("unknown argument '(path|file|filename|output|out|image)'"));
    if (fileArgument.match(error).hasMatch()) {
        printError(QStringLiteral("sonde saves a tool's images itself: --image PATH names the "
                                  "first one's file, --image-dir DIR where they go."));
    }
}

/// @brief Prints tool result @p result, with images saved to files (the first one to
///        `--image` in @p options, if given, else each to a new name in imageDirectory()),
///        each with the time it was saved,
///        so an image read later can be told from an older one. With structured content
///        (design 0040): its `$message`, then its other fields as indented JSON; or, with
///        @p json, the structured content as it is, and the image lines on stderr. A
///        result without structured content is, with @p json, `{"text": ..., "images":
///        [the files]}`, and its image lines go to stderr too. Exits
///        with 1 if it is an error, and with 4 if it says a condition was not met
///        (design 0035).
void printResult(const QJsonObject &result, const Options &options, bool json)
{
    // The directory is found, and made, only for an image (a project may be read-only).
    const ToolOutput output = saveToolOutput(result, options);
    const QJsonValue structured = result.value(QStringLiteral("structuredContent"));
    if (structured.isObject()) {
        printStructured(structured.toObject(), json);
    } else if (json) {
        // A screenshot, for example: its text and where its images went.
        print(QString::fromUtf8(
                QJsonDocument(QJsonObject{ { QStringLiteral("text"), output.text },
                                           { QStringLiteral("images"),
                                             QJsonArray::fromStringList(output.images) } })
                        .toJson(QJsonDocument::Compact)));
    } else {
        for (const QString &line : output.lines)
            print(line);
    }
    // Where the images went: on stdout for a person, or after the text above; on stderr
    // with --json, so stdout is only the JSON.
    if (structured.isObject() || json) {
        for (const QString &line : output.lines) {
            if (!line.startsWith(QLatin1StringView("[image saved")))
                continue;
            if (json) {
                printError(line);
            } else {
                print(line);
            }
        }
    }
    if (result.value(QStringLiteral("isError")).toBool()) {
        hintAtImageOptions(output.text);
        exitWith(1);
    }
    if (notMet(result))
        exitWith(4);
}

/// @brief `sonde describe`: each named tool (or every tool) in full.
void describeTools(Client &client, const QStringList &names)
{
    const QJsonArray tools = client.request(QStringLiteral("tools/list"), { })
                                     .value(QStringLiteral("tools"))
                                     .toArray();
    QStringList known;
    for (const auto &t : tools)
        known.append(t.toObject().value(QStringLiteral("name")).toString());
    QStringList unknown;
    for (const QString &n : names) {
        if (!known.contains(n))
            unknown.append(n);
    }
    if (!unknown.isEmpty()) {
        fail(QStringLiteral("no such tool: %1 (see `sonde tools`)")
                     .arg(unknown.join(QStringLiteral(", "))),
             1);
    }
    QStringList out;
    // Every tool: first what the server tells each client when it connects, which the tools'
    // descriptions take as read (object specs, waiting, checking results).
    if (names.isEmpty()) {
        const QString instructions = client.instructions().trimmed();
        if (!instructions.isEmpty()) {
            out.append(QStringLiteral("What the server tells every client when it connects:\n\n")
                       + instructions);
        }
    }
    for (const auto &t : tools) {
        const QJsonObject tool = t.toObject();
        if (names.isEmpty() || names.contains(tool.value(QStringLiteral("name")).toString()))
            out.append(describeTool(tool));
    }
    print(out.join(QStringLiteral("\n\n")));
}

} // namespace

namespace {

/// @brief Takes the option at the front of @p args into @p options. False, leaving @p args
///        as it is, if it doesn't start with one.
bool takeOneOption(QStringList &args, Options &options)
{
    static const QStringList valued{ QStringLiteral("--config"), QStringLiteral("--app"),
                                     QStringLiteral("--url"),    QStringLiteral("--token"),
                                     QStringLiteral("--image"),  QStringLiteral("--image-dir"),
                                     QStringLiteral("--local"),  QStringLiteral("--docker"),
                                     QStringLiteral("--user"),   QStringLiteral("--wait") };
    if (args.isEmpty())
        return false;
    const QString option = args.first();
    if (!valued.contains(option))
        return false;
    if (args.size() < 2)
        fail(QStringLiteral("%1 needs a value").arg(option));
    const QString value = args.at(1);
    args.remove(0, 2);
    if (option == QLatin1StringView("--config")) {
        options.config = value;
    } else if (option == QLatin1StringView("--app")) {
        options.app = value;
    } else if (option == QLatin1StringView("--url")) {
        options.url = value;
    } else if (option == QLatin1StringView("--token")) {
        options.token = value;
    } else if (option == QLatin1StringView("--image")) {
        options.image = value;
    } else if (option == QLatin1StringView("--image-dir")) {
        options.imageDir = value;
    } else if (option == QLatin1StringView("--local")) {
        options.local = value;
    } else if (option == QLatin1StringView("--docker")) {
        options.docker = value;
        if (!args.isEmpty()
            && isDockerSocket(args.first(),
                              args.size() > 1 ? std::optional(args.at(1)) : std::nullopt)) {
            options.dockerSocket = args.takeFirst();
        }
    } else if (option == QLatin1StringView("--user")) {
        options.user = value;
    } else {
        options.wait = Bridge::holdSeconds(value);
        if (!options.wait)
            fail(QStringLiteral("--wait needs a number of seconds (0 to 3600)"));
    }
    return true;
}

/// @brief The JSON object that @p words mean if each is a key=value pair, such as
///        `object=okButton x=3`, or std::nullopt. A value is read as JSON where it is
///        (a number, true, a quoted string), else as a string. `sonde call` takes one JSON
///        object; this is only for its error, to show the object to give instead.
std::optional<QJsonObject> pairsAsJson(const QStringList &words)
{
    static const QRegularExpression pair(QStringLiteral("^([A-Za-z_][A-Za-z0-9_]*)=(.*)$"),
                                         QRegularExpression::DotMatchesEverythingOption);
    QJsonObject object;
    for (const QString &word : words) {
        const QRegularExpressionMatch m = pair.match(word);
        if (!m.hasMatch())
            return std::nullopt;
        QString ignored;
        const auto value = parseJson(m.captured(2).toUtf8(), &ignored);
        object.insert(m.captured(1), value ? *value : QJsonValue(m.captured(2)));
    }
    return object;
}
} // namespace

Options takeOptions(QStringList &args, Options options)
{
    while (takeOneOption(args, options)) { }
    return options;
}

void takeOptionsAnywhere(QStringList &words, Options &options)
{
    for (qsizetype i = 0; i < words.size();) {
        QStringList tail = words.mid(i);
        if (takeOneOption(tail, options)) {
            words = words.mid(0, i) + tail;
        } else {
            ++i;
        }
    }
}

void takeOptionsBeforePositional(QStringList &args, Options &options)
{
    for (qsizetype i = 0; i < args.size();) {
        QStringList tail = args.mid(i);
        if (takeOneOption(tail, options)) {
            args = args.mid(0, i) + tail;
        } else if (args.at(i).startsWith(QLatin1StringView("--"))) {
            ++i; // a flag of the command's own, such as run's --bisect
        } else {
            return;
        }
    }
}

namespace {

/// @brief Whether the endpoint of @p options comes from an application's own state, as
///        clientFrom() finds it: not --url, --local, --docker, SONDE_URL or SONDE_LOCAL. Only
///        then may a command without --app take the running application (design 0170).
bool endpointIsAnApplications(const Options &options)
{
    return !options.url && !options.local && !options.docker
            && qEnvironmentVariable("SONDE_URL").isEmpty()
            && qEnvironmentVariable("SONDE_LOCAL").trimmed().isEmpty();
}

} // namespace

QString imageDirectory(const Options &options)
{
    QString dir = options.imageDir;
    if (dir.isEmpty()) {
        const auto project =
                projectHere(options.config, options.app,
                            endpointIsAnApplications(options) ? Pick::Chooser : Pick::Default);
        if (!project)
            return { };
        project->makeState();
        dir = project->images();
    }
    if (!QDir().mkpath(dir))
        fail(QStringLiteral("cannot make the directory %1").arg(nativePath(dir)), 1);
    return dir;
}

Client clientFrom(const Options &options)
{
    const QList<bool> given{ options.url.has_value(), options.local.has_value(),
                             options.docker.has_value() };
    if (given.count(true) > 1) {
        fail(QStringLiteral("give only one of --url, --local and --docker"));
    }
    if (!options.user.isEmpty() && !options.docker)
        fail(QStringLiteral("--user goes with --docker"));
    const int wait = options.wait.value_or(0);
    if (options.local) {
        return Client(
                StreamTarget{ *options.local, { }, { }, { }, wait, std::nullopt, { }, { }, { } });
    }
    if (options.docker) {
        QString socket = options.dockerSocket;
        if (socket.isEmpty()) {
            // The container's copies aren't sonde's to track: the default, as the bridge.
            const Project project = findProject(options.config, options.app, Pick::Default);
            socket = Endpoints(loadConfig(project), project.root).local();
            if (socket.isEmpty()) {
                fail(QStringLiteral("give the socket's name after --docker CONTAINER, or set "
                                    "\"local\" in the configuration"));
            }
        }
        return Client(StreamTarget{
                { }, *options.docker, socket, options.user, wait, std::nullopt, { }, { }, { } });
    }
    QString url = options.url.value_or(QString());
    if (url.isEmpty())
        url = qEnvironmentVariable("SONDE_URL");
    // Set in the environment, as SONDE_URL is, it is meant before this checkout's endpoint.
    if (const QString local = qEnvironmentVariable("SONDE_LOCAL").trimmed();
        url.isEmpty() && !local.isEmpty()) {
        // Say where the name came from, and that this checkout's own endpoint lost to it:
        // otherwise `sonde restart` reports one socket and the next call fails at another.
        // projectHere() fails for a --config that isn't there, which SONDE_LOCAL never needed.
        const bool project =
                !options.config.isEmpty() || projectHere(QString(), QString(), Pick::Default);
        StreamTarget target;
        target.local = local;
        target.waitSeconds = wait;
        target.variable = QStringLiteral("SONDE_LOCAL");
        if (project) {
            target.hint = QStringLiteral("SONDE_LOCAL comes before this checkout's endpoint: "
                                         "unset it to call the application `sonde start` "
                                         "started here");
        }
        return Client(target);
    }
    std::optional<QString> expected;
    bool defaultUrl = false;
    QString local;
    if (url.isEmpty()) {
        if (const auto record = endpointRecord(options.config, options.app)) {
            // The URL when there is one, as before; else the socket (design 0109).
            if (record->url.isEmpty()) {
                return Client(StreamTarget{ record->local,
                                            { },
                                            { },
                                            { },
                                            wait,
                                            record->executable,
                                            record->path,
                                            { },
                                            { } });
            }
            url = record->url;
            expected = record->executable;
            local = record->local;
        } else {
            url = kDefaultUrl;
            defaultUrl = true;
        }
    }
    const QString token = options.token ? *options.token : qEnvironmentVariable("SONDE_TOKEN");
    return { url, token, expected, wait, defaultUrl, local };
}

Client::Client(QString url, QString token, std::optional<QString> expectedExecutable,
               int waitSeconds, bool defaultUrl, QString local)
    : m_url(std::move(url)),
      m_token(std::move(token)),
      m_expectedExecutable(std::move(expectedExecutable)),
      m_waitSeconds(waitSeconds),
      m_defaultUrl(defaultUrl),
      m_local(std::move(local))
{
}

QString Client::whereItLooked() const
{
    const QString ended = m_local.isEmpty() ? QString() : u'\n' + CrashReport::endedNote(m_local);
    if (!m_defaultUrl)
        return ended.trimmed().isEmpty() ? QString() : ended;
    QString text = QStringLiteral(", the default when there's no --url, SONDE_URL, SONDE_LOCAL "
                                  "or .sonde/config.json.");
    if (const QString hint = localSocketHint(); !hint.isEmpty())
        text += u'\n' + hint;
    return text;
}

Client::Client(const StreamTarget &target) : m_stream(std::make_unique<Stream>(target)) { }

QString Client::instructions()
{
    if (m_stream)
        return m_stream->instructions(m_timeoutMs);
    QFile kept(sessionFile() + QStringLiteral(".instructions"));
    return kept.open(QIODevice::ReadOnly | QIODevice::Text) ? QString::fromUtf8(kept.readAll())
                                                            : QString();
}

QString Client::sessionFile() const
{
    const QString runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    const QString directory = !runtime.isEmpty() && QFileInfo(runtime).isDir()
            ? runtime
            : QDir::homePath() + QStringLiteral("/.cache/sonde");
    if (!QFileInfo::exists(directory)) {
        QDir().mkpath(QFileInfo(directory).path());
        QDir().mkdir(directory, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }
    const QByteArray hash = QCryptographicHash::hash(m_url.toUtf8(), QCryptographicHash::Sha1);
    return QStringLiteral("%1/sonde-%2.session")
            .arg(directory, QString::fromLatin1(hash.toHex().left(12)));
}

Client::Answer Client::post(const QJsonObject &message, const QByteArray &session)
{
    // As Python's http.client: plain HTTP to the host and port, on the URL's path.
    const QUrl given(m_url);
    if (!given.scheme().isEmpty() && given.scheme() != QLatin1StringView("http")) {
        // Never send the token in plain text to a URL that asked for more.
        fail(QStringLiteral("%1: only http:// URLs are supported").arg(m_url));
    }
    QUrl url;
    url.setScheme(QStringLiteral("http"));
    url.setHost(given.host());
    url.setPort(given.port(80));
    url.setPath(given.path().isEmpty() ? QStringLiteral("/") : given.path());
    QList<Header> headers{ { "Content-Type", "application/json" },
                           { "Accept", "application/json, text/event-stream" } };
    if (!m_token.isEmpty())
        headers.append({ "Authorization", "Bearer " + m_token.toUtf8() });
    if (!session.isEmpty())
        headers.append({ "Mcp-Session-Id", session });
    const QByteArray body = QJsonDocument(message).toJson(QJsonDocument::Compact);
    HttpReply reply = m_http.send("POST", url, headers, body, m_timeoutMs);
    // --wait: until the server is there.
    while (reply.status == 0 && reply.error == QNetworkReply::ConnectionRefusedError
           && m_waitSeconds > 0) {
        if (!m_waitDeadline) {
            m_waitDeadline = QDeadlineTimer(std::chrono::seconds(m_waitSeconds));
            printError(QStringLiteral("sonde: waiting for %1").arg(m_url));
        }
        if (m_waitDeadline->hasExpired()) {
            fail(QStringLiteral("nothing is listening at %1 (waited %2 s)%3")
                         .arg(m_url)
                         .arg(m_waitSeconds)
                         .arg(whereItLooked()),
                 1);
        }
        QThread::msleep(kRetryIntervalMs);
        reply = m_http.send("POST", url, headers, body, m_timeoutMs);
    }
    if (reply.status == 0) {
        if (reply.error == QNetworkReply::ConnectionRefusedError)
            fail(QStringLiteral("nothing is listening at %1%2").arg(m_url, whereItLooked()), 1);
        if (reply.error == QNetworkReply::OperationCanceledError
            || reply.error == QNetworkReply::TimeoutError) {
            fail(QStringLiteral("timed out"), 1);
        }
        fail(reply.errorString + whyCutOff(reply.error, m_local), 1);
    }
    if (reply.status == 401) {
        fail(QStringLiteral("the server refused the request: it needs the right bearer token "
                            "(--token or SONDE_TOKEN)"),
             1);
    }
    Answer answer{ reply.status, reply.sessionId, std::nullopt };
    if (reply.body.isEmpty())
        return answer;
    QString error;
    if (reply.contentType.contains("json"))
        answer.body = parseJson(reply.body, &error);
    if (!answer.body)
        answer.body = QJsonValue(QString::fromUtf8(reply.body));
    return answer;
}

QByteArray Client::newSession()
{
    const QJsonObject params{
        { QStringLiteral("protocolVersion"), QStringLiteral("2025-06-18") },
        { QStringLiteral("capabilities"), QJsonObject() },
        { QStringLiteral("clientInfo"),
          QJsonObject{ { QStringLiteral("name"), QStringLiteral("sonde") },
                       { QStringLiteral("version"), QStringLiteral(SONDE_VERSION_STRING) } } }
    };
    const Answer init = post(rpc(requestId(), QStringLiteral("initialize"), params));
    if (init.status != 200 || init.session.isEmpty()) {
        fail(QStringLiteral("initialize failed (HTTP %1): %2")
                     .arg(init.status)
                     .arg(init.body ? pyStr(*init.body) : QStringLiteral("None")),
             1);
    }
    post({ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
           { QStringLiteral("method"), QStringLiteral("notifications/initialized") } },
         init.session);
    // On the default URL, whatever answers may be anyone's: say whose it is (design 0197).
    if (m_defaultUrl || (m_expectedExecutable && !m_expectedExecutable->isEmpty()))
        checkExecutable(init.session);
    QFile f(sessionFile());
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text,
               QFile::ReadOwner | QFile::WriteOwner)) {
        f.write(init.session);
    }
    // The server's instructions come only with initialize: kept for `sonde describe`, so an
    // agent calling tools through `sonde` reads what one connected over MCP gets (design 0035).
    QFile kept(sessionFile() + QStringLiteral(".instructions"));
    if (kept.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text,
                  QFile::ReadOwner | QFile::WriteOwner)) {
        kept.write(init.body.value_or(QJsonValue())
                           .toObject()
                           .value(QStringLiteral("result"))
                           .toObject()
                           .value(QStringLiteral("instructions"))
                           .toString()
                           .toUtf8());
    }
    return init.session;
}

void Client::checkExecutable(const QByteArray &session)
{
    const QJsonObject params{ { QStringLiteral("name"), QStringLiteral("app_info") },
                              { QStringLiteral("arguments"), QJsonObject() } };
    const Answer answer = post(rpc(requestId(), QStringLiteral("tools/call"), params), session);
    const QJsonObject info = answer.body.value_or(QJsonValue())
                                     .toObject()
                                     .value(QStringLiteral("result"))
                                     .toObject()
                                     .value(QStringLiteral("structuredContent"))
                                     .toObject();
    const QString found = info.value(QStringLiteral("executable")).toString();
    if (m_defaultUrl) {
        QString who = QStringLiteral("an application without app_info");
        if (!found.isEmpty()) {
            who = found;
            if (const qint64 pid = info.value(QStringLiteral("pid")).toInteger(); pid > 0)
                who += QStringLiteral(" (pid %1)").arg(pid);
        }
        printError(QStringLiteral("sonde: nothing configured here, so the default %1: %2")
                           .arg(m_url, who));
        return;
    }
    const QString expected = m_expectedExecutable.value_or(QString());
    if (answer.status == 200 && !found.isEmpty() && found != expected) {
        fail(QStringLiteral("%1 is %2, not this checkout's %3. Run `sonde endpoint` to find "
                            "this checkout's copy.")
                     .arg(m_url, found, expected),
             1);
    }
}

/// @brief For `sonde call --help`, call's own usage, not a tool named --help; for
///        `sonde TOOL --help`, what `sonde describe TOOL` prints. @return Whether @p words
///        asked for either.
bool printedHelp(Client &client, const QStringList &words)
{
    const auto isHelp = [](const QString &w) {
        return w == QLatin1StringView("--help") || w == QLatin1StringView("-h");
    };
    if (words.isEmpty() || std::none_of(words.cbegin(), words.cend(), isHelp))
        return false;
    if (isHelp(words.first())) {
        print(QStringLiteral("usage: sonde call TOOL ['JSON arguments'] [--json]\n"
                             "`sonde tools` lists the tools; `sonde describe TOOL` gives one's "
                             "arguments."));
    } else {
        describeTools(client, { words.first() });
    }
    return true;
}

QJsonObject Client::request(const QString &method, const QJsonObject &params)
{
    if (m_stream)
        return m_stream->request(method, params, m_timeoutMs);
    QByteArray session;
    if (QFile f(sessionFile()); f.open(QIODevice::ReadOnly))
        session = f.readAll().trimmed();
    if (session.isEmpty())
        session = newSession();
    const QJsonObject message = rpc(requestId(), method, params);
    Answer answer = post(message, session);
    if (answer.status == 404) { // the server restarted, or the session expired
        session = newSession();
        answer = post(message, session);
    }
    const QString body = answer.body ? pyStr(*answer.body) : QStringLiteral("None");
    if (answer.status != 200 || !answer.body || !answer.body->isObject())
        fail(QStringLiteral("HTTP %1: %2").arg(answer.status).arg(body), 1);
    const QJsonObject reply = answer.body->toObject();
    if (reply.contains(QStringLiteral("error"))) {
        fail(pyStr(reply.value(QStringLiteral("error"))
                           .toObject()
                           .value(QStringLiteral("message"))),
             1);
    }
    return reply.value(QStringLiteral("result")).toObject();
}

void settleCommand(const Options &options, const QStringList &rest)
{
    Options merged = options;
    QStringList words = rest;
    takeOptionsAnywhere(words, merged);
    const Arguments arguments = parseArguments(command(QStringLiteral("settle"))->spec, words);
    QJsonObject args{ { QStringLiteral("still"), true } };
    if (arguments.values.contains(QStringLiteral("--ms"))) {
        args.insert(QStringLiteral("settleMs"),
                    arguments.values.value(QStringLiteral("--ms")).toInt());
    }
    if (arguments.values.contains(QStringLiteral("--timeout"))) {
        args.insert(QStringLiteral("timeoutMs"),
                    arguments.values.value(QStringLiteral("--timeout")).toInt());
    }
    QStringList call{ QStringLiteral("state_wait"),
                      QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Compact)) };
    if (arguments.flags.contains(QStringLiteral("--json")))
        call << QStringLiteral("--json");
    toolsCommand(merged, QStringLiteral("call"), call, true);
}

void toolsCommand(const Options &options, const QString &command, const QStringList &rest,
                  bool shortcut)
{
    if (command == QLatin1StringView("settle")) {
        settleCommand(options, rest);
        return;
    }
    // The options may come after the command too (design 0067).
    Options merged = options;
    QStringList words = rest;
    takeOptionsAnywhere(words, merged);
    Client client = clientFrom(merged);
    if (command == QLatin1StringView("session")) {
        if (words != QStringList{ QStringLiteral("--reset") })
            fail(QStringLiteral("usage: sonde session --reset"));
        if (!client.remembersSession())
            return; // over a socket, each command is a session of its own: nothing to forget
        QFile::remove(client.sessionFile());
        QFile::remove(client.sessionFile() + QStringLiteral(".instructions"));
        return;
    }
    if (command == QLatin1StringView("tools")) {
        const bool json = words.removeAll(QStringLiteral("--json")) > 0;
        if (!words.isEmpty())
            fail(QStringLiteral("usage: sonde tools [--json]"));
        const QJsonObject result = client.request(QStringLiteral("tools/list"), { });
        if (json) {
            // The tools as the server lists them, each with its description and schemas.
            print(QString::fromUtf8(QJsonDocument(result.value(QStringLiteral("tools")).toArray())
                                            .toJson(QJsonDocument::Compact)));
            return;
        }
        for (const auto &t : result.value(QStringLiteral("tools")).toArray()) {
            const QJsonObject tool = t.toObject();
            print(QStringLiteral("%1 %2").arg(
                    tool.value(QStringLiteral("name")).toString().leftJustified(22),
                    firstSentence(tool.value(QStringLiteral("description")).toString())));
        }
        print(QStringLiteral("\n`sonde describe` gives what the server tells every client, then "
                             "each tool's description and arguments; `sonde describe <tool>` "
                             "one tool's."));
        return;
    }
    if (command == QLatin1StringView("describe")) {
        describeTools(client, words);
        return;
    }
    const bool json = words.removeAll(QStringLiteral("--json")) > 0;
    if (printedHelp(client, words))
        return;
    // What the user typed, for the errors: sonde call TOOL, or sonde TOOL.
    const QString typed = shortcut ? QStringLiteral("sonde %1").arg(words.value(0))
                                   : QStringLiteral("sonde call %1").arg(words.value(0));
    // A word too many was dropped without a word, such as an option after the JSON that
    // isn't one (design 0067).
    // key=value pairs, as other command lines take them: say what to give instead.
    if (words.size() > 1) {
        if (const auto pairs = pairsAsJson(words.mid(1))) {
            fail(QStringLiteral("%1 takes the arguments as one JSON object: %1 '%2'")
                         .arg(typed,
                              QString::fromUtf8(
                                      QJsonDocument(*pairs).toJson(QJsonDocument::Compact))));
        }
    }
    if (words.isEmpty() || words.size() > 2)
        fail(QStringLiteral("usage: sonde call TOOL ['JSON arguments'] [--json]"));
    QJsonValue arguments = QJsonObject();
    if (words.size() > 1) {
        QString error;
        const auto parsed = parseJson(words.at(1).toUtf8(), &error);
        if (!parsed) {
            fail(QStringLiteral("the arguments are not JSON, which %1 takes as one object, such "
                                "as '{\"object\": \"okButton\"}' (sonde describe %2 lists "
                                "them): %3")
                         .arg(typed, words.first(), error));
        }
        arguments = *parsed;
    }
    const QJsonObject params{ { QStringLiteral("name"), words.first() },
                              { QStringLiteral("arguments"), arguments } };
    printResult(client.request(QStringLiteral("tools/call"), params), merged, json);
}

} // namespace Sonde::Cli
