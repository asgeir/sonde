#pragma once

/// @file project.h
/// @brief A project's files under `.sonde/`, and its configuration (design 0028).

#include <QtCore/QJsonObject>
#include <QtCore/QString>

#include <functional>
#include <optional>

namespace Sonde::Cli {

/// @brief The directory a project keeps its files in, at its root.
inline constexpr QLatin1StringView kProjectDir{ ".sonde" };

/// @brief Where a project keeps its files: `.sonde/` at its root.
struct Project
{
    QString root; ///< The project's root directory, absolute, with '/' separators.
    /// @brief The application, of those the configuration names under "apps" (design 0159);
    ///        empty for a configuration without "apps".
    QString app = { };

    /// @brief `.sonde/config.json`.
    QString config() const { return root + QStringLiteral("/.sonde/config.json"); }
    /// @brief `.sonde/local.json`.
    QString local() const { return root + QStringLiteral("/.sonde/local.json"); }
    /// @brief `.sonde/state`, or `.sonde/state/APP` for an application of "apps".
    QString state() const
    {
        return root + QStringLiteral("/.sonde/state")
                + (app.isEmpty() ? QString() : QLatin1Char('/') + app);
    }
    /// @brief `.sonde/state/endpoint.json`.
    QString endpointFile() const { return state() + QStringLiteral("/endpoint.json"); }
    /// @brief `.sonde/state/images`, where tools' images are saved (design 0067).
    QString images() const { return state() + QStringLiteral("/images"); }

    /// @brief Creates the state directory, and `.sonde/.gitignore` beside it. Fails if the
    ///        state directory is a link.
    void makeState() const;
};

/// @brief How a lookup without --app picks an application (design 0170).
enum class Pick {
    Chooser, ///< As setAppChooser() set, if it did: the running one, for some commands.
    Default, ///< The default always: where the endpoint isn't an application's own.
};

/// @brief The project of the configuration file @p explicitConfig (`--config`), or else the
///        first one here or above, with its application @p app (`--app`), or else as
///        @p pick says: the chooser's, or the default, the first under "apps" (designs 0159
///        and 0170). Fails if there is none, or if @p app isn't one of the configuration's.
Project findProject(const QString &explicitConfig, const QString &app = { },
                    Pick pick = Pick::Chooser);

/// @brief Like findProject(), but std::nullopt where that fails for want of a project here
///        or above. A @p explicitConfig that isn't a project's, or an @p app that isn't
///        one of its applications, still fails.
std::optional<Project> projectHere(const QString &explicitConfig, const QString &app = { },
                                   Pick pick = Pick::Chooser);

/// @brief The applications @p project's configuration names under "apps", in the order the
///        file gives them, the default first; empty if it has no "apps" (design 0159).
QStringList appNames(const Project &project);

/// @brief Sets how a command without --app picks one of several applications: @p chooser
///        gets the project, without its application, and returns the name. Unset, the
///        default, the first; `sonde` sets it for the commands that use a running copy
///        (design 0170). The chooser is called at most once, and its answer kept.
void setAppChooser(std::function<QString(const Project &project)> chooser);

/// @brief The keys of the object @p member of the JSON object in @p json, in the order the
///        text gives them (QJsonObject sorts them). Empty if there is no such object.
QStringList orderedKeys(const QByteArray &json, QLatin1StringView member);

/// @brief The JSON object in the file @p path; fails if it can't be read or isn't one.
QJsonObject readJsonObject(const QString &path);

/// @brief @p config with @p local over it: the local keys replace the shared ones, except
///        "env", whose variables are added to the shared ones.
QJsonObject mergeConfig(QJsonObject config, const QJsonObject &local);

/// @brief What is wrong with @p config, read from @p path, or an empty string.
QString configError(const QJsonObject &config, const QString &path);

/// @brief The project's configuration: config.json with local.json over it, and for an
///        application of "apps", its settings over each file's shared ones (design 0159).
///        Fails if either can't be read, or the result isn't a valid configuration.
QJsonObject loadConfig(const Project &project);

} // namespace Sonde::Cli
