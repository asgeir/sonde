/// @file keyboardtools.cpp
/// @brief input_keys and input_text: keys, shortcuts and typed text.

// Key events are fed through the same QPA entry points QtTest uses
// (qt_handleMouseEvent / qt_handleKeyEvent, exported from QtGui), so they go
// through QGuiApplication's normal processing: button state tracking,
// double-click synthesis, enter/leave, popup handling, modal blocking and
// shortcut matching. The functions are not public API but QtTest depends on
// them, which keeps them stable across Qt 6 releases.

#include "inputtools_p.h"

#include <sonde/guiintegration.h>
#include <sonde/guitools.h>
#include <sonde/objecttree.h>
#include <sonde/schema.h>

#include <QtCore/QElapsedTimer>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtGui/QGuiApplication>
#include <QtGui/QKeySequence>
#include <QtGui/QWindow>

#include <array>
#include <climits>
#include <memory>
#include <cmath>
#include <optional>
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

// --- keyboard ------------------------------------------------------------------

/// @brief Delivers one key event to @p w (if it still exists).
void sendKey(QWindow *w, QEvent::Type type, int key, Qt::KeyboardModifiers mods,
             const QString &text)
{
    if (!w)
        return;
    // Modifier keys on their own are left out of the delivery report: they rarely matter, and the
    // chain they produce (ignored by every widget) would distract from the key that does.
    const bool modifierOnly = key == Qt::Key_Shift || key == Qt::Key_Control || key == Qt::Key_Alt
            || key == Qt::Key_Meta;
    DeliveryRecorder::mark(modifierOnly ? QEvent::None : type);
    const Injecting injecting;
    qt_handleKeyEvent(w, type, key, mods, text, false, 1);
}

/// @brief Presses the modifiers, presses and releases the key, then releases the modifiers (as QTest does).
void keyClick(QWindow *w, int key, Qt::KeyboardModifiers mods, const QString &text)
{
    const QPointer<QWindow> win(w);
    Qt::KeyboardModifiers held;
    static constexpr std::array<std::pair<Qt::KeyboardModifier, int>, 4> order{
        { { Qt::ShiftModifier, Qt::Key_Shift },
          { Qt::ControlModifier, Qt::Key_Control },
          { Qt::AltModifier, Qt::Key_Alt },
          { Qt::MetaModifier, Qt::Key_Meta } }
    };
    for (const auto &[mod, modKey] : order) {
        if (mods & mod) {
            sendKey(win, QEvent::KeyPress, modKey, held, { });
            held |= mod;
        }
    }
    sendKey(win, QEvent::KeyPress, key, mods, text);
    sendKey(win, QEvent::KeyRelease, key, mods, text);
    // The key may have closed the window (ctrl+W): its modifiers are released in the window
    // that has the focus now, so QGuiApplication::keyboardModifiers() doesn't keep them.
    QWindow *const releaseIn = win ? win.data() : QGuiApplication::focusWindow();
    for (auto it = order.crbegin(); it != order.crend(); ++it) {
        if (mods & it->first) {
            held &= ~it->first;
            sendKey(releaseIn, QEvent::KeyRelease, it->second, held, { });
        }
    }
}

/// @brief The window that receives keys: the "object" argument's window (after
///        giving that object focus), or the "window" argument's.
/// @param before Set to where focus was before the object was given it; left empty
///        without "object", for the caller to read when it starts.
/// @return The window, or nullptr with @p error set.
QWindow *keyboardTarget(const QJsonObject &args, QString *error, std::optional<FocusBefore> *before)
{
    if (!args.contains(QStringLiteral("object"))) {
        const auto window = Gui::findWindow(args.value(QStringLiteral("window")).toString());
        if (!window)
            *error = window.error().message;
        return window.value_or(nullptr);
    }
    const auto found = find(args.value(QStringLiteral("object")).toString());
    if (!found) {
        *error = found.error().message;
        return nullptr;
    }
    QObject *o = *found;
    const auto where = Gui::objectGeometry(o);
    if (!where || !where->window) {
        *error = where ? QStringLiteral("%1 is not shown in a window").arg(describe(o))
                       : where.error().message;
        return nullptr;
    }
    QWindow *w = where->window;
    *before = focusBefore(w); // before the focus moves, or it always reads "unchanged"
    // QQuickItem::forceActiveFocus() or QWidget::setFocus(), found by name to avoid linking either module.
    const QMetaObject *mo = o->metaObject();
    if (mo->indexOfMethod("forceActiveFocus()") >= 0) {
        QMetaObject::invokeMethod(o, "forceActiveFocus");
    } else if (mo->indexOfMethod("setFocus()") >= 0) {
        QMetaObject::invokeMethod(o, "setFocus");
    }
    return w;
}

/// @brief Keyboard events only reach Qt Quick's focus item while its window is
///        active (Qt Widgets does not care), so the window is activated first
///        and the platform gets this long to do it.
constexpr int kActivationTimeoutMs = 500;

/// @brief Whether keys and drags in @p window behave as in an active window: it is Qt's
///        focus window, or the focus is in a popup or a modal window, which activating
///        @p window would close or can't get past (design 0143). QWindow::isActive() is
///        also true while a transient child, such as a dialog, has the focus.
bool actsAsActive(const QWindow *window)
{
    const QWindow *focus = QGuiApplication::focusWindow();
    if (focus == window)
        return true;
    if (!focus || !window->isActive())
        return false;
    return focus->type() == Qt::Popup || focus->type() == Qt::ToolTip
            || focus->modality() != Qt::NonModal;
}

/// @brief Parses a QKeySequence in portable syntax, rejecting unknown key names.
std::optional<QKeySequence> parseKeys(const QString &keys)
{
    QKeySequence seq = QKeySequence::fromString(keys, QKeySequence::PortableText);
    if (seq.isEmpty())
        return std::nullopt;
    for (int i = 0; i < seq.count(); ++i) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access): QKeySequence has no at(); i < count()
        if (seq[static_cast<uint>(i)].key() == Qt::Key_unknown)
            return std::nullopt;
    }
    return seq;
}

/// @brief The first combination of @p seq that is an action's shortcut, said as a sentence
///        for the inactive-window note, and as a `missedShortcut` field (design 0078).
std::optional<std::pair<QString, QJsonObject>> missedShortcut(const QKeySequence &seq,
                                                              const QWindow *w)
{
    for (int i = 0; i < seq.count(); ++i) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access): QKeySequence has no at(); i < count()
        const QKeyCombination kc = seq[static_cast<uint>(i)];
        const QObject *action = actionWithShortcut(kc, w);
        if (!action)
            continue;
        const QString keys = QKeySequence(kc).toString(QKeySequence::PortableText);
        // Where the key went instead is in the reply's first line ("its keys go to").
        const QString text = QStringLiteral("%1 is the shortcut of %2, but it didn't fire: "
                                            "shortcuts need an active window.")
                                     .arg(keys, describeBrief(action));
        return std::pair{ text,
                          QJsonObject{ { QStringLiteral("keys"), keys },
                                       { QStringLiteral("action"), describeBrief(action) } } };
    }
    return std::nullopt;
}

/// @brief Presses every combination of @p seq, @p repeat times.
void pressSequence(const QPointer<QWindow> &w, const QKeySequence &seq, int repeat)
{
    for (int r = 0; r < repeat && w; ++r) {
        for (int i = 0; i < seq.count() && w; ++i) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access): QKeySequence has no at(); i < count()
            const QKeyCombination kc = seq[static_cast<uint>(i)];
            const int key = static_cast<int>(kc.key());
            keyClick(w, key, kc.keyboardModifiers(), textForKey(key, kc.keyboardModifiers()));
        }
    }
}

/// @brief input_keys with "dryRun": what @p keys would trigger in @p w (design 0154).
void dryRunKeys(const ToolCall &call, const QPointer<QWindow> &w, const QKeySequence &keys)
{
    whenActive(call, w, [call, w, keys](const Activation &activation, const QString &activated) {
        if (!w) {
            call.fail(QStringLiteral("The window closed before it was active."));
        } else {
            QString note = activated;
            if (!activation && !w->isActive()) {
                note += QStringLiteral("\nNote: %1 isn't active, and shortcuts match only in an "
                                       "active window.")
                                .arg(windowText(w));
            }
            call.finish(dryRunResult(w, keys, note));
        }
        if (activation)
            activation->release();
    });
}

/// @brief Presses @p seq in @p w, @p repeat times, and finishes the call after settling; for the
///        other arguments, see typeText().
void pressKeys(const ToolCall &call, const QPointer<QWindow> &w, const QKeySequence &seq,
               int repeat, const Activation &activation, const QString &activated,
               const std::optional<FocusBefore> &focused)
{
    const QPointer<QWindow> modalBefore = QGuiApplication::modalWindow();
    const ChangesBefore changes = changesBefore(call, w);
    const FocusBefore before = focused ? *focused : focusBefore(w);
    QString delivery;
    bool shortcutFired = false;
    QJsonObject clash;
    {
        DeliveryRecorder recorder;
        const NestedLoopAnswer early(call, [&] {
            return QStringLiteral("Pressed %1 in %2.")
                           .arg(seq.toString(QKeySequence::PortableText), windowText(w))
                    + recorder.report();
        });
        pressSequence(w, seq, repeat);
        clash = nameClashes(recorder, w);
        delivery = recorder.report();
        shortcutFired = recorder.sawShortcut();
    }
    if (call.isFinished()) {
        // Answered while a nested loop ran: finishAfterSettle() won't release it.
        if (activation)
            activation->release();
        return;
    }
    QString missed;
    QJsonObject fields;
    if (w && !w->isActive() && !shortcutFired) {
        if (const auto found = missedShortcut(seq, w)) {
            missed = found->first;
            fields.insert(QStringLiteral("missedShortcut"), found->second);
        }
    }
    Inactive inactive = activation ? insideQtNote(call, w) : inactiveNote(call, w, missed, fields);
    inactive.text += activated;
    finishAfterSettle(
            call,
            [pressed = seq.toString(QKeySequence::PortableText), where = windowText(w), repeat,
             delivery, w = QPointer<QWindow>(w), activation, before] {
                const QString times = repeat > 1 ? QStringLiteral(" x%1").arg(repeat) : QString();
                const QString reply = QStringLiteral("Pressed %1%2 in %3. %4")
                                              .arg(pressed, times, where, focusChange(w, before))
                        + delivery;
                if (activation)
                    activation->release();
                return reply;
            },
            inactive, modalBefore, changes,
            [w = QPointer<QWindow>(w), before, clash] {
                QJsonObject all = focusFields(w, before);
                for (auto it = clash.begin(); it != clash.end(); ++it)
                    all.insert(it.key(), it.value());
                return all;
            });
}

/// @brief The input_keys tool.
void keyPress(const ToolCall &call)
{
    const QJsonObject args = call.arguments();
    const QString keys = args.value(QStringLiteral("keys")).toString();
    const auto seq = parseKeys(keys);
    if (!seq) {
        call.fail(QStringLiteral("Cannot parse key sequence '%1'").arg(keys));
        return;
    }
    const bool dryRun = args.value(QStringLiteral("dryRun")).toBool();
    if (dryRun && args.contains(QStringLiteral("object"))) {
        call.fail(QStringLiteral("dryRun doesn't take 'object': giving it the focus changes the "
                                 "application. Give it the focus first, or leave it out."));
        return;
    }
    QString error;
    std::optional<FocusBefore> focused;
    const QPointer<QWindow> w = keyboardTarget(args, &error, &focused);
    if (!w) {
        call.fail(error);
        return;
    }
    if (dryRun) {
        dryRunKeys(call, w, *seq);
        return;
    }
    const int repeat = qBound(1, args.value(QStringLiteral("repeat")).toInt(1), 100);
    whenActive(call, w,
               [call, w, seq = *seq, repeat, focused](const Activation &activation,
                                                      const QString &activated) {
                   pressKeys(call, w, seq, repeat, activation, activated, focused);
               });
}

/// @brief The key code, modifiers and event text that type one character (@p chunk:
///        a code unit, or a surrogate pair).
struct TypedKey
{
    int key = Qt::Key_unknown; ///< Qt key code.
    Qt::KeyboardModifiers mods; ///< Shift for upper-case letters.
    QString text; ///< Event text.
};

/// @brief How to type @p chunk (one character) as a key event.
TypedKey keyForCharacter(const QString &chunk)
{
    const QChar c = chunk.at(0);
    TypedKey k;
    k.text = chunk;
    if (c == QLatin1Char('\n') || c == QLatin1Char('\r')) {
        k.key = Qt::Key_Return;
        k.text = QStringLiteral("\r");
    } else if (c == QLatin1Char('\t')) {
        k.key = Qt::Key_Tab;
    } else if (c == QLatin1Char(' ')) {
        k.key = Qt::Key_Space;
    } else if (chunk.size() == 1) {
        k.key = c.toUpper().unicode();
        if (c.isLetter() && c.isUpper())
            k.mods = Qt::ShiftModifier;
    }
    return k;
}

/// @brief Sends @p text as key events and finishes the call after settling. @p focused is
///        where focus was before an "object" argument was given it, if there was one;
///        @p activated is whenActive()'s line for the reply.
void typeText(const ToolCall &call, const QPointer<QWindow> &w, const QString &text,
              const Activation &activation, const QString &activated,
              const std::optional<FocusBefore> &focused)
{
    const QPointer<QWindow> modalBefore = QGuiApplication::modalWindow();
    const ChangesBefore changes = changesBefore(call, w);
    const FocusBefore before = focused ? *focused : focusBefore(w);
    int typed = 0;
    QString delivery;
    {
        const DeliveryRecorder recorder;
        const NestedLoopAnswer early(call, [&] {
            return QStringLiteral("Typed %1 character(s) in %2.").arg(typed).arg(windowText(w))
                    + recorder.report();
        });
        for (qsizetype i = 0; i < text.size() && w; ++i) {
            QString chunk(text.at(i));
            if (text.at(i).isHighSurrogate() && i + 1 < text.size())
                chunk += text.at(++i);
            const TypedKey k = keyForCharacter(chunk);
            sendKey(w, QEvent::KeyPress, k.key, k.mods, k.text);
            sendKey(w, QEvent::KeyRelease, k.key, k.mods, k.text);
            ++typed;
            // A capital's events carry Shift: let go of it, so keyboardModifiers() doesn't
            // keep it (design 0092).
            if (k.mods != Qt::NoModifier)
                sendKey(w, QEvent::KeyRelease, Qt::Key_Shift, Qt::NoModifier, { });
        }
        delivery = recorder.report();
    }
    if (call.isFinished()) {
        // Answered while a nested loop ran: finishAfterSettle() won't release it.
        if (activation)
            activation->release();
        return;
    }
    Inactive inactive = activation ? insideQtNote(call, w) : inactiveNote(call, w);
    inactive.text += activated;
    finishAfterSettle(
            call,
            [typed, where = windowText(w), delivery, w = QPointer<QWindow>(w), activation, before] {
                const QString reply = QStringLiteral("Typed %1 character(s) in %2. %3")
                                              .arg(typed)
                                              .arg(where, focusChange(w, before))
                        + delivery;
                if (activation)
                    activation->release();
                return reply;
            },
            inactive, modalBefore, changes,
            [w = QPointer<QWindow>(w), before] { return focusFields(w, before); });
}

/// @brief The input_text tool.
void typeTextTool(const ToolCall &call)
{
    const QJsonObject args = call.arguments();
    QString error;
    std::optional<FocusBefore> focused;
    const QPointer<QWindow> w = keyboardTarget(args, &error, &focused);
    if (!w) {
        call.fail(error);
        return;
    }
    whenActive(call, w,
               [call, w, text = args.value(QStringLiteral("text")).toString(),
                focused](const Activation &activation, const QString &activated) {
                   typeText(call, w, text, activation, activated, focused);
               });
}

} // namespace

QString Input::textForKey(int key, Qt::KeyboardModifiers mods)
{
    if (mods & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
        return { };
    switch (key) {
    case Qt::Key_Return:
    case Qt::Key_Enter:
        return QStringLiteral("\r");
    case Qt::Key_Tab:
        return QStringLiteral("\t");
    case Qt::Key_Space:
        return QStringLiteral(" ");
    default:
        break;
    }
    const bool printable = (key >= 0x21 && key < 0x7f) || (key >= 0xa0 && key < 0x01000000);
    if (!printable)
        return { };
    // Qt key codes for letters are upper case; the text follows Shift.
    const auto ucs = static_cast<char32_t>(key);
    const QString s = QString::fromUcs4(&ucs, 1);
    return (mods & Qt::ShiftModifier) ? s.toUpper() : s.toLower();
}

void Input::installKeyboardTools(Server &server)
{
    addTool(server, "input_keys", "Press keys",
            QStringLiteral("Press keys in QKeySequence syntax: 'Return', 'Tab', "
                           "'F5', 'Ctrl+S', or a sequence: 'Ctrl+K, Ctrl+C'. "
                           "Fires shortcuts as a real key."),
            keyboardSchema(
                    QStringLiteral("keys"),
                    Schema::property(JsonType::String, QStringLiteral("Key sequence.")),
                    { { QStringLiteral("repeat"),
                        Schema::property(JsonType::Integer, QStringLiteral("Times to press.")) },
                      { QStringLiteral("dryRun"),
                        Schema::property(JsonType::Boolean,
                                         QStringLiteral("Only say what it would trigger.")) } }),
            keyPress);
    addTool(server, "input_text", "Type text",
            QStringLiteral(
                    "Type text into the focused object as key events ('\\n' presses Return, '\\t' "
                    "Tab)."),
            keyboardSchema(QStringLiteral("text"),
                           Schema::property(JsonType::String, QStringLiteral("Text to type."))),
            typeTextTool);
}

void Input::whenActive(const ToolCall &call, const QPointer<QWindow> &window,
                       const std::function<void(const Activation &, const QString &)> &action)
{
    if (window && !window->isActive() && applicationInBackground()
        && activateInsideQtState() == QLatin1StringView("on")) {
        action(std::make_shared<InsideQtActivation>(window), QString());
        return;
    }
    if (!window || actsAsActive(window) || applicationInBackground()) {
        action(nullptr, QString());
        return;
    }
    // A transient child of the window, such as a dialog, has the focus when the window
    // says it is active (design 0143).
    const QPointer<QWindow> child = window->isActive() ? QGuiApplication::focusWindow() : nullptr;
    const QString childText = child ? windowText(child) : QString();
    window->requestActivate();
    auto *poll = new QTimer(call.context());
    const auto elapsed = std::make_shared<QElapsedTimer>();
    elapsed->start();
    QObject::connect(poll, &QTimer::timeout, poll, [poll, window, elapsed, action, childText] {
        if (window && !actsAsActive(window) && !elapsed->hasExpired(kActivationTimeoutMs))
            return;
        poll->stop();
        QString moved;
        if (window && !childText.isEmpty() && QGuiApplication::focusWindow() == window) {
            moved = QStringLiteral("\nActivated %1: the focus was in its %2.")
                            .arg(windowText(window), childText);
        } else if (window && !childText.isEmpty() && !actsAsActive(window)) {
            // Refused: Qt still calls the window active, so 0078's note wouldn't say it.
            moved = QStringLiteral("\nNote: the platform didn't activate %1 within %2 ms, so "
                                   "the focus stayed in its %3: the window's shortcuts don't "
                                   "match, and QApplication::activeWindow() isn't it.")
                            .arg(windowText(window))
                            .arg(kActivationTimeoutMs)
                            .arg(childText);
        }
        action(nullptr, moved);
    });
    poll->start(5);
}

} // namespace Sonde
