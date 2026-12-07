#pragma once

/// @file project.h
/// @brief A project's files under `.sonde/`, and its configuration (design 0028).

#include <QtCore/QJsonObject>
#include <QtCore/QString>

#include <optional>

namespace Sonde::Cli {

/// @brief The directory a project keeps its files in, at its root.
inline constexpr QLatin1StringView kProjectDir{ ".sonde" };

/// @brief Where a project keeps its files: `.sonde/` at its root.
struct Project
{
    QString root; ///< The project's root directory, absolute, with '/' separators.

    /// @brief `.sonde/config.json`.
    QString config() const { return root + QStringLiteral("/.sonde/config.json"); }
    /// @brief `.sonde/local.json`.
    QString local() const { return root + QStringLiteral("/.sonde/local.json"); }
    /// @brief `.sonde/state`.
    QString state() const { return root + QStringLiteral("/.sonde/state"); }
    /// @brief `.sonde/state/endpoint.json`.
    QString endpointFile() const { return state() + QStringLiteral("/endpoint.json"); }
    /// @brief `.sonde/state/images`, where tools' images are saved (design 0067).
    QString images() const { return state() + QStringLiteral("/images"); }

    /// @brief Creates the state directory, and `.sonde/.gitignore` beside it. Fails if the
    ///        state directory is a link.
    void makeState() const;
};

/// @brief The project of the configuration file @p explicitConfig (`--config`), or else the
///        first one here or above. Fails if there is none.
Project findProject(const QString &explicitConfig);

/// @brief Like findProject(), but std::nullopt where that fails for want of a project here
///        or above. A @p explicitConfig that isn't a project's still fails.
std::optional<Project> projectHere(const QString &explicitConfig);

/// @brief The JSON object in the file @p path; fails if it can't be read or isn't one.
QJsonObject readJsonObject(const QString &path);

/// @brief @p config with @p local over it: the local keys replace the shared ones, except
///        "env", whose variables are added to the shared ones.
QJsonObject mergeConfig(QJsonObject config, const QJsonObject &local);

/// @brief What is wrong with @p config, read from @p path, or an empty string.
QString configError(const QJsonObject &config, const QString &path);

/// @brief The project's configuration: config.json with local.json over it. Fails if either
///        can't be read, or the result isn't a valid configuration.
QJsonObject loadConfig(const Project &project);

} // namespace Sonde::Cli
