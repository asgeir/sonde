#pragma once

/// @file script.h
/// @brief `sonde run`: repro scripts in JavaScript, run in QuickJS (design 0035).

#include "client.h"

#include <QtCore/QStringList>

namespace Sonde::Cli {

/// @brief The exit status of a script whose check failed (design 0035).
inline constexpr int kCheckFailedStatus = 4;

/// @brief `sonde run [--bisect] SCRIPT [ARG...]`: runs the script against the application,
///        and exits with 0 if it finished, 1 if it threw, 2 if a build failed, 3 for a
///        usage error, 4 if a check failed; with `--bisect`, 0, 1 for a failed check, or 125.
[[noreturn]] void runScriptCommand(const Options &before, const QStringList &arguments);

/// @brief The JavaScript that sets up a script's globals: the tool functions, `check`,
///        `log` and the rest, over the native functions in `__sonde`. Exposed for the tests.
const char *scriptPrelude();

} // namespace Sonde::Cli
