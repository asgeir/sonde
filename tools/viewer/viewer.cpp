/// @file viewer.cpp
/// @brief sonde-viewer's additions to the relay (design 0071).

#include "viewer.h"

#include "daemonclient.h"
#include "mirrors.h"
#include "upstream.h"

#include <sonde/eventsource.h>
#include <sonde/guitools.h>
#include <sonde/objecttree.h>
#include <sonde/qmlwindowtools.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QEventLoop>
#include <QtCore/QJsonDocument>
#include <QtCore/QRandomGenerator>
#include <QtCore/QRegularExpression>
#include <QtCore/QTimer>
#include <QtGui/QGuiApplication>
#include <QtGui/QWindow>
#include <QtNetwork/QLocalServer>

#include <algorithm>
#include <utility>

namespace Sonde::Viewer {

namespace {

/// @brief The tools the viewer adds when the application lacks them, in the order it adds
///        them.
const QStringList &addable()
{
    static const QStringList names{ QStringLiteral("ui_open"),
                                    QStringLiteral("ui_close"),
                                    QStringLiteral("ui_template_list"),
                                    QStringLiteral("ui_template_save"),
                                    QStringLiteral("ui_template_delete"),
                                    QStringLiteral("window_list"),
                                    QStringLiteral("window_screenshot") };
    return names;
}

/// @brief The window tools the viewer answers for its own windows even when the application
///        has them: it adds ui_open, so its windows exist (design 0114).
const QStringList &answeredBeside()
{
    static const QStringList names{ QStringLiteral("window_list"),
                                    QStringLiteral("window_screenshot") };
    return names;
}

/// @brief What Sonde::Quick's ui_open says works on its window.
constexpr QLatin1StringView kQuickWorksOn{ "window_screenshot and object_tree work on it too." };
/// @brief What the viewer says instead: there, object_tree and the rest are the
///        application's (design 0114).
constexpr QLatin1StringView kViewerWorksOn{
    "window_screenshot and window_list show it; object_tree and the other tools are the "
    "application's."
};

/// @brief How long start() waits for the viewer's own server.
constexpr int kStartTimeoutMs = 10000;
/// @brief Most events one event_read copies.
constexpr int kEventsPerRead = 500;

/// @brief A tool's result for @p response: its result, or a failed result with its error.
QJsonObject resultOf(const QJsonObject &response)
{
    if (response.contains(QStringLiteral("result")))
        return response.value(QStringLiteral("result")).toObject();
    const QString message = response.value(QStringLiteral("error"))
                                    .toObject()
                                    .value(QStringLiteral("message"))
                                    .toString(QStringLiteral("no answer"));
    return { { QStringLiteral("content"),
               QJsonArray{ QJsonObject{ { QStringLiteral("type"), QStringLiteral("text") },
                                        { QStringLiteral("text"), message } } } },
             { QStringLiteral("isError"), true } };
}

/// @brief A failed tool result saying @p message.
QJsonObject failure(const QString &message)
{
    return resultOf(
            { { QStringLiteral("error"), QJsonObject{ { QStringLiteral("message"), message } } } });
}

/// @brief Whether @p response is a failed call.
bool failed(const QJsonObject &response)
{
    return resultOf(response).value(QStringLiteral("isError")).toBool();
}

/// @brief The text of a call's answer @p response.
QString textOf(const QJsonObject &response)
{
    QStringList parts;
    const QJsonArray content = resultOf(response).value(QStringLiteral("content")).toArray();
    for (const auto &c : content)
        parts << c.toObject().value(QStringLiteral("text")).toString();
    return parts.join(QLatin1Char('\n'));
}

/// @brief The entry named @p name, with objects, in the arrays of ui_template_list's
///        structured content @p json.
QJsonObject findTemplate(const QJsonObject &json, const QString &name)
{
    for (const auto &v : json) {
        if (!v.isArray())
            continue;
        const QJsonArray entries = v.toArray();
        for (const auto &e : entries) {
            const QJsonObject t = e.toObject();
            if (t.value(QStringLiteral("name")).toString() == name
                && t.contains(QStringLiteral("objects")))
                return t;
        }
    }
    return { };
}

/// @brief A spec that finds nothing in the viewer: an optional object the application
///        hasn't.
QString nothing(const QString &name)
{
    return QStringLiteral("sonde-viewer-missing-") + name;
}

/// @brief @p text with every whole @p id (an "@0x..." id, not the start of a longer one)
///        replaced by @p with.
void replaceId(QString &text, const QString &id, const QString &with)
{
    const QRegularExpression whole(QRegularExpression::escape(id)
                                   + QStringLiteral("(?![0-9a-fA-F~])"));
    text.replace(whole, with);
}

/// @brief @p result, ui_open's, naming the application's objects rather than the mirrors
///        @p held: in its text and in its structured content alike.
QJsonObject namingTheApplication(const QJsonObject &result, const QList<Mirror *> &held)
{
    QString json = QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Compact));
    json.replace(kQuickWorksOn, kViewerWorksOn);
    for (const Mirror *m : held) {
        const QString name = m->objectName().isEmpty() ? QString() : u'#' + m->objectName();
        // "@0x... Sonde::Viewer::Mirror#name" first (only this mirror's id starts it), then
        // the id wherever else it is.
        json.replace(ObjectTree::describeBrief(m), m->spec() + u' ' + m->className() + name);
        replaceId(json, ObjectTree::idFor(m), m->spec());
    }
    return QJsonDocument::fromJson(json.toUtf8()).object();
}

} // namespace

ViewerExtension::ViewerExtension() = default;

ViewerExtension::~ViewerExtension()
{
    // Before the server: their sessions' callbacks may name it.
    m_daemon.reset();
    m_self.reset();
}

bool ViewerExtension::start(QString *error)
{
    installQmlWindowTools(m_server);
    installWindowTools(m_server);
    m_serverName = QStringLiteral("sonde-viewer-%1-%2")
                           .arg(QCoreApplication::applicationPid())
                           .arg(QRandomGenerator::global()->generate(), 0, 16);
    if (!m_server.listenLocal(m_serverName)) {
        *error = QStringLiteral("can't listen on its own socket '%1'").arg(m_serverName);
        return false;
    }
    const QString name = m_serverName;
    m_self = std::make_unique<DaemonClient>(
            [name] { return std::make_unique<Bridge::LocalUpstream>(name); });
    m_self->open();

    QEventLoop loop;
    bool done = false;
    m_self->request(QStringLiteral("tools/list"), { }, [&](const QJsonObject &response) {
        const QJsonArray tools = response.value(QStringLiteral("result"))
                                         .toObject()
                                         .value(QStringLiteral("tools"))
                                         .toArray();
        for (const auto &t : tools) {
            QJsonObject tool = t.toObject();
            const QString toolName = tool.value(QStringLiteral("name")).toString();
            if (!addable().contains(toolName))
                continue;
            if (toolName == QLatin1StringView("ui_open")) {
                // Only the viewer reads objects at a rate (design 0071).
                QJsonObject schema = tool.value(QStringLiteral("inputSchema")).toObject();
                QJsonObject properties = schema.value(QStringLiteral("properties")).toObject();
                properties.insert(
                        QStringLiteral("intervalMs"),
                        QJsonObject{ { QStringLiteral("type"), QStringLiteral("integer") },
                                     { QStringLiteral("description"),
                                       QStringLiteral("How often to read the objects, in ms "
                                                      "(default: the template's, else %1).")
                                               .arg(kDefaultIntervalMs) } });
                schema.insert(QStringLiteral("properties"), properties);
                tool.insert(QStringLiteral("inputSchema"), schema);
            }
            m_ownTools.insert(toolName, tool);
        }
        done = true;
        loop.quit();
    });
    QTimer::singleShot(kStartTimeoutMs, &loop, &QEventLoop::quit);
    if (!done)
        loop.exec();
    if (m_ownTools.isEmpty()) {
        *error = QStringLiteral("its own server didn't list its window tools");
        return false;
    }
    // Its session is connected: nothing else may connect, and no socket file is left behind
    // when the relay ends the process with _Exit (on Windows, a pipe goes with the process).
    QLocalServer::removeServer(m_serverName);
    return true;
}

QJsonArray ViewerExtension::toolsToAdd(const QJsonArray &tools)
{
    QSet<QString> names;
    for (const auto &t : tools)
        names.insert(t.toObject().value(QStringLiteral("name")).toString());
    m_added.clear();
    m_answered.clear();
    // A GUI application has windows of its own: the viewer is only a bridge then.
    if (names.contains(QStringLiteral("ui_open")))
        return { };
    QJsonArray out;
    for (const QString &name : addable()) {
        if (!m_ownTools.contains(name))
            continue;
        if (names.contains(name)) {
            // Listed once, as the application's; answered for both (design 0114).
            if (answeredBeside().contains(name))
                m_answered << name;
            continue;
        }
        m_added << name;
        out.append(m_ownTools.value(name));
    }
    return out;
}

bool ViewerExtension::call(const QJsonObject &params,
                           std::function<void(const QJsonObject &result)> answer)
{
    const QString name = params.value(QStringLiteral("name")).toString();
    const QJsonObject args = params.value(QStringLiteral("arguments")).toObject();
    if (m_answered.contains(name)) {
        if (name == QLatin1StringView("window_list")) {
            listBoth(args, std::move(answer));
            return true;
        }
        // A screenshot of one of the viewer's windows; any other goes to the application.
        if (!isOwnWindow(args.value(QStringLiteral("window")).toString()))
            return false;
        callOwn(name, args, [answer = std::move(answer)](const QJsonObject &response) {
            answer(resultOf(response));
        });
        return true;
    }
    if (!m_added.contains(name))
        return false;
    if (name == QLatin1StringView("ui_open")) {
        open(args, std::move(answer));
        return true;
    }
    callOwn(name, args, [answer = std::move(answer)](const QJsonObject &response) {
        answer(resultOf(response));
    });
    return true;
}

void ViewerExtension::connected()
{
    if (!m_daemon) {
        m_daemon = std::make_unique<DaemonClient>([this] { return newUpstream(); });
        m_mirrors = std::make_unique<Mirrors>(m_daemon.get());
        m_mirrors->lost = [this](const QString &message) { say(LogLevel::Warning, message); };
        m_daemon->ready = [this] {
            // Templates written for the application say so in the viewer too.
            m_server.setServerInfo(m_daemon->serverName(), QStringLiteral(SONDE_VIEWER_VERSION));
            m_subscribed.clear();
            // First, so the application answers it before the requests that waited for the
            // connection: a window describes properties as writable by it.
            learnProfile();
            // After a restart, the objects have new ids: find them by the specs that found
            // them first.
            m_mirrors->findAgain();
            if (!ownWindows().isEmpty())
                followEvents();
        };
        m_daemon->refused = [this](const QString &why) {
            say(LogLevel::Error,
                QStringLiteral("The application refused the viewer's own session, so windows "
                               "can't read its objects: %1")
                        .arg(why));
        };
        m_daemon->notified = [this](const QJsonObject &n) {
            if (n.value(QStringLiteral("method")).toString()
                        == QLatin1StringView("notifications/resources/updated")
                && n.value(QStringLiteral("params"))
                           .toObject()
                           .value(QStringLiteral("uri"))
                           .toString()
                           .startsWith(QLatin1StringView("events://"))) {
                readEvents();
            }
        };
    }
    m_daemon->open();
}

void ViewerExtension::learnProfile()
{
    // The lower of the application's profile for this session and --profile's (design 0081).
    m_daemon->callTool(QStringLiteral("app_info"), { }, [this](const QJsonObject &response) {
        const QString told = response.value(QStringLiteral("result"))
                                     .toObject()
                                     .value(QStringLiteral("structuredContent"))
                                     .toObject()
                                     .value(QStringLiteral("profile"))
                                     .toString(QStringLiteral("full")); // before 1.15
        const QStringList order{ QStringLiteral("monitor"), QStringLiteral("observe"),
                                 QStringLiteral("full") };
        // A profile this viewer doesn't know (-1): don't write.
        qsizetype rank = std::max<qsizetype>(order.indexOf(told), 0);
        if (const qsizetype limit = order.indexOf(m_profileLimit); limit >= 0)
            rank = std::min(rank, limit);
        if (!m_mirrors)
            return;
        m_mirrors->setReadOnly(
                rank == order.size() - 1
                        ? QString()
                        : QStringLiteral("object_set isn't available: this endpoint is for %1.")
                                  .arg(rank == 0 ? QStringLiteral("monitoring")
                                                 : QStringLiteral("observing")));
    });
}

void ViewerExtension::disconnected()
{
    if (m_daemon)
        m_daemon->close();
    m_subscribed.clear();
    m_reading = false;
    m_readAgain = false;
    // A restarted application numbers its events from the start again.
    m_lastSequence = -1;
}

void ViewerExtension::say(LogLevel level, const QString &message)
{
    if (!m_own) {
        m_own = new EventSource(QStringLiteral("sonde-viewer"),
                                QStringLiteral("What sonde-viewer says about the windows' "
                                               "objects"),
                                &m_server);
        m_server.addEventSource(m_own);
    }
    m_own->emitEvent(level, message);
}

void ViewerExtension::callOwn(const QString &name, const QJsonObject &args,
                              std::function<void(const QJsonObject &response)> reply)
{
    m_self->callTool(name, args, std::move(reply));
}

void ViewerExtension::open(QJsonObject args, std::function<void(const QJsonObject &)> answer)
{
    if (!m_daemon) {
        answer(failure(QStringLiteral("The application isn't connected yet.")));
        return;
    }
    const int asked = args.take(QStringLiteral("intervalMs")).toInt(-1);
    QList<Slot> given;
    const QJsonObject objects = args.value(QStringLiteral("objects")).toObject();
    for (auto it = objects.begin(); it != objects.end(); ++it) {
        // A spec the caller gives is meant to be found, as in ui_open itself.
        given << Slot{ it.key(), it.value().toString(), false };
    }
    const QString name = args.value(QStringLiteral("template")).toString();
    if (name.isEmpty()) {
        resolve(args, given, 0, asked > 0 ? asked : kDefaultIntervalMs, { }, std::move(answer));
        return;
    }
    // A template's own objects are resolved in the application too, so its header is read.
    callOwn(QStringLiteral("ui_template_list"), { },
            [this, args, given, asked, name,
             answer = std::move(answer)](const QJsonObject &response) mutable {
                const QJsonObject t = findTemplate(
                        resultOf(response).value(QStringLiteral("structuredContent")).toObject(),
                        name);
                QList<Slot> wanted;
                const QJsonArray defaults = t.value(QStringLiteral("objects")).toArray();
                for (const auto &v : defaults) {
                    const QJsonObject o = v.toObject();
                    const QString slotName = o.value(QStringLiteral("name")).toString();
                    const bool overridden =
                            std::any_of(given.cbegin(), given.cend(),
                                        [&slotName](const Slot &s) { return s.name == slotName; });
                    if (!overridden) {
                        wanted << Slot{ slotName, o.value(QStringLiteral("spec")).toString(),
                                        o.value(QStringLiteral("optional")).toBool() };
                    }
                }
                wanted << given;
                int interval = asked;
                if (interval <= 0) {
                    interval = args.value(QStringLiteral("params"))
                                       .toObject()
                                       .value(QStringLiteral("intervalMs"))
                                       .toInt(-1);
                }
                const QJsonArray params = t.value(QStringLiteral("params")).toArray();
                for (const auto &v : params) {
                    const QJsonObject p = v.toObject();
                    if (interval <= 0
                        && p.value(QStringLiteral("name")).toString()
                                == QLatin1StringView("intervalMs")) {
                        interval = p.value(QStringLiteral("default")).toInt(-1);
                    }
                }
                resolve(args, wanted, 0, interval > 0 ? interval : kDefaultIntervalMs, { },
                        std::move(answer));
            });
}

void ViewerExtension::resolve(QJsonObject args, QList<Slot> wanted, qsizetype index, int intervalMs,
                              QList<Mirror *> mirrors,
                              std::function<void(const QJsonObject &)> answer)
{
    if (index == wanted.size()) {
        QJsonObject objects;
        for (const Slot &s : std::as_const(wanted))
            objects.insert(s.name, s.spec);
        args.insert(QStringLiteral("objects"), objects);
        openHere(args, intervalMs, mirrors, std::move(answer));
        return;
    }
    const Slot slot = wanted.at(index);
    m_daemon->callTool(
            QStringLiteral("object_inspect"), { { QStringLiteral("object"), slot.spec } },
            [this, args = std::move(args), wanted = std::move(wanted), index, intervalMs,
             mirrors = std::move(mirrors),
             answer = std::move(answer)](const QJsonObject &response) mutable {
                const QJsonObject structure =
                        resultOf(response).value(QStringLiteral("structuredContent")).toObject();
                Slot s = wanted.at(index);
                if (failed(response) || structure.isEmpty()) {
                    if (!s.optional) {
                        for (Mirror *m : std::as_const(mirrors))
                            m_mirrors->release(m);
                        answer(failure(QStringLiteral("'%1' (%2) in the application: %3")
                                               .arg(s.name, s.spec, textOf(response))));
                        return;
                    }
                    s.spec = nothing(s.name);
                } else {
                    // Held until the window opens, or doesn't: another ui_open's window may
                    // open meanwhile, and drop the mirrors no window uses.
                    Mirror *m = m_mirrors->mirror(
                            structure.value(QStringLiteral("spec")).toString(), s.spec, structure);
                    mirrors << m;
                    s.spec = ObjectTree::idFor(m);
                }
                wanted.replace(index, s);
                resolve(std::move(args), std::move(wanted), index + 1, intervalMs,
                        std::move(mirrors), std::move(answer));
            },
            { { QStringLiteral("sonde/structured"), true } });
}

void ViewerExtension::openHere(const QJsonObject &args, int intervalMs,
                               const QList<Mirror *> &mirrors,
                               std::function<void(const QJsonObject &)> answer)
{
    callOwn(QStringLiteral("ui_open"), args,
            [this, mirrors, intervalMs, answer = std::move(answer)](const QJsonObject &response) {
                // The window this call opened, by the id its reply gives: another ui_open's
                // may have opened meanwhile.
                const QString id = resultOf(response)
                                           .value(QStringLiteral("structuredContent"))
                                           .toObject()
                                           .value(QStringLiteral("window"))
                                           .toString();
                const QList<QObject *> windows = ownWindows();
                for (QObject *window : windows) {
                    if (id.isEmpty() || ObjectTree::idFor(window) != id)
                        continue;
                    for (Mirror *m : mirrors)
                        m_mirrors->use(m, window, intervalMs);
                    QObject::connect(
                            window, &QObject::destroyed, &m_context, [this] { maybeStopEvents(); },
                            Qt::QueuedConnection);
                }
                const QJsonObject result = namingTheApplication(resultOf(response), mirrors);
                for (Mirror *m : mirrors)
                    m_mirrors->release(m);
                if (!windows.isEmpty())
                    followEvents();
                answer(result);
            });
}

bool ViewerExtension::isOwnWindow(const QString &spec)
{
    const QString wanted = spec.trimmed();
    if (wanted.isEmpty())
        return false; // the application's default window, as without the viewer
    const QList<QObject *> windows = ownWindows();
    return std::any_of(windows.cbegin(), windows.cend(), [&wanted](const QObject *w) {
        return ObjectTree::idFor(w) == wanted
                || (qobject_cast<const QWindow *>(w)
                    && qobject_cast<const QWindow *>(w)->title() == wanted);
    });
}

void ViewerExtension::listBoth(const QJsonObject &args,
                               std::function<void(const QJsonObject &)> answer)
{
    callOwn(QStringLiteral("window_list"), args,
            [this, args, answer = std::move(answer)](const QJsonObject &own) {
                QJsonArray mine;
                const QJsonArray listed = resultOf(own)
                                                  .value(QStringLiteral("structuredContent"))
                                                  .toObject()
                                                  .value(QStringLiteral("windows"))
                                                  .toArray();
                for (const auto &w : listed) {
                    QJsonObject window = w.toObject();
                    window.insert(QStringLiteral("viewer"), true);
                    mine.append(window);
                }
                const auto finish = [mine, answer](const QJsonObject &application) {
                    const QJsonObject result = resultOf(application);
                    QJsonObject content;
                    QJsonArray windows;
                    if (result.value(QStringLiteral("isError")).toBool()) {
                        const QJsonArray parts = result.value(QStringLiteral("content")).toArray();
                        content.insert(QStringLiteral("note"),
                                       QStringLiteral("The application's windows aren't listed: %1")
                                               .arg(parts.isEmpty()
                                                            ? QString()
                                                            : parts.at(0)
                                                                      .toObject()
                                                                      .value(QStringLiteral("text"))
                                                                      .toString()));
                    } else {
                        windows = result.value(QStringLiteral("structuredContent"))
                                          .toObject()
                                          .value(QStringLiteral("windows"))
                                          .toArray();
                    }
                    for (const auto &w : mine)
                        windows.append(w);
                    content.insert(QStringLiteral("windows"), windows);
                    const QString text = QString::fromUtf8(
                            QJsonDocument(content).toJson(QJsonDocument::Compact));
                    answer(QJsonObject{
                            { QStringLiteral("content"),
                              QJsonArray{ QJsonObject{
                                      { QStringLiteral("type"), QStringLiteral("text") },
                                      { QStringLiteral("text"), text } } } },
                            { QStringLiteral("structuredContent"), content } });
                };
                if (!m_daemon) {
                    finish(QJsonObject{ });
                    return;
                }
                m_daemon->callTool(QStringLiteral("window_list"), args, finish);
            });
}

QList<QObject *> ViewerExtension::ownWindows()
{
    QList<QObject *> out;
    const QWindowList windows = QGuiApplication::allWindows();
    for (QWindow *w : windows) {
        if (w->property("sondeCreatedWindow").toBool())
            out << w;
    }
    return out;
}

void ViewerExtension::followEvents()
{
    if (!m_daemon || !m_daemon->isReady() || !m_subscribed.isEmpty())
        return;
    m_daemon->request(QStringLiteral("resources/list"), { }, [this](const QJsonObject &response) {
        const QJsonArray resources = response.value(QStringLiteral("result"))
                                             .toObject()
                                             .value(QStringLiteral("resources"))
                                             .toArray();
        for (const auto &r : resources) {
            const QString uri = r.toObject().value(QStringLiteral("uri")).toString();
            if (!uri.startsWith(QLatin1StringView("events://")) || m_subscribed.contains(uri))
                continue;
            m_subscribed << uri;
            m_daemon->request(QStringLiteral("resources/subscribe"),
                              { { QStringLiteral("uri"), uri } }, [](const QJsonObject &) { });
        }
        readEvents();
    });
}

void ViewerExtension::maybeStopEvents()
{
    if (!ownWindows().isEmpty() || !m_daemon || !m_daemon->isReady())
        return;
    for (const QString &uri : std::exchange(m_subscribed, { })) {
        m_daemon->request(QStringLiteral("resources/unsubscribe"),
                          { { QStringLiteral("uri"), uri } }, [](const QJsonObject &) { });
    }
}

void ViewerExtension::readEvents()
{
    if (!m_daemon || !m_daemon->isReady())
        return;
    if (m_reading) {
        m_readAgain = true;
        return;
    }
    m_reading = true;
    QJsonObject args{ { QStringLiteral("limit"), kEventsPerRead } };
    if (m_lastSequence >= 0)
        args.insert(QStringLiteral("sinceSequence"), m_lastSequence);
    m_daemon->callTool(QStringLiteral("event_read"), args, [this](const QJsonObject &response) {
        m_reading = false;
        const QJsonObject s =
                resultOf(response).value(QStringLiteral("structuredContent")).toObject();
        const QJsonArray events = s.value(QStringLiteral("events")).toArray();
        for (const auto &v : events) {
            const QJsonObject e = v.toObject();
            const QString source = e.value(QStringLiteral("source")).toString();
            auto copy = m_sources.find(source);
            if (copy == m_sources.end() || !*copy) {
                copy = m_sources.insert(source, new EventSource(source, { }, &m_server));
                m_server.addEventSource(*copy);
            }
            (*copy)->emitEvent(logLevelFromName(e.value(QStringLiteral("level")).toString())
                                       .value_or(LogLevel::Info),
                               e.value(QStringLiteral("message")).toString(),
                               e.value(QStringLiteral("category")).toString(),
                               e.value(QStringLiteral("data")).toObject());
        }
        if (s.contains(QStringLiteral("lastSequence")))
            m_lastSequence = s.value(QStringLiteral("lastSequence")).toInteger();
        if (std::exchange(m_readAgain, false) || s.value(QStringLiteral("more")).toBool())
            readEvents();
    });
}

} // namespace Sonde::Viewer
