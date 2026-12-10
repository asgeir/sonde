/// @file staterecord.cpp
/// @brief state_record (design 0042): watches property paths for a while and reports how they
///        changed, with the hitches (a change much later than usual) and jumps (a step much
///        larger than usual) flagged first.

#include "staterecord_p.h"

#include "objectspec_p.h"

#include <sonde/objecttree.h>
#include <sonde/schema.h>
#include <sonde/server.h>

#include <QtCore/QElapsedTimer>
#include <QtCore/QJsonArray>
#include <QtCore/QMetaProperty>
#include <QtCore/QPointer>
#include <QtCore/QTimer>

#include <algorithm>
#include <cmath>
#include <memory>

namespace Sonde {

using namespace ObjectTree;

namespace {

constexpr int kDefaultDurationMs = 5000; ///< How long state_record watches by default.
constexpr int kMaxDurationMs = 60000; ///< The longest it watches.
constexpr int kPollMs = 10; ///< How often a path without a change signal is read.
constexpr qsizetype kMaxSamples = 200; ///< Samples returned per series (the last ones).
constexpr qsizetype kMaxFlags = 20; ///< Hitches or jumps returned per series.
constexpr double kHitchFactor = 3; ///< A hitch: an interval over this times the median.
constexpr double kJumpFactor = 4; ///< A jump: a step over this times the median step.
constexpr qsizetype kMinChanges = 5; ///< Fewer changes than this flag nothing.
constexpr double kMetresPerDegree = 111320; ///< Of latitude, and of longitude at the equator.
constexpr double kPi = 3.14159265358979323846; ///< For the cosine of a latitude.

/// @brief Reads @p path ("name.property.sub...") from @p objects: properties of QObjects,
///        of gadgets (such as a QGeoCoordinate) and keys of maps, one after another.
std::optional<QVariant> readPath(const QHash<QString, QPointer<QObject>> &objects,
                                 const QString &path)
{
    const QStringList parts = path.split(QLatin1Char('.'));
    const QObject *root = objects.value(parts.first());
    if (!root || parts.size() < 2)
        return std::nullopt;
    QVariant value = root->property(parts.at(1).toUtf8().constData());
    for (qsizetype i = 2; i < parts.size() && value.isValid(); ++i) {
        const QByteArray name = parts.at(i).toUtf8();
        if (const auto *o = value.value<QObject *>()) {
            value = o->property(name.constData());
        } else if (const QMetaObject *mo = value.metaType().metaObject();
                   mo && value.metaType().flags().testFlag(QMetaType::IsGadget)) {
            const int index = mo->indexOfProperty(name.constData());
            value = index < 0 ? QVariant() : mo->property(index).readOnGadget(value.constData());
        } else {
            value = value.toMap().value(QString::fromUtf8(name));
        }
    }
    if (!value.isValid())
        return std::nullopt;
    return value;
}

/// @brief One sample: when (ms since the start) and the values of a series' paths.
struct Sample
{
    qint64 atMs = 0; ///< When it changed.
    QList<QVariant> values; ///< One per path of the series.
};

/// @brief The name of a series joined from @p paths: what they start with once, then their
///        different ends joined with '+', such as "plane.coordinate.latitude+longitude"
///        (each path is still in the series' `paths`).
QString joinedName(const QStringList &paths)
{
    QList<QStringList> parts;
    for (const QString &p : paths)
        parts << p.split(QLatin1Char('.'));
    // The steps all paths share, leaving each at least its last one.
    qsizetype shared = 0;
    for (;; ++shared) {
        const bool same = std::all_of(parts.cbegin(), parts.cend(), [&](const QStringList &p) {
            return shared + 1 < p.size() && p.at(shared) == parts.first().at(shared);
        });
        if (!same)
            break;
    }
    QStringList ends;
    for (const QStringList &p : parts)
        ends << p.mid(shared).join(QLatin1Char('.'));
    const QString start = parts.first().mid(0, shared).join(QLatin1Char('.'));
    return (start.isEmpty() ? QString() : start + QLatin1Char('.')) + ends.join(QLatin1Char('+'));
}

/// @brief A series: one path, or several joined into one distance (decision 7).
struct Series
{
    QString name; ///< The path, or joinedName() of the paths.
    QStringList paths; ///< The paths read.
    QList<Sample> samples; ///< Every change.
    bool missing = false; ///< A path couldn't be read.

    /// @brief The step from @p a to @p b: a distance for numbers (metres on the ground for a
    ///        latitude and longitude), or std::nullopt if the values aren't numbers.
    std::optional<double> step(const Sample &a, const Sample &b) const
    {
        QList<double> d;
        for (qsizetype i = 0; i < paths.size(); ++i) {
            bool ok1 = false;
            bool ok2 = false;
            const double x = a.values.at(i).toDouble(&ok1);
            const double y = b.values.at(i).toDouble(&ok2);
            if (!ok1 || !ok2)
                return std::nullopt;
            d << y - x;
        }
        if (isGeographic()) {
            // Metres: a degree of longitude shrinks with the cosine of the latitude.
            const double latitude = b.values.at(0).toDouble() * kPi / 180.0;
            d.first() *= kMetresPerDegree;
            d.last() *= kMetresPerDegree * std::cos(latitude);
        }
        double sum = 0;
        for (const double v : std::as_const(d))
            sum += v * v;
        return std::sqrt(sum);
    }
    /// @brief Whether the series is a latitude and a longitude.
    bool isGeographic() const
    {
        return paths.size() == 2 && paths.at(0).endsWith(QLatin1StringView("latitude"))
                && paths.at(1).endsWith(QLatin1StringView("longitude"));
    }
};

/// @brief The median of @p values (0 if empty).
double median(QList<double> values)
{
    if (values.isEmpty())
        return 0;
    std::sort(values.begin(), values.end());
    return values.at(values.size() / 2);
}

/// @brief A value for JSON: a number stays a number, anything else is its JSON form.
QJsonValue sampleValue(const QVariant &v)
{
    return variantToJson(v);
}

/// @brief What @p s did: its changes, typical interval and step, and the outliers.
QJsonObject summarise(const Series &s, QStringList *found)
{
    QList<double> intervals;
    QList<double> steps;
    for (qsizetype i = 1; i < s.samples.size(); ++i) {
        intervals << static_cast<double>(s.samples.at(i).atMs - s.samples.at(i - 1).atMs);
        if (const auto d = s.step(s.samples.at(i - 1), s.samples.at(i)); d && *d > 0)
            steps << *d;
    }
    const double typicalInterval = median(intervals);
    const double typicalStep = median(steps);
    QJsonArray hitches;
    QJsonArray jumps;
    const bool enough = s.samples.size() >= kMinChanges;
    for (qsizetype i = 1; enough && i < s.samples.size(); ++i) {
        const Sample &a = s.samples.at(i - 1);
        const Sample &b = s.samples.at(i);
        const auto interval = static_cast<double>(b.atMs - a.atMs);
        if (typicalInterval > 0 && interval > kHitchFactor * typicalInterval
            && hitches.size() < kMaxFlags) {
            hitches.append(QJsonObject{ { QStringLiteral("atMs"), b.atMs },
                                        { QStringLiteral("intervalMs"), interval } });
        }
        const auto d = s.step(a, b);
        if (d && typicalStep > 0 && *d > kJumpFactor * typicalStep && jumps.size() < kMaxFlags) {
            jumps.append(QJsonObject{ { QStringLiteral("atMs"), b.atMs },
                                      { QStringLiteral("step"), *d },
                                      { QStringLiteral("intervalMs"), interval } });
        }
    }
    if (!hitches.isEmpty() || !jumps.isEmpty()) {
        *found << QStringLiteral("%1: %2 hitch(es), %3 jump(s)")
                          .arg(s.name)
                          .arg(hitches.size())
                          .arg(jumps.size());
    }
    QJsonArray samples;
    const qsizetype first = qMax<qsizetype>(0, s.samples.size() - kMaxSamples);
    for (qsizetype i = first; i < s.samples.size(); ++i) {
        QJsonArray row{ s.samples.at(i).atMs };
        for (const QVariant &v : s.samples.at(i).values)
            row.append(sampleValue(v));
        samples.append(row);
    }
    QJsonObject out{ { QStringLiteral("series"), s.name },
                     { QStringLiteral("paths"), QJsonArray::fromStringList(s.paths) },
                     { QStringLiteral("changes"), qMax<qsizetype>(0, s.samples.size() - 1) },
                     { QStringLiteral("medianIntervalMs"), typicalInterval },
                     { QStringLiteral("hitches"), hitches },
                     { QStringLiteral("jumps"), jumps },
                     { QStringLiteral("samples"), samples } };
    if (!steps.isEmpty())
        out.insert(QStringLiteral("medianStep"), typicalStep);
    if (s.isGeographic())
        out.insert(QStringLiteral("stepUnit"), QStringLiteral("metres"));
    if (s.missing)
        out.insert(QStringLiteral("unreadable"), true);
    return out;
}

/// @brief One recording: the objects, the series, and the clock.
struct Recording
{
    QHash<QString, QPointer<QObject>> objects; ///< The objects, by the names the call gave.
    QList<Series> series; ///< What is watched.
    QElapsedTimer clock; ///< Since the start.

    /// @brief Reads every series, and adds a sample to each that changed.
    void read()
    {
        const qint64 now = clock.elapsed();
        for (Series &s : series) {
            Sample sample{ now, { } };
            for (const QString &path : std::as_const(s.paths)) {
                const auto v = readPath(objects, path);
                if (!v) {
                    s.missing = true;
                    break;
                }
                sample.values << *v;
            }
            if (sample.values.size() != s.paths.size())
                continue;
            if (s.samples.isEmpty() || s.samples.constLast().values != sample.values)
                s.samples << sample;
        }
    }
};

/// @brief Calls a function on any signal (connected with QMetaObject::connect).
class ChangeListener : public QObject
{
    Q_OBJECT
public:
    /// @brief Calls @p onChange on every change it is connected to, and @p onStep first
    ///        when an object along a path changed; a child of @p parent.
    ChangeListener(std::function<void()> onChange, std::function<void()> onStep, QObject *parent)
        : QObject(parent), m_onChange(std::move(onChange)), m_onStep(std::move(onStep))
    {
    }
    /// @brief Remembers @p connection, made to one of this object's slots by listenAlong().
    void add(const QMetaObject::Connection &connection) { m_connections.append(connection); }
    /// @brief Drops every connection add() remembered.
    void forget()
    {
        for (const QMetaObject::Connection &c : std::as_const(m_connections))
            QObject::disconnect(c);
        m_connections.clear();
    }
public slots:
    /// @brief A watched property changed.
    void changed() { m_onChange(); }
    /// @brief A property along a path changed: the objects after it may be others now
    ///        (design 0092).
    void stepChanged()
    {
        m_onStep();
        m_onChange();
    }

private:
    std::function<void()> m_onChange; ///< What to do on a change.
    std::function<void()> m_onStep; ///< What to do first when a step changed.
    QList<QMetaObject::Connection> m_connections; ///< Made by listenAlong().
};

/// @brief The recording @p args ask for, or std::nullopt with @p error set.
std::shared_ptr<Recording> parseRecording(const QJsonObject &args, QString *error)
{
    auto rec = std::make_shared<Recording>();
    const QJsonObject objects = args.value(QStringLiteral("objects")).toObject();
    for (auto it = objects.begin(); it != objects.end(); ++it) {
        const auto found = find(it.value().toString());
        if (!found) {
            *error = QStringLiteral("objects.%1: %2").arg(it.key(), found.error().message);
            return nullptr;
        }
        if (const QString thread = threadOf(*found); !thread.isEmpty()) {
            // Read from here, it would race with its own thread (design 0059).
            *error = QStringLiteral("objects.%1: %2 lives on another thread (%3), so "
                                    "state_record can't read its properties")
                             .arg(it.key(), describeBrief(*found), thread);
            return nullptr;
        }
        rec->objects.insert(it.key(), *found);
    }
    QStringList joined;
    for (const auto &j : args.value(QStringLiteral("join")).toArray()) {
        QStringList paths;
        for (const auto &p : j.toArray())
            paths << p.toString();
        if (paths.size() < 2) {
            *error = QStringLiteral("Each join is a list of two or more series");
            return nullptr;
        }
        rec->series << Series{ joinedName(paths), paths, { }, false };
        joined << paths;
    }
    for (const auto &p : args.value(QStringLiteral("series")).toArray()) {
        if (!joined.contains(p.toString()))
            rec->series << Series{ p.toString(), { p.toString() }, { }, false };
    }
    if (rec->series.isEmpty()) {
        *error = QStringLiteral("Give series (paths such as plane.x) or join");
        return nullptr;
    }
    for (const Series &s : std::as_const(rec->series)) {
        for (const QString &path : s.paths) {
            const QString name = path.section(QLatin1Char('.'), 0, 0);
            if (!rec->objects.contains(name)) {
                *error = QStringLiteral("'%1' names no object in objects (give objects: "
                                        "{\"%2\": \"<spec>\"})")
                                 .arg(path, name);
                return nullptr;
            }
            if (!readPath(rec->objects, path)) {
                *error = QStringLiteral("Can't read %1 from %2")
                                 .arg(path, describe(rec->objects.value(name)));
                return nullptr;
            }
        }
    }
    return rec;
}

/// @brief Connects @p listener to the change signal of each object-level property along
///        @p path ("name.p1.p2..."), so a change anywhere on the way is heard: the item an
///        intermediate property holds may change too. @return Whether some step has no change
///        signal, so the path must be read at an interval instead.
bool listenAlong(const QObject *root, const QString &path, ChangeListener *listener)
{
    static const int changed = ChangeListener::staticMetaObject.indexOfSlot("changed()");
    static const int stepChanged = ChangeListener::staticMetaObject.indexOfSlot("stepChanged()");
    const QStringList parts = path.split(QLatin1Char('.'));
    const QObject *o = root;
    for (qsizetype i = 1; o && i < parts.size(); ++i) {
        const int index = o->metaObject()->indexOfProperty(parts.at(i).toUtf8().constData());
        const QMetaMethod notify =
                index < 0 ? QMetaMethod() : o->metaObject()->property(index).notifySignal();
        if (!notify.isValid())
            return true; // a dynamic property, or one without NOTIFY: read at an interval
        // A step before the last holds an object: when it changes, listen along again.
        listener->add(QMetaObject::connect(o, notify.methodIndex(), listener,
                                           i + 1 < parts.size() ? stepChanged : changed));
        // Further steps into a gadget or a map change with this property's signal.
        o = o->metaObject()->property(index).read(o).value<QObject *>();
    }
    return false;
}

/// @brief Makes @p listener hear each change along @p rec's paths. @return Whether some path
///        has a step without a change signal, and must be read at an interval.
bool listenForChanges(const Recording &rec, ChangeListener *listener)
{
    listener->forget();
    bool polled = false;
    for (const Series &s : rec.series) {
        for (const QString &path : s.paths) {
            const QObject *root = rec.objects.value(path.section(QLatin1Char('.'), 0, 0));
            polled = listenAlong(root, path, listener) || polled;
        }
    }
    return polled;
}

/// @brief The state_record tool.
void record(const ToolCall &call)
{
    const QJsonObject args = call.arguments();
    QString error;
    const std::shared_ptr<Recording> rec = parseRecording(args, &error);
    if (!rec) {
        call.fail(error);
        return;
    }
    const int duration = qBound(
            1, args.value(QStringLiteral("durationMs")).toInt(kDefaultDurationMs), kMaxDurationMs);
    const int interval = args.value(QStringLiteral("intervalMs")).toInt(0);
    rec->clock.start();
    rec->read();

    // On each change along a path, where every step has a change signal; else, or with
    // intervalMs, by reading at an interval. When an object along a path changes, the paths
    // are listened to afresh, so the new object's changes are heard (design 0092).
    auto *poll = new QTimer(call.context());
    const auto startPolling = [poll, interval] {
        if (!poll->isActive())
            poll->start(interval > 0 ? interval : kPollMs);
    };
    const auto listening = std::make_shared<ChangeListener *>(nullptr);
    auto *listener = new ChangeListener([rec] { rec->read(); },
                                        [rec, listening, startPolling] {
                                            if (*listening && listenForChanges(*rec, *listening))
                                                startPolling();
                                        },
                                        call.context());
    *listening = listener;
    QObject::connect(poll, &QTimer::timeout, listener, &ChangeListener::changed);
    if (interval > 0 || listenForChanges(*rec, listener))
        startPolling();
    QTimer::singleShot(duration, call.context(), [call, rec, listener, duration] {
        listener->disconnect();
        rec->read();
        QStringList found;
        QJsonArray series;
        for (const Series &s : std::as_const(rec->series))
            series.append(summarise(s, &found));
        const QString message = found.isEmpty()
                ? QStringLiteral("No hitch or jump in %1 ms.").arg(duration)
                : QStringLiteral("In %1 ms: %2. A hitch is an interval over %3 times the "
                                 "median, a jump a step over %4 times the median step.")
                          .arg(duration)
                          .arg(found.join(QStringLiteral("; ")))
                          .arg(kHitchFactor)
                          .arg(kJumpFactor);
        call.finish(ToolResult::structured({ { QStringLiteral("durationMs"), duration },
                                             { QStringLiteral("series"), series } })
                            .setMessage(message));
    });
}

} // namespace

void installStateRecord(Server &server)
{
    ToolDefinition def;
    def.name = QStringLiteral("state_record");
    def.title = QStringLiteral("Record changes over time");
    def.description = QStringLiteral(
            "Watch property paths for a while: how they changed, hitches (late changes) and "
            "jumps (big steps) first. For stutter and animations.");
    def.inputSchema = Schema::object(
            {
                    { QStringLiteral("objects"),
                      Schema::property(JsonType::Object,
                                       QStringLiteral("Names for object specs.")) },
                    { QStringLiteral("series"),
                      Schema::arrayProperty(Schema::property(JsonType::String, QString()),
                                            QStringLiteral("Paths, e.g. 'item.x'.")) },
                    { QStringLiteral("join"),
                      Schema::arrayProperty(
                              Schema::arrayProperty(Schema::property(JsonType::String, QString()),
                                                    QString()),
                              QStringLiteral("Paths measured as one distance.")) },
                    { QStringLiteral("durationMs"),
                      Schema::property(JsonType::Integer, QStringLiteral("How long.")) },
                    { QStringLiteral("intervalMs"),
                      Schema::property(JsonType::Integer,
                                       QStringLiteral("Sample at this interval.")) },
            },
            { QStringLiteral("objects") });
    def.annotations = QJsonObject{ { QStringLiteral("readOnlyHint"), true } };
    server.addAsyncTool(def, record);
}

} // namespace Sonde

#include "staterecord.moc"
