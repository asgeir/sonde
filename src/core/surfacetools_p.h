#pragma once

/// @file surfacetools_p.h
/// @brief The input and window tools for surfaces that applications without Qt GUI draw
///        (design 0158).

namespace Sonde {
class Server;
} // namespace Sonde

namespace Sonde::Detail {

/// @brief Adds the input and window tools to @p server at the first surface, where Qt GUI
///        hasn't added its own. Main thread.
void installSurfaceTools(Server &server);

} // namespace Sonde::Detail
