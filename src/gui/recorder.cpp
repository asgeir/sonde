/// @file recorder.cpp
/// @brief Recording a person's input as the steps of a repro script (design 0035, phase 2):
///        the `sonde/recordStart` and `sonde/recordStop` methods.
///
/// An application event filter sees each spontaneous input event as its window receives it,
/// in window coordinates, which is how the input tools address things too. Events the input
/// tools inject (Input::Injecting) and events in windows Sonde opened are left out. Each
/// event becomes a step: the call that does the same, with its arguments, plus what a script
/// needs around it (a pause, an object to wait for, a note). `sonde record` writes the steps
/// as JavaScript; the library only describes them.

#include "handover_p.h"
#include "eventfilters_p.h"
#include "inputtools_p.h"
#include "objectspec_p.h"
#include "server_p.h"

#include <sonde/guiintegration.h>
#include <sonde/guitools.h>
#include <sonde/objecttree.h>

#include <QtCore/QAbstractItemModel>
#include <QtCore/QElapsedTimer>
#include <QtCore/QJsonArray>
#include <QtCore/QPointer>
#include <QtCore/QSet>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtGui/QAction>
#include <QtGui/QActionEvent>
#include <QtGui/QGuiApplication>
#include <QtGui/QKeyEvent>
#include <QtGui/QKeySequence>
#include <QtGui/QMouseEvent>
#include <QtGui/QStyleHints>
#include <QtGui/QWheelEvent>
#include <QtGui/QWindow>

#include <algorithm>
#include <initializer_list>
#include <optional>

namespace Sonde {

namespace {

/// @brief A pause before a step this long or longer is written down (as a commented-out wait).
constexpr qint64 kNotedPauseMs = 1000;
/// @brief Most cells looked at to find the one under a click in a view.
constexpr int kMostCells = 5000;
/// @brief The "echoMode" values of a password field (QLineEdit and Qt Quick's TextInput agree).
constexpr int kPassword = 2;
constexpr int kPasswordEchoOnEdit = 3; ///< See kPassword.

/// @brief Whether @p o is a menu or a menu bar, whose clicks become their action's trigger.
bool isMenu(const QObject *o)
{
    for (; o; o = ObjectTree::treeParent(o)) {
        if (ObjectTree::isOfClass(o, u"QMenu") || ObjectTree::isOfClass(o, u"QMenuBar"))
            return true;
    }
    return false;
}

/// @brief Whether @p o is a password field.
bool isPassword(const QObject *o)
{
    const QVariant mode = o ? o->property("echoMode") : QVariant();
    return mode.isValid() && (mode.toInt() == kPassword || mode.toInt() == kPasswordEchoOnEdit);
}

/// @brief The input tools' name for @p button.
QString buttonName(Qt::MouseButton button)
{
    switch (button) {
    case Qt::RightButton:
        return QStringLiteral("right");
    case Qt::MiddleButton:
        return QStringLiteral("middle");
    case Qt::BackButton:
        return QStringLiteral("back");
    case Qt::ForwardButton:
        return QStringLiteral("forward");
    default:
        return QStringLiteral("left");
    }
}

/// @brief The input tools' names for @p mods.
QJsonArray modifierNames(Qt::KeyboardModifiers mods)
{
    QJsonArray out;
    if (mods & Qt::ShiftModifier)
        out.append(QStringLiteral("shift"));
    if (mods & Qt::ControlModifier)
        out.append(QStringLiteral("ctrl"));
    if (mods & Qt::AltModifier)
        out.append(QStringLiteral("alt"));
    if (mods & Qt::MetaModifier)
        out.append(QStringLiteral("meta"));
    return out;
}

/// @brief The window argument for @p window: its title, else its objectName.
QString windowArgument(const QWindow *window)
{
    if (!window)
        return { };
    if (!window->title().isEmpty())
        return window->title();
    return window->objectName();
}

/// @brief Records while it is on; one per server.
class Recorder : public QObject
{
    Q_OBJECT

public:
    /// @brief A recorder for @p server, not recording yet.
    explicit Recorder(Server &server) : QObject(&server), m_server(&server)
    {
        setObjectName(QStringLiteral("sondeRecorder"));
    }

    /// @brief Whether it records.
    bool on() const { return m_on; }
    /// @brief Whether it records the user's turn for the hand-over panel (design 0049).
    bool forHandover() const { return m_on && m_owner == Recording::Owner::Handover; }
    /// @brief Who started the recording.
    Recording::Owner owner() const { return m_owner; }

    /// @brief Starts recording for @p owner: `sonde/recordStart`, the user's turn of the
    ///        hand-over panel, or a bug recorder.
    Expected<QJsonObject> start(Recording::Owner owner = Recording::Owner::Command)
    {
        if (m_on)
            return failure(Recording::busyBecause(m_owner));
        reset();
        m_on = true;
        m_owner = owner;
        m_clock.start();
        m_lastStepAt = 0;
        snapshot();
        connectActions();
        Detail::installSondesEventFilter(QCoreApplication::instance(), this);
        return QJsonObject{ { QStringLiteral("recording"), true } };
    }

    /// @brief `sonde/recordStop`: the steps, and the application's own log lines after the last.
    Expected<QJsonObject> stop()
    {
        if (!m_on)
            return failure(QStringLiteral("Not recording: send sonde/recordStart first"));
        flushPending();
        QCoreApplication::instance()->removeEventFilter(this);
        for (const auto &c : std::as_const(m_actionConnections))
            disconnect(c);
        m_actionConnections.clear();
        m_on = false;
        m_owner = Recording::Owner::Command;
        deliverQueuedLogEvents();
        return recording();
    }

    /// @brief `sonde/recordSteps`: the recording so far, still recording. `sonde record` asks
    ///        every second, so the steps outlive an application that is closed or crashes.
    Expected<QJsonObject> steps() const
    {
        if (!m_on)
            return failure(QStringLiteral("Not recording: send sonde/recordStart first"));
        return recording();
    }

    /// @brief Delivers what the log source has queued on this thread, so the last step's log
    ///        lines are in the buffer: it queues them rather than record inside Qt's message
    ///        handler, and a stop that follows the step directly, before the event loop has
    ///        run, would miss them. Only that source's own queued calls, which just record.
    void deliverQueuedLogEvents() const
    {
        for (EventSource *source : m_server->eventSources()) {
            if (source->name() == QLatin1StringView("log") && source->thread() == thread())
                QCoreApplication::sendPostedEvents(source, QEvent::MetaCall);
        }
    }

    /// @brief The steps, the password fields, and the application's own log lines after the
    ///        last step.
    QJsonObject recording() const
    {
        QJsonArray logged;
        EventFilter filter;
        filter.sources = { QStringLiteral("log") };
        filter.since = m_sequenceAtLastStep;
        for (const Event &e : ServerPrivate::get(m_server)->queryEvents(filter, 20, false)) {
            if (!e.category.startsWith(QLatin1StringView("qt.")))
                logged.append(e.message);
        }
        return QJsonObject{ { QStringLiteral("steps"), m_steps },
                            { QStringLiteral("loggedAfterLastStep"), logged },
                            { QStringLiteral("secrets"), m_secrets } };
    }

    /// @brief Takes the person's input as each window receives it.
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        // An action added to a widget after recording started, as in a menu built when it
        // opens (aboutToShow): listen to it too.
        if (m_on && event->type() == QEvent::ActionAdded) {
            listenTo(static_cast<QActionEvent *>(event)->action());
            return false;
        }
        auto *window = qobject_cast<QWindow *>(watched);
        if (!m_on || !window || !event->spontaneous() || Input::Injecting::active()
            || window->property("sondeCreatedWindow").toBool() || onHandoverPanel(window, event)) {
            return false;
        }
        switch (event->type()) {
        case QEvent::MouseButtonPress:
            pressed(window, static_cast<QMouseEvent *>(event));
            break;
        case QEvent::MouseMove:
            moved(static_cast<QMouseEvent *>(event));
            break;
        case QEvent::MouseButtonRelease:
            released(window, static_cast<QMouseEvent *>(event));
            break;
        case QEvent::MouseButtonDblClick:
            m_doubleClick = true;
            break;
        case QEvent::Wheel:
            wheel(window, static_cast<QWheelEvent *>(event));
            break;
        case QEvent::KeyPress:
            keyPressed(window, static_cast<QKeyEvent *>(event));
            break;
        case QEvent::Resize:
            // A person resizes windows; Qt sizes popups (menus, combo box lists) and tooltips.
            if (window->isTopLevel() && window->type() != Qt::Popup
                && window->type() != Qt::ToolTip) {
                m_pendingResize = { window, window->width(), window->height() };
            }
            break;
        default:
            break;
        }
        return false;
    }

private:
    /// @brief Forgets the last recording.
    void reset()
    {
        m_steps = { };
        m_secrets = { };
        m_known.clear();
        m_press.reset();
        m_text.reset();
        m_wheel.reset();
        m_pendingResize.reset();
        m_menuUntil = 0;
        m_doubleClick = false;
    }

    /// @brief A press not yet released.
    struct Press
    {
        QPointer<QWindow> window; ///< Its window.
        QPointF pos; ///< Where, in window coordinates.
        Qt::MouseButton button = Qt::LeftButton; ///< Which button.
        Qt::KeyboardModifiers mods; ///< Modifiers held.
        QPointer<QObject> target; ///< The object under it.
        qreal travel = 0; ///< Farthest it moved from pos.
        QJsonObject args; ///< What was pressed and where: by the release, a drag has moved it.
    };
    /// @brief Text typed into one object, not yet a step.
    struct Typing
    {
        QPointer<QObject> object; ///< Where it went.
        QString text; ///< What was typed.
        bool secret = false; ///< A password field.
    };
    /// @brief Wheel notches over one object, not yet a step.
    struct Wheel
    {
        QPointer<QObject> object; ///< Under the pointer.
        QPointer<QWindow> window; ///< Its window.
        QPointF pos; ///< Where.
        qreal notchesX = 0; ///< Horizontal notches.
        qreal notchesY = 0; ///< Vertical notches.
    };
    /// @brief A window's new size, not yet a step.
    struct Resize
    {
        QPointer<QWindow> window; ///< The window.
        int width = 0; ///< Its width.
        int height = 0; ///< Its height.
    };

    // --- events ----------------------------------------------------------------------

    /// @brief Whether @p event is the user using Sonde's hand-over panel, which isn't part
    ///        of the application (design 0048): a pointer event over it, or a key while it
    ///        has focus.
    static bool onHandoverPanel(QWindow *window, QEvent *event)
    {
        if (event->isSinglePointEvent()) {
            const auto *pointer = static_cast<const QSinglePointEvent *>(event);
            return HandoverState::covers(window, pointer->position());
        }
        if (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease)
            return Gui::isHandoverPanel(QGuiApplication::focusObject());
        return false;
    }

    /// @brief A press: remembered until its release (a menu's is left to its action).
    void pressed(QWindow *window, QMouseEvent *e)
    {
        QObject *target = Gui::objectAt(window, e->position());
        if (isMenu(target)) {
            m_menuUntil = m_clock.elapsed() + 5000; // the action's trigger is the step
            return;
        }
        flushPending();
        m_doubleClick = false;
        m_press = Press{ window, e->position(), e->button(), e->modifiers(), target, 0, { } };
        addTarget(m_press->args, buttonOf(target), window, e->position());
    }

    /// @brief A move: how far a press has travelled, to tell a drag from a click.
    void moved(QMouseEvent *e)
    {
        if (m_press) {
            m_press->travel =
                    std::max(m_press->travel, QLineF(m_press->pos, e->position()).length());
        }
    }

    /// @brief A release: a click or a drag.
    void released(QWindow *window, QMouseEvent *e)
    {
        if (!m_press || m_press->window != window)
            return;
        const Press press = *m_press;
        m_press.reset();
        if (press.travel < QGuiApplication::styleHints()->startDragDistance()) {
            click(press);
        } else {
            drag(press, window, e->position());
        }
    }

    /// @brief A wheel turn: notches added up per object.
    void wheel(QWindow *window, QWheelEvent *e)
    {
        QObject *target = Gui::objectAt(window, e->position());
        if (!m_wheel || m_wheel->object != target) {
            flushPending();
            m_wheel = Wheel{ target, window, e->position(), 0, 0 };
        }
        // A notch is 120; a wheel turned down scrolls down, which the tool calls positive.
        m_wheel->notchesX -= e->angleDelta().x() / 120.0;
        m_wheel->notchesY -= e->angleDelta().y() / 120.0;
    }

    /// @brief A key: text merged per field, anything else as input_keys.
    void keyPressed(QWindow *window, QKeyEvent *e)
    {
        const int key = e->key();
        if (key == Qt::Key_Shift || key == Qt::Key_Control || key == Qt::Key_Alt
            || key == Qt::Key_Meta || key == Qt::Key_unknown) {
            return;
        }
        QObject *focus = QGuiApplication::focusObject();
        if (isMenu(focus)) {
            m_menuUntil = m_clock.elapsed() + 5000;
            return;
        }
        const Qt::KeyboardModifiers mods =
                e->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
        const QString text = e->text();
        // AltGr (Ctrl+Alt on Windows) and Option (Alt on macOS) type characters too. In a
        // password field every character typed is part of the secret, never a step's keys;
        // Ctrl or Meta alone (Command, on macOS) is a shortcut, as Command+V is.
        const bool printable = !text.isEmpty() && text.at(0).isPrint();
        const bool types =
                !mods || mods == Qt::AltModifier || mods == (Qt::ControlModifier | Qt::AltModifier);
        if (printable && (!mods || (types && isPassword(focus)))) {
            if (!m_text || m_text->object != focus) {
                flushPending();
                m_text = Typing{ focus, { }, isPassword(focus) };
            }
            m_text->text += text;
            return;
        }
        flushPending();
        const QString keys = QKeySequence(e->keyCombination()).toString(QKeySequence::PortableText);
        QJsonObject args{ { QStringLiteral("keys"), keys } };
        addTarget(args, focus, window, { });
        if (appendKeys(args, keys))
            return;
        addStep(QStringLiteral("input_keys"), args, focus);
    }

    // --- steps -----------------------------------------------------------------------

    /// @brief Adds @p keys to the last step if it pressed the same key on the same object,
    ///        without a pause, and has room: "Backspace, Backspace" (a key sequence holds
    ///        four). Different keys stay separate steps, so each reads as what it did.
    bool appendKeys(const QJsonObject &args, const QString &keys)
    {
        if (m_steps.isEmpty() || m_clock.elapsed() - m_lastStepAt >= kNotedPauseMs)
            return false;
        QJsonObject last = m_steps.last().toObject();
        QJsonObject lastArgs = last.value(QStringLiteral("args")).toObject();
        const QString before = lastArgs.value(QStringLiteral("keys")).toString();
        if (last.value(QStringLiteral("call")) != QLatin1StringView("input_keys")
            || lastArgs.value(QStringLiteral("object")) != args.value(QStringLiteral("object"))
            || before.count(QStringLiteral(", ")) >= 3 || keys.contains(u',')
            || before.split(QStringLiteral(", ")).constLast() != keys) {
            return false;
        }
        lastArgs.insert(QStringLiteral("keys"), before + QStringLiteral(", ") + keys);
        last.insert(QStringLiteral("args"), lastArgs);
        m_steps.replace(m_steps.size() - 1, last);
        m_lastStepAt = m_clock.elapsed();
        return true;
    }

    /// @brief A click, a double-click's second press made its count.
    void click(const Press &press)
    {
        if (cellClick(press))
            return;
        QJsonObject args = press.args;
        if (press.button != Qt::LeftButton)
            args.insert(QStringLiteral("button"), buttonName(press.button));
        if (m_doubleClick)
            args.insert(QStringLiteral("count"), 2);
        if (press.mods)
            args.insert(QStringLiteral("modifiers"), modifierNames(press.mods));
        // A double-click is a second press on the same object: make it the first click's count.
        // Only a click at the same place: two quick clicks on a spin box's two arrows are two.
        if (m_doubleClick && !m_steps.isEmpty()) {
            const QJsonObject last = m_steps.last().toObject();
            QJsonObject single = args;
            single.remove(QStringLiteral("count"));
            if (last.value(QStringLiteral("call")) == QLatin1StringView("input_click")
                && last.value(QStringLiteral("args")).toObject() == single) {
                m_steps.removeLast();
            }
        }
        m_doubleClick = false;
        addStep(QStringLiteral("input_click"), args, press.target);
    }

    /// @brief A drag from @p press to @p to in @p window.
    void drag(const Press &press, QWindow *window, const QPointF &to)
    {
        QJsonObject args = press.args;
        QObject *dropped = Gui::objectAt(window, to);
        const QString dropSpec =
                dropped && dropped != press.target ? ObjectTree::uniqueSpecFor(dropped) : QString();
        if (!dropSpec.isEmpty()) {
            args.insert(QStringLiteral("toObject"), dropSpec);
        } else {
            args.insert(QStringLiteral("toX"), qRound(to.x()));
            args.insert(QStringLiteral("toY"), qRound(to.y()));
            if (!args.contains(QStringLiteral("window")))
                args.insert(QStringLiteral("window"), windowArgument(window));
        }
        if (press.button != Qt::LeftButton)
            args.insert(QStringLiteral("button"), buttonName(press.button));
        if (press.mods)
            args.insert(QStringLiteral("modifiers"), modifierNames(press.mods));
        addStep(QStringLiteral("input_drag"), args, press.target);
    }

    /// @brief A click on a cell of a view: the view and the cell, for model_locate.
    bool cellClick(const Press &press)
    {
        QObject *view = press.target;
        const QAbstractItemModel *model = nullptr;
        for (int up = 0; view && up < 3 && !model; ++up) {
            model = Gui::modelFor(view);
            if (!model)
                view = ObjectTree::treeParent(view);
        }
        if (!model || !press.window)
            return false;
        const QString viewSpec = ObjectTree::uniqueSpecFor(view);
        if (viewSpec.isEmpty())
            return false;
        int looked = 0;
        for (int row = 0; row < model->rowCount() && looked < kMostCells; ++row) {
            for (int column = 0; column < model->columnCount() && looked < kMostCells; ++column) {
                ++looked;
                const auto rect =
                        Gui::cellGeometry(view, model->index(row, column), ScrollToCell::No);
                if (!rect || rect->window != press.window
                    || !rect->rect.contains(press.pos.toPoint())) {
                    continue;
                }
                QJsonObject args{ { QStringLiteral("object"), viewSpec },
                                  { QStringLiteral("row"), row } };
                if (column)
                    args.insert(QStringLiteral("column"), column);
                if (m_doubleClick)
                    args.insert(QStringLiteral("count"), 2);
                m_doubleClick = false;
                addStep(QStringLiteral("cell_click"), args, view);
                return true;
            }
        }
        return false;
    }

    /// @brief Whether the Qt Quick item @p item takes the mouse or the keyboard itself, as a
    ///        text field in a delegate does.
    static bool takesInput(const QObject *item)
    {
        const auto is = [](const QObject *object, std::initializer_list<const char *> classes) {
            return std::any_of(classes.begin(), classes.end(),
                               [object](const char *name) { return object->inherits(name); });
        };
        const QObjectList &children = item->children();
        return is(item, { "QQuickControl", "QQuickTextInput", "QQuickTextEdit", "QQuickMouseArea" })
                || std::any_of(children.cbegin(), children.cend(), [&is](const QObject *child) {
                       return is(child, { "QQuickPointerHandler" });
                   });
    }

    /// @brief The Qt Quick button that a press on @p object presses, if that is only a part of
    ///        one, or @p object: Qt calls every button's text "label", which names none of them.
    static QObject *buttonOf(QObject *object)
    {
        constexpr int kMostParts = 4; // text, its row, the content
        QObject *part = object;
        for (int up = 0; part && up < kMostParts; ++up) {
            if (part->inherits("QQuickAbstractButton"))
                return part;
            // A delegate is a button too, and may have controls in it.
            if (takesInput(part))
                break;
            part = ObjectTree::treeParent(part);
        }
        return object;
    }

    /// @brief Adds the object (or, without a spec, the coordinates in the nearest ancestor that
    ///        has one, or in the window) to @p args. @p pos, if given, is where in the window
    ///        it was pressed: a press near the object's middle is recorded at the object.
    void addTarget(QJsonObject &args, QObject *target, QWindow *window, std::optional<QPointF> pos)
    {
        QObject *anchor = target;
        QString spec;
        for (; anchor; anchor = ObjectTree::treeParent(anchor)) {
            spec = ObjectTree::uniqueSpecFor(anchor);
            if (!spec.isEmpty())
                break;
        }
        if (spec.isEmpty() || !pos) {
            if (!spec.isEmpty()) {
                args.insert(QStringLiteral("object"), spec);
            } else if (pos) {
                args.insert(QStringLiteral("window"), windowArgument(window));
                args.insert(QStringLiteral("x"), qRound(pos->x()));
                args.insert(QStringLiteral("y"), qRound(pos->y()));
            }
            return;
        }
        args.insert(QStringLiteral("object"), spec);
        const auto geometry = Gui::objectGeometry(anchor);
        if (!geometry)
            return;
        const QRectF r = geometry->rect;
        const QPointF in = *pos - r.topLeft();
        const bool middle = std::abs(in.x() - r.width() / 2) <= r.width() / 4
                && std::abs(in.y() - r.height() / 2) <= r.height() / 4;
        if (anchor != target || !middle) {
            args.insert(QStringLiteral("x"), qRound(in.x()));
            args.insert(QStringLiteral("y"), qRound(in.y()));
        }
        if (anchor != target) {
            args.insert(QStringLiteral("_note"),
                        QStringLiteral("No unique spec for this %1; an objectName "
                                       "(setObjectName(\"...\")) would make this line robust.")
                                .arg(QString::fromLatin1(target->metaObject()->className())));
        }
    }

    /// @brief Adds a step, with the pause before it and the object to wait for.
    void addStep(const QString &call, QJsonObject args, const QObject *object,
                 std::optional<int> secret = std::nullopt)
    {
        QJsonObject step{ { QStringLiteral("call"), call } };
        if (const QJsonValue note = args.take(QStringLiteral("_note")); note.isString())
            step.insert(QStringLiteral("note"), note);
        step.insert(QStringLiteral("args"), args);
        const qint64 now = m_clock.elapsed();
        if (!m_steps.isEmpty() && now - m_lastStepAt >= kNotedPauseMs)
            step.insert(QStringLiteral("pauseMs"), now - m_lastStepAt);
        const QString spec = args.value(QStringLiteral("object")).toString();
        if (object && !spec.isEmpty() && !m_steps.isEmpty() && !m_known.contains(object))
            step.insert(QStringLiteral("waitFor"), spec);
        if (secret)
            step.insert(QStringLiteral("secret"), *secret);
        m_steps.append(step);
        m_lastStepAt = now;
        m_sequenceAtLastStep = ServerPrivate::get(m_server)->lastSequence();
        // What exists once this step has been handled: a later step on anything else waits for it.
        QTimer::singleShot(0, this, [this] { snapshot(); });
    }

    /// @brief Turns what is pending (typing, the wheel, a resize) into steps.
    void flushPending()
    {
        if (m_pendingResize && m_pendingResize->window) {
            const Resize r = *m_pendingResize;
            m_pendingResize.reset();
            addStep(QStringLiteral("window_resize"),
                    { { QStringLiteral("window"), windowArgument(r.window) },
                      { QStringLiteral("width"), r.width },
                      { QStringLiteral("height"), r.height } },
                    nullptr);
        }
        if (m_text && m_text->object) {
            const Typing t = *m_text;
            m_text.reset();
            QJsonObject args;
            addTarget(args, t.object, nullptr, std::nullopt);
            if (t.secret) {
                // Never written: the script reads it from its arguments.
                const int index = static_cast<int>(m_secrets.size());
                m_secrets.append(args.value(QStringLiteral("object")).toString());
                args.insert(QStringLiteral("text"), QString());
                addStep(QStringLiteral("input_text"), args, t.object, index);
            } else {
                args.insert(QStringLiteral("text"), t.text);
                addStep(QStringLiteral("input_text"), args, t.object);
            }
        }
        if (m_wheel) {
            const Wheel w = *m_wheel;
            m_wheel.reset();
            QJsonObject args;
            addTarget(args, w.object, w.window, w.pos);
            if (qRound(w.notchesX))
                args.insert(QStringLiteral("deltaX"), qRound(w.notchesX));
            if (qRound(w.notchesY))
                args.insert(QStringLiteral("deltaY"), qRound(w.notchesY));
            addStep(QStringLiteral("input_scroll"), args, w.object);
        }
    }

    /// @brief Remembers which objects exist and are visible now.
    void snapshot()
    {
        m_known.clear();
        QObjectList queue = ObjectTree::roots();
        for (qsizetype i = 0; i < queue.size() && i < 20000; ++i) {
            QObject *o = queue.at(i);
            if (o->thread() != QThread::currentThread())
                continue; // its thread's to read (design 0059); never clicked through Sonde
            const QVariant visible = o->property("visible");
            if (visible.isValid() && !visible.toBool())
                continue;
            m_known.insert(o);
            queue.append(ObjectTree::children(o));
        }
    }

    /// @brief Listens to every action's triggered(): a menu item chosen is recorded as that.
    void connectActions()
    {
        QObjectList queue = ObjectTree::roots();
        QSet<QObject *> seen;
        for (qsizetype i = 0; i < queue.size() && i < 20000; ++i) {
            QObject *o = queue.at(i);
            if (seen.contains(o))
                continue;
            seen.insert(o);
            if (auto *action = qobject_cast<QAction *>(o))
                listenTo(action);
            queue.append(ObjectTree::children(o));
            if (o->thread() == QThread::currentThread()) // else its thread's (design 0059)
                queue.append(o->children()); // actions are plain children, not in the tree
        }
    }

    /// @brief Listens to @p action's triggered(), once however often it is found.
    void listenTo(QAction *action)
    {
        // UniqueConnection needs a member function, not a lambda; it returns an invalid
        // connection when the action is heard already.
        if (const auto c = connect(action, &QAction::triggered, this, &Recorder::actionTriggered,
                                   Qt::UniqueConnection))
            m_actionConnections.append(c);
    }

    /// @brief The slot every action's triggered() is connected to.
    void actionTriggered()
    {
        if (auto *action = qobject_cast<QAction *>(sender()))
            triggered(action);
    }

    /// @brief An action triggered: a step if the person chose it in a menu.
    void triggered(QAction *action)
    {
        // Only while the person was using a menu: a shortcut or a toolbar click is a step already.
        if (!m_on || m_clock.elapsed() > m_menuUntil || Input::Injecting::active())
            return;
        m_menuUntil = 0;
        const QString spec = ObjectTree::uniqueSpecFor(action);
        if (spec.isEmpty())
            return;
        flushPending();
        addStep(QStringLiteral("object_invoke"),
                { { QStringLiteral("object"), spec },
                  { QStringLiteral("method"), QStringLiteral("trigger") } },
                nullptr);
    }

    Server *m_server; ///< Its server.
    bool m_on = false; ///< Recording.
    QElapsedTimer m_clock; ///< Since recordStart.
    qint64 m_lastStepAt = 0; ///< When the last step was taken, on m_clock.
    quint64 m_sequenceAtLastStep = 0; ///< The events' sequence then.
    QJsonArray m_steps; ///< The steps so far.
    QJsonArray m_secrets; ///< Each password field typed into, by spec, in order.
    QSet<const QObject *> m_known; ///< What existed after the last step.
    std::optional<Press> m_press; ///< A press not yet released.
    std::optional<Typing> m_text; ///< Typing not yet a step.
    std::optional<Wheel> m_wheel; ///< Wheel turns not yet a step.
    std::optional<Resize> m_pendingResize; ///< A resize not yet a step.
    qint64 m_menuUntil = 0; ///< Until then, an action triggered was chosen in a menu.
    bool m_doubleClick = false; ///< The press being released was a double-click's second.
    Recording::Owner m_owner = Recording::Owner::Command; ///< Who started it.
    QList<QMetaObject::Connection> m_actionConnections; ///< To every action's triggered().
};

} // namespace

namespace {

/// @brief @p server's recorder, or nullptr if recording isn't installed.
Recorder *recorderOf(const Server &server)
{
    return qobject_cast<Recorder *>(server.findChild<QObject *>(QStringLiteral("sondeRecorder"),
                                                                Qt::FindDirectChildrenOnly));
}

} // namespace

QString Recording::busyBecause(Owner owner)
{
    switch (owner) {
    case Owner::Handover:
        return QStringLiteral("The user's turn is being recorded for the agent "
                              "(app_handover \"show\"); try again when it ends");
    case Owner::Bug:
        return QStringLiteral("A bug is being recorded (\"Record a bug\"); try again when it "
                              "is saved or discarded");
    case Owner::Command:
        break;
    }
    return QStringLiteral("sonde record is recording; try again when it has finished");
}

QString Recording::start(const Server &server, Owner owner)
{
    Recorder *recorder = recorderOf(server);
    if (!recorder)
        return QStringLiteral("Recording isn't installed in this application");
    if (recorder->on())
        return recorder->owner() == owner ? QString() : busyBecause(recorder->owner());
    const auto started = recorder->start(owner);
    return started ? QString() : started.error().message;
}

QJsonObject Recording::stop(const Server &server, Owner owner)
{
    Recorder *recorder = recorderOf(server);
    if (!recorder || !recorder->on() || recorder->owner() != owner)
        return { };
    const auto stopped = recorder->stop();
    return stopped ? *stopped : QJsonObject();
}

QString Recording::startForHandover(const Server &server)
{
    return start(server, Owner::Handover);
}

QJsonObject Recording::stopForHandover(const Server &server)
{
    return stop(server, Owner::Handover);
}

void Recording::ensureInstalled(Server &server)
{
    if (!recorderOf(server))
        installRecording(server);
}

void installRecording(Server &server)
{
    auto *recorder = new Recorder(server);
    ServerPrivate *d = ServerPrivate::get(&server);
    d->addMethod(QStringLiteral("sonde/recordStart"),
                 [recorder](const QJsonObject &) { return recorder->start(); });
    d->addMethod(QStringLiteral("sonde/recordStop"),
                 [recorder](const QJsonObject &) { return recorder->stop(); });
    d->addMethod(QStringLiteral("sonde/recordSteps"),
                 [recorder](const QJsonObject &) { return recorder->steps(); });
}

} // namespace Sonde

#include "recorder.moc"
