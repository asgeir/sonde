/// @file inputtools.cpp
/// @brief The input tools' shared parts, the mouse tools, and installInputTools(). The keyboard
///        tools are in keyboardtools.cpp.

// Events are fed through the same QPA entry points QtTest uses
// (qt_handleMouseEvent / qt_handleKeyEvent, exported from QtGui), so they go
// through QGuiApplication's normal processing: button state tracking,
// double-click synthesis, enter/leave, popup handling, modal blocking and
// shortcut matching. The functions are not public API but QtTest depends on
// them, which keeps them stable across Qt 6 releases.

#include "inputtools_p.h"
#include "eventfilters_p.h"
#include "shownactions_p.h"
#include "clickpoint_p.h"
#include "dragguard_p.h"
#include "objectspec_p.h"
#include "server_p.h"

#include <sonde/guiintegration.h>
#include <sonde/guitools.h>
#include <sonde/objecttree.h>
#include <sonde/standin.h>
#include <sonde/schema.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QElapsedTimer>
#include <QtCore/QJsonArray>
#include <QtCore/QEventLoop>
#include <QtCore/QPointer>
#include <QtCore/QSet>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtGui/QAction>
#include <QtGui/QDrag>
#include <QtGui/QGuiApplication>
#include <QtGui/QStyleHints>
#include <QtGui/QWheelEvent>
#include <QtGui/QWindow>

#include <algorithm>
#include <array>
#if defined(Q_OS_WIN)
#  include <qt_windows.h>
#else
#  include <dlfcn.h>
#endif
#include <climits>
#include <cstdint>
#include <memory>
#include <cmath>
#include <tuple>
#include <utility>

QT_BEGIN_NAMESPACE
/// @brief QtGui entry point used by QtTest: delivers a mouse event synchronously through QGuiApplication.
Q_GUI_EXPORT void qt_handleMouseEvent(QWindow *window, const QPointF &local, const QPointF &global,
                                      Qt::MouseButtons state, Qt::MouseButton button,
                                      QEvent::Type type, Qt::KeyboardModifiers mods, int timestamp);
/// @brief QtGui entry point used by QtTest: delivers a key event synchronously through QGuiApplication (shortcuts included).
Q_GUI_EXPORT void qt_handleKeyEvent(QWindow *w, QEvent::Type t, int k, Qt::KeyboardModifiers mods,
                                    const QString &text, bool autorep, ushort count);
QT_END_NAMESPACE

namespace Sonde {

using namespace ObjectTree;
using namespace Input;

namespace {

/// @brief Default time the application gets to react before a tool replies.
constexpr int kDefaultSettleMs = 100;
/// @brief Longest a tool waits, after settleMs, for scrolling views to stop.
constexpr int kMaxScrollWaitMs = 3000;
/// @brief How often a tool checks whether views are still scrolling.
constexpr int kScrollPollMs = 16;

/// @brief Largest wheel movement input_scroll accepts, in notches per axis.
constexpr double kMaxScrollNotches = 1000;

/// @brief Angle delta of one wheel notch (1/8 degree units, as Qt reports it).
constexpr int kAnglePerNotch = 120;

/// @brief Pointer state shared by all input tools: the buttons currently held
///        and a synthetic, monotonic event clock (like QTest's lastMouseTimestamp).
struct PointerState
{
    Qt::MouseButtons buttons; ///< Buttons currently pressed by the tools.
    qint64 timestamp = 0; ///< Last synthetic event time (ms); 64-bit so it never overflows.
    QElapsedTimer clock; ///< Keeps synthetic timestamps at or after real time.
    QPointer<QWindow> window; ///< Where the tools last put the pointer.
    QPointF pos; ///< Its position there, in window coordinates.
    /// Whether a button input_click holds grabs the pointer: until the last is let go, the
    /// pointer's events go to window, the one it was pressed in (design 0185).
    bool grabbed = false;
    /// What the last reply said the pointer was over and that reacts to hover (design 0070).
    QList<QPointer<QObject>> hovered;
};

/// @brief The process-wide pointer state.
PointerState &pointer()
{
    static PointerState s;
    return s;
}

/// @brief Advances the synthetic clock by at least @p delta ms and returns it as an event timestamp.
///
/// The clock is kept in 64 bits; event timestamps are `int`, so the value
/// wraps to 0 after about 24.8 days. Qt compares timestamps as unsigned
/// differences, so the wrap at worst prevents one double click.
int nextTimestamp(int delta = 10)
{
    PointerState &p = pointer();
    if (!p.clock.isValid())
        p.clock.start();
    p.timestamp = qMax(p.timestamp + delta, p.clock.elapsed());
    return static_cast<int>(p.timestamp % (qint64{ INT_MAX } + 1));
}

// --- schemas ---------------------------------------------------------------

/// @brief Schema of the settleMs argument.
QJsonObject settleProperty()
{
    return Schema::property(JsonType::Integer, QStringLiteral("Settle time in ms."));
}

/// @brief Schema of the modifiers argument.
QJsonObject modifiersProperty()
{
    return Schema::arrayProperty(
            Schema::enumProperty({ QStringLiteral("shift"), QStringLiteral("ctrl"),
                                   QStringLiteral("alt"), QStringLiteral("meta") },
                                 QString()),
            QStringLiteral("Modifier keys held during it."));
}

/// @brief The argument schema of a pointer tool: window, object, x, y, modifiers, settleMs, plus @p extra.
QJsonObject pointerSchema(const QJsonObject &extra)
{
    QJsonObject props{
        { QStringLiteral("window"), Schema::property(JsonType::String, QStringLiteral("Window.")) },
        { QStringLiteral("object"),
          Schema::property(JsonType::String, QStringLiteral("Object spec.")) },
        { QStringLiteral("x"),
          Schema::property(JsonType::Number, QStringLiteral("X in 'object' or window.")) },
        { QStringLiteral("y"),
          Schema::property(JsonType::Number, QStringLiteral("Y in 'object' or window.")) },
        { QStringLiteral("modifiers"), modifiersProperty() },
        { QStringLiteral("settleMs"), settleProperty() },
    };
    for (auto it = extra.begin(); it != extra.end(); ++it)
        props.insert(it.key(), it.value());
    return Schema::object(props);
}

// --- argument parsing ------------------------------------------------------

/// @brief Parses a modifiers array ("shift", "ctrl"/"control", "alt", "meta").
Qt::KeyboardModifiers parseModifiers(const QJsonValue &v)
{
    static const std::array<std::pair<QLatin1StringView, Qt::KeyboardModifier>, 5> names{
        { { QLatin1StringView("shift"), Qt::ShiftModifier },
          { QLatin1StringView("ctrl"), Qt::ControlModifier },
          { QLatin1StringView("control"), Qt::ControlModifier },
          { QLatin1StringView("alt"), Qt::AltModifier },
          { QLatin1StringView("meta"), Qt::MetaModifier } }
    };
    Qt::KeyboardModifiers mods;
    for (const auto &m : v.toArray()) {
        const QString s = m.toString().toLower();
        for (const auto &[name, mod] : names) {
            if (s == name)
                mods |= mod;
        }
    }
    return mods;
}

/// @brief Parses a button name (default "left"); std::nullopt if unknown.
std::optional<Qt::MouseButton> parseButton(const QJsonValue &v)
{
    static const std::array<std::pair<QLatin1StringView, Qt::MouseButton>, 5> names{
        { { QLatin1StringView("left"), Qt::LeftButton },
          { QLatin1StringView("right"), Qt::RightButton },
          { QLatin1StringView("middle"), Qt::MiddleButton },
          { QLatin1StringView("back"), Qt::BackButton },
          { QLatin1StringView("forward"), Qt::ForwardButton } }
    };
    const QString s = v.toString(QStringLiteral("left")).toLower();
    for (const auto &[name, button] : names) {
        if (s == name)
            return button;
    }
    return std::nullopt;
}

/// @brief @p button's name, as the tools take it: "left".
QString buttonWord(Qt::MouseButton button)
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

} // namespace

QString Input::buttonWords(Qt::MouseButtons buttons)
{
    QStringList names;
    for (const Qt::MouseButton b :
         { Qt::LeftButton, Qt::RightButton, Qt::MiddleButton, Qt::BackButton, Qt::ForwardButton }) {
        if (buttons.testFlag(b))
            names << buttonWord(b);
    }
    return names.join(QStringLiteral(", "));
}

Qt::MouseButtons Input::heldButtons(QPointer<QWindow> *window)
{
    // Only input_click's hold leaves a button down between calls: every other tool lets go
    // of what it presses before it answers. A window gone takes its buttons with it (0092).
    const PointerState &p = pointer();
    if (window)
        *window = p.window;
    return p.window ? p.buttons : Qt::MouseButtons();
}

namespace {

/// @brief A resolved pointer target.
struct Target
{
    QPointer<QWindow> window; ///< Window that receives the events.
    QPointF pos; ///< Position in window coordinates.
    QString description; ///< Targeted object, if one was given.
    QPointer<QObject> object; ///< Targeted object, if one was given.
    /// For a Graphics View item: whether it, or something inside it, was on top at pos
    /// before delivery (design 0092); for an action in a menu, whether a menu or menu bar
    /// that shows it was. The delivery report can't tell: the view or the menu gets the
    /// events, not the item or the action.
    std::optional<bool> itemOnTop;
};

/// @brief Keys naming a target in a tool's arguments: {object, x, y} or {toObject, toX, toY}.
struct TargetKeys
{
    QString object = QStringLiteral("object"); ///< Key of the object spec.
    QString x = QStringLiteral("x"); ///< Key of the X coordinate.
    QString y = QStringLiteral("y"); ///< Key of the Y coordinate.
};

/// @brief Where an action is shown as a button of its own, such as a toolbar's: the first
///        visible button among its associated objects, or nullptr. Its menu, toolbar or
///        window is passed over: the action is one entry in those, not the whole of them.
QObject *shownAs(const QAction *action, ScreenRect *where)
{
    for (QObject *o : action->associatedObjects()) {
        if (!o->inherits("QAbstractButton") || !o->property("visible").toBool())
            continue;
        if (const auto r = Gui::objectGeometry(o); r && r->window) {
            *where = *r;
            return o;
        }
    }
    return nullptr;
}

/// @brief The entry that opens @p menu, a QMenu: its menuAction(), which QMenu makes its own
///        child with its title as the text (checked by class name and property, so this
///        library needn't link Widgets). nullptr if it has none.
QAction *entryOpening(const QObject *menu)
{
    const QString title = menu->property("title").toString();
    for (QObject *child : menu->children()) {
        if (auto *entry = qobject_cast<QAction *>(child); entry && entry->text() == title)
            return entry;
    }
    return nullptr;
}

/// @brief The entries to click, in order, to open a menu that shows @p action: from one in a
///        menu bar down to its own menu's. Empty if none of its menus is reached from a menu
///        bar, such as a context menu.
QList<QAction *> menuPath(const QAction *action)
{
    constexpr int kMaxDepth = 8;
    for (const QObject *o : action->associatedObjects()) {
        if (!o->inherits("QMenu"))
            continue;
        QList<QAction *> path;
        for (const QObject *menu = o; menu && path.size() < kMaxDepth;) {
            QAction *entry = entryOpening(menu);
            if (!entry)
                break;
            path.prepend(entry);
            const QObject *shownIn = nullptr;
            for (const QObject *by : entry->associatedObjects()) {
                if (by->inherits("QMenuBar"))
                    return path;
                if (by->inherits("QMenu") && by != menu)
                    shownIn = by;
            }
            menu = shownIn;
        }
    }
    return { };
}

/// @brief Why the action @p description, named by @p spec, can't be clicked: it is in no
///        open menu and on no button. Says how to run it, and which entries to click to
///        open its menu (rough edge of 2027-01-01).
QString notShownError(const QAction *action, const QString &description, const QString &spec)
{
    const QString why = QStringLiteral("%1 isn't shown as a button. Run it with object_invoke "
                                       "{\"object\": \"%2\", \"method\": \"trigger\"}")
                                .arg(description, spec);
    const QList<QAction *> path = menuPath(action);
    if (path.isEmpty())
        return why + QStringLiteral(", or open its menu and click it there");
    QStringList steps;
    for (const QAction *entry : path) {
        steps << QStringLiteral("input_click {\"object\": \"%1\"} (\"%2\")")
                         .arg(ObjectTree::idFor(entry), QString(entry->text()).remove(u'&'));
    }
    steps << QStringLiteral("input_click {\"object\": \"%1\"}").arg(spec);
    return why + QStringLiteral(", or click through its menu: ")
            + steps.join(QStringLiteral(", then "));
}

/// @brief Whether @p object, an action, is on screen now, where objectWindow() finds it: an
///        entry of an open menu or a menu bar, or a visible button (design 0145). nullopt if
///        it isn't an action.
std::optional<bool> actionOnScreen(QObject *object)
{
    const auto *action = qobject_cast<const QAction *>(object);
    if (!action)
        return std::nullopt;
    if (const auto where = Gui::objectGeometry(object); where && where->window)
        return true;
    ScreenRect button;
    return shownAs(action, &button) != nullptr;
}

/// @brief Resolves the object named by @p spec to its window and on-screen rectangle; an
///        action, to the button that shows it.
/// @return The window, or nullptr with @p error set.
QWindow *objectWindow(const QString &spec, QRectF *rect, Target *target, QString *error)
{
    const auto found = find(spec);
    if (!found) {
        *error = found.error().message;
        return nullptr;
    }
    QObject *o = *found;
    auto where = Gui::objectGeometry(o);
    QString description = describe(o);
    if ((!where || !where->window) && qobject_cast<const QAction *>(o)) {
        ScreenRect button;
        if (QObject *shown = shownAs(static_cast<const QAction *>(o), &button)) {
            where = button;
            description = QStringLiteral("%1, shown as %2").arg(description, describe(shown));
            o = shown;
        } else {
            *error = notShownError(static_cast<const QAction *>(o), description, spec);
            return nullptr;
        }
    }
    if (!where || !where->window) {
        *error = where ? QStringLiteral("%1 is not shown in a window").arg(description)
                       : where.error().message;
        return nullptr;
    }
    QWindow *w = where->window;
    *rect = where->rect;
    target->description = std::move(description);
    target->object = o;
    return w;
}

/// @brief Checks that @p t is a visible window and a point inside it.
bool checkTarget(const Target &t, QString *error)
{
    if (!t.window->isVisible()) {
        *error = QStringLiteral("%1 is not visible").arg(Gui::describeWindow(t.window));
        return false;
    }
    // [0, width) x [0, height): QRectF::contains() takes the far edges too, a pixel past the
    // window's content.
    const QSize size = t.window->size();
    if (t.pos.x() < 0 || t.pos.y() < 0 || t.pos.x() >= size.width() || t.pos.y() >= size.height()) {
        *error = outsideWindow(t.window, t.pos);
        return false;
    }
    return true;
}

/// @brief The error for @p xy, counted from the corner of @p t's object, when that is
///        outside the window: it is often a window's point given with an object.
QString outsideObjectsWindow(const Target &t, const QPointF &xy, const TargetKeys &keys)
{
    return QStringLiteral("Point (%1, %2) of %3 is (%4, %5) in the window, outside %6 (size "
                          "%7x%8). With '%9', ")
                   .arg(xy.x())
                   .arg(xy.y())
                   .arg(t.description)
                   .arg(t.pos.x())
                   .arg(t.pos.y())
                   .arg(Gui::describeWindow(t.window))
                   .arg(t.window->width())
                   .arg(t.window->height())
                   .arg(keys.object)
            + QStringLiteral("'%1' and '%2' count from its top-left corner: leave them out for "
                             "its middle, or leave out '%3' to give a point of the window.")
                      .arg(keys.x, keys.y, keys.object);
}

/// @brief Whether @p object is a Graphics View item, or a stand-in below one.
///
/// The view itself, its viewport and a widget in a proxy are not: they get their events as
/// QObjects, so the delivery report tells whether they reached them. A plain item's stand-in
/// is in the tree just below its view.
bool inGraphicsView(const QObject *object)
{
    for (const QObject *o = object; o; o = ObjectTree::treeParent(o)) {
        if (o->inherits("QGraphicsObject"))
            return true;
        if (o->isWidgetType())
            return o != object && o->inherits("QGraphicsView");
    }
    return false;
}

/// @brief Whether @p object is @p target or inside it, in the tree.
bool isOrIsInside(const QObject *object, const QObject *target)
{
    for (const QObject *o = object; o; o = ObjectTree::treeParent(o)) {
        if (o == target)
            return true;
    }
    return false;
}

/// @brief Resolves {window, object, x, y} (or the keys in @p keys) to a window and a point inside it.
///
/// With an object, x/y are relative to its top-left corner, and without them its
/// center is used, or the point an integration says a click must hit (a QCheckBox's
/// box and label, see clickpoint_p.h). Without an object, x/y are window coordinates in the
/// "window" argument's window.
std::optional<Target> resolveTarget(const QJsonObject &args, QString *error,
                                    const TargetKeys &keys = { })
{
    const bool hasX = args.contains(keys.x);
    if (hasX != args.contains(keys.y)) {
        *error = QStringLiteral("Give both '%1' and '%2'").arg(keys.x, keys.y);
        return std::nullopt;
    }
    const QPointF xy(args.value(keys.x).toDouble(), args.value(keys.y).toDouble());

    Target t;
    if (args.contains(keys.object)) {
        QRectF rect;
        t.window = objectWindow(args.value(keys.object).toString(), &rect, &t, error);
        if (!t.window)
            return std::nullopt;
        if (hasX) {
            t.pos = rect.topLeft() + xy;
        } else if (const auto point = ClickPoint::forObject(t.object)) {
            t.pos = rect.topLeft() + *point;
        } else {
            t.pos = rect.center();
        }
    } else {
        if (!hasX) {
            *error = QStringLiteral("Give '%1' or '%2'/'%3'").arg(keys.object, keys.x, keys.y);
            return std::nullopt;
        }
        const auto window = Gui::findWindow(args.value(QStringLiteral("window")).toString());
        if (!window) {
            *error = window.error().message;
            return std::nullopt;
        }
        t.window = *window;
        t.pos = xy;
    }
    if (!checkTarget(t, error)) {
        if (hasX && t.object && t.window->isVisible())
            *error = outsideObjectsWindow(t, xy, keys);
        return std::nullopt;
    }
    if (t.object && inGraphicsView(t.object)) {
        const QObjectList under = Gui::objectsAt(t.window, t.pos);
        t.itemOnTop = !under.isEmpty() && isOrIsInside(under.first(), t.object);
    } else if (const auto *action = qobject_cast<const QAction *>(t.object)) {
        // An entry of a menu or menu bar: the widget that shows it gets the events, so the
        // action counts as hit when that widget, or something inside it, is on top.
        const QObject *top = Gui::objectAt(t.window, t.pos);
        const QObjectList shownBy = action->associatedObjects();
        t.itemOnTop = top && std::any_of(shownBy.cbegin(), shownBy.cend(), [top](const QObject *o) {
                          return isOrIsInside(top, o);
                      });
    }
    return t;
}

/// @brief A note when the tool aimed at an object that the press never reached.
QString missedTargetNote(const DeliveryRecorder &recorder, const Target &target)
{
    if (target.description.isEmpty())
        return { };
    // A Graphics View item gets its events from the scene, not as a QObject, so the report
    // only sees the view: what was on top before delivery says (design 0092).
    if (target.itemOnTop) {
        if (*target.itemOnTop)
            return { };
    } else if (recorder.firstChainReachedTarget()
               || (target.object && ObjectTree::isStandIn(target.object))) {
        return { }; // another integration's stand-in: nothing to tell by (design 0052)
    }
    return QStringLiteral("\nNote: the %1 did not reach %2 or anything inside it; "
                          "something else is receiving input at that point.")
            .arg(recorder.firstChainEvent(), target.description);
}

// --- event delivery and replies --------------------------------------------

/// @brief Delivers one mouse event and tracks the pressed buttons.
void mouse(QWindow *w, QEvent::Type type, QPointF pos, Qt::MouseButton button,
           Qt::KeyboardModifiers mods, int delta = 10)
{
    PointerState &p = pointer();
    // Buttons pressed in a window that has gone since are released with it (design 0092).
    if (!p.window)
        p.buttons = Qt::NoButton;
    // A held button grabs the pointer, as a real one's press does, since Qt leaves that to
    // the platform when it names the window: its moves and release go to the window it was
    // pressed in, at the same point on the screen (design 0185).
    if (p.grabbed && p.buttons != Qt::NoButton && w && w != p.window) {
        pos = p.window->mapFromGlobal(w->mapToGlobal(pos));
        w = p.window;
    }
    if (type == QEvent::MouseButtonRelease)
        p.buttons &= ~button; // even if the window has gone: nothing else would release it
    if (p.buttons == Qt::NoButton)
        p.grabbed = false;
    if (!w)
        return;
    if (type == QEvent::MouseButtonPress)
        p.buttons |= button;
    DeliveryRecorder::mark(type);
    // Before delivering: a dialog the event opens may take further input meanwhile, which
    // must not be undone when this one returns (design 0092). p.window is a QPointer, so a
    // window the event destroys is forgotten.
    p.window = w;
    p.pos = pos;
    const Injecting injecting;
    qt_handleMouseEvent(w, pos, w->mapToGlobal(pos), p.buttons,
                        type == QEvent::MouseMove ? Qt::NoButton : button, type,
                        mods | heldModifiers(w), nextTimestamp(delta));
}

/// @brief After a mouse action with modifiers @p mods: releases their keys in @p w, as a
///        person's keyboard would, so that QGuiApplication::keyboardModifiers() doesn't keep
///        them (design 0092). A move wouldn't do: Qt drops one that goes nowhere.
void dropModifiers(QWindow *w, Qt::KeyboardModifiers mods)
{
    if (w)
        mods &= ~heldModifiers(w); // held by input_keys, until it lets go (design 0163)
    if (mods == Qt::NoModifier || !w)
        return;
    static constexpr std::array<std::pair<Qt::KeyboardModifier, int>, 4> keys{
        { { Qt::MetaModifier, Qt::Key_Meta },
          { Qt::AltModifier, Qt::Key_Alt },
          { Qt::ControlModifier, Qt::Key_Control },
          { Qt::ShiftModifier, Qt::Key_Shift } }
    };
    const QPointer<QWindow> window(w);
    for (const auto &[mod, key] : keys) {
        if ((mods & mod) && window) {
            mods &= ~mod;
            const Injecting injecting;
            qt_handleKeyEvent(window, QEvent::KeyRelease, key, mods, { }, false, 1);
        }
    }
}

/// @brief What the last reply said reacts to hover under the pointer (designs 0053, 0070):
///        the next reply is compared with it, so a hover that arrives on a later move shows.
QList<QPointer<QObject>> hoverNow()
{
    QList<QPointer<QObject>> now;
    for (const QPointer<QObject> &o : std::as_const(pointer().hovered)) {
        if (o)
            now << o;
    }
    return now;
}

/// @brief "\nHover: entered ...; left ..." comparing @p before with what reacts to hover at
///        @p pos in @p w now; empty if nothing changed (design 0053). If something stops
///        hover there, such as an item that has grabbed the mouse, it says so instead, and
///        what the last reply reported stands (design 0070).
QString hoverLine(const QList<QPointer<QObject>> &before, QWindow *w, const QPointF &pos)
{
    const QObjectList after = w ? Gui::hoverAt(w, pos) : QObjectList();
    QStringList entered;
    QStringList left;
    for (const QObject *o : after) {
        if (std::none_of(before.cbegin(), before.cend(),
                         [o](const QPointer<QObject> &b) { return b.data() == o; }))
            entered << describeBrief(o);
    }
    for (const QPointer<QObject> &b : before) {
        if (b && !after.contains(b.data()))
            left << describeBrief(b);
    }
    if (entered.isEmpty() && left.isEmpty())
        return { };
    if (const QString blocker = w ? Gui::hoverBlocker(w, pos) : QString(); !blocker.isEmpty()) {
        QStringList under;
        for (const QObject *o : after)
            under << describeBrief(o);
        return QStringLiteral("\nHover: none delivered: ") + blocker
                + (under.isEmpty() ? QString()
                                   : QStringLiteral("; under the pointer and accepting hover: ")
                                   + under.join(QStringLiteral(", ")));
    }
    pointer().hovered.clear();
    for (QObject *o : after)
        pointer().hovered << o;
    QStringList parts;
    if (!entered.isEmpty())
        parts << QStringLiteral("entered ") + entered.join(QStringLiteral(", "));
    if (!left.isEmpty())
        parts << QStringLiteral("left ") + left.join(QStringLiteral(", "));
    return QStringLiteral("\nHover: ") + parts.join(QStringLiteral("; "));
}

/// @brief Describes the object at @p pos (or the window).
QString hitDescription(QWindow *w, const QPointF &pos)
{
    if (!w)
        return QStringLiteral("(window closed)");
    if (const QObject *o = Gui::objectAt(w, pos))
        return describe(o);
    return Gui::describeWindow(w);
}

/// @brief "(x, y) in <window>".
QString pointText(const Target &t)
{
    return QStringLiteral("(%1, %2) in %3").arg(t.pos.x()).arg(t.pos.y()).arg(windowText(t.window));
}

/// @brief The views still scrolling on their own, in every visible window.
QObjectList movingViews()
{
    QObjectList all;
    const auto windows = Gui::visibleWindows();
    for (QWindow *w : windows)
        all << Gui::movingViews(w);
    return all;
}

/// @brief One scroll position: a QAbstractSlider's value, or a Flickable's contentX/Y.
struct ScrollPosition
{
    QPointer<QObject> object; ///< The slider or Flickable.
    const char *property = nullptr; ///< "value", "contentX" or "contentY".
    QVariant value; ///< Its value before the wheel event.
};

/// @brief Most changes input_scroll lists.
constexpr qsizetype kMaxScrollChanges = 5;

/// @brief Most objects of a window input_scroll looks through for scroll positions.
constexpr qsizetype kMaxScrollObjects = 20000;

/// @brief Every scroll position in @p w: its sliders (scroll bars included) and Qt Quick
///        Flickables, found by class name so the GUI library links neither module.
QList<ScrollPosition> scrollPositions(QWindow *w)
{
    QList<ScrollPosition> out;
    QObject *root = Gui::objectForWindow(w);
    if (!root)
        return out;
    // The object tree's children, not QObject's: a Qt Quick item's QObject parent may be
    // none, while its visual parent is in the window.
    QObjectList all{ root };
    for (qsizetype i = 0; i < all.size() && all.size() < kMaxScrollObjects; ++i)
        all << ObjectTree::children(all.at(i));
    for (QObject *o : std::as_const(all)) {
        if (o->thread() != QThread::currentThread())
            continue; // not this thread's to read
        if (o->inherits("QAbstractSlider")) {
            out.append({ o, "value", o->property("value") });
        } else if (o->inherits("QQuickFlickable")) {
            out.append({ o, "contentX", o->property("contentX") });
            out.append({ o, "contentY", o->property("contentY") });
        }
    }
    return out;
}

/// @brief @p o, with where it is when that says more: a scroll bar is named with the
///        widget it scrolls, not Qt's container around it.
QString describeScroller(const QObject *o)
{
    QString s = describeBrief(o);
    const QObject *owner = o->parent();
    while (owner && owner->objectName().startsWith(QLatin1StringView("qt_")))
        owner = owner->parent();
    if (owner && owner != o->parent())
        s += QStringLiteral(" in ") + describeBrief(owner);
    return s;
}

/// @brief What the wheel event moved since @p before: "Scrolled: ..." or "Nothing
///        scrolled", and the same as structured content (design 0099).
std::pair<QString, QJsonArray> scrollChanges(const QList<ScrollPosition> &before)
{
    QStringList lines;
    QJsonArray changes;
    for (const ScrollPosition &p : before) {
        if (!p.object)
            continue;
        const QVariant now = p.object->property(p.property);
        if (now == p.value)
            continue;
        changes.append(QJsonObject{ { QStringLiteral("object"), ObjectTree::idFor(p.object) },
                                    { QStringLiteral("property"), QLatin1StringView(p.property) },
                                    { QStringLiteral("from"), p.value.toDouble() },
                                    { QStringLiteral("to"), now.toDouble() } });
        if (lines.size() < kMaxScrollChanges) {
            lines << QStringLiteral("%1: %2 %3 -> %4")
                             .arg(describeScroller(p.object), QLatin1StringView(p.property))
                             .arg(p.value.toDouble())
                             .arg(now.toDouble());
        }
    }
    if (changes.isEmpty()) {
        return { QStringLiteral("\nNothing scrolled: no scroll bar, slider or Flickable in the "
                                "window moved."),
                 changes };
    }
    QString text = QStringLiteral("\nScrolled:\n  ") + lines.join(QStringLiteral("\n  "));
    if (changes.size() > lines.size())
        text += QStringLiteral("\n  (%1 more)").arg(changes.size() - lines.size());
    return { text, changes };
}

/// @brief "a, b and 2 more" for the first views of @p views.
QString describeViews(const QObjectList &views)
{
    QStringList names;
    for (const QObject *v : views.mid(0, 3))
        names << describeBrief(v);
    if (views.size() > 3)
        names << QStringLiteral("%1 more").arg(views.size() - 3);
    return names.join(QStringLiteral(", "));
}

/// @brief The visible top-level windows, each with its description.
QList<std::pair<QPointer<QWindow>, QString>> visibleWindows()
{
    QList<std::pair<QPointer<QWindow>, QString>> windows;
    const QWindowList all = QGuiApplication::topLevelWindows();
    for (QWindow *w : all) {
        if (w->isVisible())
            windows.append({ w, Gui::describeWindow(w) });
    }
    return windows;
}

/// @brief "+ window ... (opened)" and "- window ... (closed)" lines for the windows that
///        were shown or hidden since @p before, leaving out @p noted, which the reply names
///        already.
QStringList windowChanges(const ChangesBefore &before, const QWindow *noted)
{
    QStringList lines;
    const auto now = visibleWindows();
    const auto in = [](const QList<std::pair<QPointer<QWindow>, QString>> &list, const QWindow *w) {
        return std::any_of(list.cbegin(), list.cend(),
                           [w](const auto &entry) { return entry.first == w; });
    };
    for (const auto &[w, description] : now) {
        if (w != noted && !in(before.windows, w))
            lines << QStringLiteral("+ window %1 (opened)").arg(description);
    }
    for (const auto &[w, description] : before.windows) {
        if (!w || !in(now, w))
            lines << QStringLiteral("- window %1 (closed)").arg(description);
    }
    return lines;
}

/// @brief Finishes @p call once no view is scrolling, or @p maxWaitMs after @p waited started,
///        and no stall's event is owed, or kStallWaitMs after it started (design 0189); naming
///        a modal window that wasn't @p modalBefore; as an error if @p failed says so.
///        @p scrolledMs: how long the views scrolled, once they stopped; -1 before.
void finishWhenStill(const ToolCall &call, const std::function<QString()> &summary,
                     const QElapsedTimer &waited, int maxWaitMs, const Inactive &inactive,
                     const QPointer<QWindow> &modalBefore, const ChangesBefore &changes,
                     const std::function<QJsonObject()> &fields,
                     const std::function<bool()> &failed, qint64 scrolledMs = -1)
{
    const QObjectList moving = movingViews();
    const bool scrolling = !moving.isEmpty() && waited.elapsed() < maxWaitMs;
    if (!scrolling && scrolledMs < 0)
        scrolledMs = waited.elapsed(); // the stall wait may go on
    // With settleMs 0 nothing waits, as for scrolling (design 0189, D6).
    const bool stallOwed =
            maxWaitMs > 0 && waited.elapsed() < Detail::kStallWaitMs && changes.events.stallOwed();
    if (scrolling || stallOwed) {
        if (stallOwed)
            Detail::InputEvents::countStallWaitPoll();
        QTimer::singleShot(kScrollPollMs, call.context(),
                           [call, summary, waited, maxWaitMs, inactive, modalBefore, changes,
                            fields, failed, scrolledMs] {
                               finishWhenStill(call, summary, waited, maxWaitMs, inactive,
                                               modalBefore, changes, fields, failed, scrolledMs);
                           });
        return;
    }
    // The fields first: a summary may give back the activation it borrowed (Qt Quick in the
    // background), which moves the focus the fields report, and the text must agree.
    const QJsonObject more = fields ? fields() : QJsonObject();
    // What the input changed in its window (design 0130), less what the reply has already:
    // what scrolled, and a modal window that opened. Read before the summary too, with the
    // activation still lent, as it was when the state was read before the input: giving it
    // back is no change of the input's (tour run 15).
    QWindow *opened = nullptr;
    if (QWindow *modal = QGuiApplication::modalWindow(); modal && modal != modalBefore)
        opened = modal;
    QSet<std::pair<QString, QString>> scrolled;
    for (const auto &v : more.value(QStringLiteral("scrolled")).toArray()) {
        const QJsonObject c = v.toObject();
        const QString object = c.value(QStringLiteral("object")).toString();
        scrolled.insert({ object, c.value(QStringLiteral("property")).toString() });
        // A slider's sliderPosition follows its value.
        scrolled.insert({ object, QStringLiteral("sliderPosition") });
    }
    const Detail::InputChanges::Report report =
            changes.state.report(scrolled, windowChanges(changes, opened));
    QString text = summary();
    const bool isError = failed && failed();
    if (!moving.isEmpty()) {
        text += QStringLiteral("\nStill scrolling: %1. A press on a moving view stops it "
                               "instead of reaching what is under it; wait, or press twice.")
                        .arg(describeViews(moving));
    } else if (scrolledMs >= kScrollPollMs) {
        text += QStringLiteral("\nWaited %1 ms for scrolling to stop.").arg(scrolledMs);
    }
    // A modal window the input opened after it was delivered: a menu's action, or a queued
    // call, runs the dialog's exec() during the settle time (design 0092).
    QJsonObject structured = inactive.structured;
    for (auto it = more.begin(); it != more.end(); ++it)
        structured.insert(it.key(), it.value());
    if (opened) {
        text += QStringLiteral("\nA modal window opened and is waiting for an answer: %1. Its "
                               "controls are reachable with the input tools.")
                        .arg(Gui::describeWindow(opened));
        structured.insert(QStringLiteral("waiting"), waitingFor(opened));
    }
    // After "Scrolled:", nothing *else* changed.
    text += !scrolled.isEmpty() && report.compared && report.changes == 0
            ? QString(report.text)
                      .replace(QStringLiteral("\nNothing changed"),
                               QStringLiteral("\nNothing else changed"))
            : report.text;
    if (report.compared) {
        structured.insert(QStringLiteral("changes"), report.changes);
        // Only when there are: every field reaches the model after the text (0040).
        if (report.geometryObjects > 0)
            structured.insert(QStringLiteral("geometryChanges"), report.geometryObjects);
    }
    // And what was logged meanwhile (design 0131).
    const Detail::InputEvents::Report logged = changes.events.report();
    text += logged.text;
    Detail::addLogged(&structured, logged);
    if (structured.isEmpty()) {
        call.finish(ToolResult::text(text).setError(isError));
        return;
    }
    call.finish(
            ToolResult::structured(structured).setMessage(text + inactive.text).setError(isError));
}

/// @brief Whether Qt's modal window @p modal keeps input from @p w, as
///        QGuiApplicationPrivate::isWindowBlocked() decides: an application-modal window
///        blocks every window but itself and those on it; a window-modal one, every window
///        that is, or is below, an ancestor of it, which takes in its parents' siblings.
bool blockedBy(const QWindow *modal, const QWindow *w)
{
    if (w == modal || modal->isAncestorOf(w, QWindow::IncludeTransients))
        return false; // the modal window itself, or a window on top of it
    if (modal->modality() == Qt::ApplicationModal)
        return true;
    for (const QWindow *p = w; p; p = p->parent(QWindow::IncludeTransients)) {
        if (p->isAncestorOf(modal, QWindow::IncludeTransients))
            return true;
    }
    return false;
}

/// @brief A note if a modal window keeps the input from @p w (design 0092); empty
///        otherwise. Call before delivering.
QString blockedNote(QWindow *w)
{
    QWindow *modal = QGuiApplication::modalWindow();
    if (!modal || !w || !blockedBy(modal, w))
        return { };
    return QStringLiteral("\nNote: %1 is modal, so Qt gives %2 no input: answer or close it "
                          "first.")
            .arg(Gui::describeWindow(modal), Gui::describeWindow(w));
}

/// @brief A note if the press at @p t lands on a view that is still scrolling, which
///        takes the press to stop itself; empty otherwise. Call before pressing.
QString movingViewNote(const Target &t)
{
    const QObjectList moving = Gui::movingViews(t.window);
    for (QObject *view : moving) {
        const auto where = Gui::objectGeometry(view);
        if (where && where->window == t.window && where->rect.contains(t.pos)) {
            return QStringLiteral("\nThe press landed on %1 while it was scrolling, which stops "
                                  "it instead of passing the press on: press again.")
                    .arg(describeBrief(view));
        }
    }
    return { };
}

/// @brief Qt's qt_handleWheelEvent(), which QtGui exports for tests as it does
///        qt_handleMouseEvent(): a wheel event through Qt's input path, which a modal
///        window blocks as it blocks a click (design 0092).
using HandleWheel = void (*)(QWindow *window, const QPointF &local, const QPointF &global,
                             QPoint pixelDelta, QPoint angleDelta, Qt::KeyboardModifiers mods,
                             Qt::ScrollPhase phase);

/// @brief Finds qt_handleWheelEvent() by its symbol name; nullptr if this Qt doesn't
///        export it. Looked up rather than linked, so an application on a Qt without it
///        still starts.
HandleWheel lookUpHandleWheel()
{
#if defined(Q_OS_WIN)
    // MSVC's name, for x64. Unchecked on Windows so far: if it is wrong, the lookup fails.
    HMODULE gui = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                                    | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&QGuiApplication::focusWindow), &gui)) {
        return nullptr;
    }
    return reinterpret_cast<HandleWheel>(GetProcAddress(
            gui,
            "?qt_handleWheelEvent@@YAXPEAVQWindow@@AEBVQPointF@@1VQPoint@@2V?$QFlags@"
            "W4KeyboardModifier@Qt@@@@W4ScrollPhase@Qt@@@Z"));
#else
    return reinterpret_cast<HandleWheel>(
            dlsym(RTLD_DEFAULT,
                  "_Z19qt_handleWheelEventP7QWindowRK7QPointFS3_6QPointS4_"
                  "6QFlagsIN2Qt16KeyboardModifierEENS6_11ScrollPhaseE"));
#endif
}

/// @brief QWindowSystemInterface::flushWindowSystemEvents(): qt_handleWheelEvent() queues
///        the event, and this delivers what is queued at once, on the GUI thread.
using FlushEvents = bool (*)(QEventLoop::ProcessEventsFlags flags);

/// @brief Finds flushWindowSystemEvents() by its symbol name; nullptr if not found.
FlushEvents lookUpFlushEvents()
{
#if defined(Q_OS_WIN)
    // MSVC's name, for x64. Unchecked on Windows so far: if it is wrong, the lookup fails.
    HMODULE gui = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                                    | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&QGuiApplication::focusWindow), &gui)) {
        return nullptr;
    }
    return reinterpret_cast<FlushEvents>(
            GetProcAddress(gui,
                           "?flushWindowSystemEvents@QWindowSystemInterface@@SA_NV?$QFlags@"
                           "W4ProcessEventsFlag@QEventLoop@@@@@Z"));
#else
    return reinterpret_cast<FlushEvents>(
            dlsym(RTLD_DEFAULT,
                  "_ZN22QWindowSystemInterface23flushWindowSystemEventsE6QFlagsIN10QEventLoop"
                  "17ProcessEventsFlagEE"));
#endif
}

/// @brief Delivers the input Qt has queued from the platform, such as the user's, before a
///        tool marks what it delivers as its own: wheelThroughQt()'s flush would deliver
///        that too, inside the mark, and a recording would leave it out (the review of 1.15.0).
void deliverQueuedInput()
{
    static const FlushEvents flush = lookUpFlushEvents();
    if (flush)
        flush(QEventLoop::AllEvents);
}

/// @brief Sends a wheel event through Qt's input path and delivers it before returning.
/// @return False, sending nothing, if this Qt doesn't export both functions it takes.
bool wheelThroughQt(QWindow *w, const QPointF &pos, QPoint angle, Qt::KeyboardModifiers mods)
{
    static const HandleWheel wheel = lookUpHandleWheel();
    static const FlushEvents flush = lookUpFlushEvents();
    if (!wheel || !flush)
        return false;
    wheel(w, pos, w->mapToGlobal(pos), QPoint(), angle, mods | heldModifiers(w), Qt::NoScrollPhase);
    flush(QEventLoop::AllEvents);
    return true;
}

// --- mouse tools -------------------------------------------------------------

/// @brief Moves the pointer to @p pos before a click, as a hand would. Into a menu (a QMenu),
///        it comes in a few steps: Qt 6.8's menus ignore a press, and close, until the pointer
///        has moved several times since the menu opened, which a single move after one opened
///        from the keyboard or by object_invoke isn't.
/// @param delta The milliseconds before the first move.
void approach(QWindow *w, const QPointF &pos, Qt::KeyboardModifiers mods, int delta)
{
    const QObject *top = Gui::objectAt(w, pos);
    if (top && top->inherits("QMenu")) {
        constexpr int kSteps = 8; // QMenu wants more than 6 motions after the pointer enters
        // From the left, or from the right near the menu's left edge: inside it either way.
        const qreal side = pos.x() >= kSteps ? -1 : 1;
        for (int i = kSteps; i > 0; --i) {
            mouse(w, QEvent::MouseMove, pos + QPointF(side * i, 0), Qt::NoButton, mods, delta);
            delta = 10;
        }
    }
    mouse(w, QEvent::MouseMove, pos, Qt::NoButton, mods, delta);
}

bool refusedDuringDrag(const ToolCall &call); // with the drag, below

/// @brief The input_move tool.
void mouseMove(const ToolCall &call)
{
    if (refusedDuringDrag(call))
        return;
    const QJsonObject args = call.arguments();
    QString error;
    const auto target = resolveTarget(args, &error);
    if (!target) {
        call.fail(error);
        return;
    }
    const QList<QPointer<QObject>> hoverBefore = hoverNow();
    const QPointer<QWindow> modalBefore = QGuiApplication::modalWindow();
    const ChangesBefore changes = changesBefore(call, target->window);
    const Qt::KeyboardModifiers mods = parseModifiers(args.value(QStringLiteral("modifiers")));
    mouse(target->window, QEvent::MouseMove, target->pos, Qt::NoButton, mods);
    dropModifiers(target->window, mods);
    finishAfterSettle(
            call,
            [t = *target, hoverBefore] {
                return QStringLiteral("Pointer at %1 over %2")
                               .arg(pointText(t), hitDescription(t.window, t.pos))
                        + hoverLine(hoverBefore, t.window, t.pos);
            },
            pointerInactive(target->window), modalBefore, changes);
}

/// @brief Resolves both ends of a drag; the end is looked up in the start's window.
/// @return Whether both ends are valid and in the same window (@p error set otherwise).
/// @brief Whether @p window is @p start, or a window whose chain of parents and transient
///        parents leads to it: a menu, popup or dialog of it (design 0144). Never the window
///        Qt shows a drag's pixmap in.
bool inDragWindows(const QWindow *window, const QWindow *start)
{
    if (window && window != start && window->inherits("QShapedPixmapWindow"))
        return false;
    for (const QWindow *w = window; w; w = w->parent(QWindow::IncludeTransients)) {
        if (w == start)
            return true;
    }
    return false;
}

/// @brief How long a step of a drag waits before it goes on from inside a nested event loop
///        that the step started.
constexpr int kDragLoopMs = 30;

/// @brief Most points a drag passes through on its way (design 0134).
constexpr qsizetype kMaxViaPoints = 10;

/// @brief Longest hold over one of them, in ms.
constexpr int kMaxHoldMs = 10000;

/// @brief Most objects created during a drag that are kept to look for its QDrag among.
constexpr qsizetype kMaxDragChildren = 1000;

/// @brief Whether AppKit runs a drag's loop, on the real mouse, which Sonde's input doesn't
///        reach (design 0130).
bool appKitRunsDragLoop()
{
    return QGuiApplication::platformName() == QLatin1StringView("cocoa");
}

/// @brief Whether a drag begins by waiting for the real mouse, so that Sonde has to end it
///        (design 0146).
bool dragWaitsForMouse()
{
    return QGuiApplication::platformName() == QLatin1StringView("windows");
}

/// @brief The name of a drop action, for a reply.
QString dropActionName(Qt::DropAction action)
{
    switch (action) {
    case Qt::CopyAction:
        return QStringLiteral("copy");
    case Qt::MoveAction:
        return QStringLiteral("move");
    case Qt::LinkAction:
        return QStringLiteral("link");
    default:
        return QStringLiteral("other");
    }
}

/// @brief @p receiver, named for a reply: Qt's own helper children (a view's
///        "qt_scrollarea_viewport") by the widget they belong to, as in the delivery report.
QString receiverText(const QObject *receiver)
{
    QString text = ObjectTree::describeBrief(receiver);
    if (receiver->objectName().startsWith(QLatin1StringView("qt_")) && receiver->parent())
        text += QStringLiteral(" of ") + ObjectTree::describeBrief(receiver->parent());
    return text;
}

/// @brief Watches, during a drag, for a drag the application starts (QDrag::exec()), and
///        where it is dropped (design 0134): from public events only. The QDrag is found
///        among the objects created meanwhile; its actionChanged() says what the target
///        under the pointer accepts, as the platform's drag cursor shows it.
class DragWatch : public QObject
{
public:
    DragWatch() { Detail::installSondesEventFilter(QCoreApplication::instance(), this); }
    ~DragWatch() override
    {
        if (QCoreApplication *app = QCoreApplication::instance())
            app->removeEventFilter(this);
    }
    Q_DISABLE_COPY_MOVE(DragWatch)

    /// @brief Notes the press the drag starts with: where, with which button, and where the
    ///        keyboard focus was, for the checks when no drag starts (design 0140).
    void setPress(QPointF pos, Qt::MouseButton button, QWindow *window)
    {
        m_pressPos = pos;
        m_button = button;
        QWindow *focus = QGuiApplication::focusWindow();
        m_focusHere = focus && focus == window;
        if (!focus) {
            m_focus = QStringLiteral("no window of the application had the keyboard focus");
        } else if (!m_focusHere) {
            m_focus = QStringLiteral("the keyboard focus was in %1").arg(windowText(focus));
        }
    }

    /// @brief Before input of @p call to @p window: from now on a drag that would freeze the
    ///        application is ended, until the call was answered (design 0146). Again before
    ///        each input: some may be left after that, when a dialog closes.
    void guard(QWindow *window, const ToolCall &call)
    {
        if (!dragWaitsForMouse() || (m_guard && m_guard->watching()))
            return;
        m_acted = guardActed();
        m_guard.emplace(window, [call] { return call.isFinished() || call.isCancelled(); });
    }

    /// @brief Notes that Sonde is about to deliver an event of @p type: its first receiver is
    ///        the object it went to.
    void delivering(QEvent::Type type)
    {
        m_delivering = type;
        m_first = true;
    }

    /// @brief Looks for the application's QDrag among the objects created so far.
    void findDrag()
    {
        if (m_started)
            return;
        for (const QPointer<QObject> &o : std::as_const(m_children)) {
            if (const auto *drag = qobject_cast<const QDrag *>(o.data())) {
                m_started = true;
                m_drag = drag;
                connect(drag, &QDrag::actionChanged, this, [this](Qt::DropAction action) {
                    m_action = action;
                    m_actionKnown = true;
                });
                m_children.clear(); // last: o is one of them
                return;
            }
        }
    }

    /// @brief Whether the application's QDrag was found.
    bool started() const { return m_started; }

    /// @brief Whether the application's drag ended without a drop because it waited for the
    ///        real mouse (design 0146). Not only when the guard ended it: Windows makes moves
    ///        with no button too, as when a window opens under a pointer that stands still.
    ///        Not for a QDrag that was only made: Qt deletes later one it ran.
    bool ended() const
    {
        return m_started && !m_dropEvent && dragWaitsForMouse() && (m_ran || guardActed());
    }

    /// @brief The reply's line about the drag, starting with a line break.
    QString line()
    {
        findDrag();
        if (!m_started)
            return m_sourceless > 0 ? sourcelessLine() : noDragLine();
        QString text = QStringLiteral("\nThe application started a drag (QDrag); ");
        if (ended()) {
            return text
                    + QStringLiteral("it ended without a drop: on Windows Qt waits for the "
                                     "real mouse before it begins one.");
        }
        if (appKitRunsDragLoop() && !m_dropEvent) {
            return text
                    + QStringLiteral("on this platform its loop waits for the real mouse, so "
                                     "Sonde's input can't drop it.");
        }
        if (!m_dropEvent)
            return text + QStringLiteral("it ended without a drop.");
        if (m_droppedOn.isEmpty())
            return text + QStringLiteral("dropped where nothing takes drops.");
        text += QStringLiteral("dropped on ") + m_droppedOn;
        if (m_actionKnown) {
            text += m_action == Qt::IgnoreAction
                    ? QStringLiteral(", which didn't accept it.")
                    : QStringLiteral(", accepted (%1).").arg(dropActionName(m_action));
        }
        return text;
    }

    /// @brief The structured content's `drag`.
    QJsonObject fields()
    {
        findDrag();
        QJsonObject o{ { QStringLiteral("started"), m_started } };
        if (!m_started) {
            if (!m_presserId.isEmpty())
                o.insert(QStringLiteral("pressTakenBy"), m_presserId);
            if (!m_movesToId.isEmpty())
                o.insert(QStringLiteral("movesTo"), m_movesToId);
            o.insert(QStringLiteral("buttonHeld"), m_moves > 0);
            o.insert(QStringLiteral("distance"), qRound(m_distance));
            o.insert(QStringLiteral("dragDistance"), dragDistance());
            if (m_sourceless > 0)
                o.insert(QStringLiteral("sourceless"), m_sourceless);
        }
        if (ended())
            o.insert(QStringLiteral("ended"), QStringLiteral("platform"));
        if (!m_droppedOnId.isEmpty())
            o.insert(QStringLiteral("droppedOn"), m_droppedOnId);
        if (m_started && m_dropEvent && m_actionKnown) {
            o.insert(QStringLiteral("accepted"), m_action != Qt::IgnoreAction);
            if (m_action != Qt::IgnoreAction)
                o.insert(QStringLiteral("action"), dropActionName(m_action));
        }
        return o;
    }

    /// @brief Keeps the objects created, and notes the drag's events.
    bool eventFilter(QObject *receiver, QEvent *event) override
    {
        switch (event->type()) {
        case QEvent::MouseButtonPress:
        case QEvent::MouseMove:
            if (!m_started && event->type() == m_delivering && !receiver->isWindowType())
                notePointer(receiver, asMouseEvent(event));
            break;
        case QEvent::DeferredDelete:
            noteDeleted(receiver);
            break;
        case QEvent::ChildAdded:
            if (!m_started && m_children.size() < kMaxDragChildren) {
                if (QObject *child = static_cast<QChildEvent *>(event)->child())
                    m_children.append(child);
            }
            break;
        case QEvent::DragEnter:
        case QEvent::DragMove:
            findDrag();
            break;
        case QEvent::Drop:
            findDrag();
            m_dropEvent = true;
            if (!receiver->isWindowType()) {
                m_droppedOn = receiverText(receiver);
                m_droppedOnId = ObjectTree::idFor(receiver);
            }
            break;
        default:
            break;
        }
        return false;
    }

private:
    /// @brief Notes that Qt deletes @p object, which it was told to do later, if that is a
    ///        QDrag.
    void noteDeleted(QObject *object)
    {
        const auto *drag = qobject_cast<const QDrag *>(object);
        if (!drag)
            return;
        if (m_started) {
            if (m_drag == drag)
                m_ran = true;
            return;
        }
        // A QDrag with no source (no parent) isn't among the objects created, and Qt ignores
        // it: QDragManager::drag() deletes it later and starts nothing.
        if (!drag->source()) {
            if (m_sourceless < kMaxDragChildren)
                ++m_sourceless;
        } else if (m_children.contains(object)) {
            // One that a timer started and that ended before anything looked for it (design
            // 0146).
            m_started = true;
            m_ran = true;
            m_children.clear();
        }
    }

    /// @brief Whether a guard found the application waiting.
    bool guardActed() const { return m_acted || (m_guard && m_guard->acted()); }

    /// @brief The platform's drag distance, in pixels.
    static int dragDistance() { return QGuiApplication::styleHints()->startDragDistance(); }

    /// @brief Notes where Sonde's press or move went (design 0140): the press's last receiver
    ///        is the object that took it, or the last to ignore it; a move's first receiver is
    ///        the object it went to.
    void notePointer(const QObject *receiver, const QMouseEvent *mouse)
    {
        const bool first = std::exchange(m_first, false);
        if (m_delivering == QEvent::MouseButtonPress) {
            m_presser = receiver;
            m_presserText = receiverText(receiver);
            m_presserId = ObjectTree::idFor(receiver);
            return;
        }
        if (!mouse || !(mouse->buttons() & m_button)) {
            m_moveWithoutButton = true;
            return;
        }
        if (receiver == m_presser)
            m_movesReachedPresser = true;
        if (!first)
            return;
        ++m_moves;
        m_movesTo = receiverText(receiver);
        m_movesToId = ObjectTree::idFor(receiver);
        m_distance = std::max(m_distance, (mouse->scenePosition() - m_pressPos).manhattanLength());
    }

    /// @brief The reply's line when no QDrag started: the first of a drag's needs that
    ///        Sonde's events didn't meet, or that they met all (design 0140).
    QString noDragLine() const
    {
        const QString start = QStringLiteral("\nNo QDrag started");
        if (m_presserText.isEmpty())
            return start + QStringLiteral(": the press reached no object, only the window.");
        if (m_moves == 0) {
            return start
                    + (m_moveWithoutButton
                               ? QStringLiteral(": the moves didn't carry the pressed button, so "
                                                "%1, which got the press, saw no drag.")
                                         .arg(m_presserText)
                               : QStringLiteral(": no move reached an object after the press."));
        }
        if (!m_movesReachedPresser) {
            return start
                    + QStringLiteral(": the moves with the button held went to %1, not to %2, "
                                     "which got the press.")
                              .arg(m_movesTo, m_presserText);
        }
        const int distance = qRound(m_distance);
        if (distance < dragDistance()) {
            return start
                    + QStringLiteral(": the moves went %1 px from the press; a drag needs %2 "
                                     "(the platform's drag distance).")
                              .arg(distance)
                              .arg(dragDistance());
        }
        return start
                + QStringLiteral(", though the press and %1 move(s) with the button held reached "
                                 "%2, up to %3 px from the press (a drag needs %4), %5: "
                                 "whether to start one was the application's choice.")
                          .arg(m_moves)
                          .arg(m_presserText)
                          .arg(distance)
                          .arg(dragDistance())
                          .arg(m_focusHere ? QStringLiteral("in the window with the keyboard focus")
                                           : QStringLiteral("while ") + m_focus);
    }

    /// @brief The reply's line when the application made a QDrag with no source, which Qt
    ///        ignores: as one parented to QApplication::activeWindow() is when no window of
    ///        the application is active.
    QString sourcelessLine() const
    {
        const QString text =
                QStringLiteral("\nNo drag started: the application made a QDrag with no "
                               "source (no parent) %1 time(s), and Qt ignores such a "
                               "drag. A QDrag given QApplication::activeWindow() has "
                               "none when no widget window of the application is "
                               "active")
                        .arg(m_sourceless);
        if (m_focusHere)
            return text + u'.';
        return text + QStringLiteral(": ") + m_focus + u'.' + activationOffText();
    }

    /// @brief Why Sonde didn't make the window active inside Qt for the call, when it
    ///        could have (design 0141); empty if it was allowed to.
    static QString activationOffText()
    {
        const QString state = activateInsideQtState();
        if (state == QLatin1StringView("off")) {
            return QStringLiteral(" Sonde's activation inside Qt, which would have made the "
                                  "window active for the call, is off "
                                  "(SONDE_ACTIVATE_INSIDE_QT=0).");
        }
        if (state == QLatin1StringView("unavailable")) {
            return QStringLiteral(" Sonde couldn't make the window active inside Qt: this Qt "
                                  "doesn't export the function it uses (app_info says so).");
        }
        return { };
    }

    QPointF m_pressPos; ///< Where the press was, in window coordinates.
    Qt::MouseButton m_button = Qt::LeftButton; ///< The button pressed.
    bool m_focusHere = true; ///< Whether the drag's window had the keyboard focus at the press.
    QString m_focus; ///< If not, where it was.
    int m_sourceless = 0; ///< QDrags with no source that Qt ignored.
    QEvent::Type m_delivering = QEvent::None; ///< What Sonde is delivering now.
    bool m_first = false; ///< Whether the next receiver is the event's first.
    const QObject *m_presser = nullptr; ///< The press's last receiver; compared only.
    QString m_presserText; ///< It, named.
    QString m_presserId; ///< Its id.
    int m_moves = 0; ///< Moves with the button held that reached an object.
    bool m_moveWithoutButton = false; ///< Whether a move reached an object without it.
    bool m_movesReachedPresser = false; ///< Whether one of them reached the press's receiver.
    QString m_movesTo; ///< The object the last of them went to, named.
    QString m_movesToId; ///< Its id.
    qreal m_distance = 0; ///< The farthest of them from the press (Manhattan length).
    QList<QPointer<QObject>> m_children; ///< Objects created since, until the QDrag is found.
    bool m_started = false; ///< Whether the application's QDrag was found.
    QPointer<const QDrag> m_drag; ///< It, while it exists.
    bool m_ran = false; ///< Whether it was deleted later, as Qt does after exec().
    bool m_dropEvent = false; ///< Whether a drop was delivered.
    QString m_droppedOn; ///< The object the drop was delivered to, if not only a window.
    QString m_droppedOnId; ///< Its id.
    Qt::DropAction m_action = Qt::IgnoreAction; ///< What the target under the pointer accepts.
    bool m_actionKnown = false; ///< Whether the drag said so.
    std::optional<DragGuard> m_guard; ///< Ends a drag that waits for the mouse; from the press.
    bool m_acted = false; ///< Whether an earlier one did.
};

/// @brief Watches a click for a drag the application starts on the press, where that would
///        freeze it (design 0146). It lasts until the reply is made.
/// @return The watch; null where a drag doesn't wait for the mouse.
std::shared_ptr<DragWatch> watchClick(const Target &target, Qt::MouseButton button)
{
    if (!dragWaitsForMouse())
        return nullptr;
    const auto watch = std::make_shared<DragWatch>();
    watch->setPress(target.pos, button, target.window);
    return watch;
}

/// @brief The line a click's reply has about a drag the application started, if it did.
QString clickedDragLine(const std::shared_ptr<DragWatch> &watch)
{
    if (!watch)
        return { };
    watch->findDrag();
    return watch->ended() ? watch->line() : QString();
}

/// @brief input_click with "release" (design 0185): lets go of a held button, at the point
///        given, moving there with it down, or where the pointer is. In the window it was
///        pressed in, as a real pointer's grab keeps it.
void mouseRelease(const ToolCall &call)
{
    const QJsonObject args = call.arguments();
    if (args.contains(QStringLiteral("count"))) {
        call.fail(QStringLiteral("count is for a click: a release lets go once"));
        return;
    }
    const auto button = parseButton(args.value(QStringLiteral("button")));
    if (!button) {
        call.fail(QStringLiteral("Unknown button"));
        return;
    }
    const PointerState &p = pointer();
    if (!heldButtons().testFlag(*button)) {
        call.finish(ToolResult::text(
                QStringLiteral("Released no button: %1 isn't held.").arg(buttonWord(*button))
                + heldLine()));
        return;
    }
    const QPointer<QWindow> w = p.window;
    QPointF pos = p.pos;
    if (args.contains(QStringLiteral("object")) || args.contains(QStringLiteral("x"))
        || args.contains(QStringLiteral("y"))) {
        QString error;
        const auto target = resolveTarget(args, &error);
        if (!target) {
            call.fail(error);
            return;
        }
        pos = w->mapFromGlobal(target->window->mapToGlobal(target->pos));
    }
    const Qt::KeyboardModifiers mods = parseModifiers(args.value(QStringLiteral("modifiers")));
    const QPointer<QWindow> modalBefore = QGuiApplication::modalWindow();
    const ChangesBefore changes = changesBefore(call, w);
    Target t;
    t.window = w;
    t.pos = pos;
    const QString hit = hitDescription(w, pos);
    QString delivery;
    {
        const DeliveryRecorder recorder(Gui::objectAt(w, pos));
        if (pos != p.pos)
            mouse(w, QEvent::MouseMove, pos, Qt::NoButton, mods);
        mouse(w, QEvent::MouseButtonRelease, pos, *button, mods);
        delivery = recorder.report();
    }
    dropModifiers(w, mods);
    const Inactive inactive = pointerInactive(w);
    finishAfterSettle(
            call,
            [verb = QStringLiteral("Released the %1 button").arg(buttonWord(*button)), t, hit,
             delivery] {
                return QStringLiteral("%1 at %2 on %3").arg(verb, pointText(t), hit) + delivery;
            },
            inactive, modalBefore, changes);
}

/// @brief The input_click tool: a click, or with "hold" a press left down (design 0185).
void mouseClick(const ToolCall &call)
{
    if (refusedDuringDrag(call))
        return;
    const QJsonObject args = call.arguments();
    const bool hold = args.value(QStringLiteral("hold")).toBool();
    if (hold && args.value(QStringLiteral("release")).toBool()) {
        call.fail(QStringLiteral("Give hold or release, not both"));
        return;
    }
    if (args.value(QStringLiteral("release")).toBool()) {
        mouseRelease(call);
        return;
    }
    if (hold && args.contains(QStringLiteral("count"))) {
        call.fail(QStringLiteral("count is for a click: a button is held once"));
        return;
    }
    QString error;
    const auto target = resolveTarget(args, &error);
    if (!target) {
        call.fail(error);
        return;
    }
    const auto button = parseButton(args.value(QStringLiteral("button")));
    if (!button) {
        call.fail(QStringLiteral("Unknown button"));
        return;
    }
    if (heldButtons().testFlag(*button)) {
        call.fail(QStringLiteral("The %1 button is held: input_click with release lets go of it")
                          .arg(buttonWord(*button)));
        return;
    }
    const QPointer<QWindow> modalBefore = QGuiApplication::modalWindow();
    const ChangesBefore changes = changesBefore(call, target->window);
    const Qt::KeyboardModifiers mods = parseModifiers(args.value(QStringLiteral("modifiers")));
    const int count = qBound(1, args.value(QStringLiteral("count")).toInt(1), 3);
    const QString hit = hitDescription(target->window, target->pos);

    const int dblInterval = QGuiApplication::styleHints()->mouseDoubleClickInterval();
    const QList<QPointer<QObject>> hoverBefore = hoverNow();
    approach(target->window, target->pos, mods, dblInterval + 1);
    const QString scrolling = movingViewNote(*target) + blockedNote(target->window);
    static const std::array<QString, 3> verbs{ QStringLiteral("Clicked"),
                                               QStringLiteral("Double-clicked"),
                                               QStringLiteral("Triple-clicked") };
    const QString verb = hold ? QStringLiteral("Held the %1 button down").arg(buttonWord(*button))
                              : verbs.at(static_cast<std::size_t>(count - 1));
    QString delivery;
    // A hold leaves the button down: a drag it starts is the agent's next move's (design 0185).
    const std::shared_ptr<DragWatch> watch = hold ? nullptr : watchClick(*target, *button);
    {
        const DeliveryRecorder recorder(target->object);
        const NestedLoopAnswer early(call, [&] {
            return QStringLiteral("%1 at %2 on %3").arg(verb, pointText(*target), hit)
                    + recorder.report();
        });
        for (int i = 0; i < count; ++i) {
            if (watch)
                watch->guard(target->window, call);
            mouse(target->window, QEvent::MouseButtonPress, target->pos, *button, mods);
            if (hold) {
                pointer().grabbed = true; // until it is let go
                break; // and left down (design 0185)
            }
            if (watch)
                watch->findDrag();
            mouse(target->window, QEvent::MouseButtonRelease, target->pos, *button, mods);
        }
        delivery = recorder.report() + missedTargetNote(recorder, *target) + scrolling;
    }
    dropModifiers(target->window, mods);
    nextTimestamp(dblInterval + 1); // never merge with the next click
    const Inactive inactive = pointerInactive(target->window);

    finishAfterSettle(
            call,
            [what = verb, t = *target, hit, delivery, hoverBefore, watch] {
                return QStringLiteral("%1 at %2 on %3").arg(what, pointText(t), hit) + delivery
                        + clickedDragLine(watch) + hoverLine(hoverBefore, t.window, t.pos);
            },
            inactive, modalBefore, changes);
}

/// @brief One step of a drag after its press.
struct DragStep
{
    /// @brief What the step does.
    enum Kind : std::uint8_t {
        Move, ///< Moves the pointer to pos.
        Hold, ///< Stays still for ms, letting the event loop run.
        Reach, ///< Finds point index, and adds the moves to it and its hold (design 0144).
        Escape, ///< Ends the application's drag with Escape, if it runs one.
        Release, ///< Releases the button where the pointer is.
    };
    Kind kind = Move; ///< What it does.
    QPointF pos; ///< Where, for a move.
    int ms = 0; ///< For a hold: how long.
    qsizetype index = 0; ///< For Reach: which point.
};

/// @brief A point a drag goes to after its press: one of `via`, or the end (design 0144).
struct DragPoint
{
    QJsonObject spec; ///< Its arguments, with the start window as "window".
    TargetKeys keys; ///< The keys that name it in spec.
    QString name; ///< "via[i]" or "the end", for a reply.
    /// Where it is, if it was found when the call started. If not, it is looked for when
    /// the drag reaches it.
    std::optional<Target> target;
    int holdMs = 0; ///< How long to stay there.
};

/// @brief A drag in progress: its steps after the press, delivered in order, once each, from
///        the tool, from inside a nested event loop one of them started, or from a hold's
///        timer.
///
/// deliverDragSteps() may be on the stack several times: a step that starts a nested loop,
/// or runs events itself, has the later steps delivered inside it. So the drag ends when the
/// outermost of them has nothing left to deliver or to wait for, whatever the loop level is
/// (the review of 1.21.0).
struct DragSteps
{
    ToolCall call; ///< The call, to see if it is cancelled.
    int frames = 0; ///< How many deliverDragSteps() are on the stack.
    std::unique_ptr<QTimer> wait; ///< Goes on with the steps after a wait; null if none.
    bool blocked = false; ///< Whether it waits for a modal window to close.
    bool stopped = false; ///< Whether the call was cancelled, and the rest dropped.
    QString notes; ///< Notes of the lookups made on the way.
    QPointer<QWindow> window; ///< Where the drag is.
    QList<DragStep> steps; ///< The steps.
    QList<DragPoint> points; ///< The points it goes to, the end last.
    int legSteps = 10; ///< Moves from one point to the next.
    QPointF at; ///< Where the last move took the pointer, in window's coordinates.
    std::optional<Target> end; ///< The end, once reached.
    QString endWindow; ///< Its window, named when it was reached: a menu closes on a drop.
    QElapsedTimer looking; ///< Since when the point being reached was looked for, if valid.
    QString missing; ///< Why the drag was cancelled: a point that never appeared.
    QString missingPoint; ///< That point's name.
    qsizetype next = 0; ///< The next step.
    Qt::MouseButton button = Qt::LeftButton; ///< The button held.
    Qt::KeyboardModifiers mods; ///< The modifiers held.
    QPointer<QWindow> modalBefore; ///< The modal window when the drag began.
    int baseLevel = 0; ///< The event-loop level the press was delivered at.
    std::shared_ptr<DragWatch> watch; ///< What the application did with the drag.
    std::unique_ptr<NestedLoopAnswer> early; ///< Answers if a nested loop holds the call.
    QStringList held; ///< A line for each hold: where, and what was under the pointer.
    std::function<void()> done; ///< Replies; called once, at the end.
    Activation activation; ///< The window made active inside Qt for the call, if it was.
    QString activated; ///< whenActive()'s line, if it moved the focus out of a dialog.
    bool finished = false; ///< Whether done was called.
};

void deliverDragSteps(const std::shared_ptr<DragSteps> &drag);

/// @brief How often a drag that waits for a modal window to close looks again, in ms.
constexpr int kModalPollMs = 50;

/// @brief Whether a modal window opened since @p drag began that blocks the drag's window:
///        Qt gives that nothing until it closes. A window-modal one blocks only the windows
///        it belongs to.
bool blockedByModal(const DragSteps &drag)
{
    const QWindow *modal = QGuiApplication::modalWindow();
    if (!modal || modal == drag.modalBefore)
        return false;
    return modal->modality() != Qt::WindowModal || inDragWindows(modal, drag.window);
}

/// @brief Goes on with @p drag after a wait. While a modal window that opened meanwhile is
///        there, it waits on, and the call is answered as from a nested loop.
void resumeDrag(const std::shared_ptr<DragSteps> &drag);

/// @brief Goes on with @p drag in @p ms, with resumeDrag(): the only wait it has.
void waitThenResume(const std::shared_ptr<DragSteps> &drag, int ms)
{
    drag->wait = std::make_unique<QTimer>();
    drag->wait->setSingleShot(true);
    drag->wait->setTimerType(Qt::PreciseTimer);
    // Keeps the drag, which owns the timer, until it fires: resumeDrag() lets go of it.
    QObject::connect(drag->wait.get(), &QTimer::timeout, drag->wait.get(),
                     [drag] { resumeDrag(drag); });
    drag->wait->start(ms);
}

void resumeDrag(const std::shared_ptr<DragSteps> &drag)
{
    if (!drag->wait)
        return;
    drag->wait->stop();
    drag->wait.release()->deleteLater(); // it may be the one that called this
    if (blockedByModal(*drag)) { // cancelled too: the release would be lost
        if (!drag->blocked)
            drag->early->resume();
        drag->blocked = true;
        waitThenResume(drag, kModalPollMs);
        return;
    }
    if (!drag->blocked)
        drag->early->resume();
    drag->blocked = false;
    deliverDragSteps(drag);
}

/// @brief The newest drag, while it lasts.
std::weak_ptr<DragSteps> &activeDrag()
{
    static std::weak_ptr<DragSteps> drag;
    return drag;
}

/// @brief Refuses @p call while an input_drag that isn't answered yet holds the button: its
///        moves and release would mix with this one's. A drag answered early waits for a
///        window that these tools must reach.
/// @return Whether it was refused.
bool refusedDuringDrag(const ToolCall &call)
{
    const auto drag = activeDrag().lock();
    if (!drag || drag->finished || drag->call.isFinished())
        return false;
    call.fail(QStringLiteral("An input_drag is holding the mouse button in %1. Wait for its "
                             "reply, then try again")
                      .arg(windowText(drag->window)));
    return true;
}

/// @brief Most time a point that isn't there when a drag reaches it is looked for, in ms
///        (design 0144).
constexpr int kLookForPointMs = 500;

/// @brief How often it is looked for meanwhile.
constexpr int kLookAgainMs = 50;

/// @brief Keeps the notes of a lookup ("matched 2 objects; used ...") until it is known to
///        count: one that is tried again later chose an object the drag doesn't use
///        (design 0145).
class HeldNotes
{
public:
    /// @brief The lookup @p look, with its notes kept.
    template <typename Look>
    auto during(Look look)
    {
        const ObjectTree::MatchNotes keep(
                [this](const QString &note, const QString &part, const QString &chosen) {
                    m_notes.append({ note, part, chosen });
                });
        return look();
    }
    /// @brief Passes the notes on: the lookup counts.
    void give() const
    {
        for (const auto &[note, part, chosen] : m_notes)
            ObjectTree::MatchNotes::report(note, part, chosen);
    }
    /// @brief The notes as lines of a reply, each starting with a line break: for a lookup
    ///        from a timer, when the tool's handler, and the sink for its notes, are gone.
    QString lines() const
    {
        QString all;
        for (const auto &[note, part, chosen] : m_notes)
            all += QLatin1Char('\n') + note;
        return all;
    }

private:
    QList<std::tuple<QString, QString, QString>> m_notes; ///< Each note, its part and choice.
};

/// @brief Finds @p point now: in the drag's window, or one of its menus, popups or dialogs.
/// @param elsewhere Set if it was found in another window.
std::optional<Target> findDragPoint(const DragPoint &point, const QWindow *window, QString *error,
                                    bool *elsewhere = nullptr)
{
    auto target = resolveTarget(point.spec, error, point.keys);
    if (target && !inDragWindows(target->window, window)) {
        *error = QStringLiteral("%1 is in another window than the start").arg(point.name);
        if (elsewhere)
            *elsewhere = true;
        return std::nullopt;
    }
    return target;
}

/// @brief Finds @p point when the call starts, if it can be; one that isn't there yet may
///        come @p later, and is looked for when the drag reaches it.
/// @return Whether it is valid (@p error set otherwise).
bool findDragPointFirst(DragPoint *point, const QWindow *window, bool later, bool isEnd,
                        QString *error)
{
    QString why;
    bool elsewhere = false;
    HeldNotes notes;
    point->target = notes.during([&] { return findDragPoint(*point, window, &why, &elsewhere); });
    if (point->target) {
        // One in a popup is found again when the drag reaches it, with its notes then.
        if (point->target->window == window)
            notes.give();
        return true;
    }
    if (later && !elsewhere)
        return true;
    notes.give();
    if (elsewhere) {
        *error = isEnd ? QStringLiteral("Start and end are in different windows") : why;
    } else {
        *error = isEnd ? why : QStringLiteral("%1: %2").arg(point->name, why);
    }
    return false;
}

/// @brief The points a drag goes to after its press, the end last (design 0144). Each is
///        found now, if it can be; one named by an object that isn't there yet, after a
///        hold, is looked for when the drag reaches it, as a menu the hold opens.
/// @return Whether all are valid (@p error set otherwise).
bool resolveDragPoints(const QJsonObject &args, const QWindow *window, QList<DragPoint> *points,
                       QString *error)
{
    const QJsonValue value = args.value(QStringLiteral("via"));
    const QJsonArray via = value.toArray();
    if (!value.isUndefined() && !value.isNull()
        && (!value.isArray() || via.size() > kMaxViaPoints)) {
        *error = QStringLiteral("'via' must be a list of at most %1 points").arg(kMaxViaPoints);
        return false;
    }
    for (qsizetype i = 0; i < via.size(); ++i) {
        DragPoint point;
        point.spec = via.at(i).toObject();
        point.name = QStringLiteral("via[%1]").arg(i);
        point.holdMs = qBound(0, point.spec.value(QStringLiteral("holdMs")).toInt(0), kMaxHoldMs);
        points->append(point);
    }
    DragPoint end;
    end.spec = args;
    end.keys = { QStringLiteral("toObject"), QStringLiteral("toX"), QStringLiteral("toY") };
    end.name = QStringLiteral("the end");
    points->append(end);

    const QString windowId = ObjectTree::idFor(window);
    bool heldBefore = false;
    qsizetype i = 0;
    for (DragPoint &point : *points) {
        const bool isEnd = ++i == points->size();
        point.spec.insert(QStringLiteral("window"), windowId);
        const bool later = heldBefore && point.spec.contains(point.keys.object);
        if (!findDragPointFirst(&point, window, later, isEnd, error))
            return false;
        heldBefore = heldBefore || point.holdMs > 0;
    }
    return true;
}

/// @brief The moves from @p from to @p to, in @p steps, after @p from.
void appendMoves(QList<DragStep> *out, QPointF from, QPointF to, int steps)
{
    for (int i = 1; i <= steps; ++i)
        out->append({ DragStep::Move, from + (to - from) * (static_cast<double>(i) / steps), 0 });
}

/// @brief The menus, popups and dialogs of @p window open now, named, for a reply.
QStringList dragWindowsOpen(const QWindow *window)
{
    QStringList open;
    const auto windows = Gui::visibleWindows();
    for (QWindow *w : windows) {
        if (w != window && inDragWindows(w, window))
            open << windowText(w);
    }
    return open;
}

/// @brief Drops the rest of @p drag's steps, for Escape, if the application runs a drag, and
///        the release where the pointer is: nothing is dropped where it wasn't meant to be.
void endDragHere(DragSteps *drag)
{
    drag->steps.resize(drag->next);
    drag->steps.append({ DragStep::Escape, { }, 0, 0 });
    drag->steps.append({ DragStep::Release, { }, 0, 0 });
}

/// @brief Cancels @p drag: @p point wasn't there when the drag reached it (design 0144).
void cancelDrag(DragSteps *drag, const DragPoint &point, const QString &error)
{
    const QStringList open = dragWindowsOpen(drag->window);
    drag->missing = QStringLiteral("\nCancelled: %1 wasn't found within %2 ms of reaching it: %3. ")
                            .arg(point.name)
                            .arg(kLookForPointMs)
                            .arg(error)
            + (open.isEmpty() ? QStringLiteral("No menu, popup or dialog of the window was open.")
                              : QStringLiteral("Open then: %1.").arg(open.join(u", ")));
    drag->missingPoint = point.name;
    endDragHere(drag);
}

/// @brief Finds the point of @p drag's Reach step @p index, and puts the moves to it and its
///        hold next (design 0144). One that isn't there is looked for again, for
///        kLookForPointMs, and then the drag is cancelled.
void reachPoint(const std::shared_ptr<DragSteps> &drag, qsizetype index)
{
    const DragPoint &point = drag->points.at(index);
    QString error;
    std::optional<Target> target = point.target;
    // One in a popup is found again: the popup may have moved, or closed.
    HeldNotes notes;
    if (!target || target->window != drag->window)
        target = notes.during([&] { return findDragPoint(point, drag->window, &error); });
    if (!target) {
        if (!drag->looking.isValid())
            drag->looking.start();
        if (drag->looking.elapsed() < kLookForPointMs) {
            --drag->next; // this step again
            drag->early->pause();
            waitThenResume(drag, kLookAgainMs);
            return;
        }
        drag->looking.invalidate();
        drag->notes += notes.lines();
        cancelDrag(drag.get(), point, error);
        return;
    }
    drag->looking.invalidate();
    drag->notes += notes.lines();
    // The events go to the drag's window, as a platform sends them while a button is held.
    const QPointF pos = target->window == drag->window
            ? target->pos
            : drag->window->mapFromGlobal(target->window->mapToGlobal(target->pos));
    QList<DragStep> leg;
    appendMoves(&leg, drag->at, pos, drag->legSteps);
    if (point.holdMs > 0) {
        leg.append({ DragStep::Hold, pos, point.holdMs });
        drag->held
                << QStringLiteral("\nHeld %1 ms at %2").arg(point.holdMs).arg(pointText(*target));
    }
    if (index == drag->points.size() - 1) {
        drag->end = target;
        drag->endWindow = windowText(target->window);
    }
    drag->steps = drag->steps.mid(0, drag->next) + leg + drag->steps.mid(drag->next);
}

/// @brief Presses and releases Escape in @p window: a running QDrag ends without a drop.
void pressEscape(const QPointer<QWindow> &window)
{
    const Injecting injecting;
    qt_handleKeyEvent(window, QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier, { }, false, 1);
    if (window) {
        qt_handleKeyEvent(window, QEvent::KeyRelease, Qt::Key_Escape, Qt::NoModifier, { }, false,
                          1);
    }
}

/// @brief Counts a deliverDragSteps() on the stack.
class DragFrame
{
public:
    /// @brief One more for @p drag.
    explicit DragFrame(DragSteps &drag) : m_drag(drag) { ++m_drag.frames; }
    /// @brief One less.
    ~DragFrame() { --m_drag.frames; }
    Q_DISABLE_COPY_MOVE(DragFrame)

private:
    DragSteps &m_drag; ///< The drag; the function that has this keeps it.
};

/// @brief Delivers a move or the release of @p drag.
///
/// If the application starts a drag (QDrag::exec()), this doesn't return until the release,
/// which is a later step: so a timer goes on with the steps from inside its loop (the review
/// of 1.15.0). Not while a modal window opened since the drag began is there: it looks again
/// until that closes.
void deliverPointerStep(const std::shared_ptr<DragSteps> &drag, const DragStep &step)
{
    QTimer inLoop;
    QObject::connect(&inLoop, &QTimer::timeout, &inLoop, [drag, &inLoop] {
        if (blockedByModal(*drag))
            return;
        inLoop.stop();
        // A wait set from inside this step goes on by itself.
        if (!drag->wait)
            deliverDragSteps(drag);
    });
    inLoop.start(kDragLoopMs);
    // The answer from a nested loop is for a drag that gets no further: count from this step.
    drag->early->resume();
    drag->watch->guard(drag->window, drag->call);
    if (step.kind == DragStep::Move) {
        drag->at = step.pos;
        drag->watch->delivering(QEvent::MouseMove);
        mouse(drag->window, QEvent::MouseMove, step.pos, Qt::NoButton, drag->mods, 16);
    } else {
        drag->early->lastDelivered();
        drag->watch->delivering(QEvent::MouseButtonRelease);
        mouse(drag->window, QEvent::MouseButtonRelease, drag->at, drag->button, drag->mods);
    }
    drag->watch->findDrag();
}

/// @brief Ends the application's drag with Escape, if @p drag is in its loop.
///        A timer goes on after it, so that the loop can end first.
void escapeDrag(const std::shared_ptr<DragSteps> &drag)
{
    drag->watch->findDrag();
    if (!drag->watch->started() || loopLevel() <= drag->baseLevel)
        return;
    if (!drag->missing.isEmpty()) {
        drag->missing +=
                QStringLiteral(" Pressed Escape to end the application's drag without a drop.");
    }
    drag->early->pause();
    waitThenResume(drag, kDragLoopMs);
    pressEscape(drag->window);
}

/// @brief Delivers the steps of @p drag not delivered yet, until one has to wait: a hold, a
///        point that isn't there yet, or Escape. A timer goes on after it (design 0134).
void deliverDragSteps(const std::shared_ptr<DragSteps> &drag)
{
    const DragFrame frame(*drag);
    // A step below may return with a wait set from inside it: that wait goes on by itself.
    while (!drag->wait && drag->next < drag->steps.size()) {
        if (!drag->stopped && drag->call.isCancelled()) {
            drag->stopped = true;
            endDragHere(drag.get());
        }
        // A step may have opened one with open(), or a call been cancelled under one: Qt
        // would drop what is sent now, the release too.
        const DragStep::Kind kind = drag->steps.at(drag->next).kind;
        if ((kind == DragStep::Move || kind == DragStep::Release) && blockedByModal(*drag)) {
            drag->blocked = true;
            waitThenResume(drag, kModalPollMs);
            break;
        }
        const DragStep step = drag->steps.at(drag->next++);
        switch (step.kind) {
        case DragStep::Hold:
            drag->early->pause();
            waitThenResume(drag, step.ms);
            break;
        case DragStep::Reach:
            reachPoint(drag, step.index);
            break;
        case DragStep::Escape:
            escapeDrag(drag);
            break;
        case DragStep::Move:
        case DragStep::Release:
            deliverPointerStep(drag, step);
            break;
        }
    }
    if (!drag->finished && !drag->wait && drag->frames == 1) {
        drag->finished = true;
        drag->done();
    }
}

/// @brief Where a drag ended, for its reply (design 0144).
struct DragEnd
{
    Target where; ///< Its end, or where it was cancelled.
    QString window; ///< Where's window, named when the drag reached it: a menu closes on a drop.
    Target over; ///< The pointer in the drag's window, where what is under it is read if
    ///< where's window closed.
    QString missing; ///< Why it was cancelled, if it was.
};

/// @brief Where @p drag ended.
DragEnd dragEnd(const DragSteps &drag)
{
    DragEnd end;
    end.missing = drag.missing;
    end.over.window = drag.window;
    end.over.pos = drag.at;
    if (drag.end && drag.missing.isEmpty()) {
        end.where = *drag.end;
        end.window = drag.endWindow;
    } else {
        end.where = end.over;
        end.window = windowText(drag.window);
    }
    return end;
}

/// @brief The first line of a drag's reply: from @p from to @p end, and what is under the
///        pointer now. @p carried: whether the drag was carried to the end.
QString dragHead(const Target &from, const DragEnd &end, bool carried)
{
    const Target &b = end.where;
    const Target &now = b.window ? b : end.over;
    const QString head = carried
            ? QStringLiteral("Dragged from (%1, %2) to (%3, %4) in %5; now over %6")
            : QStringLiteral("Pressed at (%1, %2) and released at (%3, %4) in %5, over %6");
    return head.arg(from.pos.x())
            .arg(from.pos.y())
            .arg(b.pos.x())
            .arg(b.pos.y())
            .arg(b.window ? windowText(b.window) : end.window + QStringLiteral(" (closed since)"),
                 hitDescription(now.window, now.pos));
}

/// @brief Delivers @p drag, once its window is active (design 0141).
void startDrag(const ToolCall &call, const std::shared_ptr<DragSteps> &drag, const Target &from,
               Qt::MouseButton button);

/// @brief The input_drag tool.
void mouseDrag(const ToolCall &call)
{
    if (refusedDuringDrag(call))
        return;
    const QJsonObject args = call.arguments();
    QString error;
    const auto from = resolveTarget(args, &error);
    if (!from) {
        call.fail(error);
        return;
    }
    QList<DragPoint> points;
    if (!resolveDragPoints(args, from->window, &points, &error)) {
        call.fail(error);
        return;
    }
    const auto button = parseButton(args.value(QStringLiteral("button")));
    if (!button) {
        call.fail(QStringLiteral("Unknown button"));
        return;
    }
    if (heldButtons().testFlag(*button)) {
        call.fail(QStringLiteral("The %1 button is held: input_click with release lets go of it")
                          .arg(buttonWord(*button)));
        return;
    }
    const Qt::KeyboardModifiers mods = parseModifiers(args.value(QStringLiteral("modifiers")));
    const int steps = qBound(1, args.value(QStringLiteral("steps")).toInt(10), 200);

    const QPointer<QWindow> w = from->window;
    const auto drag = std::make_shared<DragSteps>();
    drag->window = w;
    drag->button = *button;
    drag->mods = mods;
    drag->call = call;
    drag->modalBefore = QGuiApplication::modalWindow();
    drag->watch = std::make_shared<DragWatch>();
    drag->points = points;
    drag->legSteps = steps;
    drag->at = from->pos;
    // Each point is found when the drag reaches it, if it wasn't at the start (design 0144).
    for (qsizetype i = 0; i < points.size(); ++i)
        drag->steps.append({ DragStep::Reach, { }, 0, i });
    drag->steps.append({ DragStep::Release, { }, 0, 0 });

    // A person's press activates the window first: a QDrag parented to
    // QApplication::activeWindow() needs one (design 0141).
    whenActive(call, w,
               [call, drag, from = *from, button = *button](const Activation &activation,
                                                            const QString &activated) {
                   drag->activation = activation;
                   drag->activated = activated;
                   startDrag(call, drag, from, button);
               });
}

/// @brief Fails @p call if @p drag can't begin after the wait for its window's activation:
///        the window closed, another drag began, or a modal window opened.
/// @return Whether it failed.
bool cannotPress(const ToolCall &call, const DragSteps &drag)
{
    if (!drag.window) {
        call.fail(QStringLiteral("The window closed before the drag began"));
        return true;
    }
    if (refusedDuringDrag(call))
        return true;
    if (blockedByModal(drag)) {
        // Activating the window may open one, as "the file changed on disk" does.
        call.fail(QStringLiteral("A modal window opened before the drag began: %1. Nothing was "
                                 "pressed")
                          .arg(Gui::describeWindow(QGuiApplication::modalWindow())));
        return true;
    }
    return false;
}

void startDrag(const ToolCall &call, const std::shared_ptr<DragSteps> &drag, const Target &from,
               Qt::MouseButton button)
{
    const QPointer<QWindow> w = drag->window;
    if (cannotPress(call, *drag)) {
        if (drag->activation)
            drag->activation->release();
        return;
    }
    // Here, not when the tool was called: the wait for the activation may run in another loop.
    drag->baseLevel = loopLevel();
    activeDrag() = drag;
    // While it holds, a cancelled call ends it at once.
    call.onCancelled([weak = std::weak_ptr<DragSteps>(drag)] {
        if (const auto cancelled = weak.lock())
            resumeDrag(cancelled);
    });
    const Qt::KeyboardModifiers mods = drag->mods;
    const ChangesBefore changes = changesBefore(call, from.window);
    const int dblInterval = QGuiApplication::styleHints()->mouseDoubleClickInterval();
    const QList<QPointer<QObject>> hoverBefore = hoverNow();
    const auto delivery = std::make_shared<QString>();
    mouse(w, QEvent::MouseMove, from.pos, Qt::NoButton, mods, dblInterval + 1);
    // A drag the application starts (QDrag::exec()) runs a loop of its own.
    DragSteps *d = drag.get(); // the answer lives in it
    const DragPoint &last = drag->points.last();
    const QString toText = last.target
            ? QStringLiteral("(%1, %2)").arg(last.target->pos.x()).arg(last.target->pos.y())
            : last.spec.value(last.keys.object).toString();
    drag->early = std::make_unique<NestedLoopAnswer>(call, [d, from, toText, delivery] {
        return QStringLiteral("Pressed at %1 to drag to %2").arg(pointText(from), toText)
                + *delivery + d->held.join(QString()) + d->missing + d->watch->line() + d->notes;
    });
    drag->done = [call, d, from, delivery, hoverBefore, changes, dblInterval] {
        dropModifiers(d->window, d->mods);
        nextTimestamp(dblInterval + 1);
        // Read after the settle time: Qt deletes a QDrag it ignored later (DragWatch).
        const std::shared_ptr<DragWatch> watch = std::move(d->watch);
        const QString held = d->held.join(QString());
        const Activation activation = std::move(d->activation);
        Inactive inactive = activation ? insideQtNote(call, d->window) : pointerInactive(d->window);
        inactive.text += d->activated;
        const QPointer<QWindow> modalBefore = d->modalBefore;
        d->early.reset();
        if (call.isFinished()) {
            // Answered while a nested loop ran: finishAfterSettle() won't release it.
            if (activation)
                activation->release();
            return;
        }
        const DragEnd end = dragEnd(*d);
        const QString missingPoint = d->missingPoint;
        const QString notes = d->notes;
        finishAfterSettle(
                call,
                [a = from, end, delivery, watch, held, notes, hoverBefore, activation] {
                    const Target &now = end.where.window ? end.where : end.over;
                    watch->findDrag();
                    const bool carried = end.missing.isEmpty() && !watch->ended();
                    const QString reply = dragHead(a, end, carried) + *delivery + held + end.missing
                            + watch->line() + hoverLine(hoverBefore, now.window, now.pos) + notes;
                    if (activation)
                        activation->release();
                    return reply;
                },
                inactive, modalBefore, changes,
                [watch, missingPoint] {
                    QJsonObject fields = watch->fields();
                    if (!missingPoint.isEmpty())
                        fields.insert(QStringLiteral("missing"), missingPoint);
                    return QJsonObject{ { QStringLiteral("drag"), fields } };
                },
                [watch, cancelled = !end.missing.isEmpty()] {
                    return cancelled || watch->ended();
                });
    };
    {
        const DeliveryRecorder recorder(from.object);
        drag->watch->setPress(from.pos, button, w);
        drag->watch->guard(w, call);
        drag->watch->delivering(QEvent::MouseButtonPress);
        mouse(w, QEvent::MouseButtonPress, from.pos, button, mods);
        *delivery = recorder.report() + missedTargetNote(recorder, from);
    }
    deliverDragSteps(drag);
}

/// @brief Reads a wheel delta argument (in notches) as an angle delta.
/// @return The angle, or std::nullopt if it exceeds kMaxScrollNotches (@p error set).
std::optional<int> wheelAngle(const QJsonObject &args, const QString &key, QString *error)
{
    const double notches = args.value(key).toDouble();
    if (!std::isfinite(notches) || std::abs(notches) > kMaxScrollNotches) {
        *error = QStringLiteral("'%1' must be between -%2 and %2 notches")
                         .arg(key)
                         .arg(kMaxScrollNotches);
        return std::nullopt;
    }
    return qRound(-notches * kAnglePerNotch);
}

/// @brief The input_scroll tool.
void mouseScroll(const ToolCall &call)
{
    if (refusedDuringDrag(call))
        return;
    const QJsonObject args = call.arguments();
    QString error;
    const auto target = resolveTarget(args, &error);
    const auto dx = wheelAngle(args, QStringLiteral("deltaX"), &error);
    const auto dy = wheelAngle(args, QStringLiteral("deltaY"), &error);
    if (!target || !dx || !dy) {
        call.fail(error);
        return;
    }
    const QPoint angle(*dx, *dy);
    if (angle.isNull()) {
        call.fail(QStringLiteral("Give a non-zero deltaX or deltaY"));
        return;
    }
    const Qt::KeyboardModifiers mods = parseModifiers(args.value(QStringLiteral("modifiers")));
    QWindow *w = target->window;
    const QPointer<QWindow> modalBefore = QGuiApplication::modalWindow();
    const ChangesBefore changes = changesBefore(call, w);
    const QList<QPointer<QObject>> hoverBefore = hoverNow();
    mouse(w, QEvent::MouseMove, target->pos, Qt::NoButton, mods);
    const QString blocked = blockedNote(w);
    const QList<ScrollPosition> positions = scrollPositions(w);
    QString delivery;
    {
        deliverQueuedInput(); // not inside the mark below
        const DeliveryRecorder recorder(target->object);
        DeliveryRecorder::mark(QEvent::Wheel);
        const Injecting injecting; // a recording leaves it out
        // Without Qt's path, the check Qt would make: a window a modal window blocks gets
        // nothing.
        if (!wheelThroughQt(w, target->pos, angle, mods) && blocked.isEmpty()) {
            QWheelEvent ev(target->pos, w->mapToGlobal(target->pos), QPoint(), angle,
                           pointer().buttons, mods | heldModifiers(w), Qt::NoScrollPhase, false,
                           Qt::MouseEventSynthesizedByApplication);
            ev.setTimestamp(static_cast<quint64>(nextTimestamp()));
            QCoreApplication::sendEvent(w, &ev);
        }
        delivery = recorder.report() + missedTargetNote(recorder, *target) + blocked;
    }
    dropModifiers(target->window, mods);
    const Inactive inactive = pointerInactive(w);
    finishAfterSettle(
            call,
            [t = *target, angle, delivery, hoverBefore, positions] {
                return QStringLiteral("Scrolled (%1, %2) notches at %3 over %4")
                               .arg(-angle.x() / static_cast<double>(kAnglePerNotch))
                               .arg(-angle.y() / static_cast<double>(kAnglePerNotch))
                               .arg(pointText(t), hitDescription(t.window, t.pos))
                        + delivery + scrollChanges(positions).first
                        + hoverLine(hoverBefore, t.window, t.pos);
            },
            inactive, modalBefore, changes,
            [positions] {
                return QJsonObject{ { QStringLiteral("scrolled"),
                                      scrollChanges(positions).second } };
            });
}

// --- registration ------------------------------------------------------------

/// @brief Registers the four mouse tools.
void installMouseTools(Server &server)
{
    addTool(server, "input_click", "Click",
            QStringLiteral("Click at a window coordinate or an object, or hold or release a "
                           "button."),
            pointerSchema({
                    { QStringLiteral("button"),
                      Schema::enumProperty({ QStringLiteral("left"), QStringLiteral("right"),
                                             QStringLiteral("middle"), QStringLiteral("back"),
                                             QStringLiteral("forward") },
                                           QStringLiteral("Mouse button.")) },
                    { QStringLiteral("count"),
                      Schema::property(JsonType::Integer,
                                       QStringLiteral("2 double, 3 triple-click.")) },
                    { QStringLiteral("hold"), Schema::property(JsonType::Boolean, { }) },
                    { QStringLiteral("release"),
                      Schema::property(JsonType::Boolean,
                                       QStringLiteral("Without a point, where it is.")) },
            }),
            mouseClick);
    addTool(server, "input_move", "Move pointer",
            QStringLiteral("Move the pointer (hover) to a window coordinate or an object."),
            pointerSchema({ }), mouseMove);
    addTool(server, "input_drag", "Drag",
            QStringLiteral("Press, move, release: sliders, splitters, selections. A "
                           "QDrag the application starts is dropped at the end, except on "
                           "Windows and macOS."),
            pointerSchema({
                    { QStringLiteral("toObject"),
                      Schema::property(JsonType::String, QStringLiteral("End spec.")) },
                    { QStringLiteral("toX"),
                      Schema::property(JsonType::Number,
                                       QStringLiteral("End X in 'toObject' or window.")) },
                    { QStringLiteral("toY"),
                      Schema::property(JsonType::Number, QStringLiteral("End Y, likewise.")) },
                    { QStringLiteral("button"),
                      Schema::enumProperty({ QStringLiteral("left"), QStringLiteral("right"),
                                             QStringLiteral("middle") },
                                           QStringLiteral("Button.")) },
                    { QStringLiteral("steps"),
                      Schema::property(JsonType::Integer, QStringLiteral("Moves per leg.")) },
                    { QStringLiteral("via"),
                      Schema::arrayProperty(
                              { },
                              QStringLiteral("Up to 10 points on the way: {object} or {x, y}, "
                                             "holdMs to stay; after one, also in a menu it "
                                             "opens.")) },
            }),
            mouseDrag);
    addTool(server, "input_scroll", "Scroll",
            QStringLiteral("Turn the mouse wheel over a window coordinate or an object: a "
                           "Qt event with the modifiers set, not through the platform."),
            pointerSchema({
                    { QStringLiteral("deltaY"),
                      Schema::property(JsonType::Number,
                                       QStringLiteral("Notches; positive scrolls down.")) },
                    { QStringLiteral("deltaX"),
                      Schema::property(JsonType::Number,
                                       QStringLiteral("Notches; positive scrolls right.")) },
            }),
            mouseScroll);
}

} // namespace

bool Input::isWithin(const QObject *o, const QObject *ancestor)
{
    for (int depth = 0; o && depth < 1000; ++depth) {
        if (o == ancestor)
            return true;
        const QObject *visual = o->property("parent").value<QObject *>();
        o = visual ? visual : o->parent();
    }
    return false;
}

QJsonObject Input::keyboardSchema(const QString &main, const QJsonObject &mainProperty,
                                  const QJsonObject &extra, bool mainOptional)
{
    QJsonObject props{
        { main, mainProperty },
        { QStringLiteral("window"), Schema::property(JsonType::String, QStringLiteral("Window.")) },
        { QStringLiteral("object"),
          Schema::property(JsonType::String, QStringLiteral("Object spec to focus first.")) },
        { QStringLiteral("settleMs"), settleProperty() },
    };
    for (auto it = extra.begin(); it != extra.end(); ++it)
        props.insert(it.key(), it.value());
    return Schema::object(props, mainOptional ? QStringList() : QStringList{ main });
}

ChangesBefore Input::changesBefore(const ToolCall &call, QWindow *w)
{
    ChangesBefore before;
    before.events = Detail::InputEvents::record(call);
    before.windows = visibleWindows();
    if (QObject *root = w ? Gui::objectForWindow(w) : nullptr)
        before.state = Detail::InputChanges::record({ root }, QStringLiteral("the window"));
    return before;
}

namespace {

/// @brief The keys held down in each window (design 0163); a window that is gone is
///        forgotten, with its keys.
QList<std::pair<QPointer<QWindow>, QList<HeldKey>>> &heldByWindow()
{
    static QList<std::pair<QPointer<QWindow>, QList<HeldKey>>> held;
    held.removeIf([](const auto &entry) { return entry.first.isNull(); });
    return held;
}

/// @brief The modifier of the modifier key @p key; none for another key.
Qt::KeyboardModifier modifierOf(int key)
{
    switch (key) {
    case Qt::Key_Shift:
        return Qt::ShiftModifier;
    case Qt::Key_Control:
        return Qt::ControlModifier;
    case Qt::Key_Alt:
        return Qt::AltModifier;
    case Qt::Key_Meta:
        return Qt::MetaModifier;
    default:
        return Qt::NoModifier;
    }
}

} // namespace

QList<HeldKey> Input::heldKeys(const QWindow *window)
{
    for (const auto &[w, keys] : std::as_const(heldByWindow())) {
        if (w == window)
            return keys;
    }
    return { };
}

void Input::setHeldKeys(QWindow *window, const QList<HeldKey> &keys)
{
    auto &held = heldByWindow();
    held.removeIf([window](const auto &entry) { return entry.first == window; });
    if (window && !keys.isEmpty())
        held.append({ QPointer<QWindow>(window), keys });
}

QList<QPointer<QWindow>> Input::windowsWithHeldKeys()
{
    QList<QPointer<QWindow>> windows;
    for (const auto &entry : std::as_const(heldByWindow()))
        windows << entry.first;
    return windows;
}

Qt::KeyboardModifiers Input::heldModifiers(const QWindow *window)
{
    Qt::KeyboardModifiers mods;
    for (const HeldKey &k : heldKeys(window))
        mods |= modifierOf(k.key);
    return mods;
}

QString Input::heldLine()
{
    QStringList parts;
    const auto &held = heldByWindow();
    for (const auto &[w, keys] : held) {
        QStringList names;
        for (const HeldKey &k : keys)
            names << k.name;
        parts << (held.size() == 1 ? names.join(QStringLiteral(", "))
                                   : QStringLiteral("%1 in %2")
                                             .arg(names.join(QStringLiteral(", ")), windowText(w)));
    }
    QString line;
    if (!parts.isEmpty()) {
        line = QStringLiteral("\nKeys still held: %1 (input_keys with release lets go).")
                       .arg(parts.join(QStringLiteral("; ")));
    }
    if (const Qt::MouseButtons buttons = heldButtons(); buttons != Qt::NoButton) {
        line += QStringLiteral("\nButtons still held: %1 (input_click with release lets go).")
                        .arg(buttonWords(buttons));
    }
    return line;
}

QJsonObject Input::waitingFor(QWindow *window)
{
    // The id the tree and window_list give the window (design 0056), as describeWindow().
    return { { QStringLiteral("window"), ObjectTree::idFor(Gui::objectForWindow(window)) },
             { QStringLiteral("title"), window->title() } };
}

QString Input::windowText(QWindow *w)
{
    return w ? Gui::describeWindow(w) : QStringLiteral("(window closed)");
}

void Input::finishAfterSettle(const ToolCall &call, std::function<QString()> summary,
                              const Inactive &inactive, const QPointer<QWindow> &modalBefore,
                              const ChangesBefore &changes, std::function<QJsonObject()> fields,
                              std::function<bool()> failed)
{
    if (call.isFinished())
        return; // answered while a nested event loop ran (NestedLoopAnswer), or cancelled
    // Every input tool's reply says which keys are still held (design 0163).
    summary = [summary = std::move(summary)] { return summary() + heldLine(); };
    fields = [fields = std::move(fields)] {
        QJsonObject all = fields ? fields() : QJsonObject();
        QJsonArray held;
        for (const QPointer<QWindow> &w : windowsWithHeldKeys()) {
            for (const HeldKey &k : heldKeys(w))
                held.append(k.name);
        }
        if (!held.isEmpty())
            all.insert(QStringLiteral("held"), held);
        if (const Qt::MouseButtons buttons = heldButtons(); buttons != Qt::NoButton) {
            all.insert(
                    QStringLiteral("heldButtons"),
                    QJsonArray::fromStringList(buttonWords(buttons).split(QStringLiteral(", "))));
        }
        return all;
    };
    const int settle = qBound(
            0, call.arguments().value(QStringLiteral("settleMs")).toInt(kDefaultSettleMs), 10000);
    const int maxWait = settle == 0 ? 0 : kMaxScrollWaitMs;
    if (settle == 0) {
        QElapsedTimer waited;
        waited.start();
        finishWhenStill(call, summary, waited, maxWait, inactive, modalBefore, changes, fields,
                        failed);
        return;
    }
    QTimer::singleShot(settle, call.context(),
                       [call, summary = std::move(summary), maxWait, inactive, modalBefore, changes,
                        fields = std::move(fields), failed = std::move(failed)] {
                           QElapsedTimer waited;
                           waited.start();
                           finishWhenStill(call, summary, waited, maxWait, inactive, modalBefore,
                                           changes, fields, failed);
                       });
}

std::pair<QString, QJsonObject> Input::nestedLoopHolder(bool allDelivered)
{
    QWindow *holder = QGuiApplication::modalWindow();
    QString what = QStringLiteral("A modal window opened and is waiting for an answer");
    if (!holder) {
        // The newest popup: one opened from inside another's loop holds the innermost.
        const QWindowList windows = QGuiApplication::topLevelWindows();
        for (auto it = windows.crbegin(); it != windows.crend(); ++it) {
            if ((*it)->isVisible() && (*it)->type() == Qt::Popup) {
                holder = *it;
                what = QStringLiteral("A popup opened and holds the event loop");
                break;
            }
        }
    }
    if (!holder) {
        return { allDelivered ? QStringLiteral("\nThe application runs a nested event loop (a "
                                               "dialog's, a menu's or a drag's); all this "
                                               "call's events were delivered.")
                              : QStringLiteral("\nThe application runs a nested event loop (a "
                                               "dialog's, a menu's or a drag's); the rest of "
                                               "this call's events are delivered when it ends."),
                 { } };
    }
    return { QStringLiteral("\n%1: %2. Its controls are reachable with the input tools%3")
                     .arg(what, Gui::describeWindow(holder),
                          allDelivered ? QStringLiteral("; all this call's events were "
                                                        "delivered.")
                                       : QStringLiteral("; the rest of this call's events are "
                                                        "delivered when it closes.")),
             waitingFor(holder) };
}

NestedLoopAnswer::NestedLoopAnswer(const ToolCall &call, std::function<QString()> soFar)
    : m_call(call), m_soFar(std::move(soFar))
{
    const int settle = qBound(
            0, call.arguments().value(QStringLiteral("settleMs")).toInt(kDefaultSettleMs), 10000);
    m_timer.setSingleShot(true);
    QObject::connect(&m_timer, &QTimer::timeout, &m_timer, [this] { answer(); });
    m_timer.start(qMax(settle, kDefaultSettleMs));
}

NestedLoopAnswer::~NestedLoopAnswer()
{
    m_timer.stop();
}

void NestedLoopAnswer::pause()
{
    m_timer.stop();
}

void NestedLoopAnswer::resume()
{
    m_timer.start();
}

void NestedLoopAnswer::answer()
{
    if (m_call.isFinished())
        return;
    const auto [line, window] = nestedLoopHolder(m_allDelivered);
    m_call.finish(ToolResult::structured({ { QStringLiteral("waiting"), window } })
                          .setMessage(m_soFar() + line));
}

bool Input::applicationInBackground()
{
    return !QGuiApplication::focusWindow()
            || QGuiApplication::applicationState() != Qt::ApplicationActive;
}

namespace {

/// @brief Most sessions remembered as told the full inactive-window note.
constexpr qsizetype kMaxToldSessions = 1000;

/// @brief The sessions told the full note since their window was last active (design 0078).
QSet<QString> &toldSessions()
{
    static QSet<QString> told;
    return told;
}

} // namespace

QString Input::outsideWindow(QWindow *window, const QPointF &pos)
{
    const QPoint onScreen = window->mapToGlobal(QPoint(0, 0));
    return QStringLiteral("Point (%1, %2) is outside %3 (size %4x%5). Points are in window "
                          "coordinates; the window is at (%6, %7) on the screen: for a screen "
                          "point, subtract that.")
            .arg(pos.x())
            .arg(pos.y())
            .arg(Gui::describeWindow(window))
            .arg(window->width())
            .arg(window->height())
            .arg(onScreen.x())
            .arg(onScreen.y());
}

Inactive Input::pointerInactive(const QWindow *w)
{
    if (!w || w->isActive())
        return { };
    return { { }, { { QStringLiteral("windowActive"), false } } };
}

Inactive Input::inactiveNote(const ToolCall &call, QWindow *w, const QString &specific,
                             const QJsonObject &fields)
{
    QSet<QString> &told = toldSessions();
    if (!w || w->isActive()) {
        told.remove(call.sessionId()); // active again: the next inactive input says it in full
        return { };
    }
    QJsonObject structured = fields;
    structured.insert(QStringLiteral("windowActive"), false);
    if (told.contains(call.sessionId()) && specific.isEmpty())
        return { QStringLiteral("\n(Window inactive.)"), structured };
    if (told.size() >= kMaxToldSessions)
        told.clear(); // a long-lived server's ended sessions; the worst is a full note again
    // A call without a session (2026-07-28 over HTTP) can't be told apart from another
    // client's: each gets the full note.
    if (!call.sessionId().isEmpty())
        told.insert(call.sessionId());
    const QString why = applicationInBackground()
            ? QStringLiteral("the application is in the background")
            : QStringLiteral("another of its windows is");
    QString text =
            QStringLiteral("\nNote: %1 wasn't active (%2).").arg(Gui::describeWindow(w), why);
    if (!specific.isEmpty())
        text += u' ' + specific;
    text += QStringLiteral(" Keyboard focus and the text caret may differ from real use; pointer "
                           "events were delivered as usual. To act as with an active window, "
                           "ask the user to click the window once, or hand it over with "
                           "app_handover.");
    return { text, structured };
}

namespace {

/// @brief QWindowSystemInterface::handleFocusWindowChanged<SynchronousDelivery>: how a
///        platform plugin tells Qt which window is active (design 0079).
using FocusWindowChanged = void (*)(QWindow *window, Qt::FocusReason reason);

/// @brief Finds Qt's function by its symbol name, as exported from QtGui; nullptr if this
///        Qt doesn't export it under that name.
///
/// Its header is private (Qt6::GuiPrivate), which Sonde doesn't use, and a link-time
/// reference would stop the application starting if a Qt renamed it. Not found, the
/// keyboard tools act on the inactive window as design 0078 says.
FocusWindowChanged lookUpFocusWindowChanged()
{
#if defined(Q_OS_WIN)
    // MSVC's name, for x64. Unchecked on Windows so far: if it is wrong, the lookup fails.
    HMODULE gui = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                                    | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&QGuiApplication::focusWindow), &gui)) {
        return nullptr;
    }
    return reinterpret_cast<FocusWindowChanged>(GetProcAddress(
            gui,
            "??$handleFocusWindowChanged@USynchronousDelivery@QWindowSystemInterface@@@"
            "QWindowSystemInterface@@SAXPEAVQWindow@@W4FocusReason@Qt@@@Z"));
#else
    // The Itanium C++ ABI's name, on Linux and macOS (dlsym() adds macOS's underscore).
    return reinterpret_cast<FocusWindowChanged>(
            dlsym(RTLD_DEFAULT,
                  "_ZN22QWindowSystemInterface24handleFocusWindowChangedINS_"
                  "19SynchronousDeliveryEEEvP7QWindowN2Qt11FocusReasonE"));
#endif
}

/// @brief Qt's function, looked up once; nullptr if not found.
FocusWindowChanged focusWindowChanged()
{
    static const FocusWindowChanged found = lookUpFocusWindowChanged();
    return found;
}

/// @brief Sessions told the full note about activation inside Qt (design 0079).
QSet<QString> &toldInsideQt()
{
    static QSet<QString> told;
    return told;
}

} // namespace

QString Input::activateInsideQtState()
{
    if (!focusWindowChanged())
        return QStringLiteral("unavailable");
    // Read on each call, so a test (or a debugger) can change it.
    if (qEnvironmentVariable("SONDE_ACTIVATE_INSIDE_QT").trimmed() == QLatin1StringView("0"))
        return QStringLiteral("off");
    return QStringLiteral("on");
}

Input::InsideQtActivation::InsideQtActivation(QWindow *window) : m_window(window)
{
    if (const FocusWindowChanged change = focusWindowChanged(); change && window)
        change(window, Qt::ActiveWindowFocusReason);
}

Input::InsideQtActivation::~InsideQtActivation()
{
    release();
}

void Input::InsideQtActivation::release()
{
    // Back to what the platform last said: no window of the application is active. If
    // focus moved meanwhile (the person clicked a window), that wins. A window no click can
    // focus, such as a drag's pixmap, which the minimal platform focuses when it shows it,
    // got it during the call, from inside Qt (design 0141).
    const FocusWindowChanged change = focusWindowChanged();
    const QWindow *now = QGuiApplication::focusWindow();
    const bool fromTheCall = now == m_window
            || (now && (now->flags().testFlag(Qt::WindowDoesNotAcceptFocus) || !now->isVisible()));
    if (change && m_window && fromTheCall)
        change(nullptr, Qt::ActiveWindowFocusReason);
    m_window.clear();
}

Inactive Input::insideQtNote(const ToolCall &call, QWindow *w)
{
    const QJsonObject structured{ { QStringLiteral("windowActive"), false },
                                  { QStringLiteral("activatedInQt"), true } };
    QSet<QString> &told = toldInsideQt();
    if (told.contains(call.sessionId()))
        return { QStringLiteral("\n(Active inside Qt for this call.)"), structured };
    if (told.size() >= kMaxToldSessions)
        told.clear();
    if (!call.sessionId().isEmpty()) // as in inactiveNote()
        told.insert(call.sessionId());
    return { QStringLiteral("\nNote: the application is in the background, so Sonde made %1 "
                            "active inside Qt for this call: Qt acted as for an active window "
                            "(shortcuts, focus, QApplication::activeWindow()), and the keyboard "
                            "stayed with the other application. The application saw its window "
                            "gain and lose focus.")
                     .arg(windowText(w)),
             structured };
}

QString Input::focusSummary(const QWindow *window)
{
    // Where focus really is, and, if that is below the focus object, how it got there
    // (design 0053).
    const QList<FocusStep> chain = Gui::focusChain();
    if (chain.isEmpty()) {
        // An inactive window still has the object its keys go to (design 0078).
        if (window && !window->isActive() && window->focusObject()
            && window->focusObject() != window) {
            return QStringLiteral("Focus: none while the window is inactive; its keys go to %1")
                    .arg(describeBrief(window->focusObject()));
        }
        return QStringLiteral("Focus: none");
    }
    QString s = QStringLiteral("Focus: ") + describe(chain.last().object);
    if (chain.size() > 1) {
        QStringList above;
        for (qsizetype i = chain.size() - 1; i > 0; --i) {
            above << QStringLiteral("%1, in %2")
                             .arg(chain.at(i).how, describeBrief(chain.at(i - 1).object));
        }
        s += QStringLiteral(" (") + above.join(QStringLiteral("; ")) + u')';
    }
    return s;
}

QObject *Input::focusNow(const QWindow *window)
{
    const QList<FocusStep> chain = Gui::focusChain();
    if (!chain.isEmpty())
        return chain.last().object;
    if (window && !window->isActive() && window->focusObject() && window->focusObject() != window) {
        return window->focusObject();
    }
    return nullptr;
}

Input::FocusBefore Input::focusBefore(const QWindow *window)
{
    FocusBefore before;
    if (QObject *o = focusNow(window)) {
        before.object = o;
        before.had = true;
        before.brief = describeBrief(o);
        before.id = ObjectTree::idFor(o);
    }
    return before;
}

QString Input::focusChange(const QWindow *window, const FocusBefore &before)
{
    // "Focus: X ..." from focusSummary(), with what it was before the keys (design 0099).
    static constexpr QLatin1StringView kPrefix("Focus: ");
    const QString now = focusSummary(window).mid(kPrefix.size());
    const QObject *const after = focusNow(window);
    if (after == before.object.data() && (after || !before.had)) {
        // "none while the window is inactive; ..." reads as a list after a comma.
        const bool sentence = now.startsWith(QLatin1StringView("none"));
        return QStringLiteral("Focus: unchanged") + (sentence ? u';' : u',') + u' ' + now;
    }
    QString was = QStringLiteral("none");
    if (before.object) {
        was = describeBrief(before.object);
    } else if (before.had) {
        was = before.brief + QStringLiteral(" (deleted since)");
    }
    return QStringLiteral("Focus: %1 -> %2").arg(was, now);
}

QJsonObject Input::focusFields(const QWindow *window, const FocusBefore &before)
{
    const QObject *const after = focusNow(window);
    return { { QStringLiteral("focusBefore"),
               before.had ? QJsonValue(before.id) : QJsonValue(QJsonValue::Null) },
             { QStringLiteral("focusAfter"),
               after ? QJsonValue(ObjectTree::idFor(after)) : QJsonValue(QJsonValue::Null) } };
}

void Input::addTool(Server &server, const char *name, const char *title, const QString &description,
                    const QJsonObject &schema, AsyncToolHandler handler)
{
    ToolDefinition def;
    def.name = QString::fromLatin1(name);
    def.title = QString::fromLatin1(title);
    def.description = description;
    def.inputSchema = schema;
    server.addAsyncTool(def, std::move(handler));
}

void installInputTools(Server &server)
{
    ShownActions::setOnScreenTest(actionOnScreen);
    Detail::setStillWait(Input::waitUntilStill); // state_wait's "still" (design 0179)
    // Only for the profiles that list its tools (design 0081).
    ServerPrivate::get(&server)->appendInstructions(
            QStringLiteral("The input_* tools inject synthetic mouse and keyboard events at an "
                           "object or window "
                           "coordinates; 'ctrl' is Qt's ControlModifier (Command on macOS). Each "
                           "reply says which "
                           "objects received the event, so a press an overlay caught shows. Check "
                           "the result "
                           "(window_screenshot, object_inspect, event_wait) rather than assuming "
                           "it worked."),
            ToolProfile::Full);
    installMouseTools(server);
    Input::installKeyboardTools(server);
    Recording::ensureInstalled(server); // a BugRecorder may have made it (design 0092)
}

} // namespace Sonde
