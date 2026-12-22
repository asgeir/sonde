/// @file fuzz_jsonrpc.cpp
/// @brief Fuzzes JSON-RPC dispatch (ServerPrivate::handleMessage) with arbitrary
///        message lines, as a client would send them over the local socket.

#include "server_p.h"

#include <sonde/eventsource.h>
#include <sonde/introspectiontools.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <memory>

namespace {

/// @brief The application, server and event source shared by all inputs.
struct Fixture
{
    int argc = 1; ///< For QCoreApplication.
    std::array<char, 5> arg0{ "fuzz" }; ///< Program name.
    std::array<char *, 2> argv{ arg0.data(), nullptr }; ///< For QCoreApplication.
    QCoreApplication app{ argc, argv.data() }; ///< Needed by sockets, timers and QObject trees.
    Sonde::Server server; ///< Server under test (not listening).
    Sonde::EventSource *events = nullptr; ///< A source the event tools can read.

    /// @brief Installs the core tools and an event source with a few events.
    Fixture()
    {
        Sonde::installIntrospectionTools(server);
        events = new Sonde::EventSource(QStringLiteral("fuzz"));
        server.addEventSource(events);
        for (int i = 0; i < 5; ++i)
            events->emitEvent(Sonde::LogLevel::Info, QStringLiteral("event %1").arg(i),
                              QStringLiteral("cat"));
        Sonde::ToolDefinition echo;
        echo.name = QStringLiteral("echo");
        server.addTool(echo,
                       [](const QJsonObject &args) { return Sonde::ToolResult::structured(args); });
    }
};

/// @brief The fixture, created on first use.
Fixture &fixture()
{
    static Fixture f;
    return f;
}

/// @brief Aborts (so libFuzzer reports the input) if @p condition is false.
void require(bool condition)
{
    if (!condition)
        std::abort();
}

/// @brief Dispatches one message, checking that a request is answered at most once.
void dispatch(Sonde::ServerPrivate *d, const Sonde::SessionPtr &session, const QJsonObject &message)
{
    if (!Sonde::JsonRpc::expectsResponse(message)) {
        d->handleMessage(session, message, nullptr);
        return;
    }
    auto replies = std::make_shared<int>(0);
    d->handleMessage(session, message, [replies](const QJsonObject &response) {
        require(++*replies == 1);
        // Empty: the call was cancelled, and the transport sends nothing (design 0074).
        require(response.isEmpty() || response.contains(QStringLiteral("result"))
                || response.contains(QStringLiteral("error")));
    });
    // Everything except tools/call answers before returning.
    if (message.value(QStringLiteral("method")).toString() != QLatin1StringView("tools/call"))
        require(*replies == 1);
}

} // namespace

/// @brief libFuzzer entry point: each line of @p data is one JSON-RPC message or batch.
extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    Fixture &f = fixture();
    Sonde::ServerPrivate *d = Sonde::ServerPrivate::get(&f.server);
    const Sonde::SessionPtr session =
            d->createSession(QStringLiteral("fuzz"), &f.server, Sonde::ToolProfile::Full);
    require(session != nullptr);
    // Admitted from the start, as if initialize had been answered, so that inputs without
    // an initialize line (most of the corpus) still reach dispatch (design 0033).
    session->admission = Sonde::Session::Admission::Admitted;

    const QByteArray input(reinterpret_cast<const char *>(data), static_cast<qsizetype>(size));
    for (const QByteArray &line : input.split('\n')) {
        const QJsonDocument doc = QJsonDocument::fromJson(line);
        if (doc.isObject())
            dispatch(d, session, doc.object());
        for (const auto &element : doc.array())
            dispatch(d, session, element.toObject());
    }

    // Let timers and deferred deletions run, then end the session, which cancels
    // anything still in flight (such as event_wait).
    QCoreApplication::processEvents();
    d->endSession(session->id);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    return 0;
}
