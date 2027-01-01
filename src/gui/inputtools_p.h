#pragma once

/// @file inputtools_p.h
/// @brief Private: what the mouse tools (inputtools.cpp) and the keyboard tools
///        (keyboardtools.cpp) share.

#include "inputchanges_p.h"
#include "eventfilters_p.h"

#include <sonde/guiintegration.h>
#include <sonde/objecttree.h>
#include <sonde/server.h>
#include <sonde/types.h>

#include <QtCore/QAbstractItemModel>
#include <QtCore/QCoreApplication>
#include <QtCore/QEvent>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtGui/QKeyEvent>
#include <QtGui/QKeySequence>
#include <QtGui/QMouseEvent>

#include <functional>
#include <memory>
#include <optional>

QT_BEGIN_NAMESPACE
class QWindow;
QT_END_NAMESPACE

namespace Sonde {

/// @brief Registers `sonde/recordStart` and `sonde/recordStop` (design 0035, phase 2), in
///        recorder.cpp. installInputTools() calls it.
void installRecording(Server &server);

/// @brief The recorder, for the hand-over panel's "show me" turns (design 0049).
namespace Recording {
/// @brief Who started a recording: one at a time, whoever it is.
enum class Owner {
    Command, ///< `sonde record` (`sonde/recordStart`).
    Handover, ///< app_handover "show" (design 0049).
    Bug, ///< A BugRecorder (design 0055).
};
/// @brief Why another recording can't start while @p owner's runs.
QString busyBecause(Owner owner);
/// @brief Starts recording for @p owner, if it isn't already.
/// @return An empty string, or why it can't.
QString start(const Server &server, Owner owner);
/// @brief Stops @p owner's recording.
/// @return The recording, as `sonde/recordStop` gives it; empty if @p owner wasn't recording.
QJsonObject stop(const Server &server, Owner owner);
/// @brief Adds the recorder to @p server, without any tools, if it has none (design 0055).
void ensureInstalled(Server &server);
/// @brief Starts recording the user's turn, if it isn't already.
/// @return An empty string, or why it can't (`sonde record` is recording, say).
QString startForHandover(const Server &server);
/// @brief Stops recording the user's turn.
/// @return The recording, as `sonde/recordStop` gives it; empty if it wasn't recording one.
QJsonObject stopForHandover(const Server &server);
} // namespace Recording

} // namespace Sonde

namespace Sonde::Input {

/// @brief @p event as a QMouseEvent, or nullptr if it is another kind. By its type, not
///        dynamic_cast, so it works in an application built without RTTI.
inline const QMouseEvent *asMouseEvent(const QEvent *event)
{
    switch (event->type()) {
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease:
    case QEvent::MouseButtonDblClick:
    case QEvent::MouseMove:
    case QEvent::NonClientAreaMouseButtonPress:
    case QEvent::NonClientAreaMouseButtonRelease:
    case QEvent::NonClientAreaMouseButtonDblClick:
    case QEvent::NonClientAreaMouseMove:
        return static_cast<const QMouseEvent *>(event);
    default:
        return nullptr;
    }
}

// --- injecting ----------------------------------------------------------------

/// @brief The main thread's event-loop level now: 1 in the application's exec(), 2 in a
///        dialog's exec() run from there, and so on.
inline int loopLevel()
{
    return QThread::currentThread()->loopLevel();
}

/// @brief Set while an input tool injects an event, so a recording (design 0035) leaves
///        the tools' events out: to Qt they look like the person's.
///
/// Held per event-loop level (design 0092): while an injected click runs a dialog's
/// exec(), what the person does in the dialog is theirs, not the tool's.
struct Injecting
{
    Injecting()
    {
        ++depth;
        level = loopLevel();
    }
    ~Injecting()
    {
        --depth;
        level = m_previousLevel;
    }
    Q_DISABLE_COPY_MOVE(Injecting)
    /// @brief Whether a tool is injecting now, at this event-loop level.
    static bool active() { return depth > 0 && level == loopLevel(); }
    static inline int depth = 0; ///< Nested injections.
    static inline int level = 0; ///< The innermost injection's event-loop level.

private:
    int m_previousLevel = level; ///< The enclosing injection's level.
};

// --- delivery report -------------------------------------------------------

/// @brief Most deliveries one recorder keeps (input_text of a long string stops here).
constexpr qsizetype kMaxDeliveries = 256;

/// @brief Whether @p o is @p ancestor or below it, following Qt Quick's visual
///        parent ("parent" property) where there is one, else the QObject parent.
bool isWithin(const QObject *o, const QObject *ancestor);

/// @brief Records which objects receive the events the input tools inject.
///
/// While it exists it is an application event filter. Those see every event
/// QCoreApplication delivers in the main thread, including each step when Qt
/// Widgets passes an ignored event on to the parent widget, and when Qt Quick
/// offers an event to one item after another. Qt only offers an event to the
/// next object when the previous one ignored it, so in each chain every object
/// but the last ignored the event. (The last one accepted it, or was the last
/// candidate.) Windows are left out: every event reaches its window first.
///
/// The tools call mark() before injecting each event, which starts a new chain.
/// Only the "primary" event types are recorded (presses, wheel, key presses and
/// shortcuts), and only main-thread objects, which is all an application filter
/// sees. Receivers are described when the event arrives, so a receiver that is
/// deleted by its own handler is still reported correctly.
class DeliveryRecorder : public QObject
{
public:
    /// @brief Starts recording; @p target (optional) is the object the tool aimed at.
    explicit DeliveryRecorder(const QObject *target = nullptr)
        : m_previous(s_current), m_target(target), m_level(loopLevel())
    {
        s_current = this;
        Detail::installSondesEventFilter(QCoreApplication::instance(), this);
    }
    /// @brief Stops recording.
    ~DeliveryRecorder() override
    {
        s_current = m_previous;
        if (QCoreApplication *app = QCoreApplication::instance())
            app->removeEventFilter(this);
    }
    Q_DISABLE_COPY_MOVE(DeliveryRecorder)

    /// @brief Starts a new chain for an injected event of @p type (no-op without a recorder).
    static void mark(QEvent::Type type)
    {
        if (s_current)
            s_current->m_chains.append({ labelFor(type), { }, false, { }, nullptr, 0, nullptr });
    }

    /// @brief What the first recorded chain was: "press", "wheel event", "key" ("press" if none).
    QString firstChainEvent() const
    {
        for (const Chain &c : m_chains) {
            if (!c.label.isEmpty()) {
                return c.label == QLatin1StringView("wheel") ? QStringLiteral("wheel event")
                                                             : c.label;
            }
        }
        return QStringLiteral("press");
    }

    /// @brief Whether the first chain (the first press) reached the target or something inside it.
    bool firstChainReachedTarget() const
    {
        for (const Chain &c : m_chains) {
            if (!c.receivers.isEmpty() || c.label == QLatin1StringView("press"))
                return c.reachedTarget;
        }
        return true;
    }

    /// @brief The report: one line per run of identical chains, e.g.
    ///        "press, release: @0x1 QLabel#toast -> @0x2 QWidget#central".
    QString report() const
    {
        QStringList lines;
        QStringList labels;
        const QStringList *previous = nullptr;
        const auto flush = [&] {
            if (!previous)
                return;
            const QString who = previous->isEmpty() ? QStringLiteral("no object (only the window)")
                                                    : previous->join(QStringLiteral(" -> "));
            lines << QStringLiteral("  %1: %2").arg(compactLabels(labels), who);
            labels.clear();
        };
        for (const Chain &c : m_chains) {
            if (c.label.isEmpty())
                continue;
            if (previous && *previous != c.receivers)
                flush();
            previous = &c.receivers;
            labels << c.label;
        }
        flush();
        if (lines.isEmpty())
            return { };
        QString text =
                QStringLiteral(
                        "\nDelivered to (in order; each object before the last ignored it):\n")
                + lines.join(QLatin1Char('\n'));
        if (m_count >= kMaxDeliveries)
            text += QStringLiteral("\n  (later deliveries not recorded)");
        return text;
    }

    /// @brief Most sections of one header searched for the one a click hit.
    static constexpr int kMaxSectionsSearched = 1000;

    /// @brief The section of @p header at @p pos (window coordinates), as
    ///        `, section 2 "Qty"`, or empty if none is found.
    static QString headerSectionAt(QObject *header, const QPointF &pos)
    {
        QObject *view = header->parent();
        const QAbstractItemModel *model = view ? Gui::modelFor(view) : nullptr;
        if (!model)
            return { };
        for (const Qt::Orientation o : { Qt::Horizontal, Qt::Vertical }) {
            const int count = o == Qt::Horizontal ? model->columnCount() : model->rowCount();
            for (int s = 0; s < qMin(count, kMaxSectionsSearched); ++s) {
                const auto where = Gui::headerGeometry(view, o, s, ScrollToCell::No);
                if (where && where->rect.contains(pos)) {
                    return QStringLiteral(", section %1 \"%2\"")
                            .arg(s)
                            .arg(model->headerData(s, o).toString());
                }
            }
        }
        return { };
    }

    /// @brief Whether a key became a shortcut while recording.
    bool sawShortcut() const { return m_sawShortcut; }

    /// @brief The keys of the last shortcut that more than one object matched, so that nothing
    ///        was triggered (design 0154).
    std::optional<QKeySequence> ambiguousShortcut() const { return m_ambiguous; }

    /// @brief Names @p objects, which all match ambiguousShortcut(), beside the one of them that
    ///        got each event.
    void setClashing(const QObjectList &objects)
    {
        for (Chain &chain : m_chains) {
            if (!chain.ambiguous || !objects.contains(chain.ambiguous))
                continue;
            QStringList others;
            for (const QObject *o : objects) {
                if (o != chain.ambiguous)
                    others << ObjectTree::describeBrief(o);
            }
            if (!others.isEmpty()) {
                chain.receivers.last() +=
                        QStringLiteral("; also ") + others.join(QStringLiteral(", "));
            }
        }
    }

    /// @brief Records @p receiver if @p event is one of the recorded types.
    bool eventFilter(QObject *receiver, QEvent *event) override
    {
        if (event->type() == QEvent::Shortcut)
            m_sawShortcut = true;
        const QString label = labelFor(event->type());
        // A nested event loop's events (a dialog the click opened) aren't this delivery's.
        if (label.isEmpty() || m_chains.isEmpty() || m_count >= kMaxDeliveries
            || receiver->isWindowType() || loopLevel() != m_level)
            return false;
        Chain &chain = m_chains.last();
        if (chain.label.isEmpty())
            return false; // an event this recorder doesn't follow (a key release, say)
        QString who = ObjectTree::describeBrief(receiver);
        // Qt's own helper children (a scroll area's "qt_scrollarea_viewport", say) don't say
        // where they are: name the widget they belong to, such as a QHeaderView or a QTableView.
        const bool helper =
                receiver->objectName().startsWith(QLatin1StringView("qt_")) && receiver->parent();
        if (helper) {
            who += QStringLiteral(" of ") + ObjectTree::describeBrief(receiver->parent());
            // A click on a header names the section it hit (design 0037).
            if (const auto *mouse = asMouseEvent(event);
                mouse && receiver->parent()->inherits("QHeaderView"))
                who += headerSectionAt(receiver->parent(), mouse->scenePosition());
        }
        // The previous receiver's " in X" says nothing when X is this one, next in the chain.
        if (chain.namedAs == receiver && !chain.receivers.isEmpty())
            chain.receivers.last().chop(chain.suffixLength);
        chain.namedAs = nullptr;
        if (const QObject *named = helper ? nullptr : namedAncestorOfBare(receiver)) {
            // A bare QWidget or QQuickItem says nothing on its own (design 0099).
            const QString suffix = QStringLiteral(" in ") + ObjectTree::describeBrief(named);
            who += suffix;
            chain.namedAs = named;
            chain.suffixLength = suffix.size();
        }
        if (const auto *shortcut = event->type() == QEvent::Shortcut
                    ? static_cast<const QShortcutEvent *>(event)
                    : nullptr;
            shortcut && shortcut->isAmbiguous()) {
            who = QStringLiteral("(ambiguous shortcut, nothing triggered) ") + who;
            chain.ambiguous = receiver;
            m_ambiguous = shortcut->key();
        } else if (label != chain.label) {
            who = QStringLiteral("(%1) ").arg(label)
                    + who; // e.g. a key press that became a shortcut
        } else if (sentOn(chain.last, receiver)) {
            who = QStringLiteral("(sent on, not passed up) ") + who;
        }
        chain.receivers << who;
        chain.last = receiver;
        if (m_target && isWithin(receiver, m_target))
            chain.reachedTarget = true;
        ++m_count;
        return false;
    }

private:
    /// @brief One injected event and the objects it reached.
    struct Chain
    {
        QString label; ///< "press", "key", ...; empty for events that aren't recorded.
        QStringList receivers; ///< describeBrief() of each receiver, in order.
        bool reachedTarget = false; ///< Whether a receiver was the target or inside it.
        QPointer<QObject> last; ///< The latest receiver, while it exists.
        const QObject *namedAs =
                nullptr; ///< The ancestor the latest was named with; compared only.
        qsizetype suffixLength = 0; ///< The length of that " in ..." suffix.
        const QObject *ambiguous =
                nullptr; ///< The one that got an ambiguous shortcut; compared only.
    };

    /// @brief Whether a widget's event went from @p previous to @p receiver some other way
    ///        than Qt Widgets passing it to the parent: the application sent it on from a
    ///        handler (design 0099). Only between widgets: Qt Quick offers an event to items
    ///        that aren't each other's parents, and Graphics View hands it to the scene.
    ///        Qt itself also sends one on from a Graphics View to a widget in a proxy, and
    ///        from a popup to what is under it: neither is the application's doing.
    static bool sentOn(const QObject *previous, const QObject *receiver)
    {
        if (!previous || !previous->isWidgetType() || !receiver->isWidgetType())
            return false;
        for (const QObject *o = previous->parent(); o; o = o->parent()) {
            if (o == receiver)
                return false;
        }
        // From a view's viewport, the scene hands it to a widget in a QGraphicsProxyWidget;
        // from a popup, Qt passes a press outside it to what is under it.
        for (const QObject *o = previous; o; o = o->parent()) {
            if (o->inherits("QGraphicsView") || o->inherits("QMenu")
                || o->inherits("QComboBoxPrivateContainer"))
                return false;
        }
        return true;
    }

    /// @brief For a receiver that is a plain QWidget or QQuickItem with no name, the nearest
    ///        ancestor that has a name or a class of its own; nullptr otherwise.
    static const QObject *namedAncestorOfBare(const QObject *receiver)
    {
        const auto bare = [](const QObject *o) {
            const char *cls = o->metaObject()->className();
            return o->objectName().isEmpty()
                    && (qstrcmp(cls, "QWidget") == 0 || qstrcmp(cls, "QQuickItem") == 0);
        };
        if (!bare(receiver))
            return nullptr;
        for (const QObject *o = receiver->parent(); o; o = o->parent()) {
            if (!bare(o))
                return o;
        }
        return nullptr;
    }

    /// @brief The report label of a recorded event type, or an empty string.
    static QString labelFor(QEvent::Type type)
    {
        switch (type) {
        case QEvent::MouseButtonPress:
            return QStringLiteral("press");
        case QEvent::MouseButtonRelease:
            return QStringLiteral("release");
        case QEvent::MouseButtonDblClick:
            return QStringLiteral("double-click");
        case QEvent::Wheel:
            return QStringLiteral("wheel");
        case QEvent::KeyPress:
            return QStringLiteral("key");
        case QEvent::Shortcut:
            return QStringLiteral("shortcut");
        default:
            return { };
        }
    }

    /// @brief "press x2, double-click" from a list of labels.
    static QString compactLabels(const QStringList &labels)
    {
        QStringList out;
        qsizetype i = 0;
        while (i < labels.size()) {
            qsizetype n = 1;
            while (i + n < labels.size() && labels.at(i + n) == labels.at(i))
                ++n;
            out << (n > 1 ? QStringLiteral("%1 x%2").arg(labels.at(i)).arg(n) : labels.at(i));
            i += n;
        }
        return out.join(QStringLiteral(", "));
    }

    static inline DeliveryRecorder *s_current = nullptr; ///< The innermost live recorder.
    DeliveryRecorder *m_previous = nullptr; ///< The recorder this one hides, if nested.
    const QObject *m_target = nullptr; ///< Compared by address only, never dereferenced.
    int m_level = 0; ///< The event-loop level it records at.
    QList<Chain> m_chains; ///< One per injected event.
    qsizetype m_count = 0; ///< Deliveries recorded so far.
    bool m_sawShortcut = false; ///< Whether a QEvent::Shortcut was sent.
    std::optional<QKeySequence> m_ambiguous; ///< ambiguousShortcut().
};

/// @brief What an inactive window changed in one call: the note for the reply's text,
///        and the fields for its structured content (design 0078). Empty if the window
///        was active.
struct Inactive
{
    QString text; ///< The note, starting with a line break.
    QJsonObject structured; ///< `windowActive: false`, and anything more the note found.
    /// @brief Whether the window was active, so there is nothing to say.
    bool isEmpty() const { return text.isEmpty(); }
};

/// @brief The argument schema of a keyboard tool: @p main (required unless @p mainOptional),
///        window, object, settleMs, plus @p extra.
QJsonObject keyboardSchema(const QString &main, const QJsonObject &mainProperty,
                           const QJsonObject &extra = { }, bool mainOptional = false);

/// @brief What an input's window was before it, to say what the input changed
///        (design 0130).
struct ChangesBefore
{
    Detail::InputChanges state; ///< The window's objects and values.
    Detail::InputEvents events; ///< Where the event buffer was (design 0131).
    QList<std::pair<QPointer<QWindow>, QString>> windows; ///< Visible windows, described.
};

/// @brief Records @p w's objects, which windows are visible, and where @p call's server's
///        event buffer is, just before an input.
ChangesBefore changesBefore(const ToolCall &call, QWindow *w);

/// @brief describeWindow(), or "(window closed)" for a null window.
QString windowText(QWindow *w);

/// @brief `{"window": id, "title": ...}` for @p window: an input reply's `waiting` (design
///        0092), and app_info's `modalWindow` (design 0193).
QJsonObject waitingFor(QWindow *window);

/// @brief Finishes @p call after its settleMs and once scrolling views have stopped,
///        with the text @p summary returns at that point.
///
/// The summary is computed after the wait, so it reports the application's
/// state after it reacted (and must cope with windows that closed meanwhile).
/// With settleMs 0 the tool replies at once, and only reports views still scrolling.
/// @param call The call to finish.
/// @param summary The reply's text.
/// @param inactive inactiveNote() for the window the events went to, when they were sent:
///        if not empty, its text is added to the reply's, and its fields are the structured
///        content.
/// @param modalBefore QGuiApplication::modalWindow() when the tool started: a different one
///        at the end opened meanwhile, and the reply names it (design 0092).
/// @param changes changesBefore() when the tool started: the reply says what changed
///        (design 0130) and what was logged (design 0131).
/// @param fields Structured content worked out when the reply is (focusFields()), if any.
/// @param failed Asked last: whether the result is an error, as the input didn't do what was
///        asked. A drag was cancelled because a point never appeared (design 0144), or ended
///        because Windows waits for the real mouse (design 0146). Never one if empty.
void finishAfterSettle(const ToolCall &call, std::function<QString()> summary,
                       const Inactive &inactive, const QPointer<QWindow> &modalBefore,
                       const ChangesBefore &changes, std::function<QJsonObject()> fields = { },
                       std::function<bool()> failed = { });

/// @brief Answers an input tool's call if, while it delivers, a nested event loop runs for
///        the settle time (at least 100 ms): a modal dialog's exec(), a menu's, a drag's
///        (design 0092). Without it the call would wait until the loop ends, which may be
///        never for a dialog only the agent can answer.
///
/// Made before the tool delivers and destroyed after: only a nested event loop can run its
/// timer in between. The answer is @p soFar's text, a line naming what holds the loop, and
/// `waiting` in the structured content. The tool's own answer, later, is ignored
/// (finishAfterSettle() skips a finished call).
class NestedLoopAnswer
{
public:
    /// @brief Arms the timer for @p call; @p soFar says what was delivered until now.
    NestedLoopAnswer(const ToolCall &call, std::function<QString()> soFar);
    /// @brief Disarms it.
    ~NestedLoopAnswer();
    Q_DISABLE_COPY_MOVE(NestedLoopAnswer)

    /// @brief Disarms it while the tool itself lets the event loop run on purpose, as a drag
    ///        does while it holds still over a point (design 0134).
    void pause();
    /// @brief Arms it again, for the settle time: after pause(), and as a drag gets further.
    void resume();
    /// @brief Notes that the tool's last event is being delivered: an answer from a loop it
    ///        starts doesn't say the rest wait.
    void lastDelivered() { m_allDelivered = true; }

private:
    /// @brief The timer fired: answer, if the call isn't answered yet.
    void answer();

    ToolCall m_call; ///< The call.
    std::function<QString()> m_soFar; ///< What was delivered so far.
    QTimer m_timer; ///< The settle time.
    bool m_allDelivered = false; ///< Whether the last event is being delivered.
};

/// @brief What holds a nested event loop now: a line for a reply (starting with a line
///        break) and `{"window": id, "title": ...}`, or `{}` if Sonde can't tell.
/// @param allDelivered Whether the call's last event was delivered already, as a drag's
///        release that opens a menu is (design 0134): the line doesn't say the rest wait.
std::pair<QString, QJsonObject> nestedLoopHolder(bool allDelivered = false);

/// @brief Whether the application is in the background: no window of it is active. On
///        offscreen, Qt keeps the application state active with no focus window, so
///        both are checked (design 0078).
bool applicationInBackground();

/// @brief A note that @p w isn't active, and what that changes; empty if it is (designs
///        0047, 0078). The full note comes once in @p call's session, then a short line,
///        until the window is active again or @p specific says something changed.
/// @param call The tool call, for its session.
/// @param w The window the events went to.
/// @param specific What the inactive window changed in this call, as sentences; it brings
///        the full note back.
/// @param fields More structured fields for what @p specific says.
Inactive inactiveNote(const ToolCall &call, QWindow *w, const QString &specific = QString(),
                      const QJsonObject &fields = { });

/// @brief The error for a point outside @p window: its size, and where it is on the screen,
///        since a point from xdotool or a screenshot of the screen is in screen coordinates
///        (design 0099).
QString outsideWindow(QWindow *window, const QPointF &pos);

/// @brief For a pointer tool: `windowActive: false` in the structured content if @p w isn't
///        active, with no note, since pointer events are delivered as usual (design 0099).
///        It doesn't count as telling the session: the next keyboard tool gives the full note.
Inactive pointerInactive(const QWindow *w);

/// @brief Whether the keyboard tools may make a window active inside Qt only (design
///        0079): Qt's function for it was found, and `SONDE_ACTIVATE_INSIDE_QT` isn't 0.
/// @return "on", "off" (turned off) or "unavailable" (not found in this Qt).
QString activateInsideQtState();

/// @brief A window made active inside Qt only, for one call, while the application is in
///        the background (design 0079). The platform isn't told, so the keyboard stays
///        with the application the person is using.
///
/// Gives Qt's focus back when released or destroyed, unless something else has changed it
/// meanwhile.
class InsideQtActivation
{
public:
    /// @brief Makes @p window active inside Qt.
    explicit InsideQtActivation(QWindow *window);
    ~InsideQtActivation();
    InsideQtActivation(const InsideQtActivation &) = delete;
    InsideQtActivation &operator=(const InsideQtActivation &) = delete;
    InsideQtActivation(InsideQtActivation &&) = delete;
    InsideQtActivation &operator=(InsideQtActivation &&) = delete;

    /// @brief Gives Qt's focus back now, once the reply has said where it was; the
    ///        destructor does nothing after this.
    void release();

private:
    QPointer<QWindow> m_window; ///< The window made active.
};

/// @brief The note that @p w was made active inside Qt for @p call (design 0079): in full
///        once in the call's session, then a short line.
Inactive insideQtNote(const ToolCall &call, QWindow *w);

/// @brief A window made active inside Qt for one call, shared by the call's steps; null
///        when it wasn't (design 0079).
using Activation = std::shared_ptr<InsideQtActivation>;

/// @brief Runs @p action once @p window is active (or the activation timeout passed), for
///        the keyboard tools (design 0079) and input_drag (design 0141).
///
/// Asks the platform only between the application's own windows: from the background,
/// that would take the keyboard from whatever the person is typing in (on X11), or be
/// refused (on macOS). From the background the window is made active inside Qt only, for
/// the call; if that can't be done, @p action runs at once with a null Activation, and the
/// reply says what that changed (design 0078).
/// @param action Called with the activation inside Qt, if there was one, and a line for
///        the reply, if Sonde moved the focus out of a transient child of @p window
///        (design 0143); empty otherwise.
void whenActive(const ToolCall &call, const QPointer<QWindow> &window,
                const std::function<void(const Activation &, const QString &)> &action);

/// @brief "Focus: <object>" for the current focus object. With no focus object and an
///        inactive @p window, names the object its keys go to (design 0078).
QString focusSummary(const QWindow *window = nullptr);

/// @brief Where keys go now: the deepest object of Gui::focusChain(), or, with
///        @p window inactive, the object its keys would go to; nullptr if none.
QObject *focusNow(const QWindow *window);

/// @brief Where focus was before a keyboard tool's first key (design 0099).
struct FocusBefore
{
    QPointer<QObject> object; ///< The object, if it still exists.
    bool had = false; ///< Whether there was one.
    QString brief; ///< How it was described then, for one the keys deleted.
    QString id; ///< Its object id then.
};

/// @brief Records where focus is in @p window, before a keyboard tool sends its keys.
FocusBefore focusBefore(const QWindow *window);

/// @brief focusSummary(), saying whether focus moved since @p before: "Focus: unchanged,
///        ..." or "Focus: <before> -> ..." (design 0099).
QString focusChange(const QWindow *window, const FocusBefore &before);

/// @brief `focusBefore` and `focusAfter`, the object ids (null for none), for a reply's
///        structured content.
QJsonObject focusFields(const QWindow *window, const FocusBefore &before);

/// @brief The enabled action whose shortcut is @p combination: one shown in @p window
///        first, then any other (actiontools.cpp); nullptr if none.
QObject *actionWithShortcut(QKeyCombination combination, const QWindow *window);

/// @brief Every action and shortcut with the keys @p keys, disabled ones too, that is in the
///        object tree or shown in its menus and tool bars (actiontools.cpp).
QObjectList objectsWithShortcut(const QKeySequence &keys);

/// @brief The text a key press produces (empty with Ctrl/Alt/Meta or for non-printing keys).
QString textForKey(int key, Qt::KeyboardModifiers mods);

/// @brief A key input_keys holds down in a window (design 0163).
struct HeldKey
{
    int key = 0; ///< Its Qt::Key.
    QString name; ///< As QKeySequence writes it: "W", "Shift".
};

/// @brief The keys held down in @p window, in the order they went down.
QList<HeldKey> heldKeys(const QWindow *window);

/// @brief Sets the keys held down in @p window.
void setHeldKeys(QWindow *window, const QList<HeldKey> &keys);

/// @brief The windows with keys held down, guarded: sending one of them a key may close
///        another.
QList<QPointer<QWindow>> windowsWithHeldKeys();

/// @brief The modifiers of the keys held down in @p window, which every key, mouse and wheel
///        event to it has too.
Qt::KeyboardModifiers heldModifiers(const QWindow *window);

/// @brief The mouse buttons input_click holds down (design 0185), and in @p window, the window
///        they were pressed in.
Qt::MouseButtons heldButtons(QPointer<QWindow> *window = nullptr);

/// @brief The names of @p buttons, as the tools take them: "left, right".
QString buttonWords(Qt::MouseButtons buttons);

/// @brief The line a reply ends with while keys or mouse buttons are held, naming each
///        window's keys; empty if none are.
QString heldLine();

/// @brief What Qt's shortcut matching would make of some keys (design 0154).
struct ShortcutMatch
{
    /// @brief What the last key would do.
    enum class Result {
        None, ///< No shortcut matches: the key goes to the focused object.
        Triggers, ///< One object is triggered.
        Ambiguous, ///< Several match, so that none is triggered.
        Kept, ///< The focused object takes the key before shortcuts are matched.
        Begins, ///< It is the start of a longer shortcut.
        Ends, ///< It isn't the next key of the longer shortcut begun, and is lost.
    };
    Result result = Result::None; ///< What the last key would do.
    QKeySequence keys; ///< The keys tried: fewer than asked for, if the first ones do something.
    QObjectList objects; ///< The objects that match: one, or several that clash.
};

/// @brief Has Qt match @p keys in @p window, which should be active, without triggering anything
///        or pressing a key (shortcutmatch.cpp).
///
/// The focused object is offered the keys as a ShortcutOverride event, as a real key's would
/// be. Runs no event loop.
ShortcutMatch matchShortcut(QWindow *window, const QKeySequence &keys);

/// @brief input_keys' result for a dry run: what @p keys would do in @p window, and the facts
///        about the other objects with the same shortcut. @p note ends its text.
ToolResult dryRunResult(QWindow *window, const QKeySequence &keys, const QString &note);

/// @brief If @p recorder saw an ambiguous shortcut in @p window, has it name all that clash.
/// @return `ambiguousShortcut` for the structured content, or empty if there was none.
QJsonObject nameClashes(DeliveryRecorder &recorder, QWindow *window);

/// @brief Registers an asynchronous tool from its parts.
void addTool(Server &server, const char *name, const char *title, const QString &description,
             const QJsonObject &schema, AsyncToolHandler handler);

/// @brief Registers input_keys and input_text (keyboardtools.cpp).
void installKeyboardTools(Server &server);

/// @brief state_wait's "still" with a GUI (design 0179): finishes @p call once no input event
///        has reached a window for @p settleMs and no view scrolls, or at @p timeoutMs, saying
///        what arrived and where it went. On the GUI thread.
void waitUntilStill(const ToolCall &call, int settleMs, int timeoutMs);

} // namespace Sonde::Input
