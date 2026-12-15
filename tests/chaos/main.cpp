// The chaos test (design 0029): random changes to a running application while random tool
// calls, cancellations and disconnections hit its Sonde server, with invariants checked after
// every step. Runs only in the disposable container tests/chaos/run.py starts.
//
//     sonde_chaos_tests [--seed N] [--steps N] [--force]
//
// SONDE_CHAOS_SEED and SONDE_CHAOS_STEPS set the same. SONDE_THREADED=1 puts the server's
// transports on a worker thread, as for the other tests.

#include <sonde/guitools.h>
#include <sonde/objecttree.h>
#include <sonde/qmltools.h>
#include <sonde/quickintegration.h>
#include <sonde/server.h>
#include <sonde/widgetsintegration.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QSet>
#include <QtCore/QRegularExpression>
#include <QtCore/QThread>
#include <QtCore/QThreadPool>
#include <QtGui/QAction>
#include <QtGui/QStandardItemModel>
#include <QtGui/QWindow>
#include <QtCore/QEventLoop>
#include <QtCore/QTimer>
#include <QtNetwork/QLocalSocket>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkProxy>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>
#include <QtQml/QQmlComponent>
#include <QtQml/QQmlEngine>
#include <QtQuick/QQuickItem>
#include <QtQuick/QQuickView>
#include <QtWidgets/QApplication>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListView>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QTableView>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QWidget>

#include <algorithm>
#include <cstdio>
#include <deque>
#include <functional>
#include <iterator>
#include <utility>
#include <atomic>
#include <memory>
#include <random>
#include <vector>

// A crash prints a backtrace: glibc's, and only when no sanitizer reports crashes itself.
#if defined(__has_feature)
#  if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#    define SONDE_CHAOS_SANITIZED 1
#  endif
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#  define SONDE_CHAOS_SANITIZED 1
#endif
#if defined(__GLIBC__) && !defined(SONDE_CHAOS_SANITIZED)
#  define SONDE_CHAOS_BACKTRACE 1
#  include <array>
#  include <csignal>
#  include <execinfo.h>
#  include <unistd.h>
#endif

namespace {

/// @brief How long a request may go unanswered before it counts as lost.
constexpr qint64 kResponseTimeoutMs = 20000;
/// @brief Lines of the operation log printed on a failure.
constexpr std::size_t kLogLines = 200;
/// @brief The error that answers a cancelled request alone in an HTTP POST (design 0074).
constexpr int kCancelledCode = -31004;

/// @brief The seeded source of every random choice.
class Random
{
public:
    /// @brief Seeds it with @p seed.
    explicit Random(quint64 seed) : m_engine(seed) { }

    /// @brief An integer in [@p low, @p high].
    int between(int low, int high)
    {
        return std::uniform_int_distribution<int>(low, high)(m_engine);
    }
    /// @brief True with probability @p p.
    bool chance(double p) { return std::bernoulli_distribution(p)(m_engine); }
    /// @brief An element of @p list (which must not be empty).
    template <typename T>
    const T &pick(const QList<T> &list)
    {
        return list.at(between(0, static_cast<int>(list.size()) - 1));
    }

private:
    std::mt19937_64 m_engine; ///< The generator.
};

/// @brief The last operations, for the failure report.
class Log
{
public:
    /// @brief Records one operation.
    void add(int step, const QString &what, const QJsonValue &detail = { })
    {
        QJsonObject line{ { QStringLiteral("step"), step }, { QStringLiteral("op"), what } };
        if (!detail.isUndefined())
            line.insert(QStringLiteral("detail"), detail);
        m_lines.push_back(QString::fromUtf8(QJsonDocument(line).toJson(QJsonDocument::Compact)));
        if (m_lines.size() > kLogLines)
            m_lines.pop_front();
    }
    /// @brief The recorded lines, oldest first.
    const std::deque<QString> &lines() const { return m_lines; }

private:
    std::deque<QString> m_lines; ///< At most kLogLines.
};

/// @brief What went wrong, if anything: the first violation ends the run.
struct Verdict
{
    QString violation; ///< Empty while all is well.
    /// @brief Records @p what, unless something was recorded already.
    void fail(const QString &what)
    {
        if (violation.isEmpty())
            violation = what;
    }
};

/// @brief One request in flight.
struct Pending
{
    QString method; ///< JSON-RPC method.
    QString tool; ///< For tools/call, the tool.
    qint64 sentMs = 0; ///< When it was sent.
    bool cancelled = false; ///< Whether a cancellation was sent for it.
};

/// @brief An MCP client that checks what comes back (invariants 2 and 3). Subclasses carry the
///        messages: the local socket, or HTTP.
class Client : public QObject
{
public:
    /// @brief Reports violations to @p verdict, timing requests with @p clock.
    Client(Verdict *verdict, QElapsedTimer *clock) : m_verdict(verdict), m_clock(clock) { }

    /// @brief Whether it can still send.
    virtual bool connected() const = 0;
    /// @brief The transport's name, for the log.
    virtual QString kind() const = 0;
    /// @brief Whether a cancelled request gets an error answer here (HTTP, design 0074).
    virtual bool answersCancelled() const { return false; }

    /// @brief Sends a request; returns its id.
    int send(const QString &method, const QJsonObject &params = { }, const QString &tool = { })
    {
        const int id = m_nextId++;
        m_pending.insert(id, Pending{ method, tool, m_clock->elapsed(), false });
        transmit({ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                   { QStringLiteral("id"), id },
                   { QStringLiteral("method"), method },
                   { QStringLiteral("params"), params } },
                 id);
        return id;
    }

    /// @brief Sends a notification.
    void notify(const QString &method, const QJsonObject &params = { })
    {
        transmit({ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                   { QStringLiteral("method"), method },
                   { QStringLiteral("params"), params } },
                 -1);
    }

    /// @brief Cancels request @p id, if it is still pending.
    void cancel(int id)
    {
        if (!m_pending.contains(id))
            return;
        m_pending[id].cancelled = true;
        notify(QStringLiteral("notifications/cancelled"), { { QStringLiteral("requestId"), id } });
    }

    /// @brief Ids still waiting for an answer.
    QList<int> pendingIds() const { return m_pending.keys(); }

    /// @brief Fails the verdict for requests unanswered past the timeout (cancelled ones aside).
    void checkTimeouts() const
    {
        for (auto it = m_pending.cbegin(); it != m_pending.cend(); ++it) {
            if (!it->cancelled && m_clock->elapsed() - it->sentMs > kResponseTimeoutMs) {
                m_verdict->fail(QStringLiteral("no response in %1 ms to %2 %3 (id %4, %5)")
                                        .arg(kResponseTimeoutMs)
                                        .arg(it->method, it->tool)
                                        .arg(it.key())
                                        .arg(kind()));
            }
        }
    }

    /// @brief Whether everything not cancelled has been answered.
    bool settled() const
    {
        return std::all_of(m_pending.cbegin(), m_pending.cend(),
                           [](const Pending &p) { return p.cancelled; });
    }

    /// @brief Drops the connection: pending requests are forgotten (no answer is owed).
    virtual void disconnectNow() { m_pending.clear(); }

    /// @brief The texts of the last results, for harvesting ids and window titles.
    QStringList takeTexts() { return std::exchange(m_texts, { }); }

    QJsonArray tools; ///< The last tools/list result.
    int results = 0; ///< tools/call results received.
    int toolErrors = 0; ///< Of those, the ones with isError.

protected:
    /// @brief Sends @p message; @p id is its request id, or -1 for a notification.
    virtual void transmit(const QJsonObject &message, int id) = 0;

    /// @brief Records a violation.
    void fail(const QString &what) const { m_verdict->fail(what); }

    /// @brief Forgets request @p id: its answer will never come, and none is owed.
    void forget(int id) { m_pending.remove(id); }

    /// @brief Checks one message from the server.
    void handle(const QByteArray &bytes)
    {
        QJsonParseError error{ };
        const QJsonDocument doc = QJsonDocument::fromJson(bytes, &error);
        if (error.error != QJsonParseError::NoError || !doc.isObject()) {
            fail(QStringLiteral("not a JSON object (%1): %2")
                         .arg(kind(), QString::fromUtf8(bytes.left(200))));
            return;
        }
        const QJsonObject m = doc.object();
        if (!m.contains(QStringLiteral("id"))) {
            if (!m.contains(QStringLiteral("method")))
                fail(QStringLiteral("a message with neither id nor method (%1)").arg(kind()));
            return; // a notification
        }
        const int id = m.value(QStringLiteral("id")).toInt(-1);
        if (!m_pending.contains(id)) {
            fail(QStringLiteral("a response to id %1, which isn't pending (a second response, or "
                                "one never asked for; %2)")
                         .arg(id)
                         .arg(kind()));
            return;
        }
        const Pending p = m_pending.take(id);
        if (m.contains(QStringLiteral("error"))) {
            // A cancelled request alone in an HTTP POST is answered with -31004, since the
            // POST needs an answer (design 0074); on the local socket it gets none.
            const int code = m.value(QStringLiteral("error"))
                                     .toObject()
                                     .value(QStringLiteral("code"))
                                     .toInt();
            if (code == kCancelledCode) {
                if (!p.cancelled || !answersCancelled()) {
                    fail(QStringLiteral("a cancelled-request error for %1 %2, which %3 (%4)")
                                 .arg(p.method, p.tool,
                                      p.cancelled ? QStringLiteral("this transport never sends")
                                                  : QStringLiteral("wasn't cancelled"),
                                      kind()));
                }
                return;
            }
            // Only dispatch may refuse a tools/call; it never does for these arguments.
            if (p.method == QLatin1StringView("tools/call")
                || p.method == QLatin1StringView("initialize")) {
                fail(QStringLiteral("a protocol error for %1 %2 (%3): %4")
                             .arg(p.method, p.tool, kind(),
                                  QString::fromUtf8(
                                          QJsonDocument(m).toJson(QJsonDocument::Compact))));
            }
            return;
        }
        const QJsonObject result = m.value(QStringLiteral("result")).toObject();
        if (p.method == QLatin1StringView("tools/call")) {
            ++results;
            if (result.value(QStringLiteral("isError")).toBool())
                ++toolErrors;
            if (!result.value(QStringLiteral("content")).isArray()) {
                fail(QStringLiteral("a tools/call result without content, from %1 (%2)")
                             .arg(p.tool, kind()));
                return;
            }
            for (const auto &block : result.value(QStringLiteral("content")).toArray()) {
                if (block.toObject().value(QStringLiteral("type")).toString()
                    == QLatin1StringView("text"))
                    m_texts.append(block.toObject().value(QStringLiteral("text")).toString());
            }
        }
        if (p.method == QLatin1StringView("tools/list"))
            tools = result.value(QStringLiteral("tools")).toArray();
    }

    /// @brief The initialize request's parameters.
    static QJsonObject initializeParams()
    {
        return { { QStringLiteral("protocolVersion"), QStringLiteral("2025-06-18") },
                 { QStringLiteral("capabilities"), QJsonObject() },
                 { QStringLiteral("clientInfo"),
                   QJsonObject{ { QStringLiteral("name"), QStringLiteral("chaos") },
                                { QStringLiteral("version"), QStringLiteral("1") } } } };
    }

private:
    QHash<int, Pending> m_pending; ///< Requests awaiting an answer.
    QStringList m_texts; ///< Text results not yet taken.
    int m_nextId = 1; ///< Next request id.
    Verdict *m_verdict; ///< Where violations go.
    QElapsedTimer *m_clock; ///< The run's clock.
};

/// @brief A client on the local socket: newline-delimited JSON.
class LocalClient : public Client
{
public:
    /// @brief Connects to @p name and initializes.
    LocalClient(const QString &name, Verdict *verdict, QElapsedTimer *clock)
        : Client(verdict, clock)
    {
        connect(&m_socket, &QLocalSocket::readyRead, this, [this] { read(); });
        m_socket.connectToServer(name);
        m_socket.waitForConnected(3000);
        send(QStringLiteral("initialize"), initializeParams());
        notify(QStringLiteral("notifications/initialized"));
    }

    bool connected() const override { return m_socket.state() == QLocalSocket::ConnectedState; }
    QString kind() const override { return QStringLiteral("local socket"); }

    void disconnectNow() override
    {
        Client::disconnectNow();
        m_socket.disconnectFromServer();
    }

protected:
    void transmit(const QJsonObject &message, int) override
    {
        if (connected())
            m_socket.write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
    }

private:
    /// @brief Reads and checks whole lines.
    void read()
    {
        m_buffer += m_socket.readAll();
        qsizetype newline = 0;
        while ((newline = m_buffer.indexOf('\n')) >= 0) {
            const QByteArray line = m_buffer.left(newline);
            m_buffer.remove(0, newline + 1);
            if (!line.trimmed().isEmpty())
                handle(line);
        }
    }

    QLocalSocket m_socket; ///< The connection.
    QByteArray m_buffer; ///< Unread input.
};

/// @brief A client over Streamable HTTP: a session, requests as POSTs, an optional SSE stream.
class HttpClient : public Client
{
public:
    /// @brief Starts a session with the server on 127.0.0.1:@p port.
    HttpClient(quint16 port, Verdict *verdict, QElapsedTimer *clock)
        : Client(verdict, clock), m_url(QStringLiteral("http://127.0.0.1:%1/mcp").arg(port))
    {
        m_network.setProxy(QNetworkProxy::NoProxy);
        // initialize, waited for: every later request needs the session id it returns.
        QNetworkReply *reply = post({ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                                      { QStringLiteral("id"), 0 },
                                      { QStringLiteral("method"), QStringLiteral("initialize") },
                                      { QStringLiteral("params"), initializeParams() } });
        QEventLoop loop;
        connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        QTimer::singleShot(5000, &loop, &QEventLoop::quit);
        loop.exec();
        m_session = reply->rawHeader("Mcp-Session-Id");
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        reply->deleteLater();
        if (status != 200 || m_session.isEmpty()) {
            fail(QStringLiteral("HTTP initialize failed: status %1").arg(status));
            return;
        }
        notify(QStringLiteral("notifications/initialized"));
    }

    bool connected() const override { return !m_session.isEmpty() && !m_dropped; }
    QString kind() const override { return QStringLiteral("HTTP"); }
    bool answersCancelled() const override { return true; }
    /// @brief The session id, so the run can end a session it abandoned.
    QByteArray session() const { return m_session; }

    /// @brief Abandons every request in flight (as a client that goes away does); the session
    ///        stays, until ended.
    void disconnectNow() override
    {
        Client::disconnectNow();
        m_dropped = true;
        // Taken out first: abort() emits finished at once, and finished() edits m_inFlight.
        const QList<QPointer<QNetworkReply>> inFlight = std::exchange(m_inFlight, { });
        for (const QPointer<QNetworkReply> &r : inFlight) {
            if (r)
                r->abort();
        }
        closeStream();
    }

    /// @brief Ends the session with DELETE, as a polite client does.
    void endSession()
    {
        disconnectNow();
        m_ended = true;
        QNetworkReply *reply = m_network.sendCustomRequest(baseRequest(), "DELETE");
        // The flags are shared, not members: the reply can outlive this client, if the run
        // gives up waiting for it.
        connect(reply, &QNetworkReply::finished, reply,
                [reply, closed = m_closed, answered = m_deleteAnswered] {
                    if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200)
                        *closed = true;
                    *answered = true;
                    reply->deleteLater();
                });
    }

    /// @brief Whether endSession() was called.
    bool ended() const { return m_ended; }
    /// @brief Whether the server answered the DELETE with 200. Until then the session may
    ///        still be open.
    bool closed() const { return *m_closed; }
    /// @brief Whether the DELETE is still in flight. Until it finishes this client must stay:
    ///        destroying the network manager under a reply that Qt's HTTP thread is still
    ///        answering is a data race inside Qt Network.
    bool ending() const { return m_ended && !*m_deleteAnswered; }

    /// @brief Opens the SSE notification stream, or closes it if open.
    void toggleStream()
    {
        if (m_stream) {
            closeStream();
            return;
        }
        QNetworkRequest request = baseRequest();
        request.setRawHeader("Accept", "text/event-stream");
        m_stream = m_network.get(request);
        connect(m_stream, &QNetworkReply::readyRead, this, [this] { readStream(); });
    }

protected:
    void transmit(const QJsonObject &message, int id) override
    {
        if (!connected())
            return;
        QNetworkReply *reply = post(message);
        m_inFlight.append(reply);
        connect(reply, &QNetworkReply::finished, this, [this, reply, id] { finished(reply, id); });
    }

private:
    /// @brief A request with the session's headers.
    QNetworkRequest baseRequest() const
    {
        QNetworkRequest request{ QUrl(m_url) };
        request.setHeader(QNetworkRequest::ContentTypeHeader,
                          QByteArrayLiteral("application/json"));
        request.setRawHeader("Accept", "application/json, text/event-stream");
        if (!m_session.isEmpty())
            request.setRawHeader("Mcp-Session-Id", m_session);
        return request;
    }

    /// @brief POSTs @p message.
    QNetworkReply *post(const QJsonObject &message)
    {
        return m_network.post(baseRequest(), QJsonDocument(message).toJson(QJsonDocument::Compact));
    }

    /// @brief Checks the answer to request @p id (-1: a notification).
    void finished(QNetworkReply *reply, int id)
    {
        reply->deleteLater();
        m_inFlight.removeIf([reply](const QPointer<QNetworkReply> &r) { return r == reply || !r; });
        if (reply->error() == QNetworkReply::OperationCanceledError)
            return; // abandoned by disconnectNow()
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray body = reply->readAll();
        if (id < 0) {
            if (status != 202)
                fail(QStringLiteral("HTTP %1 for a notification (202 expected)").arg(status));
            return;
        }
        if (status != 200) {
            fail(QStringLiteral("HTTP %1 for request %2: %3")
                         .arg(status)
                         .arg(id)
                         .arg(QString::fromUtf8(body.left(200))));
            forget(id);
            return;
        }
        handle(body);
    }

    /// @brief Checks every event on the stream: each must be a JSON-RPC notification.
    void readStream()
    {
        m_streamBuffer += m_stream->readAll();
        qsizetype end = 0;
        while ((end = m_streamBuffer.indexOf("\n\n")) >= 0) {
            const QByteArray event = m_streamBuffer.left(end);
            m_streamBuffer.remove(0, end + 2);
            for (const QByteArray &line : event.split('\n')) {
                if (line.startsWith("data:"))
                    handle(line.mid(5).trimmed());
            }
        }
    }

    /// @brief Closes the SSE stream, if open.
    void closeStream()
    {
        if (m_stream) {
            m_stream->abort();
            m_stream->deleteLater();
        }
        m_stream = nullptr;
        m_streamBuffer.clear();
    }

    QNetworkAccessManager m_network; ///< HTTP.
    QString m_url; ///< The endpoint.
    QByteArray m_session; ///< Mcp-Session-Id.
    QList<QPointer<QNetworkReply>> m_inFlight; ///< Requests awaiting their reply.
    QPointer<QNetworkReply> m_stream; ///< The SSE stream, while open.
    QByteArray m_streamBuffer; ///< Unread stream input.
    bool m_dropped = false; ///< Whether disconnectNow() was called.
    bool m_ended = false; ///< Whether endSession() was called.
    std::shared_ptr<bool> m_closed = std::make_shared<bool>(false); ///< See closed().
    std::shared_ptr<bool> m_deleteAnswered = std::make_shared<bool>(false); ///< See ending().
};

/// @brief QML for agent windows the driver opens.
const QStringList kAgentQml{
    QStringLiteral("import QtQuick\nRectangle { width: 120; height: 60; color: 'teal' }"),
    QStringLiteral("import QtQuick\nItem { width: 100; height: 50; Text { text: 'chaos' } }"),
    QStringLiteral(
            "import QtQuick\nItem { Connections { target: sonde; function onEvent(e) {} } }"),
    QStringLiteral("import QtQuick\nItem { width: 50; height: 50; Timer { interval: 5; running: "
                   "true; repeat: true } }"),
};

/// @brief A thread whose run() loops without an event loop, as a decoder's might (design 0060).
class NoLoopThread : public QThread
{
public:
    /// @brief Ends run().
    void finish() { m_stop = true; }

protected:
    /// @brief Waits for finish(), running no event loop.
    void run() override
    {
        while (!m_stop)
            QThread::msleep(5);
    }

private:
    std::atomic<bool> m_stop = false; ///< Set by finish().
};

/// @brief The roots provider that hands Sonde the worker objects.
QString workerRootsKey()
{
    return QStringLiteral("chaos-workers");
}

/// @brief The application the tools look at, and the changes made to it (the mutator).
class World
{
public:
    /// @brief Builds the starting application.
    explicit World(Random *random) : m_random(random)
    {
        m_main = new QWidget;
        m_main->setObjectName(QStringLiteral("chaosMain"));
        m_main->setWindowTitle(QStringLiteral("Chaos"));
        m_layout = new QVBoxLayout(m_main);
        for (int i = 0; i < 3; ++i)
            m_models.append(newModel());
        auto *list = new QListView;
        list->setModel(m_models.first());
        m_layout->addWidget(list);
        m_views.append(list);
        auto *table = new QTableView;
        table->setModel(m_models.at(1));
        m_layout->addWidget(table);
        m_views.append(table);
        m_main->resize(400, 400);
        m_main->show();

        m_quick = std::make_unique<QQuickView>();
        m_quick->setTitle(QStringLiteral("Chaos Quick"));
        m_quick->setResizeMode(QQuickView::SizeRootObjectToView);
        auto *component = new QQmlComponent(m_quick->engine(), m_quick.get());
        component->setData(QByteArrayLiteral("import QtQuick\nRectangle { objectName: 'quickRoot'; "
                                             "width: 300; height: 300; ListView { objectName: "
                                             "'quickList'; anchors.fill: parent; delegate: Text { "
                                             "text: display } } }"),
                           QUrl());
        m_quick->setContent(QUrl(), component, component->create());
        if (QQuickItem *root = m_quick->rootObject())
            m_quickList = root->findChild<QObject *>(QStringLiteral("quickList"));
        if (m_quickList)
            m_quickList->setProperty("model", QVariant::fromValue<QObject *>(m_models.at(2)));
        m_quick->show();

        // Worker threads (design 0060): two with an event loop, one without, and objects on
        // them that Sonde finds through a roots provider, from this thread's list of them.
        for (int i = 1; i <= 2; ++i) {
            auto thread = std::make_unique<QThread>();
            thread->setObjectName(QStringLiteral("chaos-worker-%1").arg(i));
            thread->start();
            auto *anchor = new QObject; // something to post work to on that thread
            anchor->moveToThread(thread.get());
            m_anchors << anchor;
            m_loops.push_back(std::move(thread));
        }
        m_noLoop.setObjectName(QStringLiteral("chaos-busy"));
        m_noLoop.start();
        for (int i = 1; i <= 3; ++i) {
            // Main-thread objects whose signal a worker emits.
            auto *action = new QAction(QStringLiteral("Action %1").arg(i), m_main);
            action->setObjectName(QStringLiteral("chaosAction%1").arg(i));
            m_main->addAction(action);
            m_actions << action;
        }
        Sonde::ObjectTree::addRootsProvider(workerRootsKey(), [this] {
            QObjectList out;
            for (QTimer *w : std::as_const(m_workers))
                out << w;
            return out;
        });
        for (int i = 0; i < 4; ++i)
            addWorker();
    }

    World(const World &) = delete;
    World &operator=(const World &) = delete;

    /// @brief Closes and destroys everything.
    ~World()
    {
        // The workers: Sonde stops seeing them, their threads end, then they go from here.
        QThreadPool::globalInstance()->waitForDone();
        Sonde::ObjectTree::addRootsProvider(workerRootsKey(), [] { return QObjectList{ }; });
        // No worker moves from here on, and none is moving when a thread ends: a move posts
        // the worker's start to the thread it goes to, and posting to a thread while it
        // ends races with the destruction of its event dispatcher. Once each loop thread
        // has run what was before this, a move that began before the flag has finished.
        m_closing->store(true);
        for (QObject *anchor : std::as_const(m_anchors))
            QMetaObject::invokeMethod(anchor, [] { }, Qt::BlockingQueuedConnection);
        // A worker on a thread with an event loop has a running timer, which only its own
        // thread may stop: it is deleted there, before the thread ends. The others (here, or
        // on the thread without a loop, where none was started) go from here below.
        m_workers.removeIf([this](QTimer *w) {
            const QThread *where = w->thread();
            if (where == QThread::currentThread() || where == &m_noLoop)
                return false;
            QMetaObject::invokeMethod(w, [w] { delete w; }, Qt::BlockingQueuedConnection);
            return true;
        });
        for (const auto &thread : m_loops) {
            thread->quit();
            thread->wait();
        }
        m_noLoop.finish();
        m_noLoop.wait();
        qDeleteAll(m_workers);
        qDeleteAll(m_anchors);
        for (const QPointer<QWidget> &w : std::as_const(m_windows))
            delete w.data();
        m_quick.reset();
        delete m_main.data();
        for (const QPointer<QStandardItemModel> &m : std::as_const(m_models))
            delete m.data();
    }

    /// @brief Makes one random change, and says what it was.
    QString mutate()
    {
        prune();
        switch (m_random->between(0, 16)) {
        case 0:
            return addWidget();
        case 1:
            return removeWidget();
        case 2:
            return reparentWidget();
        case 3:
            return toggleVisible();
        case 4:
            return addRows();
        case 5:
            return removeRows();
        case 6:
            return resetModel();
        case 7:
            return swapModel();
        case 8:
            return addQuickItem();
        case 9:
            return removeQuickItem();
        case 10:
            return window();
        case 11:
            return addWorker();
        case 12:
            return removeWorker();
        case 13:
            return moveWorker();
        case 14:
            return emitFromPool();
        case 15:
            return busyThread();
        default:
            return stall();
        }
    }

private:
    /// @brief A model of a few rows.
    QStandardItemModel *newModel()
    {
        auto *model = new QStandardItemModel(m_random->between(0, 8), 2);
        for (int r = 0; r < model->rowCount(); ++r) {
            for (int c = 0; c < 2; ++c)
                model->setItem(r, c, new QStandardItem(QStringLiteral("%1,%2").arg(r).arg(c)));
        }
        return model;
    }

    /// @brief Drops pointers to objects the tools deleted.
    void prune()
    {
        m_widgets.removeIf([](const QPointer<QWidget> &w) { return w.isNull(); });
        m_windows.removeIf([](const QPointer<QWidget> &w) { return w.isNull(); });
        m_items.removeIf([](const QPointer<QQuickItem> &i) { return i.isNull(); });
        m_views.removeIf([](const QPointer<QAbstractItemView> &v) { return v.isNull(); });
    }

    /// @brief A container for a new widget: the main window or a dynamic window.
    QWidget *container()
    {
        if (!m_windows.isEmpty() && m_random->chance(0.4))
            return m_random->pick(m_windows);
        return m_main;
    }

    /// @brief Adds a button, line edit or label to a container.
    QString addWidget()
    {
        QWidget *parent = container();
        if (!parent)
            return QStringLiteral("add widget: no container");
        QWidget *w = nullptr;
        switch (m_random->between(0, 2)) {
        case 0:
            w = new QPushButton(QStringLiteral("Button %1").arg(m_counter++), parent);
            break;
        case 1:
            w = new QLineEdit(parent);
            break;
        default:
            w = new QLabel(QStringLiteral("Label %1").arg(m_counter++), parent);
        }
        w->setObjectName(QStringLiteral("chaos%1").arg(m_counter++));
        if (parent->layout())
            parent->layout()->addWidget(w);
        w->show();
        m_widgets.append(w);
        return QStringLiteral("add widget %1").arg(w->objectName());
    }

    /// @brief Deletes a widget, at once or later.
    QString removeWidget()
    {
        if (m_widgets.isEmpty())
            return QStringLiteral("remove widget: none");
        QWidget *w = m_random->pick(m_widgets);
        const QString name = w->objectName();
        if (m_random->chance(0.5))
            delete w;
        else
            w->deleteLater();
        return QStringLiteral("remove widget %1").arg(name);
    }

    /// @brief Moves a widget to another container.
    QString reparentWidget()
    {
        QWidget *parent = container();
        if (m_widgets.isEmpty() || !parent)
            return QStringLiteral("reparent widget: none");
        QWidget *w = m_random->pick(m_widgets);
        w->setParent(parent);
        w->show();
        return QStringLiteral("reparent widget %1").arg(w->objectName());
    }

    /// @brief Shows or hides a widget.
    QString toggleVisible()
    {
        if (m_widgets.isEmpty())
            return QStringLiteral("toggle: none");
        QWidget *w = m_random->pick(m_widgets);
        w->setVisible(!w->isVisible());
        return QStringLiteral("toggle %1").arg(w->objectName());
    }

    /// @brief A model that still exists, or nullptr.
    QStandardItemModel *someModel()
    {
        m_models.removeIf([](const QPointer<QStandardItemModel> &m) { return m.isNull(); });
        return m_models.isEmpty() ? nullptr : m_random->pick(m_models).data();
    }

    /// @brief Inserts rows into a model.
    QString addRows()
    {
        QStandardItemModel *m = someModel();
        if (!m)
            return QStringLiteral("add rows: no model");
        const int count = m_random->between(1, 5);
        const int at = m_random->between(0, m->rowCount());
        for (int i = 0; i < count; ++i)
            m->insertRow(at,
                         { new QStandardItem(QStringLiteral("new")),
                           new QStandardItem(QStringLiteral("row")) });
        return QStringLiteral("add %1 rows at %2").arg(count).arg(at);
    }

    /// @brief Removes rows from a model.
    QString removeRows()
    {
        QStandardItemModel *m = someModel();
        if (!m || m->rowCount() == 0)
            return QStringLiteral("remove rows: none");
        const int at = m_random->between(0, m->rowCount() - 1);
        const int count = m_random->between(1, m->rowCount() - at);
        m->removeRows(at, count);
        return QStringLiteral("remove %1 rows at %2").arg(count).arg(at);
    }

    /// @brief Clears a model.
    QString resetModel()
    {
        QStandardItemModel *m = someModel();
        if (!m)
            return QStringLiteral("reset: no model");
        m->clear();
        m->setColumnCount(2);
        return QStringLiteral("reset a model");
    }

    /// @brief Gives a view, or the Quick list, another model.
    QString swapModel()
    {
        QStandardItemModel *m = someModel();
        if (!m)
            return QStringLiteral("swap: no model");
        if (m_quickList && m_random->chance(0.4)) {
            m_quickList->setProperty("model", QVariant::fromValue<QObject *>(m));
            return QStringLiteral("swap the Quick list's model");
        }
        if (m_views.isEmpty())
            return QStringLiteral("swap: no view");
        m_random->pick(m_views)->setModel(m);
        return QStringLiteral("swap a view's model");
    }

    /// @brief Adds a Qt Quick item under the root or another item.
    QString addQuickItem()
    {
        QQuickItem *root = m_quick ? m_quick->rootObject() : nullptr;
        if (!root)
            return QStringLiteral("add item: no root");
        QQuickItem *parent = (!m_items.isEmpty() && m_random->chance(0.5))
                ? m_random->pick(m_items).data()
                : root;
        QQmlComponent component(m_quick->engine());
        component.setData(QByteArrayLiteral("import QtQuick\nRectangle { width: 20; height: 20; "
                                            "MouseArea { anchors.fill: parent } }"),
                          QUrl());
        auto *item = qobject_cast<QQuickItem *>(component.create());
        if (!item)
            return QStringLiteral("add item: failed");
        item->setObjectName(QStringLiteral("item%1").arg(m_counter++));
        item->setParentItem(parent);
        item->setParent(parent);
        item->setPosition(QPointF(m_random->between(0, 250), m_random->between(0, 250)));
        m_items.append(item);
        return QStringLiteral("add item %1").arg(item->objectName());
    }

    /// @brief Deletes a Qt Quick item, later.
    QString removeQuickItem()
    {
        if (m_items.isEmpty())
            return QStringLiteral("remove item: none");
        QQuickItem *item = m_random->pick(m_items);
        const QString name = item->objectName();
        item->deleteLater();
        return QStringLiteral("remove item %1").arg(name);
    }

    /// @brief Opens a window, or closes or deletes one.
    QString window()
    {
        if (!m_windows.isEmpty() && m_random->chance(0.5)) {
            QWidget *w = m_random->pick(m_windows);
            const QString title = w->windowTitle();
            if (m_random->chance(0.5))
                w->close();
            else
                delete w;
            return QStringLiteral("close window %1").arg(title);
        }
        auto *w = new QWidget;
        w->setWindowTitle(QStringLiteral("Window %1").arg(m_counter++));
        w->setObjectName(QStringLiteral("window%1").arg(m_counter++));
        new QVBoxLayout(w);
        w->resize(m_random->between(50, 300), m_random->between(50, 300));
        w->show();
        m_windows.append(w);
        return QStringLiteral("open window %1").arg(w->windowTitle());
    }

    /// @brief A thread for a worker: this one, a worker thread, or (rarely) the one without
    ///        an event loop.
    QThread *workerThread()
    {
        const int which = m_random->between(0, 9);
        if (which == 0)
            return &m_noLoop;
        if (which <= 2)
            return QThread::currentThread();
        return m_loops.at(static_cast<std::size_t>(which % 2)).get();
    }

    /// @brief Workers that can still be reached with posted work: not on the thread
    ///        without an event loop, and not moving. A move hands the work posted to its
    ///        worker after it to the thread it goes to, inside moveToThread(): run there at
    ///        once, a removal deleted the worker, or another move moved it again, while the
    ///        first was still in moveToThread() on the old thread (TSan, 2026-12-15).
    QList<QTimer *> reachableWorkers() const
    {
        QList<QTimer *> out;
        for (QTimer *w : m_workers) {
            if (m_where.value(w) != &m_noLoop && !m_moving->contains(w))
                out << w;
        }
        return out;
    }

    /// @brief A timer on a worker thread, counting its ticks in a dynamic property there:
    ///        state its thread changes, which reading it from here would race with.
    QString addWorker()
    {
        auto *w = new QTimer;
        w->setObjectName(QStringLiteral("chaosWorker%1").arg(m_counter++));
        w->setInterval(m_random->between(5, 20));
        QObject::connect(w, &QTimer::timeout, w,
                         [w] { w->setProperty("ticks", w->property("ticks").toInt() + 1); });
        QThread *where = workerThread();
        if (where != QThread::currentThread())
            w->moveToThread(where);
        QMetaObject::invokeMethod(w, qOverload<>(&QTimer::start), Qt::QueuedConnection);
        m_workers << w;
        m_where.insert(w, where);
        return QStringLiteral("add worker %1 on %2").arg(w->objectName(), where->objectName());
    }

    /// @brief Deletes a worker on its own thread, once Sonde no longer finds it.
    QString removeWorker()
    {
        const QList<QTimer *> reachable = reachableWorkers();
        if (reachable.isEmpty())
            return QStringLiteral("remove worker: none");
        QTimer *w = m_random->pick(reachable);
        const QString name = w->objectName();
        m_workers.removeOne(w);
        m_where.remove(w);
        QMetaObject::invokeMethod(w, [w] { delete w; }, Qt::QueuedConnection);
        return QStringLiteral("remove worker %1").arg(name);
    }

    /// @brief Moves a worker to another thread, from its own.
    QString moveWorker()
    {
        const QList<QTimer *> reachable = reachableWorkers();
        if (reachable.isEmpty())
            return QStringLiteral("move worker: none");
        QTimer *w = m_random->pick(reachable);
        QThread *to = workerThread();
        m_moving->insert(w);
        QMetaObject::invokeMethod(
                w,
                [w, to, closing = m_closing, moving = m_moving, main = m_main] {
                    if (closing->load())
                        return;
                    w->stop();
                    w->moveToThread(to);
                    QMetaObject::invokeMethod(w, qOverload<>(&QTimer::start), Qt::QueuedConnection);
                    // The last use of w here: from now on it may be posted to again.
                    QMetaObject::invokeMethod(
                            main.data(), [w, moving] { moving->remove(w); }, Qt::QueuedConnection);
                },
                Qt::QueuedConnection);
        m_where.insert(w, to);
        return QStringLiteral("move worker %1 to %2").arg(w->objectName(), to->objectName());
    }

    /// @brief Emits a main-thread action's triggered() from a thread of the pool.
    QString emitFromPool()
    {
        QAction *action = m_random->pick(m_actions);
        QThreadPool::globalInstance()->start([action] {
            QMetaObject::invokeMethod(action, "triggered", Qt::DirectConnection,
                                      Q_ARG(bool, false));
        });
        return QStringLiteral("emit %1 from the pool").arg(action->objectName());
    }

    /// @brief Keeps a worker thread busy, away from its event loop, for a moment.
    QString busyThread()
    {
        QObject *anchor = m_random->pick(m_anchors);
        const int ms = m_random->between(20, 300);
        QMetaObject::invokeMethod(
                anchor, [ms] { QThread::msleep(static_cast<unsigned long>(ms)); },
                Qt::QueuedConnection);
        return QStringLiteral("busy worker thread %1 ms").arg(ms);
    }

    /// @brief Blocks the main thread for a moment.
    QString stall()
    {
        const int ms = m_random->between(20, 300);
        QThread::msleep(static_cast<unsigned long>(ms));
        return QStringLiteral("stall %1 ms").arg(ms);
    }

    Random *m_random; ///< Choices.
    QPointer<QWidget> m_main; ///< The main window.
    QVBoxLayout *m_layout = nullptr; ///< Its layout.
    std::unique_ptr<QQuickView> m_quick; ///< The Qt Quick window.
    QPointer<QObject> m_quickList; ///< Its ListView.
    QList<QPointer<QWidget>> m_widgets; ///< Widgets added.
    QList<QPointer<QWidget>> m_windows; ///< Windows opened.
    QList<QPointer<QQuickItem>> m_items; ///< Quick items added.
    QList<QPointer<QStandardItemModel>> m_models; ///< Models.
    QList<QPointer<QAbstractItemView>> m_views; ///< Widget item views.
    int m_counter = 0; ///< For unique names.
    std::vector<std::unique_ptr<QThread>> m_loops; ///< Worker threads with an event loop.
    NoLoopThread m_noLoop; ///< A worker thread without one.
    QList<QObject *> m_anchors; ///< One on each loop thread, to post work to.
    QList<QTimer *> m_workers; ///< The worker objects; what the roots provider gives.
    QHash<QTimer *, QThread *> m_where; ///< The thread each was last sent to.
    /// @brief Workers whose move hasn't finished, which nothing else is posted to. Used on
    ///        the main thread only; shared with the moves, which end by posting there.
    std::shared_ptr<QSet<QTimer *>> m_moving = std::make_shared<QSet<QTimer *>>();
    /// @brief Set once the world is closing: a worker's move still on its way does nothing.
    std::shared_ptr<std::atomic<bool>> m_closing = std::make_shared<std::atomic<bool>>(false);
    QList<QAction *> m_actions; ///< Main-thread objects whose signal a worker emits.
};

/// @brief Arguments for a tool, drawn from its schema (design 0029, decision 1).
class Arguments
{
public:
    /// @brief Uses @p random, and draws objects and windows from @p ids and @p windows.
    Arguments(Random *random, const QStringList *ids, const QStringList *windows)
        : m_random(random), m_ids(ids), m_windows(windows)
    {
    }

    /// @brief Arguments for @p tool.
    QJsonObject forTool(const QJsonObject &tool)
    {
        const QJsonObject schema = tool.value(QStringLiteral("inputSchema")).toObject();
        const QJsonObject properties = schema.value(QStringLiteral("properties")).toObject();
        QStringList required;
        for (const auto &r : schema.value(QStringLiteral("required")).toArray())
            required.append(r.toString());
        QJsonObject args;
        for (auto it = properties.begin(); it != properties.end(); ++it) {
            if (!required.contains(it.key()) && !m_random->chance(0.5))
                continue;
            args.insert(it.key(), value(it.key(), it.value().toObject()));
        }
        return args;
    }

private:
    /// @brief A value for argument @p name, as @p schema describes it.
    QJsonValue value(const QString &name, const QJsonObject &schema)
    {
        if (schema.contains(QStringLiteral("enum"))) {
            const QJsonArray values = schema.value(QStringLiteral("enum")).toArray();
            return values.at(m_random->between(0, static_cast<int>(values.size()) - 1));
        }
        const QString type = schema.value(QStringLiteral("type")).toString();
        if (type == QLatin1StringView("integer"))
            return integer(name);
        if (type == QLatin1StringView("number"))
            return m_random->between(0, 10) / 2.0;
        if (type == QLatin1StringView("boolean"))
            return m_random->chance(0.5);
        if (type == QLatin1StringView("array")) {
            QJsonArray items;
            const QJsonObject item = schema.value(QStringLiteral("items")).toObject();
            for (int i = m_random->between(0, 2); i > 0; --i)
                items.append(value(name, item));
            return items;
        }
        if (type == QLatin1StringView("object")) {
            QJsonObject objects; // ui_open's objects, {name: object spec}
            if (m_random->chance(0.6))
                objects.insert(QStringLiteral("thing"), object());
            return objects;
        }
        if (type.isEmpty()) // any JSON value (object_set's value)
            return m_random->chance(0.5) ? QJsonValue(m_random->between(0, 100))
                                         : QJsonValue(QStringLiteral("x"));
        return string(name);
    }

    /// @brief An integer for argument @p name, in a range that keeps tools quick.
    QJsonValue integer(const QString &name)
    {
        if (name == QLatin1StringView("x") || name == QLatin1StringView("y")
            || name.startsWith(QLatin1StringView("to")))
            return m_random->between(-10, 420);
        if (name == QLatin1StringView("settleMs"))
            return m_random->between(0, 100);
        if (name == QLatin1StringView("durationMs"))
            return m_random->between(50, 800);
        if (name.endsWith(QLatin1StringView("Ms")))
            return m_random->between(0, 300); // timeouts: keep tools quick
        if (name == QLatin1StringView("width") || name == QLatin1StringView("height"))
            return m_random->between(20, 600);
        return m_random->between(0, 20);
    }

    /// @brief An object spec: an id seen in results, or a made-up one.
    QString object()
    {
        static const QStringList specs{
            QStringLiteral("chaosMain"),        QStringLiteral("QPushButton"),
            QStringLiteral("QLineEdit"),        QStringLiteral("quickList"),
            QStringLiteral("QListView"),        QStringLiteral("QTableView"),
            QStringLiteral("@0xdeadbeef"),      QStringLiteral("QWidget[windowTitle=Chaos]"),
            QStringLiteral("chaosMain/QLabel"), QStringLiteral("nothing-like-it"),
            QStringLiteral("QTimer"),           QStringLiteral("chaosWorker1"),
            QStringLiteral("chaosWorker3"),     QStringLiteral("chaosAction1"),
        };
        if (!m_ids->isEmpty() && m_random->chance(0.6))
            return m_random->pick(*m_ids);
        return m_random->pick(specs);
    }

    /// @brief A string for argument @p name.
    QString string(const QString &name)
    {
        if (name == QLatin1StringView("object") || name == QLatin1StringView("root")
            || name == QLatin1StringView("toObject") || name == QLatin1StringView("exists")
            || name == QLatin1StringView("gone")) {
            return object();
        }
        if (name == QLatin1StringView("window") || name == QLatin1StringView("replace")) {
            if (!m_windows->isEmpty() && m_random->chance(0.7))
                return m_random->pick(*m_windows);
            return QStringLiteral("No Such Window");
        }
        if (name == QLatin1StringView("qml"))
            return m_random->pick(kAgentQml);
        if (name == QLatin1StringView("method")) {
            static const QStringList methods{
                QStringLiteral("update"), QStringLiteral("repaint"),    QStringLiteral("click"),
                QStringLiteral("toggle"), QStringLiteral("clearFocus"), QStringLiteral("show"),
                QStringLiteral("hide"),   QStringLiteral("close")
            };
            return m_random->pick(methods);
        }
        if (name == QLatin1StringView("expression")) {
            static const QStringList expressions{
                QStringLiteral("1 + 1"), QStringLiteral("objectName"), QStringLiteral("width * 2"),
                QStringLiteral("count"), QStringLiteral("undefinedThing.x")
            };
            return m_random->pick(expressions);
        }
        if (name == QLatin1StringView("keys")) {
            static const QStringList keys{ QStringLiteral("Return"), QStringLiteral("Tab"),
                                           QStringLiteral("a"),      QStringLiteral("Ctrl+A"),
                                           QStringLiteral("Escape"), QStringLiteral("Down") };
            return m_random->pick(keys);
        }
        if (name == QLatin1StringView("property")) {
            static const QStringList properties{
                QStringLiteral("enabled"), QStringLiteral("visible"),    QStringLiteral("text"),
                QStringLiteral("width"),   QStringLiteral("objectName"), QStringLiteral("nope")
            };
            return m_random->pick(properties);
        }
        if (name == QLatin1StringView("signal") || name == QLatin1StringView("signals"))
            return m_random->chance(0.5) ? QStringLiteral("clicked") : QStringLiteral("destroyed");
        static const QStringList words{ QStringLiteral("chaos"), QStringLiteral(""),
                                        QStringLiteral("hello"), QStringLiteral("éß✓"),
                                        QStringLiteral("x y z") };
        return m_random->pick(words);
    }

    Random *m_random; ///< Choices.
    const QStringList *m_ids; ///< Object ids seen in results.
    const QStringList *m_windows; ///< Window ids and titles seen in results.
};

/// @brief Whether the driver may call @p tool: not the ones that write files into the libraries.
bool callable(const QString &tool)
{
    return tool != QLatin1StringView("ui_template_save")
            && tool != QLatin1StringView("ui_template_delete");
}

/// @brief One run: a world, a server, clients, and the steps.
class Run
{
public:
    /// @brief Prepares a run of @p steps steps from @p seed.
    Run(quint64 seed, int steps)
        : m_seed(seed), m_steps(steps), m_random(seed), m_args(&m_random, &m_ids, &m_windows)
    {
    }

    /// @brief Runs it; returns whether every invariant held.
    bool exec()
    {
        m_clock.start();
        m_server = std::make_unique<Sonde::Server>();
        // A worker thread without an event loop answers within this (design 0060).
        Sonde::ServerLimits limits;
        limits.guiResponseTimeout = std::chrono::milliseconds(1000);
        m_server->setLimits(limits);
        Sonde::installStandardTools(*m_server);
        Sonde::installQmlTools(*m_server);
        m_name = QStringLiteral("sonde-chaos-%1-%2")
                         .arg(QCoreApplication::applicationPid())
                         .arg(m_seed);
        if (!m_server->listenHttp(QHostAddress::LocalHost, 0)) {
            std::fprintf(stderr, "cannot listen on HTTP\n");
            return false;
        }
        if (!m_server->listenLocal(m_name)) {
            std::fprintf(stderr, "cannot listen on %s\n", qPrintable(m_name));
            return false;
        }
        m_world = std::make_unique<World>(&m_random);
        connectClient();
        const int listId = m_clients.front()->send(QStringLiteral("tools/list"));
        settle([&] { return !m_clients.front()->pendingIds().contains(listId); }, 5000);
        m_tools = m_clients.front()->tools;
        if (m_tools.isEmpty()) {
            m_verdict.fail(QStringLiteral("tools/list gave no tools"));
            return report();
        }

        for (m_step = 1; m_step <= m_steps && m_verdict.violation.isEmpty(); ++m_step) {
            if (m_random.chance(0.4)) {
                m_log.add(m_step, QStringLiteral("mutate"), m_world->mutate());
                ++m_mutations;
            }
            if (m_random.chance(0.85))
                drive();
            spin(m_random.between(0, 25));
            harvest();
            for (const auto &c : m_clients)
                c->checkTimeouts();
        }
        finish();
        return report();
    }

private:
    /// @brief Connects a new client: on the local socket or over HTTP (the first, local).
    void connectClient()
    {
        if (!m_clients.empty() && m_random.chance(0.5)) {
            m_clients.push_back(
                    std::make_unique<HttpClient>(m_server->httpPort(), &m_verdict, &m_clock));
        } else {
            m_clients.push_back(std::make_unique<LocalClient>(m_name, &m_verdict, &m_clock));
        }
        m_log.add(m_step, QStringLiteral("connect"), m_clients.back()->kind());
    }

    /// @brief Takes @p client's counts, and remembers its HTTP session unless the server
    ///        confirmed its end: dropped without DELETE, or with a DELETE not yet answered.
    void retire(Client *client)
    {
        m_results += client->results;
        m_toolErrors += client->toolErrors;
        if (auto *http = dynamic_cast<HttpClient *>(client);
            http && !http->closed() && !http->session().isEmpty())
            m_abandoned.append(http->session());
    }

    /// @brief An HTTP client that is connected, or nullptr.
    HttpClient *someHttpClient()
    {
        QList<HttpClient *> http;
        for (const auto &c : m_clients) {
            if (auto *h = dynamic_cast<HttpClient *>(c.get()); h && h->connected())
                http.append(h);
        }
        return http.isEmpty() ? nullptr : m_random.pick(http);
    }

    /// @brief Ends the HTTP sessions clients abandoned without DELETE, as their expiry would.
    void endAbandonedSessions()
    {
        QNetworkAccessManager network;
        network.setProxy(QNetworkProxy::NoProxy);
        int open = 0;
        for (const QByteArray &session : std::as_const(m_abandoned)) {
            QNetworkRequest request{ QUrl(
                    QStringLiteral("http://127.0.0.1:%1/mcp").arg(m_server->httpPort())) };
            request.setRawHeader("Mcp-Session-Id", session);
            QNetworkReply *reply = network.sendCustomRequest(request, "DELETE");
            ++open;
            QObject::connect(reply, &QNetworkReply::finished, reply, [reply, &open] {
                --open;
                reply->deleteLater();
            });
        }
        settle([&] { return open == 0; }, 5000);
        m_abandoned.clear();
    }

    /// @brief Whether @p client is an HTTP client whose DELETE is still in flight.
    static bool isEnding(const Client *client)
    {
        const auto *http = dynamic_cast<const HttpClient *>(client);
        return http && http->ending();
    }

    /// @brief Retires and destroys the clients in m_ending whose DELETE has finished.
    void retireEnded()
    {
        const auto done = std::stable_partition(
                m_ending.begin(), m_ending.end(),
                [](const std::unique_ptr<Client> &c) { return isEnding(c.get()); });
        for (auto it = done; it != m_ending.end(); ++it)
            retire(it->get());
        m_ending.erase(done, m_ending.end());
    }

    /// @brief A connected client (connecting one if none is).
    Client *someClient()
    {
        // partition, not remove_if: the clients that went are still read below.
        const auto gone = std::stable_partition(
                m_clients.begin(), m_clients.end(),
                [](const std::unique_ptr<Client> &c) { return c->connected(); });
        for (auto it = gone; it != m_clients.end(); ++it) {
            if (isEnding(it->get()))
                m_ending.push_back(std::move(*it));
            else
                retire(it->get());
        }
        m_clients.erase(gone, m_clients.end());
        retireEnded();
        if (m_clients.empty())
            connectClient();
        return m_clients
                .at(static_cast<std::size_t>(
                        m_random.between(0, static_cast<int>(m_clients.size()) - 1)))
                .get();
    }

    /// @brief One client action (the driver).
    void drive()
    {
        const int what = m_random.between(0, 19);
        if (what == 0 && m_clients.size() < 4) {
            connectClient();
            return;
        }
        if (what == 1 && m_clients.size() > 1) {
            Client *c = someClient();
            m_log.add(m_step, QStringLiteral("disconnect"),
                      static_cast<int>(c->pendingIds().size()));
            c->disconnectNow();
            ++m_disconnects;
            return;
        }
        if (what == 4) {
            if (HttpClient *h = someHttpClient()) {
                h->toggleStream();
                m_log.add(m_step, QStringLiteral("toggle SSE stream"));
                ++m_streams;
                return;
            }
        }
        if (what == 5 && m_clients.size() > 1) {
            if (HttpClient *h = someHttpClient()) {
                m_log.add(m_step, QStringLiteral("end HTTP session"),
                          static_cast<int>(h->pendingIds().size()));
                h->endSession();
                ++m_disconnects;
                return;
            }
        }
        Client *c = someClient();
        const QJsonObject tool =
                m_tools.at(m_random.between(0, static_cast<int>(m_tools.size()) - 1)).toObject();
        const QString name = tool.value(QStringLiteral("name")).toString();
        if (!callable(name))
            return;
        const QJsonObject args = m_args.forTool(tool);
        const int id = c->send(
                QStringLiteral("tools/call"),
                { { QStringLiteral("name"), name }, { QStringLiteral("arguments"), args } }, name);
        m_log.add(m_step, QStringLiteral("call"),
                  QJsonObject{ { QStringLiteral("tool"), name },
                               { QStringLiteral("arguments"), args } });
        ++m_calls;
        if (dynamic_cast<HttpClient *>(c))
            ++m_httpCalls;
        if (what == 2 || (what == 3 && m_random.chance(0.5))) {
            spin(m_random.between(0, 10));
            c->cancel(id);
            m_log.add(m_step, QStringLiteral("cancel"), name);
            ++m_cancels;
        }
    }

    /// @brief Collects object ids and window titles from results, for later arguments.
    void harvest()
    {
        static const QRegularExpression idPattern(QStringLiteral("@0x[0-9a-f]+(?:~[0-9]+)?"));
        static const QRegularExpression titlePattern(QStringLiteral("\"([^\"\\n]{1,40})\""));
        for (const auto &c : m_clients) {
            for (const QString &text : c->takeTexts()) {
                for (auto m = idPattern.globalMatch(text); m.hasNext();)
                    remember(&m_ids, m.next().captured(0));
                if (text.contains(QLatin1StringView("windows"))
                    || text.contains(QLatin1StringView("Window"))) {
                    for (auto m = titlePattern.globalMatch(text); m.hasNext();)
                        remember(&m_windows, m.next().captured(1));
                }
            }
        }
    }

    /// @brief Adds @p value to @p list, keeping the last 200.
    static void remember(QStringList *list, const QString &value)
    {
        if (list->contains(value))
            return;
        list->append(value);
        if (list->size() > 200)
            list->removeFirst();
    }

    /// @brief Runs the event loop for @p ms milliseconds.
    static void spin(int ms)
    {
        QElapsedTimer t;
        t.start();
        do {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        } while (t.elapsed() < ms);
    }

    /// @brief Runs the event loop until @p done holds, or @p timeoutMs passes.
    static bool settle(const std::function<bool()> &done, int timeoutMs)
    {
        QElapsedTimer t;
        t.start();
        while (!done()) {
            if (t.elapsed() > timeoutMs)
                return false;
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        }
        return true;
    }

    /// @brief The end of the run: everything answered, nothing left behind (invariants 4, 5).
    void finish()
    {
        if (!m_verdict.violation.isEmpty())
            return;
        m_log.add(m_step, QStringLiteral("finish"));
        const bool answered = settle(
                [&] {
                    for (const auto &c : m_clients) {
                        if (!c->settled())
                            return false;
                    }
                    return true;
                },
                static_cast<int>(kResponseTimeoutMs));
        if (!answered) {
            for (const auto &c : m_clients)
                c->checkTimeouts();
            m_verdict.fail(QStringLiteral("requests still unanswered at the end"));
            return;
        }
        Client *c = someClient();
        m_calls += 2; // app_status and ui_close, below
        const int statusId = c->send(QStringLiteral("tools/call"),
                                     { { QStringLiteral("name"), QStringLiteral("app_status") } },
                                     QStringLiteral("app_status"));
        if (!settle([&] { return !c->pendingIds().contains(statusId); }, 5000))
            m_verdict.fail(QStringLiteral("app_status didn't answer within 5 s at the end"));
        const int closeId = c->send(
                QStringLiteral("tools/call"),
                { { QStringLiteral("name"), QStringLiteral("ui_close") },
                  { QStringLiteral("arguments"), QJsonObject{ { QStringLiteral("all"), true } } } },
                QStringLiteral("ui_close"));
        settle([&] { return !c->pendingIds().contains(closeId); }, 5000);
        for (QWindow *w : QGuiApplication::topLevelWindows()) {
            if (w->property("sondeCreatedWindow").toBool() && w->isVisible())
                m_verdict.fail(QStringLiteral("an agent window is still open after ui_close all"));
        }
        for (const auto &client : m_clients) {
            if (auto *http = dynamic_cast<HttpClient *>(client.get()); http && http->connected())
                http->endSession();
            else
                client->disconnectNow();
        }
        // Every DELETE finishes before its client (and its network manager) goes; a session
        // whose DELETE failed is ended again below, with the abandoned sessions.
        std::move(m_clients.begin(), m_clients.end(), std::back_inserter(m_ending));
        m_clients.clear();
        settle(
                [&] {
                    return std::none_of(m_ending.cbegin(), m_ending.cend(),
                                        [](const auto &ended) { return isEnding(ended.get()); });
                },
                5000);
        for (const auto &client : m_ending)
            retire(client.get());
        m_ending.clear();
        endAbandonedSessions();
        if (!settle([&] { return m_server->sessionCount() == 0; }, 5000))
            m_verdict.fail(QStringLiteral("%1 sessions left after every client disconnected")
                                   .arg(m_server->sessionCount()));
    }

    /// @brief Prints the outcome; on a failure, the seed and the log. Returns success.
    bool report()
    {
        const bool threaded = qEnvironmentVariableIntValue("SONDE_THREADED") != 0;
        if (m_verdict.violation.isEmpty()) {
            std::printf("seed %llu: %d steps, ok%s (%lld ms): %d calls (%d over HTTP; %d results, "
                        "%d tool errors), "
                        "%d cancelled, %d disconnects, %d stream toggles, %d changes to the "
                        "application\n",
                        static_cast<unsigned long long>(m_seed), m_steps,
                        threaded ? " (threaded)" : "", static_cast<long long>(m_clock.elapsed()),
                        m_calls, m_httpCalls, m_results, m_toolErrors, m_cancels, m_disconnects,
                        m_streams, m_mutations);
            return true;
        }
        std::printf("seed %llu%s: FAILED at step %d: %s\n", static_cast<unsigned long long>(m_seed),
                    threaded ? " (threaded)" : "", m_step, qPrintable(m_verdict.violation));
        std::printf("Reproduce with SONDE_CHAOS_SEED=%llu SONDE_CHAOS_STEPS=%d%s. The last "
                    "operations:\n",
                    static_cast<unsigned long long>(m_seed), m_steps,
                    threaded ? " SONDE_THREADED=1" : "");
        for (const QString &line : m_log.lines())
            std::printf("  %s\n", qPrintable(line));
        const QString out = qEnvironmentVariable("SONDE_CHAOS_OUT");
        if (!out.isEmpty()) {
            QFile f(QStringLiteral("%1/chaos-%2%3.log")
                            .arg(out)
                            .arg(m_seed)
                            .arg(threaded ? QStringLiteral("-threaded") : QString()));
            if (f.open(QIODevice::WriteOnly)) {
                f.write(m_verdict.violation.toUtf8() + '\n');
                for (const QString &line : m_log.lines())
                    f.write(line.toUtf8() + '\n');
            }
        }
        return false;
    }

    quint64 m_seed; ///< This run's seed.
    int m_steps; ///< How many steps.
    int m_step = 0; ///< The current step.
    Random m_random; ///< Every choice.
    QStringList m_ids; ///< Object ids seen.
    QStringList m_windows; ///< Window ids and titles seen.
    Arguments m_args; ///< Tool arguments.
    QElapsedTimer m_clock; ///< Since the start.
    Verdict m_verdict; ///< The first violation.
    Log m_log; ///< The last operations.
    std::unique_ptr<Sonde::Server> m_server; ///< The server under test.
    std::unique_ptr<World> m_world; ///< The application.
    std::vector<std::unique_ptr<Client>> m_clients; ///< Connected clients.
    /// @brief HTTP clients that ended their sessions, kept until their DELETE finishes.
    std::vector<std::unique_ptr<Client>> m_ending;
    QJsonArray m_tools; ///< The server's tools.
    QString m_name; ///< The local socket name.
    int m_calls = 0; ///< Tool calls sent.
    int m_cancels = 0; ///< Cancellations sent.
    int m_disconnects = 0; ///< Clients dropped with calls possibly in flight.
    int m_mutations = 0; ///< Changes made to the application.
    int m_streams = 0; ///< SSE streams opened or closed.
    int m_httpCalls = 0; ///< Of the calls, the ones over HTTP.
    QList<QByteArray> m_abandoned; ///< HTTP sessions dropped without DELETE.
    int m_results = 0; ///< Results from clients already gone.
    int m_toolErrors = 0; ///< Tool errors from clients already gone.
};

} // namespace

#ifdef SONDE_CHAOS_BACKTRACE
namespace {

/// @brief Writes @p text to stderr, from a signal handler.
void writeRaw(const char *text, std::size_t size)
{
    while (size > 0) {
        const ssize_t written = ::write(STDERR_FILENO, text, size);
        if (written <= 0)
            return;
        text += written;
        size -= static_cast<std::size_t>(written);
    }
}

/// @brief On a crash: the crashing thread's backtrace to stderr, then the signal's default
///        action, so the run still fails with its status. run-in-container.sh turns the
///        addresses into functions and lines.
void printBacktrace(int signal)
{
    static constexpr char kHead[] = "\nsonde_chaos_tests crashed with a signal; backtrace:\n";
    writeRaw(kHead, sizeof kHead - 1);
    std::array<void *, 128> frames{ };
    const int count = ::backtrace(frames.data(), static_cast<int>(frames.size()));
    ::backtrace_symbols_fd(frames.data(), count, STDERR_FILENO);
    static constexpr char kTail[] = "end of backtrace\n";
    writeRaw(kTail, sizeof kTail - 1);
    std::signal(signal, SIG_DFL);
    std::raise(signal);
}

/// @brief Installs printBacktrace() for the crash signals, on its own stack, so a stack
///        overflow is reported too.
void installCrashBacktrace()
{
    // The first call loads libgcc, which mustn't happen inside the handler.
    std::array<void *, 1> warm{ };
    ::backtrace(warm.data(), 1);
    static std::array<char, 64 * 1024> altStack{ };
    stack_t stack{ };
    stack.ss_sp = altStack.data();
    stack.ss_size = altStack.size();
    ::sigaltstack(&stack, nullptr);
    struct sigaction action{ };
    action.sa_handler = printBacktrace;
    action.sa_flags = static_cast<int>(static_cast<unsigned>(SA_ONSTACK) | SA_RESETHAND);
    sigemptyset(&action.sa_mask);
    for (const int s : { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT })
        ::sigaction(s, &action, nullptr);
}

} // namespace
#endif

int main(int argc, char **argv)
{
#ifdef SONDE_CHAOS_BACKTRACE
    installCrashBacktrace();
#endif
    QApplication app(argc, argv);
    QStringList args = QCoreApplication::arguments().mid(1);
    const bool force = args.removeAll(QStringLiteral("--force")) > 0;
    if (!force && qEnvironmentVariable("SONDE_CHAOS_CONTAINER") != QLatin1StringView("1")) {
        std::fprintf(stderr,
                     "sonde_chaos_tests runs random actions nobody has read, so it runs only in "
                     "the disposable container that tests/chaos/run.py starts (design 0029). "
                     "Pass --force to run it here anyway.\n");
        return 2;
    }
    quint64 seed = qEnvironmentVariable("SONDE_CHAOS_SEED").toULongLong();
    int steps = qEnvironmentVariableIntValue("SONDE_CHAOS_STEPS");
    for (qsizetype i = 0; i + 1 < args.size(); ++i) {
        if (args.at(i) == QLatin1StringView("--seed"))
            seed = args.at(i + 1).toULongLong();
        if (args.at(i) == QLatin1StringView("--steps"))
            steps = args.at(i + 1).toInt();
    }
    if (seed == 0)
        seed = static_cast<quint64>(QDateTime::currentMSecsSinceEpoch())
                ^ static_cast<quint64>(QCoreApplication::applicationPid());
    if (steps <= 0)
        steps = 300;
    std::printf("seed %llu, %d steps\n", static_cast<unsigned long long>(seed), steps);
    std::fflush(stdout);

    Sonde::installWidgetsIntegration();
    Sonde::installQuickIntegration();
    Run run(seed, steps);
    return run.exec() ? 0 : 1;
}
