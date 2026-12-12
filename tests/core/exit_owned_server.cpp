/// @file exit_owned_server.cpp
/// @brief A program whose server is a child of the application, with a worker thread: it
///        must exit. ~QCoreApplication deletes its children after the application stops
///        delivering events, so a server destroyed then could never stop its worker, and
///        the exit hung (found after the KDE field test, whose patch makes the server so).
///        Run by ctest, whose timeout fails it if it hangs.

#include <sonde/server.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QTimer>
#include <QtCore/QUuid>

/// @brief Listens with a worker thread, quits at once. @return 0 once it has exited.
int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    auto *server = new Sonde::Server(Sonde::ServerThreading::WorkerThread, &app);
    const QString name = QStringLiteral("sonde-exit-")
            + QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
    if (!server->listenLocal(name))
        return 2;
    QTimer::singleShot(0, &app, &QCoreApplication::quit);
    return QCoreApplication::exec();
}
