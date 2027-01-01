/// @file stillwait.cpp
/// @brief state_wait's "still" with a GUI (design 0179): waits until the input the application
///        receives from elsewhere (xdotool, a test driver, a person) has settled, by the rule
///        the input tools settle by, and says what arrived and where it went.

#include "inputtools_p.h"
#include "eventfilters_p.h"

#include <sonde/guiintegration.h>
#include <sonde/objecttree.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QElapsedTimer>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtGui/QGuiApplication>
#include <QtGui/QKeyEvent>
#include <QtGui/QKeySequence>
#include <QtGui/QShortcutEvent>
#include <QtGui/QWindow>

#include <algorithm>

namespace Sonde::Input {

namespace {

/// @brief How often the wait looks again for views still scrolling, as the input tools do.
constexpr int kStillScrollPollMs = 16;
/// @brief Longest wait for views to stop scrolling after the settle, as the input tools'.
constexpr int kStillMaxScrollWaitMs = 3000;
/// @brief Most input events the wait records; it still settles on the later ones.
constexpr qsizetype kMaxStillEvents = 256;
/// @brief Most receivers the reply lists.
constexpr qsizetype kMaxStillLines = 10;
/// @brief Most keys one line names.
constexpr qsizetype kMaxStillKeys = 20;

/// @brief Whether @p key is a modifier on its own (Shift, Control, ...).
bool isModifierKey(int key)
{
    return key == Qt::Key_Shift || key == Qt::Key_Control || key == Qt::Key_Meta
            || key == Qt::Key_Alt || key == Qt::Key_AltGr || key == Qt::Key_CapsLock;
}

/// @brief How the reply names the key @p e pressed: "char k" for one that typed text,
///        "key Ctrl+F" for any other, and empty for a modifier on its own, which the key it
///        goes with names.
QString keyLabel(const QKeyEvent *e)
{
    const int key = e->key();
    if (isModifierKey(key))
        return { };
    const QString text = e->text();
    const bool typed = !text.isEmpty()
            && std::all_of(text.begin(), text.end(), [](QChar c) { return c.isPrint(); })
            && !(e->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier));
    if (typed)
        return QStringLiteral("char ") + text;
    if (key == 0 || key == Qt::Key_unknown)
        return QStringLiteral("key ?");
    const Qt::KeyboardModifiers mods = e->modifiers() & ~Qt::KeypadModifier;
    return QStringLiteral("key ")
            + QKeySequence(QKeyCombination(mods, static_cast<Qt::Key>(key)))
                      .toString(QKeySequence::PortableText);
}

/// @brief What @p event is, as the reply names it: "key Ctrl+F", "press", "move"; empty for
///        an input event it doesn't name (a release of a key, a touch's update); std::nullopt
///        for an event that isn't input.
std::optional<QString> inputLabel(const QEvent *event)
{
    switch (event->type()) {
    case QEvent::KeyPress:
        return keyLabel(static_cast<const QKeyEvent *>(event));
    case QEvent::MouseButtonPress:
        return QStringLiteral("press");
    case QEvent::MouseButtonRelease:
        return QStringLiteral("release");
    case QEvent::MouseButtonDblClick:
        return QStringLiteral("double click");
    case QEvent::MouseMove:
        return QStringLiteral("move");
    case QEvent::Wheel:
        return QStringLiteral("wheel");
    case QEvent::TouchBegin:
        return QStringLiteral("touch");
    case QEvent::TabletPress:
        return QStringLiteral("tablet press");
    case QEvent::KeyRelease:
    case QEvent::TouchUpdate:
    case QEvent::TouchEnd:
    case QEvent::TabletMove:
    case QEvent::TabletRelease:
        return QString();
    default:
        return std::nullopt;
    }
}

/// @brief The run of typed characters in @p labels from @p i, as `text "Kiwi"`; @p i is moved
///        past it.
QString typedRun(const QStringList &labels, qsizetype &i)
{
    const QLatin1StringView prefix("char ");
    QString typed;
    while (i < labels.size() && labels.at(i).startsWith(prefix))
        typed += labels.at(i++).mid(prefix.size());
    // A JSON string, so that a quote or a backslash typed reads unambiguously.
    const QByteArray quoted = QJsonDocument(QJsonArray{ typed }).toJson(QJsonDocument::Compact);
    return QStringLiteral("text ") + QString::fromUtf8(quoted.mid(1, quoted.size() - 2));
}

/// @brief The run of other keys in @p labels from @p i, as "keys Ctrl+A, Tab"; @p i is moved
///        past it.
QString keyRun(const QStringList &labels, qsizetype &i)
{
    const QLatin1StringView prefix("key ");
    QStringList keys;
    while (i < labels.size() && labels.at(i).startsWith(prefix))
        keys << labels.at(i++).mid(prefix.size());
    QString part = (keys.size() == 1 ? QStringLiteral("key ") : QStringLiteral("keys "))
            + keys.mid(0, kMaxStillKeys).join(QStringLiteral(", "));
    if (keys.size() > kMaxStillKeys)
        part += QStringLiteral(" (%1 more)").arg(keys.size() - kMaxStillKeys);
    return part;
}

/// @brief @p labels made short: runs of typed characters as `text "Kiwi"`, runs of other keys
///        as "keys Ctrl+A, Tab", runs of one label as "move ×12".
QString compactLabels(const QStringList &labels)
{
    QStringList parts;
    for (qsizetype i = 0; i < labels.size();) {
        if (labels.at(i).startsWith(QLatin1StringView("char "))) {
            parts << typedRun(labels, i);
        } else if (labels.at(i).startsWith(QLatin1StringView("key "))) {
            parts << keyRun(labels, i);
        } else {
            qsizetype j = i;
            while (j < labels.size() && labels.at(j) == labels.at(i))
                ++j;
            parts << (j - i == 1 ? labels.at(i)
                                 : QStringLiteral("%1 ×%2").arg(labels.at(i)).arg(j - i));
            i = j;
        }
    }
    return parts.join(QStringLiteral(", "));
}

/// @brief The receiver of one event, as the reply names it.
struct Receiver
{
    QString id; ///< ObjectTree::idFor(), for the structured content.
    QString text; ///< As the reply's line names it.
};

/// @brief @p o as the reply names it: a helper child of Qt's ("qt_scrollarea_viewport") with
///        the widget it belongs to, as the input tools' delivery lines do.
Receiver receiverOf(const QObject *o)
{
    QString text = ObjectTree::describeBrief(o);
    if (o->objectName().startsWith(QLatin1StringView("qt_")) && o->parent())
        text += QStringLiteral(" of ") + ObjectTree::describeBrief(o->parent());
    return { ObjectTree::idFor(o), text };
}

/// @brief One wait: an application event filter for its length, which notes each input event
///        and starts the settle again; then the views still scrolling; then the reply.
class StillWatch : public QObject
{
public:
    /// @brief Starts waiting for @p call: @p settleMs with no input, then nothing scrolling,
    ///        or @p timeoutMs.
    StillWatch(const ToolCall &call, int settleMs, int timeoutMs)
        : QObject(call.context()), m_call(call), m_settleMs(settleMs), m_timeoutMs(timeoutMs)
    {
        m_elapsed.start();
        m_settle.setSingleShot(true);
        m_settle.setTimerType(Qt::PreciseTimer);
        connect(&m_settle, &QTimer::timeout, this, [this] { settled(); });
        Detail::installSondesEventFilter(QCoreApplication::instance(), this);
        QTimer::singleShot(m_timeoutMs, this, [this] { finish(false); });
        restartSettle();
    }
    ~StillWatch() override
    {
        if (QCoreApplication *app = QCoreApplication::instance())
            app->removeEventFilter(this);
    }
    Q_DISABLE_COPY_MOVE(StillWatch)

    /// @brief Notes an input event: one at a window starts the settle again and a new event;
    ///        the first object it reaches after its window is where it went.
    bool eventFilter(QObject *receiver, QEvent *event) override
    {
        if (event->type() == QEvent::Shortcut && !m_done) {
            noteShortcut(receiver, static_cast<const QShortcutEvent *>(event));
            return false;
        }
        const std::optional<QString> label = inputLabel(event);
        if (!label || m_done)
            return false;
        if (receiver->isWindowType()) {
            restartSettle();
            m_scrolling = false; // a new input: settle before looking at the views again
            if (m_events.size() < kMaxStillEvents) {
                m_events.append(
                        { event->type(), *label, static_cast<QWindow *>(receiver), { }, false });
            } else {
                ++m_unrecorded;
            }
            return false;
        }
        if (!m_events.isEmpty()) {
            Event &last = m_events.last();
            if (!last.reached && last.type == event->type()) {
                last.receiver = receiverOf(receiver);
                last.reached = true;
            }
        }
        return false;
    }

private:
    /// @brief One input event that reached a window.
    struct Event
    {
        QEvent::Type type = QEvent::None; ///< Its type.
        QString label; ///< inputLabel(); empty for one the reply doesn't name.
        QPointer<QWindow> window; ///< The window it reached first.
        Receiver receiver; ///< The first object after the window it reached.
        bool reached = false; ///< Whether it reached an object after its window.
    };

    /// @brief Notes a key that a shortcut took (@p event, to the action or shortcut @p receiver)
    ///        as input: Qt tries shortcuts before a window sees the key, so the key press never
    ///        reaches one.
    void noteShortcut(QObject *receiver, const QShortcutEvent *event)
    {
        restartSettle();
        m_scrolling = false;
        if (m_events.size() >= kMaxStillEvents) {
            ++m_unrecorded;
            return;
        }
        m_events.append(
                { QEvent::Shortcut,
                  QStringLiteral("key ") + event->key().toString(QKeySequence::PortableText),
                  QGuiApplication::focusWindow(), receiverOf(receiver), true });
    }

    /// @brief Starts the settle again, from an input now.
    void restartSettle()
    {
        m_quiet.start();
        m_settle.start(m_settleMs);
    }

    /// @brief The settle time passed with no input: wait for the views to stop scrolling.
    void settled()
    {
        // A timer may fire a millisecond early by the clock the reply's waitedMs is read on, as
        // Windows' does: then wait out the rest, so the quiet is never shorter than asked.
        if (const qint64 quiet = m_quiet.elapsed(); !m_scrolling && quiet < m_settleMs) {
            m_settle.start(static_cast<int>(m_settleMs - quiet));
            return;
        }
        if (!m_scrolling) {
            m_scrolling = true;
            m_scrollWait.start();
        }
        QObjectList moving;
        for (QWindow *w : Gui::visibleWindows())
            moving << Gui::movingViews(w);
        if (!moving.isEmpty() && m_scrollWait.elapsed() < kStillMaxScrollWaitMs) {
            m_settle.start(kStillScrollPollMs);
            return;
        }
        m_moving = moving;
        finish(true);
    }

    /// @brief The events, one entry per run of events to one receiver: the structured
    ///        content's `received`, and the reply's lines.
    std::pair<QJsonArray, QStringList> receivedLines() const
    {
        QList<std::pair<Receiver, QStringList>> runs;
        for (const Event &e : m_events) {
            if (e.label.isEmpty())
                continue;
            const Receiver who = e.reached ? e.receiver : windowOnly(e.window);
            if (runs.isEmpty() || runs.last().first.text != who.text)
                runs.append({ who, { } });
            runs.last().second << e.label;
        }
        QJsonArray received;
        QStringList shown;
        for (const auto &[who, labels] : std::as_const(runs)) {
            received.append(QJsonObject{
                    { QStringLiteral("object"), who.id },
                    { QStringLiteral("events"), QJsonArray::fromStringList(labels) } });
            if (shown.size() < kMaxStillLines)
                shown << QStringLiteral("  %1: %2").arg(compactLabels(labels), who.text);
        }
        if (runs.size() > kMaxStillLines)
            shown << QStringLiteral("  (%1 more)").arg(runs.size() - kMaxStillLines);
        if (m_unrecorded > 0)
            shown << QStringLiteral("  (%1 later events not recorded)").arg(m_unrecorded);
        return { received, shown };
    }

    /// @brief An event that reached no object after @p window.
    static Receiver windowOnly(QWindow *window)
    {
        if (!window)
            return { QString(), QStringLiteral("only a window, since closed") };
        return { ObjectTree::idFor(Gui::objectForWindow(window)),
                 QStringLiteral("only the window ") + Gui::describeWindow(window) };
    }

    /// @brief The reply's first line.
    QString headline(bool settledInTime, qint64 waited) const
    {
        if (!settledInTime) {
            return m_events.isEmpty()
                    ? QStringLiteral("Not still after %1 ms.").arg(waited)
                    : QStringLiteral("Not still after %1 ms: input kept arriving.").arg(waited);
        }
        if (m_events.isEmpty())
            return QStringLiteral("No input arrived; still after %1 ms.").arg(waited);
        return QStringLiteral("Still after %1 ms.").arg(waited);
    }

    /// @brief What the reply says about scrolling, as an input's does.
    QString scrollingText() const
    {
        if (!m_moving.isEmpty()) {
            QStringList names;
            for (const QObject *v : m_moving.mid(0, 3))
                names << ObjectTree::describeBrief(v);
            if (m_moving.size() > 3)
                names << QStringLiteral("%1 more").arg(m_moving.size() - 3);
            return QStringLiteral("\nStill scrolling: %1. A press on a moving view stops it "
                                  "instead of reaching what is under it.")
                    .arg(names.join(QStringLiteral(", ")));
        }
        if (m_scrolling && m_scrollWait.elapsed() >= kStillScrollPollMs) {
            return QStringLiteral("\nWaited %1 ms for scrolling to stop.")
                    .arg(m_scrollWait.elapsed());
        }
        return { };
    }

    /// @brief The reply: still (@p settledInTime), or not by the timeout.
    void finish(bool settledInTime)
    {
        if (m_done)
            return;
        m_done = true;
        m_settle.stop();
        if (QCoreApplication *app = QCoreApplication::instance())
            app->removeEventFilter(this);
        deleteLater();
        if (m_call.isFinished())
            return; // cancelled
        const qint64 waited = m_elapsed.elapsed();
        const auto [received, shown] = receivedLines();
        QString text = headline(settledInTime, waited);
        if (!shown.isEmpty()) {
            text += QStringLiteral("\nReceived:\n") + shown.join(QLatin1Char('\n'));
        } else if (!m_events.isEmpty()) {
            text += QStringLiteral("\nReceived only releases and modifier keys.");
        }
        text += scrollingText();
        QJsonObject structured{ { QStringLiteral("met"), settledInTime && m_moving.isEmpty() },
                                { QStringLiteral("waitedMs"), waited },
                                { QStringLiteral("received"), received } };
        if (QWindow *modal = QGuiApplication::modalWindow()) {
            text += QStringLiteral("\nA modal window is waiting for an answer: %1.")
                            .arg(Gui::describeWindow(modal));
            structured.insert(QStringLiteral("waiting"),
                              QJsonObject{ { QStringLiteral("window"),
                                             ObjectTree::idFor(Gui::objectForWindow(modal)) },
                                           { QStringLiteral("title"), modal->title() } });
        }
        m_call.finish(ToolResult::structured(structured).setMessage(text));
    }

    ToolCall m_call; ///< The state_wait call.
    int m_settleMs; ///< Quiet time with no input.
    int m_timeoutMs; ///< Longest wait.
    QElapsedTimer m_elapsed; ///< Since the call arrived.
    QElapsedTimer m_quiet; ///< Since the last input, or the call if none.
    QElapsedTimer m_scrollWait; ///< Since the settle first passed.
    QTimer m_settle; ///< Restarted at each input; then polls the scrolling views.
    QList<Event> m_events; ///< The input events, in order.
    qsizetype m_unrecorded = 0; ///< Events past kMaxStillEvents.
    QObjectList m_moving; ///< Views still scrolling when it finished.
    bool m_scrolling = false; ///< Whether it is waiting for views to stop.
    bool m_done = false; ///< Whether it has answered.
};

} // namespace

void waitUntilStill(const ToolCall &call, int settleMs, int timeoutMs)
{
    new StillWatch(call, settleMs, timeoutMs); // owned by the call's context; deletes itself
}

} // namespace Sonde::Input
