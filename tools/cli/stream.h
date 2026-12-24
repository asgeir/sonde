#pragma once

/// @file stream.h
/// @brief MCP over a stream of JSON lines, for `sonde`'s calling commands (design 0047): the
///        server's local socket, spoken to directly (`--local`), or sonde-bridge inside a
///        container (`--docker`).

#include <QtCore/QDeadlineTimer>
#include <QtCore/QIODevice>
#include <QtCore/QJsonObject>
#include <QtCore/QProcess>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtNetwork/QLocalSocket>

#include <memory>
#include <optional>

namespace Sonde::Cli {

/// @brief Where a Stream connects: a local socket, or a container.
struct StreamTarget
{
    QString local; ///< The local socket's name or path, for `--local`; empty for a container.
    QString container; ///< `--docker`'s CONTAINER: a name, an id, a filter or "auto".
    QString socket; ///< With a container: the socket's name or path inside it.
    QString user; ///< With a container: the user to run sonde-bridge as, or empty.
    int waitSeconds = 0; ///< How long to wait for the server (and the container); 0: not at all.
    /// @brief The executable the server must be, checked against `app_info`'s when the
    ///        session begins (designs 0069, 0109); none or empty: not checked.
    std::optional<QString> expectedExecutable;
    /// @brief Where the local socket's name came from, for messages, such as
    ///        ".sonde/state/endpoint.json"; empty when it was given.
    QString origin;
    /// @brief The environment variable that named the local socket, such as "SONDE_LOCAL",
    ///        for messages; empty when it didn't.
    QString variable;
    /// @brief Added to "nothing is listening at ...": what else the user may have meant.
    QString hint;
};

/// @brief An MCP session of its own over a local socket or a container's sonde-bridge: it
///        connects and initializes on the first request, and nothing is kept after it.
///
/// Waits with an event loop, so a server in the same thread is served meanwhile.
class Stream
{
public:
    /// @brief A session with @p target; nothing happens until the first request.
    explicit Stream(StreamTarget target);
    /// @brief Ends the session: closes the socket, or sonde-bridge's input, and waits for it.
    ~Stream();

    Stream(const Stream &) = delete;
    Stream &operator=(const Stream &) = delete;
    Stream(Stream &&) = delete;
    Stream &operator=(Stream &&) = delete;

    /// @brief What it connects to, in words: "the local socket 'x'", "container c".
    QString describe() const;

    /// @brief Sends JSON-RPC @p method with @p params, connecting and initializing first if
    ///        needed, and waits at most @p timeoutMs for the answer; fails on an error.
    /// @return The result.
    QJsonObject request(const QString &method, const QJsonObject &params, int timeoutMs);

    /// @brief The instructions the server gave on initialize (connecting first if needed).
    QString instructions(int timeoutMs);

private:
    /// @brief Connects and initializes, if not connected now.
    void ensureSession(int timeoutMs);
    /// @brief Fails if the server's `app_info` names another executable than the target's
    ///        expected one; waits at most @p timeoutMs.
    void checkExecutable(int timeoutMs);
    /// @brief Connects to the local socket, waiting as the target says.
    void connectLocal();
    /// @brief Starts sonde-bridge in the container, waiting for it as the target says.
    void startDocker();
    /// @brief Whether the connection is open.
    bool isOpen() const;
    /// @brief Writes @p message as one line.
    void send(const QJsonObject &message);
    /// @brief Waits for the answer to request @p id, until @p deadline; fails if the
    ///        connection closes or the time runs out.
    QJsonObject answer(int id, const QDeadlineTimer &deadline);
    /// @brief Prints what sonde-bridge said on stderr, if anything.
    void passOnBridgeErrors();
    /// @brief Fails, saying the connection closed before the answer.
    [[noreturn]] void closedEarly();

    StreamTarget m_target; ///< Where it connects.
    std::unique_ptr<QLocalSocket> m_socket; ///< With `--local`: the connection.
    qint64 m_listener = -1; ///< With `--local`: the process connected to, if known.
    std::unique_ptr<QProcess> m_process; ///< With `--docker`: docker exec ... sonde-bridge.
    QString m_containerId; ///< With `--docker`: the container found.
    QByteArray m_buffer; ///< Read but not yet a whole line.
    QString m_instructions; ///< See instructions().
    int m_nextId = 1; ///< The next request's id.
    bool m_initialized = false; ///< Whether the open connection has been initialized.
};

} // namespace Sonde::Cli
