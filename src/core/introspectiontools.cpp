/// @file introspectiontools.cpp
/// @brief The object_tree / object_inspect / object_set / object_invoke tools.

#include "inputchanges_p.h"
#include "keptvalues_p.h"
#include "eventfilters_p.h"
#include "connections_p.h"
#include "jsvalues_p.h"
#include "modelargs_p.h"
#include "objectnames_p.h"
#include "objectspec_p.h"
#include "server_p.h"
#include "signalcapture_p.h"
#include "surfacetools_p.h"

#include "standin_p.h"
#include "tablerows_p.h"
#include "threadport_p.h"
#include "valuebudget_p.h"

#include <sonde/introspectiontools.h>
#include <sonde/objecttree.h>
#include <sonde/standin.h>
#include <sonde/schema.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QElapsedTimer>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QLocale>
#include <QtCore/QMetaMethod>
#include <QtCore/QMetaProperty>
#include <QtCore/QProperty>
#include <QtCore/QSet>
#include <QtCore/QThread>
#include <QtCore/QTimer>

#include <algorithm>
#include <cmath>
#include <variant>
#include <array>
#include <cstddef>

namespace Sonde {

using namespace ObjectTree;

namespace {

/// @brief Most arguments object_invoke passes (QMetaMethod::invoke's limit).
constexpr qsizetype kMaxInvokeArguments = 10;

/// @brief Whether @p o isn't shown: a false "visible" property, or a hidden provider's
///        reason (design 0108). An object of another thread isn't read from this one (0059).
bool isHidden(const QObject *o)
{
    // The visible property, or a provider's reason, such as a Qt Quick view's released
    // delegate (designs 0092, 0108).
    return !hiddenReason(o).isEmpty();
}

/// @brief "thread NAME", or "an unnamed thread", for a message about @p thread (threadOf()).
QString threadPhrase(const QString &thread)
{
    return thread == QLatin1StringView("an unnamed thread") ? thread
                                                            : QStringLiteral("thread ") + thread;
}

/// @brief Id, class and objectName of @p o, like describeBrief(), but safe on @p o's own
///        thread when that isn't the GUI thread.
QString briefOnAnyThread(const QObject *o)
{
    QString s = idFor(o) + QLatin1Char(' ') + QString::fromLatin1(o->metaObject()->className());
    if (!o->objectName().isEmpty())
        s += QLatin1Char('#') + o->objectName();
    return s;
}

/// @brief Runs @p work and finishes @p call with its result: at once for an object of this
///        thread, else on @p o's own thread, through its event loop (design 0059). If that
///        thread hasn't run it within @p server's guiResponseTimeout (0 waits), the call fails.
///        @p work must not touch the object tree: it may run on another thread.
void runOnObjectThread(const ToolCall &call, const Server &server, QObject *o,
                       std::function<ToolResult()> work)
{
    const QString thread = threadOf(o);
    if (thread.isEmpty()) {
        call.finish(work());
        return;
    }
    const auto port = Detail::portForThread(o->thread());
    if (port) {
        // A thread without an event loop that pumps a port (design 0062): queued there, and
        // run at its next pump(). The object may be deleted on its thread before that.
        // The request is owned by the queue, or freed on return; the analyzer loses track of
        // a std::function inside another (libc++'s __f_).
        // NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks)
        port->post({ [guard = QPointer<QObject>(o), call, work = std::move(work)] {
                        if (guard)
                            call.finish(work());
                    },
                     [call] { call.fail(QStringLiteral("The thread has ended")); } });
        // NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)
    } else {
        // Posted to the object: if it is deleted first, the work never runs, and the limit
        // answers.
        QMetaObject::invokeMethod(
                o, [call, work = std::move(work)] { call.finish(work()); }, Qt::QueuedConnection);
    }
    const std::chrono::milliseconds limit = server.limits().guiResponseTimeout;
    if (limit <= std::chrono::milliseconds::zero())
        return;
    QTimer::singleShot(limit, call.context(),
                       [call, who = describeBrief(o), thread, limit, pumped = port != nullptr] {
                           const QString seconds = QString::number(
                                   static_cast<double>(limit.count()) / 1000.0, 'f', 1);
                           call.finish(ToolResult::error(
                                   pumped ? QStringLiteral("%1 lives on %2, which didn't pump its "
                                                           "port within %3 s: it may be busy, or "
                                                           "waiting with no wake set. If it pumps "
                                                           "later, the request still runs.")
                                                    .arg(who, threadPhrase(thread), seconds)
                                          : QStringLiteral("%1 lives on %2, which didn't run the "
                                                           "request within %3 s: it may have no "
                                                           "event loop (a QThread whose run() "
                                                           "doesn't call exec()), or be busy. If "
                                                           "it runs the request later, it still "
                                                           "happens.")
                                                    .arg(who, threadPhrase(thread), seconds)));
                       });
}

/// @brief Reads, or with @p name writes @p value then reads, object @p id of @p port on
///        the port's thread (design 0062); then refreshes stand-in @p o and runs @p then,
///        here. If the thread doesn't pump within @p server's guiResponseTimeout, the call
///        fails; so it does if the object was removed, or its write function threw.
void onPortObject(const ToolCall &call, const Server &server, QObject *o,
                  const std::shared_ptr<Detail::PortState> &port, std::uint64_t id,
                  const QString &name, const std::optional<Value> &value,
                  std::function<void(bool written)> then)
{
    const QObject *context = call.context();
    // Back to the server's thread through its link, never through the call's context: the
    // limit below may end the call, and delete its context, before the port pumps.
    const std::shared_ptr<HomeLink> home = ServerPrivate::get(&server)->homeLink;
    // As in runOnObjectThread(): owned by the queue or freed on return.
    // NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks)
    const auto request = std::make_shared<Detail::PortRequestState>(
            (value ? QStringLiteral("%1 of %2 on %3").arg(call.toolName(), name, describeBrief(o))
                   : QStringLiteral("%1 on %2").arg(call.toolName(), describeBrief(o)))
                    .toStdString());
    const bool posted =
            port->post({ [port, id, name = name.toStdString(), value, home, call,
                          standIn = QPointer<QObject>(o), then = std::move(then), request] {
                            if (!port->begin(request))
                                return; // the call gave up on it
                            bool written = false;
                            std::string thrown;
                            if (value)
                                written = port->writeObject(id, name, *value, &thrown);
                            const bool there = port->readObject(id);
                            // Back on the server's thread, unless the server or the call has ended.
                            home->post([call, standIn, name, written, there, thrown, then] {
                                if (!there) {
                                    call.fail(QStringLiteral("The object was removed from its "
                                                             "thread's port"));
                                    return;
                                }
                                if (!thrown.empty()) {
                                    // Its reason, as a method's throw is (design 0187).
                                    call.fail(QStringLiteral("%1 couldn't set '%2': %3")
                                                      .arg(standIn ? describeBrief(standIn)
                                                                   : QStringLiteral("It"),
                                                           QString::fromStdString(name),
                                                           QString::fromStdString(thrown)));
                                    return;
                                }
                                if (auto *s = qobject_cast<Detail::StandIn *>(standIn.data()))
                                    s->reread();
                                if (standIn && !call.isFinished())
                                    then(written);
                            });
                        },
                         [call] { call.fail(QStringLiteral("The thread has ended")); } });
    // NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)
    if (!posted) {
        call.fail(QStringLiteral("The thread has ended"));
        return;
    }
    Detail::failIfNotPumped(call, server, context, o, port, request);
}

/// @brief Resolves the "object" argument, or explains why it can't.
QObject *argumentObject(const QJsonObject &args, QString *error)
{
    const auto o = find(args.value(QStringLiteral("object")).toString());
    if (!o) {
        *error = o.error().message;
        return nullptr;
    }
    return *o;
}

// --- object_tree ---------------------------------------------------------

/// @brief Prints an object tree as indented describe() lines, with the
///        object_tree tool's limits and filters.
class TreePrinter
{
public:
    /// @brief Reads the depth, maxNodes, visibleOnly and className arguments.
    ///
    /// A className search looks in hidden subtrees too unless visibleOnly is
    /// given: a closed menu is hidden, but its actions are what such a search
    /// is usually for.
    explicit TreePrinter(const QJsonObject &args)
        : m_maxDepth(qBound(0, args.value(QStringLiteral("depth")).toInt(8), 64)),
          m_maxNodes(qBound(1, args.value(QStringLiteral("maxNodes")).toInt(500), 20000)),
          m_className(args.value(QStringLiteral("className")).toString()),
          m_visibleOnly(args.value(QStringLiteral("visibleOnly")).toBool(m_className.isEmpty())),
          m_visibleOnlyAsked(args.value(QStringLiteral("visibleOnly")).toBool(false))
    {
    }

    /// @brief Where @p o is, for a match listed on its own: its nearest ancestor that isn't
    ///        one of Qt's "qt_" helpers or a plain QWidget or QQuickItem with no name; a Qt
    ///        Quick item's visual parent counts as its parent. nullptr if none.
    static const QObject *placeOf(const QObject *o)
    {
        const auto parentOf = [](const QObject *x) -> const QObject * {
            if (x->parent())
                return x->parent();
            return x->property("parent").value<QObject *>(); // a Qt Quick item's visual parent
        };
        const auto says = [](const QObject *x) {
            if (x->objectName().startsWith(QLatin1StringView("qt_")))
                return false;
            const char *cls = x->metaObject()->className();
            return !x->objectName().isEmpty()
                    || (qstrcmp(cls, "QWidget") != 0 && qstrcmp(cls, "QQuickItem") != 0);
        };
        int steps = 0;
        for (const QObject *a = parentOf(o); a && steps < kMaxPlaceSteps;
             a = parentOf(a), ++steps) {
            if (a == QCoreApplication::instance())
                return nullptr;
            if (says(a))
                return a;
        }
        return nullptr;
    }

    /// @brief Adds where @p o is to its line, a match printed on its own: two panes' scroll
    ///        bars look alike (design 0100).
    void addPlace(const QObject *o)
    {
        if (const QObject *place = placeOf(o))
            m_lines.last() += QStringLiteral(" in ") + describeBrief(place);
    }

    /// @brief How far up placeOf() looks.
    static constexpr int kMaxPlaceSteps = 64;

    /// @brief Prints @p o and its descendants.
    void visit(QObject *o, int depth, int indent)
    {
        if (m_truncated || m_seen.contains(o))
            return;
        m_seen.insert(o);
        if (m_visibleOnly && isHidden(o)) {
            noteHidden(o);
            return;
        }
        const bool print = m_className.isEmpty() || isOfClass(o, m_className);
        if (!print)
            noteNamespaced(o);
        if (print && !addLine(o, indent))
            return;
        if (print && !m_className.isEmpty() && indent == 0)
            addPlace(o);
        const QObjectList kids = children(o);
        if (depth >= m_maxDepth) {
            if (!kids.isEmpty() && print)
                m_lines.last() += QStringLiteral(" [+%1 children]").arg(kids.size());
            return;
        }
        // With className, depth counts printed levels: QML trees are deep, and the
        // objects searched for are often well below the default depth.
        const int childDepth = print ? depth + 1 : depth;
        // Without className, actions are counted on one line, not listed: a main
        // window can have hundreds, and action_list lists them (design 0037).
        qsizetype actions = 0;
        for (QObject *child : kids) {
            if (m_className.isEmpty() && child->inherits("QAction")) {
                ++actions;
            } else {
                visit(child, childDepth, print ? indent + 1 : indent);
            }
        }
        if (actions > 0 && !m_truncated && print) {
            addText(QStringLiteral("%1 QAction children: action_list lists them").arg(actions),
                    indent + 1);
        }
    }

    /// @brief The printed tree, with notes about truncation and hidden objects.
    QString text() const
    {
        QString text = m_lines.join(QLatin1Char('\n'));
        if (m_lines.isEmpty() && !m_className.isEmpty()) {
            // An empty reply looks broken; and the class may be in a namespace (KDE's are).
            text = QStringLiteral("No object of class '%1'").arg(m_className);
            if (!m_namespaced.isEmpty()) {
                QStringList names(m_namespaced.cbegin(), m_namespaced.cend());
                names.sort();
                text += QStringLiteral(". A class name needs its namespace: %1")
                                .arg(names.join(QStringLiteral(", ")));
            }
        }
        if (m_truncated) {
            text += QStringLiteral("\n... truncated at %1 lines (use root/depth/maxNodes)")
                            .arg(m_maxNodes);
        }
        if (!m_hidden.isEmpty() && m_visibleOnlyAsked) {
            // The agent asked to leave them out: a count is enough (design 0100).
            text += QStringLiteral("\n(%1 hidden subtree(s) left out.)").arg(m_hidden.size());
        } else if (!m_hidden.isEmpty()) {
            QStringList shown;
            for (qsizetype i = 0; i < qMin(m_hidden.size(), kHiddenListed); ++i)
                shown << m_hidden.at(i).text;
            if (m_hidden.size() > kHiddenListed)
                shown << QStringLiteral("%1 more").arg(m_hidden.size() - kHiddenListed);
            text += QStringLiteral("\n(%1 hidden subtree(s) omitted: %2. Pass visibleOnly=false, "
                                   "or root=<id>, "
                                   "to include them)")
                            .arg(m_hidden.size())
                            .arg(shown.join(QStringLiteral("; ")));
        }
        return text;
    }

private:
    /// @brief Hidden subtrees named in the note; the rest are counted.
    static constexpr qsizetype kHiddenListed = 8;
    /// @brief Most objects counted inside one hidden subtree.
    static constexpr int kMaxCounted = 10000;

    /// @brief Records hidden subtree @p o for the note, with what it holds, e.g.
    ///        `@0x.. QMenu title="&File" (hidden): 3 objects, 3 QAction`.
    void noteHidden(QObject *o)
    {
        int objects = 0;
        int actions = 0;
        QObjectList pending = children(o);
        while (!pending.isEmpty() && objects < kMaxCounted) {
            QObject *c = pending.takeLast();
            ++objects;
            if (c->inherits("QAction"))
                ++actions;
            pending << children(c);
        }
        QString note = describe(o);
        if (objects > 0) {
            note += QStringLiteral(": %1 object(s)").arg(objects);
            if (actions > 0)
                note += QStringLiteral(", %1 QAction").arg(actions);
        }
        // Subtrees with actions in them (closed menus) are listed first: they are usually what matters.
        const auto pos = std::find_if(m_hidden.begin(), m_hidden.end(),
                                      [](const HiddenNote &h) { return h.actions == 0; });
        m_hidden.insert(actions > 0 ? pos : m_hidden.end(), { note, actions });
    }

    /// @brief Notes the classes of @p o, and its bases, that are m_className in a namespace.
    void noteNamespaced(const QObject *o)
    {
        const QString suffix = QStringLiteral("::") + m_className;
        for (const QMetaObject *mo = o->metaObject(); mo; mo = mo->superClass()) {
            const QLatin1StringView name(mo->className());
            if (m_namespaced.size() < kNamespacedListed && name.endsWith(suffix))
                m_namespaced.insert(QString(name));
        }
    }

    /// @brief Most namespaced class names suggested.
    static constexpr qsizetype kNamespacedListed = 5;

    /// @brief One hidden subtree in the note.
    struct HiddenNote
    {
        QString text; ///< describe() and what it holds.
        int actions; ///< QActions inside.
    };

    /// @brief Appends the line for @p o. @return False once the line limit is reached.
    bool addLine(const QObject *o, int indent) { return addText(describe(o), indent); }

    /// @brief Appends @p line, indented. @return False once the line limit is reached.
    bool addText(const QString &line, int indent)
    {
        if (m_lines.size() >= m_maxNodes) {
            m_truncated = true;
            return false;
        }
        m_lines << QString(static_cast<qsizetype>(indent) * 2, QLatin1Char(' ')) + line;
        return true;
    }

    int m_maxDepth; ///< Deepest level printed.
    int m_maxNodes; ///< Most lines printed.
    QString m_className; ///< Only print objects of this class or inheriting it (empty: all).
    bool m_visibleOnly; ///< Skip hidden subtrees.
    bool m_visibleOnlyAsked; ///< visibleOnly was passed as true, not left to its default.
    QStringList m_lines; ///< Output so far.
    QSet<QObject *> m_seen; ///< Visited objects (guards against cycles in custom trees).
    QList<HiddenNote> m_hidden; ///< The hidden subtrees left out, those with actions first.
    bool m_truncated = false; ///< Whether m_maxNodes was reached.
    QSet<QString> m_namespaced; ///< Classes named m_className in a namespace, seen on the way.
};

/// @brief The object_tree tool.
ToolResult objectTree(const QJsonObject &args)
{
    QObjectList start;
    if (args.contains(QStringLiteral("root"))) {
        const auto root = find(args.value(QStringLiteral("root")).toString());
        if (!root)
            return ToolResult::error(root.error().message);
        start << *root;
    } else {
        start = roots();
    }
    TreePrinter printer(args);
    for (QObject *r : std::as_const(start))
        printer.visit(r, 0, 0);
    return ToolResult::text(printer.text());
}

/// @brief Registers object_tree.
void installObjectTree(Server &server)
{
    ToolDefinition def;
    def.name = QStringLiteral("object_tree");
    def.title = QStringLiteral("Object tree");
    def.description = QStringLiteral(
            "The QObject tree as indented lines '@id Class#objectName text=\"...\"', from the "
            "windows and the application object, or root.");
    def.inputSchema = Schema::object({
            { QStringLiteral("root"),
              Schema::property(JsonType::String, QStringLiteral("Where to start.")) },
            { QStringLiteral("depth"),
              Schema::property(JsonType::Integer, QStringLiteral("Most levels.")) },
            { QStringLiteral("maxNodes"),
              Schema::property(JsonType::Integer, QStringLiteral("Most lines.")) },
            { QStringLiteral("visibleOnly"),
              Schema::property(JsonType::Boolean,
                               QStringLiteral("Skip hidden objects and what is below them.")) },
            { QStringLiteral("className"),
              Schema::property(JsonType::String,
                               QStringLiteral("Only this class or its subclasses, e.g. "
                                              "'QAction', or a QML type, e.g. "
                                              "'ControlPanel'.")) },
    });
    def.annotations = QJsonObject{ { QStringLiteral("readOnlyHint"), true } };
    server.addTool(def, objectTree);
}

// --- object_inspect ------------------------------------------------------

/// @brief Whether property @p p of @p o is BINDABLE and has a binding now.
bool hasBinding(const QMetaProperty &p, QObject *o)
{
    return p.isBindable() && p.bindable(o).hasBinding();
}

/// @brief What a cut value echoed by object_set or object_invoke is (design 0094).
enum class Echoed {
    Property, ///< A property's value, which object_inspect reads a part at a time.
    ReturnValue, ///< A method's return value, kept for object_inspect (design 0195).
};

/// @brief The note after an echo whose value was cut to fit the reply (designs 0092, 0094
///        and 0195): how to read the rest of @p what. A return value is read from the
///        object @p kept keeps it in, from @p from on, if it has one.
QString cutValuesNote(Echoed what, const QString &kept = { }, const QString &method = { },
                      std::optional<qsizetype> from = { })
{
    QString note = QStringLiteral("Note: long values are cut to fit the reply: a string after "
                                  "2000 characters, a list or map after 200 elements.");
    if (what == Echoed::Property) {
        note += QStringLiteral(" Read the rest a part at a time with object_inspect's "
                               "\"property\" and \"from\".");
    } else if (kept.isEmpty()) {
        note += QStringLiteral(" The rest can't be read from here.");
    } else {
        const QString fromArg = from ? QStringLiteral(", \"from\": %1").arg(*from) : QString();
        note += QStringLiteral(" The whole value is kept as %1: read on with object_inspect "
                               "{\"object\": \"%2\", \"property\": \"value\"%3}.")
                        .arg(kept + QStringLiteral(" SondeValue#") + method, kept, fromArg);
    }
    return note;
}

/// @brief @p value as the text a write or a call echoes, within a budget of its own, with
///        the note if it was cut (designs 0092 and 0094).
QString echoText(const QVariant &value, Echoed what)
{
    ValueBudget budget;
    QString text = jsonText(variantToJson(value, budget));
    if (budget.wasCut())
        text += QStringLiteral("\n") + cutValuesNote(what);
    return text;
}

/// @brief The start of @p v as a line shows it; "property" reads it whole (designs 0092,
///        0094). Sets @p cut if it was cut.
QString shortValue(const QVariant &v, ValueBudget &budget, bool *cut)
{
    QString value = jsonText(variantToJson(v, budget));
    if (value.size() > 200 || budget.takeCut()) {
        value = value.left(197) + QStringLiteral("... (cut)");
        *cut = true;
    }
    return value;
}

/// @brief The names of stand-in @p o's values, in order.
QStringList standInNames(const QObject *o)
{
    QStringList names;
    const auto dynamicNames = o->dynamicPropertyNames();
    for (const QByteArray &name : dynamicNames) {
        if (!name.startsWith("_q_"))
            names << QString::fromLatin1(name);
    }
    return names;
}

/// @brief Which of @p o's values can be set, if it is a port object's stand-in that says
///        (design 0187); std::nullopt if any can.
std::optional<QStringList> settableNames(const QObject *o)
{
    const auto portObject = Detail::portObjectOf(o);
    if (!portObject)
        return std::nullopt;
    const auto names = portObject->first->settable(portObject->second);
    if (!names)
        return std::nullopt;
    QStringList out;
    for (const std::string &name : *names)
        out << QString::fromStdString(name);
    return out;
}

/// @brief Whether value @p name is in @p settable, settableNames()' answer.
bool canSet(const std::optional<QStringList> &settable, const QString &name)
{
    return !settable || settable->contains(name);
}

/// @brief " (read-only)" if value @p name isn't in @p settable, settableNames()' answer;
///        empty if it is.
QString readOnlyMark(const std::optional<QStringList> &settable, const QString &name)
{
    return canSet(settable, name) ? QString() : QStringLiteral(" (read-only)");
}

/// @brief Why port object @p o's value @p name can't be set, if it is one of its values
///        that isn't settable (design 0187); empty otherwise.
QString readOnlyRefusal(const QObject *o, const QString &name)
{
    const std::optional<QStringList> settable = settableNames(o);
    if (!settable || settable->contains(name) || !standInNames(o).contains(name))
        return { };
    if (settable->isEmpty()) {
        return QStringLiteral("%1 has no write function: its values are read-only")
                .arg(describeBrief(o));
    }
    QStringList names = *settable;
    const QString last = names.takeLast();
    return QStringLiteral("%1.%2 is read-only: it can set %3")
            .arg(describeBrief(o), name,
                 names.isEmpty()
                         ? last
                         : names.join(QStringLiteral(", ")) + QStringLiteral(" and ") + last);
}

/// @brief "Settings#settings has no property 'x': its properties are mode, speed".
QString notAStandInsProperty(const QObject *o, const QString &name)
{
    const QStringList names = standInNames(o);
    return QStringLiteral("%1 has no property '%2': %3")
            .arg(describeBrief(o), name,
                 names.isEmpty() ? QStringLiteral("it has none")
                                 : QStringLiteral("its properties are ")
                                 + names.join(QStringLiteral(", ")));
}

/// @brief @p value's kind in JSON's words, as it is shown: string, number, bool, array,
///        object or null. A QPointF is shown as an object.
QString jsonKind(const QVariant &value)
{
    ValueBudget budget;
    const QJsonValue j = variantToJson(value, budget);
    if (j.isDouble())
        return QStringLiteral("number");
    if (j.isString())
        return QStringLiteral("string");
    if (j.isBool())
        return QStringLiteral("bool");
    if (j.isArray())
        return QStringLiteral("array");
    if (j.isObject())
        return QStringLiteral("object");
    return QStringLiteral("null");
}

/// @brief "  name: Type = value (read-only) (bound)" for property @p p of @p o.
QString propertyLine(QObject *o, const QMetaProperty &p, const QString &value)
{
    return QStringLiteral("  %1: %2 = %3%4%5")
            .arg(QString::fromLatin1(p.name()), QString::fromLatin1(p.typeName()), value,
                 p.isWritable() ? QString() : QStringLiteral(" (read-only)"),
                 hasBinding(p, o) ? QStringLiteral(" (bound)") : QString());
}

/// @brief "  name: Type = value" lines for the static and dynamic properties of @p o
///        whose names contain @p filter (ignoring case; empty keeps them all), with
///        @p cut set if a value is longer than its line shows.
///
/// A BINDABLE property with a binding is marked "(bound)". Properties declared
/// in QML aren't BINDABLE (the QML engine keeps their bindings itself); the
/// qml_binding tool covers those.
QStringList propertyLines(QObject *o, const QString &filter, ValueBudget &budget, bool *cut)
{
    QStringList out;
    const QMetaObject *mo = o->metaObject();
    const auto wanted = [&filter](const char *name) {
        return QLatin1StringView(name).contains(filter, Qt::CaseInsensitive);
    };
    // A stand-in's own values only, as "name = value" (design 0165).
    const bool standIn = isStandIn(o);
    for (int i = 0; i < (standIn ? 0 : mo->propertyCount()); ++i) {
        const QMetaProperty p = mo->property(i);
        if (!wanted(p.name()))
            continue;
        out << propertyLine(o, p, shortValue(JsValues::readProperty(o, p), budget, cut));
    }
    const std::optional<QStringList> settable = standIn ? settableNames(o) : std::nullopt;
    const auto dynamicNames = o->dynamicPropertyNames();
    for (const QByteArray &name : dynamicNames) {
        if (name.startsWith("_q_") || !wanted(name.constData()))
            continue;
        const QString n = QString::fromLatin1(name);
        out << (standIn ? QStringLiteral("  %1 = %2%3") : QStringLiteral("  %1 (dynamic) = %2%3"))
                        .arg(n, shortValue(o->property(name.constData()), budget, cut),
                             readOnlyMark(settable, n));
    }
    return out;
}

/// @brief Whether @p m is a clone, a signal with a default argument left out, which has no
///        connections of its own: Qt keeps them under the signal it was cloned from.
bool isClone(const QMetaMethod &m)
{
    return (static_cast<unsigned>(m.attributes()) & static_cast<unsigned>(QMetaMethod::Cloned))
            != 0;
}

/// @brief One signal's connections, as object_inspect shows them.
struct SignalConnections
{
    QList<Detail::ConnectionRow> shown; ///< The application's, in the order Qt calls them.
    int sondes = 0; ///< Sonde's own, left out.
    int fromQml = 0; ///< QML's handlers and bindings, which aren't in the list.
};

/// @brief The connections of @p signals of @p o, read on @p o's thread (design 0125).
QList<SignalConnections> connectionsOf(const QObject *o, const QList<QMetaMethod> &signalList)
{
    QList<int> indexes;
    for (const QMetaMethod &signal : signalList)
        indexes << SlotRecording::signalIndexOf(signal);
    const QList<QList<Detail::ConnectionFacts>> read = Detail::connectionsOf(o, indexes);
    QList<SignalConnections> out;
    for (qsizetype i = 0; i < signalList.size(); ++i) {
        SignalConnections one;
        for (const Detail::ConnectionFacts &fact : read.at(i)) {
            if (fact.sondes) {
                ++one.sondes;
            } else {
                one.shown << Detail::describeConnection(fact);
            }
        }
        // receivers() counts QML's handlers and bindings too. Another thread may connect
        // between the two reads, so never below none.
        one.fromQml = std::max<int>(0,
                                    SlotRecording::connectionCount(o, signalList.at(i))
                                            - static_cast<int>(read.at(i).size()));
        out << one;
    }
    return out;
}

/// @brief What follows a signal's line for @p c: QML's handlers and bindings, and Sonde's
///        own.
QString connectionCounts(const SignalConnections &c)
{
    QString s;
    if (c.fromQml > 0)
        s += QStringLiteral(" (%1 from QML)").arg(c.fromQml);
    if (c.sondes > 0)
        s += QStringLiteral(" (and %1 of Sonde's own)").arg(c.sondes);
    return s;
}

/// @brief The lines under a signal for @p c, one per connection.
QStringList connectionLines(const SignalConnections &c)
{
    QStringList lines;
    for (const Detail::ConnectionRow &row : c.shown)
        lines << QStringLiteral("  ") + row.line();
    return lines;
}

/// @brief @p m as "name(type name, ...)", with each parameter's name where moc has one
///        (design 0164).
QString signatureWithNames(const QMetaMethod &m)
{
    const QList<QByteArray> types = m.parameterTypes();
    const QList<QByteArray> names = m.parameterNames();
    QStringList parameters;
    for (qsizetype i = 0; i < types.size(); ++i) {
        const QByteArray name = i < names.size() ? names.at(i) : QByteArray();
        parameters << (name.isEmpty()
                               ? QString::fromLatin1(types.at(i))
                               : QStringLiteral("%1 %2").arg(QString::fromLatin1(types.at(i)),
                                                             QString::fromLatin1(name)));
    }
    return QStringLiteral("%1(%2)").arg(QString::fromLatin1(m.name()),
                                        parameters.join(QStringLiteral(", ")));
}

/// @brief The "signals:", "slots:" and "invokables:" sections for @p mo (QObject's own
///        methods omitted), with only the methods whose names contain @p filter; with each
///        signal's connections under it if @p connectionsOf is the object (design 0125).
QStringList methodLines(const QMetaObject *mo, const QString &filter,
                        const QObject *connectionsOfObject = nullptr)
{
    QStringList sigList;
    QStringList slotList;
    QStringList invokables;
    for (int i = QObject::staticMetaObject.methodCount(); i < mo->methodCount(); ++i) {
        const QMetaMethod m = mo->method(i);
        if (m.access() == QMetaMethod::Private || m.name().startsWith("_q_")
            || !QLatin1StringView(m.name()).contains(filter, Qt::CaseInsensitive))
            continue;
        // With the parameters' names, for object_invoke by name (design 0164).
        const QString sig =
                QString::fromLatin1(m.typeName()) + QLatin1Char(' ') + signatureWithNames(m);
        switch (m.methodType()) {
        case QMetaMethod::Signal:
            if (connectionsOfObject && !isClone(m)) {
                const SignalConnections c = connectionsOf(connectionsOfObject, { m }).constFirst();
                sigList << sig + connectionCounts(c);
                sigList << connectionLines(c);
            } else {
                sigList << sig;
            }
            break;
        case QMetaMethod::Slot:
            slotList << sig;
            break;
        case QMetaMethod::Method:
            invokables << sig;
            break;
        default:
            break;
        }
    }
    QStringList out;
    const std::array<std::pair<QString, const QStringList *>, 3> sections{
        { { QStringLiteral("signals:"), &sigList },
          { QStringLiteral("slots:"), &slotList },
          { QStringLiteral("invokables:"), &invokables } }
    };
    for (const auto &[title, list] : sections) {
        if (!list->isEmpty())
            out << QString() << title << QStringLiteral("  ") + list->join(QStringLiteral("\n  "));
    }
    return out;
}

/// @brief What object_inspect says about @p o after its first lines (@p head), read on
///        @p o's thread: its properties and methods.
QStringList inspectBody(QObject *o, const QJsonObject &args, QStringList out)
{
    const QString filter = args.value(QStringLiteral("filter")).toString();
    ValueBudget budget;
    bool cut = false;
    const QStringList properties = propertyLines(o, filter, budget, &cut);
    const bool connections = args.value(QStringLiteral("connections")).toBool();
    const QString problem = connections ? Detail::connectionsProblem() : QString();
    const QStringList methods = args.value(QStringLiteral("methods")).toBool(true)
            ? methodLines(o->metaObject(), filter, connections && problem.isEmpty() ? o : nullptr)
            : QStringList();
    if (!filter.isEmpty() && properties.isEmpty() && methods.isEmpty()) {
        out << QString() << QStringLiteral("No property or method name contains '%1'.").arg(filter);
    } else {
        if (!properties.isEmpty() || filter.isEmpty())
            out << QString() << QStringLiteral("properties:") << properties;
        out << methods;
    }
    if (!problem.isEmpty()) {
        out << QString() << QStringLiteral("Note: connections aren't listed: %1.").arg(problem);
    }
    if (cut) {
        out << QString()
            << QStringLiteral("Note: a value marked (cut) is longer than its line. Read it "
                              "whole, a part at a time, with \"property\": its name, and "
                              "\"from\".");
    }
    return out;
}

/// @brief Whether @p call's request asked for structured content (design 0071).
bool wantsStructure(const ToolCall &call)
{
    const ToolCallPrivate *state = ServerPrivate::state(call);
    return state && state->meta.value(QStringLiteral("sonde/structured")).toBool();
}

/// @brief The class of @p o's meta-object (or its superclasses) that declares property
///        @p index.
QString declaringClass(const QMetaObject *mo, int index)
{
    while (mo->superClass() && index < mo->propertyOffset())
        mo = mo->superClass();
    return QString::fromLatin1(mo->className());
}

/// @brief The signals of @p o whose names contain @p filter, with their connections, as
///        data (design 0125).
QJsonArray signalConnections(const QObject *o, const QString &filter)
{
    const QMetaObject *mo = o->metaObject();
    QList<QMetaMethod> signalList;
    for (int i = QObject::staticMetaObject.methodCount(); i < mo->methodCount(); ++i) {
        const QMetaMethod m = mo->method(i);
        if (m.methodType() == QMetaMethod::Signal && m.access() != QMetaMethod::Private
            && !isClone(m) && !m.name().startsWith("_q_")
            && QLatin1StringView(m.name()).contains(filter, Qt::CaseInsensitive)) {
            signalList << m;
        }
    }
    const QList<SignalConnections> read = connectionsOf(o, signalList);
    QJsonArray out;
    for (qsizetype i = 0; i < signalList.size(); ++i) {
        const SignalConnections &c = read.at(i);
        QJsonArray rows;
        for (const Detail::ConnectionRow &row : c.shown)
            rows.append(row.toJson());
        QJsonObject signal{ { QStringLiteral("signature"),
                              QString::fromLatin1(signalList.at(i).methodSignature()) },
                            { QStringLiteral("connections"), rows } };
        if (c.fromQml > 0)
            signal.insert(QStringLiteral("fromQml"), c.fromQml);
        if (c.sondes > 0)
            signal.insert(QStringLiteral("sondes"), c.sondes);
        out.append(signal);
    }
    return out;
}

/// @brief object_inspect's structured content (design 0071): @p spec, @p className and
///        the name of @p o, and its properties whose names contain @p filter (ignoring
///        case). Read on @p o's thread; it doesn't touch the object tree.
ToolResult inspectStructure(const QObject *o, const QString &spec, const QString &className,
                            const QString &filter, bool connections)
{
    const auto wanted = [&filter](const char *name) {
        return QLatin1StringView(name).contains(filter, Qt::CaseInsensitive);
    };
    QJsonArray properties;
    ValueBudget budget;
    const QMetaObject *mo = o->metaObject();
    for (int i = 0; i < mo->propertyCount(); ++i) {
        const QMetaProperty p = mo->property(i);
        if (!wanted(p.name()))
            continue;
        properties.append(QJsonObject{
                { QStringLiteral("name"), QString::fromLatin1(p.name()) },
                { QStringLiteral("type"), QString::fromLatin1(p.typeName()) },
                { QStringLiteral("class"), declaringClass(mo, i) },
                { QStringLiteral("value"), variantToJson(JsValues::readProperty(o, p), budget) },
                { QStringLiteral("writable"), p.isWritable() },
                { QStringLiteral("dynamic"), false } });
    }
    const std::optional<QStringList> settable = settableNames(o);
    const auto dynamicNames = o->dynamicPropertyNames();
    for (const QByteArray &name : dynamicNames) {
        if (name.startsWith("_q_") || !wanted(name.constData()))
            continue;
        const QVariant value = o->property(name.constData());
        properties.append(QJsonObject{
                { QStringLiteral("name"), QString::fromLatin1(name) },
                { QStringLiteral("type"), QString::fromLatin1(value.metaType().name()) },
                { QStringLiteral("class"), className },
                { QStringLiteral("value"), variantToJson(value, budget) },
                { QStringLiteral("writable"), canSet(settable, QString::fromLatin1(name)) },
                { QStringLiteral("dynamic"), true } });
    }
    QJsonObject result{ { QStringLiteral("spec"), spec },
                        { QStringLiteral("class"), className },
                        { QStringLiteral("name"), o->objectName() },
                        { QStringLiteral("properties"), properties } };
    if (const auto portObject = Detail::portObjectOf(o)) {
        // A port object's own line of what it is for (design 0181).
        if (const std::string about = portObject->first->description(portObject->second);
            !about.empty()) {
            result.insert(QStringLiteral("description"), QString::fromStdString(about));
        }
    }
    if (connections) {
        if (const QString problem = Detail::connectionsProblem(); !problem.isEmpty()) {
            result.insert(QStringLiteral("connectionsProblem"), problem);
        } else {
            result.insert(QStringLiteral("signals"), signalConnections(o, filter));
        }
    }
    return ToolResult::structured(result);
}

/// @brief The class @p o says it is: a stand-in's, else its meta-object's.
QString classOf(const QObject *o)
{
    if (const auto *stand = Detail::asStandIn(o))
        return stand->facts().className;
    return QString::fromLatin1(o->metaObject()->className());
}

/// @brief What object_inspect says about @p o, an object of this thread.
ToolResult inspectHere(QObject *o, const QJsonObject &args)
{
    QStringList chain;
    if (ObjectTree::isStandIn(o)) {
        chain = ObjectTree::standInClasses(o); // what it stands for, and its bases (0052)
    } else {
        for (const QMetaObject *mo = o->metaObject(); mo; mo = mo->superClass())
            chain << QString::fromLatin1(mo->className());
    }

    QStringList out{ describe(o),
                     QStringLiteral("inherits: ") + chain.join(QStringLiteral(" > ")) };
    if (const QObject *p = o->parent()) {
        out << QStringLiteral("parent: ") + describe(p);
    } else if (const QObject *owner = ObjectTree::standInParent(o)) {
        out << QStringLiteral("stands below: ") + describe(owner);
    }
    out << QStringLiteral("children: %1").arg(children(o).size());
    // Read here, on the object's thread (design 0194).
    if (const QString filters =
                Detail::eventFiltersLine(o, [](const QObject *f) { return describeBrief(f); });
        !filters.isEmpty()) {
        out << filters;
    }
    out << inspectLines(o);
    return ToolResult::text(inspectBody(o, args, out).join(QLatin1Char('\n')));
}

/// @brief The steps of a "property" path: a property's name, then keys and indices, with
///        JSON Pointer's escapes undone (design 0094).
QStringList pathSteps(QString path)
{
    if (path.startsWith(QLatin1Char('/')))
        path.remove(0, 1);
    QStringList steps = path.split(QLatin1Char('/'));
    for (QString &step : steps) {
        step.replace(QStringLiteral("~1"), QStringLiteral("/"))
                .replace(QStringLiteral("~0"), QStringLiteral("~"));
    }
    return steps;
}

/// @brief @p step as written in a path: with "~" and "/" escaped as in JSON Pointer.
QString pathStep(QString step)
{
    return step.replace(QLatin1Char('~'), QStringLiteral("~0"))
            .replace(QLatin1Char('/'), QStringLiteral("~1"));
}

/// @brief The names of @p o's properties, static and dynamic, that contain @p part.
QStringList propertyNamesContaining(const QObject *o, const QString &part)
{
    QStringList names;
    const QMetaObject *mo = o->metaObject();
    for (int i = 0; i < mo->propertyCount(); ++i) {
        const QString name = QString::fromLatin1(mo->property(i).name());
        if (name.contains(part, Qt::CaseInsensitive))
            names << name;
    }
    const auto dynamicNames = o->dynamicPropertyNames();
    for (const QByteArray &name : dynamicNames) {
        if (!name.startsWith("_q_")
            && QString::fromLatin1(name).contains(part, Qt::CaseInsensitive))
            names << QString::fromLatin1(name);
    }
    return names;
}

/// @brief What to say about @p name, which isn't a property of @p o: how to call it if it
///        is an invokable or a slot, else why a C++ getter can't be read (design 0100).
QString notAPropertyHint(const QObject *o, const QByteArray &name)
{
    const QMetaObject *mo = o->metaObject();
    for (int i = 0; i < mo->methodCount(); ++i) {
        const QMetaMethod m = mo->method(i);
        if (m.name() == name && m.methodType() != QMetaMethod::Signal
            && m.access() != QMetaMethod::Private) {
            return QStringLiteral(" %1 is a method Qt can call: use object_invoke.")
                    .arg(QString::fromLatin1(m.methodSignature()));
        }
    }
    return QStringLiteral(" Sonde reads what Qt's meta-object knows: properties, and slots or "
                          "Q_INVOKABLE methods (object_invoke). A plain C++ getter isn't "
                          "there; what it returns is often an object you can inspect "
                          "(object_tree with root), or a property of one.");
}

/// @brief The value at @p path in @p o: a property, then keys and indices (design 0094).
/// @return The value, with @p shown set to the path as the reply writes it; or a tool error
///         that says what there is instead.
std::variant<QVariant, ToolResult> valueAt(const QObject *o, const QString &path, QString *shown)
{
    const QStringList steps = pathSteps(path);
    const QByteArray name = steps.first().toLatin1();
    if (name.isEmpty() || name.startsWith("_q_")
        || (o->metaObject()->indexOfProperty(name.constData()) < 0
            && !o->dynamicPropertyNames().contains(name))) {
        const QStringList close = propertyNamesContaining(o, steps.first());
        QString why =
                QStringLiteral("%1 has no property \"%2\".")
                        .arg(QString::fromLatin1(o->metaObject()->className()), steps.first());
        why += close.isEmpty() ? QStringLiteral(" object_inspect without \"property\" lists them.")
                               : QStringLiteral(" Properties whose names contain it: %1.")
                                         .arg(close.join(QStringLiteral(", ")));
        if (!name.isEmpty())
            why += notAPropertyHint(o, name);
        return ToolResult::error(why);
    }
    QVariant value = o->property(name.constData());
    *shown = steps.first();
    for (qsizetype i = 1; i < steps.size(); ++i) {
        QString why;
        auto child = valueChild(value, steps.at(i), &why);
        if (!child)
            return ToolResult::error(QStringLiteral("At %1: %2").arg(*shown, why));
        value = *std::move(child);
        *shown += QLatin1Char('/') + pathStep(steps.at(i));
    }
    return value;
}

/// @brief The type the reply gives @p value: its own, or a JSON kind for a part of
///        geometry or a model index, which the reply shows as JSON.
QString partType(const QVariant &value)
{
    if (value.metaType() != QMetaType::fromType<QJsonValue>())
        return QString::fromLatin1(value.metaType().name());
    const QJsonValue j = value.toJsonValue();
    const std::array<std::pair<bool, const char *>, 5> kinds{ {
            { j.isDouble(), "number" },
            { j.isString(), "string" },
            { j.isBool(), "bool" },
            { j.isArray(), "array" },
            { j.isObject(), "object" },
    } };
    for (const auto &[is, kind] : kinds) {
        if (is)
            return QString::fromLatin1(kind);
    }
    return QStringLiteral("null");
}

/// @brief The first line of a part's text: its path, type, and which part of how much.
QString partHead(const QString &shown, const QString &type, const ValuePart &part)
{
    QString head = shown + QStringLiteral(": ") + type;
    if (part.unit.isEmpty())
        return head; // read whole
    if (part.size == 0)
        return head + QStringLiteral(", empty");
    if (part.from == 0 && part.to == part.size)
        return head + QStringLiteral(", %1 %2").arg(part.size).arg(part.unit);
    return head
            + QStringLiteral(", %1 %2-%3 of %4")
                      .arg(part.unit)
                      .arg(part.from)
                      .arg(part.to - 1)
                      .arg(part.size);
}

/// @brief A part as text: its head, the value, the cut elements in it, where to read on.
QString partText(const QString &shown, const QString &type, const ValuePart &part,
                 const QStringList &cut)
{
    QStringList out{ partHead(shown, type, part), jsonText(part.value) };
    if (!cut.isEmpty()) {
        const qsizetype shownCut = std::min<qsizetype>(cut.size(), 3);
        QString line = QStringLiteral("Cut inside this part: %1")
                               .arg(cut.mid(0, shownCut).join(QStringLiteral(", ")));
        if (cut.size() > shownCut)
            line += QStringLiteral(" and %1 more").arg(cut.size() - shownCut);
        out << line + QStringLiteral(". Read each with \"property\": its path.");
    }
    if (!part.unit.isEmpty() && part.to < part.size)
        out << QStringLiteral("Read on with \"from\": %1.").arg(part.to);
    return out.join(QLatin1Char('\n'));
}

/// @brief A part as data (design 0071).
QJsonObject partStructure(const QString &shown, const QString &type, const ValuePart &part,
                          const QStringList &cut)
{
    QJsonObject result{ { QStringLiteral("property"), shown },
                        { QStringLiteral("type"), type },
                        { QStringLiteral("value"), part.value } };
    if (!part.unit.isEmpty()) {
        result.insert(QStringLiteral("unit"), part.unit);
        result.insert(QStringLiteral("size"), part.size);
        result.insert(QStringLiteral("from"), part.from);
        result.insert(QStringLiteral("to"), part.to);
    }
    if (!cut.isEmpty())
        result.insert(QStringLiteral("cut"), QJsonArray::fromStringList(cut));
    return result;
}

/// @brief What object_inspect says about the value at args' "property" of @p o, from
///        "from" on (design 0094): read on @p o's thread.
ToolResult inspectPart(const QObject *o, const QJsonObject &args, bool structured)
{
    QString shown;
    const QString path = args.value(QStringLiteral("property")).toString();
    if (isStandIn(o)) {
        // Only its own values (design 0165): the first step of the path names one, read as
        // valueAt() reads it ("/mode" and "a~1b" included).
        const QString first = pathSteps(path).first();
        if (!standInNames(o).contains(first))
            return ToolResult::error(notAStandInsProperty(o, first));
    }
    auto found = valueAt(o, path, &shown);
    if (const auto *error = std::get_if<ToolResult>(&found))
        return *error;
    const QVariant value = std::get<QVariant>(found);

    qsizetype from = 0;
    if (const QJsonValue f = args.value(QStringLiteral("from")); !f.isUndefined()) {
        const double d = f.toDouble(-1);
        if (!f.isDouble() || d < 0 || d != std::floor(d) || d > 1e15)
            return ToolResult::error(QStringLiteral("\"from\" must be a whole number, 0 or more."));
        from = static_cast<qsizetype>(d);
    }
    ValueBudget budget;
    const ValuePart part = valuePart(value, from, budget);
    if (!part.error.isEmpty())
        return ToolResult::error(QStringLiteral("%1: %2").arg(shown, part.error));
    QStringList cut;
    for (const QString &key : part.cutInside)
        cut << shown + QLatin1Char('/') + pathStep(key);
    const QString type = isStandIn(o) ? jsonKind(value) : partType(value);
    if (structured)
        return ToolResult::structured(partStructure(shown, type, part, cut));
    return ToolResult::text(partText(shown, type, part, cut));
}

/// @brief Who object_inspect's "properties" reply is about, worked out on the server's
///        thread: its id, its class, and its brief description.
struct InspectedObject
{
    QString spec; ///< Its id.
    QString className; ///< classOf() it.
    QString brief; ///< describeBrief() it.
    QString thread; ///< threadOf() it: empty for an object of the server's thread.
};

/// @brief What inspectList() says after a name @p o hasn't got, @p latin: a stand-in's own
///        names (design 0165), or what Sonde reads of a QObject.
QString missingHint(const QObject *o, const QByteArray &latin, bool standIn)
{
    if (!standIn)
        return notAPropertyHint(o, latin).trimmed();
    const QStringList own = standInNames(o);
    return own.isEmpty()
            ? QStringLiteral("It has no properties.")
            : QStringLiteral("Its properties are %1.").arg(own.join(QStringLiteral(", ")));
}

/// @brief object_inspect's reply for "properties": just those, one line each, and a line
///        for a name that isn't one (design 0100). Read on @p o's thread; @p who was
///        worked out on the server's.
ToolResult inspectList(QObject *o, const InspectedObject &who, const QStringList &names,
                       bool structured)
{
    ValueBudget budget;
    bool cut = false;
    QStringList out{ who.brief };
    if (!who.thread.isEmpty())
        out << QStringLiteral("thread: ") + who.thread;
    QJsonArray properties;
    QJsonArray missing;
    QString hint;
    const QMetaObject *mo = o->metaObject();
    const bool standIn = isStandIn(o); // its own values only (design 0165)
    const std::optional<QStringList> settable = settableNames(o); // design 0187
    for (const QString &name : names) {
        const QByteArray latin = name.toLatin1();
        const int index =
                latin.startsWith("_q_") || standIn ? -1 : mo->indexOfProperty(latin.constData());
        if (index >= 0) {
            const QMetaProperty p = mo->property(index);
            const QVariant value = JsValues::readProperty(o, p);
            out << propertyLine(o, p, shortValue(value, budget, &cut));
            properties.append(
                    QJsonObject{ { QStringLiteral("name"), name },
                                 { QStringLiteral("type"), QString::fromLatin1(p.typeName()) },
                                 { QStringLiteral("class"), declaringClass(mo, index) },
                                 { QStringLiteral("value"), variantToJson(value, budget) },
                                 { QStringLiteral("writable"), p.isWritable() },
                                 { QStringLiteral("dynamic"), false } });
        } else if (!latin.startsWith("_q_") && o->dynamicPropertyNames().contains(latin)) {
            const QVariant value = o->property(latin.constData());
            out << (standIn ? QStringLiteral("  %1 = %2%3")
                            : QStringLiteral("  %1 (dynamic) = %2%3"))
                            .arg(name, shortValue(value, budget, &cut),
                                 readOnlyMark(settable, name));
            properties.append(QJsonObject{
                    { QStringLiteral("name"), name },
                    { QStringLiteral("type"),
                      standIn ? jsonKind(value) : QString::fromLatin1(value.metaType().name()) },
                    { QStringLiteral("class"), who.className },
                    { QStringLiteral("value"), variantToJson(value, budget) },
                    { QStringLiteral("writable"), canSet(settable, name) },
                    { QStringLiteral("dynamic"), true } });
        } else {
            out << QStringLiteral("  %1: (no such property)").arg(name);
            missing.append(name);
            if (hint.isEmpty())
                hint = missingHint(o, latin, standIn);
        }
    }
    if (cut) {
        out << QStringLiteral("A value was cut; read it whole with \"property\", a part at a "
                              "time.");
    }
    if (!hint.isEmpty())
        out << hint;
    if (!structured)
        return ToolResult::text(out.join(QLatin1Char('\n')));
    QJsonObject data{ { QStringLiteral("spec"), who.spec },
                      { QStringLiteral("class"), who.className },
                      { QStringLiteral("name"), o->objectName() },
                      { QStringLiteral("properties"), properties } };
    if (!missing.isEmpty())
        data.insert(QStringLiteral("missing"), missing);
    return ToolResult::structured(data);
}

/// @brief object_inspect with "properties": checks the names, then reads them where
///        object_inspect reads (design 0100).
void inspectProperties(const ToolCall &call, const Server &server, QObject *o,
                       const QJsonObject &args)
{
    // Just these, one line each (design 0100), read where object_inspect reads.
    if (args.contains(QStringLiteral("property")) || args.contains(QStringLiteral("filter"))) {
        call.finish(ToolResult::error(QStringLiteral(
                "Give \"properties\" on its own, without \"property\" or \"filter\".")));
        return;
    }
    QStringList names;
    const QJsonArray list = args.value(QStringLiteral("properties")).toArray();
    for (const auto &v : list) {
        if (!v.isString() || v.toString().isEmpty()) {
            call.finish(ToolResult::error(
                    QStringLiteral("\"properties\" is a list of property names.")));
            return;
        }
        names << v.toString();
    }
    if (names.isEmpty()) {
        call.finish(ToolResult::error(QStringLiteral("\"properties\" is empty.")));
        return;
    }
    const bool structured = wantsStructure(call);
    const InspectedObject who{ idFor(o), classOf(o), describeBrief(o), threadOf(o) };
    const auto read = [o, who, names, structured] {
        return inspectList(o, who, names, structured);
    };
    if (!who.thread.isEmpty()) {
        runOnObjectThread(call, server, o, read);
    } else if (const auto portObject = Detail::portObjectOf(o)) {
        onPortObject(call, server, o, portObject->first, portObject->second, { }, std::nullopt,
                     [call, read](bool) { call.finish(read()); });
    } else {
        call.finish(read());
    }
}

/// @brief The object_inspect tool. An object of another thread is read on its thread
///        (design 0059); one a thread's port shows, through the port (design 0062).
void objectInspect(const ToolCall &call, const Server &server)
{
    const QJsonObject args = call.arguments();
    QString error;
    QObject *o = argumentObject(args, &error);
    if (!o) {
        call.finish(ToolResult::error(error));
        return;
    }
    if (args.contains(QStringLiteral("properties"))) {
        inspectProperties(call, server, o, args);
        return;
    }
    if (args.contains(QStringLiteral("property"))) {
        // One value, a part at a time (design 0094), read where object_inspect reads.
        const bool structured = wantsStructure(call);
        const auto part = [o, args, structured] { return inspectPart(o, args, structured); };
        if (!threadOf(o).isEmpty()) {
            runOnObjectThread(call, server, o, part);
        } else if (const auto portObject = Detail::portObjectOf(o)) {
            onPortObject(call, server, o, portObject->first, portObject->second, { }, std::nullopt,
                         [call, part](bool) { call.finish(part()); });
        } else {
            call.finish(part());
        }
        return;
    }
    if (wantsStructure(call)) {
        // The same object, as data (design 0071); its methods aren't included.
        const QString spec = idFor(o);
        const QString className = classOf(o);
        const QString filter = args.value(QStringLiteral("filter")).toString();
        const bool connections = args.value(QStringLiteral("connections")).toBool();
        const auto portObject = threadOf(o).isEmpty() ? Detail::portObjectOf(o)
                                                      : decltype(Detail::portObjectOf(o)){ };
        if (portObject) {
            onPortObject(call, server, o, portObject->first, portObject->second, { }, std::nullopt,
                         [call, o, spec, className, filter, connections](bool) {
                             call.finish(inspectStructure(o, spec, className, filter, connections));
                         });
            return;
        }
        runOnObjectThread(call, server, o, [o, spec, className, filter, connections] {
            return inspectStructure(o, spec, className, filter, connections);
        });
        return;
    }
    if (const QString thread = threadOf(o); !thread.isEmpty()) {
        QStringList chain;
        for (const QMetaObject *mo = o->metaObject(); mo; mo = mo->superClass())
            chain << QString::fromLatin1(mo->className());
        // What needs the object tree, here; the rest on its thread.
        const QStringList head{ describeBrief(o), QStringLiteral("thread: ") + thread,
                                QStringLiteral("inherits: ") + chain.join(QStringLiteral(" > ")) };
        runOnObjectThread(call, server, o, [o, args, head] {
            QStringList out = head;
            if (const QObject *p = o->parent())
                out << QStringLiteral("parent: ") + briefOnAnyThread(p);
            out << QStringLiteral("children: %1").arg(o->children().size());
            if (const QString filters = Detail::eventFiltersLine(o, briefOnAnyThread);
                !filters.isEmpty()) {
                out << filters;
            }
            return ToolResult::text(inspectBody(o, args, out).join(QLatin1Char('\n')));
        });
        return;
    }

    if (const auto portObject = Detail::portObjectOf(o)) {
        // Shown by a thread's port (design 0062): read there first, then described here.
        onPortObject(call, server, o, portObject->first, portObject->second, { }, std::nullopt,
                     [call, o, args](bool) { call.finish(inspectHere(o, args)); });
        return;
    }
    call.finish(inspectHere(o, args));
}

/// @brief Registers object_inspect.
void installObjectInspect(Server &server)
{
    ToolDefinition def;
    def.name = QStringLiteral("object_inspect");
    def.profile = ToolProfile::Monitor;
    def.title = QStringLiteral("Inspect object");
    def.description =
            QStringLiteral("An object's classes, properties with values, signals, slots and "
                           "invokables.");
    def.inputSchema = Schema::object(
            {
                    { QStringLiteral("object"),
                      Schema::property(JsonType::String, QStringLiteral("Object spec.")) },
                    { QStringLiteral("methods"),
                      Schema::property(JsonType::Boolean,
                                       QStringLiteral("Include signals, slots and invokables.")) },
                    { QStringLiteral("filter"),
                      Schema::property(JsonType::String,
                                       QStringLiteral("Only names containing this, any case.")) },
                    { QStringLiteral("property"),
                      Schema::property(JsonType::String,
                                       QStringLiteral("One value, a part at a time: a name or "
                                                      "path (items/3/name).")) },
                    { QStringLiteral("from"),
                      Schema::property(JsonType::Integer,
                                       QStringLiteral("Where the part starts.")) },
                    { QStringLiteral("properties"),
                      Schema::arrayProperty(Schema::property(JsonType::String, { }),
                                            QStringLiteral("Only these.")) },
                    { QStringLiteral("connections"),
                      Schema::property(JsonType::Boolean,
                                       QStringLiteral("Each signal's connections.")) },
            },
            { QStringLiteral("object") });
    def.annotations = QJsonObject{ { QStringLiteral("readOnlyHint"), true } };
    server.addAsyncTool(def, [&server](const ToolCall &call) { objectInspect(call, server); });
}

// --- object_set -------------------------------------------------

/// @brief @p value as a port object's value @p name takes it, or std::nullopt: a list or a
///        record only where the object showed one when last read, so that an application
///        that doesn't use them never sees one (design 0192).
std::optional<Value> portValue(Detail::PortState &port, std::uint64_t id, const QByteArray &name,
                               const QJsonValue &value)
{
    auto v = Detail::fromVariant(value.toVariant());
    if (!v || (!v->isList() && !v->isRecord()))
        return v;
    const Values last = port.cachedValues(id);
    const auto shown = last.find(name.toStdString());
    const bool same = shown != last.end()
            && (v->isList() ? shown->second.isList() : shown->second.isRecord());
    return same ? v : std::nullopt;
}

/// @brief The object_set tool. The value is converted here, where an object it names can be
///        found; an object of another thread is written on its thread (design 0059).
void objectSetProperty(const ToolCall &call, const Server &server)
{
    const QJsonObject args = call.arguments();
    QString error;
    QObject *o = argumentObject(args, &error);
    if (!o) {
        call.finish(ToolResult::error(error));
        return;
    }
    const QByteArray name = args.value(QStringLiteral("property")).toString().toLatin1();
    const QJsonValue value = args.value(QStringLiteral("value"));
    Detail::applicationMayHaveRun(); // a setter may change what Sonde has learnt (0052)
    if (isStandIn(o) && o->metaObject()->indexOfProperty(name.constData()) >= 0) {
        // QObject's objectName isn't the thing's: the thing decides only its own (0165).
        call.fail(notAStandInsProperty(o, QString::fromLatin1(name)));
        return;
    }
    if (const auto portObject = Detail::portObjectOf(o)) {
        // Shown by a thread's port (design 0062): written there, then read back.
        const auto v = portValue(*portObject->first, portObject->second, name, value);
        if (!v) {
            call.fail(QStringLiteral("%1 takes a bool, a number, a string or null")
                              .arg(QString::fromLatin1(name)));
            return;
        }
        const QString n = QString::fromLatin1(name);
        if (const QString refused = readOnlyRefusal(o, n); !refused.isEmpty()) {
            call.fail(refused); // without a pump, as a Qt property without a setter (0187)
            return;
        }
        onPortObject(call, server, o, portObject->first, portObject->second, n, v,
                     [call, o, name, n](bool written) {
                         if (!written) {
                             call.fail(standInNames(o).contains(n)
                                               ? QStringLiteral("%1 couldn't set '%2': its port "
                                                                "refused it (its write function "
                                                                "returned false); throw from it to "
                                                                "say why")
                                                         .arg(describeBrief(o), n)
                                               : notAStandInsProperty(o, n));
                             return;
                         }
                         call.finish(ToolResult::text(
                                 QStringLiteral("%1.%2 = %3")
                                         .arg(describe(o), QString::fromLatin1(name),
                                              echoText(o->property(name.constData()),
                                                       Echoed::Property))));
                     });
        return;
    }
    const int idx = o->metaObject()->indexOfProperty(name.constData());
    QVariant converted = value.toVariant(); // a dynamic property takes it as it comes
    if (idx >= 0) {
        const QMetaProperty p = o->metaObject()->property(idx);
        if (!p.isWritable()) {
            call.finish(ToolResult::error(
                    QStringLiteral("Property '%1' is read-only").arg(QString::fromLatin1(name))));
            return;
        }
        auto v = jsonToVariant(value, p.metaType());
        if (!v) {
            call.finish(ToolResult::error(v.error().message));
            return;
        }
        converted = *std::move(v);
    }
    // On this thread, described after the write (a text it set shows); else as it was found.
    const bool here = threadOf(o).isEmpty();
    // A worker object's name is written there too: Sonde's copy follows it (design 0119).
    const QString who = here ? QString() : describeBrief(o);
    auto write = [o, idx, name, converted, here, who] {
        if (idx < 0) {
            o->setProperty(name.constData(), converted);
        } else if (!o->metaObject()->property(idx).write(o, converted)) {
            return ToolResult::error(
                    QStringLiteral("Writing property '%1' failed").arg(QString::fromLatin1(name)));
        }
        return ToolResult::text(
                QStringLiteral("%1.%2 = %3")
                        .arg(here ? describe(o) : who, QString::fromLatin1(name),
                             echoText(o->property(name.constData()), Echoed::Property)));
    };
    if (here) {
        // What the write changed in its window, and what it logged (designs 0130, 0131).
        const Detail::InputChanges before = Detail::InputChanges::recordAround(o);
        const Detail::InputEvents events = Detail::InputEvents::record(call);
        Detail::finishWithChanges(call, write(), before, events);
        return;
    }
    runOnObjectThread(call, server, o, std::move(write));
}

/// @brief Registers object_set.
void installObjectSetProperty(Server &server)
{
    ToolDefinition def;
    def.name = QStringLiteral("object_set");
    def.title = QStringLiteral("Set property");
    def.description = QStringLiteral("Set a property of an object.");
    def.inputSchema = Schema::object(
            {
                    { QStringLiteral("object"),
                      Schema::property(JsonType::String, QStringLiteral("Object spec.")) },
                    { QStringLiteral("property"),
                      Schema::property(JsonType::String, QStringLiteral("Property name.")) },
                    { QStringLiteral("value"), Schema::anyProperty(QStringLiteral("New value.")) },
            },
            { QStringLiteral("object"), QStringLiteral("property"), QStringLiteral("value") });
    def.annotations = QJsonObject{ { QStringLiteral("destructiveHint"), false } };
    server.addAsyncTool(def, [&server](const ToolCall &call) { objectSetProperty(call, server); });
}

// --- object_invoke -------------------------------------------------------

/// @brief @p callArgs converted to @p m's parameter types, or std::nullopt with
///        @p conversionError set if they don't fit this overload. With @p cells, a cell
///        argument ({"row": r, ...}) for a QModelIndex is read from @p o's model (design 0037):
///        only on @p o's thread.
std::optional<QList<QVariant>> convertArguments(QObject *o, const QMetaMethod &m,
                                                const QJsonArray &callArgs, bool cells,
                                                QString *conversionError)
{
    QList<QVariant> values;
    for (int a = 0; a < m.parameterCount(); ++a) {
        auto cell = cells ? ModelArgs::cellArgument(o, callArgs.at(a), m.parameterMetaType(a))
                          : std::nullopt;
        auto v = cell ? *std::move(cell) : jsonToVariant(callArgs.at(a), m.parameterMetaType(a));
        if (!v) {
            *conversionError = v.error().message;
            return std::nullopt;
        }
        values << *std::move(v);
    }
    return values;
}

/// @brief " in 48.2 ms", for @p ms that a method ran (design 0178).
QString ranFor(double ms)
{
    return QStringLiteral(" in %1 ms").arg(ms, 0, 'f', 1);
}

/// @brief @p ms to a tenth, as the text gives it (design 0178).
double tenths(double ms)
{
    constexpr double kTenths = 10.0;
    return std::round(ms * kTenths) / kTenths;
}

/// @brief A reply of @p text, with how long the method ran, @p ms, if @p timed (design 0178).
ToolResult withDuration(const QString &text, bool timed, double ms)
{
    if (!timed)
        return ToolResult::text(text);
    // The text gives the number the field holds, so that sonde can leave the field out.
    return ToolResult::structured({ { QStringLiteral("durationMs"), tenths(ms) } })
            .setMessage(text + ranFor(tenths(ms)));
}

/// @brief Longest value, as JSON, that the reply's text shows; a longer one is only in the
///        structured content's `value` (design 0180), as a property's line is cut at 200.
constexpr qsizetype kMaxValueInText = 200;

/// @brief The reply to a method invoked: @p head ("Invoked step"), with its value @p value if
///        it returned one, as `value` in the structured content and, while short, in the text
///        (design 0180); and with how long it ran, @p ms, if @p timed (design 0178).
ToolResult invokedReply(const QString &head, const QVariant &value, const Detail::Keeping &keeping,
                        bool timed, double ms)
{
    if (!value.isValid())
        return withDuration(head, timed, ms);
    ValueBudget budget;
    const QJsonValue json = variantToJson(value, budget);
    const QString jsonString = jsonText(json);
    QString text = head + QStringLiteral(" -> ")
            + (jsonString.size() <= kMaxValueInText
                       ? jsonString
                       : QStringLiteral("%1 characters of JSON, in value")
                                 .arg(QLocale(QLocale::English).toString(jsonString.size())));
    QJsonObject fields{ { QStringLiteral("value"), json } };
    if (budget.wasCut()) {
        // Kept whole, for object_inspect to read on (design 0195): from where the top level
        // was cut, or, if only elements inside it were, from the start, naming them. Kept as
        // plain data, each object as its id, made now while it is alive: a pointer kept
        // would be read after its object may have gone.
        const QVariant whole = ObjectTree::variantToJson(value).toVariant();
        const QString kept = Detail::keepValue(keeping, whole);
        std::optional<qsizetype> from;
        ValueBudget partBudget;
        if (const ValuePart part = valuePart(whole, 0, partBudget);
            part.error.isEmpty() && part.to < part.size) {
            from = part.to;
        }
        text += QStringLiteral("\n")
                + cutValuesNote(Echoed::ReturnValue, kept, keeping.method, from);
        if (!kept.isEmpty())
            fields.insert(QStringLiteral("kept"), kept);
    }
    if (timed) {
        fields.insert(QStringLiteral("durationMs"), tenths(ms));
        text += ranFor(tenths(ms));
    }
    return ToolResult::structured(fields).setMessage(text);
}

/// @brief Invokes @p m on @p o with @p values, directly: on @p o's thread. With @p timed, says
///        how long it ran (design 0178).
ToolResult invokeWith(QObject *o, const QMetaMethod &m, const QList<QVariant> &values,
                      const Detail::Keeping &keeping, bool timed)
{
    QList<QByteArray> typeNames;
    for (int a = 0; a < m.parameterCount(); ++a)
        typeNames << m.parameterTypeName(a);
    std::array<QGenericArgument, kMaxInvokeArguments> g{ };
    for (qsizetype a = 0; a < values.size(); ++a) {
        // A QVariant parameter takes the variant itself, not the value it holds (which only
        // shares its address while the value is small enough to be stored inline).
        const void *data =
                m.parameterMetaType(static_cast<int>(a)) == QMetaType::fromType<QVariant>()
                ? static_cast<const void *>(&values.at(a))
                : values.at(a).constData();
        g.at(static_cast<std::size_t>(a)) = QGenericArgument(typeNames.at(a).constData(), data);
    }

    QVariant ret;
    bool invoked = false;
    QElapsedTimer ran; // the method's own run, on its thread (design 0178)
    ran.start();
    if (m.returnMetaType().isValid() && m.returnMetaType().id() != QMetaType::Void) {
        ret = QVariant(m.returnMetaType());
        invoked = m.invoke(o, Qt::DirectConnection,
                           QGenericReturnArgument(m.typeName(), ret.data()), g.at(0), g.at(1),
                           g.at(2), g.at(3), g.at(4), g.at(5), g.at(6), g.at(7), g.at(8), g.at(9));
    } else {
        invoked = m.invoke(o, Qt::DirectConnection, g.at(0), g.at(1), g.at(2), g.at(3), g.at(4),
                           g.at(5), g.at(6), g.at(7), g.at(8), g.at(9));
    }
    const double ms = static_cast<double>(ran.nsecsElapsed()) / 1e6;
    const QString signature = QString::fromLatin1(m.methodSignature());
    if (!invoked)
        return ToolResult::error(QStringLiteral("Invoking %1 failed").arg(signature));
    // A method returning QVariant filled a variant holding a variant: the value is the one
    // inside, not the variant's debug text.
    if (ret.metaType() == QMetaType::fromType<QVariant>())
        ret = get<QVariant>(std::move(ret));
    return invokedReply(QStringLiteral("Invoked %1").arg(signature), ret, keeping, timed, ms);
}

/// @brief The text of what invoking @p method on port object @p o did (design 0102).
ToolResult invokedText(const QObject *o, const QString &method,
                       const Detail::PortState::Invoked &invoked, const Detail::Keeping &keeping,
                       bool timed)
{
    using Outcome = Detail::PortState::Invoked::Outcome;
    QStringList signatures;
    for (const std::string &signature : invoked.signatures)
        signatures << QString::fromStdString(signature);
    const QString known = signatures.isEmpty()
            ? QStringLiteral("it has no methods")
            : QStringLiteral("its methods are ") + signatures.join(QStringLiteral(", "));
    switch (invoked.outcome) {
    case Outcome::Removed:
        return ToolResult::error(QStringLiteral("The object was removed from its thread's port"));
    case Outcome::NoMethod:
        return ToolResult::error(
                QStringLiteral("%1 has no method named '%2': %3").arg(describe(o), method, known));
    case Outcome::WrongCount:
        return ToolResult::error(
                QStringLiteral("'%1' takes other arguments: %2").arg(method, known));
    case Outcome::WrongNames:
    case Outcome::NoOverload:
    case Outcome::Ambiguous:
    case Outcome::WrongKind:
        return ToolResult::error(QString::fromStdString(invoked.error));
    case Outcome::Threw:
        return ToolResult::error(
                QStringLiteral("%1 threw: %2%3")
                        .arg(method, QString::fromStdString(invoked.error),
                             timed ? QStringLiteral(" (after %1 ms)")
                                             .arg(tenths(invoked.durationMs), 0, 'f', 1)
                                   : QString()));
    case Outcome::Called:
        break;
    }
    if (invoked.rows) {
        // As model_read shows a table (design 0192).
        return Detail::methodRowsResult(o, QStringLiteral("Invoked %1").arg(method), *invoked.rows,
                                        timed ? ranFor(tenths(invoked.durationMs)) : QString());
    }
    QVariant value = Detail::toVariant(invoked.result);
    if (invoked.results) {
        // As a Qt method's QVariantMap is shown (design 0160).
        QVariantMap map;
        for (const auto &[name, v] : *invoked.results)
            map.insert(QString::fromStdString(name), Detail::toVariant(v));
        value = map;
    }
    return invokedReply(QStringLiteral("Invoked %1").arg(method), value, keeping, timed,
                        invoked.durationMs);
}

/// @brief object_invoke on object @p id of @p port, which stand-in @p o shows: the method
///        runs on the port's thread, at its next pump (design 0102).
void invokeOnPort(const ToolCall &call, const Server &server, QObject *o,
                  const std::shared_ptr<Detail::PortState> &port, std::uint64_t id,
                  const QString &method, const QJsonValue &callArgs, const Detail::Keeping &keeping,
                  bool timed)
{
    std::vector<Value> values;
    std::optional<Values> byName; // design 0164
    const auto refuse = [&call] {
        call.finish(ToolResult::error(QStringLiteral(
                "A port object's method takes bools, numbers, strings, null, lists and records")));
    };
    if (callArgs.isObject()) {
        byName.emplace();
        const QJsonObject named = callArgs.toObject();
        for (auto it = named.begin(); it != named.end(); ++it) {
            const auto v = Detail::fromVariant(it.value().toVariant());
            if (!v) {
                refuse();
                return;
            }
            byName->emplace(it.key().toStdString(), *v);
        }
    }
    for (const auto &a : callArgs.toArray()) {
        const auto v = Detail::fromVariant(a.toVariant());
        if (!v) {
            refuse();
            return;
        }
        values.push_back(*v);
    }
    const QObject *context = call.context();
    const std::shared_ptr<HomeLink> home = ServerPrivate::get(&server)->homeLink;
    // NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks)
    const auto request = std::make_shared<Detail::PortRequestState>(
            QStringLiteral("%1 of %2 on %3")
                    .arg(call.toolName(), method, describeBrief(o))
                    .toStdString());
    const bool posted = port->post(
            { [port, id, name = method.toStdString(), values, byName, home, call,
               standIn = QPointer<QObject>(o), method, keeping, timed, request] {
                 if (!port->begin(request))
                     return; // the call gave up on it: a method runs once at most
                 const auto invoked = port->invokeObject(id, name, values, byName);
                 port->readObject(id); // a method may change its values
                 home->post([call, standIn, invoked, method, keeping, timed] {
                     if (auto *s = qobject_cast<Detail::StandIn *>(standIn.data()))
                         s->reread();
                     if (call.isFinished())
                         return;
                     if (standIn) {
                         call.finish(invokedText(standIn, method, invoked, keeping, timed));
                         return;
                     }
                     // Its stand-in went while it ran: a method that removed its own
                     // object, say. The call is still answered.
                     using Outcome = Detail::PortState::Invoked::Outcome;
                     call.finish(invoked.outcome == Outcome::Called
                                         ? withDuration(QStringLiteral("Invoked %1; the object is "
                                                                       "no longer in its thread's "
                                                                       "port.")
                                                                .arg(method),
                                                        timed, invoked.durationMs)
                                         : ToolResult::error(
                                                   QStringLiteral("The object was removed from its "
                                                                  "thread's port")));
                 });
             },
              [call] { call.fail(QStringLiteral("The thread has ended")); } });
    // NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)
    if (!posted) {
        call.fail(QStringLiteral("The thread has ended"));
        return;
    }
    Detail::failIfNotPumped(call, server, context, o, port, request);
}

/// @brief @p named in @p m's order, if its keys are exactly @p m's parameter names, all
///        named; std::nullopt otherwise (design 0164).
std::optional<QJsonArray> inOrder(const QMetaMethod &m, const QJsonObject &named)
{
    const QList<QByteArray> names = m.parameterNames();
    if (names.size() != m.parameterCount() || names.size() != named.size())
        return std::nullopt;
    QJsonArray ordered;
    for (const QByteArray &name : names) {
        const QString key = QString::fromLatin1(name);
        if (name.isEmpty() || !named.contains(key))
            return std::nullopt;
        ordered.append(named.value(key));
    }
    return ordered;
}

/// @brief The object_invoke tool: tries each overload with a matching argument count. The
///        arguments are converted here; an object of another thread is called on its thread
///        (design 0059).
void objectInvoke(const ToolCall &call, const Server &server)
{
    const QJsonObject args = call.arguments();
    QString error;
    QObject *o = argumentObject(args, &error);
    if (!o) {
        call.finish(ToolResult::error(error));
        return;
    }
    const QByteArray name = args.value(QStringLiteral("method")).toString().toLatin1();
    // A list or an object, as the schema says, which the server has checked.
    const QJsonValue given = args.value(QStringLiteral("args"));
    // By name (design 0164): an object, put in each overload's order below.
    const bool byName = given.isObject();
    const QJsonObject named = given.toObject();
    const qsizetype count = byName ? named.size() : given.toArray().size();
    const bool timed = args.value(QStringLiteral("timed")).toBool(); // design 0178
    // Where a cut return value is kept, for object_inspect to read on (design 0195).
    const Detail::Keeping keeping{ &server, QThread::currentThread(), QString::fromLatin1(name) };
    Detail::applicationMayHaveRun(); // the method may change what Sonde has learnt (0052)
    if (count > kMaxInvokeArguments) {
        call.finish(ToolResult::error(
                QStringLiteral("At most %1 arguments are supported").arg(kMaxInvokeArguments)));
        return;
    }

    if (const auto portObject = Detail::portObjectOf(o)) {
        invokeOnPort(call, server, o, portObject->first, portObject->second,
                     QString::fromLatin1(name), given, keeping, timed);
        return;
    }
    const bool here = threadOf(o).isEmpty();
    const QMetaObject *mo = o->metaObject();
    QStringList candidates;
    QString lastError;
    bool anyUnnamed = false; // a candidate with a parameter that has no name (design 0164)
    for (int i = 0; i < mo->methodCount(); ++i) {
        const QMetaMethod m = mo->method(i);
        if (m.name() != name || m.access() == QMetaMethod::Private)
            continue;
        candidates << signatureWithNames(m);
        const QList<QByteArray> parameterNames = m.parameterNames();
        anyUnnamed = anyUnnamed
                || std::any_of(parameterNames.begin(), parameterNames.end(),
                               [](const QByteArray &n) { return n.isEmpty(); });
        const std::optional<QJsonArray> ordered =
                byName ? inOrder(m, named) : std::optional<QJsonArray>(given.toArray());
        if (!ordered || m.parameterCount() != ordered->size())
            continue;
        const QJsonArray &callArgs = *ordered;
        if (auto values = convertArguments(o, m, callArgs, here, &lastError)) {
            if (here) {
                // What the call changed in its window, and what it logged (designs 0130,
                // 0131).
                const Detail::InputChanges before = Detail::InputChanges::recordAround(o);
                const Detail::InputEvents events = Detail::InputEvents::record(call);
                Detail::finishWithChanges(call, invokeWith(o, m, *values, keeping, timed), before,
                                          events);
                return;
            }
            runOnObjectThread(call, server, o, [o, m, values = *std::move(values), keeping, timed] {
                return invokeWith(o, m, values, keeping, timed);
            });
            return;
        }
    }
    if (candidates.isEmpty()) {
        call.finish(ToolResult::error(QStringLiteral("%1 has no method named '%2'")
                                              .arg(describe(o), QString::fromLatin1(name))));
        return;
    }
    const QString reason =
            lastError.isEmpty() ? QString() : QStringLiteral(" (") + lastError + QLatin1Char(')');
    const QString which = byName
            ? QStringLiteral("takes these names (%1)").arg(named.keys().join(QStringLiteral(", ")))
            : QStringLiteral("accepts these arguments");
    // A parameter without a name shows only its type: such a method is called in order.
    const QString unnamed = byName && anyUnnamed
            ? QStringLiteral(". A method whose parameters have no names takes its arguments in "
                             "order, as a list")
            : QString();
    call.finish(ToolResult::error(QStringLiteral("No overload of '%1' %2%3. Candidates: %4%5")
                                          .arg(QString::fromLatin1(name), which, reason,
                                               candidates.join(QStringLiteral("; ")), unnamed)));
}

/// @brief Registers object_invoke.
void installObjectInvoke(Server &server)
{
    ToolDefinition def;
    def.name = QStringLiteral("object_invoke");
    def.title = QStringLiteral("Invoke method");
    def.description = QStringLiteral(
            "Call an object's slot, signal or Q_INVOKABLE method, e.g. 'click', with up to 10 "
            "args.");
    def.inputSchema = Schema::object(
            {
                    { QStringLiteral("object"),
                      Schema::property(JsonType::String, QStringLiteral("Object spec.")) },
                    { QStringLiteral("method"),
                      Schema::property(JsonType::String, QStringLiteral("Method name.")) },
                    // A list in order, or an object by name (design 0164).
                    { QStringLiteral("args"),
                      QJsonObject{
                              { QStringLiteral("type"),
                                QJsonArray{ QStringLiteral("array"), QStringLiteral("object") } },
                              { QStringLiteral("description"),
                                QStringLiteral("A list, or by name.") } } },
                    { QStringLiteral("timed"),
                      Schema::property(JsonType::Boolean, QStringLiteral("Time it.")) },
            },
            { QStringLiteral("object"), QStringLiteral("method") });
    server.addAsyncTool(def, [&server](const ToolCall &call) { objectInvoke(call, server); });
}

} // namespace

namespace {

/// @brief How often, at most, a call whose port request runs hears of it (design 0174).
constexpr std::chrono::milliseconds kRunningProgressEvery{ 5000 };

/// @brief How often a call whose port request runs for at most @p limit hears of it: a
///        sixth of the limit, so five times before it, but at least every
///        kRunningProgressEvery, and at most every 10 ms. 0 waits forever.
std::chrono::milliseconds progressEvery(std::chrono::milliseconds limit)
{
    constexpr std::chrono::milliseconds kShortest{ 10 };
    return limit > std::chrono::milliseconds::zero()
            ? std::clamp(limit / 6, kShortest, kRunningProgressEvery)
            : kRunningProgressEvery;
}

/// @brief @p ms as seconds, to a tenth.
QString secondsText(std::chrono::milliseconds ms)
{
    return QString::number(static_cast<double>(ms.count()) / 1000.0, 'f', 1);
}

/// @brief What a port's request is, for a call that waits behind it: @p what, or "another
///        request".
QString requestText(const Detail::PortRequestState &request)
{
    return request.what().empty() ? QStringLiteral("another request")
                                  : QString::fromStdString(request.what());
}

/// @brief What the port watchRun() watches runs on, and what to say of it.
struct RunWatch
{
    ToolCall call; ///< The call that posted it.
    const QObject *context = nullptr; ///< The call's.
    QString who; ///< The object, briefly.
    QString thread; ///< The port's name.
    std::shared_ptr<Detail::PortRequestState> request; ///< The request.
    std::chrono::milliseconds limit{ 0 }; ///< blockedCallTimeout; 0 waits forever.
    /// How long it had run at the last progress sent, so that each is larger: a timer may
    /// fire a millisecond early (Qt keeps whole milliseconds), and MCP's progress must
    /// increase. Read and written in the call's thread only.
    mutable std::chrono::milliseconds reported{ -1 };
};

/// @brief In @p delay, and then while @p w's request runs: progress every
///        kRunningProgressEvery, and the call's answer once it has run for the limit
///        (design 0174). Ends with the call.
void watchRun(const std::shared_ptr<const RunWatch> &w, std::chrono::milliseconds delay)
{
    QTimer::singleShot(delay, Qt::PreciseTimer, w->context, [w] {
        if (w->call.isFinished() || w->request->abandoned())
            return;
        const bool limited = w->limit > std::chrono::milliseconds::zero();
        if (!w->request->started()) { // waiting to start: failIfNotPumped() decides that
            watchRun(w, progressEvery(w->limit));
            return;
        }
        const std::chrono::milliseconds ran = w->request->runningFor();
        if (limited && ran >= w->limit) {
            // It can't be stopped; whatever it returns later is dropped: the call is answered.
            w->call.fail(QStringLiteral("%1's request has run on thread %2 for %3 s and goes "
                                        "on: it can't be stopped from here. Don't repeat it; "
                                        "check its effect in the thread's objects.")
                                 .arg(w->who, w->thread, secondsText(ran)));
            return;
        }
        if (ran > w->reported) {
            w->reported = ran;
            w->call.reportProgress(static_cast<double>(ran.count()) / 1000.0, -1,
                                   QStringLiteral("Running on thread %1 for %2 s")
                                           .arg(w->thread, secondsText(ran)));
        }
        const std::chrono::milliseconds every = progressEvery(w->limit);
        watchRun(w, limited ? std::min(every, w->limit - ran) : every);
    });
}

} // namespace

void Detail::failIfNotPumped(const ToolCall &call, const Server &server, const QObject *context,
                             const QObject *o, const std::shared_ptr<PortState> &port,
                             const std::shared_ptr<PortRequestState> &request)
{
    const ServerLimits limits = server.limits();
    const QString who = describeBrief(o);
    const QString thread = QString::fromStdString(port->name);
    const std::chrono::milliseconds pumpLimit = limits.guiResponseTimeout;
    if (pumpLimit > std::chrono::milliseconds::zero()) {
        QTimer::singleShot(pumpLimit, context, [call, who, thread, port, pumpLimit, request] {
            // Started in time, it runs on (design 0174); given up before, it never runs, so a
            // retry doesn't do it twice.
            if (!request->abandon())
                return;
            const std::shared_ptr<const PortRequestState> busy = port->running();
            call.fail(busy ? QStringLiteral("%1 is shown by thread %2, which is still running "
                                            "%3, started %4 s ago, and didn't pump its port "
                                            "within %5 s. The request was dropped and won't "
                                            "run later.")
                                      .arg(who, thread, requestText(*busy),
                                           secondsText(busy->runningFor()), secondsText(pumpLimit))
                           : QStringLiteral("%1 is shown by thread %2, which didn't pump its port "
                                            "within %3 s: it may be busy, or waiting with no "
                                            "wake set. The request was dropped and won't run "
                                            "later.")
                                      .arg(who, thread, secondsText(pumpLimit)));
        });
    }
    const std::chrono::milliseconds runLimit = limits.blockedCallTimeout;
    watchRun(std::make_shared<const RunWatch>(
                     RunWatch{ call, context, who, thread, request, runLimit }),
             progressEvery(runLimit));
}

namespace {

/// @brief One port's part of a readPortObjects(): what it reads, and whether it has.
struct PortRead
{
    std::shared_ptr<Detail::PortState> port; ///< The port.
    std::vector<std::uint64_t> ids; ///< Its objects to read.
    QList<QPointer<QObject>> standIns; ///< Their stand-ins, refreshed when read.
    std::shared_ptr<Detail::PortRequestState> request; ///< Given up if it doesn't pump.
    bool done = false; ///< Read, or its thread ended.
};

/// @brief What a readPortObjects() waits for. Only on the server's thread.
struct PortReads
{
    std::vector<PortRead> reads; ///< One for each port.
    std::size_t pending = 0; ///< Reads not done.
    bool finished = false; ///< Whether `then` has run.
    std::function<void(const QStringList &late)> then; ///< What to run after.

    /// @brief Marks read @p i done, and runs `then` after the last one.
    void doneWith(std::size_t i)
    {
        PortRead &r = reads.at(i);
        if (finished || r.done)
            return;
        r.done = true;
        for (const QPointer<QObject> &o : std::as_const(r.standIns)) {
            if (auto *s = qobject_cast<Detail::StandIn *>(o.data()))
                s->reread();
        }
        if (--pending == 0) {
            finished = true;
            then({ });
        }
    }
};

} // namespace

namespace {

/// @brief The port objects that @p standIns show, one read for each port.
std::vector<PortRead> readsByPort(const QList<QPointer<QObject>> &standIns)
{
    std::vector<PortRead> reads;
    for (const QPointer<QObject> &o : standIns) {
        const auto portObject = o ? Detail::portObjectOf(o) : std::nullopt;
        if (!portObject)
            continue;
        auto read = std::find_if(reads.begin(), reads.end(),
                                 [&](const PortRead &r) { return r.port == portObject->first; });
        if (read == reads.end()) {
            reads.push_back({ portObject->first,
                              { },
                              { },
                              std::make_shared<Detail::PortRequestState>(),
                              false });
            read = std::prev(reads.end());
        }
        read->ids.push_back(portObject->second);
        read->standIns << o;
    }
    return reads;
}

} // namespace

void Detail::readPortObjects(const QList<QPointer<QObject>> &standIns, const Server &server,
                             const QObject *context,
                             std::function<void(const QStringList &late)> then)
{
    const auto state = std::make_shared<PortReads>();
    state->reads = readsByPort(standIns);
    if (state->reads.empty()) {
        then({ });
        return;
    }
    state->pending = state->reads.size();
    state->then = std::move(then);
    const std::shared_ptr<HomeLink> home = ServerPrivate::get(&server)->homeLink;
    for (std::size_t i = 0; i < state->reads.size(); ++i) {
        const PortRead &r = state->reads.at(i);
        // Each runs on its port's thread, and comes back here through the server's link.
        const bool posted = r.port->post(
                { [port = r.port, ids = r.ids, request = r.request, home, state, i] {
                     if (!port->begin(request))
                         return; // given up
                     for (const std::uint64_t id : ids)
                         port->readObject(id);
                     home->post([state, i] { state->doneWith(i); });
                 },
                  [home, state, i] { home->post([state, i] { state->doneWith(i); }); } });
        if (!posted)
            state->doneWith(i); // the thread has ended: its stand-ins go with it
    }
    const std::chrono::milliseconds limit = server.limits().guiResponseTimeout;
    if (limit <= std::chrono::milliseconds::zero() || state->finished)
        return;
    QTimer::singleShot(limit, context, [state] {
        if (state->finished)
            return;
        state->finished = true;
        QStringList late;
        for (const PortRead &r : state->reads) {
            if (r.done)
                continue;
            r.request->abandon(); // if it hasn't started, it never will
            late << QString::fromStdString(r.port->name);
        }
        state->then(late);
    });
}

void installIntrospectionTools(Server &server)
{
    // object_invoke's kept values go with their server (design 0195).
    const void *const serverAddress = &server;
    QObject::connect(&server, &QObject::destroyed,
                     [serverAddress] { Detail::forgetKeptValues(serverAddress); });
    server.appendInstructions(QStringLiteral(
            "Use object_tree to discover the application's objects (widgets, Qt Quick items, "
            "windows) and object_inspect, object_set and object_invoke to examine and change them. "
            "Tools that take an object accept an object spec: an id like '@0x7f..' from "
            "object_tree; an objectName or class name (a type written in QML matches by its QML "
            "name, e.g. 'ControlPanel'); 'Class#objectName'; 'Class[property=value]', e.g. "
            "'QPushButton[text=OK]', or [text*=part] for part of a value; or a '/'-separated "
            "path of those, each part searched below the previous one; a part starting with '^' "
            "is the nearest ancestor that fits it, and [property] means it has that property: "
            "'#label/^[coordinate]'. Visible objects match first."));
    Detail::installThreadPortTree(); // threads without an event loop (design 0062)
    Detail::installPortModelRead(server); // port objects' tables (design 0102)
    Detail::installSurfaceTools(server); // surfaces without Qt GUI (design 0158)
    installObjectTree(server);
    installObjectInspect(server);
    installObjectSetProperty(server);
    installObjectInvoke(server);
    installSignalTools(server);
    installStateTools(server);
}

} // namespace Sonde
