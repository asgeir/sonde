/// @file events.cpp
/// @brief Event buffer, the event_read / event_wait tools and events:// resources.

// Event buffer, event tools and event resources.

#include "inputchanges_p.h"
#include "server_p.h"
#include "stackcapture_p.h"
#include "stalleventsource_p.h"
#include "threadcheck_p.h"

#include <sonde/schema.h>

#include <algorithm>
#include <atomic>
#include <optional>

#include <QtCore/QElapsedTimer>
#include <QtCore/QJsonDocument>
#include <QtCore/QThread>
#include <QtCore/QTimer>

namespace Sonde {

/// @brief Default number of events returned by event_read.
static constexpr int kDefaultReadLimit = 100;
/// @brief Upper bound for the limit argument.
static constexpr int kMaxReadLimit = 2000;
/// @brief Default event_wait timeout.
static constexpr int kDefaultWaitMs = 10000;
/// @brief Upper bound for the event_wait timeout.
static constexpr int kMaxWaitMs = 300000;

/// @brief The events:// resource URI of a source.
static QString resourceUriFor(const QString &sourceName)
{
    return QStringLiteral("events://") + sourceName;
}

bool EventFilter::matches(const Event &e) const
{
    if (e.sequence <= since)
        return false;
    if (e.level < minLevel)
        return false;
    if (!sources.isEmpty() && !sources.contains(e.source))
        return false;
    if (!contains.isEmpty() && !e.message.contains(contains, Qt::CaseInsensitive)
        && !e.category.contains(contains, Qt::CaseInsensitive))
        return false;
    if (!regex.pattern().isEmpty() && !regex.match(e.message).hasMatch()
        && !regex.match(e.category).hasMatch())
        return false;
    if (!category.isEmpty() && e.category != category)
        return false;
    return true;
}

std::optional<EventFilter> EventFilter::fromArguments(const QJsonObject &args, QString *error)
{
    EventFilter f;
    for (const auto &s : args.value(QStringLiteral("sources")).toArray())
        f.sources << s.toString();
    if (args.contains(QStringLiteral("minLevel"))) {
        const auto level = logLevelFromName(args.value(QStringLiteral("minLevel")).toString());
        if (!level) {
            *error = QStringLiteral("Unknown minLevel; use one of: ")
                    + logLevelNames().join(QStringLiteral(", "));
            return std::nullopt;
        }
        f.minLevel = *level;
    }
    f.contains = args.value(QStringLiteral("contains")).toString();
    const QString pattern = args.value(QStringLiteral("regex")).toString();
    if (!pattern.isEmpty()) {
        f.regex = QRegularExpression(pattern);
        if (!f.regex.isValid()) {
            *error = QStringLiteral("Invalid regex: ") + f.regex.errorString();
            return std::nullopt;
        }
    }
    // Clamp before converting: a double outside quint64's range would make the cast undefined.
    // 2^63 is far beyond any real sequence number and exactly representable as a double.
    constexpr double kMaxSince = 9223372036854775808.0;
    const QJsonValue stacks = args.value(QStringLiteral("stacks"));
    if (stacks.isString() && stacks != QJsonValue(QStringLiteral("full"))) {
        *error = QStringLiteral("\"stacks\" is true, false or \"full\"");
        return std::nullopt;
    }
    if (stacks.isString()) {
        f.stacks = EventStacks::Full;
    } else if (stacks.toBool()) {
        f.stacks = EventStacks::Folded;
    }
    const double since = args.value(QStringLiteral("sinceSequence")).toDouble(0);
    f.since = since > 0 ? static_cast<quint64>(qMin(since, kMaxSince)) : 0;
    return f;
}

// --- EventBuffer -------------------------------------------------------------

namespace {

/// @brief Set while this thread is inside EventBuffer::record(): an event emitted
///        from there (a warning from Qt, say) would deadlock on the buffer's mutex.
bool &inRecord()
{
    thread_local bool flag = false;
    return flag;
}

/// @brief @p e as a reply gives it: a stall's idle threads without their frames, unless
///        @p stacks asks for them all (design 0200).
Event shownWith(const Event &e, EventStacks stacks)
{
    if (stacks == EventStacks::Full || e.source != QLatin1StringView("stalls")
        || !e.data.contains(QStringLiteral("threads"))) {
        return e;
    }
    Event shown = e;
    shown.data.insert(QStringLiteral("threads"),
                      Detail::withoutIdleFrames(e.data.value(QStringLiteral("threads")).toArray()));
    return shown;
}

} // namespace

QList<Event> EventBuffer::queryLocked(const EventFilter &filter, int limit, bool newest) const
{
    QList<Event> out;
    if (newest) {
        auto stack = m_stacks.crbegin();
        for (auto it = m_events.crbegin(); it != m_events.crend() && out.size() < limit;
             ++it, ++stack) {
            if (filter.matches(*it)) {
                out.prepend(filter.stacks != EventStacks::None && *stack
                                    ? (*stack)->addedTo(shownWith(*it, filter.stacks),
                                                        filter.stacks == EventStacks::Full)
                                    : shownWith(*it, filter.stacks));
            }
        }
    } else {
        auto stack = m_stacks.cbegin();
        for (auto it = m_events.cbegin(); it != m_events.cend() && out.size() < limit;
             ++it, ++stack) {
            if (filter.matches(*it)) {
                out.append(filter.stacks != EventStacks::None && *stack
                                   ? (*stack)->addedTo(shownWith(*it, filter.stacks),
                                                       filter.stacks == EventStacks::Full)
                                   : shownWith(*it, filter.stacks));
            }
        }
    }
    return out;
}

EventBuffer::Scan EventBuffer::scan(const EventFilter &filter, int limit,
                                    const QDateTime &notBefore) const
{
    const std::scoped_lock lock(m_mutex);
    Scan out;
    const quint64 last = m_nextSequence - 1;
    const quint64 first = m_events.empty() ? last + 1 : m_events.front().sequence;
    EventFilter f = filter;
    f.since = qMin(f.since, last); // later than any yet: from now
    out.lost = f.since + 1 < first;
    out.cursor = qMax(f.since, first - 1);
    // Sequence numbers are consecutive in the buffer, so the start is an index.
    for (auto it =
                 std::next(m_events.cbegin(), static_cast<std::ptrdiff_t>(out.cursor + 1 - first));
         it != m_events.cend(); ++it) {
        const Event &e = *it;
        const bool match = f.matches(e);
        if (match && notBefore.isValid() && e.timestamp < notBefore) {
            out.aged = true;
        } else if (match && out.events.size() >= limit) {
            out.hasMore = true;
            break;
        } else if (match) {
            out.events.append(shownWith(e, f.stacks));
        }
        out.cursor = e.sequence;
    }
    return out;
}

QList<Event> EventBuffer::query(const EventFilter &filter, int limit, bool newest) const
{
    const std::scoped_lock lock(m_mutex);
    return queryLocked(filter, limit, newest);
}

void EventBuffer::trimLocked()
{
    while (m_events.size() > static_cast<size_t>(m_capacity)) {
        m_events.pop_front();
        m_stacks.pop_front();
        ++m_dropped;
    }
    // Notifications not sent yet are bounded the same way, should the
    // sessions' thread fall behind.
    while (m_pending.events.size() > m_capacity)
        m_pending.events.removeFirst();
}

void EventBuffer::record(const Event &incoming)
{
    if (inRecord())
        return; // emitted from inside record() itself; see inRecord()
    inRecord() = true;
    std::shared_ptr<HomeLink> link;
    std::function<void()> flush;
    {
        const std::scoped_lock lock(m_mutex);
        Event e = incoming;
        e.sequence = m_nextSequence++;
        m_events.push_back(e);
        m_stacks.push_back(Detail::stackBeingEmitted(e));
        m_pending.events.append(e);
        // While the flush can't run (its thread is blocked), the notifications waiting for
        // it are kept to the buffer's size too: the oldest go, as from the buffer.
        if (m_pending.events.size() > m_capacity)
            m_pending.events.removeFirst();
        trimLocked();
        for (auto it = m_waiters.begin(); it != m_waiters.end();) {
            if ((*it)->filter.matches(e)) {
                m_pending.matches.append(
                        { (*it)->call, queryLocked((*it)->filter, (*it)->limit, false) });
                it = m_waiters.erase(it);
            } else {
                ++it;
            }
        }
        if (!m_flushPosted && m_flushLink) {
            m_flushPosted = true;
            link = m_flushLink;
            flush = m_flush;
        }
    }
    // Posted, never run inline: this may be deep inside a transport.
    if (link)
        link->post(std::move(flush));
    inRecord() = false;
}

QList<Event> EventBuffer::queryOrWait(const std::shared_ptr<Waiter> &waiter)
{
    const std::scoped_lock lock(m_mutex);
    QList<Event> existing = queryLocked(waiter->filter, waiter->limit, false);
    if (existing.isEmpty())
        m_waiters.append(waiter);
    return existing;
}

bool EventBuffer::removeWaiter(const std::shared_ptr<Waiter> &waiter)
{
    const std::scoped_lock lock(m_mutex);
    return m_waiters.removeOne(waiter);
}

EventBuffer::Pending EventBuffer::takePending()
{
    const std::scoped_lock lock(m_mutex);
    m_flushPosted = false;
    return std::exchange(m_pending, { });
}

void EventBuffer::setFlush(std::shared_ptr<HomeLink> link, std::function<void()> flush)
{
    const std::scoped_lock lock(m_mutex);
    m_flushLink = std::move(link);
    m_flush = std::move(flush);
    m_flushPosted = false; // a flush posted to the old link may never run
}

quint64 EventBuffer::lastSequence() const
{
    const std::scoped_lock lock(m_mutex);
    return m_nextSequence - 1;
}

quint64 EventBuffer::firstSequence() const
{
    const std::scoped_lock lock(m_mutex);
    return m_events.empty() ? 0 : m_events.front().sequence;
}

int EventBuffer::capacity() const
{
    const std::scoped_lock lock(m_mutex);
    return m_capacity;
}

void EventBuffer::setCapacity(int capacity)
{
    const std::scoped_lock lock(m_mutex);
    m_capacity = qMax(1, capacity);
    trimLocked();
}

// --- ServerPrivate ---------------------------------------------------------------

QJsonArray ServerPrivate::eventsJson(const QList<Event> &list)
{
    QJsonArray out;
    for (const Event &e : list)
        out.append(e.toJson());
    return out;
}

QString ServerPrivate::formatEvents(const QList<Event> &list)
{
    QStringList lines;
    lines.reserve(list.size());
    for (const Event &e : list)
        lines << e.toLine();
    return lines.join(QLatin1Char('\n'));
}

void ServerPrivate::flushEvents()
{
    // Through ioLink: a flush posted before the worker started runs on this
    // thread, but the sessions may be the worker's by now (design 0015, phase 3).
    ioLink->run([this] {
        const EventBuffer::Pending pending = eventBuffer->takePending();
        for (const Event &e : pending.events) {
            sendLogMessage(e.level, e.source, e.toJson());
            dirtyEventResources.insert(resourceUriFor(e.source));
        }
        if (!pending.events.isEmpty())
            deliverEventStreams(); // from the buffer, so none is missed (design 0075)
        for (const EventBuffer::Match &m : pending.matches) {
            m.call.finish(ToolResult::structured(
                    QJsonObject{ { QStringLiteral("matched"), true },
                                 { QStringLiteral("met"), true },
                                 { QStringLiteral("lastSequence"),
                                   static_cast<qint64>(m.events.constLast().sequence) },
                                 { QStringLiteral("events"), eventsJson(m.events) } }));
        }
        if (dirtyEventResources.isEmpty() || eventResourcesScheduled)
            return;
        // Resource updates are throttled to one per resource every 250 ms.
        eventResourcesScheduled = true;
        QTimer::singleShot(250, ioObject(), [this] {
            ioLink->run([this] {
                eventResourcesScheduled = false;
                const auto uris = std::exchange(dirtyEventResources, { });
                for (const QString &uri : uris)
                    notifyResourceUpdated(uri);
            });
        });
    });
}

namespace {

/// @brief The filter arguments shared by event_read and event_wait (sources limited to @p sourceNames).
QJsonObject filterProperties(const QStringList &sourceNames)
{
    return QJsonObject{
        { QStringLiteral("sources"),
          Schema::arrayProperty(Schema::enumProperty(sourceNames, QString()),
                                QStringLiteral("Only these sources.")) },
        { QStringLiteral("minLevel"),
          Schema::enumProperty(logLevelNames(), QStringLiteral("Lowest level.")) },
        { QStringLiteral("contains"),
          Schema::property(JsonType::String, QStringLiteral("Text in message or category.")) },
        { QStringLiteral("regex"),
          Schema::property(JsonType::String, QStringLiteral("Regex on message or category.")) },
        { QStringLiteral("limit"),
          Schema::property(JsonType::Integer, QStringLiteral("Most events.")) },
    };
}

/// @brief The limit argument, bounded to 1..kMaxReadLimit.
int limitArgument(const QJsonObject &args)
{
    return qBound(1, args.value(QStringLiteral("limit")).toInt(kDefaultReadLimit), kMaxReadLimit);
}

/// @brief event_read's limit argument: 0 for no events, only where the buffer is
///        (design 0083), up to kMaxReadLimit; std::nullopt for a negative one.
std::optional<int> readLimitArgument(const QJsonObject &args)
{
    const int limit = args.value(QStringLiteral("limit")).toInt(kDefaultReadLimit);
    if (limit < 0)
        return std::nullopt;
    return std::min(limit, kMaxReadLimit);
}

/// @brief The event_wait result for @p matched events (empty: timed out after @p timeoutMs).
///        `met` is the same as `matched`, so `sonde` and scripts check it as state_wait's
///        (design 0035).
ToolResult waitResult(const QList<Event> &matched, quint64 lastSequence, int timeoutMs)
{
    if (matched.isEmpty()) {
        return ToolResult::structured(QJsonObject{ { QStringLiteral("matched"), false },
                                                   { QStringLiteral("met"), false },
                                                   { QStringLiteral("lastSequence"),
                                                     static_cast<qint64>(lastSequence) } })
                .setMessage(QStringLiteral("Timed out after %1 ms; no matching events.")
                                    .arg(timeoutMs));
    }
    return ToolResult::structured(QJsonObject{
            { QStringLiteral("matched"), true },
            { QStringLiteral("met"), true },
            { QStringLiteral("lastSequence"), static_cast<qint64>(matched.constLast().sequence) },
            { QStringLiteral("events"), ServerPrivate::eventsJson(matched) } });
}

} // namespace

ToolResult ServerPrivate::eventsRead(const QJsonObject &args) const
{
    QString error;
    const auto filter = EventFilter::fromArguments(args, &error);
    if (!filter)
        return ToolResult::error(error);
    const std::optional<int> readLimit = readLimitArgument(args);
    if (!readLimit) {
        return ToolResult::error(
                QStringLiteral("'limit' is a number from 0: 0 gives only lastSequence"));
    }
    const int limit = *readLimit;
    const bool tail = args.contains(QStringLiteral("sinceSequence"));
    if (limit == 0) {
        // Only where the buffer is, to wait from (design 0083): its newest event, whatever
        // the filter, and whether any buffered event matches.
        const bool any = !queryEvents(*filter, 1, !tail).isEmpty();
        return ToolResult::structured(QJsonObject{ { QStringLiteral("count"), 0 },
                                                   { QStringLiteral("lastSequence"),
                                                     static_cast<qint64>(lastSequence()) },
                                                   { QStringLiteral("more"), any },
                                                   { QStringLiteral("events"), QJsonArray() } })
                .setMessage(QStringLiteral("0 event(s); the buffer holds #%1..#%2")
                                    .arg(eventBuffer->firstSequence())
                                    .arg(lastSequence()));
    }

    // Where the buffer was before the query: with nothing shown, the reply says it has read up
    // to here. Read after the query, an event added in between, on another thread, would be
    // counted as read without being shown, and the next read from lastSequence would skip it.
    const quint64 before = lastSequence();
    // Ask for one more than the limit to learn whether there are more.
    QList<Event> shown = queryEvents(*filter, limit + 1, !tail);
    const bool more = shown.size() > limit;
    if (more && tail) {
        shown.removeLast();
    } else if (more) {
        shown.removeFirst();
    }

    quint64 last = shown.isEmpty() ? before : shown.constLast().sequence;
    if (shown.isEmpty() && tail)
        last = filter->since;

    QString message = QStringLiteral("%1 event(s); the buffer holds #%2..#%3")
                              .arg(shown.size())
                              .arg(eventBuffer->firstSequence())
                              .arg(lastSequence());
    if (more && tail) {
        message += QStringLiteral("; more available (call again with sinceSequence=%1)").arg(last);
    } else if (more) {
        message += QStringLiteral("; older matches omitted (raise limit or use sinceSequence)");
    }
    return ToolResult::structured(
                   QJsonObject{ { QStringLiteral("count"), shown.size() },
                                { QStringLiteral("lastSequence"), static_cast<qint64>(last) },
                                { QStringLiteral("more"), more },
                                { QStringLiteral("events"), eventsJson(shown) } })
            .setMessage(message);
}

void ServerPrivate::eventsWait(const ToolCall &call) const
{
    const QJsonObject args = call.arguments();
    QString error;
    auto filter = EventFilter::fromArguments(args, &error);
    if (!filter) {
        call.fail(error);
        return;
    }
    if (!args.contains(QStringLiteral("sinceSequence")))
        filter->since = lastSequence();
    const int limit = limitArgument(args);
    const int timeout =
            qBound(0, args.value(QStringLiteral("timeoutMs")).toInt(kDefaultWaitMs), kMaxWaitMs);

    const auto waiter = std::make_shared<EventBuffer::Waiter>();
    waiter->filter = *filter;
    waiter->call = call;
    waiter->limit = limit;
    if (const QList<Event> existing = eventBuffer->queryOrWait(waiter); !existing.isEmpty()) {
        call.finish(waitResult(existing, lastSequence(), timeout));
        return;
    }

    // Runs on the sessions' thread in WorkerThread mode, so this may be any thread:
    // whoever removes the waiter answers it. The timer is parented to the call's
    // context, so it goes away when the call ends.
    const std::weak_ptr<EventBuffer::Waiter> weak = waiter;
    QTimer::singleShot(timeout, call.context(), [buffer = eventBuffer, weak, timeout] {
        if (const auto w = weak.lock(); w && buffer->removeWaiter(w))
            w->call.finish(waitResult({ }, buffer->lastSequence(), timeout));
    });
    call.onCancelled([buffer = eventBuffer, weak] {
        if (const auto w = weak.lock())
            buffer->removeWaiter(w);
    });
}

void ServerPrivate::registerEventTools()
{
    QStringList names;
    for (const auto &s : std::as_const(sources)) {
        if (s)
            names << s->name();
    }
    const QJsonObject filterProps = filterProperties(names);

    QJsonObject readProps = filterProps;
    readProps.insert(QStringLiteral("limit"),
                     Schema::property(JsonType::Integer,
                                      QStringLiteral("Most events; 0: only lastSequence.")));
    readProps.insert(QStringLiteral("sinceSequence"),
                     Schema::property(JsonType::Integer,
                                      QStringLiteral("Only events after this one, oldest first.")));
    // true folds Qt's and Sonde's frames; "full" keeps them (design 0196). No enum, for the
    // tool list's budget: fromArguments() refuses another string.
    readProps.insert(
            QStringLiteral("stacks"),
            QJsonObject{ { QStringLiteral("type"),
                           QJsonArray{ QStringLiteral("boolean"), QStringLiteral("string") } },
                         { QStringLiteral("description"),
                           QStringLiteral("Call stacks of focus and signals; \"full\" "
                                          "unfolds.") } });
    ToolDefinition read;
    read.name = QStringLiteral("event_read");
    read.profile = ToolProfile::Monitor;
    read.title = QStringLiteral("Read events");
    read.description = QStringLiteral("Read buffered events, newest last.");
    read.inputSchema = Schema::object(readProps);
    read.annotations = QJsonObject{ { QStringLiteral("readOnlyHint"), true } };
    // Both read only the buffer, so they answer while the server's thread is blocked.
    addThreadSafeTool(read,
                      [this](const ToolCall &call) { call.finish(eventsRead(call.arguments())); });

    QJsonObject waitProps = filterProps;
    waitProps.insert(
            QStringLiteral("sinceSequence"),
            Schema::property(JsonType::Integer, QStringLiteral("Only events after this one.")));
    waitProps.insert(QStringLiteral("timeoutMs"),
                     Schema::property(JsonType::Integer, QStringLiteral("Longest wait.")));
    ToolDefinition wait;
    wait.name = QStringLiteral("event_wait");
    wait.profile = ToolProfile::Monitor;
    wait.title = QStringLiteral("Wait for an event");
    wait.description = QStringLiteral(
            "Wait for matching events and return them: note lastSequence (from "
            "event_read or another tool's reply), act, then give it as sinceSequence.");
    wait.inputSchema = Schema::object(waitProps);
    wait.annotations = QJsonObject{ { QStringLiteral("readOnlyHint"), true } };
    addThreadSafeTool(wait, [this](const ToolCall &call) { eventsWait(call); });

    // The ideas event_read, event_wait and the tools that record events share (design 0072).
    // Added once: appendInstructions() skips a paragraph that is already there.
    q->appendInstructions(QStringLiteral(
            "Events go to one numbered log that event_read and event_wait read, each from a "
            "source, such as 'log' (the application's log) or 'stalls' (freezes). To see what "
            "an action causes, take lastSequence first (event_read with limit 0), act, then "
            "give it as sinceSequence."));
}

// ---------------------------------------------------------------------------

void Server::addEventSource(EventSource *source)
{
    SONDE_CHECK_THREAD(this);
    Q_ASSERT(source);
    if (d->sources.contains(source))
        return;
    if (!source->parent())
        source->setParent(this);
    d->sources.append(source);
    d->updateEventStacks();

    // Direct: recorded on the emitting thread, so events from other threads reach
    // the buffer while this one is blocked. The lambda holds only the buffer, which
    // stays valid however long an emission on another thread takes.
    connect(
            source, &EventSource::eventOccurred, this,
            [buffer = d->eventBuffer](const Sonde::Event &e) { buffer->record(e); },
            Qt::DirectConnection);
    if (auto *stalls = qobject_cast<StallEventSource *>(source)) {
        d->stallSources.append(stalls);
        StallEventSourcePrivate::get(stalls)->lateCallLogs.emplace_back(d->lateCalls);
        StallEventSourcePrivate::get(stalls)->callRecords->add(d->mainCalls);
        d->updateStackSampling();
    }
    const QString name = source->name();
    connect(source, &QObject::destroyed, this, [this, name] {
        d->sources.removeAll(nullptr);
        d->updateStackSampling();
        removeResource(resourceUriFor(name));
        d->registerEventTools();
        d->eventTypesChanged();
    });

    ResourceDefinition res;
    res.uri = resourceUriFor(name);
    res.name = name;
    res.title = QStringLiteral("%1 events").arg(name);
    res.description = source->description().isEmpty()
            ? QStringLiteral("Most recent events from '%1'").arg(name)
            : QStringLiteral("Most recent events: %1").arg(source->description());
    res.mimeType = QStringLiteral("text/plain");
    d->addThreadSafeResource(res, [buffer = d->eventBuffer, name](const QString &) {
        EventFilter f;
        f.sources << name;
        return ResourceContents::fromText(ServerPrivate::formatEvents(buffer->query(f, 500, true)));
    });

    d->registerEventTools();
    d->eventTypesChanged();
}

QList<EventSource *> Server::eventSources() const
{
    SONDE_CHECK_THREAD(this);
    QList<EventSource *> list;
    for (const auto &s : d->sources) {
        if (s)
            list << s.data();
    }
    return list;
}

void Server::setEventBufferCapacity(int capacity)
{
    SONDE_CHECK_THREAD(this);
    d->eventBuffer->setCapacity(capacity);
}

int Server::eventBufferCapacity() const
{
    SONDE_CHECK_THREAD(this);
    return d->eventBuffer->capacity();
}

namespace {

/// @brief @p e as an input's reply lists it: Event::toLine(), but a log line's place in the
///        code as "(main.cpp:122)" rather than its data, whose file is a full path, and a
///        stall without its stacks.
QString shortLine(const Event &e)
{
    if (e.source == QLatin1StringView("stalls") && e.data.contains(QStringLiteral("samples"))) {
        // One line, and how to get the stacks (design 0149).
        Event stall = e;
        stall.message = StallEventSourcePrivate::withoutStacks(
                                e,
                                QStringLiteral(": event_read {\"sources\": [\"stalls\"], "
                                               "\"sinceSequence\": %1}.")
                                        .arg(e.sequence - 1))
                                .replace(QStringLiteral("\nInside"), QStringLiteral(" Inside"));
        stall.data = { };
        return stall.toLine().replace(u'\n', QStringLiteral("\n    "));
    }
    Event shown = e;
    QString where;
    const QString file = e.data.value(QStringLiteral("file")).toString();
    if (e.source == QLatin1StringView("log") && !file.isEmpty()) {
        where = QStringLiteral(" (%1:%2)")
                        .arg(file.section(u'/', -1).section(u'\\', -1))
                        .arg(e.data.value(QStringLiteral("line")).toInt());
        shown.data = { };
    }
    return (shown.toLine() + where).replace(u'\n', QStringLiteral("\n    "));
}

/// @brief Whether @p e is a `stalls` event for a block that was over before @p input began.
///        A stall's event comes once the block ends, after the sampler's next tick, so one
///        that ended just before an input is added to the buffer during it. Its `beganAt` is
///        the last tick before the block, so the block began within a tick of it, and ended
///        at least `blockedMs` after it. One that began a tick or more before the input and
///        lasted less than the time to the input is left out; a short one the input itself
///        caused began within a tick of the input, and stays.
bool stallBefore(const Event &e, const QDateTime &input)
{
    if (e.source != QLatin1StringView("stalls") || e.data.value(QStringLiteral("ongoing")).toBool())
        return false;
    const QDateTime began = QDateTime::fromString(
            e.data.value(QStringLiteral("beganAt")).toString(), Qt::ISODateWithMs);
    if (!began.isValid() || !input.isValid())
        return false;
    const qint64 tick = Detail::StackSampler::kTick.count();
    const qint64 blocked = e.data.value(QStringLiteral("blockedMs")).toInteger();
    return began.addMSecs(tick) < input && began.addMSecs(blocked) < input;
}

/// @brief Whether @p e is a window that Qt's own code showed, hid or deleted (design 0151, D5).
///        A timer of Qt's runs what the application connected to it, and a close() that is all
///        there is to name may be one the application queued: those aren't surely Qt's doing.
bool closedByQt(const Event &e)
{
    if (e.source != QLatin1StringView("windows"))
        return false;
    const QString function = e.data.value(QStringLiteral("through"))
                                     .toObject()
                                     .value(QStringLiteral("function"))
                                     .toString();
    return !function.isEmpty() && !function.contains(QLatin1StringView("Timer::"))
            && !function.contains(QLatin1StringView("::close"));
}

} // namespace

Detail::InputEvents Detail::InputEvents::record(const ToolCall &call)
{
    InputEvents events;
    const ToolCallPrivate *state = ServerPrivate::state(call);
    Server *server = state ? state->server.data() : nullptr;
    if (!server)
        return events;
    events.m_buffer = ServerPrivate::get(server)->eventBuffer;
    events.m_server = server;
    events.m_since = events.m_buffer->lastSequence();
    events.m_beganSteadyMs = Detail::MainThreadCalls::nowMs();
    events.m_began = QDateTime::currentDateTime();
    // The categories that logged steadily before (0131, D3): a few times in two seconds,
    // so the one line the agent's previous action logged doesn't count.
    const QDateTime from = QDateTime::currentDateTime().addMSecs(-kSteadyLoggingMs);
    QHash<std::pair<QString, QString>, int> recent;
    for (const Event &e : events.m_buffer->query(EventFilter(), 500, true)) {
        if (e.timestamp >= from)
            recent.insert({ e.source, e.category }, recent.value({ e.source, e.category }) + 1);
    }
    for (auto it = recent.cbegin(); it != recent.cend(); ++it) {
        if (it.value() >= kSteadyLoggingEvents)
            events.m_steady.insert(it.key());
    }
    return events;
}

Detail::InputEvents::Report Detail::InputEvents::report() const
{
    Report r;
    if (!m_buffer)
        return r;
    r.since = m_since;
    EventFilter after;
    after.since = m_since;
    QList<Event> listed;
    QStringList steadyNames;
    int steady = 0;
    for (const Event &e : m_buffer->query(after, 1000, false)) {
        if (e.source == QLatin1StringView("focus"))
            continue; // the reply's focus line gives it
        if (stallBefore(e, m_began))
            continue; // over before the input began
        if (closedByQt(e))
            continue; // a menu that closed when its entry was clicked is no news
        ++r.logged;
        // A warning or an error is listed whatever its category: a steady one is how an
        // application says what went wrong, uncategorized qWarning()s among others.
        if (e.level < LogLevel::Warning && m_steady.contains({ e.source, e.category })) {
            ++steady;
            const QString name = e.category.isEmpty()
                    ? e.source
                    : QStringLiteral("%1[%2]").arg(e.source, e.category);
            if (!steadyNames.contains(name))
                steadyNames << name;
            continue;
        }
        listed << e;
    }
    // A stall that ended during the input and whose event the wait didn't catch (design
    // 0189, D4): said so, in words that don't claim a block, which its samples decide.
    QStringList owedLines;
    for (const StallEventSourcePrivate::OwedStall &o : owedSince()) {
        ++r.logged;
        owedLines << QStringLiteral("Timers on the main thread came about %1 ms late during "
                                    "this call; its `stalls` event is still being written: "
                                    "event_wait {\"sources\": [\"stalls\"], "
                                    "\"sinceSequence\": %2}.%3")
                             .arg(o.blockedMs)
                             .arg(m_buffer->lastSequence())
                             .arg(QString(o.inside).replace(u'\n', u' '));
    }
    if (r.logged == 0)
        return r;
    // Warnings and errors first, then in order (0131, D2); said when it moved one, as the
    // numbers are then out of order (tour run 17).
    const auto warningsFirst = [](const Event &a, const Event &b) {
        return (a.level >= LogLevel::Warning) > (b.level >= LogLevel::Warning);
    };
    const bool moved = !std::is_sorted(listed.begin(), listed.end(), warningsFirst);
    std::stable_sort(listed.begin(), listed.end(), warningsFirst);
    QStringList lines;
    for (const Event &e : listed.mid(0, kInputEventLines))
        lines << shortLine(e);
    if (steady > 0) {
        lines << QStringLiteral("(and %1 from categories that were logging before: %2)")
                         .arg(steady)
                         .arg(steadyNames.join(QStringLiteral(", ")));
    }
    if (listed.size() > kInputEventLines) {
        lines << QStringLiteral("(%1 more: event_read {\"sinceSequence\": %2})")
                         .arg(listed.size() - kInputEventLines)
                         .arg(m_since);
    }
    lines << owedLines;
    r.text = (moved ? QStringLiteral("\nLogged, warnings first:\n  ")
                    : QStringLiteral("\nLogged:\n  "))
            + lines.join(QStringLiteral("\n  "));
    return r;
}

namespace {

/// @brief See InputEvents::stallWaitPolls().
std::atomic<quint64> &stallPolls()
{
    static std::atomic<quint64> polls{ 0 };
    return polls;
}

} // namespace

quint64 Detail::InputEvents::stallWaitPolls()
{
    return stallPolls();
}

void Detail::InputEvents::countStallWaitPoll()
{
    ++stallPolls();
}

QList<StallEventSourcePrivate::OwedStall> Detail::InputEvents::owedSince() const
{
    QList<StallEventSourcePrivate::OwedStall> owed;
    if (!m_server)
        return owed;
    for (const StallEventSourcePrivate::OwedStall &o : ServerPrivate::get(m_server)->owedStalls()) {
        // One that ended before the input is no more the input's than its event would be
        // (stallBefore()).
        if (o.endedSteadyMs >= m_beganSteadyMs)
            owed << o;
    }
    return owed;
}

bool Detail::InputEvents::stallOwed() const
{
    return !owedSince().isEmpty();
}

void Detail::InputEvents::whenNoStallOwed(const ToolCall &call, std::function<void()> done) const
{
    if (!stallOwed()) {
        done();
        return;
    }
    const QObject *context = call.context();
    if (!context)
        return; // the call has ended
    QElapsedTimer waited;
    waited.start();
    // Polled, as the scroll wait is: the event comes on the stalls source's tick, once the
    // sampler has named its samples, and nothing signals that.
    const auto poll = std::make_shared<std::function<void()>>();
    *poll = [events = *this, context, waited, done = std::move(done),
             self = std::weak_ptr<std::function<void()>>(poll)] {
        if (events.stallOwed() && waited.elapsed() < kStallWaitMs) {
            if (const auto again = self.lock()) {
                countStallWaitPoll();
                QTimer::singleShot(kStallPollMs, context, [again] { (*again)(); });
            }
            return;
        }
        done();
    };
    countStallWaitPoll();
    QTimer::singleShot(kStallPollMs, context, [poll] { (*poll)(); });
}

QList<StallEventSourcePrivate::OwedStall> ServerPrivate::owedStalls() const
{
    QList<StallEventSourcePrivate::OwedStall> owed;
    for (const QPointer<StallEventSource> &source : stallSources) {
        // A source on another thread can't be asked; the server doesn't sample it either.
        if (source && source->thread() == QThread::currentThread())
            owed << StallEventSourcePrivate::get(source.data())->owed();
    }
    return owed;
}

} // namespace Sonde
