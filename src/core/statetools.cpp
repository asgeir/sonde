/// @file statetools.cpp
/// @brief state_wait, state_snapshot and state_diff: waiting for and comparing application
///        state; app_info and app_status.

#include "extravalues_p.h"
#include "eventfilters_p.h"
#include "jsvalues_p.h"
#include "freeze_p.h"
#include "instance_p.h"
#include "inputchanges_p.h"
#include "objectspec_p.h"
#include "marks_p.h"
#include "server_p.h"
#include "standin_p.h"
#include "staterecord_p.h"
#include "threadport_p.h"

#include <sonde/instance.h>
#include <sonde/introspectiontools.h>
#include <sonde/objecttree.h>
#include <sonde/schema.h>
#include <sonde/version.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDeadlineTimer>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QMap>
#include <QtCore/QMetaProperty>
#include <QtCore/QPointer>
#include <QtCore/QSet>
#include <QtCore/QTimer>

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>

#if defined(Q_OS_WIN)
#  include <qt_windows.h>
#else
#  include <dlfcn.h>
#endif

namespace Sonde {

using namespace ObjectTree;

namespace {

/// @brief How often state_wait checks its condition.
constexpr int kPollMs = 50;
/// @brief Default and longest state_wait timeout.
constexpr int kDefaultTimeoutMs = 5000;
constexpr int kMaxTimeoutMs = 60000; ///< See kDefaultTimeoutMs.
/// @brief Longest settle time of state_wait's "still", as the input tools' settleMs.
constexpr int kMaxSettleMs = 10000;
/// @brief Most snapshots kept; the oldest goes when another is taken.
constexpr qsizetype kMaxSnapshots = 5;
/// @brief Default and largest number of objects in a snapshot.
constexpr int kDefaultSnapshotObjects = 2000;
constexpr int kMaxSnapshotObjects = 10000; ///< See kDefaultSnapshotObjects.
/// @brief Longest property value kept in a snapshot, as JSON text.
constexpr qsizetype kMaxValueText = 200;
/// @brief Default and largest number of changes state_diff lists.
constexpr int kDefaultChanges = 200;
constexpr int kMaxChanges = 2000; ///< See kDefaultChanges.

// --- state_wait --------------------------------------------------------------

/// @brief What state_wait waits for.
struct Condition
{
    /// @brief A property value, an object appearing, or an object going.
    enum class Kind { Property, Exists, Gone };
    Kind kind = Kind::Property; ///< Which kind of condition.
    QString spec; ///< The object (to read, or to find).
    QByteArray property; ///< Property to read (Kind::Property).
    QString test; ///< "equals", "notEquals", "contains" or "" (true-ish).
    QJsonValue expected; ///< The value the test compares with.
};

/// @brief Whether @p v counts as true: true, non-zero, or a non-empty string, array or object.
bool truthy(const QJsonValue &v)
{
    switch (v.type()) {
    case QJsonValue::Bool:
        return v.toBool();
    case QJsonValue::Double:
        return v.toDouble() != 0;
    case QJsonValue::String:
        return !v.toString().isEmpty();
    case QJsonValue::Array:
        return !v.toArray().isEmpty();
    case QJsonValue::Object:
        return !v.toObject().isEmpty();
    default:
        return false;
    }
}

/// @brief Whether @p value passes @p c's test.
bool passes(const Condition &c, const QJsonValue &value)
{
    if (c.test == QLatin1StringView("equals"))
        return value == c.expected;
    if (c.test == QLatin1StringView("notEquals"))
        return value != c.expected;
    if (c.test == QLatin1StringView("contains")) {
        if (value.isArray())
            return value.toArray().contains(c.expected);
        return value.toVariant().toString().contains(c.expected.toVariant().toString());
    }
    return truthy(value);
}

/// @brief Parses state_wait's arguments. @return The condition, or std::nullopt with @p error set.
std::optional<Condition> parseCondition(const QJsonObject &args, QString *error)
{
    Condition c;
    const int given = static_cast<int>(args.contains(QStringLiteral("property")))
            + static_cast<int>(args.contains(QStringLiteral("exists")))
            + static_cast<int>(args.contains(QStringLiteral("gone")));
    if (given != 1) {
        *error = QStringLiteral(
                "Give exactly one of: object + property (with equals, notEquals or contains, or "
                "none "
                "to wait until it is true), exists (an object spec), or gone (an object spec)");
        return std::nullopt;
    }
    if (args.contains(QStringLiteral("exists")) || args.contains(QStringLiteral("gone"))) {
        const bool exists = args.contains(QStringLiteral("exists"));
        c.kind = exists ? Condition::Kind::Exists : Condition::Kind::Gone;
        c.spec = args.value(exists ? QStringLiteral("exists") : QStringLiteral("gone")).toString();
    } else {
        c.spec = args.value(QStringLiteral("object")).toString();
        c.property = args.value(QStringLiteral("property")).toString().toLatin1();
        if (c.spec.isEmpty()) {
            *error = QStringLiteral("'property' needs 'object'");
            return std::nullopt;
        }
    }
    // A spec that can't match anything would make "gone" true at once (design 0092).
    if (const QString why = specError(c.spec); !why.isEmpty()) {
        *error = why;
        return std::nullopt;
    }
    if (c.kind != Condition::Kind::Property)
        return c;
    for (const char *test : { "equals", "notEquals", "contains" }) {
        if (args.contains(QLatin1StringView(test))) {
            if (!c.test.isEmpty()) {
                *error = QStringLiteral("Give at most one of equals, notEquals and contains");
                return std::nullopt;
            }
            c.test = QString::fromLatin1(test);
            c.expected = args.value(QLatin1StringView(test));
        }
    }
    return c;
}

/// @brief One check of @p c. @return Whether it holds; @p state describes what was seen,
///        and @p error is set if the condition can never hold (an object without the property).
bool check(const Condition &c, QString *state, QJsonValue *value, QString *error)
{
    const QObject *o = find(c.spec).value_or(nullptr);
    if (c.kind == Condition::Kind::Exists) {
        *state = o ? describe(o) : QStringLiteral("not found yet");
        return o != nullptr;
    }
    if (c.kind == Condition::Kind::Gone) {
        *state = o ? describe(o) + QStringLiteral(" still exists") : QStringLiteral("gone");
        return o == nullptr;
    }
    if (!o) {
        *state = QStringLiteral("%1 not found yet").arg(c.spec);
        return false;
    }
    if (const QString thread = threadOf(o); !thread.isEmpty()) {
        // Read from here, it would race with its own thread (design 0059).
        *error = QStringLiteral("%1 lives on %2, so state_wait can't read its properties; "
                                "watch a signal of it with signal_watch and event_wait instead")
                         .arg(describeBrief(o),
                              thread == QStringLiteral("an unnamed thread")
                                      ? thread
                                      : QStringLiteral("thread ") + thread);
        return false;
    }
    if (o->metaObject()->indexOfProperty(c.property.constData()) < 0
        && !o->dynamicPropertyNames().contains(c.property)) {
        *error = QStringLiteral("%1 has no property '%2'")
                         .arg(describe(o), QString::fromLatin1(c.property));
        return false;
    }
    *value = variantToJson(o->property(c.property.constData()));
    *state = QStringLiteral("%1 %2 = %3")
                     .arg(describeBrief(o), QString::fromLatin1(c.property), jsonText(*value));
    return passes(c, *value);
}

/// @brief How state_wait's "still" waits (design 0179): set by the GUI module.
Detail::StillWait &stillWait()
{
    static Detail::StillWait wait;
    return wait;
}

/// @brief state_wait with "still": until the input the application receives has settled
///        (design 0179).
void waitUntilStill(const ToolCall &call)
{
    const QJsonObject &args = call.arguments();
    for (const char *other :
         { "object", "property", "exists", "gone", "equals", "notEquals", "contains" }) {
        if (args.contains(QLatin1StringView(other))) {
            call.fail(QStringLiteral("'still' waits for no condition: give it alone, with "
                                     "settleMs or timeoutMs, not '%1'")
                              .arg(QLatin1StringView(other)));
            return;
        }
    }
    const int settle = qBound(
            0, args.value(QStringLiteral("settleMs")).toInt(Detail::kInputSettleMs), kMaxSettleMs);
    const int timeout = qBound(0, args.value(QStringLiteral("timeoutMs")).toInt(kDefaultTimeoutMs),
                               kMaxTimeoutMs);
    if (stillWait()) {
        stillWait()(call, settle, timeout);
        return;
    }
    // No GUI: nothing delivers input.
    QTimer::singleShot(settle, call.context(), [call, settle] {
        call.finish(ToolResult::structured({ { QStringLiteral("met"), true },
                                             { QStringLiteral("waitedMs"), settle },
                                             { QStringLiteral("received"), QJsonArray() } })
                            .setMessage(QStringLiteral("No input arrived; still after %1 ms.")
                                                .arg(settle)));
    });
}

/// @brief The state_wait tool.
void waitUntil(const ToolCall &call)
{
    if (call.arguments().value(QStringLiteral("still")).toBool()) {
        waitUntilStill(call);
        return;
    }
    QString error;
    const auto condition = parseCondition(call.arguments(), &error);
    if (!condition) {
        call.fail(error);
        return;
    }
    const int timeout =
            qBound(0, call.arguments().value(QStringLiteral("timeoutMs")).toInt(kDefaultTimeoutMs),
                   kMaxTimeoutMs);
    const auto elapsed = std::make_shared<QElapsedTimer>();
    elapsed->start();

    // Returns true once the call is finished.
    const auto attempt = [call, condition, timeout, elapsed]() -> bool {
        QString state;
        QString fatal;
        QJsonValue value;
        const bool met = check(*condition, &state, &value, &fatal);
        if (!fatal.isEmpty()) {
            call.fail(fatal);
            return true;
        }
        const qint64 waited = elapsed->elapsed();
        if (!met && waited < timeout)
            return false;
        QJsonObject result{ { QStringLiteral("met"), met },
                            { QStringLiteral("waitedMs"), waited },
                            { QStringLiteral("state"), state } };
        if (condition->kind == Condition::Kind::Property)
            result.insert(QStringLiteral("value"), value);
        call.finish(ToolResult::structured(result).setMessage(
                met ? QStringLiteral("Condition met after %1 ms.").arg(waited)
                    : QStringLiteral("Timed out after %1 ms.").arg(waited)));
        return true;
    };
    if (attempt())
        return;
    auto *timer = new QTimer(call.context());
    QObject::connect(timer, &QTimer::timeout, timer, [timer, attempt] {
        if (attempt())
            timer->stop();
    });
    timer->start(kPollMs);
}

// --- state_snapshot / state_diff -----------------------------------------------

} // namespace

namespace Detail {

/// @brief Which properties a snapshot reads.
enum class SnapshotProperties {
    All, ///< Every readable property: state_snapshot's.
    /// Only those Qt's classes and QML declare: an input's, whose walk runs no getter of the
    /// application's own (design 0133).
    QtAndQml,
};

/// @brief A property's value in a snapshot: its text, or for an input's walk (design 0138,
///        D1) the value as read, turned into text only if it changed.
struct Value
{
    QVariant raw; ///< The value as read, kept only when it holds no pointer; else invalid.
    QString text; ///< Compact JSON text; empty while raw stands for it.
};

/// @brief One object in a snapshot.
struct ObjectState
{
    QString description; ///< describeBrief() when the snapshot was taken.
    QByteArray
            className; ///< Class, so a new object at a freed address isn't taken for the old one.
    QMap<QString, Value> values; ///< By property name.
    QString parent; ///< The id of the object it was reached from; empty for a root.
    QString userProperty; ///< The name of its class's user property, if it has one (0130).
};

/// @brief A snapshot: objects by id, in tree order.
struct Snapshot
{
    QString name; ///< "s1", "s2", ...
    QString root; ///< The "root" spec it started from (empty: the whole tree).
    QList<QPointer<QObject>> start; ///< Or the objects it started from (an input's, 0130).
    int maxObjects = kDefaultSnapshotObjects; ///< The object limit it was taken with.
    /// Which properties it read; a later walk to compare with reads the same (design 0133).
    SnapshotProperties properties = SnapshotProperties::All;
    QHash<QString, ObjectState> objects; ///< By idFor().
    QStringList order; ///< Ids in tree order.
    bool truncated = false; ///< Whether the object limit was reached.
    /// An input's walk (design 0137): it went below no hidden object and left out QActions.
    bool shownOnly = false;
    QSet<QString> stoppedAt; ///< With shownOnly: the hidden objects it didn't go below.
    bool overBudget = false; ///< Whether it stopped at its deadline (design 0138, D2).
    /// The stand-ins of port objects it read, by id: read again on their threads (0165).
    QList<std::pair<QString, QPointer<QObject>>> ported;
};

} // namespace Detail

namespace {

using Detail::ObjectState;
using Detail::Snapshot;
using Detail::SnapshotProperties;

/// @brief Whether @p p changes just because time passes, so a diff would always report it.
bool changesWithTime(const QMetaProperty &p)
{
    // (declaring class, property): QTimer::remainingTime counts down while the timer runs.
    static const std::array<std::pair<QLatin1StringView, QLatin1StringView>, 1> kClock{ {
            { QLatin1StringView("QTimer"), QLatin1StringView("remainingTime") },
    } };
    const QLatin1StringView cls(p.enclosingMetaObject()->className());
    const QLatin1StringView name(p.name());
    return std::any_of(kClock.begin(), kClock.end(),
                       [&](const auto &c) { return c.first == cls && c.second == name; });
}

/// @brief The file name of the module (library or executable) that holds @p address, or
///        empty if none does, as for a metaobject built at run time.
QString moduleOf(const void *address)
{
#if defined(Q_OS_WIN)
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                                    | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            static_cast<LPCWSTR>(address), &module)) {
        return { };
    }
    std::array<wchar_t, 1024> path{ };
    const DWORD n = GetModuleFileNameW(module, path.data(), DWORD(path.size()));
    return QFileInfo(QString::fromWCharArray(path.data(), int(n))).fileName();
#else
    Dl_info info{ };
    if (dladdr(address, &info) == 0 || info.dli_fname == nullptr)
        return { };
    return QFileInfo(QString::fromLocal8Bit(info.dli_fname)).fileName();
#endif
}

/// @brief Whether a module's file name is one of Qt's libraries: libQt6Core.so.6,
///        Qt6Core.dll, or a framework's QtCore.
bool isQtModule(const QString &file)
{
    return file.startsWith(QLatin1StringView("libQt")) || file.startsWith(QLatin1StringView("Qt"));
}

/// @brief Whether @p mo is a type the QML engine built for a QML file or an inline
///        component, whose own properties the engine stores (design 0133).
bool builtByQml(const QMetaObject *mo)
{
    const char *name = mo->className();
    return std::strstr(name, "_QMLTYPE_") != nullptr || std::strstr(name, "_QML_") != nullptr;
}

/// @brief Whether an input's walk may read the properties @p mo declares: Qt's own classes
///        and QML's, not the application's or another library's, whose getters may not
///        expect to be read at any time (design 0133). On the GUI thread only.
bool readByInputs(const QMetaObject *mo)
{
    static QHash<const QMetaObject *, bool> known;
    if (const auto it = known.constFind(mo); it != known.constEnd())
        return it.value();
    bool qt = builtByQml(mo);
    if (!qt) {
        // Where Qt is a shared library, the module says; where it is linked in statically,
        // the class name: Q and a capital, outside any namespace.
        static const bool sharedQt = isQtModule(moduleOf(&QObject::staticMetaObject));
        if (sharedQt) {
            qt = isQtModule(moduleOf(mo));
        } else {
            const char *name = mo->className();
            qt = name[0] == 'Q' && name[1] >= 'A' && name[1] <= 'Z'
                    && std::strstr(name, "::") == nullptr;
        }
    }
    known.insert(mo, qt);
    return qt;
}

/// @brief @p v as compact JSON text, cut to kMaxValueText.
QString textOf(const QVariant &v)
{
    QString text = jsonText(variantToJson(v));
    if (text.size() > kMaxValueText)
        text = text.left(kMaxValueText - 3) + QStringLiteral("...");
    return text;
}

/// @brief Whether @p v may be kept as read and turned into text later, after an input
///        (design 0138, D1): one of Qt's own value types, or an enumeration, that can be
///        compared and holds no pointer to what the input may delete.
bool keepsAsRead(const QVariant &v)
{
    const QMetaType mt = v.metaType();
    if (!mt.isValid() || !mt.isEqualityComparable())
        return false;
    constexpr QMetaType::TypeFlags kPointers = QMetaType::IsPointer | QMetaType::PointerToQObject
            | QMetaType::PointerToGadget | QMetaType::SharedPointerToQObject
            | QMetaType::WeakPointerToQObject | QMetaType::TrackingPointerToQObject;
    if (mt.flags() & kPointers)
        return false;
    if (mt.flags() & QMetaType::IsEnumeration)
        return true;
    switch (mt.id()) {
    case QMetaType::QVariant:
    case QMetaType::QVariantList:
    case QMetaType::QVariantMap:
    case QMetaType::QVariantHash:
    case QMetaType::QVariantPair:
    case QMetaType::QModelIndex:
    case QMetaType::QPersistentModelIndex:
    case QMetaType::Nullptr:
        return false;
    default:
        return mt.id() < QMetaType::User;
    }
}

/// @brief The text of @p v, made now if it was kept as read.
QString textOf(const Detail::Value &v)
{
    return v.text.isEmpty() ? textOf(v.raw) : v.text;
}

/// @brief Whether @p a and @p b are the same value: as read when both were kept so and are
///        equal, else by their text, which also settles what a QVariant calls unequal but
///        reads the same, such as NaN.
bool sameValue(const Detail::Value &a, const Detail::Value &b)
{
    if (a.raw.isValid() && b.raw.isValid() && a.raw.metaType() == b.raw.metaType()
        && a.raw == b.raw) {
        return true;
    }
    return textOf(a) == textOf(b);
}

/// @brief Where values that aren't properties come from; see Detail::setExtraValues().
Detail::ExtraValues &extraValues()
{
    static Detail::ExtraValues values;
    return values;
}

/// @brief The readable properties of @p o, with what it shows that isn't one, leaving out those that change with time alone,
/// and with SnapshotProperties::QtAndQml those an input doesn't read (design 0133). None for
/// an object of another thread, whose properties are its thread's to read (design 0059). With
/// @p asRead, values keepsAsRead() allows are kept as read (design 0138, D1).
QMap<QString, Detail::Value> propertyValues(const QObject *o, SnapshotProperties which,
                                            bool asRead = false)
{
    QMap<QString, Detail::Value> values;
    if (!threadOf(o).isEmpty())
        return values;
    const auto record = [&](const QString &name, QVariant v) {
        Detail::Value value;
        if (asRead && keepsAsRead(v)) {
            value.raw = std::move(v);
        } else {
            value.text = textOf(v);
        }
        values.insert(name, value);
    };
    if (qobject_cast<const Detail::StandIn *>(o)) {
        // Its own values, not QObject's (design 0165). After an input, a port's objects are
        // compared on its surface's thread (design 0158), not here.
        if (which == SnapshotProperties::QtAndQml && Detail::portObjectOf(o))
            return values;
        const auto names = o->dynamicPropertyNames();
        for (const QByteArray &name : names) {
            if (!name.startsWith("_q_"))
                record(QString::fromLatin1(name), o->property(name.constData()));
        }
        return values;
    }
    const QMetaObject *mo = o->metaObject();
    for (int i = 0; i < mo->propertyCount(); ++i) {
        const QMetaProperty p = mo->property(i);
        if (!p.isReadable() || changesWithTime(p))
            continue;
        if (which == SnapshotProperties::QtAndQml && !readByInputs(p.enclosingMetaObject()))
            continue;
        record(QString::fromLatin1(p.name()), JsValues::readProperty(o, p));
    }
    if (const Detail::ExtraValues &extra = extraValues()) {
        for (const auto &[name, text] : extra(o))
            values.insert(name, { { }, textOf(text) });
    }
    return values;
}

/// @brief Whether @p o comes and goes on its own, so a diff would always report it: Qt's
///        private object behind QTimer::singleShot().
bool comesAndGoes(const QObject *o)
{
    return qstrcmp(o->metaObject()->className(), "QSingleShotTimer") == 0;
}

/// @brief Whether an input's walk leaves @p o out (design 0137, D2): a QAction, whose state
///        shows in the widgets that show it.
bool leftOutOfInputs(const QObject *o)
{
    return o->inherits("QAction");
}

/// @brief Whether @p o says it is hidden: a widget, item or window whose `visible` is false.
///        An input's walk compares it, but goes no further (design 0137, D1). A `visible`
///        the application's own C++ class declares isn't read, as its others aren't (0133).
bool isHidden(const QObject *o)
{
    const QMetaObject *mo = o->metaObject();
    const int i = mo->indexOfProperty("visible"); // none: a stand-in's is dynamic
    if (i >= 0 && !readByInputs(mo->property(i).enclosingMetaObject()))
        return false;
    const QVariant visible = o->property("visible");
    return visible.isValid() && !visible.toBool();
}

/// @brief Takes a snapshot of the objects under @p start (breadth-first, hidden ones included),
///        reading the properties @p which says. With @p shownOnly, as an input's (design
///        0137): no QActions, nothing below a hidden object or one in @p stopAt, and values
///        kept as read (0138). It stops, overBudget, when @p deadline passes (0138).
Snapshot takeSnapshot(const QObjectList &start, int maxObjects,
                      SnapshotProperties which = SnapshotProperties::All, bool shownOnly = false,
                      const QSet<QString> &stopAt = { },
                      QDeadlineTimer deadline = QDeadlineTimer(QDeadlineTimer::Forever))
{
    Snapshot s;
    s.properties = which;
    s.shownOnly = shownOnly;
    QSet<const QObject *> seen;
    QList<std::pair<QObject *, QString>> queue; // each object, and the id of its parent
    for (QObject *o : start)
        queue.append({ o, QString() });
    for (qsizetype i = 0; i < queue.size(); ++i) {
        QObject *o = queue.at(i).first;
        if (seen.contains(o) || comesAndGoes(o) || (shownOnly && leftOutOfInputs(o)))
            continue;
        if (s.order.size() >= maxObjects) {
            s.truncated = true;
            break;
        }
        if (deadline.hasExpired()) {
            s.overBudget = true;
            break;
        }
        seen.insert(o);
        const QString id = idFor(o);
        s.order << id;
        s.objects.insert(id,
                         { describeBrief(o), o->metaObject()->className(),
                           propertyValues(o, which, shownOnly), queue.at(i).second,
                           QString::fromLatin1(o->metaObject()->userProperty().name()) });
        if (which == SnapshotProperties::All && Detail::portObjectOf(o))
            s.ported.append({ id, o });
        if (shownOnly && (isHidden(o) || stopAt.contains(id))) {
            s.stoppedAt.insert(id);
            continue;
        }
        for (QObject *child : children(o))
            queue.append({ child, id });
    }
    return s;
}

/// @brief Whether an object of @p s is below one of @p stops, by the parents it was reached
///        through.
bool isBelow(const Snapshot &s, const QString &id, const QSet<QString> &stops)
{
    for (QString p = s.objects.value(id).parent; !p.isEmpty(); p = s.objects.value(p).parent) {
        if (stops.contains(p))
            return true;
    }
    return false;
}

/// @brief Walks again from @p start as @p before was walked, to compare with it. For an
///        input's (design 0137), the walk stops where @p before stopped too; @p compared is
///        then @p before without what is below an object the input hid, which the walk
///        stopped at, so that it isn't listed as gone. Else @p compared is @p before. It
///        stops, overBudget, when @p deadline passes.
Snapshot walkAgain(const Snapshot &before, const QObjectList &start, Snapshot *compared,
                   QDeadlineTimer deadline = QDeadlineTimer(QDeadlineTimer::Forever))
{
    Snapshot now = takeSnapshot(start, before.maxObjects, before.properties, before.shownOnly,
                                before.stoppedAt, deadline);
    *compared = before;
    if (before.shownOnly) {
        const QSet<QString> hid = now.stoppedAt - before.stoppedAt;
        compared->order.removeIf([&](const QString &id) {
            if (!isBelow(before, id, hid))
                return false;
            compared->objects.remove(id);
            return true;
        });
    }
    return now;
}

/// @brief The state before the last input, snapshot "input" (design 0130), kept apart from
///        the ones state_snapshot takes. Only on the GUI thread.
Snapshot &inputSnapshot()
{
    static Snapshot input;
    return input;
}

/// @brief The snapshots, oldest first, shared by the two tools.
struct Snapshots
{
    QList<Snapshot> list; ///< At most kMaxSnapshots.
    int next = 1; ///< Number of the next snapshot.

    /// @brief The snapshot called @p name, or nullptr.
    const Snapshot *byName(const QString &name) const
    {
        for (const Snapshot &s : list) {
            if (s.name == name)
                return &s;
        }
        const Snapshot &input = inputSnapshot();
        return !input.name.isEmpty() && input.name == name ? &input : nullptr;
    }

    /// @brief The names of the snapshots kept, for error messages.
    QString names() const
    {
        QStringList n;
        for (const Snapshot &s : list)
            n << s.name;
        if (!inputSnapshot().name.isEmpty())
            n << inputSnapshot().name;
        return n.isEmpty() ? QStringLiteral("none") : n.join(QStringLiteral(", "));
    }
};

/// @brief The objects a snapshot starts from: the object @p root names, or the roots of the tree.
std::optional<QObjectList> snapshotStart(const QString &root, QString *error)
{
    if (root.isEmpty())
        return roots();
    const auto o = find(root);
    if (!o) {
        *error = o.error().message;
        return std::nullopt;
    }
    return QObjectList{ *o };
}

/// @brief The objects @p s started from that still exist.
QObjectList startObjects(const Snapshot &s)
{
    QObjectList objects;
    for (const QPointer<QObject> &o : s.start) {
        if (o)
            objects << o.data();
    }
    return objects;
}

/// @brief " Thread T didn't pump …" for the threads in @p late, whose port objects a
///        snapshot or diff took as last read (design 0165); or "".
QString lateNote(const QStringList &late)
{
    if (late.isEmpty())
        return { };
    return QStringLiteral(" Thread %1 didn't pump within the response time: its port objects "
                          "are as last read.")
            .arg(late.join(QStringLiteral(", ")));
}

/// @brief Keeps snapshot @p s, taken from @p root, among @p snapshots, and says so; @p late
///        names the threads whose port objects it has as last read.
ToolResult keepSnapshot(Snapshots *snapshots, Snapshot s, const QString &root,
                        const QStringList &late)
{
    const QString name = QStringLiteral("s%1").arg(snapshots->next++);
    s.name = name;
    s.root = root;
    qsizetype values = 0;
    for (const ObjectState &o : std::as_const(s.objects))
        values += o.values.size();
    QString text =
            QStringLiteral("Compare with state_diff {\"from\": \"%1\"} after acting.").arg(name);
    if (s.truncated) {
        text += QStringLiteral(" Stopped at %1 objects; use 'root' to narrow it.")
                        .arg(s.maxObjects);
    }
    text += lateNote(late);
    const QJsonObject result{ { QStringLiteral("snapshot"), name },
                              { QStringLiteral("objects"), s.order.size() },
                              { QStringLiteral("values"), values },
                              { QStringLiteral("truncated"), s.truncated } };
    snapshots->list << std::move(s);
    if (snapshots->list.size() > kMaxSnapshots)
        snapshots->list.removeFirst();
    return ToolResult::structured(result).setMessage(text);
}

/// @brief The state_snapshot tool: walks, then reads the port objects it met on their
///        threads (design 0165), as object_inspect does (0062), and keeps it.
void stateSnapshot(const std::shared_ptr<Snapshots> &snapshots, const ToolCall &call,
                   const Server &server)
{
    const QJsonObject args = call.arguments();
    QString error;
    const QString root = args.value(QStringLiteral("root")).toString();
    const auto start = snapshotStart(root, &error);
    if (!start) {
        call.finish(ToolResult::error(error));
        return;
    }
    const int maxObjects =
            qBound(1, args.value(QStringLiteral("maxObjects")).toInt(kDefaultSnapshotObjects),
                   kMaxSnapshotObjects);
    const auto s = std::make_shared<Snapshot>(takeSnapshot(*start, maxObjects));
    s->maxObjects = maxObjects;
    QList<QPointer<QObject>> ported;
    for (const auto &entry : std::as_const(s->ported))
        ported << entry.second;
    Detail::readPortObjects(
            ported, server, call.context(), [snapshots, s, root, call](const QStringList &late) {
                for (const auto &[id, o] : std::as_const(s->ported)) {
                    const auto at = s->objects.find(id);
                    if (o && at != s->objects.end())
                        at->values = propertyValues(o, s->properties);
                }
                call.finish(keepSnapshot(snapshots.get(), std::move(*s), root, late));
            });
}

/// @brief Whether the object @p id is in @p from and @p to as the same object.
bool inBoth(const Snapshot &from, const Snapshot &to, const QString &id)
{
    const auto before = from.objects.constFind(id);
    const auto after = to.objects.constFind(id);
    return before != from.objects.cend() && after != to.objects.cend()
            && before->className == after->className;
}

/// @brief The outermost of @p id's ancestors in @p in for which @p folds holds all the way
///        up from @p id, or @p id itself if its parent doesn't.
template <typename Folds>
QString outermost(const Snapshot &in, QString id, Folds folds)
{
    for (QString parent = in.objects.value(id).parent; !parent.isEmpty() && folds(parent);
         parent = in.objects.value(parent).parent) {
        id = parent;
    }
    return id;
}

/// @brief " (and 3 objects in it)" for @p n objects folded into a line, or "".
QString foldedNote(int n, const char *what)
{
    return n == 0 ? QString()
                  : QStringLiteral(", with %1 %2 in it").arg(n).arg(QLatin1StringView(what));
}

/// @brief How many objects of @p in for which @p folds holds are inside an outer one it
///        holds for too, by the id of that outer one.
template <typename Folds>
QHash<QString, int> foldedInside(const Snapshot &in, Folds folds)
{
    QHash<QString, int> inside;
    for (const QString &id : in.order) {
        if (!folds(id))
            continue;
        if (const QString top = outermost(in, id, folds); top != id)
            inside.insert(top, inside.value(top) + 1);
    }
    return inside;
}

/// @brief A changed value: (before, after).
using Change = std::pair<QString, QString>;
/// @brief Changed values by object id, then by property.
using Changes = QHash<QString, QHash<QString, Change>>;

/// @brief The values that changed, of the objects in both snapshots, skipping @p ignore.
Changes changedValues(const Snapshot &from, const Snapshot &to, const QSet<QString> &ignore)
{
    Changes changed;
    for (const QString &id : to.order) {
        if (!inBoth(from, to, id))
            continue;
        const ObjectState &before = from.objects.value(id);
        const ObjectState &after = to.objects.value(id);
        QHash<QString, Change> own;
        for (auto it = after.values.cbegin(); it != after.values.cend(); ++it) {
            if (ignore.contains(it.key()))
                continue;
            const auto old = before.values.constFind(it.key());
            if (old == before.values.cend()) {
                own.insert(it.key(), { QString(), textOf(it.value()) });
            } else if (!sameValue(*old, it.value())) {
                own.insert(it.key(), { textOf(*old), textOf(it.value()) });
            }
        }
        if (!own.isEmpty())
            changed.insert(id, own);
    }
    return changed;
}

/// @brief The changes folded into an outer object that made the same change: how many each
///        outer object stands for, by property (@p inside), and which were folded (@p folded).
void foldChanges(const Snapshot &to, const Changes &changed,
                 QHash<QString, QHash<QString, int>> *inside,
                 QSet<std::pair<QString, QString>> *folded)
{
    for (auto own = changed.cbegin(); own != changed.cend(); ++own) {
        for (auto it = own->cbegin(); it != own->cend(); ++it) {
            const QString top = outermost(to, own.key(), [&](const QString &parent) {
                const auto theirs = changed.constFind(parent);
                return theirs != changed.cend() && theirs->contains(it.key())
                        && theirs->value(it.key()) == it.value();
            });
            if (top == own.key())
                continue;
            QHash<QString, int> counts = inside->value(top);
            counts.insert(it.key(), counts.value(it.key()) + 1);
            inside->insert(top, counts);
            folded->insert({ own.key(), it.key() });
        }
    }
}

/// @brief One line of a diff.
struct DiffEntry
{
    QChar kind; ///< '+', '-' or '~'.
    QString id; ///< The object's id.
    QString property; ///< For '~': the property that changed.
    QString line; ///< The line as state_diff gives it.
    int inside = 0; ///< For '+' and '-': how many objects in it are folded into its line.
};

/// @brief The "+", "-" and "~" lines from @p from to @p to, skipping the properties in
///        @p ignore. What an object shares with its parent is folded into the parent's line:
///        objects new or gone with it, and the same change of the same property, such as
///        isActiveWindow on every widget of a window that lost activation.
/// @return How many changes, folded ones included.
int diffEntries(const Snapshot &from, const Snapshot &to, const QSet<QString> &ignore,
                QList<DiffEntry> *lines)
{
    const auto isNew = [&](const QString &id) { return !inBoth(from, to, id); };
    const auto isGone = [&](const QString &id) { return !inBoth(from, to, id); };
    const QHash<QString, int> newInside = foldedInside(to, isNew);
    const QHash<QString, int> goneInside = foldedInside(from, isGone);
    const Changes changed = changedValues(from, to, ignore);
    QHash<QString, QHash<QString, int>> changedInside;
    QSet<std::pair<QString, QString>> folded;
    foldChanges(to, changed, &changedInside, &folded);

    int changes = 0;
    for (const QString &id : to.order) {
        if (isNew(id)) {
            ++changes;
            if (outermost(to, id, isNew) == id) {
                lines->append({ u'+', id, QString(),
                                QStringLiteral("+ %1 (new%2)")
                                        .arg(to.objects.value(id).description,
                                             foldedNote(newInside.value(id), "more objects")),
                                newInside.value(id) });
            }
            continue;
        }
        const QHash<QString, Change> own = changed.value(id);
        // By name: a QHash's order changes from run to run.
        QStringList names = own.keys();
        names.sort();
        for (const QString &name : std::as_const(names)) {
            ++changes;
            if (folded.contains({ id, name }))
                continue;
            const Change c = own.value(name);
            const int inside = changedInside.value(id).value(name);
            lines->append(
                    { u'~', id, name,
                      QStringLiteral("~ %1: %2 %3 -> %4%5")
                              .arg(to.objects.value(id).description, name, c.first, c.second,
                                   inside == 0 ? QString()
                                               : QStringLiteral(" (the same in %1 objects in it)")
                                                         .arg(inside)) });
        }
    }
    for (const QString &id : from.order) {
        if (!isGone(id))
            continue;
        ++changes;
        if (outermost(from, id, isGone) == id) {
            lines->append({ u'-', id, QString(),
                            QStringLiteral("- %1 (gone%2)")
                                    .arg(from.objects.value(id).description,
                                         foldedNote(goneInside.value(id), "more objects")),
                            goneInside.value(id) });
        }
    }
    return changes;
}

/// @brief diffEntries() as state_diff's lines.
int diffLines(const Snapshot &from, const Snapshot &to, const QSet<QString> &ignore,
              QStringList *lines)
{
    QList<DiffEntry> entries;
    const int changes = diffEntries(from, to, ignore, &entries);
    for (const DiffEntry &e : std::as_const(entries))
        *lines << e.line;
    return changes;
}

/// @brief The snapshot named by the argument @p key, with an error listing the kept ones if there is none.
const Snapshot *namedSnapshot(const Snapshots *snapshots, const QJsonObject &args,
                              const QString &key, QString *error)
{
    const QString name = args.value(key).toString();
    const Snapshot *s = snapshots->byName(name);
    if (!s) {
        *error = QStringLiteral("No snapshot '%1'. Snapshots kept: %2")
                         .arg(name, snapshots->names());
    }
    return s;
}

/// @brief The state_diff tool.
ToolResult stateDiff(const Snapshots *snapshots, const QJsonObject &args,
                     const QStringList &late = { })
{
    QString error;
    const Snapshot *from = namedSnapshot(snapshots, args, QStringLiteral("from"), &error);
    if (!from)
        return ToolResult::error(error);
    Snapshot now;
    Snapshot fromCompared; // from, as it is compared with now
    const Snapshot *to = &now;
    if (args.contains(QStringLiteral("to"))) {
        to = namedSnapshot(snapshots, args, QStringLiteral("to"), &error);
        if (!to)
            return ToolResult::error(error);
        if (from->shownOnly != to->shownOnly) {
            // What only one of them read would all look new, gone or changed.
            return ToolResult::error(
                    QStringLiteral("'%1' and '%2' can't be compared: the snapshot before an input "
                                   "leaves out actions, what is inside hidden objects and the "
                                   "application's own properties, which state_snapshot reads. "
                                   "Leave out 'to' to compare '%1' with now")
                            .arg(from->name, to->name));
        }
    } else {
        // Now, from the same place the snapshot started.
        auto start = snapshotStart(from->root, &error);
        if (!from->start.isEmpty()) {
            start = startObjects(*from);
            if (start->isEmpty())
                error = QStringLiteral("its window was closed");
        }
        if (!start || start->isEmpty())
            return ToolResult::error(QStringLiteral("The snapshot's root is gone: %1").arg(error));
        // With the same limit, or every object past the snapshot's limit would look new.
        now = walkAgain(*from, *start, &fromCompared);
        from = &fromCompared;
    }
    QSet<QString> ignore;
    for (const auto &v : args.value(QStringLiteral("ignore")).toArray())
        ignore.insert(v.toString());
    const int maxChanges =
            qBound(1, args.value(QStringLiteral("maxChanges")).toInt(kDefaultChanges), kMaxChanges);

    QStringList lines;
    const int changes = diffLines(*from, *to, ignore, &lines);
    const QString toName = to == &now ? QStringLiteral("now") : to->name;
    QString text = changes == 0
            ? QStringLiteral("No changes from %1 to %2.").arg(from->name, toName)
            : QStringLiteral("%1 change(s) from %2 to %3.").arg(changes).arg(from->name, toName);
    if (lines.size() < changes) {
        text += QStringLiteral(" Listed in %1 lines: what the objects in an object share with "
                               "it is counted on its line; diff with 'root' on it to see them.")
                        .arg(lines.size());
    }
    if (lines.size() > maxChanges) {
        text += QStringLiteral(" %1 more not listed (raise maxChanges, or 'ignore' noisy "
                               "properties).")
                        .arg(lines.size() - maxChanges);
    }
    text += lateNote(late);
    if (from->truncated || to->truncated) {
        text += QStringLiteral(" Snapshots stop at %1 objects, so objects near that limit may "
                               "show as new or gone only because the tree grew or shrank; "
                               "narrow it with 'root'.")
                        .arg(from->maxObjects);
    }
    return ToolResult::structured({ { QStringLiteral("changes"), changes },
                                    { QStringLiteral("changeList"),
                                      QJsonArray::fromStringList(lines.mid(0, maxChanges)) } })
            .setMessage(text);
}

/// @brief Registers app_status, which runs on the sessions' thread.
void installAppStatus(Server &server)
{
    ToolDefinition def;
    def.name = QStringLiteral("app_status");
    def.profile = ToolProfile::Monitor;
    def.title = QStringLiteral("Is the application responding?");
    def.description = QStringLiteral(
            "Whether the main thread is responding; if not, for how long and how many calls "
            "wait for it; the last few blocks. With SONDE_THREADED=1 it answers even while the "
            "main thread is blocked: use it when other tools time out with \"has not "
            "responded\".");
    def.inputSchema = Schema::object({ });
    def.annotations = QJsonObject{ { QStringLiteral("readOnlyHint"), true } };
    ServerPrivate *d = ServerPrivate::get(&server);
    d->addThreadSafeTool(def, [d](const ToolCall &call) { call.finish(d->appStatus()); });
}

/// @brief The endpoints @p server listens on, so a client can tell which copy it reached.
QJsonObject endpointsJson(const Server &server, ToolProfile profile)
{
    // The full listeners as "local" and "http", as before profiles; the others under their
    // profile's name. A session learns only of those that can do no more than it can.
    const auto listeners = [&server](ToolProfile p) {
        QJsonObject endpoints;
        if (server.isListeningLocal(p))
            endpoints.insert(QStringLiteral("local"), server.localServerName(p));
        if (server.isListeningHttp(p))
            endpoints.insert(QStringLiteral("http"), server.httpUrl(p).toString());
        return endpoints;
    };
    QJsonObject endpoints =
            profile == ToolProfile::Full ? listeners(ToolProfile::Full) : QJsonObject();
    for (const ToolProfile p : { ToolProfile::Monitor, ToolProfile::Observe }) {
        if (const QJsonObject those = listeners(p); p <= profile && !those.isEmpty())
            endpoints.insert(toolProfileName(p), those);
    }
    return endpoints;
}

/// @brief The app_info tool, for a session of @p profile: what needs only Qt Core, and what
///        Sonde::Gui adds (design 0156).
ToolResult appInfo(const Server &server, ToolProfile profile)
{
    QJsonObject info{
        { QStringLiteral("applicationName"), QCoreApplication::applicationName() },
        { QStringLiteral("applicationVersion"), QCoreApplication::applicationVersion() },
        { QStringLiteral("organizationName"), QCoreApplication::organizationName() },
        { QStringLiteral("pid"), QCoreApplication::applicationPid() },
        { QStringLiteral("qtVersion"), QString::fromLatin1(qVersion()) },
        { QStringLiteral("arguments"), QJsonArray::fromStringList(QCoreApplication::arguments()) },
        // Which build this is, for telling the copies of several checkouts apart (design 0018).
        { QStringLiteral("executable"), Instance::executablePath() },
        { QStringLiteral("workingDirectory"), QDir::currentPath() },
        { QStringLiteral("instance"), instanceKey() },
        // Which tool names to expect (design 0027): 2 since the 0.5 renames.
        { QStringLiteral("toolCatalogue"), 2 },
        { QStringLiteral("sondeVersion"), QString::fromLatin1(version()) },
        { QStringLiteral("endpoints"), endpointsJson(server, profile) },
        // What this session may do (design 0081).
        { QStringLiteral("profile"), toolProfileName(profile) },
    };
    // The application object's filters see every event of its thread (design 0194).
    if (const QCoreApplication *app = QCoreApplication::instance();
        app && Detail::eventFiltersProblem().isEmpty()) {
        QJsonArray filters;
        int sondes = 0;
        for (const QObject *filter : Detail::eventFiltersOf(app)) {
            if (Detail::isSondesEventFilter(filter)) {
                ++sondes;
                continue;
            }
            filters.append(
                    QJsonObject{ { QStringLiteral("object"), ObjectTree::idFor(filter) },
                                 { QStringLiteral("class"),
                                   QString::fromLatin1(filter->metaObject()->className()) } });
        }
        if (!filters.isEmpty())
            info.insert(QStringLiteral("eventFilters"), filters);
        if (sondes > 0)
            info.insert(QStringLiteral("sondeEventFilters"), sondes);
    }
    if (const auto &more = ServerPrivate::get(&server)->moreAppInfo)
        more(info);
    return ToolResult::structured(info);
}

/// @brief Registers app_stall_arm, which runs on the sessions' thread (design 0016).
void installStallArm(Server &server)
{
    static constexpr int kDefaultThresholdMs = 100;
    static constexpr int kDefaultIntervalMs = 100;
    static constexpr int kDefaultMaxSamples = 50;
    static constexpr int kMaxSamples = 100;
    static constexpr int kDefaultForMs = 10000;
    static constexpr int kMaxForMs = 60000;
    ToolDefinition def;
    def.name = QStringLiteral("app_stall_arm");
    def.profile = ToolProfile::Observe;
    def.title = QStringLiteral("Sample stalls closely");
    def.description = QStringLiteral(
            "Before an action that may freeze the UI: sample stalls often, for a while.");
    def.inputSchema = Schema::object({
            { QStringLiteral("thresholdMs"),
              Schema::property(JsonType::Integer, QStringLiteral("From this long.")) },
            { QStringLiteral("intervalMs"),
              Schema::property(JsonType::Integer, QStringLiteral("Between samples.")) },
            { QStringLiteral("maxSamples"),
              Schema::property(JsonType::Integer,
                               QStringLiteral("Default %1; max %2.")
                                       .arg(kDefaultMaxSamples)
                                       .arg(kMaxSamples)) },
            { QStringLiteral("forMs"),
              Schema::property(JsonType::Integer, QStringLiteral("Default 10000.")) },
            { QStringLiteral("ongoingAfterMs"),
              Schema::property(JsonType::Integer,
                               QStringLiteral("While it lasts, from this. Default 2000.")) },
    });
    ServerPrivate *d = ServerPrivate::get(&server);
    d->addThreadSafeTool(def, [d](const ToolCall &call) {
        const QJsonObject args = call.arguments();
        const auto [samplers, why] = d->stackSamplers();
        if (samplers.empty()) {
            call.fail(QStringLiteral("Stack samples are off: %1.").arg(why));
            return;
        }
        Detail::StackSampler::Settings settings;
        settings.threshold = std::chrono::milliseconds(
                qBound(10, args.value(QStringLiteral("thresholdMs")).toInt(kDefaultThresholdMs),
                       kMaxForMs));
        settings.interval = std::chrono::milliseconds(qBound(
                10, args.value(QStringLiteral("intervalMs")).toInt(kDefaultIntervalMs), kMaxForMs));
        settings.maxSamples = qBound(
                1, args.value(QStringLiteral("maxSamples")).toInt(kDefaultMaxSamples), kMaxSamples);
        settings.ongoingAfter = args.contains(QStringLiteral("ongoingAfterMs"))
                ? std::chrono::milliseconds(qBound(
                          0, args.value(QStringLiteral("ongoingAfterMs")).toInt(), kMaxForMs))
                : std::chrono::milliseconds(-1); // the default
        const int forMs =
                qBound(1, args.value(QStringLiteral("forMs")).toInt(kDefaultForMs), kMaxForMs);
        for (const auto &sampler : samplers)
            sampler->arm(settings, std::chrono::milliseconds(forMs));
        call.finish(ToolResult::text(
                QStringLiteral("Armed: stalls of %1 ms or more in the next %2 s are sampled "
                               "every %3 ms, up to %4 samples each. Act now, then event_wait "
                               "on source 'stalls'.")
                        .arg(settings.threshold.count())
                        .arg(static_cast<double>(forMs) / 1000.0, 0, 'f', 1)
                        .arg(settings.interval.count())
                        .arg(settings.maxSamples)));
    });
}

/// @brief The app_freeze tool (design 0063): answers, then blocks the main thread, or
///        @p call's object's thread, for the time asked.
void freezeThread(const ToolCall &call, Server &server)
{
    static constexpr int kMaxMs = 60000;
    const QJsonObject args = call.arguments();
    const QJsonValue msValue = args.value(QStringLiteral("ms"));
    const int ms = msValue.toInt(-1);
    if (!msValue.isDouble() || ms < 1 || ms > kMaxMs) {
        call.fail(QStringLiteral("ms must be a whole number from 1 to %1.").arg(kMaxMs));
        return;
    }
    const auto duration = std::chrono::milliseconds(ms);
    std::shared_ptr<Detail::PortState> port;
    QObject *target = nullptr; // an object of a thread with an event loop
    QString thread;
    if (args.contains(QStringLiteral("object"))) {
        const auto found = find(args.value(QStringLiteral("object")).toString());
        if (!found) {
            call.fail(found.error().message);
            return;
        }
        QObject *o = *found;
        bool isSnapshot = false;
        port = Detail::portOfStandIn(o, &isSnapshot);
        if (isSnapshot) {
            call.fail(QStringLiteral("%1 is a snapshot that its thread publishes: Sonde can't run "
                                     "anything on that thread.")
                              .arg(describeBrief(o)));
            return;
        }
        if (port) {
            thread = QString::fromStdString(port->name);
        } else if (thread = threadOf(o); !thread.isEmpty()) {
            port = Detail::portForThread(o->thread());
            target = port ? nullptr : o;
        }
    }
    const QString time = QStringLiteral("%1 ms").arg(ms);
    if (port) {
        // At its next pump() (design 0062): the thread chooses where it may stop.
        if (!port->post({ [duration] { Detail::freezeFor(duration); }, { } })) {
            call.fail(QStringLiteral("Thread %1 has ended.").arg(thread));
            return;
        }
        call.finish(ToolResult::text(
                QStringLiteral("Freezing thread %1 for %2, from its next pump() of its port.")
                        .arg(thread, time)));
        return;
    }
    if (target) {
        // Posted to the object: if it goes first, nothing happens.
        QMetaObject::invokeMethod(
                target, [duration] { Detail::freezeFor(duration); }, Qt::QueuedConnection);
        call.finish(ToolResult::text(
                QStringLiteral("Freezing thread %1 for %2, once its event loop takes the request: "
                               "at once, unless it is busy. Watch what depends on it; stalls "
                               "events are about the main thread only.")
                        .arg(thread, time)));
        return;
    }
    const bool worker = ServerPrivate::get(&server)->ioThread != nullptr;
    call.finish(ToolResult::text(
            QStringLiteral("Freezing the main thread for %1, from now. Calls that need it wait "
                           "for it; %2 The stalls event that follows says cause %3.")
                    .arg(time,
                         worker ? QStringLiteral("app_status and event_wait answer meanwhile.")
                                : QStringLiteral("in ServerThread mode, nothing answers "
                                                 "meanwhile."),
                         Detail::freezeCause())));
    // After the answer: the transports have written it to the socket by now (on this thread),
    // or the sessions' thread writes it (WorkerThread mode).
    QMetaObject::invokeMethod(
            QCoreApplication::instance(), [duration] { Detail::freezeFor(duration); },
            Qt::QueuedConnection);
}

/// @brief Registers app_freeze (design 0063).
void installFreeze(Server &server)
{
    ToolDefinition def;
    def.name = QStringLiteral("app_freeze");
    def.title = QStringLiteral("Freeze a thread");
    def.description = QStringLiteral(
            "Block the main thread, or an object's, for ms, as a hang would; answers first.");
    def.inputSchema = Schema::object(
            {
                    { QStringLiteral("ms"),
                      Schema::property(JsonType::Integer, QStringLiteral("1 to 60000.")) },
                    { QStringLiteral("object"),
                      Schema::property(JsonType::String, QStringLiteral("Its thread instead.")) },
            },
            { QStringLiteral("ms") });
    def.annotations = QJsonObject{ { QStringLiteral("destructiveHint"), false } };
    server.addAsyncTool(def, [&server](const ToolCall &call) { freezeThread(call, server); });
}

/// @brief Registers state_wait.
void installWaitUntil(Server &server)
{
    ToolDefinition def;
    def.name = QStringLiteral("state_wait");
    def.title = QStringLiteral("Wait for a condition");
    def.description = QStringLiteral(
            "Wait until a condition holds, instead of sleeping: a property has a value (object and "
            "property, with equals, notEquals or contains; with none, until truthy), an object "
            "exists (exists), or none is left (gone); or, after input from elsewhere, still.");
    def.inputSchema = Schema::object({
            { QStringLiteral("object"),
              Schema::property(JsonType::String, QStringLiteral("Object spec.")) },
            { QStringLiteral("property"),
              Schema::property(JsonType::String,
                               QStringLiteral("Property name, e.g. 'enabled'.")) },
            { QStringLiteral("equals"),
              Schema::anyProperty(QStringLiteral("Until it equals this JSON value.")) },
            { QStringLiteral("notEquals"),
              Schema::anyProperty(QStringLiteral("Until it differs from this.")) },
            { QStringLiteral("contains"),
              Schema::anyProperty(QStringLiteral("Until it contains this.")) },
            { QStringLiteral("exists"),
              Schema::property(JsonType::String,
                               QStringLiteral("Until an object matches this spec.")) },
            { QStringLiteral("gone"),
              Schema::property(JsonType::String, QStringLiteral("Until none matches this spec.")) },
            { QStringLiteral("timeoutMs"),
              Schema::property(JsonType::Integer, QStringLiteral("Longest wait.")) },
            { QStringLiteral("still"),
              Schema::property(JsonType::Boolean, QStringLiteral("Until input settles.")) },
            { QStringLiteral("settleMs"),
              Schema::property(JsonType::Integer, QStringLiteral("Quiet ms, for still.")) },
    });
    def.annotations = QJsonObject{ { QStringLiteral("readOnlyHint"), true } };
    server.addAsyncTool(def, waitUntil);
}

/// @brief Registers state_snapshot and state_diff.
void installSnapshots(Server &server)
{
    const auto snapshots = std::make_shared<Snapshots>();

    ToolDefinition snap;
    snap.name = QStringLiteral("state_snapshot");
    snap.title = QStringLiteral("Snapshot the state");
    snap.description = QStringLiteral("Record every object in the tree (or under 'root') and its "
                                      "readable properties, for state_diff.");
    snap.inputSchema = Schema::object({
            { QStringLiteral("root"),
              Schema::property(JsonType::String, QStringLiteral("Object spec to start from.")) },
            { QStringLiteral("maxObjects"),
              Schema::property(JsonType::Integer, QStringLiteral("Most objects to record.")) },
    });
    snap.annotations = QJsonObject{ { QStringLiteral("readOnlyHint"), true } };
    server.addAsyncTool(snap, [snapshots, &server](const ToolCall &call) {
        stateSnapshot(snapshots, call, server);
    });

    ToolDefinition diff;
    diff.name = QStringLiteral("state_diff");
    diff.title = QStringLiteral("Compare states");
    diff.description = QStringLiteral("Show what changed between a snapshot and now (or another "
                                      "snapshot): objects created (+), destroyed (-), "
                                      "and properties whose value changed (~ object: property old "
                                      "-> new).");
    diff.inputSchema = Schema::object(
            {
                    { QStringLiteral("from"),
                      Schema::property(JsonType::String,
                                       QStringLiteral("Snapshot name, e.g. 's1'.")) },
                    { QStringLiteral("to"),
                      Schema::property(JsonType::String,
                                       QStringLiteral("Later snapshot to compare with.")) },
                    { QStringLiteral("ignore"),
                      Schema::arrayProperty(
                              Schema::property(JsonType::String, QString()),
                              QStringLiteral("Property names to leave out, e.g. ['geometry'].")) },
                    { QStringLiteral("maxChanges"),
                      Schema::property(JsonType::Integer,
                                       QStringLiteral("Most changes to list.")) },
            },
            { QStringLiteral("from") });
    diff.annotations = QJsonObject{ { QStringLiteral("readOnlyHint"), true } };
    server.addAsyncTool(diff, [snapshots, &server](const ToolCall &call) {
        // Compared with now: the port objects it has are read on their threads first (0165).
        const QJsonObject args = call.arguments();
        QList<QPointer<QObject>> ported;
        const Snapshot *from = args.contains(QStringLiteral("to"))
                ? nullptr
                : snapshots->byName(args.value(QStringLiteral("from")).toString());
        if (from) {
            for (const auto &entry : from->ported)
                ported << entry.second;
        }
        Detail::readPortObjects(ported, server, call.context(),
                                [snapshots, args, call](const QStringList &late) {
                                    call.finish(stateDiff(snapshots.get(), args, late));
                                });
    });
}

/// @brief rankOf() for geometry and size hints, which an input's reply counts rather than
///        lists (design 0199).
constexpr int kGeometryRank = 3;

/// @brief How telling a change is, for the order of an input's changes (design 0130, D4):
///        0 for a value people read (the user property, text, a count, a current item,
///        whether it is visible or enabled), 1 for objects new or gone, 2 for other values,
///        3 for geometry and size hints.
int rankOf(const DiffEntry &e, const Snapshot &to)
{
    if (e.kind != u'~')
        return 1;
    static const QSet<QString> telling{
        QStringLiteral("text"),    QStringLiteral("title"),   QStringLiteral("windowTitle"),
        QStringLiteral("count"),   QStringLiteral("visible"), QStringLiteral("enabled"),
        QStringLiteral("checked"), QStringLiteral("value"),
    };
    static const QSet<QString> geometry{
        QStringLiteral("geometry"),
        QStringLiteral("frameGeometry"),
        QStringLiteral("normalGeometry"),
        QStringLiteral("rect"),
        QStringLiteral("childrenRect"),
        QStringLiteral("childrenRegion"),
        QStringLiteral("pos"),
        QStringLiteral("size"),
        QStringLiteral("frameSize"),
        QStringLiteral("x"),
        QStringLiteral("y"),
        QStringLiteral("width"),
        QStringLiteral("height"),
        QStringLiteral("implicitWidth"),
        QStringLiteral("implicitHeight"),
        QStringLiteral("baselineOffset"),
    };
    const QString &p = e.property;
    if (p == to.objects.value(e.id).userProperty || telling.contains(p)
        || p.startsWith(QLatin1StringView("current"))) {
        return 0;
    }
    // Sizes, positions and shapes, such as contentWidth, cursorRectangle, minimumSize, a
    // press's pressX and a focus frame's radius while it animates.
    // Both cases of a size hint: sizeHint, and minimumSizeHint, which ends otherwise.
    static const std::array<QLatin1StringView, 10> shapeEndings{
        QLatin1StringView("Width"),     QLatin1StringView("Height"), QLatin1StringView("Rect"),
        QLatin1StringView("Rectangle"), QLatin1StringView("Radius"), QLatin1StringView("radius"),
        QLatin1StringView("Point"),     QLatin1StringView("Size"),   QLatin1StringView("sizeHint"),
        QLatin1StringView("SizeHint"),
    };
    if (geometry.contains(p) || p == QLatin1StringView("pressX") || p == QLatin1StringView("pressY")
        || p == QLatin1StringView("advance")
        || std::any_of(shapeEndings.begin(), shapeEndings.end(),
                       [&](QLatin1StringView end) { return p.endsWith(end); })) {
        return kGeometryRank;
    }
    return 2;
}

/// @brief The properties an input's changes leave out: focus, which the input tools'
///        replies give as focusBefore and focusAfter (design 0130, D4).
const QSet<QString> &focusProperties()
{
    static const QSet<QString> focus{
        QStringLiteral("focus"),
        QStringLiteral("activeFocus"),
        QStringLiteral("focusReason"),
        QStringLiteral("activeFocusItem"),
        QStringLiteral("activeFocusControl"),
    };
    return focus;
}

/// @brief The budget of the walk before an input, in ms (design 0138, D2). Only on the GUI
///        thread.
int &inputBudgetMs()
{
    static int budget = Detail::kInputBudgetMs;
    return budget;
}

/// @brief How many objects an input's walk takes under @p roots (design 0137), counting no
///        further than @p limit + 1.
qsizetype countObjects(const QObjectList &roots, int limit)
{
    QSet<const QObject *> seen;
    QObjectList queue = roots;
    for (qsizetype i = 0; i < queue.size() && seen.size() <= limit; ++i) {
        QObject *o = queue.at(i);
        if (seen.contains(o) || comesAndGoes(o) || leftOutOfInputs(o))
            continue;
        seen.insert(o);
        if (!isHidden(o))
            queue << children(o);
    }
    return seen.size();
}

/// @brief Whether @p o says it is visible: a window or a widget that is shown.
bool isShown(const QObject *o)
{
    const QVariant visible = o->property("visible");
    return visible.isValid() && visible.toBool();
}

/// @brief The text of @p result: its structured content's message, if it has one (a timed
///        object_invoke's, design 0178), else its text blocks, joined.
QString textOf(const ToolResult &result)
{
    if (const QJsonValue message = result.structuredContent().value(QStringLiteral("$message"));
        message.isString()) {
        return message.toString();
    }
    QStringList parts;
    for (const auto &block : result.content()) {
        const QJsonObject b = block.toObject();
        if (b.value(QStringLiteral("type")).toString() == QLatin1StringView("text"))
            parts << b.value(QStringLiteral("text")).toString();
    }
    return parts.join(u'\n');
}

} // namespace

Detail::InputChanges Detail::InputChanges::record(const QObjectList &roots, const QString &where)
{
    InputChanges changes;
    changes.m_where = where;
    if (roots.isEmpty())
        return changes;
    if (const qsizetype n = countObjects(roots, kMaxInputObjects); n > kMaxInputObjects) {
        changes.m_tooMany = n;
        return changes;
    }
    const int budget = inputBudgetMs();
    auto before = std::make_shared<Snapshot>(
            takeSnapshot(roots, kDefaultSnapshotObjects, SnapshotProperties::QtAndQml, true, { },
                         QDeadlineTimer(std::chrono::milliseconds(budget), Qt::PreciseTimer)));
    if (before->overBudget) {
        changes.m_overBudget = budget;
        return changes;
    }
    before->name = QStringLiteral("input");
    for (QObject *o : roots)
        before->start << o;
    changes.m_before = std::move(before);
    return changes;
}

void Detail::setExtraValues(ExtraValues values)
{
    extraValues() = std::move(values);
}

void Detail::InputChanges::setBudgetForTests(int ms)
{
    inputBudgetMs() = qMax(0, ms);
}

Detail::InputChanges Detail::InputChanges::recordAround(QObject *o)
{
    QObject *top = o;
    for (QObject *p = treeParent(top); p; p = treeParent(p))
        top = p;
    if (isShown(top))
        return record({ top }, QStringLiteral("the window"));
    QObjectList shown;
    for (QObject *root : roots()) {
        // Another thread's root is that thread's to read (design 0059), "visible" included.
        if (threadOf(root).isEmpty() && isShown(root))
            shown << root;
    }
    return record(shown, QStringLiteral("the visible windows"));
}

namespace {

/// @brief Folds the objects new (in @p to) or gone (from @p from) that share a parent and a
///        class into the line of the first of them (design 0199, D3): "+ @0x… QToolButton
///        and 3 more like it in @0x… QTabBar (new)".
QList<DiffEntry> foldSiblings(const QList<DiffEntry> &entries, const Snapshot &from,
                              const Snapshot &to)
{
    const auto in = [&](const DiffEntry &e) -> const Snapshot & {
        return e.kind == u'+' ? to : from;
    };
    const auto keyOf = [&](const DiffEntry &e) {
        const ObjectState o = in(e).objects.value(e.id);
        return QStringList{ QString(e.kind), o.parent, QString::fromLatin1(o.className) }.join(
                QLatin1Char('\n'));
    };
    QHash<QString, QList<qsizetype>> groups; // by key, the entries' indexes in order
    for (qsizetype i = 0; i < entries.size(); ++i) {
        const DiffEntry &e = entries.at(i);
        if (e.kind != u'~' && !in(e).objects.value(e.id).parent.isEmpty())
            groups.insert(keyOf(e), groups.value(keyOf(e)) << i);
    }
    QList<DiffEntry> out;
    for (qsizetype i = 0; i < entries.size(); ++i) {
        const DiffEntry &e = entries.at(i);
        const QList<qsizetype> group = e.kind == u'~' ? QList<qsizetype>() : groups.value(keyOf(e));
        if (group.size() < 2) {
            out << e;
            continue;
        }
        if (group.first() != i)
            continue; // in the first one's line
        int inside = 0;
        for (const qsizetype j : group)
            inside += entries.at(j).inside;
        const Snapshot &s = in(e);
        const ObjectState o = s.objects.value(e.id);
        DiffEntry folded = e;
        folded.line = QStringLiteral("%1 %2 and %3 more like it in %4 (%5%6)")
                              .arg(QString(e.kind), o.description)
                              .arg(group.size() - 1)
                              .arg(s.objects.value(o.parent).description,
                                   e.kind == u'+' ? QStringLiteral("new") : QStringLiteral("gone"),
                                   inside == 0 ? QString()
                                               : QStringLiteral(", with %1 more objects in them")
                                                         .arg(inside));
        out << folded;
    }
    return out;
}

} // namespace

Detail::InputChanges::Report
Detail::InputChanges::report(const QSet<std::pair<QString, QString>> &skip,
                             const QStringList &first) const
{
    Report r;
    if (m_tooMany > 0) {
        r.text = QStringLiteral("\nNot compared: %1 objects in %2, more than %3; to see what "
                                "changed, use state_snapshot and state_diff.")
                         .arg(m_tooMany)
                         .arg(m_where)
                         .arg(kMaxInputObjects);
        return r;
    }
    if (m_overBudget >= 0) {
        r.text = QStringLiteral("\nNot compared: reading %1 took more than %2 ms; to see what "
                                "changed, use state_snapshot and state_diff.")
                         .arg(m_where)
                         .arg(m_overBudget);
        return r;
    }
    if (!m_before)
        return r;
    const QObjectList start = startObjects(*m_before);
    Snapshot now;
    Snapshot before = *m_before;
    if (!start.isEmpty()) {
        // Twice the time of the walk before: the same objects take about as long, and an
        // input may have made many more (the review of 1.21.0).
        const int budget = 2 * inputBudgetMs();
        now = walkAgain(*m_before, start, &before,
                        QDeadlineTimer(std::chrono::milliseconds(budget), Qt::PreciseTimer));
        if (now.overBudget) {
            inputSnapshot() = *m_before;
            r.text = QStringLiteral("\nNot compared: reading %1 after the input took more than "
                                    "%2 ms; to see what changed, use state_diff "
                                    "{\"from\": \"input\"}.")
                             .arg(m_where)
                             .arg(budget);
            return r;
        }
    }
    QList<DiffEntry> entries;
    diffEntries(before, now, focusProperties(), &entries);
    entries.removeIf([&](const DiffEntry &e) { return skip.contains({ e.id, e.property }); });
    inputSnapshot() = *m_before; // state_diff {"from": "input"} (D5)
    r.compared = true;
    // Every change, as before 0199 (D4).
    r.changes = static_cast<int>(first.size() + entries.size());
    // Sizes and positions: counted by object, not listed (design 0199, D1 and D2).
    QSet<QString> moved;
    entries.removeIf([&](const DiffEntry &e) {
        if (e.kind != u'~' || rankOf(e, now) != kGeometryRank)
            return false;
        moved.insert(e.id);
        return true;
    });
    r.geometryObjects = static_cast<int>(moved.size());
    entries = foldSiblings(entries, before, now);
    std::stable_sort(entries.begin(), entries.end(), [&](const DiffEntry &a, const DiffEntry &b) {
        return rankOf(a, now) < rankOf(b, now);
    });
    QStringList lines = first;
    for (const DiffEntry &e : std::as_const(entries))
        lines << e.line;
    const QString geometry =
            QStringLiteral("%1 object(s): state_diff {\"from\": \"input\"}").arg(moved.size());
    if (lines.isEmpty()) {
        r.text = moved.isEmpty()
                ? QStringLiteral("\nNothing changed in %1.").arg(m_where)
                : QStringLiteral("\nOnly sizes and positions changed, in ") + geometry;
        return r;
    }
    r.text = QStringLiteral("\nChanged:\n  ")
            + lines.mid(0, kInputChangeLines).join(QStringLiteral("\n  "));
    if (lines.size() > kInputChangeLines) {
        r.text += QStringLiteral("\n  (%1 more: state_diff {\"from\": \"input\"})")
                          .arg(lines.size() - kInputChangeLines);
    }
    if (!moved.isEmpty())
        r.text += QStringLiteral("\nSizes and positions changed in ") + geometry;
    return r;
}

void Detail::setStillWait(StillWait wait)
{
    stillWait() = std::move(wait);
}

void Detail::finishWithChanges(const ToolCall &call, const ToolResult &result,
                               const InputChanges &before, const InputEvents &events)
{
    if (result.isError()) {
        call.finish(result);
        return;
    }
    QTimer::singleShot(kInputSettleMs, call.context(), [call, result, before, events] {
        // And for the event of a stall that ended meanwhile (design 0189).
        events.whenNoStallOwed(call, [call, result, before, events] {
            const InputChanges::Report r = before.report();
            const InputEvents::Report logged = events.report();
            if (r.text.isEmpty() && logged.text.isEmpty()) {
                call.finish(result);
                return;
            }
            QJsonObject structured = result.structuredContent();
            if (r.compared) {
                structured.insert(QStringLiteral("changes"), r.changes);
                // Only when there are: every field reaches the model after the text (0040).
                if (r.geometryObjects > 0)
                    structured.insert(QStringLiteral("geometryChanges"), r.geometryObjects);
            }
            addLogged(&structured, logged);
            call.finish(ToolResult::structured(structured)
                                .setMessage(textOf(result) + r.text + logged.text));
        });
    });
}

void Detail::addLogged(QJsonObject *structured, const InputEvents::Report &logged)
{
    if (logged.logged == 0)
        return;
    structured->insert(QStringLiteral("logged"), logged.logged);
    structured->insert(QStringLiteral("sinceSequence"), static_cast<qint64>(logged.since));
}

void ServerPrivate::installAppInfo(Server &server)
{
    ToolDefinition def;
    def.name = QStringLiteral("app_info");
    if (server.hasTool(def.name))
        return;
    def.profile = ToolProfile::Monitor;
    def.title = QStringLiteral("Application info");
    def.description =
            QStringLiteral("Name/version, pid, Qt version, endpoints, event filters; GUI: "
                           "platform, screens, focus, a modal window.");
    def.inputSchema = Schema::object({ });
    def.annotations = QJsonObject{ { QStringLiteral("readOnlyHint"), true } };
    server.addAsyncTool(
            def, [&server](const ToolCall &call) { call.finish(appInfo(server, call.profile())); });
}

void installStateTools(Server &server)
{
    if (server.hasTool(QStringLiteral("state_wait")))
        return;
    // Only for the profiles that list its tools (design 0081).
    ServerPrivate::get(&server)->appendInstructions(
            QStringLiteral("To wait for the application, use state_wait (a property, an object, "
                           "or still: after outside input) or "
                           "event_wait (a log line or signal), never sleep. "
                           "Inputs reply once the application is still; they and "
                           "object_invoke say what they changed; else use "
                           "state_snapshot, then state_diff."),
            ToolProfile::Observe);
    installWaitUntil(server);
    installStateRecord(server);
    installSnapshots(server);
    ServerPrivate::installAppInfo(server);
    installAppStatus(server);
    installStallArm(server);
    installFreeze(server);
    Detail::installMarkRead(server);
}

} // namespace Sonde
