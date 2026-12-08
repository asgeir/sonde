// The session trace, SONDE_TRACE (design 0056): every request and reply, in order, with the
// images saved beside it.

#include "guifixture.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QTemporaryDir>
#include <QtGui/QImage>

using namespace SondeTest;

namespace {

/// @brief The trace's lines, as JSON objects.
QList<QJsonObject> traceLines(const QString &path)
{
    QList<QJsonObject> out;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return out;
    for (const QByteArray &line : f.readAll().split('\n')) {
        if (!line.isEmpty())
            out << QJsonDocument::fromJson(line).object();
    }
    return out;
}

} // namespace

TEST_F(GuiTest, ATraceHasEveryRequestAndReplyWithItsImages)
{
    const QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("session.jsonl"));
    qputenv("SONDE_TRACE", path.toLocal8Bit());
    Sonde::Server traced;
    qunsetenv("SONDE_TRACE");
    Sonde::installStandardTools(traced);
    const QString socket = uniqueName(QStringLiteral("trace"));
    ASSERT_TRUE(traced.listenLocal(socket));
    {
        LocalClient tracedClient(socket);
        tracedClient.initialize();
        tracedClient.callToolText(QStringLiteral("object_inspect"),
                                  { { QStringLiteral("object"), QStringLiteral("button") } });
        tracedClient.callToolText(QStringLiteral("window_screenshot"),
                                  { { QStringLiteral("window"), QStringLiteral("Form Window") } });
    }

    const QList<QJsonObject> lines = traceLines(path);
    QStringList seen;
    for (const QJsonObject &line : lines) {
        const QJsonObject message = line.value(QStringLiteral("message")).toObject();
        const QString kind = line.value(QStringLiteral("kind")).toString();
        if (kind == QLatin1StringView("start")) {
            seen << kind;
            continue;
        }
        seen << kind + u' '
                        + (kind == QLatin1StringView("request")
                                   ? message.value(QStringLiteral("method")).toString()
                                   : QString::number(message.value(QStringLiteral("id")).toInt()));
    }
    // A start line, then each request and its reply; notifications have none.
    EXPECT_EQ(seen,
              (QStringList{ QStringLiteral("start"), QStringLiteral("request initialize"),
                            QStringLiteral("reply 1"),
                            QStringLiteral("request notifications/initialized"),
                            QStringLiteral("request tools/call"), QStringLiteral("reply 2"),
                            QStringLiteral("request tools/call"), QStringLiteral("reply 3") }))
            << seen.join(QStringLiteral(", ")).toStdString();

    // The screenshot's image is a file beside the trace, named in the line, not inlined.
    ASSERT_FALSE(lines.isEmpty());
    const QJsonArray content = lines.last()
                                       .value(QStringLiteral("message"))
                                       .toObject()
                                       .value(QStringLiteral("result"))
                                       .toObject()
                                       .value(QStringLiteral("content"))
                                       .toArray();
    QString file;
    for (const auto &block : content) {
        if (block.toObject().value(QStringLiteral("type")) == QLatin1StringView("image")) {
            EXPECT_FALSE(block.toObject().contains(QStringLiteral("data")));
            file = block.toObject().value(QStringLiteral("file")).toString();
        }
    }
    EXPECT_EQ(file, QStringLiteral("session-images/1.png"));
    EXPECT_FALSE(QImage(dir.filePath(file)).isNull());
}

TEST_F(GuiTest, ATraceKeepsWhatCameBeforeTheApplicationStartedAgain)
{
    const QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("session.jsonl"));
    const auto screenshotInARun = [&] {
        qputenv("SONDE_TRACE", path.toLocal8Bit());
        Sonde::Server traced;
        qunsetenv("SONDE_TRACE");
        Sonde::installStandardTools(traced);
        const QString socket = uniqueName(QStringLiteral("trace"));
        EXPECT_TRUE(traced.listenLocal(socket));
        LocalClient tracedClient(socket);
        tracedClient.initialize();
        tracedClient.callToolText(QStringLiteral("window_screenshot"),
                                  { { QStringLiteral("window"), QStringLiteral("Form Window") } });
    };
    screenshotInARun();
    screenshotInARun();

    // Both runs, each after its own start line, and the second run's image doesn't
    // overwrite the first's.
    int starts = 0;
    QStringList files;
    for (const QJsonObject &line : traceLines(path)) {
        const QJsonObject message = line.value(QStringLiteral("message")).toObject();
        if (line.value(QStringLiteral("kind")) == QLatin1StringView("start")) {
            EXPECT_EQ(message.value(QStringLiteral("pid")).toInteger(),
                      QCoreApplication::applicationPid());
            EXPECT_FALSE(message.value(QStringLiteral("time")).toString().isEmpty());
            ++starts;
        }
        const QJsonArray content = message.value(QStringLiteral("result"))
                                           .toObject()
                                           .value(QStringLiteral("content"))
                                           .toArray();
        for (const auto &block : content) {
            const QString file = block.toObject().value(QStringLiteral("file")).toString();
            if (!file.isEmpty())
                files << file;
        }
    }
    EXPECT_EQ(starts, 2);
    EXPECT_EQ(files,
              (QStringList{ QStringLiteral("session-images/1.png"),
                            QStringLiteral("session-images/2.png") }));
}
