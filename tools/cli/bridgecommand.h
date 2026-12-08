#pragma once

/// @file bridgecommand.h
/// @brief `sonde bridge`: an MCP client's stdio connection to this checkout's application,
///        or to one in a container (`--docker`).

#include "bridge.h"
#include "client.h"

#include <QtCore/QDeadlineTimer>
#include <QtCore/QString>
#include <QtCore/QStringList>

namespace Sonde::Cli {

/// @brief The running container that @p target names (a name, an id, a docker ps filter
///        such as label=KEY=VALUE or ancestor=IMAGE, or "auto": the one where local socket
///        @p socket exists), waiting for one until @p deadline. Fails if docker isn't on
///        PATH, if none is found in time, or if "auto" finds several.
/// @return The container's id, or its name as given.
QString waitForContainer(const QString &target, const QString &socket,
                         const QDeadlineTimer &deadline);

/// @brief `sonde bridge` with the arguments after it in @p rest, on the project of
///        @p options. Doesn't return: the bridge runs until its client or the application
///        is done, and then `sonde` exits.
/// @param extension What the relay adds, as `sonde view` does (design 0071); null for none.
[[noreturn]] void bridgeCommand(const Options &options, const QStringList &rest,
                                Bridge::Extension *extension = nullptr);

} // namespace Sonde::Cli
