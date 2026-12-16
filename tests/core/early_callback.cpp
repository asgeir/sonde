/// @file early_callback.cpp
/// @brief Whether Sonde registers its event-notify callback as its library loads (design
///        0120). With `early`, run with SONDE_LOCAL set, the callback must have been
///        registered before main(), and a worker thread delivering events while the server
///        is made afterwards doesn't race with it: ThreadSanitizer reported that race when
///        it was registered as the tools were installed. With `late`, run without the
///        variables, it is registered only then. Run by ctest.

#include "signalcapture_p.h"

#include <sonde/introspectiontools.h>
#include <sonde/server.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDebug>
#include <QtCore/QThread>
#include <QtCore/QTimer>

#include <cstring>

/// @brief Checks the registration in the mode argv[1] names. @return 0 if it was as expected.
int main(int argc, char **argv)
{
    const bool early = argc > 1 && std::strcmp(argv[1], "early") == 0;
    if (Sonde::SlotRecording::registeredAtLoad() != early) {
        qCritical(early ? "not registered at load, as it should have been"
                        : "registered at load, as it shouldn't have been");
        return 1;
    }
    const QCoreApplication app(argc, argv);
    QThread worker;
    QTimer *busy = nullptr;
    if (early) {
        // A thread delivering events as fast as it can while the server is made.
        worker.start();
        busy = new QTimer; // NOLINT(cppcoreguidelines-owning-memory): deleted on its thread
        busy->setInterval(0);
        busy->moveToThread(&worker);
        QMetaObject::invokeMethod(busy, [busy] { busy->start(); }, Qt::BlockingQueuedConnection);
    }
    {
        Sonde::Server server;
        Sonde::installIntrospectionTools(server);
    }
    if (early) {
        QMetaObject::invokeMethod(busy, [busy] { delete busy; }, Qt::BlockingQueuedConnection);
        worker.quit();
        worker.wait();
    }
    return 0;
}
