#pragma once

/// @file session.h
/// @brief Sessions as the application sees them: who a client is, asking whether to let it
///        in, and the list of connected clients (design 0033).

#include <sonde/global.h>
#include <sonde/types.h>

#include <QtCore/QDateTime>
#include <QtCore/QJsonObject>
#include <QtCore/QString>
#include <QtNetwork/QHostAddress>

#include <functional>
#include <memory>

namespace Sonde {

/// @brief What the operating system says about a client, as far as Sonde can learn it.
///
/// None of it proves who the client is: it tells the user which process is at the other
/// end, so that they can decide. A field Sonde couldn't learn is -1 or empty.
struct SessionPeer
{
    /// @brief The process at the other end of the local socket (-1 over HTTP). A client
    ///        that connects through sonde-bridge shows the bridge here.
    qint64 pid = -1;
    /// @brief The program that process runs, as a full path.
    QString executable;
    /// @brief That process's parent: for a client behind sonde-bridge, the agent that
    ///        started the bridge.
    qint64 parentPid = -1;
    /// @brief The program the parent runs, as a full path.
    QString parentExecutable;
    /// @brief The remote address of an HTTP client (null for the local socket). Normally
    ///        127.0.0.1, so the bearer token, not the address, keeps other clients out.
    QHostAddress address;
};

/// @brief A connected client, as Server::sessions() lists it.
struct SessionInfo
{
    QString id; ///< The session's id, for Server::endSession().
    QString transport; ///< "local" or "http".
    /// @brief The clientInfo it sent with initialize, or with its first 2026-07-28 request
    ///        that had one: what it says it is.
    QJsonObject clientInfo;
    SessionPeer peer; ///< What the operating system says about it.
    QDateTime started; ///< When it was let in.
    /// @brief The MCP version it speaks: the one negotiated by initialize, or "2026-07-28"
    ///        for a client without the handshake (design 0073). Since 1.15.
    QString protocolVersion;
    /// @brief What it may do: its listener's profile, or less if the approval said so
    ///        (design 0081). Since 1.15.
    ToolProfile profile = ToolProfile::Full;
};

class SessionRequestPrivate;

/// @brief A client asking to start a session, for the application to approve or refuse
///        (see Server::setSessionApproval()).
///
/// A value type: copies share the request. The first approve() or deny() on any copy
/// answers it; later ones do nothing, and so do those after the request ended without
/// an answer (the client went away, or Server's limits().approvalTimeout passed). Call
/// them on the server's thread.
class SONDE_CORE_EXPORT SessionRequest
{
public:
    /// @brief An invalid request; every operation on it does nothing.
    SessionRequest() = default;

    /// @brief Whether this refers to a request.
    bool isValid() const { return d != nullptr; }
    /// @brief clientInfo's "name", as the client says.
    QString clientName() const;
    /// @brief clientInfo's "version", as the client says.
    QString clientVersion() const;
    /// @brief The whole clientInfo the client sent with initialize.
    QJsonObject clientInfo() const;
    /// @brief "local" or "http".
    QString transport() const;
    /// @brief What the operating system says about the client.
    SessionPeer peer() const;

    /// @brief Whether it was answered, or can no longer be.
    bool isAnswered() const;
    /// @brief The profile of the listener it came to: the most approve() can give it
    ///        (design 0081). Since 1.15.
    ToolProfile profile() const;
    /// @brief Lets the client in: initialize is answered, and Server::sessionStarted follows.
    void approve() const;
    /// @brief Lets the client in with at most @p atMost: the listener's profile, if that is
    ///        lower (design 0081). A session's profile doesn't change while it lasts.
    ///        Since 1.15.
    void approve(ToolProfile atMost) const;
    /// @brief Refuses the client: initialize fails with @p reason (or "The user refused
    ///        this client"), and the session ends.
    void deny(const QString &reason = { }) const;
    /// @brief Registers @p callback to run, on the server's thread, if the request ends
    ///        without an answer from the application: the client went away, or the time
    ///        ran out. Close a dialog that asks about it, for example. Ignored once the
    ///        request is answered.
    void onCancelled(std::function<void()> callback) const;

private:
    friend class SessionRequestPrivate;
    /// @brief Wraps the shared state (created by the server).
    explicit SessionRequest(std::shared_ptr<SessionRequestPrivate> state) : d(std::move(state)) { }
    std::shared_ptr<SessionRequestPrivate> d; ///< Shared request state.
};

/// @brief Decides about a client asking to start a session: calls approve() or deny() on
///        @p request, at once or later (after asking the user, say).
using SessionApproval = std::function<void(const SessionRequest &request)>;

} // namespace Sonde
