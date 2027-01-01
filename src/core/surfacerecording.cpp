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
#include <set>
#include <tuple>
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
/// @brief How long a key, gamepad button or still mouse button is down before it is a hold,
///        not a tap, in milliseconds (designs 0184, 0185).
constexpr qint64 kHoldMs = 250;
/// @brief The shortest wait under a hold that a step keeps, in milliseconds: less is the
///        same moment.
constexpr qint64 kHeldWaitMs = 10;
/// @brief How near 0 a stick or trigger is at rest (design 0184).
constexpr double kAxisRest = 0.1;
/// @brief How far a stick comes back from where it went before that is a turn.
constexpr double kAxisTurn = 0.1;
/// @brief The longest a stick's movement goes without a step, in milliseconds.
constexpr qint64 kAxisStepMs = 250;
/// @brief How close in time moves of a gamepad's axes are to share a step, in milliseconds.
constexpr qint64 kAxesTogetherMs = 50;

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

/// @brief What a recording's events become, found looking ahead (design 0184): the holds,
///        and the moves of a stick that make steps. By an event's index.
struct EventPlan
{
    std::set<std::size_t> holds; ///< A key, gamepad or mouse button's press that is a hold.
    std::map<std::size_t, std::size_t> releases; ///< A hold's release, to its press.
    std::set<std::size_t> repeats; ///< A held key's repeated press.
    std::set<std::size_t> axisSteps; ///< An axis's move that is a step.
};

/// @brief Whether the next event of @p events after @p i on its surface is text: what key
///        press @p i typed.
bool textFollows(const std::vector<Reported> &events, std::size_t i)
{
    for (std::size_t j = i + 1; j < events.size(); ++j) {
        if (events.at(j).surface == events.at(i).surface)
            return events.at(j).event.kind == Kind::Text;
    }
    return false;
}

/// @brief Finds @p events' mouse buttons held still (design 0185): down for kHoldMs or more,
///        let go within a click's reach of where they went down.
void findButtonHolds(const std::vector<Reported> &events, EventPlan &plan)
{
    std::map<std::pair<std::string, int>, std::size_t> down; ///< By surface and button.
    for (std::size_t i = 0; i < events.size(); ++i) {
        const Reported &r = events.at(i);
        const InputEvent &e = r.event;
        if (e.kind == Kind::Press) {
            down[{ r.surface, e.button }] = i;
            continue;
        }
        if (e.kind != Kind::Release)
            continue;
        const auto it = down.find({ r.surface, e.button });
        if (it == down.end())
            continue; // pressed before the recording
        const std::size_t press = it->second;
        down.erase(it);
        const InputEvent &p = events.at(press).event;
        if (r.ms - events.at(press).ms >= kHoldMs
            && std::hypot(e.x - p.x, e.y - p.y) < kClickSlop) {
            plan.holds.insert(press);
            plan.releases[i] = press;
        }
    }
}

/// @brief Finds @p events' holds: a key that types nothing, or a gamepad button, down for
///        kHoldMs or more; and a mouse button held still.
void findHolds(const std::vector<Reported> &events, EventPlan &plan)
{
    findButtonHolds(events, plan);
    // What is down, by surface and key, or surface, gamepad and button: its press, and
    // whether it typed.
    std::map<std::tuple<std::string, int, std::string>, std::pair<std::size_t, bool>> down;
    for (std::size_t i = 0; i < events.size(); ++i) {
        const Reported &r = events.at(i);
        const InputEvent &e = r.event;
        const bool pad = e.kind == Kind::GamepadDown || e.kind == Kind::GamepadUp;
        if (!pad && e.kind != Kind::KeyDown && e.kind != Kind::KeyUp)
            continue;
        const auto key = pad ? std::make_tuple(r.surface, e.gamepad, e.gamepadControl)
                             : std::make_tuple(r.surface, -1, e.key);
        if (e.kind == Kind::KeyDown || e.kind == Kind::GamepadDown) {
            if (down.count(key) != 0) {
                plan.repeats.insert(i); // a key held repeats
                continue;
            }
            down.emplace(key, std::make_pair(i, !pad && typesText(e) && textFollows(events, i)));
            continue;
        }
        const auto it = down.find(key);
        if (it == down.end())
            continue; // pressed before the recording
        const auto [press, typed] = it->second;
        down.erase(it);
        if (!typed && !modifierAlone(e.key) && r.ms - events.at(press).ms >= kHoldMs) {
            plan.holds.insert(press);
            plan.releases[i] = press;
        }
    }
}

/// @brief Finds the moves of a recording's sticks and triggers that make steps: where one
///        turns back, where it comes to rest, and one at least each kAxisStepMs.
class AxisSteps
{
public:
    /// @brief For @p events, into @p plan.
    AxisSteps(const std::vector<Reported> &events, EventPlan &plan) : m_events(events), m_plan(plan)
    {
    }

    /// @brief Finds them.
    void find()
    {
        for (std::size_t i = 0; i < m_events.size(); ++i) {
            const Reported &r = m_events.at(i);
            if (r.event.kind != Kind::GamepadAxis)
                continue;
            auto [it, added] = m_axes.try_emplace(
                    std::make_tuple(r.surface, r.event.gamepad, r.event.gamepadControl));
            if (added)
                it->second.keptAt = r.ms;
            moved(it->second, i);
        }
        // Where each went last, if it didn't stop there.
        for (const auto &entry : m_axes) {
            const Axis &a = entry.second;
            if (a.far && value(*a.far) != a.kept)
                m_plan.axisSteps.insert(*a.far);
        }
    }

private:
    /// @brief One axis's moves so far.
    struct Axis
    {
        double kept = 0; ///< The value of its last step; at rest when it starts.
        qint64 keptAt = 0; ///< When.
        std::optional<std::size_t> far; ///< The move furthest from kept since, if any.
    };

    /// @brief Event @p i's value, 0 at rest.
    [[nodiscard]] double value(std::size_t i) const
    {
        const double v = m_events.at(i).event.value;
        return std::abs(v) < kAxisRest ? 0.0 : v;
    }

    /// @brief Event @p i of axis @p a makes a step.
    void keep(Axis &a, std::size_t i)
    {
        m_plan.axisSteps.insert(i);
        a.kept = value(i);
        a.keptAt = m_events.at(i).ms;
        a.far.reset();
    }

    /// @brief Axis @p a moved, in event @p i.
    void moved(Axis &a, std::size_t i)
    {
        const double v = value(i);
        // Back from the furthest by kAxisTurn: that was a turn.
        if (a.far) {
            const double went = value(*a.far) - a.kept;
            const double back = v - value(*a.far);
            if (went * back < 0 && std::abs(back) >= kAxisTurn)
                keep(a, *a.far);
        }
        if (v == 0.0) {
            if (a.kept != 0.0)
                keep(a, i);
            a.far.reset();
            return;
        }
        if (!a.far || std::abs(v - a.kept) >= std::abs(value(*a.far) - a.kept))
            a.far = i;
        if (m_events.at(i).ms - a.keptAt >= kAxisStepMs)
            keep(a, *a.far);
    }

    const std::vector<Reported> &m_events; ///< The recording's events.
    EventPlan &m_plan; ///< Where the steps go.
    std::map<std::tuple<std::string, int, std::string>, Axis>
            m_axes; ///< By surface, gamepad, axis.
};

/// @brief Turns reported events into steps: the surfaces' input tools' calls (design 0183).
class StepMaker
{
public:
    /// @brief Steps that name their window if @p nameWindow, as with more than one surface.
    explicit StepMaker(bool nameWindow) : m_nameWindow(nameWindow) { }

    /// @brief The steps @p events make.
    [[nodiscard]] QJsonArray make(const std::vector<Reported> &events)
    {
        findHolds(events, m_plan);
        AxisSteps(events, m_plan).find();
        for (std::size_t i = 0; i < events.size(); ++i) {
            if (const auto release = m_plan.releases.find(i); release != m_plan.releases.end()) {
                releaseHold(events.at(i), events.at(release->second));
            } else {
                add(events.at(i), i);
            }
        }
        flushTyping();
        return m_steps;
    }

private:
    /// @brief Adds what @p r, the event at @p index, makes, if anything.
    void add(const Reported &r, std::size_t index)
    {
        const InputEvent &e = r.event;
        if (m_plan.repeats.count(index) != 0)
            return;
        // A key that may type is a key press unless its text comes next: a game that doesn't
        // take text input gets none (SDL_StartTextInput()).
        if (e.kind != Kind::Text || (m_typing && m_typing->surface != r.surface))
            flushTyping();
        if (m_plan.holds.count(index) != 0) {
            hold(r);
            return;
        }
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
            if (m_plan.axisSteps.count(index) != 0)
                axis(r);
            break;
        default:
            break;
        }
    }

    /// @brief input_click's arguments for mouse button press @p r, with @p more.
    [[nodiscard]] QJsonObject buttonArgs(const Reported &r, const QJsonObject &more) const
    {
        QJsonObject args = aimOf(r);
        if (const QString button = buttonName(r.event.button); !button.isEmpty())
            args.insert(QStringLiteral("button"), button);
        for (auto it = more.begin(); it != more.end(); ++it)
            args.insert(it.key(), it.value());
        return args;
    }

    /// @brief A hold's press, @p r: its tool's call with "hold" (designs 0184, 0185).
    void hold(const Reported &r)
    {
        const InputEvent &e = r.event;
        if (e.kind == Kind::Press) {
            append(r, QStringLiteral("input_click"),
                   buttonArgs(r, { { QStringLiteral("hold"), true } }));
        } else if (e.kind == Kind::KeyDown) {
            append(r, QStringLiteral("input_keys"),
                   { { QStringLiteral("keys"), chordOf(e) }, { QStringLiteral("hold"), true } });
        } else {
            append(r, QStringLiteral("input_gamepad"),
                   padArgs(e.gamepad,
                           { { QStringLiteral("buttons"), padControlName(e.gamepadControl) },
                             { QStringLiteral("hold"), true } }));
        }
        ++m_held;
    }

    /// @brief A hold's release, @p r, of the hold @p press began.
    void releaseHold(const Reported &r, const Reported &press)
    {
        flushTyping();
        const InputEvent &e = press.event;
        if (e.kind == Kind::Press) {
            // Where the pointer is: it went down there, and moved less than a click's reach.
            QJsonObject args{ { QStringLiteral("release"), true } };
            if (const QString button = buttonName(e.button); !button.isEmpty())
                args.insert(QStringLiteral("button"), button);
            append(r, QStringLiteral("input_click"), args);
        } else if (e.kind == Kind::KeyDown) {
            append(r, QStringLiteral("input_keys"),
                   { { QStringLiteral("keys"), chordOf(e) }, { QStringLiteral("release"), true } });
        } else {
            append(r, QStringLiteral("input_gamepad"),
                   padArgs(e.gamepad,
                           { { QStringLiteral("buttons"), padControlName(e.gamepadControl) },
                             { QStringLiteral("release"), true } }));
        }
        --m_held;
    }

    /// @brief Whether something is held: a key, a gamepad or mouse button, or a stick off rest.
    [[nodiscard]] bool held() const
    {
        return m_held > 0 || std::any_of(m_axes.begin(), m_axes.end(), [](const auto &axis) {
                   return axis.second != 0.0;
               });
    }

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
        const qint64 waited = m_lastAt >= 0 ? r.ms - m_lastAt : 0;
        // Under a hold the wait is part of what the user did, and the replay keeps it
        // (design 0184); otherwise only a long pause is noted.
        if (held() && waited >= kHeldWaitMs) {
            step.insert(QStringLiteral("pauseMs"), waited);
            step.insert(QStringLiteral("held"), true);
        } else if (waited >= kNotedPauseMs) {
            step.insert(QStringLiteral("pauseMs"), waited);
        }
        m_steps.append(step);
        m_lastAt = r.ms;
        m_lastSurface = r.surface;
    }

    /// @brief The last step, if it is a @p call on @p r's surface with no pause since: one
    ///        @p r may add to.
    std::optional<QJsonObject> lastToMerge(const Reported &r, const QString &call) const
    {
        // Under a hold, each step keeps its own wait.
        if (m_steps.isEmpty() || r.surface != m_lastSurface || r.ms - m_lastAt >= kNotedPauseMs
            || held()) {
            return std::nullopt;
        }
        QJsonObject last = m_steps.last().toObject();
        const QJsonObject args = last.value(QStringLiteral("args")).toObject();
        if (last.value(QStringLiteral("call")).toString() != call
            || args.contains(QStringLiteral("hold")) || args.contains(QStringLiteral("release"))) {
            return std::nullopt;
        }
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

    /// @brief An axis moved to a turn or a rest (design 0184): held where it went; with
    ///        the gamepad's other axes that moved in the same moment.
    void axis(const Reported &r)
    {
        const QString name = padControlName(r.event.gamepadControl);
        const double v = std::abs(r.event.value) < kAxisRest ? 0.0 : hundredth(r.event.value);
        const auto at = std::make_tuple(r.surface, r.event.gamepad, r.event.gamepadControl);
        if (!m_steps.isEmpty() && r.surface == m_lastSurface && r.ms - m_lastAt < kAxesTogetherMs) {
            const QJsonObject last = m_steps.last().toObject();
            QJsonObject args = last.value(QStringLiteral("args")).toObject();
            QJsonObject axes = args.value(QStringLiteral("axes")).toObject();
            if (last.value(QStringLiteral("call")).toString() == QLatin1StringView("input_gamepad")
                && args.contains(QStringLiteral("axes")) && !axes.contains(name)
                && args.value(QStringLiteral("gamepad")).toInt(0) == r.event.gamepad) {
                axes.insert(name, v);
                args.insert(QStringLiteral("axes"), axes);
                replaceLastArgs(last, args, r);
                m_axes[at] = v;
                return;
            }
        }
        append(r, QStringLiteral("input_gamepad"),
               padArgs(r.event.gamepad,
                       { { QStringLiteral("axes"), QJsonObject{ { name, v } } },
                         { QStringLiteral("hold"), true } }));
        m_axes[at] = v;
    }

    bool m_nameWindow; ///< Steps name their window.
    QJsonArray m_steps; ///< The steps.
    qint64 m_lastAt = -1; ///< When the last step's last event was.
    std::string m_lastSurface; ///< The last step's surface.
    std::map<std::pair<std::string, int>, Reported> m_pressed; ///< Buttons down, by surface.
    std::optional<Reported> m_typing; ///< A key that may type, until its text comes.
    EventPlan m_plan; ///< What the events become, found looking ahead.
    int m_held = 0; ///< Keys, gamepad buttons and mouse buttons held.
    /// @brief Each axis's value as its last step left it, by surface, gamepad and axis.
    std::map<std::tuple<std::string, int, std::string>, double> m_axes;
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
    QJsonObject out{ { QStringLiteral("steps"), maker.make(events) },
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
    /// @brief When the user last handed back (ThreadPort::handBack()), for takeControl()'s
    ///        guard; empty before the first.
    std::optional<Clock::time_point> handedBackAt;
};

/// @brief How long after the user hands back a takeControl() is taken for the second click
///        of a double click and ignored, as the Qt panel's buttons are (design 0084, 0186).
constexpr std::chrono::milliseconds kTakeControlGuard{ 500 };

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
                property(JsonType::Integer, QStringLiteral("The user paused this long first.")) },
              { QStringLiteral("held"),
                property(JsonType::Boolean,
                         QStringLiteral("True: something was held during the pause; replay "
                                        "waits it.")) } },
            { QStringLiteral("call"), QStringLiteral("args") });
    return closedObject(
            { { QStringLiteral("to"),
                Schema::enumProperty({ QStringLiteral("agent"), QStringLiteral("user") },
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
            lines << (step.value(QStringLiteral("held")).toBool()
                              ? QStringLiteral("  // held %1 ms").arg(paused)
                              : QStringLiteral("  // paused %1 s")
                                        .arg(static_cast<double>(paused) / 1000.0, 0, 'f', 1));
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

bool tell(const std::shared_ptr<PortState> &port, const PortHandover &turn); // below

/// @brief Control goes back to the agent on @p server, with @p reply, for @p why. Server's
///        thread.
void handedBack(Server &server, const QString &reply, Back why)
{
    bool show = false;
    std::shared_ptr<PortState> port;
    {
        Turns &t = turns();
        const std::scoped_lock lock(t.mutex);
        if (!t.userHasControl)
            return;
        t.userHasControl = false;
        show = std::exchange(t.show, false);
        port = t.port.lock();
    }
    // The application shows the agent's turn now, as at each change of turn: its user
    // handed back, and nothing else would tell it (rough edges, 2027-01-01). A thread that
    // ended, or an application that stopped showing turns, has nothing to show it on.
    if (port && why == Back::User)
        (void)tell(port, PortHandover{ });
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

/// @brief The user took control (ThreadPort::takeControl()) at @p since: the agent's acting
///        tools wait, and the handover event says so. Server's thread.
void tookControl(Server &server, const QString &since)
{
    ServerPrivate::get(&server)->holdTools(
            actingTools(),
            QStringLiteral("The user has control: they took it back at %1 in the application. "
                           "Tools that act on the application are refused until they hand it "
                           "back. Wait for your turn: event_wait {\"sources\": [\"handover\"]}.")
                    .arg(since));
    if (EventSource *source = handoverSource(server)) {
        source->emitEvent(LogLevel::Notice, QStringLiteral("The user took control back"), { },
                          QJsonObject{ { QStringLiteral("to"), QStringLiteral("user") },
                                       { QStringLiteral("reply"), QString() } });
    }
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
    if (t.port.lock() != port)
        t.handedBackAt.reset(); // another port's user handed back
    t.port = port;
    queueHandoverTool(t);
}

void portHandedBack(const std::shared_ptr<PortState> &port, const std::string &reply)
{
    Turns &t = turns();
    const std::scoped_lock lock(t.mutex);
    if (t.port.lock() != port)
        return;
    if (t.userHasControl)
        t.handedBackAt = Clock::now();
    queueHandedBack(t, reply, Back::User);
}

bool portTakesControl(const std::shared_ptr<PortState> &port)
{
    Turns &t = turns();
    {
        const std::scoped_lock lock(t.mutex);
        if (!t.server || t.port.lock() != port || t.userHasControl)
            return false;
        if (t.handedBackAt && Clock::now() - *t.handedBackAt < kTakeControlGuard)
            return false;
        // Before the server hears of it, so app_handover refuses meanwhile; a hand-back
        // queued after this is handled after it.
        t.userHasControl = true;
        t.show = false;
        QMetaObject::invokeMethod(
                t.server,
                [server = QPointer<Server>(t.server),
                 since = QDateTime::currentDateTime().toString(QStringLiteral("HH:mm"))] {
                    if (server)
                        tookControl(*server, since);
                },
                Qt::QueuedConnection);
    }
    // Not under t.mutex: posting calls the application's wake function.
    PortHandover turn;
    turn.userHasControl = true;
    turn.tookControl = true;
    (void)tell(port, turn);
    return true;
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
