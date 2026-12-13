#pragma once

/// @file upstream.h
/// @brief What the bridge talks to: a Sonde local socket server, or a child process that
///        talks to one (design 0051). The viewer (design 0071) opens a second one for its
///        own session.

#include "bridge.h"

#include <QtCore/QByteArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QProcess>
#include <QtNetwork/QLocalSocket>

#include <cstdio>
#include <functional>
#include <memory>
#include <utility>

namespace Sonde::Bridge {

/// @brief One line of JSON-RPC: @p message, compact, with a newline.
inline QByteArray jsonLine(const QJsonObject &message)
{
    return QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n';
}

/// @brief Why a connection attempt failed.
struct Failure
{
    bool transient = false; ///< Worth waiting for: the server isn't there yet.
    bool accessDenied = false; ///< The socket is there, but this user may not use it.
    QString message; ///< What went wrong.
};

/// @brief What the bridge talks to: a local socket, or a child process that talks to one
///        (design 0051). Reports through the callbacks the bridge sets.
class Upstream
{
public:
    Upstream() = default;
    Upstream(const Upstream &) = delete; ///< Not copyable.
    Upstream &operator=(const Upstream &) = delete; ///< Not copyable.
    Upstream(Upstream &&) = delete; ///< Not movable.
    Upstream &operator=(Upstream &&) = delete; ///< Not movable.
    virtual ~Upstream() = default;

    /// @brief What it is, for messages: the socket's name in quotes, or the container.
    virtual QString name() const = 0;
    /// @brief Starts a connection attempt: opened() or failed() follows.
    virtual void open() = 0;
    /// @brief Whether lines can be written and read.
    virtual bool isOpen() const = 0;
    /// @brief Writes @p data.
    virtual void write(const QByteArray &data) = 0;
    /// @brief What has arrived.
    virtual QByteArray readAll() = 0;
    /// @brief How much is written but not yet sent.
    virtual qint64 bytesToWrite() const = 0;

    std::function<void()> opened; ///< Connected.
    std::function<void(const Failure &)> failed; ///< A connection attempt failed.
    std::function<void()> closed; ///< The connection closed after it opened.
    std::function<void()> readyRead; ///< Data arrived.
    std::function<void()> bytesWritten; ///< Data was sent.
};

/// @brief A Sonde local socket server.
class LocalUpstream : public Upstream
{
public:
    /// @brief The local server @p name.
    explicit LocalUpstream(QString name) : m_name(std::move(name))
    {
        QObject::connect(&m_socket, &QLocalSocket::connected, [this] { opened(); });
        QObject::connect(&m_socket, &QLocalSocket::disconnected, [this] { closed(); });
        QObject::connect(&m_socket, &QLocalSocket::readyRead, [this] { readyRead(); });
        QObject::connect(&m_socket, &QLocalSocket::bytesWritten, [this] { bytesWritten(); });
        QObject::connect(&m_socket, &QLocalSocket::errorOccurred,
                         [this](QLocalSocket::LocalSocketError error) {
                             // A closed connection is reported by disconnected().
                             if (m_socket.state() == QLocalSocket::ConnectedState
                                 || error == QLocalSocket::PeerClosedError)
                                 return;
                             // Only "not there (yet)" is worth waiting for.
                             Failure f;
                             f.transient = error == QLocalSocket::ServerNotFoundError
                                     || error == QLocalSocket::ConnectionRefusedError
                                     || error == QLocalSocket::SocketTimeoutError;
                             f.accessDenied = error == QLocalSocket::SocketAccessError;
                             f.message = m_socket.errorString();
                             failed(f);
                         });
    }
    /// @brief Closes the connection without telling the bridge, which is going too.
    ~LocalUpstream() override { m_socket.disconnect(); }
    LocalUpstream(const LocalUpstream &) = delete; ///< Not copyable.
    LocalUpstream &operator=(const LocalUpstream &) = delete; ///< Not copyable.
    LocalUpstream(LocalUpstream &&) = delete; ///< Not movable.
    LocalUpstream &operator=(LocalUpstream &&) = delete; ///< Not movable.

    QString name() const override
    {
        return u'\'' + (m_socket.fullServerName().isEmpty() ? m_name : m_socket.fullServerName())
                + u'\'';
    }
    void open() override { m_socket.connectToServer(m_name); }
    bool isOpen() const override { return m_socket.state() == QLocalSocket::ConnectedState; }
    void write(const QByteArray &data) override { m_socket.write(data); }
    QByteArray readAll() override { return m_socket.readAll(); }
    qint64 bytesToWrite() const override { return m_socket.bytesToWrite(); }

private:
    QString m_name; ///< Server name or socket path.
    QLocalSocket m_socket; ///< The connection.
};

/// @brief The id of the request a child process's server is probed with.
constexpr QLatin1StringView kProbeId("sonde-bridge:probe");
/// @brief The most of a child's stderr kept, to say why it failed.
constexpr qsizetype kMaxChildStderr = 4096;

/// @brief A child process, such as `docker exec -i <container> sonde-bridge ...`, that
///        talks to the server on its stdin and stdout (design 0051). It counts as open once
///        the server answers a probe through it, not when it starts: inside, a bridge may
///        still be waiting for the application.
class ProcessUpstream : public Upstream
{
public:
    /// @brief A child that @p find gives the command of, each time a connection is tried.
    explicit ProcessUpstream(FindCommand find) : m_find(std::move(find)) { }
    /// @brief Ends the child without telling the bridge, which is going too: a QProcess
    ///        destroyed while it runs kills it and says it finished.
    ~ProcessUpstream() override { stopChild(); }
    ProcessUpstream(const ProcessUpstream &) = delete; ///< Not copyable.
    ProcessUpstream &operator=(const ProcessUpstream &) = delete; ///< Not copyable.
    ProcessUpstream(ProcessUpstream &&) = delete; ///< Not movable.
    ProcessUpstream &operator=(ProcessUpstream &&) = delete; ///< Not movable.

    QString name() const override { return m_name; }
    void open() override
    {
        const FoundCommand found = m_find();
        m_name = found.name;
        if (found.command.isEmpty()) {
            Failure f;
            f.transient = !found.fatal;
            f.message = found.why;
            failed(f);
            return;
        }
        m_open = false;
        m_early.clear();
        m_stderr.clear();
        m_probeError.clear();
        stopChild(); // the one before, which has ended
        m_process = std::make_unique<QProcess>();
        QProcess *process = m_process.get();
        QObject::connect(process, &QProcess::started, [this] {
            m_process->write(jsonLine({ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                                        { QStringLiteral("id"), kProbeId },
                                        { QStringLiteral("method"), QStringLiteral("ping") } }));
        });
        QObject::connect(process, &QProcess::readyReadStandardOutput, [this] { onOutput(); });
        QObject::connect(process, &QProcess::readyReadStandardError, [this] {
            const QByteArray err = m_process->readAllStandardError();
            (void)std::fwrite(err.constData(), 1, static_cast<size_t>(err.size()), stderr);
            if (m_stderr.size() < kMaxChildStderr)
                m_stderr += err;
        });
        QObject::connect(process, &QProcess::bytesWritten, [this] {
            if (m_open)
                bytesWritten();
        });
        QObject::connect(process, &QProcess::finished, [this] { onFinished(); });
        QObject::connect(process, &QProcess::errorOccurred,
                         [this, program = found.command.first()](QProcess::ProcessError e) {
                             if (e != QProcess::FailedToStart)
                                 return; // the rest end in finished()
                             Failure f;
                             f.message = QStringLiteral("can't run %1: %2")
                                                 .arg(program, m_process->errorString());
                             failed(f);
                         });
        process->start(found.command.first(), found.command.mid(1));
    }
    bool isOpen() const override { return m_open; }
    void write(const QByteArray &data) override
    {
        if (m_process)
            m_process->write(data);
    }
    QByteArray readAll() override
    {
        QByteArray data = std::exchange(m_early, { });
        if (m_process)
            data += m_process->readAllStandardOutput();
        return data;
    }
    qint64 bytesToWrite() const override { return m_process ? m_process->bytesToWrite() : 0; }

private:
    /// @brief Forgets the child, without its signals: ending it says nothing to the bridge.
    void stopChild()
    {
        if (!m_process)
            return;
        m_process->disconnect();
        m_process->kill();
        m_process->waitForFinished(1000);
        m_process = nullptr;
    }

    /// @brief Before the probe's answer, looks for it; after, passes the output on.
    void onOutput()
    {
        if (m_open) {
            readyRead();
            return;
        }
        m_early += m_process->readAllStandardOutput();
        qsizetype start = 0;
        for (qsizetype nl = m_early.indexOf('\n'); nl >= 0; nl = m_early.indexOf('\n', start)) {
            const QByteArray line = m_early.mid(start, nl - start);
            const QJsonObject answer = QJsonDocument::fromJson(line).object();
            if (answer.value(QStringLiteral("id")).toString() == kProbeId) {
                m_early.remove(start, nl - start + 1); // the answer is the bridge's own
                if (answer.contains(QStringLiteral("error"))) {
                    // A bridge inside that failed answers the probe with why, then exits:
                    // not connected. onFinished() says why, from its stderr or this.
                    m_probeError = answer.value(QStringLiteral("error"))
                                           .toObject()
                                           .value(QStringLiteral("message"))
                                           .toString();
                    return;
                }
                m_open = true;
                opened();
                if (!m_early.isEmpty())
                    readyRead();
                return;
            }
            start = nl + 1;
        }
    }
    /// @brief The child ended: closed, or, before it opened, a failed attempt.
    void onFinished()
    {
        if (m_open) {
            m_open = false;
            closed();
            return;
        }
        Failure f;
        const QString last = QString::fromLocal8Bit(m_stderr).trimmed().section(u'\n', -1);
        // What waiting won't change: the bridge inside isn't allowed to use the socket, or
        // is older than 1.4 and doesn't know --answer-after (design 0038).
        if (m_stderr.contains("permission denied")) {
            f.message = last.section(QLatin1StringView("sonde-bridge: "), -1);
        } else if (m_stderr.contains("answer-after")) {
            f.message = QStringLiteral(
                    "the sonde-bridge in the container is older than 1.4 and doesn't know "
                    "--answer-after: use a container built with Sonde 1.4 or newer");
        } else {
            f.transient = true; // most likely the container stopping
            f.message = !last.isEmpty() ? last : m_probeError;
            if (f.message.isEmpty())
                f.message = QStringLiteral("it ended");
        }
        failed(f);
    }

    FindCommand m_find; ///< Gives the command to run, when there is one.
    QString m_name; ///< What the command reaches, for messages.
    std::unique_ptr<QProcess> m_process; ///< The child, once started.
    bool m_open = false; ///< Whether the probe was answered.
    QByteArray m_early; ///< Output read while looking for the probe's answer.
    QByteArray m_stderr; ///< The child's stderr, to say why it failed.
    QString m_probeError; ///< The error the child answered the probe with, if it did.
};

} // namespace Sonde::Bridge
