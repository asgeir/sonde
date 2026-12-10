/// @file sessions.cpp
/// @brief Letting clients in (design 0033): initialize, the application's approval,
///        SessionRequest, and the list of sessions.

#include "server_p.h"
#include "threadcheck_p.h"

#include <QtCore/QDateTime>

#include <algorithm>

namespace Sonde {

// ---------------------------------------------------------------------------
// SessionRequestPrivate
// ---------------------------------------------------------------------------

bool SessionRequestPrivate::settle(bool approved, const QString &reason, bool byApplication,
                                   ToolProfile granted)
{
    Continuation continuation;
    QList<std::function<void()>> cancelled;
    std::shared_ptr<HomeLink> home;
    {
        const std::scoped_lock lock(m_mutex);
        if (m_answered)
            return false;
        m_answered = true;
        continuation = std::exchange(m_continuation, { });
        cancelled = std::exchange(m_cancelHandlers, { });
        home = m_home;
    }
    if (!byApplication && home && !cancelled.isEmpty()) {
        home->run([cancelled] {
            for (const auto &callback : cancelled)
                callback();
        });
    }
    if (continuation)
        continuation(approved, granted, reason);
    return true;
}

bool SessionRequestPrivate::isAnswered() const
{
    const std::scoped_lock lock(m_mutex);
    return m_answered;
}

void SessionRequestPrivate::onCancelled(std::function<void()> callback)
{
    const std::scoped_lock lock(m_mutex);
    if (!m_answered)
        m_cancelHandlers.append(std::move(callback));
}

void SessionRequestPrivate::arm(Continuation continuation, std::shared_ptr<HomeLink> home)
{
    const std::scoped_lock lock(m_mutex);
    m_continuation = std::move(continuation);
    m_home = std::move(home);
}

// ---------------------------------------------------------------------------
// SessionRequest
// ---------------------------------------------------------------------------

QString SessionRequest::clientName() const
{
    return d ? d->clientInfo.value(QStringLiteral("name")).toString() : QString();
}

QString SessionRequest::clientVersion() const
{
    return d ? d->clientInfo.value(QStringLiteral("version")).toString() : QString();
}

QJsonObject SessionRequest::clientInfo() const
{
    return d ? d->clientInfo : QJsonObject();
}

QString SessionRequest::transport() const
{
    return d ? d->transport : QString();
}

SessionPeer SessionRequest::peer() const
{
    return d ? d->peer : SessionPeer();
}

bool SessionRequest::isAnswered() const
{
    return !d || d->isAnswered();
}

ToolProfile SessionRequest::profile() const
{
    return d ? d->profile : ToolProfile::Full;
}

void SessionRequest::approve() const
{
    if (d)
        d->settle(true, { }, true);
}

void SessionRequest::approve(ToolProfile atMost) const
{
    if (d)
        d->settle(true, { }, true, atMost);
}

void SessionRequest::deny(const QString &reason) const
{
    if (d) {
        d->settle(false, reason.isEmpty() ? QStringLiteral("The user refused this client") : reason,
                  true);
    }
}

void SessionRequest::onCancelled(std::function<void()> callback) const
{
    if (d)
        d->onCancelled(std::move(callback));
}

// ---------------------------------------------------------------------------
// ServerPrivate
// ---------------------------------------------------------------------------

void ServerPrivate::admit(Session &session) const
{
    if (session.admission == Session::Admission::Admitted)
        return;
    session.admission = Session::Admission::Admitted;
    session.started = QDateTime::currentDateTime();
    session.listChangesSeen = listChanges;
    session.pendingApproval.reset();
    homeLink->run([server = QPointer<Server>(q), id = session.id, info = session.clientInfo] {
        if (server)
            Q_EMIT server->sessionStarted(id, info);
    });
}

void ServerPrivate::closeSession(const QString &id)
{
    endSession(id);
    for (const auto &transport : local) {
        if (transport)
            transport->closeSession(id);
    }
}

void ServerPrivate::handleInitializeRequest(const SessionPtr &session, const QJsonValue &id,
                                            const QJsonObject &params, const ReplyFunction &reply)
{
    if (session->admission == Session::Admission::Waiting) {
        reply(JsonRpc::error(id, JsonRpc::NotAdmitted,
                             QStringLiteral("initialize was already sent: wait for its answer")));
        return;
    }
    const bool first = session->admission == Session::Admission::New;
    const QJsonObject result = handleInitialize(*session, params);
    if (!first || !hasApproval) {
        admit(*session);
        reply(JsonRpc::result(id, result));
        return;
    }

    // Ask the application, on its thread; answer here, on the sessions' thread.
    askApproval(
            session,
            [this, id, result, reply](const SessionPtr &s, bool approved, const QString &reason) {
                if (approved) {
                    admit(*s);
                    // The approval may have lowered the profile, and the instructions with it.
                    QJsonObject answer = result;
                    putInstructions(answer, s->profile);
                    reply(JsonRpc::result(id, answer));
                    settleWaiting(s, { }); // 2026-07-28 requests sent meanwhile
                    return;
                }
                reply(JsonRpc::error(id, JsonRpc::NotAdmitted, reason));
                settleWaiting(s, reason);
                closeSession(s->id);
            });
}

void ServerPrivate::askApproval(
        const SessionPtr &session,
        std::function<void(const SessionPtr &, bool approved, const QString &reason)> answered)
{
    session->admission = Session::Admission::Waiting;
    const auto request = std::make_shared<SessionRequestPrivate>();
    request->clientInfo = session->clientInfo;
    request->transport = session->transport;
    request->peer = session->peer;
    request->profile = session->profile;
    session->pendingApproval = request;
    // As in startMethod(): a std::function inside another, which the analyzer loses track of.
    // NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks)
    request->arm(
            [this, weak = std::weak_ptr<Session>(session), answered = std::move(answered),
             io = ioLink](bool approved, ToolProfile granted, const QString &reason) {
                io->run([this, weak, answered, approved, granted, reason] {
                    const SessionPtr s = weak.lock();
                    if (!s || !sessions.contains(s->id))
                        return; // it went away meanwhile
                    if (approved) {
                        // The approval can only narrow the listener's profile.
                        s->profile = std::min(s->profile, granted);
                    } else {
                        s->pendingApproval.reset();
                    }
                    answered(s, approved, reason);
                });
            },
            homeLink);
    // NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)
    homeLink->run([this, request] {
        if (approval) {
            approval(SessionRequestPrivate::handle(request));
        } else { // removed since: as without one
            request->settle(true, { }, true);
        }
    });
    const auto timeout = limits.approvalTimeout;
    if (timeout <= std::chrono::milliseconds::zero())
        return; // no time limit, as guiResponseTimeout's 0
    QTimer::singleShot(timeout, ioObject(), [request, timeout] {
        request->settle(
                false,
                QStringLiteral("The application didn't answer within %1 s, so this "
                               "client was refused")
                        .arg(std::chrono::duration_cast<std::chrono::seconds>(timeout).count()),
                false);
    });
}

// ---------------------------------------------------------------------------
// Server
// ---------------------------------------------------------------------------

void Server::setSessionApproval(SessionApproval approval)
{
    SONDE_CHECK_THREAD(this);
    if (sessionCount() > 0) {
        // Loud (design 0031): clients that are in were never asked. A setter rather than a
        // constructor argument, since an application may change its rule while it runs.
        qCritical("Sonde: setSessionApproval() was called while clients are connected, so they "
                  "weren't asked. Set it before listening, or end their sessions "
                  "(Server::endSession()).");
    }
    d->hasApproval = static_cast<bool>(approval);
    d->approval = std::move(approval);
}

QList<SessionInfo> Server::sessions() const
{
    SONDE_CHECK_THREAD(this);
    QList<SessionInfo> list;
    d->runOnIo([&] {
        for (const SessionPtr &s : std::as_const(d->sessions)) {
            if (s->admission == Session::Admission::Admitted && !s->sessionless) {
                list.append({ s->id, s->transport, s->clientInfo, s->peer, s->started,
                              s->protocolVersion, s->profile });
            }
        }
    });
    std::sort(list.begin(), list.end(),
              [](const SessionInfo &a, const SessionInfo &b) { return a.started < b.started; });
    return list;
}

bool Server::endSession(const QString &id)
{
    SONDE_CHECK_THREAD(this);
    bool found = false;
    d->runOnIo([&] {
        found = d->sessions.contains(id);
        if (found)
            d->closeSession(id);
    });
    return found;
}

} // namespace Sonde
