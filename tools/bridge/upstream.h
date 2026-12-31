#pragma once

/// @file upstream.h
/// @brief What the bridge talks to: a Sonde local socket server, or a child process that
///        talks to one (design 0051). The viewer (design 0071) opens a second one for its
///        own session.

#include "bridge.h"
#include "crashreport_p.h"
#include "localname_p.h"

#include <QtCore/QByteArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QProcess>
#include <QtCore/QTimer>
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
    bool forAgent = false; ///< message is a whole sentence to give the client in place of
    ///< "not running", such as who holds the name (design 0105).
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
    /// @brief Why a connection that opened hasn't answered in @p seconds, for the client.
    virtual QString silentWhy(int seconds) const
    {
        return QStringLiteral("The application hasn't answered in %1 s.").arg(seconds);
    }
    /// @brief A sentence about a copy of the application that couldn't listen on the name,
    ///        or empty (design 0105).
    virtual QString refusalNote() const { return { }; }
    /// @brief What became of an application that left without shutting Sonde down: that it
    ///        crashed, with the signal and where, or was killed; empty if nothing says
    ///        (design 0139).
    virtual QString endedNote() const { return { }; }
    /// @brief Why the connection closed during a call, once closed() was called: that the
    ///        application crashed, or was stopped; empty if nothing says (design 0153).
    virtual CrashReport::CutOff cutOff() const { return { }; }
    /// @brief Once for each copy that couldn't listen on the name because the process this
    ///        connection reaches holds it: a note saying so; otherwise empty (design 0105).
    virtual QString staleNote() { return { }; }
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
        QObject::connect(&m_socket, &QLocalSocket::connected, [this] {
            m_holder = LocalName::listenerOf(m_socket.socketDescriptor());
            m_lastHolder = m_holder;
            opened();
        });
        QObject::connect(&m_socket, &QLocalSocket::disconnected, [this] {
            m_holder = -1;
            closed();
        });
        QObject::connect(&m_socket, &QLocalSocket::readyRead, [this] { readyRead(); });
        QObject::connect(&m_socket, &QLocalSocket::bytesWritten, [this] { bytesWritten(); });
        QObject::connect(&m_socket, &QLocalSocket::errorOccurred,
                         [this](QLocalSocket::LocalSocketError error) {
                             // A closed connection is reported by disconnected().
                             if (m_socket.state() == QLocalSocket::ConnectedState
                                 || error == QLocalSocket::PeerClosedError)
                                 return;
                             // Only "not there (yet)" is worth waiting for: not a name no
                             // socket can have, which Qt reports as not found too.
                             const QString problem = LocalName::nameProblem(m_name);
                             Failure f;
                             f.transient = problem.isEmpty()
                                     && (error == QLocalSocket::ServerNotFoundError
                                         || error == QLocalSocket::ConnectionRefusedError
                                         || error == QLocalSocket::SocketTimeoutError);
                             f.accessDenied = error == QLocalSocket::SocketAccessError;
                             // Qt calls a name nothing listens on "Invalid name", which reads
                             // as if the name were wrong (design 0121).
                             if (!problem.isEmpty()) {
                                 f.message = problem;
                             } else if (error == QLocalSocket::ServerNotFoundError) {
                                 f.message = QStringLiteral("nothing listens there yet");
                             } else if (error == QLocalSocket::ConnectionRefusedError) {
                                 // Most often a socket file left by an application that
                                 // ended; Qt says "Connection refused".
                                 f.message = QStringLiteral("nothing listens there yet: a socket "
                                                            "file is there, but nothing accepts "
                                                            "on it");
                             } else {
                                 f.message = m_socket.errorString();
                             }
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
    QString silentWhy(int seconds) const override
    {
        QString why = QStringLiteral("Something holds the socket %1 but hasn't answered in %2 s")
                              .arg(name())
                              .arg(seconds);
        if (m_holder > 0)
            why += QStringLiteral(": ") + LocalName::describe(m_holder);
        why += QStringLiteral(". It may be stopped in a debugger, paused, hung or busy.");
        const QString refusal = refusalNote();
        return refusal.isEmpty() ? why : why + u' ' + refusal;
    }
    QString endedNote() const override { return CrashReport::endedNote(m_name); }
    CrashReport::CutOff cutOff() const override
    {
        return CrashReport::cutOff(m_name, m_lastHolder);
    }
    QString refusalNote() const override
    {
        const auto refusal = LocalName::readRefusal(m_name);
        return refusal ? LocalName::refusalSentence(*refusal, name()) : QString();
    }
    QString staleNote() override
    {
        const auto refusal = LocalName::readRefusal(m_name);
        if (!refusal || m_holder <= 0 || refusal->holder != m_holder || refusal->pid == m_holder
            || refusal->at == m_noted) {
            return { };
        }
        m_noted = refusal->at;
        return QStringLiteral("Note from sonde-bridge: this answer came from %1, which holds the "
                              "socket %2. %3 started later and couldn't listen on it: stop pid "
                              "%4 and start the application again to use the newer copy.")
                .arg(LocalName::describe(m_holder), name(), LocalName::describe(refusal->pid))
                .arg(m_holder);
    }

private:
    QString m_name; ///< Server name or socket path.
    QLocalSocket m_socket; ///< The connection.
    qint64 m_holder = -1; ///< The process at the other end, while connected, if known.
    qint64 m_lastHolder = -1; ///< The same, kept once the connection has closed.
    QDateTime m_noted; ///< The refusal staleNote() last told of.
};

/// @brief The id of the request a child process's server is probed with.
constexpr QLatin1StringView kProbeId("sonde-bridge:probe");
/// @brief How long a child that answered the probe with an error has to exit by itself.
constexpr int kChildExitGraceMs = 2000;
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
    explicit ProcessUpstream(FindCommand find) : m_find(std::move(find))
    {
        m_exitGrace.setSingleShot(true);
        m_exitGrace.setInterval(kChildExitGraceMs);
        QObject::connect(&m_exitGrace, &QTimer::timeout, [this] { endSilentChild(); });
    }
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
        m_exitGrace.stop();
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
                    endIfStillRunning();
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
    /// @brief After an error answer to the probe: a bridge inside that failed exits at once,
    ///        and onFinished() says why; one that goes on, because the application it
    ///        reached doesn't answer (design 0105), is ended here, and its answer is why.
    void endIfStillRunning() { m_exitGrace.start(); }
    /// @brief The grace is over and the child that answered the probe with an error still
    ///        runs: end it, and fail with its answer.
    void endSilentChild()
    {
        if (!m_process || m_open || m_process->state() == QProcess::NotRunning)
            return;
        stopChild();
        Failure f;
        f.transient = true;
        f.forAgent = true;
        f.message = m_probeError;
        failed(f);
    }
    /// @brief The child ended: closed, or, before it opened, a failed attempt.
    void onFinished()
    {
        m_exitGrace.stop(); // it exited by itself: the next child gets a grace of its own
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
    QTimer m_exitGrace; ///< Runs from an error answer to the probe until the child must
    ///< have exited by itself (design 0105).
};

} // namespace Sonde::Bridge
