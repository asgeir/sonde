/// @file daemonclient.cpp
/// @brief The viewer's own MCP session with the application (design 0071).

#include "daemonclient.h"

#include "upstream.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QTimer>

#include <utility>

namespace Sonde::Viewer {

namespace {

/// @brief A JSON-RPC error response with @p message, for a request that never got one.
QJsonObject errorResponse(const QString &message)
{
    return { { QStringLiteral("error"),
               QJsonObject{ { QStringLiteral("code"), -32000 },
                            { QStringLiteral("message"), message } } } };
}

} // namespace

DaemonClient::DaemonClient(Bridge::UpstreamFactory factory, QObject *parent)
    : QObject(parent), m_factory(std::move(factory))
{
}

DaemonClient::~DaemonClient()
{
    m_up.reset(); // its callbacks name this
}

void DaemonClient::open()
{
    close();
    m_refusal.clear();
    m_up = m_factory ? m_factory() : nullptr;
    if (!m_up)
        return;
    m_up->opened = [this] { onOpened(); };
    m_up->failed = [this](const Bridge::Failure &f) { onClosed(f.message); };
    m_up->closed = [this] { onClosed(QStringLiteral("the application closed the connection")); };
    m_up->readyRead = [this] { onReadyRead(); };
    m_up->bytesWritten = [] { };
    m_up->open();
}

void DaemonClient::close()
{
    if (m_up)
        onClosed(QStringLiteral("the viewer closed its connection to the application"));
}

void DaemonClient::request(const QString &method, const QJsonObject &params, Reply reply)
{
    const int id = ++m_nextId;
    m_pending.insert(id, Pending{ method, params, std::move(reply), false });
    if (m_ready) {
        send(id, method, params);
    } else if (!m_up) {
        // Not connected, and not connecting: the relay will open() when it connects.
        const Pending p = m_pending.take(id);
        p.reply(errorResponse(m_refusal.isEmpty()
                                      ? QStringLiteral("the application isn't connected")
                                      : m_refusal));
    } else {
        m_order << id;
    }
}

void DaemonClient::callTool(const QString &name, const QJsonObject &arguments, Reply reply,
                            const QJsonObject &meta)
{
    QJsonObject params{ { QStringLiteral("name"), name },
                        { QStringLiteral("arguments"), arguments } };
    if (!meta.isEmpty())
        params.insert(QStringLiteral("_meta"), meta);
    request(QStringLiteral("tools/call"), params, std::move(reply));
}

void DaemonClient::onOpened()
{
    m_initializeId = ++m_nextId;
    const QJsonObject params{
        { QStringLiteral("protocolVersion"), Bridge::protocolVersions().constFirst() },
        { QStringLiteral("capabilities"), QJsonObject() },
        { QStringLiteral("clientInfo"),
          QJsonObject{ { QStringLiteral("name"), QStringLiteral("sonde-viewer") },
                       { QStringLiteral("version"), QStringLiteral(SONDE_VIEWER_VERSION) } } }
    };
    send(m_initializeId, QStringLiteral("initialize"), params);
}

void DaemonClient::send(int id, const QString &method, const QJsonObject &params)
{
    if (const auto it = m_pending.find(id); it != m_pending.end())
        it->sent = true;
    m_up->write(Bridge::jsonLine({ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                                   { QStringLiteral("id"), id },
                                   { QStringLiteral("method"), method },
                                   { QStringLiteral("params"), params } }));
}

void DaemonClient::onReadyRead()
{
    m_buffer += m_up->readAll();
    for (qsizetype nl = m_buffer.indexOf('\n'); nl >= 0; nl = m_buffer.indexOf('\n')) {
        const QJsonObject m = QJsonDocument::fromJson(m_buffer.left(nl)).object();
        m_buffer.remove(0, nl + 1);
        if (m.contains(QStringLiteral("method"))) {
            if (!m.contains(QStringLiteral("id")) && notified)
                notified(m);
            continue; // the application asks the viewer nothing
        }
        const int id = m.value(QStringLiteral("id")).toInt(-1);
        if (id == m_initializeId) {
            if (!onInitialized(m))
                return; // refused: closed
            continue;
        }
        const auto it = m_pending.find(id);
        if (it == m_pending.end())
            continue;
        const Reply reply = std::move(it->reply);
        m_pending.erase(it);
        reply(m);
    }
}

bool DaemonClient::onInitialized(const QJsonObject &response)
{
    if (response.contains(QStringLiteral("error"))) {
        // Refused (design 0033's approval, say): the requests waiting fail with why, and so
        // do later ones, until the relay connects again.
        const QString why = response.value(QStringLiteral("error"))
                                    .toObject()
                                    .value(QStringLiteral("message"))
                                    .toString();
        m_refusal = QStringLiteral("the application refused the viewer's session: ") + why;
        onClosed(m_refusal);
        if (refused)
            refused(why);
        return false;
    }
    m_serverName = response.value(QStringLiteral("result"))
                           .toObject()
                           .value(QStringLiteral("serverInfo"))
                           .toObject()
                           .value(QStringLiteral("name"))
                           .toString();
    m_up->write(Bridge::jsonLine(
            { { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
              { QStringLiteral("method"), QStringLiteral("notifications/initialized") } }));
    m_ready = true;
    // ready() first: what it asks goes ahead of the requests that waited, which may depend
    // on it. The viewer learns the session's profile there, before a window that waited
    // describes an object's properties as writable or not.
    const QList<int> waitingIds = std::exchange(m_order, { });
    if (ready)
        ready();
    for (const int waiting : waitingIds) {
        const auto it = m_pending.constFind(waiting);
        if (it != m_pending.cend() && !it->sent)
            send(waiting, it->method, it->params);
    }
    return true;
}

void DaemonClient::onClosed(const QString &why)
{
    // Deleted on the next turn of the event loop: this may run inside one of its signals.
    if (const std::shared_ptr<Bridge::Upstream> up = std::move(m_up)) {
        up->opened = [] { };
        up->failed = [](const Bridge::Failure &) { };
        up->closed = [] { };
        up->readyRead = [] { };
        QTimer::singleShot(0, this, [up] { });
    }
    m_ready = false;
    m_buffer.clear();
    m_order.clear();
    const QHash<int, Pending> pending = std::exchange(m_pending, { });
    for (const Pending &p : pending)
        p.reply(errorResponse(why));
}

} // namespace Sonde::Viewer
