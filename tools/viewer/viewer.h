#pragma once

/// @file viewer.h
/// @brief sonde-viewer's additions to the relay (design 0071): the window tools a process
///        without windows lacks, answered by a Sonde server inside the viewer, over mirrors
///        of the application's objects and a copy of its events.

#include "bridge.h"

#include <sonde/server.h>

#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QSet>
#include <QtCore/QStringList>

#include <functional>
#include <memory>

namespace Sonde {
class EventSource;
}

namespace Sonde::Viewer {

class DaemonClient;
class Mirror;
class Mirrors;

/// @brief Polling interval of a window of the agent's own, when ui_open doesn't give one.
constexpr int kDefaultIntervalMs = 250;

/// @brief What the viewer adds to the relay.
class ViewerExtension : public Bridge::Extension
{
public:
    ViewerExtension();
    ~ViewerExtension() override;
    ViewerExtension(const ViewerExtension &) = delete; ///< Not copyable.
    ViewerExtension &operator=(const ViewerExtension &) = delete; ///< Not copyable.
    ViewerExtension(ViewerExtension &&) = delete; ///< Not movable.
    ViewerExtension &operator=(ViewerExtension &&) = delete; ///< Not movable.

    /// @brief Starts the viewer's own server and learns its tools. Runs the event loop until
    ///        it has them. @return False, with @p error set, if it couldn't.
    bool start(QString *error);

    QJsonArray toolsToAdd(const QJsonArray &tools) override;
    bool call(const QJsonObject &params,
              std::function<void(const QJsonObject &result)> answer) override;
    void connected() override;
    void disconnected() override;

    /// @brief Narrows the viewer, as `sonde view --profile` does the agent's tools: its
    ///        windows can't write the application's objects below "full" (design 0081).
    void setProfileLimit(const QString &profile) { m_profileLimit = profile; }

    /// @brief The viewer's own server, for the tests.
    Server &server() { return m_server; }
    /// @brief The mirrors, for the tests; null before the application first connected.
    Mirrors *mirrors() const { return m_mirrors.get(); }

private:
    /// @brief An object for a window: the name it has there, its spec in the application,
    ///        and whether it may be missing.
    struct Slot
    {
        QString name; ///< Its name in the window.
        QString spec; ///< Its spec in the application.
        bool optional = false; ///< Whether the window opens without it.
    };

    /// @brief ui_open: resolves the window's objects in the application, then opens it here.
    void open(QJsonObject args, std::function<void(const QJsonObject &)> answer);
    /// @brief Opens the window with @p wanted resolved, one by one, from @p index.
    void resolve(QJsonObject args, QList<Slot> wanted, qsizetype index, int intervalMs,
                 QList<Mirror *> mirrors, std::function<void(const QJsonObject &)> answer);
    /// @brief Opens the window, its objects the mirrors already named in @p args.
    void openHere(const QJsonObject &args, int intervalMs, const QList<Mirror *> &mirrors,
                  std::function<void(const QJsonObject &)> answer);
    /// @brief window_list for the application's windows and the viewer's (design 0114).
    void listBoth(const QJsonObject &args, std::function<void(const QJsonObject &)> answer);
    /// @brief Whether @p spec, a window argument, names one of the viewer's windows: by its
    ///        id or its exact title (design 0114).
    bool isOwnWindow(const QString &spec);
    /// @brief A tool of the viewer's own server.
    void callOwn(const QString &name, const QJsonObject &args,
                 std::function<void(const QJsonObject &response)> reply);

    /// @brief Asks the application which profile the viewer's session has, and makes the
    ///        mirrors read-only below "full" (design 0081).
    void learnProfile();
    /// @brief Copies the application's events while a window is open.
    void followEvents();
    /// @brief Reads the events since the last read.
    void readEvents();
    /// @brief Stops copying events once no window is open.
    void maybeStopEvents();
    /// @brief Emits @p message at @p level from the viewer's own event source, where the
    ///        windows' sonde.event and recentEvents() see it.
    void say(LogLevel level, const QString &message);
    /// @brief The windows ui_open made here.
    static QList<QObject *> ownWindows();

    QObject m_context; ///< Context of its connections and timers.
    Server m_server; ///< The viewer's own: its window tools answer the calls it takes.
    QString m_serverName; ///< Its local socket.
    std::unique_ptr<DaemonClient> m_self; ///< A session with m_server.
    std::unique_ptr<DaemonClient> m_daemon; ///< A session with the application.
    std::unique_ptr<Mirrors> m_mirrors; ///< The application's objects, as the windows see them.
    QHash<QString, QJsonObject> m_ownTools; ///< The tools the viewer may add, by name.
    QStringList m_added; ///< The tools it added to the application's list last time.
    /// @brief The window tools the application has that the viewer answers too, for its own
    ///        windows beside the application's (design 0114).
    QStringList m_answered;
    QPointer<EventSource> m_own; ///< The viewer's own event source, made when first needed.
    QHash<QString, QPointer<EventSource>> m_sources; ///< Copies of the application's sources.
    QStringList m_subscribed; ///< events:// resources subscribed to.
    qint64 m_lastSequence = -1; ///< The last event copied; -1 before the first read.
    bool m_reading = false; ///< Whether an event_read is on its way.
    bool m_readAgain = false; ///< Whether events came while it was.
    QString m_profileLimit; ///< See setProfileLimit(); empty for none.
};

} // namespace Sonde::Viewer
