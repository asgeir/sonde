/// @file eventstack.cpp
/// @brief Private: the code behind an event (design 0150).

#include "eventstack_p.h"

#include "eventsource_p.h"

#include <sonde/schema.h>

#include <QtCore/QByteArray>
#include <QtCore/QHash>
#include <QtCore/QRegularExpression>

#include <algorithm>
#include <atomic>
#include <iterator>
#include <mutex>
#include <utility>

namespace Sonde::Detail {

/// @brief The named C++ frames of a stack, shared by every event that happened there.
struct NamedStack
{
    QJsonArray frames; ///< As FrameNamer::frames() gives them, less what delivers the event.
    QJsonArray modules; ///< The modules they index.
    int cause = -1; ///< Index of the application's function, or -1 (causeIn()).
    quintptr causeAddress = 0; ///< Its return address.
    int through = -1; ///< Index of the function of Qt's that decided to, or -1 (decidedIn()).
    bool throughCertain = false; ///< It decided, not only carried it out.
    int end = 0; ///< Index in the raw addresses of the first frame that isn't part of it.
    bool destroying = false; ///< The object was being destroyed.
    quint64 mark = 0; ///< loadedModulesMark() of that address when it was named.
    int qml = -1; ///< Index of the first frame in QtQml, where QML's own frames belong; or -1.
};

namespace {

/// @brief Where QML's stacks come from. Set once, before any event; read on any thread.
std::atomic<const ScriptStacks *> &scriptStacks()
{
    static std::atomic<const ScriptStacks *> stacks{ nullptr };
    return stacks;
}

/// @brief The event a thread is emitting with emitWithStack().
struct Emitting
{
    QString source; ///< Its source's name.
    std::shared_ptr<const EventCallStack> stack; ///< Its stack.
};

/// @brief The event this thread is emitting.
Emitting &emitting()
{
    thread_local Emitting event;
    return event;
}

/// @brief @p frame's module's name among @p modules.
QString moduleName(const QJsonObject &frame, const QJsonArray &modules)
{
    return modules.at(frame.value(QStringLiteral("module")).toInt())
            .toObject()
            .value(QStringLiteral("name"))
            .toString();
}

/// @brief How many frames at the top of @p frames are Qt's bringing the event to Sonde: an
///        event's stack starts at the code that sent it, a signal's at its emission.
int deliveryFrames(const QJsonArray &frames, const QJsonArray &modules, bool emission)
{
    constexpr int kMostDelivery = 12; // the application's own notify() may be among them
    const int most = static_cast<int>(qMin<qsizetype>(frames.size(), kMostDelivery));
    const auto nameOf = [&frames](int i) {
        return frames.at(i).toObject().value(QStringLiteral("name")).toString();
    };
    int skip = 0;
    if (emission) {
        const auto activates = [&](int i) {
            const QString name = nameOf(i);
            // DbgHelp's names have no return types and no parameters.
            static const QRegularExpression activate(
                    QStringLiteral("^(void )?(doActivate<|QMetaObject::activate([(<]|$))"));
            // A stripped QtCore has no name for doActivate(), which it doesn't export.
            return name.isEmpty() ? moduleName(frames.at(i).toObject(), modules)
                                            .contains(QLatin1StringView("Core"))
                                  : activate.match(name).hasMatch();
        };
        while (skip < most && activates(skip))
            ++skip;
        return skip;
    }
    static const QRegularExpression notify(
            QStringLiteral("^QCoreApplication::notifyInternal2(\\(|$)"));
    for (int i = 0; i < most; ++i) {
        if (notify.match(nameOf(i)).hasMatch())
            return i + 1;
    }
    return 0;
}

/// @brief What stacksNamedForTest() gives.
std::atomic<quint64> &stacksNamed()
{
    static std::atomic<quint64> count{ 0 };
    return count;
}

/// @brief Names @p raw, the stack of an emission of @p signal or (empty) of an event of an
///        object of @p classes.
std::shared_ptr<const NamedStack> nameStack(const RawStack &raw, const QString &signal,
                                            const QStringList &classes)
{
    stacksNamed().fetch_add(1, std::memory_order_relaxed);
    // Not Qt's own symbols: this may be the application's main thread.
    FrameNamer namer(FrameNamer::Tables::Applications);
    QJsonArray frames = namer.frames(raw);
    // No link-register frames in a thread's own stack, so the two go frame by frame.
    for (int i = 0; i < raw.count && i < frames.size(); ++i) {
        QJsonObject frame = frames.at(i).toObject();
        if (frame.contains(QStringLiteral("name")))
            continue;
        const QString name = landmarkName(raw.pcs.at(static_cast<std::size_t>(i)));
        if (!name.isEmpty()) {
            frame.insert(QStringLiteral("name"), name);
            frames.replace(i, frame);
        }
    }
    const int skip = deliveryFrames(frames, namer.modules(), !signal.isEmpty());
    for (int i = 0; i < skip; ++i)
        frames.removeFirst();
    if (skip > 0 && !frames.isEmpty()) {
        // The top frame is looked up as it is, so it has to point into its call.
        QJsonObject top = frames.first().toObject();
        if (top.contains(QStringLiteral("offset"))) {
            top.insert(QStringLiteral("offset"),
                       top.value(QStringLiteral("offset")).toInteger() - 1);
            frames.replace(0, top);
        }
    }
    auto stack = std::make_shared<NamedStack>();
    stack->modules = namer.modules();
    stack->cause = causeIn(frames, stack->modules, signal, classes);
    const Decision decision = decidedIn(frames, stack->modules);
    stack->through = decision.frame;
    stack->throughCertain = decision.certain;
    stack->end = decision.end + skip;
    stack->destroying = decision.destroying;
    if (stack->cause >= 0) {
        const int index = stack->cause + skip;
        stack->causeAddress = raw.pcs.at(static_cast<std::size_t>(index));
        stack->mark = loadedModulesMark(stack->causeAddress);
    }
    const ScriptStacks *const script = scriptStacks().load();
    for (int i = skip; script && i < raw.count; ++i) {
        if (script->qml.contains(raw.pcs.at(static_cast<std::size_t>(i)))) {
            stack->qml = i - skip;
            break;
        }
    }
    stack->frames = std::move(frames);
    return stack;
}

/// @brief The stacks named so far, by their addresses: a signal that fires often does so from
///        few places, and naming a stack costs a hundred times what taking it does.
class NamedStacks
{
public:
    /// @brief @p raw named, by an earlier call if there was one.
    std::shared_ptr<const NamedStack> find(const RawStack &raw, const QString &signal,
                                           const QStringList &classes)
    {
        QByteArray key(
                reinterpret_cast<const char *>(
                        raw.pcs.data()), // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): the addresses as bytes
                static_cast<qsizetype>(sizeof(quintptr)) * raw.count);
        key += signal.toUtf8() + '\n' + classes.join(QLatin1Char('\n')).toUtf8();
        {
            const std::scoped_lock lock(m_mutex);
            const auto known = m_stacks.value(key);
            // A plugin may have been unloaded, and another loaded in its place.
            if (known
                && (known->cause < 0 || known->mark == loadedModulesMark(known->causeAddress)))
                return known;
        }
        // Not under the lock: it can take milliseconds, and other threads emit too.
        auto stack = nameStack(raw, signal, classes);
        const std::scoped_lock lock(m_mutex);
        if (m_stacks.size() >= kMost)
            m_stacks.clear();
        m_stacks.insert(key, stack);
        return stack;
    }

private:
    static constexpr qsizetype kMost = 512; ///< Stacks kept; then all are forgotten.
    std::mutex m_mutex; ///< Guards m_stacks.
    QHash<QByteArray, std::shared_ptr<const NamedStack>> m_stacks; ///< By addresses and signal.
};

/// @brief The process's named stacks.
NamedStacks &namedStacks()
{
    static NamedStacks stacks;
    return stacks;
}

/// @brief @p frames with only the modules they index, of @p modules, renumbered.
std::pair<QJsonArray, QJsonArray> withUsedModules(QJsonArray frames, const QJsonArray &modules)
{
    QList<int> used;
    QJsonArray kept;
    for (qsizetype i = 0; i < frames.size(); ++i) {
        QJsonObject frame = frames.at(i).toObject();
        if (!frame.contains(QStringLiteral("module")))
            continue;
        const int module = frame.value(QStringLiteral("module")).toInt();
        if (!used.contains(module)) {
            used.append(module);
            kept.append(modules.at(module));
        }
        frame.insert(QStringLiteral("module"), static_cast<int>(used.indexOf(module)));
        frames.replace(i, frame);
    }
    return { frames, kept };
}

} // namespace

quint64 stacksNamedForTest()
{
    return stacksNamed().load();
}

EventCallStack::EventCallStack(std::shared_ptr<const NamedStack> stack, QJsonArray script,
                               QString handler, int handlerFrame)
    : m_stack(std::move(stack)),
      m_script(std::move(script)),
      m_handler(std::move(handler)),
      m_handlerFrame(handlerFrame)
{
}

bool EventCallStack::causedByScript() const
{
    return !m_script.isEmpty() && (m_stack->cause < 0 || m_stack->qml < m_stack->cause);
}

QJsonObject EventCallStack::by() const
{
    const QString file = QStringLiteral("file");
    const QString line = QStringLiteral("line");
    if (causedByScript()) {
        const QJsonObject top = m_script.first().toObject();
        return { { QStringLiteral("function"), top.value(QStringLiteral("name")) },
                 { file, top.value(file) },
                 { line, top.value(line) } };
    }
    if (m_stack->cause < 0)
        return { };
    const QJsonObject frame = m_stack->frames.at(m_stack->cause).toObject();
    QJsonObject by{ { QStringLiteral("module"), moduleName(frame, m_stack->modules) } };
    const QString name = frame.value(QStringLiteral("name")).toString();
    if (name.isEmpty()) {
        by.insert(QStringLiteral("offset"), frame.value(QStringLiteral("offset")));
    } else {
        by.insert(QStringLiteral("function"), name);
    }
    if (frame.contains(file)) {
        by.insert(file, frame.value(file));
        by.insert(line, frame.value(line));
    }
    return by;
}

QString EventCallStack::byText() const
{
    QJsonObject frame;
    if (causedByScript()) {
        frame = m_script.first().toObject();
    } else if (m_stack->cause >= 0) {
        frame = m_stack->frames.at(m_stack->cause).toObject();
    } else {
        return { };
    }
    return formatFrames({ frame }, m_stack->modules, { }).simplified();
}

QJsonObject EventCallStack::through() const
{
    if (causedByScript() || m_stack->cause >= 0)
        return { };
    // Not one below a nested event loop: that didn't cause what happens in the loop.
    if (!m_stack->throughCertain && m_handlerFrame >= 0 && m_handlerFrame < m_stack->end)
        return { { QStringLiteral("function"), m_handler } };
    if (m_stack->through < 0)
        return { };
    const QJsonObject frame = m_stack->frames.at(m_stack->through).toObject();
    return { { QStringLiteral("function"), frame.value(QStringLiteral("name")) },
             { QStringLiteral("module"), moduleName(frame, m_stack->modules) } };
}

QString EventCallStack::throughText() const
{
    const QString name = through().value(QStringLiteral("function")).toString();
    return name.isEmpty() ? name : plainFunctionName(name);
}

bool EventCallStack::destroying() const
{
    return m_stack->destroying;
}

QJsonArray EventCallStack::frames() const
{
    if (m_script.isEmpty())
        return m_stack->frames;
    QJsonArray all;
    const qsizetype at = qMax(0, m_stack->qml);
    for (qsizetype i = 0; i < m_stack->frames.size(); ++i) {
        if (i == at) {
            for (const auto &frame : m_script)
                all.append(frame);
        }
        all.append(m_stack->frames.at(i));
    }
    return all;
}

Event EventCallStack::addedTo(Event event, bool full) const
{
    const auto [frames, modules] = withUsedModules(
            full ? this->frames() : foldLibraryFrames(this->frames(), m_stack->modules),
            m_stack->modules);
    event.data.insert(QStringLiteral("samples"),
                      QJsonArray{ QJsonObject{ { QStringLiteral("frames"), frames } } });
    event.data.insert(QStringLiteral("modules"), modules);
    // The call that reads this event alone, unfolded (design 0196).
    const QString unfold = full ? QString()
                                : QStringLiteral("; event_read {\"sinceSequence\": %1, \"limit\": "
                                                 "1, \"stacks\": \"full\"} shows them")
                                          .arg(event.sequence - 1);
    event.message += QStringLiteral("; the stack:\n")
            + formatFrames(frames, modules, QStringLiteral("  "), unfold);
    return event;
}

std::optional<EventStack> EventStack::take(const void *below, const QObject *object,
                                           const QString &signal, const QStringList &classes)
{
    EventStack stack;
    if (!StackCapture::here(below, stack.m_raw))
        return std::nullopt;
    stack.m_signal = signal;
    stack.m_classes = classes;
    const ScriptStacks *const script = scriptStacks().load();
    const auto *const end = std::next(stack.m_raw.pcs.data(), stack.m_raw.count);
    if (script && std::any_of(std::as_const(stack.m_raw.pcs).data(), end, [script](quintptr pc) {
            return script->qml.contains(pc);
        })) {
        stack.m_script = script->provider(object);
    }
    return stack;
}

void EventStack::setHandler(const EventStack &delivery, const QString &handler)
{
    // The delivery's stack starts at the filter's callers in Qt, which have returned by the
    // time the handler runs. Below them, this stack goes on with the same calls, if and only
    // if the delivery isn't over: another event's would have had its own stack taken.
    constexpr int kFiltersCallers = 4;
    // A deep stack is cut at its bottom, so this one may end first; then this many must match.
    // The first few are the delivery's own: which event, to whom it was sent, and from where.
    constexpr int kEnough = 4;
    const auto *const mine = m_raw.pcs.data();
    const auto *const theirs = delivery.m_raw.pcs.data();
    for (int skip = 1; skip <= kFiltersCallers && skip < delivery.m_raw.count; ++skip) {
        const auto *const from = std::next(theirs, skip);
        const auto length = delivery.m_raw.count - skip;
        for (int i = 0; i < m_raw.count; ++i) {
            const int common = std::min(length, m_raw.count - i);
            if (std::equal(std::next(mine, i), std::next(mine, i + common), from)
                && (common == length || common >= kEnough)) {
                m_handler = handler;
                m_handlerFrame = i;
                return;
            }
        }
    }
}

std::shared_ptr<const EventCallStack> EventStack::named() const
{
    return std::make_shared<const EventCallStack>(namedStacks().find(m_raw, m_signal, m_classes),
                                                  m_script, m_handler, m_handlerFrame);
}

void emitWithStack(EventSource *source, LogLevel level, const QString &message,
                   const QString &category, QJsonObject data,
                   const std::optional<EventStack> &stack, QtsFunction qts)
{
    if (!stack) {
        source->emitEvent(level, message, category, data);
        return;
    }
    const std::shared_ptr<const EventCallStack> named = stack->named();
    QString text = message;
    if (const QString by = named->byText(); !by.isEmpty()) {
        text += QStringLiteral("; by ") + by;
        data.insert(QStringLiteral("by"), named->by());
    } else if (const QString through = named->throughText();
               qts == QtsFunction::Named && !through.isEmpty()) {
        text += QStringLiteral("; through ") + through;
        data.insert(QStringLiteral("through"), named->through());
    }
    const Emitting before = std::exchange(emitting(), Emitting{ source->name(), named });
    source->emitEvent(level, text, category, data);
    emitting() = before;
}

std::shared_ptr<const EventCallStack> stackBeingEmitted(const Event &event)
{
    // Another source's event, such as a line logged by what this one is delivered to, isn't
    // from that code.
    const Emitting &now = emitting();
    return now.source == event.source ? now.stack : nullptr;
}

QJsonObject eventStackProperties()
{
    const auto text = [](const QString &what) { return Schema::property(JsonType::String, what); };
    const auto number = [](const QString &what) {
        return Schema::property(JsonType::Integer, what);
    };
    const QJsonObject by = closedObject(
            { { QStringLiteral("function"), text(QStringLiteral("Its name, when known.")) },
              { QStringLiteral("module"), text(QStringLiteral("C++: the binary it is in.")) },
              { QStringLiteral("offset"),
                number(QStringLiteral("In the module, when the function has no name.")) },
              { QStringLiteral("file"), text(QStringLiteral("Its source file, when known.")) },
              { QStringLiteral("line"), number(QStringLiteral("The line in it.")) } },
            { },
            QStringLiteral("The application's function nearest the event, in C++ or QML, that "
                           "caused it; none when it came through Qt's own code."));
    const QJsonObject anything{ { QStringLiteral("type"), QStringLiteral("object") } };
    return { { QStringLiteral("by"), by },
             { QStringLiteral("samples"),
               Schema::arrayProperty(anything,
                                     QStringLiteral("event_read with stacks: the call stack, as "
                                                    "one sample of a stall's.")) },
             { QStringLiteral("modules"),
               Schema::arrayProperty(anything, QStringLiteral("The modules its frames index.")) } };
}

QJsonObject throughProperty()
{
    const auto text = [](const QString &what) { return Schema::property(JsonType::String, what); };
    return closedObject(
            { { QStringLiteral("function"), text(QStringLiteral("Its name.")) },
              { QStringLiteral("module"),
                text(QStringLiteral("The binary it is in; not for one that is known from the "
                                    "event it handles.")) } },
            { },
            QStringLiteral("Without `by`: Qt's own function that decided to, such as "
                           "QMenu::keyPressEvent() for Escape."));
}

void setScriptStacks(const ScriptStacks &stacks)
{
    // Kept for the process's life: another thread may be reading it.
    static const ScriptStacks kept = stacks;
    scriptStacks().store(&kept);
}

} // namespace Sonde::Detail
