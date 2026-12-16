#pragma once

/// @file bridge.h
/// @brief The bridge between stdio and a Sonde local socket server: `sonde-bridge` runs it,
///        and so does `sonde bridge`, in its own process (design 0030). QtCore and QtNetwork
///        only, so `sonde-bridge` stays small enough for a container.

#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <functional>
#include <memory>

#include <optional>
#include <utility>

namespace Sonde::Bridge {

/// @brief With --reconnect, how long a request sent while the application is away is held by
///        default, in seconds.
constexpr int kDefaultHoldSeconds = 15;
/// @brief The longest --hold allowed, in seconds.
constexpr int kMaxHoldSeconds = 3600;
/// @brief How long a waiting bridge lets the application answer the client's initialize
///        before it answers itself, by default, in seconds (design 0038).
constexpr int kDefaultAnswerAfterSeconds = 2;

/// @brief How long to keep retrying a failed connection, and whether to survive a
///        disconnection.
struct RetryPolicy
{
    bool retry = false; ///< Whether to retry at all.
    int seconds = 0; ///< Give up after this long; 0 means never.
    bool reconnect = false; ///< Whether to reconnect after the server closes the connection.
    int holdSeconds = kDefaultHoldSeconds; ///< How long to hold requests while the server is
    ///< away, or before it first comes (design 0121).
    bool holdGiven = false; ///< Whether --hold was given: before the server first comes, a
    ///< request is held until --wait-timeout gives up otherwise (0121, decision 2).
    int answerAfterSeconds = kDefaultAnswerAfterSeconds; ///< When retrying: how long before
    ///< the bridge answers initialize itself, while the server isn't there (design 0038).
    QString profile; ///< "monitor" or "observe" to list only that profile's tools, and
    ///< refuse the rest without asking the application (design 0081); empty for all of them.
};

/// @brief Whether @p name is a profile --profile takes: "monitor", "observe" or "full".
bool isProfileName(const QString &name);

/// @brief One of sonde-bridge's command-line options, as its parser and sonde's man page for
///        it describe it (design 0036).
struct OptionDoc
{
    QString name; ///< The long name, without "--": "wait-timeout".
    QString valueName; ///< What its value is called, or empty for a flag: "seconds".
    QString description; ///< What it does.
};

/// @brief sonde-bridge's options, in the order its help lists them.
QList<OptionDoc> commandLineOptions();
/// @brief One line on what sonde-bridge does.
QString commandLineDescription();
/// @brief Its argument's name and description: the local server.
std::pair<QString, QString> commandLineArgument();

/// @brief The seconds in a --hold or --answer-after value: a number from 0 to
///        kMaxHoldSeconds, or nothing.
std::optional<int> holdSeconds(const QString &text);

/// @brief The MCP protocol versions the bridge may answer initialize with itself, newest
///        first: those every Sonde 1.x server speaks.
QStringList protocolVersions();

/// @brief A command that reaches the server through its stdin and stdout, such as
///        `docker exec -i <container> sonde-bridge ...` (design 0051).
struct FoundCommand
{
    QStringList command; ///< The program and its arguments; empty if there is none (yet).
    QString name; ///< What it reaches, for messages, found or not: "a container matching
    ///< 'label=app'", "myapp-mcp in container 3f2a...".
    QString why; ///< With no command: why not.
    bool fatal = false; ///< With no command: it won't come by waiting.
};

/// @brief Gives the command to run, each time the bridge tries to connect.
using FindCommand = std::function<FoundCommand()>;

class Upstream;

/// @brief Makes a new connection to what the relay talks to, not yet opened.
using UpstreamFactory = std::function<std::unique_ptr<Upstream>()>;

/// @brief What a program that relays as the bridge does adds to it: tools of its own,
///        answered in its own process (design 0071). sonde-viewer is one.
class Extension
{
public:
    Extension() = default;
    Extension(const Extension &) = delete; ///< Not copyable.
    Extension &operator=(const Extension &) = delete; ///< Not copyable.
    Extension(Extension &&) = delete; ///< Not movable.
    Extension &operator=(Extension &&) = delete; ///< Not movable.
    virtual ~Extension() = default;

    /// @brief The tools to list after the application's @p tools, in the answer to the
    ///        client's tools/list.
    virtual QJsonArray toolsToAdd(const QJsonArray &tools) = 0;
    /// @brief Which of the application's @p tools to list to the client: all, unless the
    ///        extension narrows them (design 0081).
    virtual QJsonArray toolsToKeep(const QJsonArray &tools) { return tools; }
    /// @brief Whether the client's tools/list requests ask the application for each tool's
    ///        profile, as `_meta["sonde/profiles"]` (design 0081).
    virtual bool wantsToolProfiles() const { return false; }
    /// @brief Takes the client's tools/call with @p params if it is for a tool this added,
    ///        and gives its result to @p answer once, now or later.
    /// @return Whether it took the call; if not, the call goes to the application.
    virtual bool call(const QJsonObject &params,
                      std::function<void(const QJsonObject &result)> answer) = 0;
    /// @brief The relay connected to the application, or connected again.
    virtual void connected() { }
    /// @brief The relay's connection to the application closed.
    virtual void disconnected() { }

    /// @brief Sets how the extension opens a session of its own with the application: run()
    ///        sets it before the relay connects.
    void setUpstreamFactory(UpstreamFactory factory) { m_factory = std::move(factory); }

protected:
    /// @brief A new connection to the application, for a session of the extension's own.
    std::unique_ptr<Upstream> newUpstream() const;

private:
    UpstreamFactory m_factory; ///< See setUpstreamFactory().
};

/// @brief Connects to the local server @p name and copies lines between it and stdin and
///        stdout, as @p policy says, until it is done.
///
/// Needs a QCoreApplication, and runs its event loop. A thread stays blocked reading stdin,
/// so the caller ends the process with std::_Exit() afterwards.
/// @return The exit status: 0 when done, 1 if the connection failed.
/// @param extension What the relay adds, or null; it must outlive the call.
int run(const QString &name, const RetryPolicy &policy, Extension *extension = nullptr);

/// @brief Like run(name, policy), but the server is reached through a child process, the
///        command @p find gives (design 0051). It counts as connected once the server
///        answers through it, and when the child ends, it is found and started again, as
///        @p policy says.
int run(FindCommand find, const RetryPolicy &policy, Extension *extension = nullptr);

} // namespace Sonde::Bridge
