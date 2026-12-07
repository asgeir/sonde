// A gRPC server in plain C++, with no Qt (design 0068): plain-server's settings, served over
// gRPC instead of a socket of its own. A client calls /sonde.example.Settings/Set with
// "NAME VALUE ID"; the server applies it and answers "update NAME VALUE ID". It uses gRPC's
// generic async API, so the example needs no generated code; a generated async service is
// served the same way.
//
// Its loop waits in the completion queue's Next(), and nothing else: Sonde reaches the
// loop's state through a Sonde::CompletionQueuePort (<sonde/grpc.h>), which wakes it with an
// alarm on the same queue.

#include <sonde/embedded.h>
#include <sonde/grpc.h>
#include <sonde/marks.h>

#include <grpcpp/generic/async_generic_service.h>
#include <grpcpp/security/server_credentials.h>
#include <grpcpp/server.h>
#include <grpcpp/server_builder.h>
#include <grpcpp/support/byte_buffer.h>

#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <pthread.h>

namespace {

constexpr const char *kSetMethod = "/sonde.example.Settings/Set"; ///< The one method served.

/// @brief @p text as a number, or @p fallback.
int number(std::string_view text, int fallback)
{
    int value = fallback;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    return error == std::errc() && end == text.data() + text.size() ? value : fallback;
}

/// @brief @p buffer's bytes as a string.
std::string text(const grpc::ByteBuffer &buffer)
{
    std::vector<grpc::Slice> slices;
    std::string out;
    if (buffer.Dump(&slices).ok()) {
        for (const grpc::Slice &slice : slices)
            out.append(slice.begin(), slice.end());
    }
    return out;
}

/// @brief @p s as a byte buffer.
grpc::ByteBuffer bytes(const std::string &s)
{
    grpc::Slice slice(s);
    return grpc::ByteBuffer(&slice, 1);
}

/// @brief The server's state: its settings and statistics. Only the loop's thread touches
///        it, Sonde included, through the loop's port.
class Settings
{
public:
    /// @brief Applies "NAME VALUE ID"; returns the update, or an empty string for a
    ///        command that isn't one.
    std::string apply(const std::string &command)
    {
        std::istringstream line(command);
        std::string name;
        std::string value;
        std::string id;
        line >> name >> value >> id;
        const auto it = m_settings.find(name);
        if (it == m_settings.end() || value.empty())
            return { };
        Sonde::mark("server.received", id);
        if (m_applyUs > 0) { // the work a real server would do
            const auto until =
                    std::chrono::steady_clock::now() + std::chrono::microseconds(m_applyUs);
            while (std::chrono::steady_clock::now() < until) { }
        }
        it->second = value;
        ++m_applied;
        Sonde::mark("server.applied", id);
        return "update " + name + " " + value + " " + id;
    }

    /// @brief Shows the settings and the statistics through @p port.
    void show(Sonde::CompletionQueuePort &port)
    {
        port.addObject({ "Settings", "settings",
                         [this] {
                             Sonde::Values values;
                             for (const auto &[name, value] : m_settings)
                                 values[name] = value;
                             return values;
                         },
                         [this](const std::string &name, const Sonde::Value &value) {
                             const auto *s = std::get_if<std::string>(&value.variant());
                             const auto it = m_settings.find(name);
                             if (s == nullptr || it == m_settings.end())
                                 return false;
                             it->second = *s;
                             return true;
                         } });
        port.addObject({ "Stats", "stats",
                         [this] {
                             return Sonde::Values{ { "applied", m_applied },
                                                   { "applyUs", m_applyUs } };
                         },
                         [this](const std::string &name, const Sonde::Value &value) {
                             const auto *us = std::get_if<std::int64_t>(&value.variant());
                             if (name != "applyUs" || us == nullptr || *us < 0 || *us > 1000000)
                                 return false;
                             m_applyUs = static_cast<int>(*us);
                             return true;
                         } });
    }

private:
    std::map<std::string, std::string> m_settings{
        { "mode", "idle" }, { "speed", "0" }
    }; ///< The settings commands set.
    std::int64_t m_applied = 0; ///< Commands applied.
    int m_applyUs = 0; ///< Extra time each command takes.
};

/// @brief One call, from the moment the server asks gRPC for it to its finish. Its address
///        is its tag on the queue; it deletes itself once finished.
class Call
{
public:
    /// @brief Asks @p service for the next call, on @p queue.
    Call(grpc::AsyncGenericService &service, grpc::ServerCompletionQueue &queue, Settings &settings)
        : m_service(service), m_queue(queue), m_settings(settings)
    {
        m_service.RequestCall(&m_context, &m_stream, &m_queue, &m_queue, this);
    }

    /// @brief Takes the next step, now that the last has completed (@p ok: it succeeded).
    void proceed(bool ok)
    {
        switch (m_state) {
        case State::Waiting:
            if (!ok) { // the server is shutting down
                delete this; // NOLINT(cppcoreguidelines-owning-memory): see Call
                return;
            }
            // NOLINTNEXTLINE(cppcoreguidelines-owning-memory): owned by its tag; see Call
            new Call(m_service, m_queue, m_settings); // the next call
            m_state = State::Reading;
            m_stream.Read(&m_request, this);
            return;
        case State::Reading: {
            m_state = State::Finishing;
            const std::string update = ok && m_context.method() == kSetMethod
                    ? m_settings.apply(text(m_request))
                    : std::string();
            if (update.empty()) {
                m_stream.Finish(grpc::Status(grpc::StatusCode::INVALID_ARGUMENT,
                                             "expected Set with \"NAME VALUE ID\""),
                                this);
            } else {
                m_reply = bytes(update);
                m_stream.WriteAndFinish(m_reply, grpc::WriteOptions(), grpc::Status::OK, this);
            }
            return;
        }
        case State::Finishing:
            delete this; // NOLINT(cppcoreguidelines-owning-memory): see Call
            return;
        }
    }

private:
    /// @brief Where the call is.
    enum class State { Waiting, Reading, Finishing };

    grpc::AsyncGenericService &m_service; ///< Where calls come from.
    grpc::ServerCompletionQueue &m_queue; ///< Where their steps complete.
    Settings &m_settings; ///< What a call changes.
    grpc::GenericServerContext m_context; ///< The call's context.
    grpc::GenericServerAsyncReaderWriter m_stream{ &m_context }; ///< Its messages.
    grpc::ByteBuffer m_request; ///< What the client sent.
    grpc::ByteBuffer m_reply; ///< What the server answers.
    State m_state = State::Waiting; ///< Where it is.
};

} // namespace

int main(int argc, char **argv) // NOLINT(misc-const-correctness): main's own signature
{
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic): main's arguments
    const std::vector<std::string_view> args(argv + 1, argv + argc);
    int port = 0;
    for (std::size_t i = 0; i + 1 < args.size(); i += 2) {
        if (args.at(i) == "--port")
            port = number(args.at(i + 1), 0);
    }

    // SIGTERM and SIGINT go to one thread, which shuts the server down; every thread made
    // from here on, Sonde's and gRPC's, inherits the mask.
    sigset_t stopSignals;
    sigemptyset(&stopSignals);
    sigaddset(&stopSignals, SIGTERM);
    sigaddset(&stopSignals, SIGINT);
    pthread_sigmask(SIG_BLOCK, &stopSignals, nullptr);

    // Sonde first: it must be the first in the process to start Qt (design 0068).
    Sonde::EmbeddedServer sonde("grpc-server", "1.0");
    if (!sonde.start()) {
        static_cast<void>(
                std::fprintf(stderr, "Sonde didn't start: %s\n", sonde.lastError().c_str()));
        return 1;
    }

    grpc::AsyncGenericService service;
    grpc::ServerBuilder builder;
    int bound = 0;
    builder.AddListeningPort("127.0.0.1:" + std::to_string(port), grpc::InsecureServerCredentials(),
                             &bound);
    builder.RegisterAsyncGenericService(&service);
    const std::unique_ptr<grpc::ServerCompletionQueue> queue = builder.AddCompletionQueue();
    const std::unique_ptr<grpc::Server> server = builder.BuildAndStart();
    if (!server || bound == 0) {
        static_cast<void>(std::fprintf(stderr, "can't listen on port %d\n", port));
        return 1;
    }
    static_cast<void>(std::printf("listening on %d\n", bound));
    static_cast<void>(std::fflush(stdout));

    {
        Settings settings;
        // The port is made on the loop's thread, and lives until the queue is drained.
        Sonde::CompletionQueuePort loopPort("server-loop", *queue);
        settings.show(loopPort);

        // Shutting down, in the order <sonde/grpc.h> asks for: the server, then the port's
        // alarms, then the queue, which the loop below then drains.
        std::thread stopper([&] {
            int received = 0;
            sigwait(&stopSignals, &received);
            server->Shutdown();
            loopPort.stop();
            queue->Shutdown();
        });

        // NOLINTNEXTLINE(cppcoreguidelines-owning-memory): owned by its tag; see Call
        new Call(service, *queue, settings);
        void *tag = nullptr;
        bool ok = false;
        while (queue->Next(&tag, &ok)) {
            if (loopPort.handles(tag)) // Sonde's wake: the port has pumped, here
                continue;
            static_cast<Call *>(tag)->proceed(ok);
        }
        stopper.join();
    }
    sonde.stop();
    return 0;
}
