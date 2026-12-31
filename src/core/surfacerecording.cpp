/// @file surfacerecording.cpp
/// @brief Recording the input a surface's user gives, as the surfaces' input tools' calls,
///        for sonde record and "show me"; and app_handover for an application without Qt GUI,
///        which shows the turns itself (design 0183).

#include "surfacerecording_p.h"

#include "eventsource_p.h"
#include "server_p.h"
#include "surfacetools_p.h"
#include "threadport_p.h"

#include <sonde/eventsource.h>
#include <sonde/schema.h>
#include <sonde/server.h>

#include <QtCore/QDateTime>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QPointer>
#include <QtCore/QSet>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

namespace Sonde::Detail {

namespace {

using Kind = InputEvent::Kind; ///< An event's kind.
using Clock = std::chrono::steady_clock; ///< The clock of an event's time.

/// @brief A pause the user made between steps that a step notes, in milliseconds, as the Qt
///        recorder's.
constexpr qint64 kNotedPauseMs = 1000;
/// @brief Most user events a recording keeps; later ones are counted, not kept.
constexpr std::size_t kMaxReported = 20000;
/// @brief Most events Sonde gave a surface that a recording waits to see come back.
constexpr std::size_t kMaxDelivered = 512;
/// @brief How far the pointer may move between press and release for a click, in logical
///        pixels; further is a drag.
constexpr double kClickSlop = 4;
/// @brief Most steps the handover event carries, as the Qt panel's (design 0049).
constexpr qsizetype kMaxShownSteps = 200;

/// @brief Where an event was on a place the surface names.
struct PlaceAim
{
    QString name; ///< The place.
    double dx = 0; ///< From its left edge.
    double dy = 0; ///< From its top edge.
    bool middle = false; ///< Near enough its middle to aim at it alone.
};

/// @brief An event the user gave a surface.
struct Reported
{
    std::string surface; ///< The surface.
    InputEvent event; ///< The event.
    std::optional<PlaceAim> place; ///< The place it was on, for a pointer event.
    qint64 ms = 0; ///< Since the recording started.
};

/// @brief Who started a recording.
enum class Owner {
    Command, ///< sonde record.
    Handover, ///< app_handover "show".
};

/// @brief The recording, process-wide as the ports are.
struct RecordingState
{
    std::atomic<bool> on{ false }; ///< Recording: the quick check.
    std::mutex mutex; ///< Guards what follows.
    Owner owner = Owner::Command; ///< Who started it.
    Clock::time_point started; ///< When.
    std::vector<Reported> events; ///< The user's events, in order.
    std::size_t notKept = 0; ///< Events past kMaxReported.
    /// @brief By surface, events Sonde gave it that haven't come back, oldest first.
    std::map<std::string, std::deque<InputEvent>> delivered;
};

/// @brief The recording, made at first use.
RecordingState &recordingState()
{
    static RecordingState state;
    return state;
}

/// @brief Whether @p a and @p b are the same number, as far as a float the application may
///        have kept it in can tell.
bool near(double a, double b)
{
    return std::abs(a - b) < 0.01;
}

/// @brief Whether @p reported is @p given come back: the same event, as far as an
///        application's own event can carry it.
bool same(const InputEvent &reported, const InputEvent &given)
{
    return reported.kind == given.kind && near(reported.x, given.x) && near(reported.y, given.y)
            && reported.button == given.button && near(reported.deltaX, given.deltaX)
            && near(reported.deltaY, given.deltaY) && reported.key == given.key
            && reported.text == given.text && reported.gamepad == given.gamepad
            && reported.gamepadControl == given.gamepadControl && near(reported.value, given.value);
}

/// @brief Whether a recording keeps events of @p kind: not moves, which a click or drag's
///        press and release say enough of, nor a gamepad plugged in, which its first use does.
bool kept(Kind kind)
{
    return kind != Kind::Move && kind != Kind::GamepadAdded && kind != Kind::GamepadRemoved;
}

/// @brief The smallest of @p surface's places at @p x, @p y, and where on it.
std::optional<PlaceAim> placeAt(const Surface &surface, double x, double y)
{
    if (!surface.places)
        return std::nullopt;
    const std::vector<SurfacePlace> places = surface.places();
    const SurfacePlace *best = nullptr;
    for (const SurfacePlace &p : places) {
        const bool in = x >= p.x && y >= p.y && x < p.x + p.width && y < p.y + p.height;
        if (in && (!best || p.width * p.height < best->width * best->height))
            best = &p;
    }
    if (!best)
        return std::nullopt;
    PlaceAim aim{ QString::fromStdString(best->name), x - best->x, y - best->y, false };
    aim.middle = std::abs(aim.dx - best->width / 2) <= std::max(2.0, best->width / 4)
            && std::abs(aim.dy - best->height / 2) <= std::max(2.0, best->height / 4);
    return aim;
}

/// @brief @p v to a tenth.
double tenth(double v)
{
    return std::round(v * 10) / 10;
}

/// @brief @p v to a hundredth: an axis's value.
double hundredth(double v)
{
    return std::round(v * 100) / 100;
}

/// @brief The button's name as the tools take it; empty for the left one, their default.
QString buttonName(int button)
{
    switch (button) {
    case 2:
        return QStringLiteral("middle");
    case 3:
        return QStringLiteral("right");
    case 4:
        return QStringLiteral("back");
    case 5:
        return QStringLiteral("forward");
    default:
        return { };
    }
}

/// @brief Whether @p key is a modifier alone, as SDL names them: "Left Ctrl", "Right Shift".
bool modifierAlone(const std::string &key)
{
    constexpr std::array<const char *, 4> kModifiers{ "Ctrl", "Shift", "Alt", "GUI" };
    return std::any_of(kModifiers.begin(), kModifiers.end(),
                       [&key](const char *m) { return key.find(m) != std::string::npos; });
}

/// @brief Whether key event @p e may type text, which a text event that follows it records
///        instead.
bool typesText(const InputEvent &e)
{
    return !e.control && !e.alt && !e.meta && (e.key.size() == 1 || e.key == "Space");
}

/// @brief Key event @p e as input_keys takes it: "Ctrl+S".
QString chordOf(const InputEvent &e)
{
    QStringList parts;
    if (e.control)
        parts << QStringLiteral("Ctrl");
    if (e.alt)
        parts << QStringLiteral("Alt");
    if (e.shift)
        parts << QStringLiteral("Shift");
    if (e.meta)
        parts << QStringLiteral("Meta");
    parts << QString::fromStdString(e.key);
    return parts.join(QLatin1Char('+'));
}

/// @brief Turns reported events into steps: the surfaces' input tools' calls (design 0183).
class StepMaker
{
public:
    /// @brief Steps that name their window if @p nameWindow, as with more than one surface.
    explicit StepMaker(bool nameWindow) : m_nameWindow(nameWindow) { }

    /// @brief Adds what @p r makes, if anything.
    void add(const Reported &r)
    {
        const InputEvent &e = r.event;
        // A key that may type is a key press unless its text comes next: a game that doesn't
        // take text input gets none (SDL_StartTextInput()).
        if (e.kind != Kind::Text || (m_typing && m_typing->surface != r.surface))
            flushTyping();
        switch (e.kind) {
        case Kind::Press:
            m_pressed[{ r.surface, e.button }] = r;
            break;
        case Kind::Release:
            release(r);
            break;
        case Kind::Wheel:
            wheel(r);
            break;
        case Kind::KeyDown:
            if (modifierAlone(e.key))
                break;
            if (typesText(e)) {
                m_typing = r;
            } else {
                appendOrMerge(r, QStringLiteral("input_keys"), QStringLiteral("keys"), chordOf(e));
            }
            break;
        case Kind::Text:
            m_typing.reset(); // the text says what the key did
            appendOrMerge(r, QStringLiteral("input_text"), QStringLiteral("text"),
                          QString::fromStdString(e.text));
            break;
        case Kind::GamepadDown:
            m_padDown[{ r.surface, e.gamepad, e.gamepadControl }] = r;
            break;
        case Kind::GamepadUp:
            padUp(r);
            break;
        case Kind::GamepadAxis:
            axis(r);
            break;
        default:
            break;
        }
    }

    /// @brief The steps made, once every event is added.
    [[nodiscard]] QJsonArray steps()
    {
        flushTyping();
        return m_steps;
    }

private:
    /// @brief The aim of pointer event @p r: at its place, else in the surface's pixels; and
    ///        its window, as append() would add it, so a merge compares like with like.
    [[nodiscard]] QJsonObject aimOf(const Reported &r) const
    {
        QJsonObject aim;
        if (r.place) {
            aim.insert(QStringLiteral("object"), r.place->name);
            if (!r.place->middle) {
                aim.insert(QStringLiteral("x"), tenth(r.place->dx));
                aim.insert(QStringLiteral("y"), tenth(r.place->dy));
            }
        } else {
            aim.insert(QStringLiteral("x"), tenth(r.event.x));
            aim.insert(QStringLiteral("y"), tenth(r.event.y));
        }
        if (m_nameWindow)
            aim.insert(QStringLiteral("window"), QString::fromStdString(r.surface));
        return aim;
    }

    /// @brief The key that may type, held back for its text, as a key press.
    void flushTyping()
    {
        if (const std::optional<Reported> typing = std::exchange(m_typing, std::nullopt)) {
            appendOrMerge(*typing, QStringLiteral("input_keys"), QStringLiteral("keys"),
                          chordOf(typing->event));
        }
    }

    /// @brief A step of @p call with @p args, from @p r.
    void append(const Reported &r, const QString &call, QJsonObject args)
    {
        if (m_nameWindow && !args.contains(QStringLiteral("window")))
            args.insert(QStringLiteral("window"), QString::fromStdString(r.surface));
        QJsonObject step{ { QStringLiteral("call"), call }, { QStringLiteral("args"), args } };
        if (m_lastAt >= 0 && r.ms - m_lastAt >= kNotedPauseMs)
            step.insert(QStringLiteral("pauseMs"), r.ms - m_lastAt);
        m_steps.append(step);
        m_lastAt = r.ms;
        m_lastSurface = r.surface;
    }

    /// @brief The last step, if it is a @p call on @p r's surface with no pause since: one
    ///        @p r may add to.
    std::optional<QJsonObject> lastToMerge(const Reported &r, const QString &call) const
    {
        if (m_steps.isEmpty() || r.surface != m_lastSurface || r.ms - m_lastAt >= kNotedPauseMs)
            return std::nullopt;
        QJsonObject last = m_steps.last().toObject();
        if (last.value(QStringLiteral("call")).toString() != call)
            return std::nullopt;
        return last;
    }

    /// @brief Replaces the last step's arguments with @p args, as of @p r.
    void replaceLastArgs(QJsonObject last, const QJsonObject &args, const Reported &r)
    {
        last.insert(QStringLiteral("args"), args);
        m_steps.replace(m_steps.size() - 1, last);
        m_lastAt = r.ms;
    }

    /// @brief A step of @p call whose @p key is @p value; added to the last one's, parted by
    ///        @p key's way, if it is the same call with no pause between.
    void appendOrMerge(const Reported &r, const QString &call, const QString &key,
                       const QString &value)
    {
        if (const auto last = lastToMerge(r, call)) {
            QJsonObject args = last->value(QStringLiteral("args")).toObject();
            const QString before = args.value(key).toString();
            // A key sequence's chords are parted by ", ", as input_keys takes them.
            args.insert(key,
                        key == QLatin1StringView("keys") ? before + QStringLiteral(", ") + value
                                                         : before + value);
            replaceLastArgs(*last, args, r);
            return;
        }
        append(r, call, { { key, value } });
    }

    /// @brief A click or a drag, from the press @p r releases.
    void release(const Reported &r)
    {
        const auto pressed = m_pressed.find({ r.surface, r.event.button });
        if (pressed == m_pressed.end())
            return; // its press was before the recording
        const Reported press = pressed->second;
        m_pressed.erase(pressed);
        QJsonObject args = aimOf(press);
        if (const QString button = buttonName(press.event.button); !button.isEmpty())
            args.insert(QStringLiteral("button"), button);
        const double moved = std::hypot(r.event.x - press.event.x, r.event.y - press.event.y);
        if (moved < kClickSlop) {
            // The second click of a double click: the first one's step says so.
            if (const auto last = lastToMerge(press, QStringLiteral("input_click"));
                last && press.event.clicks == 2) {
                QJsonObject lastArgs = last->value(QStringLiteral("args")).toObject();
                lastArgs.remove(QStringLiteral("count"));
                if (lastArgs == args) {
                    lastArgs.insert(QStringLiteral("count"), 2);
                    replaceLastArgs(*last, lastArgs, r);
                    return;
                }
            }
            append(press, QStringLiteral("input_click"), args);
            return;
        }
        if (r.place && r.place->middle) {
            args.insert(QStringLiteral("toObject"), r.place->name);
        } else {
            args.insert(QStringLiteral("toX"), tenth(r.event.x));
            args.insert(QStringLiteral("toY"), tenth(r.event.y));
        }
        append(press, QStringLiteral("input_drag"), args);
        m_lastAt = r.ms;
    }

    /// @brief A turn of the wheel; added to the last one's at the same aim.
    void wheel(const Reported &r)
    {
        const QJsonObject aim = aimOf(r);
        // The tool's deltaY scrolls down when positive; an event's turns the wheel away.
        double down = -r.event.deltaY;
        double right = r.event.deltaX;
        if (const auto last = lastToMerge(r, QStringLiteral("input_scroll"))) {
            QJsonObject args = last->value(QStringLiteral("args")).toObject();
            down += args.take(QStringLiteral("deltaY")).toDouble();
            right += args.take(QStringLiteral("deltaX")).toDouble();
            if (args == aim) {
                args.insert(QStringLiteral("deltaY"), down);
                if (right != 0)
                    args.insert(QStringLiteral("deltaX"), right);
                replaceLastArgs(*last, args, r);
                return;
            }
            down = -r.event.deltaY;
            right = r.event.deltaX;
        }
        QJsonObject args = aim;
        if (down != 0)
            args.insert(QStringLiteral("deltaY"), down);
        if (right != 0)
            args.insert(QStringLiteral("deltaX"), right);
        append(r, QStringLiteral("input_scroll"), args);
    }

    /// @brief input_gamepad's arguments for gamepad @p gamepad, with @p more.
    static QJsonObject padArgs(int gamepad, QJsonObject more)
    {
        if (gamepad != 0)
            more.insert(QStringLiteral("gamepad"), gamepad);
        return more;
    }

    /// @brief A gamepad button pressed and let go.
    void padUp(const Reported &r)
    {
        const auto down = m_padDown.find({ r.surface, r.event.gamepad, r.event.gamepadControl });
        if (down == m_padDown.end())
            return;
        const Reported press = down->second;
        m_padDown.erase(down);
        append(press, QStringLiteral("input_gamepad"),
               padArgs(press.event.gamepad,
                       { { QStringLiteral("buttons"),
                           padControlName(press.event.gamepadControl) } }));
    }

    /// @brief An axis moved: held where it went, the last of a run of moves.
    void axis(const Reported &r)
    {
        const QString name = padControlName(r.event.gamepadControl);
        if (const auto last = lastToMerge(r, QStringLiteral("input_gamepad"))) {
            QJsonObject args = last->value(QStringLiteral("args")).toObject();
            if (args.contains(QStringLiteral("axes"))
                && args.value(QStringLiteral("gamepad")).toInt(0) == r.event.gamepad) {
                QJsonObject axes = args.value(QStringLiteral("axes")).toObject();
                axes.insert(name, hundredth(r.event.value));
                args.insert(QStringLiteral("axes"), axes);
                replaceLastArgs(*last, args, r);
                return;
            }
        }
        append(r, QStringLiteral("input_gamepad"),
               padArgs(r.event.gamepad,
                       { { QStringLiteral("axes"),
                           QJsonObject{ { name, hundredth(r.event.value) } } },
                         { QStringLiteral("hold"), true } }));
    }

    bool m_nameWindow; ///< Steps name their window.
    QJsonArray m_steps; ///< The steps.
    qint64 m_lastAt = -1; ///< When the last step's last event was.
    std::string m_lastSurface; ///< The last step's surface.
    std::map<std::pair<std::string, int>, Reported> m_pressed; ///< Buttons down, by surface.
    std::optional<Reported> m_typing; ///< A key that may type, until its text comes.
    /// @brief Gamepad buttons down, by surface, gamepad and button.
    std::map<std::tuple<std::string, int, std::string>, Reported> m_padDown;
};

/// @brief The recording so far, as the Qt recorder gives it: its steps, and what it can't
///        give here, empty. Locks the recording.
QJsonObject recordingSoFar()
{
    std::vector<Reported> events;
    std::size_t notKept = 0;
    {
        RecordingState &r = recordingState();
        const std::scoped_lock lock(r.mutex);
        events = r.events;
        notKept = r.notKept;
    }
    std::size_t surfaces = 0;
    for (const auto &port : portsWithSurfaces())
        surfaces += port->surfaceNames().size();
    StepMaker maker(surfaces > 1);
    for (const Reported &e : events)
        maker.add(e);
    QJsonObject out{ { QStringLiteral("steps"), maker.steps() },
                     { QStringLiteral("loggedAfterLastStep"), QJsonArray() },
                     { QStringLiteral("secrets"), QJsonArray() } };
    if (notKept > 0)
        out.insert(QStringLiteral("eventsNotKept"), static_cast<qint64>(notKept));
    return out;
}

/// @brief Why a recording for @p owner can't start while one for @p busy is on.
QString busyBecause(Owner busy)
{
    return busy == Owner::Handover
            ? QStringLiteral("The user is showing the agent something (app_handover \"show\"); "
                             "try again when it ends")
            : QStringLiteral("sonde record is recording; try again when it has finished");
}

/// @brief Starts recording for @p owner; an error if one is on.
Expected<QJsonObject> startRecording(Owner owner)
{
    RecordingState &r = recordingState();
    const std::scoped_lock lock(r.mutex);
    // Started again by its owner, as the Qt recorder: it goes on.
    if (r.on.load() && r.owner != owner)
        return failure(busyBecause(r.owner));
    if (r.on.load())
        return QJsonObject{ { QStringLiteral("recording"), true } };
    r.owner = owner;
    r.started = Clock::now();
    r.events.clear();
    r.delivered.clear();
    r.notKept = 0;
    r.on.store(true);
    return QJsonObject{ { QStringLiteral("recording"), true } };
}

/// @brief Whether @p owner is recording; an error saying why not, if not.
Expected<void> recordingFor(Owner owner)
{
    RecordingState &r = recordingState();
    const std::scoped_lock lock(r.mutex);
    if (!r.on.load())
        return failure(QStringLiteral("Not recording: send sonde/recordStart first"));
    if (r.owner != owner)
        return failure(busyBecause(r.owner));
    return { };
}

/// @brief Stops @p owner's recording and gives it.
Expected<QJsonObject> stopRecording(Owner owner)
{
    if (const auto mine = recordingFor(owner); !mine)
        return failure(mine.error().message);
    QJsonObject out = recordingSoFar();
    RecordingState &r = recordingState();
    const std::scoped_lock lock(r.mutex);
    r.on.store(false);
    r.events.clear();
    r.delivered.clear();
    return out;
}

// --- app_handover without Qt GUI ----------------------------------------------------------

/// @brief The tools refused while the user has control, as in a Qt application.
const QSet<QString> &actingTools()
{
    static const QSet<QString> tools{
        QStringLiteral("input_click"),   QStringLiteral("input_move"),
        QStringLiteral("input_drag"),    QStringLiteral("input_scroll"),
        QStringLiteral("input_keys"),    QStringLiteral("input_text"),
        QStringLiteral("input_gamepad"), QStringLiteral("object_invoke"),
        QStringLiteral("object_set"),
    };
    return tools;
}

/// @brief Whose turn it is, and where, process-wide as the ports are.
struct Turns
{
    std::mutex mutex; ///< Guards what follows.
    Server *server = nullptr; ///< The server that has app_handover; null once destroyed.
    std::weak_ptr<PortState> port; ///< The port whose application shows the turns.
    bool userHasControl = false; ///< The user's turn.
    bool show = false; ///< The user's turn is recorded.
};

/// @brief The turns, made at first use.
Turns &turns()
{
    static Turns t;
    return t;
}

/// @brief The handover event source of @p server, if it has one.
EventSource *handoverSource(const Server &server)
{
    for (EventSource *source : server.eventSources()) {
        if (source->name() == QLatin1StringView("handover"))
            return source;
    }
    return nullptr;
}

/// @brief The schema of the handover events' data here: as Qt GUI's, without its panel.
QJsonObject handoverDataSchema()
{
    using Schema::property;
    const QJsonObject step = closedObject(
            { { QStringLiteral("call"), property(JsonType::String, QStringLiteral("The tool.")) },
              { QStringLiteral("args"),
                property(JsonType::Object, QStringLiteral("Its arguments.")) },
              { QStringLiteral("pauseMs"),
                property(JsonType::Integer, QStringLiteral("The user paused this long first.")) } },
            { QStringLiteral("call"), QStringLiteral("args") });
    return closedObject(
            { { QStringLiteral("to"),
                Schema::enumProperty({ QStringLiteral("agent") },
                                     QStringLiteral("Who has control now.")) },
              { QStringLiteral("reply"),
                property(JsonType::String,
                         QStringLiteral("What the user said, handing back; may be empty.")) },
              { QStringLiteral("steps"),
                Schema::arrayProperty(step,
                                      QStringLiteral("After app_handover 'show': what the user "
                                                     "did, as tool calls; at most 200.")) },
              { QStringLiteral("stepsLeftOut"),
                property(JsonType::Integer, QStringLiteral("Later steps left out.")) },
              { QStringLiteral("threadEnded"),
                property(JsonType::Boolean,
                         QStringLiteral("True: the thread that showed the turn ended.")) } },
            { QStringLiteral("to"), QStringLiteral("reply") });
}

/// @brief Adds @p recording's steps to @p data, at most kMaxShownSteps; returns what the
///        event's message adds: the steps, a call a line.
QString showedSteps(const QJsonObject &recording, QJsonObject &data)
{
    const QJsonArray all = recording.value(QStringLiteral("steps")).toArray();
    QJsonArray steps;
    QStringList lines;
    for (qsizetype i = 0; i < std::min(all.size(), kMaxShownSteps); ++i) {
        const QJsonObject step = all.at(i).toObject();
        steps.append(step);
        if (const qint64 paused = step.value(QStringLiteral("pauseMs")).toInteger(); paused > 0) {
            lines << QStringLiteral("  // paused %1 s")
                             .arg(static_cast<double>(paused) / 1000.0, 0, 'f', 1);
        }
        lines << QStringLiteral("  %1(%2)")
                         .arg(step.value(QStringLiteral("call")).toString(),
                              QString::fromUtf8(
                                      QJsonDocument(step.value(QStringLiteral("args")).toObject())
                                              .toJson(QJsonDocument::Compact)));
    }
    data.insert(QStringLiteral("steps"), steps);
    QString text = all.isEmpty()
            ? QStringLiteral(", and showed you nothing: no steps were recorded.")
            : QStringLiteral(", and showed you %1 step(s):\n%2")
                      .arg(all.size())
                      .arg(lines.join(QLatin1Char('\n')));
    if (all.size() > kMaxShownSteps) {
        data.insert(QStringLiteral("stepsLeftOut"), all.size() - kMaxShownSteps);
        text += QStringLiteral("\n  (%1 later step(s) left out)").arg(all.size() - kMaxShownSteps);
    }
    return text;
}

/// @brief Why control goes back to the agent.
enum class Back {
    User, ///< The user handed it back (ThreadPort::handBack()).
    ThreadEnded, ///< The thread that showed the turn ended.
    Stopped, ///< The application stopped showing turns (ThreadPort::setHandover({})).
};

/// @brief Control goes back to the agent on @p server, with @p reply, for @p why. Server's
///        thread.
void handedBack(Server &server, const QString &reply, Back why)
{
    bool show = false;
    {
        Turns &t = turns();
        const std::scoped_lock lock(t.mutex);
        if (!t.userHasControl)
            return;
        t.userHasControl = false;
        show = std::exchange(t.show, false);
    }
    ServerPrivate::get(&server)->holdTools({ }, { });
    EventSource *source = handoverSource(server);
    if (!source)
        return;
    const bool threadEnded = why == Back::ThreadEnded;
    QString message = QStringLiteral("The user handed control to the agent");
    if (threadEnded) {
        message = QStringLiteral("The thread that showed the user's turn ended, so control went "
                                 "back to the agent");
    } else if (why == Back::Stopped) {
        message = QStringLiteral("The application stopped showing turns, so control went back "
                                 "to the agent");
    }
    if (!reply.isEmpty())
        message += QStringLiteral(": \"%1\"").arg(reply);
    QJsonObject data{ { QStringLiteral("to"), QStringLiteral("agent") },
                      { QStringLiteral("reply"), reply } };
    if (threadEnded)
        data.insert(QStringLiteral("threadEnded"), true);
    if (show) {
        if (const auto recording = stopRecording(Owner::Handover))
            message += showedSteps(*recording, data);
    }
    source->emitEvent(LogLevel::Notice, message, { }, data);
}

/// @brief Calls @p port's handover function with @p turn, in its next pump. Any thread.
///        @return false if the port has ended.
bool tell(const std::shared_ptr<PortState> &port, const PortHandover &turn)
{
    return port->post({ [port, turn] { port->callHandover(turn); }, { } });
}

/// @brief Queues, on @p t's server's thread, control going back to the agent, for @p why.
///        Under t.mutex.
void queueHandedBack(const Turns &t, const std::string &reply, Back why)
{
    if (!t.server || !t.userHasControl)
        return;
    QMetaObject::invokeMethod(
            t.server,
            [server = QPointer<Server>(t.server), reply = QString::fromStdString(reply), why] {
                if (server)
                    handedBack(*server, reply, why);
            },
            Qt::QueuedConnection);
}

/// @brief app_handover, for an application without Qt GUI (design 0183).
ToolResult handover(Server &server, const QJsonObject &args)
{
    const QString to = args.value(QStringLiteral("to")).toString();
    const QString message = args.value(QStringLiteral("message")).toString();
    const bool show = to == QLatin1StringView("show");
    const bool toUser =
            show || to == QLatin1StringView("user") || to == QLatin1StringView("question");
    PortHandover turn;
    turn.message = message.toStdString();
    turn.userHasControl = toUser;
    turn.question = to == QLatin1StringView("question");
    turn.recording = show;
    turn.closed = to == QLatin1StringView("close");
    const QString since = QDateTime::currentDateTime().toString(QStringLiteral("HH:mm"));
    Turns &t = turns();
    std::shared_ptr<PortState> port;
    {
        const std::scoped_lock lock(t.mutex);
        port = t.port.lock();
        if (!port) {
            return ToolResult::error(QStringLiteral(
                    "No thread shows the turns now: the one that did ended, or the application "
                    "stopped showing them"));
        }
        if (t.userHasControl) {
            return ToolResult::error(QStringLiteral(
                    "The user has control; only they can hand it back. Wait: event_wait "
                    "{\"sources\": [\"handover\"]}."));
        }
        if (show) {
            if (const auto started = startRecording(Owner::Handover); !started)
                return ToolResult::error(started.error().message);
        }
        // Before the application learns of it, so a hand-back that comes at once counts.
        t.userHasControl = toUser;
        t.show = show;
    }
    // Not under t.mutex: posting calls the application's wake function.
    if (!tell(port, turn)) {
        const std::scoped_lock lock(t.mutex);
        t.userHasControl = false;
        t.show = false;
        if (show)
            (void)stopRecording(Owner::Handover);
        return ToolResult::error(QStringLiteral("The application's thread has ended"));
    }
    if (!toUser) {
        return ToolResult::text(turn.closed
                                        ? QStringLiteral("The application no longer shows turns.")
                                        : QStringLiteral("You have control; the application tells "
                                                         "the user you are working."));
    }
    ServerPrivate::get(&server)->holdTools(
            actingTools(),
            QStringLiteral("The user has control: you handed it to them at %1 with app_handover. "
                           "Tools that act on the application are refused until they hand it "
                           "back. Wait for your turn: event_wait {\"sources\": [\"handover\"]}.")
                    .arg(since));
    return ToolResult::text(
            show ? QStringLiteral("The user has control, and what they do is recorded; the "
                                  "application says so. Wait: event_wait {\"sources\": "
                                  "[\"handover\"], \"timeoutMs\": 600000}; the event has the "
                                  "steps they showed you, as tool calls.")
                 : QStringLiteral("The user has control; the application shows your message. "
                                  "Tools that act are refused until they hand it back. Wait: "
                                  "event_wait {\"sources\": [\"handover\"], \"timeoutMs\": "
                                  "600000}; the event has their reply."));
}

/// @brief Adds app_handover and the handover source to @p server, unless it has them.
///        Server's thread.
void addHandoverTool(Server &server)
{
    ToolDefinition def;
    def.name = QStringLiteral("app_handover");
    if (server.hasTool(def.name))
        return;
    if (!handoverSource(server)) {
        auto *source =
                new EventSource(QStringLiteral("handover"),
                                QStringLiteral("the user passing control (app_handover)"), &server);
        setEventDataSchema(source, handoverDataSchema());
        server.addEventSource(source);
    }
    def.title = QStringLiteral("Take turns");
    def.description = QStringLiteral(
            "Hand the user control with a message the application shows ('show': record their "
            "turn), or say what you are doing. Wait on 'handover' events.");
    def.inputSchema = Schema::object(
            { { QStringLiteral("to"),
                Schema::enumProperty({ QStringLiteral("user"), QStringLiteral("question"),
                                       QStringLiteral("show"), QStringLiteral("agent"),
                                       QStringLiteral("close") },
                                     QStringLiteral("Who has control.")) },
              { QStringLiteral("message"),
                Schema::property(JsonType::String, QStringLiteral("Shown.")) } },
            { QStringLiteral("to") });
    Server *s = &server;
    server.addTool(def, [s](const QJsonObject &args) { return handover(*s, args); });
}

/// @brief Queues adding app_handover on @p t's server's thread. Under t.mutex.
void queueHandoverTool(const Turns &t)
{
    if (!t.server)
        return;
    QMetaObject::invokeMethod(
            t.server,
            [server = QPointer<Server>(t.server)] {
                if (server)
                    addHandoverTool(*server);
            },
            Qt::QueuedConnection);
}

} // namespace

bool surfaceRecordingOn()
{
    return recordingState().on.load();
}

void noteDelivered(const std::string &surface, const InputEvent &event)
{
    RecordingState &r = recordingState();
    if (!r.on.load() || !kept(event.kind))
        return;
    const std::scoped_lock lock(r.mutex);
    std::deque<InputEvent> &mine = r.delivered[surface];
    mine.push_back(event);
    if (mine.size() > kMaxDelivered)
        mine.pop_front();
}

void forgetDelivered(const std::string &surface, const InputEvent &event)
{
    RecordingState &r = recordingState();
    if (!r.on.load() || !kept(event.kind))
        return;
    const std::scoped_lock lock(r.mutex);
    std::deque<InputEvent> &mine = r.delivered[surface];
    const auto it = std::find_if(mine.rbegin(), mine.rend(),
                                 [&event](const InputEvent &e) { return same(e, event); });
    if (it != mine.rend())
        mine.erase(std::next(it).base());
}

void noteUserInput(const Surface &surface, const InputEvent &event)
{
    RecordingState &r = recordingState();
    if (!r.on.load() || !kept(event.kind))
        return;
    std::optional<PlaceAim> place;
    if (event.kind == Kind::Press || event.kind == Kind::Release || event.kind == Kind::Wheel)
        place = placeAt(surface, event.x, event.y); // the application's, outside the lock
    const std::scoped_lock lock(r.mutex);
    if (!r.on.load())
        return;
    // Sonde's own, come back through the application's queue: not the user's.
    std::deque<InputEvent> &mine = r.delivered[surface.name];
    if (const auto it = std::find_if(mine.begin(), mine.end(),
                                     [&event](const InputEvent &e) { return same(event, e); });
        it != mine.end()) {
        mine.erase(it);
        return;
    }
    if (r.events.size() >= kMaxReported) {
        ++r.notKept;
        return;
    }
    const auto ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - r.started).count();
    r.events.push_back({ surface.name, event, place, static_cast<qint64>(ms) });
}

void addSurfaceRecording(Server &server)
{
    ServerPrivate *d = ServerPrivate::get(&server);
    if (d->ownMethods.contains(QStringLiteral("sonde/recordStart")))
        return; // Qt GUI's recorder
    d->addMethod(QStringLiteral("sonde/recordStart"),
                 [](const QJsonObject &) { return startRecording(Owner::Command); });
    d->addMethod(QStringLiteral("sonde/recordStop"),
                 [](const QJsonObject &) { return stopRecording(Owner::Command); });
    d->addMethod(QStringLiteral("sonde/recordSteps"),
                 [](const QJsonObject &) -> Expected<QJsonObject> {
                     if (const auto mine = recordingFor(Owner::Command); !mine)
                         return failure(mine.error().message);
                     return recordingSoFar();
                 });
}

void installSurfaceHandover(Server &server)
{
    Turns &t = turns();
    const std::scoped_lock lock(t.mutex);
    t.server = &server;
    t.userHasControl = false;
    t.show = false;
    QObject::connect(&server, &QObject::destroyed, [s = &server] {
        Turns &turnsNow = turns();
        const std::scoped_lock destroyedLock(turnsNow.mutex);
        if (turnsNow.server == s)
            turnsNow.server = nullptr;
    });
    if (t.port.lock())
        queueHandoverTool(t);
}

void portHasHandover(const std::shared_ptr<PortState> &port)
{
    Turns &t = turns();
    const std::scoped_lock lock(t.mutex);
    t.port = port;
    queueHandoverTool(t);
}

void portHandedBack(const std::shared_ptr<PortState> &port, const std::string &reply)
{
    Turns &t = turns();
    const std::scoped_lock lock(t.mutex);
    if (t.port.lock() == port)
        queueHandedBack(t, reply, Back::User);
}

void portEnding(const std::shared_ptr<PortState> &port)
{
    Turns &t = turns();
    const std::scoped_lock lock(t.mutex);
    if (t.port.lock() == port)
        queueHandedBack(t, { }, Back::ThreadEnded);
}

void portStoppedTurns(const std::shared_ptr<PortState> &port)
{
    Turns &t = turns();
    const std::scoped_lock lock(t.mutex);
    if (t.port.lock() != port)
        return;
    queueHandedBack(t, { }, Back::Stopped);
    t.port.reset();
}

} // namespace Sonde::Detail
