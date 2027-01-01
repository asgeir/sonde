/// @file objecttree.cpp
/// @brief ObjectTree: providers, object specs, describe() and QVariant/JSON conversion.

#include <sonde/objecttree.h>

#include "connections_p.h"
#include "objectnames_p.h"
#include "jsvalues_p.h"
#include "keptvalues_p.h"
#include "objectspec_p.h"
#include "shownactions_p.h"
#include "standin_p.h"
#include "valuebudget_p.h"

#include <sonde/standin.h>

#include "threadcheck_p.h"

#include <QtCore/QAbstractItemModel>
#include <QtCore/QCoreApplication>
#include <QtCore/QDebug>
#include <QtCore/QEvent>
#include <QtCore/QJsonArray>
#include <QtCore/QItemSelection>
#include <QtCore/QJsonDocument>
#include <QtCore/QSet>
#include <QtCore/QLineF>
#include <QtCore/QMetaEnum>
#include <QtCore/QMetaProperty>
#include <QtCore/QHash>
#include <QtCore/QMutex>
#include <QtCore/QPointer>
#include <QtCore/QPoint>
#include <QtCore/QRect>
#include <QtCore/QRegularExpression>
#include <QtCore/QSize>
#include <QtCore/QThread>
#include <QtCore/QUrl>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>

namespace Sonde::ObjectTree {

namespace {

/// @brief An object idFor() has named, and how many objects have had its address
///        (design 0091).
struct NamedObject
{
    QPointer<const QObject> object; ///< Null once the object has gone.
    int generation = 1; ///< 1 for the first object named at the address, then 2, ...
};

/// @brief Every address idFor() has named, kept after its object goes, so that another
///        object at the address never gets the gone one's id.
struct Names
{
    QMutex mutex; ///< Ids are made on other threads too (signal_watch's arguments).
    QHash<quintptr, NamedObject> byAddress; ///< Guarded by mutex.
};

/// @brief The process-wide names.
Names &names()
{
    static Names n;
    return n;
}

/// @brief The id of generation @p generation at @p address: "@0x7f..", or "@0x7f..~2".
QString formatId(quintptr address, int generation)
{
    QString id = QStringLiteral("@0x%1").arg(address, 0, 16);
    if (generation > 1)
        id += u'~' + QString::number(generation);
    return id;
}

/// @brief Whether ~QObject() has started on @p object: a QPointer made now would never
///        go null (and debug builds of Qt assert).
bool beingDestroyed(const QObject *object)
{
    struct Access : QObject
    {
        static auto data() { return &Access::d_ptr; }
    };
    return (object->*Access::data())->wasDeleted;
}

/// @brief @p o's class, as specs match it: a stand-in's is its item's (design 0092), not
///        the C++ class StandIn.
QString classNameOf(const QObject *o)
{
    if (const auto *stand = Detail::asStandIn(o))
        return stand->facts().className;
    return QString::fromLatin1(o->metaObject()->className());
}

/// @brief Registered providers, in registration order.
struct Registry
{
    QList<std::pair<QString, RootsProvider>> roots; ///< Roots providers by key.
    QList<std::pair<QString, ChildrenProvider>> children; ///< Children providers by key.
    QList<std::pair<QString, InspectProvider>> inspect; ///< Inspect providers by key.
    QList<std::pair<QString, HiddenProvider>> hidden; ///< Hidden providers by key (design 0108).
};

/// @brief The process-wide provider registry.
Registry &registry()
{
    static Registry r;
    return r;
}

/// @brief Removes the entry for @p key, if there is one.
template <typename List>
void removeEntry(List &list, const QString &key)
{
    list.removeIf([&key](const auto &entry) { return entry.first == key; });
}

/// @brief Replaces the entry for @p key, or appends one; an empty @p value removes it
///        (design 0102).
template <typename List, typename Value>
void upsert(List &list, const QString &key, Value value)
{
    if (!value) {
        removeEntry(list, key);
        return;
    }
    for (auto &entry : list) {
        if (entry.first == key) {
            entry.second = std::move(value);
            return;
        }
    }
    list.append({ key, std::move(value) });
}

/// @brief Safety limit on the number of objects one search visits.
constexpr int kMaxSearchNodes = 200000;

} // namespace

void addRootsProvider(const QString &key, RootsProvider provider)
{
    SONDE_CHECK_GUI_THREAD();
    upsert(registry().roots, key, std::move(provider));
}

void addChildrenProvider(const QString &key, ChildrenProvider provider)
{
    SONDE_CHECK_GUI_THREAD();
    upsert(registry().children, key, std::move(provider));
}

void addInspectProvider(const QString &key, InspectProvider provider)
{
    SONDE_CHECK_GUI_THREAD();
    upsert(registry().inspect, key, std::move(provider));
}

void addHiddenProvider(const QString &key, HiddenProvider provider)
{
    SONDE_CHECK_GUI_THREAD();
    upsert(registry().hidden, key, std::move(provider));
}

void removeRootsProvider(const QString &key)
{
    SONDE_CHECK_GUI_THREAD();
    removeEntry(registry().roots, key);
}

void removeChildrenProvider(const QString &key)
{
    SONDE_CHECK_GUI_THREAD();
    removeEntry(registry().children, key);
}

void removeInspectProvider(const QString &key)
{
    SONDE_CHECK_GUI_THREAD();
    removeEntry(registry().inspect, key);
}

void removeHiddenProvider(const QString &key)
{
    SONDE_CHECK_GUI_THREAD();
    removeEntry(registry().hidden, key);
}

QString hiddenReason(const QObject *object)
{
    if (object->thread() != QThread::currentThread())
        return { }; // not read from this thread (design 0059)
    // property() reads a declared property and a stand-in's dynamic one alike.
    const QVariant visible = object->property("visible");
    if (visible.isValid() && !visible.toBool())
        return QStringLiteral("hidden");
    // A copy (shared, so cheap): a provider may add or remove providers as it runs.
    const auto providers = registry().hidden;
    for (const auto &[key, provider] : providers) {
        Q_UNUSED(key);
        if (QString reason = provider(object); !reason.isEmpty())
            return reason;
    }
    return { };
}

QStringList inspectLines(const QObject *object)
{
    SONDE_CHECK_GUI_THREAD();
    QStringList lines;
    // A copy (shared, so cheap): a provider may add or remove providers as it runs.
    const auto providers = registry().inspect;
    for (const auto &[key, provider] : providers) {
        Q_UNUSED(key);
        lines << provider(object);
    }
    return lines;
}

namespace {

/// @brief If @p object is this thread's, orders this thread after the move that brought it
///        here, and after what the thread it left did to it before (design 0077).
///
/// An object of a provider may come to this thread from another: that thread moves it with
/// moveToThread(). QObject::thread() and objectName() load the object's thread data
/// relaxed, so seeing it here orders nothing, and reading it then races with the move.
/// QCoreApplication::removePostedEvents() loads the thread data with acquire, which pairs
/// with moveToThread()'s release, and locks that thread's post-event mutex, which
/// moveToThread() holds while it moves. Removing an event type nobody posts does nothing else.
/// An object of another thread gets none of this: its name is read on its own thread
/// (design 0119), and nothing else of it here. It gets none because removePostedEvents() would read that thread's post-event list, which Qt 6.8
/// changes there outside the mutex.
void syncWithMoveHere(QObject *object)
{
    if (object->thread() != QThread::currentThread())
        return;
    static const int kNeverPosted = QEvent::registerEventType();
    QCoreApplication::removePostedEvents(object, kNeverPosted);
}

} // namespace

QObjectList roots()
{
    SONDE_CHECK_GUI_THREAD();
    QObjectList out;
    // A copy (shared, so cheap): a provider may add or remove providers as it runs.
    const auto providers = registry().roots;
    for (const auto &[key, provider] : providers) {
        Q_UNUSED(key);
        for (QObject *o : provider()) {
            if (o && !out.contains(o)) {
                // Only an object without a parent can move, so only a root comes from
                // another thread.
                syncWithMoveHere(o);
                // Its name is read on its own thread, and kept (design 0119), and so is its
                // thread's, when the QThread object is another thread's.
                Detail::ObjectNames::get().watch(o);
                Detail::ObjectNames::get().watch(o->thread());
                out.append(o);
            }
        }
    }
    if (QCoreApplication *app = QCoreApplication::instance(); app && !out.contains(app))
        out.append(app);
    return out;
}

QString threadOf(const QObject *object)
{
    const QThread *t = object->thread();
    if (t == QThread::currentThread())
        return { };
    // Read from its copy when the QThread object is another thread's (roots() watches it).
    return Detail::threadName(t);
}

QObjectList children(QObject *object)
{
    SONDE_CHECK_GUI_THREAD();
    // An object of another thread is shown, but what is below it is that thread's to read
    // (design 0059). A child lives on its parent's thread, so only a root can be one.
    if (object->thread() != QThread::currentThread())
        return { };
    QObjectList list = object->children();
    // A stand-in's children are what every provider gives, together: Sonde knows an item's
    // child items, the application the parts it paints (design 0052). Otherwise the first
    // provider that answers decides.
    const bool together = Detail::asStandIn(object) != nullptr;
    // A copy (shared, so cheap): a provider may add or remove providers as it runs.
    const auto providers = registry().children;
    for (const auto &[key, provider] : providers) {
        Q_UNUSED(key);
        const auto provided = provider(object);
        if (!provided)
            continue;
        if (!together) {
            list = *provided;
            break;
        }
        for (QObject *o : *provided) {
            if (!list.contains(o))
                list << o;
        }
    }
    // Sonde's hand-over panel is drawn in the application's windows, but it isn't the
    // application's (design 0048).
    list.removeIf([](const QObject *o) { return o->property("sondeHandoverPanel").toBool(); });
    // Stand-ins the providers no longer give go (design 0052).
    Detail::forgetStandInsNotIn(object, list);
    return list;
}

QString idFor(const QObject *object)
{
    const auto address = reinterpret_cast<quintptr>(object);
    if (!object)
        return formatId(address, 1);
    Names &n = names();
    const QMutexLocker lock(&n.mutex);
    auto it = n.byAddress.find(address);
    if (beingDestroyed(object)) {
        // Named from its destroyed(), say: remembered as gone, so the next object here
        // gets another id.
        if (it == n.byAddress.end())
            it = n.byAddress.insert(address, NamedObject{ });
        return formatId(address, it->generation);
    }
    if (it == n.byAddress.end()) {
        n.byAddress.insert(address, NamedObject{ object, 1 });
        return formatId(address, 1);
    }
    if (it->object != object) { // the object named here went; this is another
        it->object = object;
        ++it->generation;
    }
    return formatId(address, it->generation);
}

/// @brief Breadth-first walk from @p start; @p visit returns true to stop. @return Whether it stopped early.
///
/// Breadth-first walk; `visit` returns true to stop.
template <typename Visit>
static bool walk(const QObjectList &start, Visit visit)
{
    QObjectList queue = start;
    QSet<QObject *> seen;
    int visited = 0;
    for (qsizetype i = 0; i < queue.size() && visited < kMaxSearchNodes; ++i) {
        QObject *o = queue.at(i);
        if (seen.contains(o))
            continue;
        seen.insert(o);
        ++visited;
        if (visit(o))
            return true;
        queue.append(children(o));
    }
    return false;
}

bool contains(const QObject *object)
{
    SONDE_CHECK_GUI_THREAD();
    if (!object)
        return false;
    return walk(roots(), [object](QObject *o) { return o == object; });
}

namespace {

/// @brief @p name without the `_QMLTYPE_<n>` or `_QML_<n>` suffix Qt gives a QML type's class.
QLatin1StringView withoutQmlSuffix(QLatin1StringView name)
{
    for (const QLatin1StringView marker :
         { QLatin1StringView("_QMLTYPE_"), QLatin1StringView("_QML_") }) {
        const qsizetype at = name.lastIndexOf(marker);
        if (at <= 0)
            continue;
        const QLatin1StringView digits = name.sliced(at + marker.size());
        if (!digits.isEmpty() && std::all_of(digits.begin(), digits.end(), [](char c) {
                return c >= '0' && c <= '9';
            }))
            return name.first(at);
    }
    return name;
}

/// @brief @p o's class as a spec writes it: without a QML type's number, and a stand-in's
///        item's class rather than StandIn (design 0092).
QString specClassOf(const QObject *o)
{
    if (Detail::asStandIn(o))
        return classNameOf(o);
    return withoutQmlSuffix(QLatin1StringView(o->metaObject()->className()));
}

} // namespace

bool isOfClass(const QObject *object, QStringView className)
{
    if (!object || className.isEmpty())
        return false;
    // A stand-in is of the class it stands for, and its bases (design 0052).
    if (const auto *stand = Detail::asStandIn(object)) {
        const StandInFacts &facts = stand->facts();
        return className == facts.className
                || std::any_of(facts.bases.cbegin(), facts.bases.cend(),
                               [className](const QString &b) { return className == b; });
    }
    for (const QMetaObject *mo = object->metaObject(); mo; mo = mo->superClass()) {
        const QLatin1StringView name(mo->className());
        if (className == name || className == withoutQmlSuffix(name))
            return true;
    }
    return false;
}

namespace {

/// @brief One parsed segment of an object spec.
struct Segment
{
    QString className; ///< Required class (inherits()).
    QString objectName; ///< Required objectName.
    QString bare; ///< Bare word: matches objectName or class name.
    QString property; ///< Property to compare.
    QString value; ///< Required property value (quotes removed).
    bool contains = false; ///< `*=`: the value contains it, ignoring case (design 0037).
    bool hasOnly = false; ///< `[property]`: has it, not null, any value (design 0050).
    bool up = false; ///< `^`: the nearest ancestor that matches (design 0050).
};

/// @brief Parses one spec segment ("Class#name[prop=value]" and its parts).
std::optional<Segment> parseSegment(const QString &text, QString *error)
{
    static const QRegularExpression re(QStringLiteral(
            R"(^([A-Za-z_][\w:]*)?(?:#([^\[\]/]+))?(?:\[([A-Za-z_]\w*)(?:(\*?)(=)(.*))?\])?$)"));
    QString trimmed = text.trimmed();
    const bool up = trimmed.startsWith(QLatin1Char('^'));
    if (up)
        trimmed = trimmed.mid(1).trimmed();
    const auto m = re.match(trimmed);
    if (!m.hasMatch()) {
        // A bare word that isn't an identifier, such as "s1.video.1.decode", can't be a class
        // name: it is an objectName, as if written with '#' (design 0059).
        static const QRegularExpression bareName(QStringLiteral(R"(^[^\[\]#/\s^]+$)"));
        if (bareName.match(trimmed).hasMatch()) {
            Segment s;
            s.objectName = std::move(trimmed);
            s.up = up;
            return s;
        }
        if (error) {
            *error = QStringLiteral("Cannot parse object spec segment '%1'. An objectName with "
                                    "other characters than letters, digits, '_' and ':' is "
                                    "written '#name'.")
                             .arg(text);
        }
        return std::nullopt;
    }
    Segment s;
    const QString cls = m.captured(1);
    s.objectName = m.captured(2);
    if (!cls.isEmpty() && s.objectName.isEmpty() && !m.hasCaptured(2)) {
        s.bare = cls;
    } else {
        s.className = cls;
    }
    s.up = up;
    s.property = m.captured(3);
    s.contains = !m.captured(4).isEmpty();
    s.hasOnly = !s.property.isEmpty() && m.captured(5).isEmpty();
    s.value = m.captured(6);
    if (s.value.size() >= 2
        && (s.value.startsWith(QLatin1Char('"')) || s.value.startsWith(QLatin1Char('\'')))
        && s.value.endsWith(s.value.front()))
        s.value = s.value.mid(1, s.value.size() - 2);
    if (s.bare.isEmpty() && s.className.isEmpty() && s.objectName.isEmpty()
        && s.property.isEmpty()) {
        if (error)
            *error = QStringLiteral("Empty object spec segment");
        return std::nullopt;
    }
    return s;
}

/// @brief Whether @p v holds nothing: a null pointer, a null variant, or JavaScript's null or
///        undefined (a QML `var` property not set).
bool isNullValue(const QVariant &v)
{
    if (v.isNull())
        return true;
    // A QJSValue (a QML var) has no conversion here unless Qt QML registered one; an unset
    // one comes as an invalid variant, which isn't a property value at all.
    if (qstrcmp(v.metaType().name(), "QJSValue") == 0) {
        const QString js = v.toString();
        return js == QLatin1StringView("undefined") || js == QLatin1StringView("null");
    }
    return false;
}

/// @brief Whether @p o matches @p s (ignoring mnemonic ampersands in property values).
bool matches(const QObject *o, const Segment &s)
{
    // An object of another thread is matched by its name's copy (design 0119).
    if (!s.bare.isEmpty() && Detail::nameOf(o) != s.bare && !isOfClass(o, s.bare))
        return false;
    if (!s.className.isEmpty() && !isOfClass(o, s.className))
        return false;
    if (!s.objectName.isEmpty() && Detail::nameOf(o) != s.objectName)
        return false;
    if (!s.property.isEmpty()) {
        // An object of another thread is matched by its class and name only (design 0059).
        if (o->thread() != QThread::currentThread())
            return false;
        const QVariant v = o->property(s.property.toLatin1().constData());
        if (!v.isValid())
            return false;
        if (s.hasOnly)
            return !isNullValue(v);
        QString str = v.toString();
        if (s.contains) {
            if (str.contains(s.value, Qt::CaseInsensitive))
                return true;
            str.remove(QLatin1Char('&'));
            return str.contains(s.value, Qt::CaseInsensitive);
        }
        if (str != s.value) {
            // Ignore mnemonic ampersands, e.g. "&Save" matches "Save".
            str.remove(QLatin1Char('&'));
            if (str != s.value)
                return false;
        }
    }
    return true;
}

/// Finds the QMetaEnum for an enum or QFlags meta type. Handles enums of
/// classes and of Q_NAMESPACEs, and flags whose enumerator is registered under
/// the flags name (Q_FLAG(Options) for enum Option).
std::optional<QMetaEnum> metaEnumFor(QMetaType type)
{
    QByteArray name(type.name());
    const QMetaObject *mo = type.metaObject();
    if (!mo && (name.startsWith("Qt::") || name.startsWith("QFlags<Qt::")))
        mo = &Qt::staticMetaObject; // e.g. Qt::AlignmentFlag, only registered via its QFlags
    if (!mo)
        return std::nullopt;
    if (name.startsWith("QFlags<") && name.endsWith('>'))
        name = name.mid(7, name.size() - 8);
    const qsizetype colon = name.lastIndexOf(':');
    if (colon >= 0)
        name = name.mid(colon + 1);
    const int idx = mo->indexOfEnumerator(name.constData());
    if (idx >= 0)
        return mo->enumerator(idx);
    for (int i = 0; i < mo->enumeratorCount(); ++i) {
        const QMetaEnum e = mo->enumerator(i);
        if (name == e.enumName())
            return e;
    }
    return std::nullopt;
}

} // namespace

namespace {

/// @brief This thread's newest MatchNotes, or nullptr.
MatchNotes *&currentMatchNotes()
{
    thread_local MatchNotes *current = nullptr;
    return current;
}

/// @brief Whether @p o is shown: its "visible" property (which for widgets, items
///        and windows says whether it is on screen), or true if it has none.
bool isShown(const QObject *o)
{
    return hiddenReason(o).isEmpty();
}

/// @brief The object a spec means among several, and why.
struct Choice
{
    QObject *object = nullptr; ///< The object; nullptr if none matched.
    QString why; ///< "the first visible one", for the note.
};

/// @brief Which of @p found a spec means: the first one shown, else the first
///        (design 0037). If the first one shown is an action that isn't on screen now, as
///        one left from a deleted menu, the first action that is comes before it
///        (design 0145).
Choice choose(const QObjectList &found)
{
    const auto shown = std::find_if(found.cbegin(), found.cend(), isShown);
    if (shown == found.cend())
        return { found.isEmpty() ? nullptr : found.first(), QStringLiteral("the first") };
    // Asked only when there is a choice to make; nullopt: not an action.
    if (found.cend() - shown > 1 && ShownActions::onScreen(*shown) == false) {
        const auto onScreen = std::find_if(shown + 1, found.cend(), [](QObject *o) {
            return isShown(o) && ShownActions::onScreen(o) == true;
        });
        if (onScreen != found.cend())
            return { *onScreen, QStringLiteral("the first one on screen") };
    }
    return { *shown, QStringLiteral("the first visible one") };
}

/// @brief Most other matches a note names by id.
constexpr qsizetype kMaxOtherMatches = 3;

/// @brief The note for spec part @p part, which matched every object in @p found
///        (more than one); @p used is the one chosen.
QString severalMatchesNote(const QString &part, const QObjectList &found, const Choice &used)
{
    const auto hidden = std::count_if(found.cbegin(), found.cend(),
                                      [](const QObject *o) { return !isShown(o); });
    QString counts = QString::number(found.size()) + QStringLiteral(" objects");
    if (hidden == found.size()) {
        counts += QStringLiteral(", all hidden");
    } else if (hidden > 0) {
        counts += QStringLiteral(" (%1 hidden)").arg(hidden);
    }
    QStringList others;
    for (const QObject *o : found) {
        if (o == used.object)
            continue;
        if (others.size() == kMaxOtherMatches) {
            others << QStringLiteral("%1 more").arg(found.size() - 1 - kMaxOtherMatches);
            break;
        }
        const QString reason = hiddenReason(o);
        others << idFor(o) + (reason.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(reason));
    }
    return QStringLiteral("Note: '%1' matched %2; used %3, %4. Others: %5. Give an id or a "
                          "longer spec to pick another.")
            .arg(part.trimmed(), counts, idFor(used.object), used.why,
                 others.join(QStringLiteral(", ")));
}

/// @brief The object spec part @p part (parsed as @p seg) means below @p scope, other
///        than @p current: the one choose() takes, with a note if there were several.
QObject *matchPart(const QObjectList &scope, const QObject *current, const Segment &seg,
                   const QString &part)
{
    QObjectList found;
    walk(scope, [&](QObject *o) {
        if (o != current && matches(o, seg))
            found.append(o);
        return false;
    });
    const Choice match = choose(found);
    if (found.size() > 1) {
        MatchNotes::report(severalMatchesNote(part, found, match), part.trimmed(),
                           idFor(match.object));
    }
    return match.object;
}

/// @brief How many property hops findThroughProperties() follows from the tree.
///
/// One hop finds what object_inspect shows as a property's value on a tree
/// object (a controller's parentless model, say); three leave room for a
/// model's own helpers, while keeping the walk, and what it reads, small.
constexpr int kMaxPropertyHops = 3;

/// @brief Whether a property of type @p type may hold objects: a QObject pointer,
///        a QVariant, or a list of either.
bool mayHoldObjects(QMetaType type)
{
    if (type.flags() & QMetaType::PointerToQObject)
        return true;
    if (type == QMetaType::fromType<QVariant>() || type == QMetaType::fromType<QVariantList>())
        return true;
    // QObjectList, QList<Derived *> and the like.
    return std::strchr(type.name(), '*') != nullptr
            && QMetaType::canConvert(type, QMetaType::fromType<QVariantList>());
}

/// @brief Appends the objects @p value holds to @p out: a QObject pointer, or the
///        QObject pointers in a list (one level deep).
void appendObjectsIn(const QVariant &value, QObjectList &out)
{
    if (value.metaType().flags() & QMetaType::PointerToQObject) {
        if (auto *o = value.value<QObject *>())
            out.append(o);
        return;
    }
    if (!value.canConvert<QVariantList>())
        return;
    const QVariantList list = value.toList();
    for (const QVariant &element : list) {
        if (element.metaType().flags() & QMetaType::PointerToQObject) {
            if (auto *o = element.value<QObject *>())
                out.append(o);
        }
    }
}

/// @brief The objects @p o hands out through its readable properties, and the actions it
///        shows.
///
/// Only an object of the calling thread is read: reading another thread's
/// object would race with it.
QObjectList propertyObjects(const QObject *o)
{
    QObjectList out;
    if (o->thread() != QThread::currentThread())
        return out;
    const QMetaObject *mo = o->metaObject();
    for (int i = 0; i < mo->propertyCount(); ++i) {
        const QMetaProperty p = mo->property(i);
        if (p.isReadable() && mayHoldObjects(p.metaType()))
            appendObjectsIn(p.read(o), out);
    }
    // And the actions it shows, which it hands out as surely (QWidget::actions()).
    out << ShownActions::forObject(o);
    return out;
}

/// @brief The object at address @p ptr, if a readable property of an object in the
///        tree (or of an object found so, up to kMaxPropertyHops away) holds it;
///        else nullptr.
///
/// The fallback of lookup by id (design 0042): only called when @p ptr isn't in
/// the tree. Every object it reads is one the tree or a property handed out;
/// @p ptr itself is only compared, never dereferenced. An object found through a
/// property brings its children along.
QObject *findThroughProperties(quintptr ptr)
{
    QSet<QObject *> seen;
    QObjectList frontier;
    walk(roots(), [&](QObject *o) {
        seen.insert(o);
        frontier.append(o);
        return false;
    });
    for (int hop = 1; hop <= kMaxPropertyHops && !frontier.isEmpty(); ++hop) {
        QObjectList reached;
        for (const QObject *o : std::as_const(frontier)) {
            const QObjectList values = propertyObjects(o);
            for (QObject *value : values) {
                if (!seen.contains(value))
                    reached.append(value);
            }
        }
        QObjectList next;
        QObject *found = nullptr;
        // The objects reached, and their subtrees, are the next hop's frontier.
        walk(reached, [&](QObject *o) {
            if (seen.contains(o) || seen.size() >= kMaxSearchNodes)
                return false;
            seen.insert(o);
            next.append(o);
            if (reinterpret_cast<quintptr>(o) == ptr) {
                found = o;
                return true;
            }
            return false;
        });
        if (found)
            return found;
        frontier = std::move(next);
    }
    return nullptr;
}

/// @brief An id taken apart: "@0x7f..~2" is address 0x7f.., generation 2.
struct ParsedId
{
    quintptr address = 0; ///< The object's address.
    int generation = 1; ///< 1 when the id has no suffix.
};

/// @brief @p id taken apart, or nothing if it isn't an id's form.
std::optional<ParsedId> parseId(const QString &id)
{
    // "@0x7f..", or "@0x7f..~2" for a later object at an address used before (design 0091).
    const qsizetype tilde = id.indexOf(u'~');
    ParsedId parsed;
    bool ok = false;
    parsed.address = id.mid(1, tilde < 0 ? -1 : tilde - 1).toULongLong(&ok, 0);
    if (ok && tilde >= 0)
        parsed.generation = id.mid(tilde + 1).toInt(&ok);
    if (!ok || parsed.generation < 1)
        return std::nullopt;
    return parsed;
}

/// @brief What the names say about an id.
enum class IdState : std::uint8_t {
    Named, ///< idFor() gave it, and its object hasn't gone: look for it in the tree.
    NeverNamed, ///< No id was given at the address: look for the object there now.
    Gone, ///< Its object has gone.
    NoSuchObject, ///< No such id was ever given.
};

/// @brief What the names say about @p id.
IdState stateOf(const ParsedId &id)
{
    Names &n = names();
    const QMutexLocker lock(&n.mutex);
    const auto it = n.byAddress.constFind(id.address);
    if (it == n.byAddress.constEnd()) // only "@0x.." can be an address seen elsewhere
        return id.generation == 1 ? IdState::NeverNamed : IdState::NoSuchObject;
    if (id.generation < it->generation || (id.generation == it->generation && !it->object))
        return IdState::Gone;
    return id.generation == it->generation ? IdState::Named : IdState::NoSuchObject;
}

/// @brief The object with id @p id ("@0x..."), if it is still in the tree or handed out by a
///        property of an object in it (design 0042); never an arbitrary pointer.
QObject *findById(const QString &id, QString *errorMessage)
{
    const std::optional<ParsedId> parsed = parseId(id);
    const IdState state = parsed ? stateOf(*parsed) : IdState::NoSuchObject;
    const quintptr address = parsed ? parsed->address : 0;
    if (state == IdState::Gone) {
        if (errorMessage) {
            // A cut return value let go (design 0195) says so, and what to do.
            const QString kept = Detail::noLongerKept(id);
            *errorMessage = kept.isEmpty()
                    ? QStringLiteral("The object with id %1 has been destroyed").arg(id)
                    : kept;
        }
        return nullptr;
    }
    QObject *found = nullptr;
    if (state != IdState::NoSuchObject)
        found = Detail::keptValueAt(address); // found by its id only (design 0195)
    if (!found && state != IdState::NoSuchObject) {
        walk(roots(), [&](QObject *o) {
            if (reinterpret_cast<quintptr>(o) == address) {
                found = o;
                return true;
            }
            return false;
        });
        if (!found)
            found = findThroughProperties(address);
    }
    if (!found && errorMessage) {
        *errorMessage =
                QStringLiteral("No live object with id %1 (it may have been destroyed)").arg(id);
    }
    if (found && state == IdState::NeverNamed)
        idFor(found); // remember it, so that a later object at its address isn't taken for it
    return found;
}

/// @brief The nearest of @p from's ancestors in the tree that matches @p seg (design 0050).
QObject *nearestAncestor(const QObject *from, const Segment &seg)
{
    for (QObject *o = treeParent(from); o; o = treeParent(o)) {
        if (matches(o, seg))
            return o;
    }
    return nullptr;
}

/// @brief The actions shown in the tree but owned outside it (a KActionCollection's, in KDE)
///        that match @p seg: what a spec's first part falls back to (design 0100). The
///        first visible match, with a note if there were several; nullptr if none.
QObject *matchShownAction(const Segment &seg, const QString &part)
{
    QSet<QObject *> inTree;
    QObjectList candidates;
    walk(roots(), [&](QObject *o) {
        inTree.insert(o);
        if (o->thread() == QThread::currentThread()) { // another thread's are its own
            const QObjectList shown = ShownActions::forObject(o);
            for (QObject *action : shown) {
                if (!candidates.contains(action))
                    candidates << action;
            }
        }
        return false;
    });
    QObjectList found;
    for (QObject *action : std::as_const(candidates)) {
        if (!inTree.contains(action) && matches(action, seg)) // one in the tree didn't match
            found << action;
    }
    const Choice match = choose(found);
    if (found.size() > 1) {
        MatchNotes::report(severalMatchesNote(part, found, match), part.trimmed(),
                           idFor(match.object));
    }
    return match.object;
}

/// @brief One part of a path, from @p current (nullptr: from the top): down to the first
///        match below it, or, for a '^' part, up to the nearest ancestor that fits.
/// @return The match, or nullptr with @p errorMessage set.
QObject *followPart(QObject *current, const QString &part, QString *errorMessage)
{
    const auto seg = parseSegment(part, errorMessage);
    if (!seg)
        return nullptr;
    if (seg->up && !current) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("'%1' looks up from an object, so it can't start a "
                                           "spec: put the object first, as in '#label/%1'")
                                    .arg(part.trimmed());
        }
        return nullptr;
    }
    QObject *match = seg->up
            ? nearestAncestor(current, *seg)
            : matchPart(current ? children(current) : roots(), current, *seg, part);
    if (!match && !current && !seg->up)
        match = matchShownAction(*seg, part);
    if (!match && errorMessage) {
        *errorMessage = seg->up
                ? QStringLiteral("No ancestor of %1 matches '%2'")
                          .arg(describe(current), part.trimmed())
                : QStringLiteral("No object matches '%1'%2")
                          .arg(part,
                               current ? QStringLiteral(" below ") + describe(current) : QString());
        // Objects of threads that didn't tell their names can't match one (design 0119).
        if (!current && !seg->up && (!seg->bare.isEmpty() || !seg->objectName.isEmpty())) {
            const QStringList threads = Detail::ObjectNames::get().unanswerableThreads(roots());
            if (!threads.isEmpty()) {
                *errorMessage +=
                        QStringLiteral(". Objects on %1 %2 have no name Sonde could read: "
                                       "Sonde reads a name on its object's thread, which must "
                                       "run an event loop or pump a port; name them by class "
                                       "or id instead")
                                .arg(threads.size() == 1 ? QStringLiteral("thread")
                                                         : QStringLiteral("threads"),
                                     threads.join(QStringLiteral(", ")));
            }
        }
        // An id copied from another tool's output without its '@' reads as a class name.
        static const QRegularExpression bareId(QStringLiteral("^0x[0-9a-fA-F]+(~[0-9]+)?$"));
        if (!seg->up && bareId.match(part.trimmed()).hasMatch()) {
            *errorMessage += QStringLiteral(": an object's id needs its '@', as in '@%1'")
                                     .arg(part.trimmed());
        }
    }
    return match;
}

/// @brief find(), writing why nothing matched to @p errorMessage.
QObject *findObject(const QString &spec, QString *errorMessage)
{
    SONDE_CHECK_GUI_THREAD();
    const QString trimmed = spec.trimmed();
    if (trimmed.isEmpty()) {
        if (errorMessage)
            *errorMessage = QStringLiteral("Empty object spec");
        return nullptr;
    }

    QStringList parts = trimmed.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    QObject *current = nullptr;
    // An id: alone, or where a path starts (design 0050: "@0x.../^[coordinate]").
    if (!parts.isEmpty() && parts.first().trimmed().startsWith(QLatin1Char('@'))) {
        current = findById(parts.takeFirst().trimmed(), errorMessage);
        if (!current)
            return nullptr;
    }
    for (const QString &part : std::as_const(parts)) {
        current = followPart(current, part, errorMessage);
        if (!current)
            return nullptr;
    }
    return current;
}

} // namespace

QString specError(const QString &spec)
{
    const QString trimmed = spec.trimmed();
    if (trimmed.isEmpty())
        return QStringLiteral("Empty object spec");
    QStringList parts = trimmed.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (!parts.isEmpty() && parts.first().trimmed().startsWith(QLatin1Char('@')))
        parts.removeFirst(); // an id: whether it names an object is find()'s to say
    QString error;
    for (const QString &part : std::as_const(parts)) {
        if (!parseSegment(part, &error))
            return error;
    }
    return { };
}

MatchNotes::MatchNotes(Sink sink)
    : m_previous(std::exchange(currentMatchNotes(), this)), m_sink(std::move(sink))
{
}

MatchNotes::~MatchNotes()
{
    currentMatchNotes() = m_previous;
}

void MatchNotes::report(const QString &note, const QString &part, const QString &chosen)
{
    if (const MatchNotes *notes = currentMatchNotes(); notes && notes->m_sink)
        notes->m_sink(note, part, chosen);
}

Expected<QObject *> find(const QString &spec)
{
    QString error;
    if (QObject *o = findObject(spec, &error))
        return o;
    return failure(error);
}

QString describeBrief(const QObject *o)
{
    SONDE_CHECK_GUI_THREAD();
    QString s = idFor(o) + QLatin1Char(' ') + classNameOf(o);
    if (const QString name = Detail::nameOf(o); !name.isEmpty())
        s += QLatin1Char('#') + name;
    return s;
}

QString describe(const QObject *o)
{
    SONDE_CHECK_GUI_THREAD();
    QString s = describeBrief(o);
    if (const QString thread = threadOf(o); !thread.isEmpty()) {
        // Its properties are its thread's; what is below it isn't listed (design 0059).
        switch (Detail::ObjectNames::get().state(o)) {
        case Detail::ObjectNames::State::Unanswerable:
            // Design 0119: its name is read only on its thread.
            return s
                    + QStringLiteral("  (thread %1, which didn't run Sonde's request for its "
                                     "name: name unknown; its children aren't listed)")
                              .arg(thread);
        case Detail::ObjectNames::State::Coming:
            return s
                    + QStringLiteral("  (thread %1; name not read yet; its children aren't "
                                     "listed)")
                              .arg(thread);
        case Detail::ObjectNames::State::Known:
        case Detail::ObjectNames::State::Unwatched:
            break;
        }
        return s + QStringLiteral("  (thread %1; its children aren't listed)").arg(thread);
    }

    static constexpr std::array<const char *, 5> interesting{ "text", "title", "windowTitle",
                                                              "placeholderText", "currentText" };
    for (const char *prop : interesting) {
        // property() reads a declared property and a stand-in's dynamic one alike.
        const QVariant read = o->property(prop);
        if (!read.isValid())
            continue;
        QString value = read.toString();
        if (value.isEmpty())
            continue;
        if (value.size() > 60)
            value = value.left(57) + QStringLiteral("...");
        value.replace(QLatin1Char('\n'), QStringLiteral("\\n"));
        s += QStringLiteral(" %1=\"%2\"").arg(QString::fromLatin1(prop), value);
        break;
    }
    if (const QString reason = hiddenReason(o); !reason.isEmpty())
        s += QStringLiteral(" (%1)").arg(reason);
    const QVariant enabled = o->property("enabled");
    if (enabled.isValid() && !enabled.toBool())
        s += QStringLiteral(" (disabled)");
    return s;
}

namespace {

/// @brief How deep variantToJson() descends into lists, maps and gadgets; deeper values become "<TypeName>".
constexpr int kMaxJsonDepth = 16;

/// @brief How many parents a cell's `parent` path names at most (design 0082), so a model
///        whose parent() loops still ends.
constexpr int kMaxCellDepth = 64;

/// @brief How many ranges of a selection variantToJson() writes (design 0082).
constexpr qsizetype kMaxSelectionRanges = 50;

/// @brief The rows of @p index and its parents up to the top level, top first, as
///        `parent` in object_invoke's cells: at most kMaxCellDepth, the nearest ones,
///        with @p truncated set when there were more.
QJsonArray rowPath(QModelIndex index, bool *truncated)
{
    QList<int> rows;
    while (index.isValid()) {
        if (rows.size() >= kMaxCellDepth) {
            *truncated = true;
            break;
        }
        rows.prepend(index.row());
        index = index.parent();
    }
    QJsonArray path;
    for (const int row : std::as_const(rows))
        path.append(row);
    return path;
}

/// @brief @p json with `parent` (when the cell isn't at the top level), `truncated` (when
///        the path was cut) and `model` added.
QJsonObject withParentAndModel(QJsonObject json, const QModelIndex &parent,
                               const QAbstractItemModel *model)
{
    bool truncated = false;
    const QJsonArray path = rowPath(parent, &truncated);
    if (!path.isEmpty())
        json.insert(QStringLiteral("parent"), path);
    if (truncated)
        json.insert(QStringLiteral("truncated"), true);
    json.insert(QStringLiteral("model"), idFor(model));
    return json;
}

/// @brief A model index as the cell object_invoke takes (design 0082), with its model;
///        null for an invalid index.
QJsonValue cellToJson(const QModelIndex &index)
{
    if (!index.isValid())
        return { QJsonValue::Null };
    return withParentAndModel(QJsonObject{ { QStringLiteral("row"), index.row() },
                                           { QStringLiteral("column"), index.column() } },
                              index.parent(), index.model());
}

/// @brief A selection range as {top, left, bottom, right}, with its parent and model.
QJsonValue rangeToJson(const QItemSelectionRange &range)
{
    if (!range.isValid())
        return { QJsonValue::Null };
    return withParentAndModel(QJsonObject{ { QStringLiteral("top"), range.top() },
                                           { QStringLiteral("left"), range.left() },
                                           { QStringLiteral("bottom"), range.bottom() },
                                           { QStringLiteral("right"), range.right() } },
                              range.parent(), range.model());
}

/// @brief A selection as a list of its ranges, at most kMaxSelectionRanges, then
///        {"more": n}.
QJsonValue selectionToJson(const QItemSelection &selection)
{
    QJsonArray ranges;
    for (const QItemSelectionRange &range : selection) {
        if (ranges.size() == kMaxSelectionRanges) {
            ranges.append(QJsonObject{
                    { QStringLiteral("more"), selection.size() - kMaxSelectionRanges } });
            break;
        }
        ranges.append(rangeToJson(range));
    }
    return ranges;
}

/// @brief Model indexes and selections as cells and ranges (design 0082); std::nullopt
///        for other types.
std::optional<QJsonValue> modelValueToJson(const QVariant &v)
{
    const QMetaType type = v.metaType();
    if (type == QMetaType::fromType<QModelIndex>())
        return cellToJson(v.value<QModelIndex>());
    if (type == QMetaType::fromType<QPersistentModelIndex>())
        return cellToJson(v.value<QPersistentModelIndex>());
    if (type == QMetaType::fromType<QItemSelection>())
        return selectionToJson(v.value<QItemSelection>());
    if (type == QMetaType::fromType<QItemSelectionRange>())
        return rangeToJson(v.value<QItemSelectionRange>());
    return std::nullopt;
}

/// @brief A placeholder for a value that can't be converted: "<TypeName>".
QJsonValue placeholderFor(QMetaType type)
{
    return QStringLiteral("<%1>").arg(QString::fromLatin1(type.name()));
}

/// @brief variantToJson() with the depth of nesting so far, within @p budget if there is one.
QJsonValue toJson(const QVariant &v, int depth, ValueBudget *budget);

/// @brief @p s, cut to the budget's length if there is a budget (design 0092).
QJsonValue stringWithin(const QString &s, ValueBudget *budget)
{
    if (!budget)
        return s;
    if (s.size() <= ValueBudget::kMaxChars) {
        budget->spend(s.size());
        return s;
    }
    budget->spend(ValueBudget::kMaxChars);
    budget->markCut();
    return s.left(ValueBudget::kMaxChars) + QStringLiteral("… (%1 characters)").arg(s.size());
}

/// @brief A byte array's text, decoding no more than the budget keeps (design 0092).
QJsonValue bytesWithin(const QByteArray &bytes, ValueBudget *budget)
{
    // At most 4 bytes per character in UTF-8: enough bytes for the characters kept.
    constexpr qsizetype kMaxBytes = 4 * ValueBudget::kMaxChars;
    if (!budget || bytes.size() <= ValueBudget::kMaxChars)
        return stringWithin(QString::fromUtf8(bytes), budget);
    const QString text = QString::fromUtf8(bytes.first(std::min(bytes.size(), kMaxBytes)));
    budget->spend(ValueBudget::kMaxChars);
    budget->markCut();
    return text.left(ValueBudget::kMaxChars) + QStringLiteral("… (%1 bytes)").arg(bytes.size());
}

/// @brief The readable properties of a gadget, by name (values converted with toJson()).
QJsonObject gadgetToJson(const QVariant &v, const QMetaObject *mo, int depth, ValueBudget *budget)
{
    QJsonObject o;
    for (int i = 0; i < mo->propertyCount(); ++i) {
        const QMetaProperty p = mo->property(i);
        if (p.isReadable()) {
            o.insert(QString::fromLatin1(p.name()),
                     toJson(p.readOnGadget(v.constData()), depth + 1, budget));
        }
    }
    return o;
}

/// @brief Geometry types as {x, y} / {width, height} / {x, y, width, height}; std::nullopt for other types.
std::optional<QJsonValue> geometryToJson(const QVariant &v)
{
    const auto rect = [](const QRectF &r) {
        return QJsonObject{ { QStringLiteral("x"), r.x() },
                            { QStringLiteral("y"), r.y() },
                            { QStringLiteral("width"), r.width() },
                            { QStringLiteral("height"), r.height() } };
    };
    switch (v.metaType().id()) {
    case QMetaType::QPoint:
    case QMetaType::QPointF: {
        const QPointF p = v.toPointF();
        return QJsonObject{ { QStringLiteral("x"), p.x() }, { QStringLiteral("y"), p.y() } };
    }
    case QMetaType::QSize:
    case QMetaType::QSizeF: {
        const QSizeF s = v.toSizeF();
        return QJsonObject{ { QStringLiteral("width"), s.width() },
                            { QStringLiteral("height"), s.height() } };
    }
    case QMetaType::QRect:
    case QMetaType::QRectF:
        return rect(v.toRectF());
    default:
        return std::nullopt;
    }
}

/// @brief @p value as QMetaEnum takes it: quint64 since Qt 6.9, int before.
///
/// Converting a negative value to quint64 sign-extends it, which Qt 6.9 expects.
auto metaEnumValue(int value)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    return static_cast<quint64>(value);
#else
    return value;
#endif
}

/// @brief An enum or flags value as its key name(s), or its number if it has no key.
QJsonValue enumToJson(const QVariant &v)
{
    const QMetaType type = v.metaType();
    int value = 0;
    if (!QMetaType::convert(type, v.constData(), QMetaType::fromType<int>(), &value))
        value = v.toInt();
    if (const auto e = metaEnumFor(type)) {
        if (e->isFlag())
            return QString::fromLatin1(e->valueToKeys(metaEnumValue(value)));
        if (const char *key = e->valueToKey(metaEnumValue(value)))
            return QString::fromLatin1(key);
    }
    return value;
}

/// @brief A map, list or gadget converted element by element; std::nullopt for other types.
///
/// Elements are converted as they would be on their own (a list of gadgets,
/// say), rather than to null. Any registered container converts to a
/// QVariantMap or QVariantList.
std::optional<QJsonValue> compositeToJson(const QVariant &v, int depth, ValueBudget *budget)
{
    const QMetaType type = v.metaType();
    const bool isMap = v.canConvert<QVariantMap>();
    const bool isList = !isMap && v.canConvert<QVariantList>();
    const bool isGadget = (type.flags() & QMetaType::IsGadget) && type.metaObject();
    if (!isMap && !isList && !isGadget)
        return std::nullopt;
    if (depth >= kMaxJsonDepth)
        return placeholderFor(type);
    if (isGadget)
        return gadgetToJson(v, type.metaObject(), depth, budget);
    // With a budget, the elements past kMaxElements aren't converted (design 0092).
    const auto more = [budget](qsizetype converted, qsizetype size) {
        if (!budget || converted < ValueBudget::kMaxElements || converted == size)
            return false;
        budget->markCut();
        return true;
    };
    if (isMap) {
        QJsonObject o;
        const QVariantMap map = v.toMap();
        qsizetype converted = 0;
        for (auto it = map.begin(); it != map.end(); ++it, ++converted) {
            if (more(converted, map.size())) {
                o.insert(QStringLiteral("…"),
                         QStringLiteral("%1 more").arg(map.size() - converted));
                break;
            }
            o.insert(it.key(), toJson(it.value(), depth + 1, budget));
        }
        return o;
    }
    QJsonArray a;
    const QVariantList list = v.toList();
    for (qsizetype i = 0; i < list.size(); ++i) {
        if (more(i, list.size())) {
            a.append(QStringLiteral("… %1 more").arg(list.size() - i));
            break;
        }
        a.append(toJson(list.at(i), depth + 1, budget));
    }
    return a;
}

QJsonValue toJson(const QVariant &v, int depth, ValueBudget *budget)
{
    if (budget && budget->full()) {
        budget->markCut();
        return notReadValue();
    }
    if (budget)
        budget->spend(8); // a scalar's text, or a container's brackets: roughly
    if (!v.isValid())
        return { QJsonValue::Null };
    const QMetaType type = v.metaType();
    if (auto geometry = geometryToJson(v))
        return *geometry;
    if (auto modelValue = modelValueToJson(v))
        return *modelValue;
    switch (type.id()) {
    case QMetaType::QJsonValue:
        return v.toJsonValue(); // converted already, such as a signal's cell (design 0082)
    case QMetaType::QUrl:
        return stringWithin(v.toUrl().toString(), budget);
    case QMetaType::QByteArray:
        return bytesWithin(v.toByteArray(), budget);
    case QMetaType::QString:
        return stringWithin(v.toString(), budget);
    default:
        break;
    }
    if (type.flags() & QMetaType::IsEnumeration)
        return enumToJson(v);
    if (type.id() == QMetaType::QObjectStar || (type.flags() & QMetaType::PointerToQObject)) {
        const auto *o = v.value<QObject *>();
        return o ? QJsonValue(idFor(o)) : QJsonValue(QJsonValue::Null);
    }
    // A JavaScript value (a QML `property var`) as what it holds; it would
    // otherwise convert to an empty map.
    if (auto plain = JsValues::unwrap(v)) {
        if (depth >= kMaxJsonDepth)
            return placeholderFor(type);
        return toJson(*plain, depth + 1, budget);
    }
    if (auto composite = compositeToJson(v, depth, budget))
        return *composite;

    QJsonValue j = QJsonValue::fromVariant(v);
    if (j.isString())
        return stringWithin(j.toString(), budget);
    if (!j.isNull() || v.isNull())
        return j;
    if (v.canConvert<QString>())
        return stringWithin(v.toString(), budget);
    // As Qt would print it, if it can be printed (design 0100).
    if (type.hasRegisteredDebugStreamOperator()) {
        QString text;
        {
            QDebug debug(&text);
            debug.nospace();
            QMetaType(type).debugStream(debug, v.constData()); // not a const member
        }
        return stringWithin(text, budget);
    }
    return QStringLiteral("<%1: no text form>").arg(QString::fromLatin1(type.name()));
}

} // namespace

QJsonValue variantToJson(const QVariant &v)
{
    return toJson(v, 0, nullptr);
}

QJsonValue variantToJson(const QVariant &v, ValueBudget &budget)
{
    return toJson(v, 0, &budget);
}

QString notReadValue()
{
    return QStringLiteral("… not read: the reply is full");
}

namespace {

/// @brief What a JavaScript value holds, or @p v itself.
QVariant plainValue(const QVariant &v)
{
    if (auto plain = JsValues::unwrap(v))
        return *plain;
    return v;
}

/// @brief Whether @p type is a gadget's, read by its properties.
bool isGadgetType(QMetaType type)
{
    return (type.flags() & QMetaType::IsGadget) && type.metaObject();
}

/// @brief Whether toJson() shows @p v as one value, not as its elements: a string, a
///        number, an enum, an object, geometry and the like.
bool isLeaf(const QVariant &v)
{
    const QMetaType type = v.metaType();
    if (!v.isValid() || geometryToJson(v) || modelValueToJson(v))
        return true;
    switch (type.id()) {
    case QMetaType::QUrl:
    case QMetaType::QByteArray:
    case QMetaType::QString:
        return true;
    default:
        break;
    }
    return (type.flags() & (QMetaType::IsEnumeration | QMetaType::PointerToQObject))
            || type.id() == QMetaType::QObjectStar;
}

/// @brief @p from moved back to the start of the character it falls inside.
qsizetype charStart(const QString &s, qsizetype from)
{
    return from > 0 && from < s.size() && s.at(from).isLowSurrogate() ? from - 1 : from;
}

/// @brief @p from moved back to the start of the UTF-8 sequence it falls inside.
qsizetype utf8Start(const QByteArray &b, qsizetype from)
{
    if (from <= 0 || from >= b.size())
        return from;
    const auto continues = [&b](qsizetype i) {
        return (static_cast<unsigned char>(b.at(i)) & 0xC0U) == 0x80U;
    };
    qsizetype i = from;
    while (i > 0 && from - i < 3 && continues(i))
        --i;
    return continues(i) ? from : i; // not UTF-8: as asked
}

/// @brief Sets @p part's size and checks @p from against it.
bool startPart(ValuePart &part, QString unit, qsizetype size, qsizetype from)
{
    part.unit = std::move(unit);
    part.size = size;
    part.from = from;
    if (from > 0 && from >= size) {
        part.error = QStringLiteral("\"from\" is %1, past the end: the value has %2 %3.")
                             .arg(from)
                             .arg(size)
                             .arg(part.unit);
        return false;
    }
    return true;
}

/// @brief The elements of @p part from part.from on, converted by @p convert(i) within
///        @p budget, as many as the budget allows; the ones cut are named by @p keyOf(i).
template <typename Convert, typename KeyOf>
QList<QPair<QString, QJsonValue>> partElements(ValuePart &part, ValueBudget &budget,
                                               Convert convert, KeyOf keyOf)
{
    QList<QPair<QString, QJsonValue>> out;
    const bool wasCut = budget.takeCut();
    qsizetype i = part.from;
    for (; i < part.size && i - part.from < ValueBudget::kMaxElements; ++i) {
        if (budget.full() && i > part.from)
            break; // the rest is the next part's
        QJsonValue value = convert(i);
        if (budget.takeCut())
            part.cutInside << keyOf(i);
        out.append({ keyOf(i), std::move(value) });
    }
    part.to = i;
    if (wasCut)
        budget.markCut();
    return out;
}

} // namespace

namespace {

/// @brief The part of @p bytes from @p from on, decoded as UTF-8 without splitting a
///        character.
ValuePart bytesPart(const QByteArray &bytes, qsizetype from, ValueBudget &budget)
{
    ValuePart part;
    if (!startPart(part, QStringLiteral("bytes"), bytes.size(), from))
        return part;
    part.from = utf8Start(bytes, from);
    part.to = utf8Start(bytes, std::min(bytes.size(), part.from + ValueBudget::kMaxChars));
    if (part.to <= part.from) // one long sequence that isn't UTF-8: cut where asked
        part.to = std::min(bytes.size(), part.from + ValueBudget::kMaxChars);
    budget.spend(part.to - part.from);
    part.value = QString::fromUtf8(bytes.mid(part.from, part.to - part.from));
    return part;
}

/// @brief The part of @p text from @p from on, without splitting a surrogate pair.
ValuePart textPart(const QString &text, qsizetype from, ValueBudget &budget)
{
    ValuePart part;
    if (!startPart(part, QStringLiteral("characters"), text.size(), from))
        return part;
    part.from = charStart(text, from);
    part.to = charStart(text, std::min(text.size(), part.from + ValueBudget::kMaxChars));
    if (part.to <= part.from)
        part.to = std::min(text.size(), part.from + 2);
    budget.spend(part.to - part.from);
    part.value = text.mid(part.from, part.to - part.from);
    return part;
}

/// @brief The keys of @p map from @p from on, in order, with their values.
ValuePart mapPart(const QVariantMap &map, qsizetype from, ValueBudget &budget)
{
    ValuePart part;
    const QStringList keys = map.keys();
    if (!startPart(part, QStringLiteral("keys"), keys.size(), from))
        return part;
    QJsonObject o;
    const auto elements = partElements(
            part, budget, [&](qsizetype i) { return toJson(map.value(keys.at(i)), 1, &budget); },
            [&](qsizetype i) { return keys.at(i); });
    for (const auto &[key, element] : elements)
        o.insert(key, element);
    part.value = o;
    return part;
}

/// @brief The elements of @p list from @p from on.
ValuePart listPart(const QVariantList &list, qsizetype from, ValueBudget &budget)
{
    ValuePart part;
    if (!startPart(part, QStringLiteral("elements"), list.size(), from))
        return part;
    QJsonArray a;
    const auto elements = partElements(
            part, budget, [&](qsizetype i) { return toJson(list.at(i), 1, &budget); },
            [](qsizetype i) { return QString::number(i); });
    for (const auto &element : elements)
        a.append(element.second);
    part.value = a;
    return part;
}

/// @brief The part of a value that toJson() shows as one JSON value, @p shown: a string's
///        characters, an array's elements or an object's keys; anything else whole.
ValuePart shownPart(const QVariant &v, const QJsonValue &shown, qsizetype from, ValueBudget &budget)
{
    if (shown.isString())
        return textPart(shown.toString(), from, budget);
    if (v.metaType().id() == QMetaType::QJsonValue && shown.isArray())
        return listPart(shown.toArray().toVariantList(), from, budget);
    if (v.metaType().id() == QMetaType::QJsonValue && shown.isObject())
        return mapPart(shown.toObject().toVariantMap(), from, budget);
    ValuePart part;
    part.value = toJson(v, 0, &budget); // a number, a gadget, geometry: read whole
    return part;
}

/// @brief What @p key names in @p j, an object's key or an array's index, as a variant.
std::optional<QVariant> jsonChild(const QJsonValue &j, const QString &key, const QString &typeName,
                                  QString *error)
{
    if (j.isObject() && j.toObject().contains(key))
        return QVariant::fromValue(j.toObject().value(key));
    if (j.isObject()) {
        *error = QStringLiteral("The %1 has no key \"%2\"; its keys are: %3.")
                         .arg(typeName, key, j.toObject().keys().join(QStringLiteral(", ")));
        return std::nullopt;
    }
    bool ok = false;
    const qsizetype i = key.toLongLong(&ok);
    if (j.isArray() && ok && i >= 0 && i < j.toArray().size())
        return QVariant::fromValue(j.toArray().at(i));
    if (j.isArray()) {
        *error = QStringLiteral("\"%1\" isn't an index of the list: it has %2 elements.")
                         .arg(key)
                         .arg(j.toArray().size());
        return std::nullopt;
    }
    *error = QStringLiteral("The %1 has no parts to read \"%2\" in.").arg(typeName, key);
    return std::nullopt;
}

/// @brief The property @p key of the gadget @p v.
std::optional<QVariant> gadgetChild(const QVariant &v, const QString &key, QString *error)
{
    const QMetaObject *mo = v.metaType().metaObject();
    const int index = mo->indexOfProperty(key.toLatin1().constData());
    if (index >= 0)
        return mo->property(index).readOnGadget(v.constData());
    QStringList names;
    for (int i = 0; i < mo->propertyCount(); ++i)
        names << QString::fromLatin1(mo->property(i).name());
    *error = QStringLiteral("The %1 has no property \"%2\"; it has: %3.")
                     .arg(QString::fromLatin1(v.metaType().name()), key,
                          names.join(QStringLiteral(", ")));
    return std::nullopt;
}

/// @brief The value of @p key in @p map, named @p typeName.
std::optional<QVariant> mapChild(const QVariantMap &map, const QString &key,
                                 const QString &typeName, QString *error)
{
    if (map.contains(key))
        return map.value(key);
    QStringList keys = map.keys();
    const qsizetype count = keys.size();
    if (count > 20)
        keys = keys.mid(0, 20) << QStringLiteral("… %1 more").arg(count - 20);
    *error = QStringLiteral("The %1 has no key \"%2\"; its keys are: %3.")
                     .arg(typeName, key, keys.join(QStringLiteral(", ")));
    return std::nullopt;
}

/// @brief The element @p key of @p list, named @p typeName.
std::optional<QVariant> listChild(const QVariantList &list, const QString &key,
                                  const QString &typeName, QString *error)
{
    bool ok = false;
    const qsizetype i = key.toLongLong(&ok);
    if (ok && i >= 0 && i < list.size())
        return list.at(i);
    *error = QStringLiteral("\"%1\" isn't an index of the %2: it has %3 elements.")
                     .arg(key, typeName)
                     .arg(list.size());
    return std::nullopt;
}

/// @brief The part @p key of @p v, a value toJson() shows as one JSON value: geometry or a
///        model index, by the JSON it shows as; anything else has no parts.
std::optional<QVariant> leafChild(const QVariant &v, const QString &key, const QString &typeName,
                                  QString *error)
{
    if (auto geometry = geometryToJson(v))
        return jsonChild(*geometry, key, typeName, error);
    if (auto modelValue = modelValueToJson(v))
        return jsonChild(*modelValue, key, typeName, error);
    const QMetaType type = v.metaType();
    if (type.id() == QMetaType::QObjectStar || (type.flags() & QMetaType::PointerToQObject)) {
        *error = QStringLiteral("It's an object: inspect it with its own spec, %1.")
                         .arg(toJson(v, 0, nullptr).toString());
        return std::nullopt;
    }
    *error = QStringLiteral("The %1 has no parts to read \"%2\" in.").arg(typeName, key);
    return std::nullopt;
}

} // namespace

ValuePart valuePart(const QVariant &value, qsizetype from, ValueBudget &budget)
{
    const QVariant v = plainValue(value);
    const QMetaType type = v.metaType();
    if (type.id() == QMetaType::QByteArray)
        return bytesPart(v.toByteArray(), from, budget);
    if (type.id() == QMetaType::QJsonValue)
        return shownPart(v, v.toJsonValue(), from, budget);
    if (isGadgetType(type) || isLeaf(v))
        return shownPart(v, toJson(v, 0, nullptr), from, budget);
    if (v.canConvert<QVariantMap>())
        return mapPart(v.toMap(), from, budget);
    if (v.canConvert<QVariantList>())
        return listPart(v.toList(), from, budget);
    return shownPart(v, toJson(v, 0, nullptr), from, budget);
}

std::optional<QVariant> valueChild(const QVariant &value, const QString &key, QString *error)
{
    const QVariant v = plainValue(value);
    const QMetaType type = v.metaType();
    const QString typeName = QString::fromLatin1(type.name());
    if (type.id() == QMetaType::QJsonValue)
        return jsonChild(v.toJsonValue(), key, typeName, error);
    if (isLeaf(v))
        return leafChild(v, key, typeName, error);
    if (isGadgetType(type))
        return gadgetChild(v, key, error);
    if (v.canConvert<QVariantMap>())
        return mapChild(v.toMap(), key, typeName, error);
    if (v.canConvert<QVariantList>())
        return listChild(v.toList(), key, typeName, error);
    *error = QStringLiteral("The %1 has no parts to read \"%2\" in.").arg(typeName, key);
    return std::nullopt;
}
} // namespace Sonde::ObjectTree

namespace Sonde::JsValues {

namespace {

/// @brief The unwrapper the Quick library set, if any.
Unwrapper &unwrapper()
{
    static Unwrapper u;
    return u;
}

/// @brief The engine check the Quick library set, if any.
EngineCheck &engineCheck()
{
    static EngineCheck check;
    return check;
}

} // namespace

void setUnwrapper(Unwrapper u)
{
    SONDE_CHECK_GUI_THREAD();
    unwrapper() = std::move(u);
}

std::optional<QVariant> unwrap(const QVariant &value)
{
    const Unwrapper &u = unwrapper();
    return u ? u(value) : std::nullopt;
}

void setEngineCheck(EngineCheck hasEngine)
{
    engineCheck() = std::move(hasEngine);
}

QVariant readProperty(const QObject *object, const QMetaProperty &property)
{
    // By name first, which rules out nearly every property at its first letters.
    if (qstrcmp(property.name(), "fontInfo") == 0
        && qstrcmp(property.typeName(), "QJSValue") == 0) {
        const EngineCheck &hasEngine = engineCheck();
        if (hasEngine && !hasEngine(object))
            return { };
    }
    return property.read(object);
}

} // namespace Sonde::JsValues

namespace Sonde::ObjectTree {

namespace {

bool convertJson(const QJsonValue &json, QMetaType type, QVariant *out, QString *error);

/// @brief jsonToVariant() for a gadget: a default-constructed @p type with each key of @p json written to
///        the property of that name. Read-only properties are skipped, so what variantToJson() gives can
///        be passed back; a key that names no property is an error.
bool jsonToGadget(const QJsonObject &json, QMetaType type, QVariant *out, QString *error)
{
    const QMetaObject *mo = type.metaObject();
    QVariant gadget(type);
    for (auto it = json.begin(); it != json.end(); ++it) {
        const int index = mo->indexOfProperty(it.key().toLatin1().constData());
        if (index < 0) {
            if (error) {
                QStringList names;
                for (int i = 0; i < mo->propertyCount(); ++i)
                    names << QString::fromLatin1(mo->property(i).name());
                *error = QStringLiteral("%1 has no property '%2' (it has: %3)")
                                 .arg(QString::fromLatin1(type.name()), it.key(),
                                      names.join(QStringLiteral(", ")));
            }
            return false;
        }
        const QMetaProperty p = mo->property(index);
        if (!p.isWritable())
            continue;
        QVariant value;
        if (!convertJson(it.value(), p.metaType(), &value, error))
            return false;
        p.writeOnGadget(gadget.data(), std::move(value));
    }
    *out = std::move(gadget);
    return true;
}

} // namespace

namespace {

/// @brief Stores @p message in @p error (which may be null) and returns false.
bool fail(QString *error, const QString &message)
{
    if (error)
        *error = message;
    return false;
}

/// @brief @p json as compact JSON text, inside brackets, as conversion errors show a value.
QString jsonText(const QJsonValue &json)
{
    return QString::fromUtf8(QJsonDocument(QJsonArray{ json }).toJson(QJsonDocument::Compact));
}

/// @brief Reads the number @p key of @p o.
/// @return False, with @p error set, if it is missing or not a number: a missing field is
///         not 0 (design 0092).
bool numberField(const QJsonObject &o, const char *key, double *out, QString *error)
{
    const QJsonValue v = o.value(QLatin1StringView(key));
    if (!v.isDouble()) {
        return fail(error,
                    QStringLiteral("'%1' is missing or not a number").arg(QLatin1StringView(key)));
    }
    *out = v.toDouble();
    return true;
}

/// @brief Reads the number @p key of @p o as an int.
/// @return False, with @p error set, if it is missing, not a number, or outside int's range
///         (converting it would be undefined behaviour).
bool intField(const QJsonObject &o, const char *key, int *out, QString *error)
{
    double d = 0;
    if (!numberField(o, key, &d, error))
        return false;
    if (!std::isfinite(d) || d < std::numeric_limits<int>::min()
        || d > std::numeric_limits<int>::max()) {
        return fail(
                error,
                QStringLiteral("'%1' is out of range for an integer").arg(QLatin1StringView(key)));
    }
    *out = static_cast<int>(d);
    return true;
}

/// @brief Reads the fields @p keys of @p o into @p out, in order, as numbers (Field = double)
///        or ints.
template <typename Field, std::size_t N>
bool fields(const QJsonObject &o, const std::array<const char *, N> &keys,
            std::array<Field, N> *out, QString *error)
{
    for (std::size_t i = 0; i < N; ++i) {
        if constexpr (std::is_same_v<Field, int>) {
            if (!intField(o, keys.at(i), &out->at(i), error))
                return false;
        } else {
            if (!numberField(o, keys.at(i), &out->at(i), error))
                return false;
        }
    }
    return true;
}

/// @brief jsonToVariant() for the geometry types; std::nullopt if @p type isn't one. Every
///        field must be given, as a number (design 0092).
std::optional<bool> jsonToGeometry(const QJsonValue &json, QMetaType type, QVariant *out,
                                   QString *error)
{
    static constexpr std::array<const char *, 2> xy{ "x", "y" };
    static constexpr std::array<const char *, 2> wh{ "width", "height" };
    static constexpr std::array<const char *, 4> xywh{ "x", "y", "width", "height" };
    const int id = type.id();
    const bool point = id == QMetaType::QPoint || id == QMetaType::QPointF;
    const bool size = id == QMetaType::QSize || id == QMetaType::QSizeF;
    const bool rect = id == QMetaType::QRect || id == QMetaType::QRectF;
    if (!point && !size && !rect)
        return std::nullopt;
    if (!json.isObject()) {
        QString fields = QStringLiteral("x, y, width and height");
        if (point) {
            fields = QStringLiteral("x and y");
        } else if (size) {
            fields = QStringLiteral("width and height");
        }
        return fail(error,
                    QStringLiteral("Cannot convert %1 to %2: give an object with %3")
                            .arg(jsonText(json), QString::fromLatin1(type.name()), fields));
    }
    const QJsonObject o = json.toObject();
    const auto converted = [&](const QString &why) {
        return fail(error,
                    QStringLiteral("Cannot convert to %1: %2")
                            .arg(QString::fromLatin1(type.name()), why));
    };
    QString why;
    std::array<double, 2> d2{ };
    std::array<double, 4> d4{ };
    std::array<int, 2> i2{ };
    std::array<int, 4> i4{ };
    switch (id) {
    case QMetaType::QPointF:
        if (!fields<double, 2>(o, xy, &d2, &why))
            return converted(why);
        *out = QPointF(d2.at(0), d2.at(1));
        return true;
    case QMetaType::QSizeF:
        if (!fields<double, 2>(o, wh, &d2, &why))
            return converted(why);
        *out = QSizeF(d2.at(0), d2.at(1));
        return true;
    case QMetaType::QRectF:
        if (!fields<double, 4>(o, xywh, &d4, &why))
            return converted(why);
        *out = QRectF(d4.at(0), d4.at(1), d4.at(2), d4.at(3));
        return true;
    case QMetaType::QPoint:
        if (!fields<int, 2>(o, xy, &i2, &why))
            return converted(why);
        *out = QPoint(i2.at(0), i2.at(1));
        return true;
    case QMetaType::QSize:
        if (!fields<int, 2>(o, wh, &i2, &why))
            return converted(why);
        *out = QSize(i2.at(0), i2.at(1));
        return true;
    default: // QRect
        if (!fields<int, 4>(o, xywh, &i4, &why))
            return converted(why);
        *out = QRect(i4.at(0), i4.at(1), i4.at(2), i4.at(3));
        return true;
    }
}

/// @brief jsonToVariant() for an enum or flags type given key name(s); std::nullopt if not applicable.
std::optional<bool> jsonToEnum(const QJsonValue &json, QMetaType type, QVariant *out,
                               QString *error)
{
    if (!(type.flags() & QMetaType::IsEnumeration) || !json.isString())
        return std::nullopt;
    const auto e = metaEnumFor(type);
    if (!e)
        return std::nullopt;
    bool ok = false;
    const QByteArray key = json.toString().toLatin1();
    const int value = e->isFlag() ? e->keysToValue(key.constData(), &ok)
                                  : e->keyToValue(key.constData(), &ok);
    if (!ok) {
        return fail(error,
                    QStringLiteral("'%1' is not a valid %2")
                            .arg(json.toString(), QString::fromLatin1(type.name())));
    }
    QVariant v(type);
    QMetaType::convert(QMetaType::fromType<int>(), &value, type, v.data());
    *out = std::move(v);
    return true;
}

/// @brief jsonToVariant() for a QObject pointer type, given an object spec or null.
bool jsonToObjectPointer(const QJsonValue &json, QMetaType type, QVariant *out, QString *error)
{
    if (json.isNull()) {
        *out = QVariant(type, nullptr);
        return true;
    }
    QObject *target = findObject(json.toString(), error);
    if (!target)
        return false;
    QVariant v = QVariant::fromValue(target);
    if (!v.convert(type)) {
        return fail(error,
                    QStringLiteral("%1 is not a %2")
                            .arg(describe(target), QString::fromLatin1(type.name())));
    }
    *out = std::move(v);
    return true;
}

/// @brief jsonToVariant(), writing the value to @p out and why it failed to @p error.
bool convertJson(const QJsonValue &json, QMetaType type, QVariant *out, QString *error)
{
    if (type.id() == QMetaType::QVariant) {
        *out = json.toVariant();
        return true;
    }
    if (const auto handled = jsonToGeometry(json, type, out, error))
        return *handled;
    if (const auto handled = jsonToEnum(json, type, out, error))
        return *handled;
    if (type.flags() & QMetaType::PointerToQObject)
        return jsonToObjectPointer(json, type, out, error);
    if ((type.flags() & QMetaType::IsGadget) && type.metaObject() && json.isObject())
        return jsonToGadget(json.toObject(), type, out, error);

    QVariant v = json.toVariant();
    if (v.metaType() != type && !v.convert(type)) {
        return fail(error,
                    QStringLiteral("Cannot convert %1 to %2")
                            .arg(jsonText(json), QString::fromLatin1(type.name())));
    }
    *out = std::move(v);
    return true;
}

} // namespace

Expected<QVariant> jsonToVariant(const QJsonValue &json, QMetaType type)
{
    QVariant value;
    QString error;
    if (convertJson(json, type, &value, &error))
        return value;
    return failure(error);
}

namespace {

/// @brief The specs that name @p o by itself, shortest first: objectName, then class and
///        name, then class and a text property. A value with characters the spec syntax
///        can't hold (a '/', a bracket, a newline) is left out.
QStringList ownSpecs(const QObject *o)
{
    QStringList out;
    const auto usable = [](const QString &v) {
        return !v.isEmpty() && v.size() <= 80 && !v.contains(QLatin1Char('/'))
                && !v.contains(QLatin1Char('[')) && !v.contains(QLatin1Char(']'))
                && !v.contains(QLatin1Char('\n'));
    };
    const QString cls = specClassOf(o);
    // Names starting with "qt_" are Qt's own (a spin box's line edit), not the application's.
    const QString name = Detail::nameOf(o); // a copy, for another thread's (design 0119)
    if (usable(name) && !name.contains(QLatin1Char('#'))
        && !name.startsWith(QLatin1StringView("qt_"))) {
        out << QLatin1Char('#') + name;
        out << cls + QLatin1Char('#') + name;
    }
    static constexpr std::array<const char *, 5> texts{ "text", "title", "windowTitle",
                                                        "placeholderText", "accessibleName" };
    // An input field's text is what the user typed, not a label: it changes as the script runs.
    const bool editable = o->metaObject()->indexOfProperty("readOnly") >= 0;
    for (const char *prop : texts) {
        if (editable && qstrcmp(prop, "text") == 0)
            continue;
        const QVariant v = o->property(prop);
        if (!v.isValid() || !v.canConvert<QString>())
            continue;
        QString value = v.toString();
        value.remove(QLatin1Char('&')); // matching ignores mnemonics
        if (usable(value))
            out << QStringLiteral("%1[%2=%3]").arg(cls, QString::fromLatin1(prop), value);
    }
    return out;
}

/// @brief The objects in @p scope (and below) that @p spec's single segment matches, at
///        most two (enough to tell one from several).
QObjectList matchesIn(const QObjectList &scope, const QString &spec, const QObject *exclude)
{
    QObjectList found;
    const auto seg = parseSegment(spec, nullptr);
    if (!seg)
        return found;
    walk(scope, [&](QObject *o) {
        if (o != exclude && matches(o, *seg))
            found.append(o);
        return found.size() >= 2;
    });
    return found;
}

/// @brief The first of @p o's own specs that matches it and nothing else in @p scope.
QString uniqueIn(const QObject *o, const QObjectList &scope, const QObject *exclude)
{
    for (const QString &spec : ownSpecs(o)) {
        const QObjectList found = matchesIn(scope, spec, exclude);
        if (found.size() == 1 && found.first() == o)
            return spec;
    }
    return { };
}

} // namespace

QObject *treeParent(const QObject *object)
{
    if (!object)
        return nullptr;
    // A stand-in's parent is what it stands below (design 0052).
    if (QObject *owner = ObjectTree::standInParent(object))
        return owner;
    // A Qt Quick item's "parent" property is its visual parent, which the tree follows.
    const QVariant visual = object->property("parent");
    if (visual.isValid()) {
        if (auto *p = visual.value<QObject *>())
            return p;
    }
    return object->parent();
}

QString uniqueSpecFor(const QObject *object)
{
    SONDE_CHECK_GUI_THREAD();
    if (!object)
        return { };
    if (QString spec = uniqueIn(object, roots(), nullptr); !spec.isEmpty())
        return spec;
    // A path: the nearest ancestor that has a spec of its own, then this object below it.
    for (QObject *a = treeParent(object); a; a = treeParent(a)) {
        const QString anchor = uniqueIn(a, roots(), nullptr);
        if (anchor.isEmpty())
            continue;
        QString below = uniqueIn(object, children(a), a);
        if (below.isEmpty()) {
            // Below a named ancestor, the class alone may be enough.
            const QString cls = specClassOf(object);
            const QObjectList found = matchesIn(children(a), cls, a);
            if (found.size() == 1 && found.first() == object)
                below = cls;
        }
        // Checked the way find() reads it, so the path finds exactly this object.
        if (!below.isEmpty() && findObject(anchor + QLatin1Char('/') + below, nullptr) == object)
            return anchor + QLatin1Char('/') + below;
        return { }; // the nearest anchor doesn't tell it apart: a farther one won't either
    }
    return { };
}

} // namespace Sonde::ObjectTree

namespace Sonde::Detail {

QString idForAddress(const void *address)
{
    const auto key = reinterpret_cast<quintptr>(address);
    ObjectTree::Names &n = ObjectTree::names();
    const QMutexLocker lock(&n.mutex);
    const auto it = n.byAddress.constFind(key);
    if (it == n.byAddress.cend())
        return ObjectTree::formatId(key, 1);
    // A live object here is the one named; a gone one's successor is next.
    return ObjectTree::formatId(key, it->object ? it->generation : it->generation + 1);
}

} // namespace Sonde::Detail
