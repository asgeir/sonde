/// @file record.cpp
/// @brief `sonde record`: a person's input, recorded as a repro script (design 0035, phase 2).
///
/// The application records (`sonde/recordStart`, `sonde/recordStop`, in Sonde::Gui) and
/// returns the steps as JSON; this file writes them as the script `sonde run` runs.

#include "record.h"

#include "arguments.h"
#include "commands.h"
#include "common.h"
#include "project.h"
#include "run.h"

#include <sonde/reproscript.h>

#include <QtCore/QDate>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QRegularExpression>
#include <QtCore/QTextStream>
#include <QtCore/QThread>

#include <atomic>
#include <cstdio>
#include <memory>
#include <thread>

namespace Sonde::Cli {

namespace {

/// @brief How often `sonde record` fetches the recording so far, in ms.
constexpr int kPollMs = 1000;
/// @brief In how many slices it waits between fetches, to notice Enter quickly.
constexpr int kPollSteps = 10;

} // namespace

QString recordedScript(const QJsonObject &recording, const QString &date, bool restarted)
{
    ReproScriptOptions options;
    options.date = date;
    options.startsApplication = restarted;
    return reproScript(recording, options);
}

void recordCommand(const Options &options, const QStringList &args)
{
    const ArgumentSpec &spec = command(QStringLiteral("record"))->spec;
    const Arguments parsed = parseArguments(spec, args);
    if (parsed.positionals.isEmpty())
        usageError(spec, QStringLiteral("the script to write is required"));
    const QString fileName = parsed.positionals.first();
    const bool restart = !parsed.flags.contains(QStringLiteral("--no-restart"));
    if (restart) {
        const Project project = findProject(options.config, options.app);
        start(loadConfig(project), project, true);
    }
    Client client = clientFrom(options);
    client.request(QStringLiteral("sonde/recordStart"), { });
    print(QStringLiteral("Recording. Use the application, and press Enter here when you're done. "
                         "Closing the application ends the recording too."));
    // At once, even into a pipe: a script driving `sonde record` waits for this line.
    static_cast<void>(std::fflush(stdout));

    // The recording is the application's: fetch it every second, so it outlives the
    // application, closed or crashed, while a thread waits for Enter.
    const auto entered = std::make_shared<std::atomic<bool>>(false);
    std::thread([entered] {
        QTextStream(stdin).readLine();
        *entered = true;
    }).detach();
    QJsonObject recording;
    bool closed = false;
    while (!closed && !*entered) {
        for (int i = 0; i < kPollSteps && !*entered; ++i)
            QThread::msleep(kPollMs / kPollSteps);
        if (*entered)
            break;
        try {
            recording = client.request(QStringLiteral("sonde/recordSteps"), { });
        } catch (const Exit &) {
            closed = true; // the application has gone: keep what it last gave
        }
    }
    if (!closed) {
        try {
            recording = client.request(QStringLiteral("sonde/recordStop"), { });
        } catch (const Exit &) {
            closed = true;
        }
    }
    if (closed) {
        print(QStringLiteral("The application closed: writing what was recorded until a moment "
                             "before."));
    }

    QFile file(fileName);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        fail(QStringLiteral("cannot write %1: %2").arg(fileName, file.errorString()), 1);
    file.write(recordedScript(recording, QDate::currentDate().toString(Qt::ISODate), restart)
                       .toUtf8());
    file.close();

    const qsizetype steps = recording.value(QStringLiteral("steps")).toArray().size();
    print(QStringLiteral("wrote %1: %2 step%3; add a check where it says TODO")
                  .arg(fileName)
                  .arg(steps)
                  .arg(steps == 1 ? QString() : QStringLiteral("s")));
    const qsizetype secrets = recording.value(QStringLiteral("secrets")).toArray().size();
    if (secrets) {
        print(QStringLiteral("Passwords weren't written: run it with %1 argument%2, as its first "
                             "line says.")
                      .arg(secrets)
                      .arg(secrets == 1 ? QString() : QStringLiteral("s")));
    }
    print(QStringLiteral("It holds everything else you typed: read it before you share it."));
}

} // namespace Sonde::Cli
