#pragma once

/// @file surfacerecording_p.h
/// @brief Recording the input a surface's user gives, for sonde record and "show me", and
///        app_handover for an application without Qt GUI (design 0183).

#include <sonde/threadport.h>

#include <memory>
#include <string>

namespace Sonde {
class Server;
} // namespace Sonde

namespace Sonde::Detail {

class PortState;

/// @brief Whether a surface's input is being recorded: reportInput()'s quick check. Any
///        thread.
bool surfaceRecordingOn();
/// @brief Notes @p event, which Sonde gives surface @p surface now, so that it is left out
///        when the application reports it back. Port's thread.
void noteDelivered(const std::string &surface, const InputEvent &event);
/// @brief Forgets @p event, which surface @p surface didn't take after all: it won't come
///        back. Port's thread.
void forgetDelivered(const std::string &surface, const InputEvent &event);
/// @brief Records @p event, which @p surface's user gave, unless it is one Sonde gave, with
///        the place it was on. Port's thread, in a call of @p surface's functions.
void noteUserInput(const Surface &surface, const InputEvent &event);

/// @brief Adds sonde/recordStart, recordSteps and recordStop for surfaces to @p server,
///        where Qt GUI hasn't added its own. Server's thread.
void addSurfaceRecording(Server &server);
/// @brief Adds app_handover to @p server once a port has a handover function, where Qt
///        GUI hasn't added its own. Main thread.
void installSurfaceHandover(Server &server);
/// @brief Notes that @p port has a handover function (ThreadPort::setHandover()). Port's
///        thread.
void portHasHandover(const std::shared_ptr<PortState> &port);
/// @brief The user handed control back on @p port, with @p reply (ThreadPort::handBack()).
///        Port's thread.
void portHandedBack(const std::shared_ptr<PortState> &port, const std::string &reply);
/// @brief The user takes control on @p port (ThreadPort::takeControl()). Port's thread.
/// @return Whether their turn started.
bool portTakesControl(const std::shared_ptr<PortState> &port);
/// @brief @p port is ending: if its application showed the user's turn, control goes back
///        to the agent. Port's thread.
void portEnding(const std::shared_ptr<PortState> &port);
/// @brief @p port set an empty handover function: if it showed the turns, it no longer
///        does, app_handover refuses, and a user's turn ends. Port's thread.
void portStoppedTurns(const std::shared_ptr<PortState> &port);

} // namespace Sonde::Detail
