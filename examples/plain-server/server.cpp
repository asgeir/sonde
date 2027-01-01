// A server in plain C++, with no Qt (design 0068). It keeps a few named settings. A client
// sends "set NAME VALUE ID" lines over TCP; the server applies each, and sends every client
// "update NAME VALUE ID". Its loop waits in poll() on its sockets.
//
// Sonde::Embedded gives it Sonde: the loop's state shows through a ThreadPort, pumped
// between commands and woken through a socket of the loop's own, and it marks each command
// when it arrives and when it is applied, for `sonde marks`. Its clients are a table, for
// model_read, with a method to drop one, for object_invoke; it logs each connection with
// Sonde::log() (design 0102).

#include <sonde/embedded.h>
#include <sonde/log.h>
#include <sonde/marks.h>
#include <sonde/threadport.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#if defined(_WIN32)
#  ifndef NOMINMAX
#    define NOMINMAX // windows.h's min and max macros would break std::min and std::max
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
using Socket = SOCKET;
using PollFd = WSAPOLLFD;
constexpr Socket kNoSocket = INVALID_SOCKET;
namespace {
/// @brief Closes @p s.
void closeSocket(Socket s)
{
    closesocket(s);
}
/// @brief Waits for something to happen on @p fds; below 0 on failure.
int pollSockets(std::vector<PollFd> &fds)
{
    return WSAPoll(fds.data(), static_cast<ULONG>(fds.size()), -1);
}
} // namespace
#else
#  include <arpa/inet.h>
#  include <netinet/in.h>
#  include <poll.h>
#  include <sys/socket.h>
#  include <unistd.h>
using Socket = int;
using PollFd = pollfd;
constexpr Socket kNoSocket = -1;
namespace {
/// @brief Closes @p s.
void closeSocket(Socket s)
{
    close(s);
}
/// @brief Waits for something to happen on @p fds; below 0 on failure.
int pollSockets(std::vector<PollFd> &fds)
{
    return poll(fds.data(), static_cast<nfds_t>(fds.size()), -1);
}
} // namespace
#endif

namespace {

/// @brief 127.0.0.1, port @p port.
sockaddr_in loopback(unsigned short port)
{
    sockaddr_in address{ };
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(port);
    return address;
}

/// @brief A socket bound to 127.0.0.1, on @p port (0: any free one), or kNoSocket.
Socket bound(int type, unsigned short port)
{
    const Socket s = socket(AF_INET, type, 0);
    if (s == kNoSocket)
        return kNoSocket;
    sockaddr_in address = loopback(port);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the sockets API
    if (bind(s, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0) {
        closeSocket(s);
        return kNoSocket;
    }
    return s;
}

/// @brief The port @p s is bound to.
unsigned short portOf(Socket s)
{
    sockaddr_in address{ };
    socklen_t size = sizeof(address);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the sockets API
    getsockname(s, reinterpret_cast<sockaddr *>(&address), &size);
    return ntohs(address.sin_port);
}

/// @brief Sends one byte to 127.0.0.1:@p port, to wake the loop. From any thread.
void wakeLoop(unsigned short port)
{
    const Socket s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == kNoSocket)
        return;
    sockaddr_in to = loopback(port);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the sockets API
    sendto(s, "w", 1, 0, reinterpret_cast<sockaddr *>(&to), sizeof(to));
    closeSocket(s);
}

/// @brief @p text as a number, or @p fallback.
int number(std::string_view text, int fallback)
{
    int value = fallback;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    return error == std::errc() && end == text.data() + text.size() ? value : fallback;
}

/// @brief "ADDRESS:PORT" of @p s's peer.
std::string peerOf(Socket s)
{
    sockaddr_in address{ };
    socklen_t size = sizeof(address);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the sockets API
    if (getpeername(s, reinterpret_cast<sockaddr *>(&address), &size) != 0)
        return "?";
    std::array<char, INET_ADDRSTRLEN> text{ };
    inet_ntop(AF_INET, &address.sin_addr, text.data(), text.size());
    return std::string(text.data()) + ":" + std::to_string(ntohs(address.sin_port));
}

/// @brief One connected client, and what it has sent that isn't a whole line yet.
struct Client
{
    Socket socket = kNoSocket; ///< Its connection.
    std::string peer; ///< Its address and port.
    std::int64_t commands = 0; ///< Commands it sent that were applied.
    std::string buffer; ///< A partial line.
};

/// @brief The server: its settings, its clients, and the loop that serves them.
class Server
{
public:
    /// @brief Serves the clients of @p listener; a datagram on @p wake wakes the loop for Sonde. Each command takes @p applyUs microseconds.
    Server(Socket listener, Socket wake, int applyUs)
        : m_listener(listener), m_wake(wake), m_applyUs(applyUs), m_loop("server-loop")
    {
        m_loop.setWake([port = portOf(wake)] { wakeLoop(port); });
        m_loop.addObject({ "Settings", "settings", [this] { return settings(); },
                           [this](const std::string &name, const Sonde::Value &value) {
                               return setSetting(name, value);
                           } });
        m_loop.addObject({ "Stats", "stats", [this] { return stats(); },
                           [this](const std::string &name, const Sonde::Value &value) {
                               return setStat(name, value);
                           } });
        // The clients, a row each, for model_read; drop(peer) closes one, for object_invoke.
        // peers is a list, which the tools show as JSON (design 0192).
        Sonde::PortObject clients{ "ClientTable", "clients", [this] {
                                      std::vector<Sonde::Value> peers;
                                      peers.reserve(m_clients.size());
                                      for (const Client &c : m_clients)
                                          peers.emplace_back(c.peer);
                                      return Sonde::Values{ { "count", m_clients.size() },
                                                            { "peers", std::move(peers) } };
                                  } };
        clients.description = "The connected clients, a row each: read with model_read.";
        clients.rows = [this](int first, int count) { return clientRows(first, count); };
        // drop() says whether it closed one, and why not: values, not a throw (design 0160).
        Sonde::PortMethod dropMethod{ "drop", { "peer" } };
        dropMethod.description = "Closes the client from peer, its Peer column; says why not if "
                                 "it couldn't.";
        dropMethod.kinds = { { "peer", Sonde::PortKind::text() } }; // checked by Sonde (0192)
        dropMethod.callForValues = [this](const Sonde::Values &arguments) {
            return drop(arguments.at("peer"));
        };
        // busiest(count) answers with rows, and changes nothing (design 0192).
        Sonde::PortMethod busiest{ "busiest", { "count" } };
        busiest.description = "The count clients that sent the most commands, busiest first.";
        busiest.kinds = { { "count", Sonde::PortKind::whole() } };
        busiest.readOnly = true;
        busiest.callForRows = [this](const Sonde::Values &arguments) {
            return busiestRows(std::get<std::int64_t>(arguments.at("count").variant()));
        };
        clients.methods = { std::move(dropMethod), std::move(busiest) };
        m_loop.addObject(std::move(clients));
    }

    /// @brief Whether poll() reported @p event on @p fd.
    static bool happened(const PollFd &fd, short event)
    {
        return (static_cast<unsigned>(fd.revents) & static_cast<unsigned>(event)) != 0;
    }

    /// @brief Serves until poll() fails.
    void run()
    {
        for (;;) {
            std::vector<PollFd> fds{ { m_listener, POLLIN, 0 }, { m_wake, POLLIN, 0 } };
            for (const Client &c : m_clients)
                fds.push_back({ c.socket, POLLIN, 0 });
            if (pollSockets(fds) < 0)
                return;
            if (happened(fds.at(1), POLLIN)) {
                std::array<char, 16> bytes{ };
                recv(m_wake, bytes.data(), static_cast<int>(bytes.size()), 0);
            }
            m_loop.pump(); // here the loop's state is consistent: Sonde reads and writes it
            std::vector<std::string> updates;
            for (std::size_t i = 0; i + 2 < fds.size(); ++i) {
                if (m_clients.at(i).socket == kNoSocket) // dropped by Sonde, in pump()
                    continue;
                if (happened(fds.at(i + 2), POLLIN) || happened(fds.at(i + 2), POLLHUP)
                    || happened(fds.at(i + 2), POLLERR))
                    read(m_clients.at(i), updates);
            }
            m_clients.erase(std::remove_if(m_clients.begin(), m_clients.end(),
                                           [](const Client &c) { return c.socket == kNoSocket; }),
                            m_clients.end());
            if (happened(fds.at(0), POLLIN))
                accept(); // after the reads: fds has no entry for the new client yet
            for (const std::string &update : updates)
                broadcast(update);
        }
    }

private:
    /// @brief The settings, for Sonde.
    Sonde::Values settings() const
    {
        Sonde::Values values;
        for (const auto &[name, value] : m_settings)
            values[name] = value;
        return values;
    }

    /// @brief Sets the setting @p name, from Sonde.
    bool setSetting(const std::string &name, const Sonde::Value &value)
    {
        const auto *text = std::get_if<std::string>(&value.variant());
        const auto it = m_settings.find(name);
        if (text == nullptr || it == m_settings.end())
            return false;
        it->second = *text;
        return true;
    }

    /// @brief The statistics, for Sonde.
    Sonde::Values stats() const
    {
        return { { "clients", m_clients.size() },
                 { "applied", m_applied },
                 { "applyUs", m_applyUs } };
    }

    /// @brief Sets @p name in the statistics, from Sonde: only applyUs can be set.
    bool setStat(const std::string &name, const Sonde::Value &value)
    {
        const auto *us = std::get_if<std::int64_t>(&value.variant());
        if (name != "applyUs" || us == nullptr || *us < 0 || *us > 1000000)
            return false;
        m_applyUs = static_cast<int>(*us);
        return true;
    }

    /// @brief Rows @p first to @p first + @p count - 1 of the clients, for Sonde.
    std::optional<Sonde::PortRows> clientRows(int first, int count) const
    {
        Sonde::PortRows rows{ static_cast<int>(m_clients.size()), { "Peer", "Commands" }, { } };
        for (int i = first; i < rows.total && i < first + count; ++i) {
            const Client &c = m_clients.at(static_cast<std::size_t>(i));
            rows.rows.push_back({ { c.peer, std::to_string(c.commands) } });
        }
        return rows;
    }

    /// @brief The @p count clients that sent the most commands, busiest first, from Sonde.
    Sonde::PortRows busiestRows(std::int64_t count) const
    {
        std::vector<std::size_t> sorted(m_clients.size());
        for (std::size_t i = 0; i < sorted.size(); ++i)
            sorted.at(i) = i;
        std::stable_sort(sorted.begin(), sorted.end(), [this](std::size_t a, std::size_t b) {
            return m_clients.at(a).commands > m_clients.at(b).commands;
        });
        if (count >= 0 && static_cast<std::size_t>(count) < sorted.size())
            sorted.resize(static_cast<std::size_t>(count));
        Sonde::PortRows rows{ static_cast<int>(sorted.size()), { "Peer", "Commands" }, { } };
        for (const std::size_t i : sorted) {
            const Client &c = m_clients.at(i);
            rows.rows.push_back({ { c.peer, std::to_string(c.commands) } });
        }
        return rows;
    }

    /// @brief Closes the client at @p peer, from Sonde; returns whether it did, and why not.
    ///        (It could throw instead, but this example builds without exceptions too.)
    Sonde::Values drop(const Sonde::Value &peer)
    {
        const auto *text = std::get_if<std::string>(&peer.variant());
        if (text == nullptr)
            return { { "dropped", false }, { "why", "peer is an address and port, as a string" } };
        for (Client &c : m_clients) {
            if (c.peer == *text && c.socket != kNoSocket) {
                close(c, "dropped through Sonde");
                return { { "dropped", true } };
            }
        }
        return { { "dropped", false }, { "why", "no client is connected from " + *text } };
    }

    /// @brief Closes @p c, and logs why: @p why.
    static void close(Client &c, const char *why)
    {
        closeSocket(c.socket);
        c.socket = kNoSocket;
        Sonde::log(Sonde::LogLevel::Info, "server.clients", c.peer + " " + why);
    }

    /// @brief Accepts a client.
    void accept()
    {
        const Socket accepted = ::accept(m_listener, nullptr, nullptr);
        if (accepted == kNoSocket)
            return;
        m_clients.push_back({ accepted, peerOf(accepted), 0, { } });
        Sonde::log(Sonde::LogLevel::Info, "server.clients", m_clients.back().peer + " connected");
    }

    /// @brief Reads what @p c sent, applies each whole line, and adds its update to
    ///        @p updates. Closes @p c at its end.
    void read(Client &c, std::vector<std::string> &updates)
    {
        std::array<char, 4096> data{ };
        const auto got = recv(c.socket, data.data(), static_cast<int>(data.size()), 0);
        if (got <= 0) {
            close(c, "disconnected");
            return;
        }
        c.buffer.append(data.data(), static_cast<std::size_t>(got));
        for (auto end = c.buffer.find('\n'); end != std::string::npos; end = c.buffer.find('\n')) {
            std::istringstream line(c.buffer.substr(0, end));
            c.buffer.erase(0, end + 1);
            std::string verb;
            std::string name;
            std::string value;
            std::string id;
            line >> verb >> name >> value >> id;
            if (verb == "set" && m_settings.count(name) != 0) {
                updates.push_back(apply(name, value, id));
                ++c.commands;
            } else {
                std::string message = c.peer;
                message.append(" sent an unknown command: ").append(verb).append(" ").append(name);
                Sonde::log(Sonde::LogLevel::Warning, "server.commands", message);
            }
        }
    }

    /// @brief Applies one command; returns its update line.
    std::string apply(const std::string &name, const std::string &value, const std::string &id)
    {
        Sonde::mark("server.received", id);
        if (m_applyUs > 0) { // the work a real server would do
            const auto until =
                    std::chrono::steady_clock::now() + std::chrono::microseconds(m_applyUs);
            while (std::chrono::steady_clock::now() < until) { }
        }
        m_settings[name] = value;
        ++m_applied;
        Sonde::mark("server.applied", id);
        std::string update = "update ";
        update.append(name).append(" ").append(value).append(" ").append(id).append("\n");
        return update;
    }

    /// @brief Sends @p update to every client.
    void broadcast(const std::string &update) const
    {
        for (const Client &c : m_clients) {
            send(c.socket, update.data(),
#if defined(_WIN32)
                 static_cast<int>(update.size()),
#else
                 update.size(),
#endif
                 0);
        }
    }

    Socket m_listener; ///< Where clients connect.
    Socket m_wake; ///< Where Sonde's wake arrives.
    int m_applyUs; ///< Extra time each command takes.
    std::int64_t m_applied = 0; ///< Commands applied.
    std::map<std::string, std::string> m_settings{
        { "mode", "idle" }, { "speed", "0" }
    }; ///< The settings commands set.
    std::vector<Client> m_clients; ///< Connected clients.
    Sonde::ThreadPort m_loop; ///< The loop's way in for Sonde.
};

} // namespace

int main(int argc, char **argv) // NOLINT(misc-const-correctness): main's own signature
{
#if defined(_WIN32)
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#else
    // A client that goes while an update is sent to it would end this process with SIGPIPE:
    // send() returns an error instead, and the client is closed when its read says so.
    static_cast<void>(std::signal(SIGPIPE, SIG_IGN));
#endif
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic): main's arguments
    const std::vector<std::string_view> args(argv + 1, argv + argc);
    unsigned short port = 0;
    int applyUs = 0; // extra time each command takes: a way to make the server slow
    for (std::size_t i = 0; i + 1 < args.size(); i += 2) {
        if (args.at(i) == "--port") {
            port = static_cast<unsigned short>(number(args.at(i + 1), 0));
        } else if (args.at(i) == "--apply-us") {
            applyUs = number(args.at(i + 1), 0);
        }
    }

    // Sonde first: it must be the first in the process to start Qt (design 0068).
    Sonde::EmbeddedServer sonde("plain-server", "1.0");
    sonde.setInstructions("This is a settings server. Its loop's thread is server-loop: settings "
                          "has the settings, stats counts commands, and clients is a table of "
                          "the connected clients (model_read), with drop(peer) to close one.");
    if (!sonde.start()) {
        static_cast<void>(
                std::fprintf(stderr, "Sonde didn't start: %s\n", sonde.lastError().c_str()));
        return 1;
    }

    const Socket listener = bound(SOCK_STREAM, port);
    // Sonde's wake for the loop: a datagram to this socket.
    const Socket wake = bound(SOCK_DGRAM, 0);
    if (listener == kNoSocket || wake == kNoSocket || listen(listener, 8) != 0) {
        static_cast<void>(std::fprintf(stderr, "can't listen on port %u\n", port));
        return 1;
    }
    static_cast<void>(std::printf("listening on %u\n", portOf(listener)));
    static_cast<void>(std::fflush(stdout));

    Server(listener, wake, applyUs).run();
    sonde.stop();
    return 0;
}
