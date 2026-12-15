/// @file toolcall.cpp
/// @brief ToolCall and ToolCallPrivate: one tool call, its result, progress and cancellation.

#include "server_p.h"
#include "log_p.h"

namespace Sonde {

// ---------------------------------------------------------------------------
// ToolCall
// ---------------------------------------------------------------------------

ToolCallPrivate::~ToolCallPrivate()
{
    if (finished)
        return;
    if (quitting && *quitting) {
        // Not a fault: the application left its event loop, perhaps because of this call,
        // and took the rest of the call with it.
        finish(quitResult(toolName));
        return;
    }
    finish(ToolResult::error(QStringLiteral("Internal error: the tool handler for '%1' "
                                            "did not produce a result.")
                                     .arg(toolName)));
}

ToolResult ToolCallPrivate::quitResult(const QString &toolName)
{
    return ToolResult::text(QStringLiteral("The application quit before '%1' finished; the call "
                                           "may have been what made it quit.")
                                    .arg(toolName));
}

void ToolCallPrivate::finish(const ToolResult &result)
{
    complete(result, false);
}

bool ToolCallPrivate::expire(const ToolResult &result)
{
    return complete(result, true);
}

namespace {

/// @brief The first line of @p result's text, or "error: " and it, for the stalls event.
QString outcomeOf(const ToolResult &result)
{
    QString text;
    for (const auto &block : result.content()) {
        const QJsonObject o = block.toObject();
        if (o.value(QStringLiteral("type")).toString() == QLatin1String("text")) {
            text = o.value(QStringLiteral("text")).toString();
            break;
        }
    }
    text = text.section(QLatin1Char('\n'), 0, 0).trimmed();
    constexpr qsizetype kMaxOutcome = 200;
    if (text.size() > kMaxOutcome)
        text = text.left(kMaxOutcome) + QStringLiteral("...");
    return result.isError() ? QStringLiteral("error: ") + text : text;
}

} // namespace

bool ToolCallPrivate::answerEarly(const ToolResult &result)
{
    ReplyFunction deliver;
    QList<std::function<void()>> handlers;
    {
        const std::scoped_lock lock(mutex);
        if (finished || !started)
            return false;
        finished = true;
        answeredEarly = true;
        answeredAtMs = ServerPrivate::nowMs();
        deliver = std::exchange(reply, nullptr);
        handlers = std::exchange(cancelHandlers, { });
        matchNotes.clear();
        // The context stays: the handler may still use it. A late finish deletes it.
    }
    const QJsonObject response = JsonRpc::result(requestId, result.toJson());
    if (link) {
        link->run([weak = session, key = requestKey, deliver = std::move(deliver), response] {
            if (const auto s = weak.lock())
                s->activeCalls.remove(key);
            if (deliver)
                deliver(response);
        });
    }
    // A handler that can stop on cancel does, once the server's thread runs again.
    if (!handlers.isEmpty() && guiLink) {
        guiLink->run([handlers] {
            for (const auto &h : handlers)
                h();
        });
    }
    return true;
}

bool ToolCallPrivate::complete(const ToolResult &result, bool onlyIfNotStarted)
{
    ReplyFunction deliver;
    QObject *ctx = nullptr;
    bool send = false;
    QStringList notes;
    {
        const std::scoped_lock lock(mutex);
        if (answeredEarly && !onlyIfNotStarted && context != nullptr) {
            // Finished after Sonde answered it: noted for the stalls event, not sent.
            ctx = std::exchange(context, nullptr);
            const qint64 begun = startedAtMs;
            const qint64 now = ServerPrivate::nowMs();
            if (lateLog) {
                lateLog->add({ toolName, answeredAtMs - begun, now - begun, outcomeOf(result) });
            }
        }
        if (ctx) {
            ctx->deleteLater();
            return true;
        }
        if (finished || (onlyIfNotStarted && started))
            return false;
        finished = true;
        send = !cancelled;
        deliver = std::exchange(reply, nullptr);
        cancelHandlers.clear();
        ctx = std::exchange(context, nullptr);
        notes = std::exchange(matchNotes, { });
    }
    // The bookkeeping and the reply belong to the server's thread: done right
    // away when finishing there (as always), posted when a handler finishes
    // from another thread.
    ToolResult withNotes = result;
    if (!notes.isEmpty())
        withNotes.addText(notes.join(QLatin1Char('\n')));
    const QJsonObject response =
            send ? JsonRpc::result(requestId, withNotes.toJson()) : QJsonObject();
    // What the call logged on the main thread goes in the buffer before its reply (0110).
    Detail::deliverQueuedLogLines();
    if (link) {
        // A cancelled call is delivered too, as an empty response: the transport must know
        // it is done, to free an HTTP POST or finish a batch (design 0074).
        link->run([weak = session, key = requestKey, deliver = std::move(deliver), response] {
            if (const auto s = weak.lock())
                s->activeCalls.remove(key);
            if (deliver)
                deliver(response);
        });
    }
    if (ctx)
        ctx->deleteLater(); // safe from any thread; deleted on its own thread
    return true;
}

void ToolCallPrivate::cancel()
{
    QList<std::function<void()>> handlers;
    {
        const std::scoped_lock lock(mutex);
        if (finished || cancelled)
            return;
        cancelled = true;
        handlers = std::exchange(cancelHandlers, { });
    }
    // Outside the lock: a handler may call ToolCall functions. A cancelled call
    // gets no reply, so a finish() from another thread meanwhile sends nothing to the
    // client (the transport gets an empty response).
    // The callbacks belong to the server's thread, like the handler: run there
    // (inline if already there, posted from the worker in WorkerThread mode).
    const auto runHandlers = [handlers] {
        for (const auto &h : handlers)
            h();
    };
    if (guiLink) {
        guiLink->run(runHandlers);
    } else {
        runHandlers();
    }
    finish(ToolResult::error(QStringLiteral("Cancelled")));
}

QString ToolCall::toolName() const
{
    return d ? d->toolName : QString();
}
QJsonObject ToolCall::arguments() const
{
    return d ? d->arguments : QJsonObject();
}
QString ToolCall::sessionId() const
{
    return d ? d->sessionId : QString();
}
ToolProfile ToolCall::profile() const
{
    return d ? d->profile : ToolProfile::Full;
}
bool ToolCall::isFinished() const
{
    return !d || d->finished;
}
bool ToolCall::isCancelled() const
{
    return d && d->cancelled;
}
QObject *ToolCall::context() const
{
    if (!d)
        return nullptr;
    const std::scoped_lock lock(d->mutex);
    return d->context;
}

void ToolCall::finish(const ToolResult &result) const
{
    if (d)
        d->finish(result);
}

void ToolCall::reportProgress(double progress, double total, const QString &message) const
{
    if (!d || d->finished || d->progressToken.isUndefined() || d->progressToken.isNull()
        || !d->link)
        return;
    QJsonObject params{ { QStringLiteral("progressToken"), d->progressToken },
                        { QStringLiteral("progress"), progress } };
    if (total >= 0)
        params.insert(QStringLiteral("total"), total);
    if (!message.isEmpty())
        params.insert(QStringLiteral("message"), message);
    // Sessions belong to the server's thread.
    d->link->run([server = d->server, weak = d->session, key = d->requestKey, params] {
        const auto s = weak.lock();
        if (server && s) {
            ServerPrivate::get(server)->notifyRequest(
                    *s, key, QStringLiteral("notifications/progress"), params);
        }
    });
}

void ToolCall::onCancelled(std::function<void()> callback) const
{
    if (!d)
        return;
    const std::scoped_lock lock(d->mutex);
    if (d->finished || d->cancelled)
        return;
    d->cancelHandlers.append(std::move(callback));
}

} // namespace Sonde
