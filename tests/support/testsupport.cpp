/// @file testsupport.cpp
/// @brief Implementation of the test helpers in testsupport.h.

#ifdef _MSC_VER
#  include <crtdbg.h>
#  include <cstdlib>
#endif

#include "testsupport.h"

#include <sonde/types.h>

#include <QtCore/QAtomicInt>
#include <QtCore/QProcess>
#include <QtCore/QProcessEnvironment>

#include <algorithm>

namespace SondeTest {

void reportCrashesOnStderr()
{
#ifdef _MSC_VER
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    for (const int type : { _CRT_WARN, _CRT_ERROR, _CRT_ASSERT }) {
        _CrtSetReportMode(type, _CRTDBG_MODE_FILE);
        _CrtSetReportFile(type, _CRTDBG_FILE_STDERR);
    }
#endif
}

bool runToCrash(const QString &program, const QStringList &args, const QStringList &env,
                const QString &errors)
{
    QProcess child;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.remove(QStringLiteral("SONDE_CRASH_RECORD"));
    // A sanitizer's own handler for these signals would end the program with an exit code:
    // the default action, as without one, is what Sonde's hands on to here.
    for (const QString &variable : { QStringLiteral("ASAN_OPTIONS"), QStringLiteral("TSAN_OPTIONS"),
                                     QStringLiteral("UBSAN_OPTIONS") }) {
        QStringList options = environment.value(variable).split(u':', Qt::SkipEmptyParts);
        options << QStringLiteral("handle_segv=0") << QStringLiteral("handle_sigbus=0")
                << QStringLiteral("handle_abort=0") << QStringLiteral("handle_sigill=0")
                << QStringLiteral("handle_sigfpe=0");
        environment.insert(variable, options.join(u':'));
    }
    for (const QString &pair : env)
        environment.insert(pair.section(u'=', 0, 0), pair.section(u'=', 1));
    child.setProcessEnvironment(environment);
    if (errors.isEmpty()) {
        child.setProcessChannelMode(QProcess::ForwardedChannels);
    } else {
        child.setStandardErrorFile(errors);
    }
    child.start(program, args);
    return child.waitForFinished(30'000) && child.exitStatus() == QProcess::CrashExit;
}

bool waitUntil(const std::function<bool()> &predicate, int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    while (!predicate()) {
        if (timer.hasExpired(timeoutMs))
            return false;
        QEventLoop loop;
        QTimer::singleShot(2, &loop, &QEventLoop::quit);
        loop.exec();
    }
    return true;
}

void spin(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

QString uniqueName(const QString &prefix)
{
    static QAtomicInt counter;
    return QStringLiteral("%1-%2-%3")
            .arg(prefix)
            .arg(QCoreApplication::applicationPid())
            .arg(counter.fetchAndAddRelaxed(1));
}

namespace {

/// @brief A JSON value as the old text forms showed it: a string as it is, else as JSON.
QString valueText(const QJsonValue &value)
{
    return value.isString()
            ? value.toString()
            : QString::fromUtf8(QJsonDocument(QJsonArray{ value }).toJson(QJsonDocument::Compact))
                      .mid(1)
                      .chopped(1);
}

/// @brief Each event of an `events` array as Event::toLine().
QStringList eventLines(const QJsonArray &events)
{
    QStringList lines;
    for (const auto &v : events) {
        const QJsonObject o = v.toObject();
        Sonde::Event e;
        e.sequence = static_cast<quint64>(o.value(QStringLiteral("sequence")).toInteger());
        e.timestamp = QDateTime::fromString(o.value(QStringLiteral("timestamp")).toString(),
                                            Qt::ISODateWithMs);
        e.source = o.value(QStringLiteral("source")).toString();
        e.level = Sonde::logLevelFromName(o.value(QStringLiteral("level")).toString())
                          .value_or(Sonde::LogLevel::Info);
        e.category = o.value(QStringLiteral("category")).toString();
        e.message = o.value(QStringLiteral("message")).toString();
        e.data = o.value(QStringLiteral("data")).toObject();
        lines << e.toLine();
    }
    return lines;
}

/// @brief Each signal of a trace summary as "Nx object signal (#first..#last)".
QStringList traceLines(const QJsonArray &signalRows)
{
    QStringList lines;
    for (const auto &v : signalRows) {
        const QJsonObject o = v.toObject();
        if (!o.contains(QStringLiteral("count")))
            continue;
        const auto first = o.value(QStringLiteral("first")).toInteger();
        const auto last = o.value(QStringLiteral("last")).toInteger();
        lines << QStringLiteral("  %1x %2 %3 (%4)")
                         .arg(o.value(QStringLiteral("count")).toInteger())
                         .arg(o.value(QStringLiteral("description")).toString(),
                              o.value(QStringLiteral("signal")).toString(),
                              first == last ? QStringLiteral("#%1").arg(first)
                                            : QStringLiteral("#%1..#%2").arg(first).arg(last));
    }
    return lines;
}

/// @brief One model_read cell: its display text, or its roles as name=value.
QString cellText(const QJsonObject &cell)
{
    if (cell.size() == 1 && cell.contains(QStringLiteral("display")))
        return valueText(cell.value(QStringLiteral("display")));
    QStringList parts;
    for (auto it = cell.begin(); it != cell.end(); ++it)
        parts << it.key() + u'=' + valueText(it.value());
    return parts.join(u' ');
}

/// @brief model_read's table: "columns: A | B", then "N: a | b  [+K child rows, expanded]".
QStringList rowLines(const QJsonObject &fields)
{
    QStringList lines;
    const QJsonArray headers = fields.value(QStringLiteral("headers")).toArray();
    if (fields.contains(QStringLiteral("rows")) && !headers.isEmpty()) {
        QStringList names;
        for (const auto &h : headers)
            names << h.toString();
        lines << QStringLiteral("columns: ") + names.join(QStringLiteral(" | "));
    }
    for (const auto &v : fields.value(QStringLiteral("rows")).toArray()) {
        const QJsonObject row = v.toObject();
        QStringList cells;
        for (const auto &c : row.value(QStringLiteral("cells")).toArray())
            cells << cellText(c.toObject());
        QString line = QStringLiteral("%1: %2")
                               .arg(row.value(QStringLiteral("row")).toInt())
                               .arg(cells.join(QStringLiteral(" | ")));
        if (const int children = row.value(QStringLiteral("children")).toInt(); children > 0) {
            QString state;
            if (row.contains(QStringLiteral("expanded"))) {
                state = row.value(QStringLiteral("expanded")).toBool()
                        ? QStringLiteral(", expanded")
                        : QStringLiteral(", collapsed");
            }
            line += QStringLiteral("  [+%1 child rows%2]").arg(children).arg(state);
        }
        lines << line;
    }
    return lines;
}

/// @brief The lines the tools wrote before design 0040, rebuilt from the structured
///        content, so tests can still look for them: events as Event::toLine(), a trace
///        summary's signals, model_read's table, and state_diff's changes and state_wait's
///        state unquoted.
QStringList legacyLines(const QJsonObject &fields)
{
    QStringList lines = eventLines(fields.value(QStringLiteral("events")).toArray());
    lines << rowLines(fields);
    for (const auto &v : fields.value(QStringLiteral("changeList")).toArray())
        lines << v.toString();
    if (fields.value(QStringLiteral("state")).isString())
        lines << fields.value(QStringLiteral("state")).toString();
    lines << traceLines(fields.value(QStringLiteral("signals")).toArray());
    return lines;
}

} // namespace

QString resultText(const QJsonObject &toolResult)
{
    // Structured content: what `sonde TOOL` prints (design 0040).
    const QJsonValue structured = toolResult.value(QStringLiteral("structuredContent"));
    if (structured.isObject()) {
        QJsonObject fields = structured.toObject();
        QStringList parts;
        const QString message = fields.take(QStringLiteral("$message")).toString();
        if (!message.isEmpty())
            parts << message;
        // As sonde leaves them out: an invoked method's value and time, which the message
        // shows (designs 0178, 0180).
        if (message.startsWith(QLatin1StringView("Invoked "))) {
            if (!message.contains(QLatin1StringView(" characters of JSON, in value")))
                fields.remove(QStringLiteral("value"));
            if (message.contains(QLatin1StringView(" ms")))
                fields.remove(QStringLiteral("durationMs"));
        }
        if (!fields.isEmpty())
            parts << QString::fromUtf8(QJsonDocument(fields).toJson(QJsonDocument::Indented));
        parts << legacyLines(fields);
        return parts.join(QLatin1Char('\n'));
    }
    QStringList parts;
    for (const auto &c : toolResult.value(QStringLiteral("content")).toArray()) {
        if (c.toObject().value(QStringLiteral("type")).toString() == QLatin1StringView("text"))
            parts << c.toObject().value(QStringLiteral("text")).toString();
    }
    return parts.join(QLatin1Char('\n'));
}

QJsonObject templateEntry(const QJsonObject &listResult, const QString &name,
                          const QString &library)
{
    const QJsonObject fields = listResult.value(QStringLiteral("structuredContent")).toObject();
    for (const char *kind : { "templates", "components" }) {
        for (const auto &v : fields.value(QLatin1StringView(kind)).toArray()) {
            const QJsonObject entry = v.toObject();
            if (entry.value(QStringLiteral("name")).toString() == name
                && (library.isEmpty()
                    || entry.value(QStringLiteral("library")).toString() == library))
                return entry;
        }
    }
    return { };
}

// ---------------------------------------------------------------------------

LocalClient::LocalClient(const QString &name)
{
    QObject::connect(&m_socket, &QLocalSocket::readyRead, [this] { onReadyRead(); });
    m_socket.connectToServer(name);
    waitUntil([this] { return m_socket.state() == QLocalSocket::ConnectedState; }, 3000);
}

bool LocalClient::isConnected() const
{
    return m_socket.state() == QLocalSocket::ConnectedState;
}

void LocalClient::onReadyRead()
{
    m_buffer += m_socket.readAll();
    qsizetype nl = 0;
    while ((nl = m_buffer.indexOf('\n')) >= 0) {
        const QByteArray line = m_buffer.left(nl);
        m_buffer.remove(0, nl + 1);
        const QJsonDocument doc = QJsonDocument::fromJson(line);
        if (doc.isArray()) {
            m_batches << doc.array();
            continue;
        }
        const QJsonObject o = doc.object();
        if (o.contains(QStringLiteral("id")) && !o.contains(QStringLiteral("method"))) {
            m_responses.insert(o.value(QStringLiteral("id")).toInt(-1), o);
        } else {
            m_notifications << o;
        }
    }
}

int LocalClient::sendRequest(const QString &method, const QJsonObject &params)
{
    const int id = m_nextId++;
    QJsonObject msg{ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                     { QStringLiteral("id"), id },
                     { QStringLiteral("method"), method } };
    if (!params.isEmpty())
        msg.insert(QStringLiteral("params"), params);
    sendRaw(QJsonDocument(msg).toJson(QJsonDocument::Compact) + '\n');
    return id;
}

QJsonObject LocalClient::waitForResponse(int id, int timeoutMs)
{
    waitUntil([&] { return m_responses.contains(id); }, timeoutMs);
    return m_responses.take(id);
}

QJsonObject LocalClient::request(const QString &method, const QJsonObject &params, int timeoutMs)
{
    return waitForResponse(sendRequest(method, params), timeoutMs);
}

void LocalClient::notify(const QString &method, const QJsonObject &params)
{
    QJsonObject msg{ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                     { QStringLiteral("method"), method } };
    if (!params.isEmpty())
        msg.insert(QStringLiteral("params"), params);
    sendRaw(QJsonDocument(msg).toJson(QJsonDocument::Compact) + '\n');
}

void LocalClient::sendRaw(const QByteArray &data)
{
    m_socket.write(data);
    m_socket.flush();
}

QJsonObject LocalClient::initialize(const QString &protocolVersion)
{
    const QJsonObject r =
            request(QStringLiteral("initialize"),
                    { { QStringLiteral("protocolVersion"), protocolVersion },
                      { QStringLiteral("capabilities"), QJsonObject() },
                      { QStringLiteral("clientInfo"),
                        QJsonObject{ { QStringLiteral("name"), QStringLiteral("gtest") },
                                     { QStringLiteral("version"), QStringLiteral("1") } } } });
    notify(QStringLiteral("notifications/initialized"));
    return r;
}

QJsonObject LocalClient::callTool(const QString &name, const QJsonObject &arguments, int timeoutMs)
{
    const QJsonObject r = request(
            QStringLiteral("tools/call"),
            { { QStringLiteral("name"), name }, { QStringLiteral("arguments"), arguments } },
            timeoutMs);
    return r.value(QStringLiteral("result")).toObject();
}

QJsonObject LocalClient::callToolWithMeta(const QString &name, const QJsonObject &arguments,
                                          const QJsonObject &meta, int timeoutMs)
{
    const QJsonObject r = request(QStringLiteral("tools/call"),
                                  { { QStringLiteral("name"), name },
                                    { QStringLiteral("arguments"), arguments },
                                    { QStringLiteral("_meta"), meta } },
                                  timeoutMs);
    return r.value(QStringLiteral("result")).toObject();
}

QString LocalClient::callToolText(const QString &name, const QJsonObject &arguments, int timeoutMs)
{
    return resultText(callTool(name, arguments, timeoutMs));
}

bool LocalClient::waitForNotification(const QString &method, int timeoutMs, qsizetype from)
{
    return waitUntil(
            [&] {
                for (qsizetype i = from; i < m_notifications.size(); ++i) {
                    if (m_notifications.at(i).value(QStringLiteral("method")).toString() == method)
                        return true;
                }
                return false;
            },
            timeoutMs);
}

QJsonObject LocalClient::notificationParams(const QString &method, qsizetype from) const
{
    for (qsizetype i = from; i < m_notifications.size(); ++i) {
        if (m_notifications.at(i).value(QStringLiteral("method")).toString() == method)
            return m_notifications.at(i).value(QStringLiteral("params")).toObject();
    }
    return { };
}

// ---------------------------------------------------------------------------

namespace {

/// Tries to parse one complete response from the front of `buf`.
bool parseResponse(QByteArray &buf, HttpResponse *out, bool closed)
{
    const qsizetype headEnd = buf.indexOf("\r\n\r\n");
    if (headEnd < 0)
        return false;
    const QList<QByteArray> lines = buf.left(headEnd).split('\n');
    HttpResponse r;
    r.status = lines.value(0).split(' ').value(1).toInt();
    for (qsizetype i = 1; i < lines.size(); ++i) {
        const qsizetype c = lines.at(i).indexOf(':');
        if (c > 0) {
            r.headers.insert(lines.at(i).left(c).trimmed().toLower(),
                             lines.at(i).mid(c + 1).trimmed());
        }
    }
    const qsizetype bodyStart = headEnd + 4;
    if (r.headers.contains("content-length")) {
        const qsizetype len = r.headers.value("content-length").toLongLong();
        if (buf.size() < bodyStart + len)
            return false;
        r.body = buf.mid(bodyStart, len);
        buf.remove(0, bodyStart + len);
    } else if (r.status == 204 || r.status == 202) {
        buf.remove(0, bodyStart);
    } else {
        if (!closed)
            return false;
        r.body = buf.mid(bodyStart);
        buf.clear();
    }
    *out = std::move(r);
    return true;
}

} // namespace

QList<HttpResponse> rawHttp(quint16 port, const QByteArray &request, int count, int timeoutMs)
{
    QByteArray buf;
    QList<HttpResponse> out;
    bool closed = false;
    // Declared after everything its lambdas touch: it is destroyed first, and its
    // destructor can still emit disconnected().
    QTcpSocket socket;
    QObject::connect(&socket, &QTcpSocket::readyRead, [&] { buf += socket.readAll(); });
    QObject::connect(&socket, &QTcpSocket::disconnected, [&] { closed = true; });
    socket.connectToHost(QStringLiteral("127.0.0.1"), port);
    if (!waitUntil([&] { return socket.state() == QAbstractSocket::ConnectedState; }, timeoutMs))
        return out;
    socket.write(request);
    waitUntil(
            [&] {
                HttpResponse r;
                while (out.size() < count && parseResponse(buf, &r, closed))
                    out << r;
                return out.size() >= count || (closed && buf.isEmpty());
            },
            timeoutMs);
    return out;
}

HttpResponse http(quint16 port, const QByteArray &method, const QByteArray &path,
                  const QList<QPair<QByteArray, QByteArray>> &headers, const QByteArray &body,
                  int timeoutMs)
{
    QByteArray req = method + ' ' + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\n";
    for (const auto &h : headers)
        req += h.first + ": " + h.second + "\r\n";
    if (!body.isEmpty() || method == "POST")
        req += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
    req += "Connection: close\r\n\r\n" + body;
    const auto responses = rawHttp(port, req, 1, timeoutMs);
    return responses.isEmpty() ? HttpResponse() : responses.constFirst();
}

QJsonObject HttpClient::initialize()
{
    const QJsonObject msg{
        { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
        { QStringLiteral("id"), m_nextId++ },
        { QStringLiteral("method"), QStringLiteral("initialize") },
        { QStringLiteral("params"),
          QJsonObject{ { QStringLiteral("protocolVersion"), QStringLiteral("2025-06-18") } } }
    };
    const HttpResponse r = post(msg);
    m_session = r.header("mcp-session-id");
    return r.json();
}

QJsonObject HttpClient::request(const QString &method, const QJsonObject &params)
{
    QJsonObject msg{ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                     { QStringLiteral("id"), m_nextId++ },
                     { QStringLiteral("method"), method } };
    if (!params.isEmpty())
        msg.insert(QStringLiteral("params"), params);
    return post(msg).json();
}

HttpResponse HttpClient::post(const QJsonValue &body,
                              const QList<QPair<QByteArray, QByteArray>> &extraHeaders)
{
    QList<QPair<QByteArray, QByteArray>> headers{
        { "Content-Type", "application/json" }, { "Accept", "application/json, text/event-stream" }
    };
    if (!m_session.isEmpty())
        headers.append({ "Mcp-Session-Id", m_session });
    headers.append(extraHeaders);
    const QByteArray data = body.isArray()
            ? QJsonDocument(body.toArray()).toJson(QJsonDocument::Compact)
            : QJsonDocument(body.toObject()).toJson(QJsonDocument::Compact);
    return http(m_port, "POST", "/mcp", headers, data);
}

SseStream::SseStream(quint16 port, const QByteArray &session)
{
    QObject::connect(&m_socket, &QTcpSocket::readyRead, [this] { onReadyRead(); });
    QObject::connect(&m_socket, &QTcpSocket::connected, [this, session] {
        m_socket.write("GET /mcp HTTP/1.1\r\nHost: 127.0.0.1\r\nAccept: "
                       "text/event-stream\r\nMcp-Session-Id: "
                       + session + "\r\n\r\n");
    });
    m_socket.connectToHost(QStringLiteral("127.0.0.1"), port);
}

void SseStream::onReadyRead()
{
    m_buffer += m_socket.readAll();
    if (m_status == 0) {
        const qsizetype end = m_buffer.indexOf("\r\n\r\n");
        if (end < 0)
            return;
        m_status = m_buffer.left(end).split(' ').value(1).toInt();
        m_buffer.remove(0, end + 4);
    }
    qsizetype end = 0;
    while ((end = m_buffer.indexOf("\n\n")) >= 0) {
        const QByteArray block = m_buffer.left(end);
        m_buffer.remove(0, end + 2);
        for (const QByteArray &line : block.split('\n')) {
            if (line.startsWith("data: "))
                m_messages << QJsonDocument::fromJson(line.mid(6)).object();
        }
    }
}

int SseStream::waitForStatus(int timeoutMs)
{
    waitUntil([this] { return m_status != 0 || isClosed(); }, timeoutMs);
    return m_status;
}

bool SseStream::waitForMessage(const QString &method, int timeoutMs)
{
    return waitUntil(
            [&] {
                return std::any_of(
                        m_messages.cbegin(), m_messages.cend(), [&](const QJsonObject &m) {
                            return m.value(QStringLiteral("method")).toString() == method;
                        });
            },
            timeoutMs);
}

} // namespace SondeTest
