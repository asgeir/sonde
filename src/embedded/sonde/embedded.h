#pragma once

/// @file embedded.h
/// @brief Sonde in code that isn't Qt (design 0068): an EmbeddedServer starts Sonde's
///        server on a hidden thread of its own, with Qt inside. No Qt types, so an
///        application builds without Qt's headers. Show the application's state with
///        ThreadPort and Snapshot (<sonde/threadport.h>), time it with Sonde::mark()
///        (<sonde/marks.h>), and log with Sonde::log() (<sonde/log.h>).

#include <sonde/sonde_embedded_export.h>

#include <cstdint>
#include <memory>
#include <string>

namespace Sonde {

class EmbeddedServerPrivate;

/// @brief Sonde's server on a hidden thread, for a process with no Qt of its own.
///
/// @code
/// int main()
/// {
///     Sonde::EmbeddedServer sonde("order-server", "1.4.0");
///     sonde.start(); // listens as SONDE_HTTP and SONDE_LOCAL say
///     runServer();
/// } // stops Sonde's thread and joins it
/// @endcode
///
/// One per process, in a process that has no QCoreApplication: a Qt application links
/// Sonde::Core instead. Stop it before main() returns, so that Qt's static destructors don't
/// run while its thread does. Its methods are for the thread that made it.
class SONDE_EMBEDDED_EXPORT EmbeddedServer
{
public:
    /// @brief A server that calls itself @p name, version @p version, to clients.
    EmbeddedServer(std::string name, std::string version);
    /// @brief Stops it.
    ~EmbeddedServer();
    EmbeddedServer(const EmbeddedServer &) = delete;
    EmbeddedServer &operator=(const EmbeddedServer &) = delete;

    /// @brief Listens on local socket @p name, instead of as the environment says.
    void setLocalName(std::string name);
    /// @brief Listens for HTTP on @p port of @p address (127.0.0.1 if empty), instead of as
    ///        the environment says.
    void setHttp(std::uint16_t port, std::string address = { });
    /// @brief Asks HTTP clients for bearer @p token.
    void setToken(std::string token);
    /// @brief Tells clients how the application is organised, after Sonde's own instructions
    ///        (Server::appendInstructions()): which objects to look at, what its tables
    ///        and methods are for. Call it before start() (design 0102).
    void setInstructions(std::string instructions);

    /// @brief Starts Sonde's thread and listens, as set, or as SONDE_HTTP, SONDE_LOCAL and
    ///        SONDE_TOKEN say. Without either, does nothing and returns true: the process
    ///        runs as if Sonde weren't there, as a Qt application with Sonde does.
    /// @return Whether it listens, or had nothing to listen on; false with lastError().
    bool start();
    /// @brief Stops listening, ends Qt's loop and joins Sonde's thread. Qt stays with the
    ///        thread it first ran on, so a process starts Sonde once: start() fails after
    ///        stop().
    void stop();
    /// @brief Whether Sonde's thread runs.
    bool isRunning() const;
    /// @brief Why start() failed.
    std::string lastError() const;

private:
    std::unique_ptr<EmbeddedServerPrivate> d; ///< Implementation.
};

} // namespace Sonde
