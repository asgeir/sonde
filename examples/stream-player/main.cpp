/// @file main.cpp
/// @brief "Stream Player": a media pipeline on worker threads, for design 0057's field test.

// A supervisor on the main thread starts a network service on its own thread, which opens
// network sessions. Each session's audio and video go through a pipeline of stages: decoders
// on threads of their own, an audio queue and a video buffer with event loops, an audio
// device on a plain std::thread, a scaler in a thread pool, and a renderer on the GUI
// thread. Everything is simulated; nothing leaves the process. The README says more.
//
//   SONDE_HTTP=8799 build/examples/stream-player/stream-player

#include "supervisor.h"

#include <sonde/guitools.h>
#include <sonde/objecttree.h>
#include <sonde/qmltools.h>
#include <sonde/quickintegration.h>
#include <sonde/server.h>

#include <QtCore/QCommandLineParser>
#include <QtGui/QGuiApplication>
#include <QtQml/QQmlApplicationEngine>

/// @brief Starts the player, with MCP listeners from the SONDE_* environment variables.
int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("stream-player"));

    QCommandLineParser options;
    options.setApplicationDescription(
            QStringLiteral("A media pipeline on worker threads, simulated (Sonde design 0057)."));
    options.addHelpOption();
    const QCommandLineOption sessions(QStringLiteral("sessions"),
                                      QStringLiteral("Sessions to open at the start (2)."),
                                      QStringLiteral("n"), QStringLiteral("2"));
    const QCommandLineOption audio(QStringLiteral("audio"), QStringLiteral("The audio pipeline."),
                                   QStringLiteral("description"));
    const QCommandLineOption video(QStringLiteral("video"), QStringLiteral("The video pipeline."),
                                   QStringLiteral("description"));
    const QCommandLineOption jitter(QStringLiteral("jitter"),
                                    QStringLiteral("Network jitter, in milliseconds (10)."),
                                    QStringLiteral("ms"));
    const QCommandLineOption loss(QStringLiteral("loss"),
                                  QStringLiteral("Packets lost, in percent (0.5)."),
                                  QStringLiteral("percent"));
    const QCommandLineOption cost(QStringLiteral("decode-cost"),
                                  QStringLiteral("Microseconds to decode a packet (1000)."),
                                  QStringLiteral("us"));
    const QCommandLineOption delay(QStringLiteral("delay"),
                                   QStringLiteral("Playout delay, in milliseconds (150)."),
                                   QStringLiteral("ms"));
    const QCommandLineOption seed(QStringLiteral("seed"),
                                  QStringLiteral("Seeds loss, jitter and sequence numbers (1)."),
                                  QStringLiteral("n"));
    const QCommandLineOption first(
            QStringLiteral("first-sequence"),
            QStringLiteral("The first sequence number, to see the wrap at 65536 sooner."),
            QStringLiteral("n"));
    options.addOptions({ sessions, audio, video, jitter, loss, cost, delay, seed, first });
    options.process(app);

    Sonde::Server mcp;
    Sonde::installQuickIntegration();
    Sonde::installStandardTools(mcp);
    Sonde::installQmlTools(mcp); // qml_eval, qml_binding, ui_open, ui_close
    mcp.listenFromEnvironment();

    auto *supervisor = new Player::Supervisor(&app);
    // The pipeline's objects aren't children of anything on the main thread, and many live on
    // threads of their own: hand them to Sonde, which reads each on its thread (design 0059).
    Sonde::ObjectTree::addRootsProvider(QStringLiteral("stream-player"),
                                        [supervisor] { return supervisor->workerObjects(); });
    if (options.isSet(audio))
        supervisor->setProperty("audioPipeline", options.value(audio));
    if (options.isSet(video))
        supervisor->setProperty("videoPipeline", options.value(video));
    if (options.isSet(jitter))
        supervisor->setProperty("jitterMs", options.value(jitter).toInt());
    if (options.isSet(loss))
        supervisor->setProperty("lossPercent", options.value(loss).toDouble());
    if (options.isSet(cost))
        supervisor->setProperty("decodeCostUs", options.value(cost).toInt());
    if (options.isSet(delay))
        supervisor->setProperty("playoutDelayMs", options.value(delay).toInt());
    if (options.isSet(seed))
        supervisor->setProperty("seed", options.value(seed).toInt());
    if (options.isSet(first))
        supervisor->setFirstSequence(options.value(first).toInt());
    for (int n = options.value(sessions).toInt(); n > 0; --n) {
        if (supervisor->openSession() == 0)
            return 1;
    }

    QQmlApplicationEngine engine;
    QObject::connect(
            &engine, &QQmlApplicationEngine::objectCreationFailed, &app,
            [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
    engine.setInitialProperties(
            { { QStringLiteral("supervisor"), QVariant::fromValue(supervisor) } });
    engine.loadFromModule("StreamPlayer", "Main");
    const int status = QGuiApplication::exec();
    // The provider goes before what it reads.
    Sonde::ObjectTree::addRootsProvider(QStringLiteral("stream-player"),
                                        [] { return QObjectList{ }; });
    delete supervisor; // before the engine, which may still show its sessions
    return status;
}
