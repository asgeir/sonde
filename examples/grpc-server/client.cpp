// A client for grpc-server, in plain C++ with gRPC and no Sonde: it calls Set COUNT times,
// one call after another, and prints each answer.
//
//   grpc-client --port PORT [--count N] [--name speed]

#include <grpcpp/channel.h>
#include <grpcpp/client_context.h>
#include <grpcpp/create_channel.h>
#include <grpcpp/generic/generic_stub.h>
#include <grpcpp/security/credentials.h>
#include <grpcpp/support/byte_buffer.h>

#include <charconv>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace {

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

} // namespace

int main(int argc, char **argv) // NOLINT(misc-const-correctness): main's own signature
{
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic): main's arguments
    const std::vector<std::string_view> args(argv + 1, argv + argc);
    int port = 0;
    int count = 1;
    std::string name = "speed";
    for (std::size_t i = 0; i + 1 < args.size(); i += 2) {
        if (args.at(i) == "--port")
            port = number(args.at(i + 1), 0);
        else if (args.at(i) == "--count")
            count = number(args.at(i + 1), 1);
        else if (args.at(i) == "--name")
            name = std::string(args.at(i + 1));
    }
    if (port <= 0) {
        static_cast<void>(
                std::fprintf(stderr, "usage: grpc-client --port PORT [--count N] [--name NAME]\n"));
        return 2;
    }

    const auto channel = grpc::CreateChannel("127.0.0.1:" + std::to_string(port),
                                             grpc::InsecureChannelCredentials());
    grpc::GenericStub stub(channel);
    grpc::CompletionQueue queue;
    int status = 0;
    for (int i = 1; i <= count && status == 0; ++i) {
        const std::string command = name + " " + std::to_string(i) + " c" + std::to_string(i);
        grpc::Slice slice(command);
        const grpc::ByteBuffer request(&slice, 1);
        grpc::ClientContext context;
        const auto call =
                stub.PrepareUnaryCall(&context, "/sonde.example.Settings/Set", request, &queue);
        call->StartCall();
        grpc::ByteBuffer reply;
        grpc::Status result;
        call->Finish(&reply, &result, &context);
        void *tag = nullptr;
        bool ok = false;
        if (!queue.Next(&tag, &ok) || !ok || !result.ok()) {
            static_cast<void>(std::fprintf(stderr, "call %d failed: %s\n", i,
                                           result.error_message().c_str()));
            status = 1;
            continue;
        }
        static_cast<void>(std::printf("%s\n", text(reply).c_str()));
    }
    // A queue must be shut down and drained before it goes, after a failed call too.
    queue.Shutdown();
    void *tag = nullptr;
    bool ok = false;
    while (queue.Next(&tag, &ok)) { }
    return status;
}
