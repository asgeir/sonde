/// @file qmltools.cpp
/// @brief The qml_eval tool.

#include "standin_p.h"

#include <sonde/objecttree.h>
#include <sonde/qmltools.h>
#include <sonde/qmlwindowtools.h>
#include <sonde/schema.h>

#include <QtCore/QElapsedTimer>
#include <QtCore/QThread>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QRegularExpression>
#include <QtCore/QSet>
#include <QtQml/QJSValue>
#include <QtQml/QQmlContext>
#include <QtQml/QQmlEngine>
#include <QtQml/QQmlExpression>

#include <condition_variable>
#include <mutex>
#include <thread>

namespace Sonde {

using namespace ObjectTree;

namespace {

/// @brief Default and longest time an expression may run.
constexpr int kDefaultTimeoutMs = 2000;
constexpr int kMaxTimeoutMs = 10000; ///< See kDefaultTimeoutMs.

/// @brief Interrupts @p engine's JavaScript if it is still running after @p ms milliseconds.
///
/// QJSEngine::setInterrupted() is meant to be called from another thread, which
/// is the only way to stop a loop that never returns to the event loop.
class Watchdog
{
public:
    /// @brief Starts watching.
    Watchdog(QJSEngine *engine, int ms) : m_engine(engine)
    {
        m_thread = std::thread([this, ms] {
            std::unique_lock lock(m_mutex);
            if (!m_done.wait_for(lock, std::chrono::milliseconds(ms),
                                 [this] { return m_finished; })) {
                m_fired = true;
                m_engine->setInterrupted(true);
            }
        });
    }
    /// @brief Stops watching, and clears the interruption so the engine works again.
    ~Watchdog()
    {
        {
            const std::scoped_lock lock(m_mutex);
            m_finished = true;
        }
        m_done.notify_one();
        m_thread.join();
        if (m_fired)
            m_engine->setInterrupted(false);
    }
    Q_DISABLE_COPY_MOVE(Watchdog)

    /// @brief Notes that the evaluation returned. @return Whether the time ran out before:
    ///        from now on, the watchdog doesn't interrupt it.
    bool finish()
    {
        const std::scoped_lock lock(m_mutex);
        m_finished = true;
        return m_fired;
    }

private:
    QJSEngine *m_engine; ///< Engine to interrupt.
    std::mutex m_mutex; ///< Guards m_finished and m_fired.
    std::condition_variable m_done; ///< Signals that the evaluation returned.
    bool m_finished = false; ///< Set when the evaluation returned.
    bool m_fired = false; ///< Set when the engine was interrupted.
    std::thread m_thread; ///< The watching thread.
};

/// @brief @p v as JSON; variantToJson() unwraps JavaScript values, and this
///        names undefined.
QJsonValue resultJson(const QVariant &v)
{
    if (v.metaType() == QMetaType::fromType<QJSValue>() && v.value<QJSValue>().isUndefined())
        return QStringLiteral("undefined");
    return variantToJson(v);
}

/// @brief How many objects ownFileContext() looks through.
constexpr int kMaxContextSearch = 500;

/// @brief The context of @p o's own file, when @p o is the root of a type written in QML and
///        declared in another file; else nullptr.
///
/// qmlContext() gives the context of the file that declares the object, as a binding there
/// sees it: the ids and imports of that file. The type's own file has a context of its own,
/// with its ids and imports, whose context object is the root and whose parent is the
/// declaring file's. Qt has no public way from the root to it, but everything declared in
/// the file has it in its chain of contexts.
QQmlContext *ownFileContext(QObject *o)
{
    const QQmlContext *outer = qmlContext(o);
    if (!outer || outer->contextObject() == o)
        return nullptr; // the root of a component made from C++: its context is its file's
    QObjectList queue = o->children() + children(o);
    QSet<QObject *> seen{ o };
    for (qsizetype i = 0; i < queue.size() && seen.size() < kMaxContextSearch; ++i) {
        QObject *c = queue.at(i);
        if (seen.contains(c))
            continue;
        seen.insert(c);
        for (QQmlContext *x = qmlContext(c); x && x != outer; x = x->parentContext()) {
            if (x->contextObject() == o)
                return x;
        }
        queue += c->children() + children(c);
    }
    return nullptr;
}

/// @brief What evaluating an expression gave.
struct Evaluation
{
    QVariant value; ///< Its value.
    bool undefined = false; ///< Whether the value is undefined.
    bool interrupted = false; ///< Whether the watchdog stopped it.
    QString error; ///< The error, if it threw.
    bool referenceError = false; ///< Whether it threw for a name that isn't in scope.
};

/// @brief Evaluates @p source in @p context with @p scope, stopping it after @p timeout ms.
Evaluation evaluate(QQmlEngine *engine, QQmlContext *context, QObject *scope, const QString &source,
                    int timeout)
{
    Evaluation e;
    QQmlExpression expression(context, scope, source);
    // Named, so that a binding it makes (Qt.binding) says later where it came from.
    expression.setSourceLocation(QStringLiteral("sonde:qml_eval"), 1);
    {
        Watchdog watchdog(engine, timeout);
        e.value = expression.evaluate(&e.undefined);
        e.interrupted = watchdog.finish();
    }
    if (expression.hasError()) {
        e.error = expression.error().toString();
        e.referenceError =
                expression.error().description().contains(QLatin1String("ReferenceError"));
    }
    return e;
}

/// @brief The name a ReferenceError's @p message says is not defined; empty if it names none.
QString missingName(const QString &message)
{
    static const QRegularExpression notDefined(
            QStringLiteral(R"(ReferenceError: ([A-Za-z_$][A-Za-z0-9_$]*) is not defined)"));
    return notDefined.match(message).captured(1);
}

/// @brief Whether @p name is defined in @p context, for @p scope. Reading typeof of a plain
///        name runs no code of the application's (a property's getter runs, as any read does).
bool definedIn(QQmlEngine *engine, QQmlContext *context, QObject *scope, const QString &name,
               int timeout)
{
    if (name.isEmpty())
        return false;
    const Evaluation e = evaluate(engine, context, scope,
                                  QStringLiteral("typeof %1 !== \"undefined\"").arg(name), timeout);
    return e.error.isEmpty() && !e.interrupted && e.value.toBool();
}

/// @brief What to write instead of @p name, which isn't defined for @p o, if it is an object's
///        objectName: its id, when @p o's file or its own type's has one; else the object
///        itself, as 'object'. Empty if no object declared in QML has the name.
QString objectNameHint(QObject *o, const QString &name)
{
    if (name.isEmpty())
        return { };
    const auto named = find(QLatin1Char('#') + name);
    if (!named || (*named)->thread() != QThread::currentThread() || !qmlContext(*named))
        return { };
    for (const QQmlContext *context : { qmlContext(o), ownFileContext(o) }) {
        const QString id = context ? context->nameForObject(*named) : QString();
        if (!id.isEmpty()) {
            return QStringLiteral(" %1 is an objectName, which QML doesn't look up: here its id "
                                  "is %2.")
                    .arg(name, id);
        }
    }
    return QStringLiteral(" %1 is an objectName, which QML doesn't look up, and the object has no "
                          "id here: give it as 'object'.")
            .arg(name);
}

/// @brief The qml_eval tool.
ToolResult qmlEval(const QJsonObject &args)
{
    Detail::applicationMayHaveRun(); // the script may change what Sonde has learnt (0052)
    const auto found = find(args.value(QStringLiteral("object")).toString());
    if (!found)
        return ToolResult::error(found.error().message);
    QObject *o = *found;
    QQmlContext *context = qmlContext(o);
    QQmlEngine *engine = qmlEngine(o);
    if (!context || !engine) {
        return ToolResult::error(
                QStringLiteral(
                        "%1 was not created by QML, so it has no QML context; give an object "
                        "declared in QML (object_inspect shows 'qml:' for those)")
                        .arg(describe(o)));
    }
    if (o->thread() != QThread::currentThread() || engine->thread() != QThread::currentThread()) {
        // Its bindings and properties belong to that thread (design 0059).
        return ToolResult::error(
                QStringLiteral("%1: qml_eval can only evaluate on objects of the main thread")
                        .arg(describe(o)));
    }
    const QString source = args.value(QStringLiteral("expression")).toString();
    const int timeout = qBound(1, args.value(QStringLiteral("timeoutMs")).toInt(kDefaultTimeoutMs),
                               kMaxTimeoutMs);

    QElapsedTimer elapsed;
    elapsed.start();
    Evaluation e = evaluate(engine, context, o, source, timeout);
    // A name the declaring file doesn't have may be one the object's own file has: an id or
    // an import of the type's file, as a binding written there would see.
    // Only when that file has the missing name: the expression ran up to the error, and
    // running it again repeats what it did (design 0092).
    if (!e.interrupted && e.referenceError) {
        QQmlContext *own = ownFileContext(o);
        if (own && definedIn(engine, own, o, missingName(e.error), timeout))
            e = evaluate(engine, own, o, source, timeout);
    }
    if (e.interrupted) {
        return ToolResult::error(
                QStringLiteral(
                        "Interrupted after %1 ms (the limit is timeoutMs=%2): the expression "
                        "didn't finish")
                        .arg(elapsed.elapsed())
                        .arg(timeout));
    }
    if (e.referenceError) {
        return ToolResult::error(
                QStringLiteral("Error: %1.%2 In scope: the object's properties, and the ids and "
                               "imports of the file that declares it (object_inspect's "
                               "'qml:') and of its own type's file. An application object "
                               "imported elsewhere can be given to ui_open in 'objects'")
                        .arg(e.error, objectNameHint(o, missingName(e.error))));
    }
    if (!e.error.isEmpty())
        return ToolResult::error(QStringLiteral("Error: ") + e.error);
    const QJsonValue json =
            e.undefined ? QJsonValue(QStringLiteral("undefined")) : resultJson(e.value);
    return ToolResult::structured(
            { { QStringLiteral("value"), json }, { QStringLiteral("undefined"), e.undefined } });
}

} // namespace

void installQmlEvalTool(Server &server)
{
    ToolDefinition def;
    def.name = QStringLiteral("qml_eval");
    def.title = QStringLiteral("Evaluate QML");
    def.description = QStringLiteral(
            "Evaluate JavaScript in the QML context of an object declared in QML, as a "
            "binding on it would: its properties, its file's ids, context properties and "
            "imports are in scope (for a type's root, its own file's too), e.g. "
            "'listView.count' or 'model.get(0).name'.");
    def.inputSchema = Schema::object(
            {
                    { QStringLiteral("object"),
                      Schema::property(
                              JsonType::String,
                              QStringLiteral("Object spec of an object declared in QML.")) },
                    { QStringLiteral("expression"),
                      Schema::property(JsonType::String,
                                       QStringLiteral("JavaScript expression.")) },
                    { QStringLiteral("timeoutMs"),
                      Schema::property(JsonType::Integer, QStringLiteral("Longest run.")) },
            },
            { QStringLiteral("object"), QStringLiteral("expression") });
    server.addTool(def, qmlEval);
}

QmlTemplateTrust *installQmlTools(Server &server)
{
    if (!server.hasTool(QStringLiteral("qml_eval")))
        installQmlEvalTool(server);
    if (!server.hasTool(QStringLiteral("qml_binding")))
        installQmlBindingTool(server);
    return installQmlWindowTools(server);
}

} // namespace Sonde
