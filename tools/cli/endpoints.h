#pragma once

/// @file endpoints.h
/// @brief This checkout's endpoints, with `{instance}` resolved (designs 0018 and 0019),
///        and asking a running copy which port it took.

#include "project.h"

#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <optional>
#include <utility>

namespace Sonde::Cli {

/// @brief @p path absolute, with links resolved, as Python's os.path.realpath() gives it:
///        canonical if it exists, otherwise its longest existing parent made canonical,
///        followed by the rest.
QString realPath(const QString &path);

/// @brief The program @p name refers to, from @p root or PATH, or an empty string. On
///        Windows a path may leave out .exe; the result has it.
QString resolveProgram(const QString &name, const QString &root);

/// @brief The executable inside the macOS application bundle @p path (a directory ending in
///        .app), or @p path.
QString bundleBinary(const QString &path);

/// @brief The application's canonical path, as the application sees it, or nothing if it
///        can't be found: "executable", or else the program of "run".
std::optional<QString> applicationPath(const QJsonObject &config, const QString &root);

/// @brief Whether something accepts connections on port @p port of 127.0.0.1.
bool httpReady(quint16 port);

/// @brief What a Sonde server said when asked for app_info.
struct AppInfoReply
{
    /// @brief Whether it answered the call at all: with app_info, or with an error, as a
    ///        Sonde::Core or Sonde::Embedded application built before design 0156 does.
    bool answered = false;
    std::optional<QJsonObject> info; ///< app_info's structured result, if it had one.
};

/// @brief What the Sonde server on port @p port says when asked for app_info.
AppInfoReply askAppInfoOverHttp(quint16 port);

/// @brief What the Sonde server on local socket @p name says when asked for app_info.
AppInfoReply askAppInfoOverSocket(const QString &name);

/// @brief app_info's structured result from the Sonde server on port @p port, or nothing.
std::optional<QJsonObject> appInfoOverHttp(quint16 port);

/// @brief app_info's structured result from the Sonde server on local socket @p name, or
///        nothing.
std::optional<QJsonObject> appInfoOverSocket(const QString &name);

/// @brief This checkout's endpoints, with `{instance}` resolved.
class Endpoints
{
public:
    /// @brief The endpoints of @p config, whose paths are relative to @p root. Fails if
    ///        "http" isn't valid, or `{instance}` is used and the executable isn't found.
    Endpoints(const QJsonObject &config, const QString &root);

    /// @brief The MCP URL on the port, or an empty string if there is no port.
    QString url() const;

    /// @brief The ports the application may have taken: its first choice, then the rest of
    ///        the range.
    QList<quint16> candidatePorts() const;

    /// @brief Asks the running copy which port it took (design 0019).
    ///
    /// Through the local socket if there is one. Without it, looks on the ports it may have
    /// taken for a copy of this executable (with process id @p pid, if given): another
    /// checkout's copy may be on one of them.
    /// @return Whether it answered.
    bool learnPort(std::optional<qint64> pid = std::nullopt);

    /// @brief A warning that "local" fits in this checkout and would be too long for a
    ///        socket's path in another, where `{instance}` is longer (design 0191); or an
    ///        empty string. Empty too when it is too long here: the application says so.
    QString lengthWarning() const;

    /// @brief The endpoints, as `sonde` names them in its output.
    QStringList describe() const;

    /// @brief Writes them to @p path (endpoint.json), as the Python `sonde` did.
    void write(const QString &path) const;

    /// @brief The instance key, or an empty string if the executable wasn't found.
    QString instance() const { return m_instance; }
    /// @brief The executable's canonical path, or nothing if it wasn't found.
    std::optional<QString> executable() const { return m_executable; }
    /// @brief The local socket's name, or an empty string for none.
    QString local() const { return m_local; }
    /// @brief The HTTP port (with `{instance}`, the first choice until learnPort()), or 0.
    quint16 port() const { return m_port; }
    /// @brief The profile the application's listeners have (design 0081): SONDE_PROFILE in
    ///        the configuration's "env" or sonde's environment, else "full".
    QString profile() const { return m_profile; }
    /// @brief The range `{instance}` chooses from, or nothing without `{instance}`.
    std::optional<std::pair<quint16, quint16>> portRange() const { return m_range; }
    /// @brief Whether learnPort() found the application answering without app_info, so
    ///        that it can't learn which port of the range it took (design 0156).
    bool withoutAppInfo() const { return m_withoutAppInfo; }

private:
    QString m_instance; ///< See instance().
    std::optional<QString> m_executable; ///< See executable().
    QString m_local; ///< See local().
    QString m_localTemplate; ///< "local" as configured, `{instance}` and all.
    quint16 m_port = 0; ///< See port().
    QString m_profile; ///< See profile().
    std::optional<std::pair<quint16, quint16>> m_range; ///< See portRange().
    bool m_confirmed = false; ///< Whether a running copy said m_port is its port.
    bool m_withoutAppInfo = false; ///< See withoutAppInfo().
};

/// @brief `sonde endpoint`: prints this checkout's endpoints, and writes endpoint.json.
void showEndpoint(const QJsonObject &config, const Project &project);

} // namespace Sonde::Cli
