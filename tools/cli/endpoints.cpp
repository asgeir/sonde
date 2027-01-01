/// @file endpoints.cpp
/// @brief This checkout's endpoints, with `{instance}` resolved (designs 0018 and 0019).

#include "endpoints.h"

#include "common.h"
#include "http.h"
#include "instance_p.h"
#include "localname_p.h"

#include <sonde/instance.h>

#include <QtCore/QDeadlineTimer>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QStandardPaths>
#include <QtCore/QXmlStreamReader>
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QLocalSocket>
#include <QtNetwork/QNetworkProxy>
#include <QtNetwork/QTcpSocket>

#ifdef Q_OS_DARWIN
#  include <QtCore/QSettings>
#endif

namespace Sonde::Cli {

namespace {

/// @brief How long to wait for a connection to a port, in milliseconds.
constexpr int kConnectTimeoutMs = 500;
/// @brief How long to wait for app_info, in milliseconds.
constexpr int kAppInfoTimeoutMs = 3000;

/// @brief Whether @p value is true in Python's sense (not null, false, 0 or empty).
bool truthy(const QJsonValue &value)
{
    switch (value.type()) {
    case QJsonValue::Bool:
        return value.toBool();
    case QJsonValue::Double:
        return value.toDouble() != 0;
    case QJsonValue::String:
        return !value.toString().isEmpty();
    case QJsonValue::Array:
        return !value.toArray().isEmpty();
    case QJsonValue::Object:
        return !value.toObject().isEmpty();
    case QJsonValue::Null:
    case QJsonValue::Undefined:
        break;
    }
    return false;
}

/// @brief "executable" if it is set, otherwise the program of "run".
QJsonValue programName(const QJsonObject &config)
{
    const QJsonValue executable = config.value(QStringLiteral("executable"));
    return truthy(executable) ? executable : config.value(QStringLiteral("run")).toArray().first();
}

/// @brief The value of CFBundleExecutable in the XML property list @p data, or empty.
QString bundleExecutableFromXml(const QByteArray &data)
{
    QXmlStreamReader xml(data);
    bool next = false;
    while (!xml.atEnd()) {
        if (xml.readNext() != QXmlStreamReader::StartElement)
            continue;
        if (xml.name() == QLatin1StringView("key")) {
            next = xml.readElementText() == QLatin1StringView("CFBundleExecutable");
        } else if (next && xml.name() == QLatin1StringView("string")) {
            return xml.readElementText();
        } else if (xml.name() != QLatin1StringView("plist")
                   && xml.name() != QLatin1StringView("dict")) {
            next = false;
        }
    }
    return { };
}

/// @brief The structured result of a tools/call reply, or nothing.
std::optional<QJsonObject> structured(const QJsonObject &reply)
{
    const QJsonValue content = reply.value(QStringLiteral("result"))
                                       .toObject()
                                       .value(QStringLiteral("structuredContent"));
    if (!content.isObject())
        return std::nullopt;
    return content.toObject();
}

/// @brief The initialize request `sonde` sends to ask for app_info.
QJsonObject initializeRequest()
{
    return { { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
             { QStringLiteral("id"), 1 },
             { QStringLiteral("method"), QStringLiteral("initialize") },
             { QStringLiteral("params"),
               QJsonObject{
                       { QStringLiteral("protocolVersion"), QStringLiteral("2025-06-18") },
                       { QStringLiteral("capabilities"), QJsonObject() },
                       { QStringLiteral("clientInfo"),
                         QJsonObject{ { QStringLiteral("name"), QStringLiteral("sonde") },
                                      { QStringLiteral("version"), QStringLiteral("1") } } } } } };
}

/// @brief The tools/call request for app_info.
QJsonObject appInfoRequest()
{
    return { { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
             { QStringLiteral("id"), 2 },
             { QStringLiteral("method"), QStringLiteral("tools/call") },
             { QStringLiteral("params"),
               QJsonObject{ { QStringLiteral("name"), QStringLiteral("app_info") },
                            { QStringLiteral("arguments"), QJsonObject() } } } };
}

/// @brief @p object as compact JSON.
QByteArray compact(const QJsonObject &object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

/// @brief The port in @p url ("http://host:port/path"), or 0.
quint16 portOf(const QString &url)
{
    const QString afterColon = url.mid(url.lastIndexOf(u':') + 1);
    bool ok = false;
    const uint port = afterColon.section(u'/', 0, 0).toUInt(&ok);
    return ok && port <= 65535 ? static_cast<quint16>(port) : 0;
}

} // namespace

QString realPath(const QString &path)
{
    QString absolute = QDir::cleanPath(QDir::current().absoluteFilePath(path));
    QString canonical = Instance::canonicalPath(absolute);
    if (!canonical.isEmpty())
        return canonical;
    QString rest = QFileInfo(absolute).fileName();
    QString parent = QFileInfo(absolute).path();
    while (true) {
        canonical = Instance::canonicalPath(parent);
        if (!canonical.isEmpty())
            return QDir::cleanPath(canonical + u'/' + rest);
        const QString up = QFileInfo(parent).path();
        if (up == parent)
            return absolute;
        rest = QFileInfo(parent).fileName() + u'/' + rest;
        parent = up;
    }
}

QString resolveProgram(const QString &name, const QString &root)
{
#ifdef Q_OS_WIN
    const bool hasDirectory = name.contains(u'/') || name.contains(u'\\');
#else
    const bool hasDirectory = name.contains(u'/');
#endif
    if (hasDirectory || QFileInfo::exists(QDir(root).filePath(name))) {
        QString path = QDir(root).filePath(name);
#ifdef Q_OS_WIN
        if (QFileInfo(path).suffix().isEmpty() && !QFileInfo::exists(path)
            && QFileInfo(path + QStringLiteral(".exe")).isFile()) {
            path += QStringLiteral(".exe");
        }
#endif
        return path;
    }
    return QStandardPaths::findExecutable(name);
}

QString bundleBinary(const QString &path)
{
    const QFileInfo bundle(path);
    if (!path.endsWith(QLatin1StringView(".app")) || !bundle.isDir())
        return path;
    const QString plist = path + QStringLiteral("/Contents/Info.plist");
    QString name;
    if (QFile f(plist); f.open(QIODevice::ReadOnly))
        name = bundleExecutableFromXml(f.readAll());
#ifdef Q_OS_DARWIN
    if (name.isEmpty()) { // a binary property list
        name = QSettings(plist, QSettings::NativeFormat)
                       .value(QStringLiteral("CFBundleExecutable"))
                       .toString();
    }
#endif
    if (name.isEmpty())
        name = bundle.completeBaseName();
    return path + QStringLiteral("/Contents/MacOS/") + name;
}

std::optional<QString> applicationPath(const QJsonObject &config, const QString &root)
{
    const QString found = resolveProgram(pyStr(programName(config)), root);
    if (found.isEmpty())
        return std::nullopt;
    return realPath(bundleBinary(found));
}

bool httpReady(quint16 port)
{
    QTcpSocket socket;
    socket.setProxy(QNetworkProxy::NoProxy);
    socket.connectToHost(QHostAddress(QHostAddress::LocalHost), port);
    // On macOS, waitForConnected() can say a refused connection connected, with no peer: the
    // refusal comes after. A real connection has the peer's port.
    return socket.waitForConnected(kConnectTimeoutMs) && socket.peerPort() == port;
}

AppInfoReply askAppInfoOverHttp(quint16 port)
{
    Http http;
    const QUrl url(QStringLiteral("http://127.0.0.1:%1/mcp").arg(port));
    QList<Header> headers{ { "Content-Type", "application/json" },
                           { "Accept", "application/json, text/event-stream" } };
    const HttpReply init =
            http.send("POST", url, headers, compact(initializeRequest()), kAppInfoTimeoutMs);
    if (init.status != 200 || init.sessionId.isEmpty())
        return { };
    headers.append({ "Mcp-Session-Id", init.sessionId });
    const HttpReply call =
            http.send("POST", url, headers, compact(appInfoRequest()), kAppInfoTimeoutMs);
    http.send("DELETE", url, { { "Mcp-Session-Id", init.sessionId } }, { }, kAppInfoTimeoutMs);
    if (call.status != 200)
        return { };
    const QJsonObject reply = QJsonDocument::fromJson(call.body).object();
    if (reply.value(QStringLiteral("id")) != QJsonValue(2))
        return { };
    return { true, structured(reply) };
}

AppInfoReply askAppInfoOverSocket(const QString &name)
{
    QLocalSocket socket;
    const QDeadlineTimer deadline(kAppInfoTimeoutMs);
    socket.connectToServer(name);
    if (!socket.waitForConnected(static_cast<int>(deadline.remainingTime())))
        return { };
    const QJsonObject initialized{ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                                   { QStringLiteral("method"),
                                     QStringLiteral("notifications/initialized") } };
    for (const QJsonObject &message : { initializeRequest(), initialized, appInfoRequest() })
        socket.write(compact(message) + '\n');
    socket.flush();
    while (!deadline.hasExpired()) {
        if (!socket.canReadLine()) {
            if (!socket.waitForReadyRead(static_cast<int>(deadline.remainingTime())))
                return { };
            continue;
        }
        QJsonParseError error{ };
        const QJsonObject reply = QJsonDocument::fromJson(socket.readLine(), &error).object();
        if (error.error != QJsonParseError::NoError)
            return { };
        if (reply.value(QStringLiteral("id")) == QJsonValue(2))
            return { true, structured(reply) };
    }
    return { };
}

std::optional<QJsonObject> appInfoOverHttp(quint16 port)
{
    return askAppInfoOverHttp(port).info;
}

std::optional<QJsonObject> appInfoOverSocket(const QString &name)
{
    return askAppInfoOverSocket(name).info;
}

// --- Endpoints ------------------------------------------------------------------

Endpoints::Endpoints(const QJsonObject &config, const QString &root)
{
    const QJsonValue local = config.value(QStringLiteral("local"));
    const QJsonValue http = config.value(QStringLiteral("http"));
    const auto isSet = [](const QJsonValue &v) { return !v.isNull() && !v.isUndefined(); };
    const bool usesInstance =
            (isSet(local) && pyStr(local).contains(QLatin1StringView("{instance")))
            || (isSet(http) && pyStr(http).contains(QLatin1StringView("{instance")));
    // As the application will have it: the configuration's "env" goes over sonde's own.
    const QJsonValue profile =
            config.value(QStringLiteral("env")).toObject().value(QStringLiteral("SONDE_PROFILE"));
    m_profile = (isSet(profile) ? pyStr(profile) : qEnvironmentVariable("SONDE_PROFILE"))
                        .trimmed()
                        .toLower();
    if (m_profile.isEmpty())
        m_profile = QStringLiteral("full");
    m_executable = applicationPath(config, root);
    if (usesInstance && !m_executable) {
        fail(QStringLiteral("cannot find the executable %1 to compute {instance}; set "
                            "\"executable\" to the application's path")
                     .arg(pyStr(programName(config))));
    }
    if (m_executable)
        m_instance = instanceKeyFor(*m_executable);
    if (isSet(local)) {
        m_localTemplate = pyStr(local);
        m_local = QString(m_localTemplate).replace(QStringLiteral("{instance}"), m_instance);
    }
    if (!isSet(http))
        return;
    QString text = pyStr(http).trimmed();
    QString error;
    const QString executable = m_executable.value_or(QString());
    const auto range = Instance::portRange(text, executable, &error);
    if (!error.isEmpty())
        fail(QStringLiteral("\"http\": %1").arg(error));
    if (range) {
        text = Instance::expandHttp(text, executable, &error).value_or(text);
        m_range = std::pair(range->low, range->high);
    }
    const QString portText = text.mid(text.lastIndexOf(u':') + 1);
    bool digits = !portText.isEmpty();
    for (const QChar c : portText)
        digits = digits && c >= u'0' && c <= u'9';
    bool ok = false;
    const uint port = portText.toUInt(&ok);
    if (!digits || !ok || port == 0 || port > 65535) {
        fail(QStringLiteral("\"http\": %1 is not a port, \"<host>:<port>\", or an {instance} "
                            "placeholder")
                     .arg(pyRepr(http)));
    }
    m_port = static_cast<quint16>(port);
}

QString Endpoints::url() const
{
    return m_port ? QStringLiteral("http://127.0.0.1:%1/mcp").arg(m_port) : QString();
}

QList<quint16> Endpoints::candidatePorts() const
{
    if (!m_range)
        return { m_port };
    const auto [low, high] = *m_range;
    const uint size = uint{ high } - low + 1;
    QList<quint16> ports;
    for (uint i = 0; i < size; ++i)
        ports.append(static_cast<quint16>(low + (uint{ m_port } - low + i) % size));
    return ports;
}

bool Endpoints::learnPort(std::optional<qint64> pid)
{
    m_withoutAppInfo = false;
    if (!m_range)
        return httpReady(m_port);
    if (!m_local.isEmpty()) {
        const AppInfoReply reply = askAppInfoOverSocket(m_local);
        m_withoutAppInfo = reply.answered && !reply.info;
        const QString url = reply.info.value_or(QJsonObject())
                                    .value(QStringLiteral("endpoints"))
                                    .toObject()
                                    .value(QStringLiteral("http"))
                                    .toString();
        if (url.isEmpty())
            return false;
        m_port = portOf(url);
        m_confirmed = true;
        return true;
    }
    for (const quint16 port : candidatePorts()) {
        if (!httpReady(port))
            continue;
        const AppInfoReply reply = askAppInfoOverHttp(port);
        if (reply.answered && !reply.info)
            m_withoutAppInfo = true;
        const std::optional<QJsonObject> &info = reply.info;
        if (!info)
            continue;
        const QJsonValue executable = info->value(QStringLiteral("executable"));
        const bool same = m_executable ? executable == QJsonValue(*m_executable)
                                       : executable.isNull() || executable.isUndefined();
        const QJsonValue infoPid = info->value(QStringLiteral("pid"));
        if (same && (!pid || infoPid == QJsonValue(*pid))) {
            m_port = port;
            m_confirmed = true;
            return true;
        }
    }
    return false;
}

QStringList Endpoints::describe() const
{
    QStringList out;
    if (!m_local.isEmpty())
        out.append(QStringLiteral("local socket ") + m_local);
    if (m_port)
        out.append(url());
    // Said only when it isn't the default, so that every session may do everything.
    if (!out.isEmpty() && m_profile != QLatin1StringView("full"))
        out.append(QStringLiteral("profile ") + m_profile);
    return out;
}

void Endpoints::write(const QString &path) const
{
    const QJsonValue null(QJsonValue::Null);
    // By hand, in the Python sonde's order: QJsonDocument would sort the keys.
    QStringList fields{
        QStringLiteral("  \"instance\": ") + pyJson(m_executable ? QJsonValue(m_instance) : null),
        QStringLiteral("  \"executable\": ")
                + pyJson(m_executable ? QJsonValue(*m_executable) : null),
    };
    if (!m_local.isEmpty())
        fields.append(QStringLiteral("  \"local\": ") + pyJson(m_local));
    // A first choice nobody confirmed may be another checkout's copy: leave it out.
    if (m_port && (m_confirmed || !m_range))
        fields.append(QStringLiteral("  \"url\": ") + pyJson(url()));
    // What a session of these endpoints may do (design 0081).
    fields.append(QStringLiteral("  \"profile\": ") + pyJson(m_profile));
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        fail(QStringLiteral("cannot write %1: %2").arg(nativePath(path), f.errorString()), 1);
    f.write((QStringLiteral("{\n") + fields.join(QStringLiteral(",\n")) + QStringLiteral("\n}\n"))
                    .toUtf8());
}

QString Endpoints::lengthWarning() const
{
#if defined(Q_OS_WIN)
    return { };
#else
    const QLatin1StringView placeholder("{instance}");
    if (!m_localTemplate.contains(placeholder))
        return { };
    const auto bytes = [](const QString &name) {
        return QFile::encodeName(LocalName::socketPath(name)).size();
    };
    const QString longest = Instance::longestKey();
    const qsizetype worst = bytes(QString(m_localTemplate).replace(placeholder, longest));
    if (worst <= LocalName::kMaxPath || bytes(m_local) > LocalName::kMaxPath)
        return { };
    return QStringLiteral("sonde: warning: the local name \"%1\" fits in this checkout but not "
                          "in every one: with the longest instance key (%2 characters) its path "
                          "would be %3 bytes, over the %4 a local socket's path can have. Cut %5 "
                          "characters from the rest of the name.")
            .arg(m_localTemplate)
            .arg(longest.size())
            .arg(worst)
            .arg(LocalName::kMaxPath)
            .arg(worst - LocalName::kMaxPath);
#endif
}

void showEndpoint(const QJsonObject &config, const Project &project)
{
    Endpoints ends(config, project.root);
    if (const QString warning = ends.lengthWarning(); !warning.isEmpty())
        printError(warning);
    const std::optional<bool> running =
            ends.portRange() ? std::optional(ends.learnPort()) : std::nullopt;
    project.makeState();
    ends.write(project.endpointFile()); // so a client finds it before the application has run
    if (!ends.instance().isEmpty())
        print(QStringLiteral("instance: ") + ends.instance());
    if (!ends.local().isEmpty())
        print(QStringLiteral("local: ") + ends.local());
    if (ends.port()) {
        const QString note = running == false
                ? QStringLiteral(" (the first choice: nothing is running; it takes the next free "
                                 "port if this one is taken)")
                : QString();
        print(QStringLiteral("url: ") + ends.url() + note);
    }
    if (ends.profile() != QLatin1StringView("full"))
        print(QStringLiteral("profile: ") + ends.profile());
}

} // namespace Sonde::Cli
