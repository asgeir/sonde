// Sonde in code that isn't Qt (design 0068): Qt and Sonde's server on a thread of their
// own. That thread must be the first in the process to touch Qt, so that Qt takes it as
// its main thread; ThreadPort and Sonde::mark() don't touch Qt before it starts.

#include <sonde/embedded.h>

#include <sonde/introspectiontools.h>
#include <sonde/logeventsource.h>
#include <sonde/server.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QPointer>
#include <QtCore/QThread>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace Sonde {
namespace {

/// @brief How many EmbeddedServers run: one at most.
std::atomic<int> g_running{ 0 }; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
/// @brief Whether a Sonde thread has taken Qt: Qt keeps the first thread it ran on as its
///        main one, so no later thread can, once that one has ended.
std::atomic<bool> g_qtTaken{ false }; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

/// @brief At exit, says so if a server still runs: Qt's statics would go while it does.
void warnIfRunning()
{
    if (g_running.load() > 0) {
        static_cast<void>(std::fputs("Sonde: an EmbeddedServer was still running at exit; stop "
                                     "it before main() returns.\n",
                                     stderr));
    }
}

} // namespace

/// @brief The thread an EmbeddedServer runs Qt and Sonde on, and what it shares with it.
class EmbeddedServerPrivate
{
public:
    std::string name; ///< The server's name.
    std::string version; ///< Its version.
    std::optional<std::string> localName; ///< setLocalName().
    std::optional<std::pair<std::uint16_t, std::string>> http; ///< setHttp().
    std::string token; ///< setToken().
    std::string instructions; ///< setInstructions().
    std::string error; ///< lastError().
    std::thread thread; ///< Sonde's thread, while it runs.
    std::mutex mutex; ///< Guards app.
    QCoreApplication *app = nullptr; ///< On Sonde's thread, while its loop runs.

    /// @brief Sonde's thread: makes Qt and the server, reports through @p ready, runs.
    void run(std::promise<std::string> &ready);
};

void EmbeddedServerPrivate::run(std::promise<std::string> &ready)
{
    // Qt takes the first thread it meets as its main one: it must be this one. Meeting it
    // here (currentThread()) makes it so, unless another thread met Qt first.
    QThread::currentThread();
    if (!QThread::isMainThread()) {
        ready.set_value("Qt was used on another thread before EmbeddedServer::start(), so it "
                        "can't run on Sonde's thread: start Sonde first");
        return;
    }
    g_qtTaken = true;
    int argc = 1;
    std::string arg0 = name;
    char *argv[] = { arg0.data(), nullptr }; // NOLINT(*-avoid-c-arrays): Qt's argv
    QCoreApplication application(argc, argv);
    QCoreApplication::setApplicationName(QString::fromStdString(name));
    QCoreApplication::setApplicationVersion(QString::fromStdString(version));

    Server server;
    server.setServerInfo(QString::fromStdString(name), QString::fromStdString(version));
    // Qt's main thread here is this one, never busy: stall detection would watch nothing.
    server.setStackSampling(StackSampling::Off);
    installIntrospectionTools(server);
    // Sonde::log()'s lines, and Qt's own, as "log" events (design 0102).
    server.addEventSource(new LogEventSource(&server));
    if (!instructions.empty())
        server.appendInstructions(QString::fromStdString(instructions));

    bool listening = false;
    if (localName || http) {
        listening = true;
        if (localName)
            listening = server.listenLocal(QString::fromStdString(*localName));
        if (http) {
            const QHostAddress address = http->second.empty()
                    ? QHostAddress(QHostAddress::LocalHost)
                    : QHostAddress(QString::fromStdString(http->second));
            // The token first: the transport answers as soon as it listens.
            if (!token.empty())
                server.setHttpAuthToken(QString::fromStdString(token));
            listening = server.listenHttp(address, http->first) && listening;
        }
    } else {
        listening = server.listenFromEnvironment();
    }
    if (!listening) {
        ready.set_value("Sonde couldn't listen where it was asked to (in use, or not allowed)");
        return;
    }
    {
        const std::scoped_lock lock(mutex);
        app = &application;
    }
    ready.set_value({ });
    QCoreApplication::exec();
    {
        const std::scoped_lock lock(mutex);
        app = nullptr;
    }
    server.close();
}

EmbeddedServer::EmbeddedServer(std::string name, std::string version)
    : d(std::make_unique<EmbeddedServerPrivate>())
{
    d->name = std::move(name);
    d->version = std::move(version);
}

EmbeddedServer::~EmbeddedServer()
{
    stop();
}

void EmbeddedServer::setLocalName(std::string name)
{
    d->localName = std::move(name);
}

void EmbeddedServer::setHttp(std::uint16_t port, std::string address)
{
    d->http = std::make_pair(port, std::move(address));
}

void EmbeddedServer::setToken(std::string token)
{
    d->token = std::move(token);
}

void EmbeddedServer::setInstructions(std::string instructions)
{
    d->instructions = std::move(instructions);
}

bool EmbeddedServer::start()
{
    if (d->thread.joinable())
        return true;
    d->error.clear();
    const auto set = [](const char *variable) {
        const char *value = std::getenv(variable); // NOLINT(concurrency-mt-unsafe): read once
        return value != nullptr && *value != '\0';
    };
    if (!d->localName && !d->http && !set("SONDE_HTTP") && !set("SONDE_LOCAL"))
        return true; // nothing to listen on: as if Sonde weren't there
    if (g_running.load() > 0) {
        d->error = "another EmbeddedServer runs in this process: there can be one";
        return false;
    }
    if (g_qtTaken.load()) {
        d->error = "Sonde's thread ran once in this process, and Qt can't move to another "
                   "thread once it has ended: an EmbeddedServer starts once per process";
        return false;
    }
    if (QCoreApplication::instance() != nullptr) {
        d->error = "this process is a Qt application: link Sonde::Core and make a "
                   "Sonde::Server instead";
        return false;
    }
    std::promise<std::string> ready;
    std::future<std::string> result = ready.get_future();
    d->thread = std::thread([this, &ready] { d->run(ready); });
    d->error = result.get();
    if (!d->error.empty()) {
        d->thread.join();
        return false;
    }
    static std::once_flag registered;
    std::call_once(registered, [] { static_cast<void>(std::atexit(warnIfRunning)); });
    ++g_running;
    return true;
}

void EmbeddedServer::stop()
{
    if (!d->thread.joinable())
        return;
    {
        const std::scoped_lock lock(d->mutex);
        if (d->app != nullptr)
            QMetaObject::invokeMethod(d->app, &QCoreApplication::quit, Qt::QueuedConnection);
    }
    d->thread.join();
    --g_running;
}

bool EmbeddedServer::isRunning() const
{
    return d->thread.joinable();
}

std::string EmbeddedServer::lastError() const
{
    return d->error;
}

} // namespace Sonde
