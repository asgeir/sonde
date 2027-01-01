// `sonde marks` (design 0068): reads timing marks from one or more applications with
// mark_read, checks that their clocks can be compared, matches the marks by id, and prints
// how long each leg took.

#include "marks.h"

#include "arguments.h"
#include "commands.h"
#include "common.h"
#include "project.h"

#include <QtCore/QDeadlineTimer>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMap>
#include <QtCore/QSet>
#include <QtCore/QThread>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <vector>

namespace Sonde::Cli {
namespace {

constexpr int kReadLimit = 10000; ///< mark_read's most marks in a reply.
constexpr int kPollMs = 200; ///< Between reads, with --for.
constexpr qint64 kBootToleranceMs = 2000; ///< Boot times read apart, on macOS and Windows.

/// @brief Which clock an application's marks are on, from mark_read's "clock".
struct Clock
{
    QString text; ///< As the application gave it.
    QString kind; ///< "linux", "macos", "windows" or "unknown".
    QString boot; ///< The boot id, or the boot time in ms.
    qint64 offsetNs = 0; ///< Linux: the time namespace's offset of the monotonic clock.

    /// @brief The clock that mark_read's @p text names.
    static Clock parse(const QString &text)
    {
        Clock c;
        c.text = text;
        const QStringList words = text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        c.kind = words.value(0, QStringLiteral("unknown"));
        for (const QString &w : words.mid(1)) {
            if (w.startsWith(QLatin1String("boot="))) {
                c.boot = w.mid(5);
            } else if (w.startsWith(QLatin1String("timens="))) {
                c.offsetNs = w.mid(7).toLongLong();
            }
        }
        return c;
    }

    /// @brief Whether marks on this clock and on @p other can be subtracted.
    bool comparableWith(const Clock &other) const
    {
        if (kind != other.kind || kind == QLatin1String("unknown")
            || boot == QLatin1String("unknown"))
            return false;
        if (kind == QLatin1String("linux"))
            return boot == other.boot;
        return std::llabs(boot.toLongLong() - other.boot.toLongLong()) <= kBootToleranceMs;
    }
};

/// @brief One application to read marks from.
struct App
{
    QString label; ///< As the output names it.
    std::unique_ptr<Client> client; ///< Its connection.
    std::optional<Clock> clock; ///< Once read.
    qint64 after = 0; ///< mark_read's cursor.
    qint64 lost = 0; ///< Marks it lost between two reads (design 0166).
    /// Marks its rings had overwritten before the first read: they keep the latest.
    qint64 overwritten = 0;
    bool listed = false; ///< Whether it lists mark_read: only once it has taken a mark.
    bool restarted = false; ///< Whether it restarted while it was read.
};

/// @brief One mark, on the host's monotonic clock.
struct Mark
{
    qint64 ns = 0; ///< When.
    QString name; ///< Its name.
    QString id; ///< Its id.
    int app = 0; ///< Which application took it.
};

/// @brief Refuses APP argument @p word, which isn't one of the forms nor an application of
///        the project here: says which are, if there is a project.
[[noreturn]] void notAnApp(const QString &word, const Options &global, const ArgumentSpec &spec)
{
    QString names = QStringLiteral("NAME (an application of the project here)");
    if (const auto project = projectHere(global.config, { }, Pick::Default)) {
        const QStringList apps = appNames(*project);
        names = apps.isEmpty()
                ? QStringLiteral("NAME (%1 names no applications)")
                          .arg(nativePath(project->config()))
                : QStringLiteral("NAME (%1 names %2)")
                          .arg(nativePath(project->config()), apps.join(QStringLiteral(", ")));
    }
    usageError(spec,
               QStringLiteral("APP is [LABEL=]here, %1, local:NAME, url:URL or "
                              "docker:CONTAINER[:SOCKET], not '%2'")
                       .arg(names, word));
}

/// @brief Whether @p name is one of the applications of the project here (design 0188).
bool isAppHere(const QString &name, const Options &global)
{
    const auto project = projectHere(global.config, { }, Pick::Default);
    return project && appNames(*project).contains(name);
}

/// @brief The application an APP argument names: `[LABEL=]here`, an application's NAME in
///        the project (design 0188), `local:NAME`, `url:URL` or `docker:CONTAINER[:SOCKET]`;
///        `here` is what the options before the command name.
App appFrom(const QString &word, const Options &global, const ArgumentSpec &spec)
{
    QString where = word;
    QString label;
    const auto equals = word.indexOf(QLatin1Char('='));
    const auto colon = word.indexOf(QLatin1Char(':'));
    if (equals > 0 && (colon < 0 || equals < colon)) {
        label = word.left(equals);
        where = word.mid(equals + 1);
    }
    Options options = global;
    const auto take = [&](const QString &prefix) -> std::optional<QString> {
        if (!where.startsWith(prefix))
            return std::nullopt;
        options.url.reset();
        options.local.reset();
        options.docker.reset();
        options.dockerSocket.clear();
        return where.mid(prefix.size());
    };
    if (where == QLatin1String("here")) {
        // As the options before the command say.
    } else if (const auto name = take(QStringLiteral("local:"))) {
        options.local = *name;
    } else if (const auto url = take(QStringLiteral("url:"))) {
        options.url = *url;
    } else if (const auto docker = take(QStringLiteral("docker:"))) {
        const auto at = docker->indexOf(QLatin1Char(':'));
        options.docker = at < 0 ? *docker : docker->left(at);
        if (at >= 0)
            options.dockerSocket = docker->mid(at + 1);
    } else if (isAppHere(where, global)) {
        (void)take(QString()); // as --app NAME, whatever endpoint the options gave
        options.app = where;
    } else {
        notAnApp(word, global, spec);
    }
    App app;
    app.label = label.isEmpty() ? where : label;
    // Client can't be moved: made in place from clientFrom's result.
    // NOLINTNEXTLINE(cppcoreguidelines-owning-memory, modernize-make-unique)
    app.client.reset(new Client(clientFrom(options)));
    return app;
}

/// @brief Whether @p app lists mark_read.
bool listsMarkRead(App &app)
{
    if (app.listed)
        return true;
    const QJsonArray tools = app.client->request(QStringLiteral("tools/list"), { })
                                     .value(QStringLiteral("tools"))
                                     .toArray();
    app.listed = std::any_of(tools.begin(), tools.end(), [](const QJsonValue &t) {
        return t.toObject().value(QStringLiteral("name")).toString() == QLatin1String("mark_read");
    });
    return app.listed;
}

/// @brief Calls mark_read on @p app with @p arguments; returns its structured content.
QJsonObject markRead(App &app, QJsonObject arguments)
{
    arguments.insert(QStringLiteral("after"), app.after);
    const QJsonObject result =
            app.client->request(QStringLiteral("tools/call"),
                                { { QStringLiteral("name"), QStringLiteral("mark_read") },
                                  { QStringLiteral("arguments"), arguments } });
    const QJsonObject out = result.value(QStringLiteral("structuredContent")).toObject();
    if (result.value(QStringLiteral("isError")).toBool() || out.isEmpty())
        fail(QStringLiteral("%1: mark_read failed: %2").arg(app.label, pyJson(result)));
    const Clock clock = Clock::parse(out.value(QStringLiteral("clock")).toString());
    if (app.clock && app.clock->text != clock.text)
        fail(QStringLiteral("%1's clock changed while reading: was it restarted?").arg(app.label));
    app.clock = clock;
    app.after = out.value(QStringLiteral("next")).toInteger(app.after);
    app.lost += out.value(QStringLiteral("lost")).toInteger();
    app.overwritten += out.value(QStringLiteral("overwritten")).toInteger();
    app.restarted = app.restarted || out.value(QStringLiteral("restarted")).toBool();
    return out;
}

/// @brief Moves @p app's cursor past the marks it has now, without reading them.
void skipExisting(App &app)
{
    if (listsMarkRead(app)) { // a name no mark has: only the cursor comes back
        markRead(app, { { QStringLiteral("names"), QJsonArray{ QString() } } });
        app.overwritten = 0; // older than what is read: nothing is missing (design 0166)
    }
}

/// @brief Reads @p app's marks after its cursor into @p marks.
void readNew(App &app, int index, std::vector<Mark> &marks)
{
    if (!listsMarkRead(app))
        return;
    for (;;) {
        const QJsonObject out = markRead(app, { { QStringLiteral("limit"), kReadLimit } });
        const qint64 base = out.value(QStringLiteral("baseNs")).toString().toLongLong()
                - (app.clock ? app.clock->offsetNs : 0);
        const QJsonArray read = out.value(QStringLiteral("marks")).toArray();
        for (const auto &v : read) {
            const QJsonArray m = v.toArray();
            marks.push_back(
                    { base + m.at(0).toInteger(), m.at(1).toString(), m.at(2).toString(), index });
        }
        if (read.size() < kReadLimit)
            return;
    }
}

/// @brief @p ns as a short duration: "820 ns", "41 µs", "2.1 ms", "1.4 s".
QString duration(qint64 ns)
{
    const double v = std::fabs(static_cast<double>(ns));
    const QString sign = ns < 0 ? QStringLiteral("-") : QString();
    const auto scaled = [&](double unit, const char *name) {
        const double x = v / unit;
        return sign + QString::number(x, 'f', x < 10 ? 1 : 0) + QLatin1Char(' ')
                + QString::fromUtf8(name);
    };
    if (v < 1e3)
        return sign + QString::number(std::llabs(ns)) + QStringLiteral(" ns");
    if (v < 1e6)
        return scaled(1e3, "µs");
    if (v < 1e9)
        return scaled(1e6, "ms");
    return scaled(1e9, "s");
}

/// @brief The value at fraction @p q of sorted @p values (nearest rank).
qint64 percentile(const std::vector<qint64> &values, double q)
{
    const auto rank = static_cast<std::size_t>(std::ceil(q * static_cast<double>(values.size())));
    return values.at(std::max<std::size_t>(rank, 1) - 1);
}

/// @brief One leg's durations.
struct Leg
{
    QString from; ///< Its first mark's name.
    QString to; ///< Its last mark's name.
    std::vector<qint64> durations; ///< One per id that has both, sorted.
    int backwards = 0; ///< Ids whose last mark came before the first, left out.
};

/// @brief Prints a line for each name in @p marks: how many, and in which application.
void printSummary(const std::vector<App> &apps, const std::vector<Mark> &marks, bool json)
{
    // Without --legs: how many marks of each name each application has.
    QMap<QPair<int, QString>, int> counts;
    for (const Mark &m : marks) {
        const QPair<int, QString> key{ m.app, m.name };
        counts.insert(key, counts.value(key) + 1);
    }
    if (json) {
        QJsonArray out;
        for (auto it = counts.cbegin(); it != counts.cend(); ++it) {
            out.append(QJsonObject{ { QStringLiteral("app"),
                                      apps.at(static_cast<std::size_t>(it.key().first)).label },
                                    { QStringLiteral("name"), it.key().second },
                                    { QStringLiteral("count"), it.value() } });
        }
        print(QString::fromUtf8(QJsonDocument(QJsonObject{ { QStringLiteral("names"), out } })
                                        .toJson(QJsonDocument::Indented))
                      .trimmed());
        return;
    }
    if (counts.isEmpty()) {
        print(QStringLiteral("No marks."));
        return;
    }
    for (auto it = counts.cbegin(); it != counts.cend(); ++it) {
        print(QStringLiteral("%1  %2  %3")
                      .arg(apps.at(static_cast<std::size_t>(it.key().first)).label, -12)
                      .arg(it.key().second, -32)
                      .arg(it.value()));
    }
    print(QStringLiteral("Give --legs with names in order to time the legs between them."));
}

/// @brief What --legs found: each leg's durations, and where the ids that didn't finish
///        stopped.
struct Matched
{
    std::vector<Leg> legs; ///< Each leg, then the whole.
    QMap<QString, int> stoppedAt; ///< Ids that began but didn't reach the last name, by where.
    QMap<QString, QHash<QString, qint64>> byId; ///< Each id's first time of each name.
    int repeated = 0; ///< Ids with a name more than once, left out of the legs.
};

/// @brief The last of @p names an id reached, if it began but didn't reach the last.
std::optional<QString> stoppedAt(const QHash<QString, qint64> &times, const QStringList &names)
{
    if (!times.contains(names.constFirst()) || times.contains(names.constLast()))
        return std::nullopt;
    QString reached = names.constFirst();
    for (const QString &name : names) {
        if (!times.contains(name))
            break;
        reached = name;
    }
    return reached;
}

/// @brief Adds one id's @p times to each of @p legs it has both marks of: its duration, or
///        one more backwards if its last mark came first.
void timeLegs(const QHash<QString, qint64> &times, std::vector<Leg> &legs)
{
    for (Leg &leg : legs) {
        if (!times.contains(leg.from) || !times.contains(leg.to))
            continue;
        const qint64 took = times.value(leg.to) - times.value(leg.from);
        if (took < 0) {
            ++leg.backwards; // marks named in another order, or a mark taken late
        } else {
            leg.durations.push_back(took);
        }
    }
}

/// @brief The marks of @p marks named in @p names, matched by id into legs.
Matched match(const std::vector<Mark> &marks, const QStringList &names)
{
    Matched out;
    // An id with one of the names more than once can't be paired: which start goes with
    // which end? Mote's marks all had the id 0, and a frame's end paired with another's
    // start gave a leg of -57 ms.
    QSet<QString> repeated;
    for (const Mark &m : marks) {
        if (!names.contains(m.name))
            continue;
        auto it = out.byId.find(m.id);
        if (it == out.byId.end())
            it = out.byId.insert(m.id, { });
        const auto time = it->constFind(m.name);
        if (time != it->cend())
            repeated.insert(m.id);
        if (time == it->cend() || m.ns < *time)
            it->insert(m.name, m.ns);
    }
    out.repeated = static_cast<int>(repeated.size());
    for (qsizetype i = 0; i + 1 < names.size(); ++i)
        out.legs.push_back({ names.at(i), names.at(i + 1), { } });
    if (names.size() > 2)
        out.legs.push_back({ names.constFirst(), names.constLast(), { } });
    for (auto it = out.byId.cbegin(); it != out.byId.cend(); ++it) {
        if (repeated.contains(it.key()))
            continue;
        const auto &times = it.value();
        timeLegs(times, out.legs);
        if (const auto reached = stoppedAt(times, names))
            out.stoppedAt.insert(*reached, out.stoppedAt.value(*reached) + 1);
    }
    for (Leg &leg : out.legs)
        std::sort(leg.durations.begin(), leg.durations.end());
    return out;
}

/// @brief Reads the marks of @p apps into @p marks: those there are now, or with
///        @p forSeconds, those taken from now on for that long.
void readAll(std::vector<App> &apps, std::vector<Mark> &marks, std::optional<int> forSeconds)
{
    const auto readEach = [&] {
        for (std::size_t i = 0; i < apps.size(); ++i)
            readNew(apps.at(i), static_cast<int>(i), marks);
    };
    if (!forSeconds) {
        readEach();
        return;
    }
    for (App &app : apps)
        skipExisting(app);
    const QDeadlineTimer deadline{ std::chrono::seconds(*forSeconds) };
    while (!deadline.hasExpired()) {
        QThread::msleep(static_cast<unsigned long>(
                std::min<qint64>(kPollMs, std::max<qint64>(deadline.remainingTime(), 1))));
        readEach();
    }
}

/// @brief Fails unless every application's marks are on one clock.
void checkClocks(const std::vector<App> &apps)
{
    std::optional<Clock> first;
    QString firstLabel;
    for (const App &app : apps) {
        if (!app.clock)
            continue;
        const Clock &clock = *app.clock;
        if (!first) {
            first = clock;
            firstLabel = app.label;
            continue;
        }
        if (!first->comparableWith(clock)) {
            fail(QStringLiteral("The marks of %1 and %2 are on different clocks (%3; %4), so "
                                "they can't be compared. Marks compare only between "
                                "processes on one machine, under one kernel: Docker Desktop, "
                                "for one, runs containers in a virtual machine of its own.")
                         .arg(firstLabel, app.label, first->text, clock.text));
        }
    }
}

/// @brief What to tell the user about @p apps: marks lost, or none taken.
QStringList notesFor(const std::vector<App> &apps)
{
    QStringList notes;
    for (const App &app : apps) {
        if (app.lost > 0) {
            notes << QStringLiteral("%1 lost %2 marks while they were read: a thread took more "
                                    "than its ring keeps between two reads. Raise "
                                    "SONDE_MARK_CAPACITY.")
                             .arg(app.label)
                             .arg(app.lost);
        }
        if (app.overwritten > 0) {
            notes << QStringLiteral("%1's rings had overwritten %2 older marks: they keep each "
                                    "thread's latest. Use --for to read every mark from now on.")
                             .arg(app.label)
                             .arg(app.overwritten);
        }
        if (!app.listed)
            notes << QStringLiteral("%1 has taken no marks.").arg(app.label);
        if (app.restarted) {
            notes << QStringLiteral("%1 restarted while it was read: its marks are from both "
                                    "runs.")
                             .arg(app.label);
        }
    }
    return notes;
}

/// @brief Prints @p matched as JSON. Times are relative to the earliest, given as a string:
///        nanoseconds since boot pass what a JSON number holds exactly.
void printJson(const std::vector<App> &apps, const Matched &matched, const QStringList &notes)
{
    QJsonArray appsOut;
    for (const App &app : apps) {
        appsOut.append(
                QJsonObject{ { QStringLiteral("label"), app.label },
                             { QStringLiteral("clock"), app.clock ? app.clock->text : QString() },
                             { QStringLiteral("lost"), app.lost },
                             { QStringLiteral("overwritten"), app.overwritten } });
    }
    QJsonArray legsOut;
    for (const Leg &leg : matched.legs) {
        QJsonObject l{ { QStringLiteral("from"), leg.from },
                       { QStringLiteral("to"), leg.to },
                       { QStringLiteral("count"), static_cast<qint64>(leg.durations.size()) } };
        if (leg.backwards > 0)
            l.insert(QStringLiteral("backwards"), leg.backwards);
        if (!leg.durations.empty()) {
            l.insert(QStringLiteral("p50Ns"), percentile(leg.durations, 0.5));
            l.insert(QStringLiteral("p90Ns"), percentile(leg.durations, 0.9));
            l.insert(QStringLiteral("p99Ns"), percentile(leg.durations, 0.99));
            l.insert(QStringLiteral("maxNs"), leg.durations.back());
        }
        legsOut.append(l);
    }
    qint64 t0 = std::numeric_limits<qint64>::max();
    for (const auto &times : std::as_const(matched.byId)) {
        for (const qint64 t : times)
            t0 = std::min(t0, t);
    }
    QJsonObject ids;
    for (auto it = matched.byId.cbegin(); it != matched.byId.cend(); ++it) {
        QJsonObject times;
        for (auto t = it.value().cbegin(); t != it.value().cend(); ++t)
            times.insert(t.key(), t.value() - t0);
        ids.insert(it.key(), times);
    }
    QJsonObject stopped;
    for (auto it = matched.stoppedAt.cbegin(); it != matched.stoppedAt.cend(); ++it)
        stopped.insert(it.key(), it.value());
    const QJsonObject out{ { QStringLiteral("apps"), appsOut },
                           { QStringLiteral("legs"), legsOut },
                           { QStringLiteral("stoppedAt"), stopped },
                           { QStringLiteral("repeatedIds"), matched.repeated },
                           { QStringLiteral("t0Ns"),
                             QString::number(matched.byId.isEmpty() ? 0 : t0) },
                           { QStringLiteral("ids"), ids },
                           { QStringLiteral("notes"), QJsonArray::fromStringList(notes) } };
    print(QString::fromUtf8(QJsonDocument(out).toJson(QJsonDocument::Indented)).trimmed());
}

/// @brief Prints @p matched as a table, one leg a line, then the ids that didn't finish.
void printTable(const Matched &matched, const QString &last)
{
    qsizetype width = 0;
    for (const Leg &leg : matched.legs)
        width = std::max(width, leg.from.size() + leg.to.size() + 3);
    const int column = -static_cast<int>(width);
    print(QStringLiteral("%1  %2  %3  %4  %5  %6")
                  .arg(QString(), column)
                  .arg(QStringLiteral("count"), 7)
                  .arg(QStringLiteral("p50"), 8)
                  .arg(QStringLiteral("p90"), 8)
                  .arg(QStringLiteral("p99"), 8)
                  .arg(QStringLiteral("max"), 8));
    for (const Leg &leg : matched.legs) {
        const QString name = leg.from + QStringLiteral(" → ") + leg.to;
        if (leg.durations.empty()) {
            print(QStringLiteral("%1  %2").arg(name, column).arg(0, 7));
            continue;
        }
        print(QStringLiteral("%1  %2  %3  %4  %5  %6")
                      .arg(name, column)
                      .arg(static_cast<qint64>(leg.durations.size()), 7)
                      .arg(duration(percentile(leg.durations, 0.5)), 8)
                      .arg(duration(percentile(leg.durations, 0.9)), 8)
                      .arg(duration(percentile(leg.durations, 0.99)), 8)
                      .arg(duration(leg.durations.back()), 8));
    }
    for (auto it = matched.stoppedAt.cbegin(); it != matched.stoppedAt.cend(); ++it) {
        print(QStringLiteral("unmatched: %1 ids reached %2 but not %3")
                      .arg(it.value())
                      .arg(it.key(), last));
    }
    for (const Leg &leg : matched.legs) {
        if (leg.backwards > 0) {
            print(QStringLiteral("backwards: %1 ids reached %2 before %3, left out of that leg")
                          .arg(leg.backwards)
                          .arg(leg.to, leg.from));
        }
    }
    if (matched.repeated > 0) {
        print(QStringLiteral("repeated: %1 ids had a mark of the same name more than once, and "
                             "are left out, as their marks can't be paired: give each pass an "
                             "id of its own")
                      .arg(matched.repeated));
    }
}

} // namespace

void marksCommand(const Options &before, const QStringList &args)
{
    // The options may come after the command too, and say what `here` is (designs 0067,
    // 0167).
    Options options = before;
    QStringList words = args;
    takeOptionsAnywhere(words, options);
    const ArgumentSpec &spec = command(QStringLiteral("marks"))->spec;
    const Arguments arguments = parseArguments(spec, words);
    const bool json = arguments.flags.contains(QStringLiteral("--json"));
    const QStringList legNames = arguments.values.value(QStringLiteral("--legs"))
                                         .split(QLatin1Char(','), Qt::SkipEmptyParts);
    if (arguments.values.contains(QStringLiteral("--legs")) && legNames.size() < 2)
        usageError(spec, QStringLiteral("--legs needs two names or more, in order: A,B,..."));
    std::optional<int> forSeconds;
    if (arguments.values.contains(QStringLiteral("--for"))) {
        forSeconds = arguments.values.value(QStringLiteral("--for")).toInt();
        if (*forSeconds < 1 || *forSeconds > 3600)
            usageError(spec, QStringLiteral("--for takes 1 to 3600 seconds"));
    }

    std::vector<App> apps;
    const QStringList where = arguments.positionals.isEmpty()
            ? QStringList{ QStringLiteral("here") }
            : arguments.positionals;
    for (const QString &word : where)
        apps.push_back(appFrom(word, options, spec));
    std::vector<Mark> marks;
    readAll(apps, marks, forSeconds);
    checkClocks(apps);
    const QStringList notes = notesFor(apps);

    if (legNames.isEmpty()) {
        printSummary(apps, marks, json);
    } else if (json) {
        printJson(apps, match(marks, legNames), notes);
        return;
    } else {
        printTable(match(marks, legNames), legNames.constLast());
    }
    for (const QString &note : notes)
        printError(note);
}

} // namespace Sonde::Cli
