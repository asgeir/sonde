/// @file reproscript.cpp
/// @brief The repro script writer, and saving a recorded bug (designs 0035 and 0055).

#include "reproscript_p.h"

#include <sonde/reproscript.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QRegularExpression>
#include <QtCore/QStandardPaths>
#include <QtCore/QSysInfo>

#include <utility>

namespace Sonde {

namespace {

/// @brief How long a recorded wait for an object waits, in ms.
constexpr int kWaitMs = 10000;

/// @brief @p value as JavaScript: an object's keys unquoted where they can be.
QString js(const QJsonValue &value)
{
    if (value.isObject()) {
        static const QRegularExpression identifier(QStringLiteral("^[A-Za-z_$][A-Za-z0-9_$]*$"));
        const QJsonObject o = value.toObject();
        if (o.isEmpty())
            return QStringLiteral("{}");
        QStringList parts;
        // "object" first, as people write it.
        QStringList keys = o.keys();
        if (keys.removeOne(QStringLiteral("object")))
            keys.prepend(QStringLiteral("object"));
        for (const QString &k : std::as_const(keys)) {
            const QString key = identifier.match(k).hasMatch()
                    ? k
                    : QString::fromUtf8(
                              QJsonDocument(QJsonArray{ k }).toJson(QJsonDocument::Compact))
                              .mid(1)
                              .chopped(1);
            parts << key + QStringLiteral(": ") + js(o.value(k));
        }
        return QStringLiteral("{ %1 }").arg(parts.join(QStringLiteral(", ")));
    }
    if (value.isArray()) {
        QStringList parts;
        for (const auto &v : value.toArray())
            parts << js(v);
        return QStringLiteral("[%1]").arg(parts.join(QStringLiteral(", ")));
    }
    // A string, number, boolean or null: JSON is JavaScript.
    return QString::fromUtf8(QJsonDocument(QJsonArray{ value }).toJson(QJsonDocument::Compact))
            .mid(1)
            .chopped(1);
}

/// @brief @p text as a line comment. A line break in it, which a note or the application
///        may hold, would end the comment and put the rest into the script as code.
QString comment(QString text)
{
    for (const QChar end : { QChar(u'\r'), QChar(u'\n'), QChar(0x2028), QChar(0x2029) })
        text.replace(end, u' ');
    return QStringLiteral("// ") + text;
}

/// @brief The line for one step.
QString stepLine(const QJsonObject &step)
{
    const QString call = step.value(QStringLiteral("call")).toString();
    // The steps come from the application: a call that isn't a tool's name stays a comment.
    static const QRegularExpression toolName(QStringLiteral("^[a-z_][a-z0-9_]*$"));
    if (!toolName.match(call).hasMatch())
        return comment(QStringLiteral("a step with no tool to call: %1").arg(js(call)));
    QJsonObject args = step.value(QStringLiteral("args")).toObject();
    if (call == QLatin1StringView("cell_click"))
        return Detail::cellClickLine(args);
    if (step.contains(QStringLiteral("secret"))) {
        const int index = step.value(QStringLiteral("secret")).toInt();
        const QString object = args.value(QStringLiteral("object")).toString();
        args.insert(QStringLiteral("text"), QStringLiteral("@@args"));
        QString line = QStringLiteral("%1(%2);").arg(call, js(args));
        return line.replace(
                QStringLiteral("\"@@args\""),
                QStringLiteral("args[%1] /* the password for %2 */")
                        .arg(index)
                        .arg(QString(object).replace(QStringLiteral("*/"), QStringLiteral("* /"))));
    }
    return QStringLiteral("%1(%2);").arg(call, js(args));
}

/// @brief The lines for each step of @p recording.
QStringList stepLines(const QJsonObject &recording)
{
    QStringList out;
    for (const auto &s : recording.value(QStringLiteral("steps")).toArray()) {
        const QJsonObject step = s.toObject();
        if (step.contains(QStringLiteral("pauseMs"))) {
            const qint64 ms = step.value(QStringLiteral("pauseMs")).toInteger();
            // Under a hold the wait is what the user did, so the replay keeps it (design
            // 0184); a pause for thought it leaves out.
            out << (step.value(QStringLiteral("held")).toBool()
                            ? QStringLiteral("sleep(%1);  // held while recording").arg(ms)
                            : QStringLiteral("// sleep(%1);  // paused %2 s here while recording")
                                      .arg(ms)
                                      .arg(static_cast<double>(ms) / 1000.0, 0, 'f', 1));
        }
        if (step.contains(QStringLiteral("note")))
            out << comment(step.value(QStringLiteral("note")).toString());
        if (step.contains(QStringLiteral("waitFor"))) {
            out << QStringLiteral("state_wait(%1);")
                            .arg(js(QJsonObject{ { QStringLiteral("exists"),
                                                   step.value(QStringLiteral("waitFor")) },
                                                 { QStringLiteral("timeoutMs"), kWaitMs } }));
        }
        out << stepLine(step);
    }
    return out;
}

/// @brief The note at the end: add a check, with what the application logged.
QStringList checkLines(const QJsonObject &recording)
{
    QStringList out;
    const QJsonArray logged = recording.value(QStringLiteral("loggedAfterLastStep")).toArray();
    if (logged.isEmpty()) {
        out << QStringLiteral(
                "// TODO: check what should be true now, for example with check(event_wait(...)) "
                "or check(state_wait(...)).");
        return out;
    }
    out << QStringLiteral("// TODO: check what should be true now. The application logged, after "
                          "the last step:");
    for (qsizetype i = 0; i < logged.size() && i < 3; ++i) {
        out << comment(QStringLiteral("check(event_wait(%1));")
                               .arg(js(QJsonObject{ { QStringLiteral("contains"), logged.at(i) },
                                                    { QStringLiteral("sinceSequence"), 0 },
                                                    { QStringLiteral("timeoutMs"), 2000 } })));
    }
    return out;
}

/// @brief @p values as `name "value"`, for the header.
QString valuesText(const QVariantMap &values)
{
    QStringList parts;
    for (auto it = values.cbegin(); it != values.cend(); ++it) {
        parts << it.key() + u' '
                        + QString::fromUtf8(
                                  QJsonDocument(QJsonArray{ QJsonValue::fromVariant(it.value()) })
                                          .toJson(QJsonDocument::Compact))
                                  .mid(1)
                                  .chopped(1);
    }
    return parts.join(QStringLiteral(", "));
}

} // namespace

QString Detail::cellClickLine(QJsonObject args)
{
    QJsonObject click{ { QStringLiteral("window"), QStringLiteral("@@cell.window") },
                       { QStringLiteral("x"), QStringLiteral("@@cell.centerX") },
                       { QStringLiteral("y"), QStringLiteral("@@cell.centerY") } };
    if (args.contains(QStringLiteral("count")))
        click.insert(QStringLiteral("count"), args.take(QStringLiteral("count")));
    QString line = QStringLiteral("{ const cell = model_locate(%1); input_click(%2); }")
                           .arg(js(args), js(click));
    return line.replace(QRegularExpression(QStringLiteral("\"@@([a-zA-Z.]+)\"")),
                        QStringLiteral("\\1"));
}

QString reproScript(const QJsonObject &recording, const ReproScriptOptions &options)
{
    QStringList out;
    if (options.header.isEmpty()) {
        out << QStringLiteral("// Recorded by `sonde record` on %1.").arg(options.date);
    } else {
        for (const QString &line : options.header)
            out << comment(line);
    }
    const QJsonArray secrets = recording.value(QStringLiteral("secrets")).toArray();
    if (!secrets.isEmpty()) {
        QStringList names;
        for (qsizetype i = 0; i < secrets.size(); ++i)
            names << QStringLiteral("PASSWORD%1").arg(i + 1);
        out << QStringLiteral("// Run it with the password%1 typed while recording, in this order: "
                              "sonde run SCRIPT %2")
                        .arg(secrets.size() > 1 ? QStringLiteral("s") : QString(),
                             names.join(u' '));
    }
    if (options.startsApplication)
        out << QStringLiteral("start();");
    out << stepLines(recording);
    out << QString();
    out << checkLines(recording);
    return out.join(u'\n') + u'\n';
}

// --- BugRecording ------------------------------------------------------------------------

/// @brief BugRecording's private part.
class BugRecordingPrivate
{
public:
    QString directory; ///< Where recordings are saved.
    BugRecording::ContextProvider provider; ///< The application's context, or empty.
    BugRecording::SaveHandler handler; ///< Takes recordings instead of a folder, or empty.
    BugContext atStart; ///< The context when the recording started.
    QDateTime startedAt; ///< When it started.

    /// @brief The context at @p moment, or none if there is no provider.
    BugContext context(BugRecording::Moment moment) const
    {
        return provider ? provider(moment) : BugContext();
    }
};

BugRecording::BugRecording(QObject *parent)
    : QObject(parent), d(std::make_unique<BugRecordingPrivate>())
{
    d->directory = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
            + QStringLiteral("/bug-recordings");
}

BugRecording::~BugRecording() = default;

QString BugRecording::directory() const
{
    return d->directory;
}

void BugRecording::setDirectory(const QString &directory)
{
    d->directory = directory;
}

void BugRecording::setContextProvider(ContextProvider provider)
{
    d->provider = std::move(provider);
}

void BugRecording::setSaveHandler(SaveHandler handler)
{
    d->handler = std::move(handler);
}

void BugRecording::beginContext()
{
    d->startedAt = QDateTime::currentDateTime();
    d->atStart = d->context(Moment::Start);
}

namespace {

/// @brief The files @p a and @p b name, each once.
QStringList filesOf(const BugContext &a, const BugContext &b)
{
    QStringList files = a.files;
    for (const QString &f : b.files) {
        if (!files.contains(f))
            files << f;
    }
    return files;
}

/// @brief "Qt 6.8.3, Sonde 1.8.0, macOS 15.2."
QString buildLine()
{
    return QStringLiteral("Qt %1, Sonde %2, %3.")
            .arg(QString::fromLatin1(qVersion()), QString::fromLatin1(Sonde::version()),
                 QSysInfo::prettyProductName());
}

/// @brief The build, as data.
QJsonObject buildData()
{
    return QJsonObject{ { QStringLiteral("application"), QCoreApplication::applicationName() },
                        { QStringLiteral("version"), QCoreApplication::applicationVersion() },
                        { QStringLiteral("qt"), QString::fromLatin1(qVersion()) },
                        { QStringLiteral("sonde"), QString::fromLatin1(Sonde::version()) },
                        { QStringLiteral("system"), QSysInfo::prettyProductName() } };
}

/// @brief The script's header: the build, what went wrong, where it ran, and the context.
QStringList bugHeader(const QString &started, const QString &note, const QStringList &environment,
                      const BugContext &atStart, const BugContext &atEnd, const QStringList &files)
{
    const QString app = QCoreApplication::applicationName();
    const QString version = QCoreApplication::applicationVersion();
    QStringList header;
    header << QStringLiteral("Recorded in %1%2 on %3 with Sonde's bug recorder.")
                      .arg(app.isEmpty() ? QStringLiteral("the application") : app,
                           version.isEmpty() ? QString() : u' ' + version, started);
    if (!note.isEmpty())
        header << QStringLiteral("What went wrong: \"%1\".").arg(note);
    header << buildLine();
    header << environment;
    if (!atStart.values.isEmpty())
        header << QStringLiteral("At the start: %1.").arg(valuesText(atStart.values));
    if (!atEnd.values.isEmpty())
        header << QStringLiteral("At the end:   %1.").arg(valuesText(atEnd.values));
    if (!files.isEmpty()) {
        QStringList names;
        for (const QString &f : files)
            names << QStringLiteral("files/") + QFileInfo(f).fileName();
        header << QStringLiteral("Kept with it: %1.").arg(names.join(QStringLiteral(", ")));
    }
    header << QStringLiteral(
            "Started from where the tester was, not from a fresh start: start() is left out.");
    return header;
}

/// @brief A new folder in @p directory named by @p base, with "-2", "-3", ... if taken.
Expected<QDir> newFolder(const QString &directory, const QString &base)
{
    const QDir root(directory);
    if (!root.mkpath(QStringLiteral(".")))
        return failure(QStringLiteral("Couldn't create %1").arg(directory));
    QString name = base;
    for (int n = 2; root.exists(name); ++n)
        name = QStringLiteral("%1-%2").arg(base).arg(n);
    if (!root.mkdir(name))
        return failure(QStringLiteral("Couldn't create %1").arg(root.filePath(name)));
    return QDir(root.filePath(name));
}

/// @brief Writes @p report into @p folder: the script, the data, the attachments, and the
///        context's files under `files/`.
bool writeReport(const QDir &folder, const BugReport &report)
{
    const auto write = [&folder](const QString &file, const QByteArray &bytes) {
        QFile f(folder.filePath(file));
        return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size();
    };
    bool ok = write(QStringLiteral("repro.js"), report.script.toUtf8());
    ok = write(QStringLiteral("recording.json"), QJsonDocument(report.data).toJson()) && ok;
    for (auto it = report.attachments.cbegin(); it != report.attachments.cend(); ++it)
        ok = write(it.key(), it.value()) && ok;
    if (!report.contextFiles.isEmpty()) {
        ok = folder.mkpath(QStringLiteral("files")) && ok;
        for (const QString &f : report.contextFiles) {
            ok = QFile::copy(f, folder.filePath(QStringLiteral("files/") + QFileInfo(f).fileName()))
                    && ok;
        }
    }
    return ok;
}

} // namespace

Expected<QString> BugRecording::save(const QJsonObject &recording, const QString &note,
                                     const QStringList &environment,
                                     const QMap<QString, QByteArray> &attachments)
{
    const BugContext atStart = std::exchange(d->atStart, BugContext());
    const BugContext atEnd = d->context(Moment::Stop);
    const QDateTime startedAt =
            d->startedAt.isValid() ? d->startedAt : QDateTime::currentDateTime();
    const QString said = note.trimmed();

    BugReport report;
    report.contextFiles = filesOf(atStart, atEnd);
    ReproScriptOptions options;
    options.header = bugHeader(startedAt.toString(QStringLiteral("yyyy-MM-dd HH:mm")), said,
                               environment, atStart, atEnd, report.contextFiles);
    report.script = reproScript(recording, options);
    report.data = recording;
    report.data.insert(QStringLiteral("note"), said);
    report.data.insert(QStringLiteral("build"), buildData());
    report.data.insert(QStringLiteral("environment"), QJsonArray::fromStringList(environment));
    report.data.insert(
            QStringLiteral("context"),
            QJsonObject{ { QStringLiteral("start"), QJsonObject::fromVariantMap(atStart.values) },
                         { QStringLiteral("end"), QJsonObject::fromVariantMap(atEnd.values) } });
    report.data.insert(QStringLiteral("startedAt"), startedAt.toString(Qt::ISODate));
    report.attachments = attachments;

    if (d->handler) {
        const QString answer = d->handler(report);
        Q_EMIT saved(QString(), report.data);
        return answer.isEmpty() ? QStringLiteral("The recording was handed to the application.")
                                : answer;
    }
    // A folder per recording, named by the time it started.
    const auto folder =
            newFolder(d->directory, startedAt.toString(QStringLiteral("yyyy-MM-dd-HHmm")));
    if (!folder)
        return failure(folder.error().message);
    if (!writeReport(*folder, report))
        return failure(QStringLiteral("Couldn't write everything in %1").arg(folder->path()));
    Q_EMIT saved(folder->path(), report.data);
    return QStringLiteral("Saved in %1").arg(QDir::toNativeSeparators(folder->path()));
}

} // namespace Sonde
