#pragma once

/// @file run.h
/// @brief Running the application: `sonde start` (and `restart`), `stop`, `status` and
///        `log` (design 0028).

#include "project.h"

#include <QtCore/QJsonObject>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <optional>

namespace Sonde::Cli {

/// @brief The last @p lines lines of the file at @p path, as the Python `sonde`'s tail()
///        gave them: Python's `readlines()[-lines:]`, so 0 gives every line. Empty if the
///        file can't be read.
QString tail(const QString &path, int lines);

/// @brief The command that starts the application: "run", with a bundle replaced by its
///        binary and, on Windows, .exe added where "run" leaves it out.
QStringList runCommand(const QJsonObject &config, const QString &root);

/// @brief `sonde start`: builds (if @p build), stops any copy started earlier, starts the
///        application, with @p extra after "run"'s arguments (design 0175), and waits until
///        Sonde listens. Exits with 1 if it doesn't, 2 if the build fails.
void start(const QJsonObject &config, const Project &project, bool build,
           const QStringList &extra = { });

/// @brief `sonde stop`: stops the copy `sonde` started, saying so unless @p quiet.
/// @return The pid of the copy it stopped, if one was running.
std::optional<qint64> stop(const Project &project, bool quiet = false);

/// @brief `sonde status`: whether the copy `sonde` started is running, its pid and endpoints;
///        with @p name, the application's, its lines starting with its name (design 0159).
void status(const QJsonObject &config, const Project &project, const QString &name = { });

/// @brief `sonde log`: the last @p lines lines of the application's output.
void showLog(const Project &project, int lines);

/// @brief Which of @p project's applications a command without --app uses, when it needs a
///        running copy (design 0170): the default if it is running, or something answers on
///        its endpoints (a copy an IDE runs), else the only one running. With none running, the default, or with @p newestLog the one whose log
///        was written last. Says on standard error when it isn't the default; fails when
///        several run and the default doesn't.
QString runningApp(const Project &project, bool newestLog);

} // namespace Sonde::Cli
