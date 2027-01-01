/// @file surfacetools.cpp
/// @brief The input and window tools for a Surface, a window an application draws without
///        Qt GUI (design 0158): events delivered on the surface's thread, one per pump().

#include "inputchanges_p.h"
#include "pngwriter_p.h"
#include "server_p.h"
#include "surfacetools_p.h"
#include "surfacerecording_p.h"
#include "screenshotregion_p.h"
#include "threadport_p.h"
#include <sonde/schema.h>
#include <sonde/server.h>

#include <QtCore/QJsonArray>
#include <QtCore/QPointer>
#include <QtCore/QTimer>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace Sonde::Detail {

namespace {

/// @brief Whether a port has had a surface, or one that takes gamepads, and what waits for
///        one; process-wide.
struct SurfacesSeen
{
    std::mutex mutex; ///< Guards what follows.
    bool seen = false; ///< Such a surface has been added.
    std::vector<std::function<void()>> waiting; ///< Called at the first.
};

/// @brief The process's SurfacesSeen, for any surface or, with @p gamepads, for one that
///        takes gamepads (design 0176). Never destroyed: a surface may be added during exit.
SurfacesSeen &surfacesSeen(bool gamepads)
{
    static auto *any = new SurfacesSeen;
    static auto *pads = new SurfacesSeen;
    return gamepads ? *pads : *any;
}

/// @brief Calls @p callback at the first surface, or the first that takes gamepads with
///        @p gamepads, or now if there has been one.
void whenSurface(bool gamepads, std::function<void()> callback)
{
    SurfacesSeen &s = surfacesSeen(gamepads);
    {
        const std::scoped_lock lock(s.mutex);
        if (!s.seen) {
            s.waiting.push_back(std::move(callback));
            return;
        }
    }
    callback();
}

/// @brief A surface found by name: its port and its name.
struct Found
{
    std::shared_ptr<PortState> port; ///< The port it is on.
    std::string name; ///< Its name.
    bool takesInput = false; ///< Whether it has an input function (design 0169).
    int gamepads = 0; ///< How many gamepads it takes (design 0176).
};

/// @brief The names of @p surfaces, for an error: "'window', 'world'", or "none".
QString surfaceList(const std::vector<Found> &surfaces)
{
    QStringList names;
    for (const Found &f : surfaces)
        names << QStringLiteral("'%1'").arg(QString::fromStdString(f.name));
    return names.isEmpty() ? QStringLiteral("none") : names.join(QStringLiteral(", "));
}

/// @brief The key downs held on one surface, and the port that shows it.
struct HeldOn
{
    /// @brief The port: a port that ended may leave its address to a new one, which
    ///        doesn't have its keys.
    std::weak_ptr<PortState> port;
    /// @brief Key downs, and mouse button presses held (design 0185), in the order they went
    ///        down.
    std::vector<InputEvent> keys;
    /// @brief Its gamepads' state, from input_gamepad (design 0176): GamepadAdded for each
    ///        one connected, GamepadDown for each button held, and GamepadAxis for each axis
    ///        held away from 0.
    std::vector<InputEvent> pads;
};

/// @brief The keys held down on each surface by input_keys' hold (design 0163), by port and
///        name; process-wide.
struct HeldKeys
{
    std::mutex mutex; ///< Guards what follows.
    /// @brief Each surface's key downs not yet let up.
    std::map<std::pair<const PortState *, std::string>, HeldOn> keys;
};

/// @brief The process's HeldKeys. Never destroyed, as surfacesSeen().
HeldKeys &heldKeys()
{
    static auto *h = new HeldKeys;
    return *h;
}

/// @brief What is held on surface @p name of @p port: its keys, or with @p pads its
///        gamepads' state.
std::vector<InputEvent> heldOn(const std::shared_ptr<PortState> &port, const std::string &name,
                               bool pads = false)
{
    HeldKeys &h = heldKeys();
    const std::scoped_lock lock(h.mutex);
    const auto at = h.keys.find({ port.get(), name });
    if (at == h.keys.end())
        return { };
    if (at->second.port.lock() != port) {
        h.keys.erase(at); // an ended port's, at the address this one has now
        return { };
    }
    return pads ? at->second.pads : at->second.keys;
}

/// @brief Whether @p event is a gamepad's.
bool isGamepad(const InputEvent &event)
{
    using Kind = InputEvent::Kind;
    switch (event.kind) {
    case Kind::GamepadAdded:
    case Kind::GamepadRemoved:
    case Kind::GamepadDown:
    case Kind::GamepadUp:
    case Kind::GamepadAxis:
        return true;
    default:
        return false;
    }
}

/// @brief Sets what is held on surface @p name of @p port from @p held: its key downs, or
///        with @p pads its gamepads' state.
void setHeld(const std::shared_ptr<PortState> &port, const std::string &name,
             const std::vector<InputEvent> &held, bool pads = false)
{
    std::vector<InputEvent> kept;
    std::copy_if(held.begin(), held.end(), std::back_inserter(kept), [pads](const InputEvent &e) {
        return pads ? isGamepad(e)
                    : e.kind == InputEvent::Kind::KeyDown || e.kind == InputEvent::Kind::Press;
    });
    HeldKeys &h = heldKeys();
    const std::scoped_lock lock(h.mutex);
    const auto at = h.keys.find({ port.get(), name });
    HeldOn on;
    if (at != h.keys.end() && at->second.port.lock() == port)
        on = at->second;
    on.port = port;
    (pads ? on.pads : on.keys) = std::move(kept);
    if (on.keys.empty() && on.pads.empty()) {
        h.keys.erase({ port.get(), name });
    } else {
        h.keys[{ port.get(), name }] = std::move(on);
    }
}

/// @brief The keys in @p held, without the mouse buttons.
std::vector<InputEvent> keysOf(const std::vector<InputEvent> &held)
{
    std::vector<InputEvent> keys;
    std::copy_if(held.begin(), held.end(), std::back_inserter(keys),
                 [](const InputEvent &e) { return e.kind == InputEvent::Kind::KeyDown; });
    return keys;
}

/// @brief The names of the keys in @p held: "W, Left Shift".
QString heldNames(const std::vector<InputEvent> &held)
{
    QStringList names;
    for (const InputEvent &e : held) {
        if (e.kind == InputEvent::Kind::KeyDown)
            names << QString::fromStdString(e.key);
    }
    return names.join(QStringLiteral(", "));
}

/// @brief The mouse button named @p number, as the tools take it.
QString buttonText(int number)
{
    static const std::array<const char *, 6> names{
        "", "left", "middle", "right", "back", "forward"
    };
    return number >= 1 && number <= 5
            ? QString::fromLatin1(names.at(static_cast<std::size_t>(number)))
            : QString::number(number);
}

/// @brief The mouse buttons held in @p held (design 0185): "left, right".
QString heldButtons(const std::vector<InputEvent> &held)
{
    QStringList names;
    for (const InputEvent &e : held) {
        if (e.kind == InputEvent::Kind::Press)
            names << buttonText(e.button);
    }
    return names.join(QStringLiteral(", "));
}

/// @brief The press of mouse button @p button that @p held has down, if any.
const InputEvent *heldPress(const std::vector<InputEvent> &held, int button)
{
    const auto at = std::find_if(held.begin(), held.end(), [button](const InputEvent &e) {
        return e.kind == InputEvent::Kind::Press && e.button == button;
    });
    return at == held.end() ? nullptr : &*at;
}

/// @brief Forgets the keys held on surfaces that aren't in @p all: removed, or on a port that
///        ended, whose keys there is nothing left to let up on.
void forgetGoneSurfaces(const std::vector<Found> &all)
{
    HeldKeys &h = heldKeys();
    const std::scoped_lock lock(h.mutex);
    for (auto at = h.keys.begin(); at != h.keys.end();) {
        const auto owner = at->second.port.lock();
        const bool shown = owner && std::any_of(all.begin(), all.end(), [&](const Found &f) {
                               return f.port == owner && f.name == at->first.second;
                           });
        at = shown ? std::next(at) : h.keys.erase(at);
    }
}

/// @brief What a tool needs of the surface it finds.
enum class Needs {
    Any, ///< Any surface: window_screenshot.
    Input, ///< One with an input function: the input tools (design 0169).
    Gamepads, ///< One that takes gamepads: input_gamepad (design 0176).
};

/// @brief For input_gamepad: the surface @p window names, of @p all, if it is one of @p pads,
///        those that take gamepads; with none named, the only one of those.
std::optional<Found> findGamepadSurface(const QString &window, const std::vector<Found> &all,
                                        const std::vector<Found> &pads, QString *error)
{
    const QString those = pads.empty()
            ? QStringLiteral("No surface takes gamepads now.")
            : QStringLiteral("The surfaces that take gamepads are %1.").arg(surfaceList(pads));
    if (window.isEmpty()) {
        if (pads.size() == 1)
            return pads.front();
        if (all.empty()) {
            *error = QStringLiteral("The application shows no surface now");
        } else if (pads.empty()) {
            *error = those;
        } else {
            *error = QStringLiteral("Name a window: ") + those;
        }
        return std::nullopt;
    }
    for (const Found &f : all) {
        if (QString::fromStdString(f.name) != window)
            continue;
        if (f.gamepads > 0)
            return f;
        *error = QStringLiteral("Surface '%1' takes no gamepads. %2").arg(window, those);
        return std::nullopt;
    }
    *error = QStringLiteral("No surface '%1': the surfaces are %2").arg(window, surfaceList(all));
    return std::nullopt;
}

/// @brief The surface @p window names; with none named, the only one, of those that take
///        input if @p needs says so. @p error says why there is none.
std::optional<Found> findSurface(const QString &window, Needs needs, QString *error)
{
    std::vector<Found> all;
    std::vector<Found> taking; // those that take input
    std::vector<Found> pads; // those that take gamepads
    for (const auto &port : portsWithSurfaces()) {
        for (const auto &s : port->surfaceInputs()) {
            all.push_back({ port, s.name, s.input, s.gamepads });
            if (s.input)
                taking.push_back(all.back());
            if (s.gamepads > 0)
                pads.push_back(all.back());
        }
    }
    forgetGoneSurfaces(all);
    if (needs == Needs::Gamepads)
        return findGamepadSurface(window, all, pads, error);
    const std::vector<Found> &candidates = needs == Needs::Input ? taking : all;
    if (window.isEmpty()) {
        if (candidates.size() == 1)
            return candidates.front();
        if (all.empty()) {
            *error = QStringLiteral("The application shows no surface now");
        } else if (candidates.empty()) {
            *error = QStringLiteral("No surface takes input; the surfaces are for "
                                    "window_screenshot only: %1")
                             .arg(surfaceList(all));
        } else {
            *error = QStringLiteral("Name a window: the surfaces%1 are %2")
                             .arg(needs == Needs::Input ? QStringLiteral(" that take input")
                                                        : QString(),
                                  surfaceList(candidates));
        }
        return std::nullopt;
    }
    for (const Found &f : all) {
        if (QString::fromStdString(f.name) != window)
            continue;
        if (needs == Needs::Input && !f.takesInput) {
            *error = QStringLiteral("Surface '%1' takes no input: it is for window_screenshot "
                                    "only. %2")
                             .arg(window,
                                  taking.empty() ? QStringLiteral("No surface takes input.")
                                                 : QStringLiteral("The surfaces that take "
                                                                  "input are %1.")
                                                           .arg(surfaceList(taking)));
            return std::nullopt;
        }
        return f;
    }
    *error = QStringLiteral("No surface '%1': the surfaces are %2").arg(window, surfaceList(all));
    return std::nullopt;
}

/// @brief The surfaces taking a tool's events now, so that a second tool waits its turn
///        rather than mixing its events with the first's; process-wide.
struct Busy
{
    std::mutex mutex; ///< Guards what follows.
    /// @brief Each busy surface, by port and name: the tool, and the claim's number.
    std::map<std::pair<const PortState *, std::string>, std::pair<QString, std::uint64_t>> tools;
    std::uint64_t next = 0; ///< The number of the next claim.
};

/// @brief The process's Busy. Never destroyed, as surfacesSeen().
Busy &busy()
{
    static auto *b = new Busy;
    return *b;
}

/// @brief Claims surface @p name of @p port for @p tool's events. @return the claim, or
///        nothing, with the tool that has it in @p holder.
std::optional<std::uint64_t> claimSurface(const PortState *port, const std::string &name,
                                          const QString &tool, QString *holder)
{
    Busy &b = busy();
    const std::scoped_lock lock(b.mutex);
    const auto [at, added] = b.tools.try_emplace({ port, name }, tool, b.next + 1);
    if (!added) {
        *holder = at->second.first;
        return std::nullopt;
    }
    return ++b.next;
}

/// @brief Ends claim @p claim of surface @p name of @p port, if it still has it.
void releaseSurface(const PortState *port, const std::string &name, std::uint64_t claim)
{
    Busy &b = busy();
    const std::scoped_lock lock(b.mutex);
    if (const auto at = b.tools.find({ port, name });
        at != b.tools.end() && at->second.second == claim)
        b.tools.erase(at);
}

/// @brief The most events and empty pumps one call delivers.
constexpr std::size_t kMaxSteps = 100000;

/// @brief SDL's number of the button @p name; 0 if it isn't one.
int buttonNumber(const QString &name)
{
    if (name.isEmpty() || name == QLatin1String("left"))
        return 1;
    if (name == QLatin1String("middle"))
        return 2;
    if (name == QLatin1String("right"))
        return 3;
    if (name == QLatin1String("back"))
        return 4;
    if (name == QLatin1String("forward"))
        return 5;
    return 0;
}

/// @brief The modifiers in @p value, an array of "shift", "ctrl"/"control", "alt", "meta",
///        set on @p event. @return false, with @p error, for a name that isn't one.
bool setModifiers(const QJsonValue &value, InputEvent &event, QString *error)
{
    for (const auto &v : value.toArray()) {
        const QString m = v.toString().toLower();
        if (m == QLatin1String("shift")) {
            event.shift = true;
        } else if (m == QLatin1String("ctrl") || m == QLatin1String("control")) {
            event.control = true;
        } else if (m == QLatin1String("alt")) {
            event.alt = true;
        } else if (m == QLatin1String("meta")) {
            event.meta = true;
        } else {
            *error = QStringLiteral("Unknown modifier '%1': shift, ctrl, alt or meta")
                             .arg(v.toString());
            return false;
        }
    }
    return true;
}

/// @brief One step of a delivery: an event, or a pump with none (a button held).
using Step = std::optional<InputEvent>;

/// @brief How one step went.
struct StepDone
{
    InputEvent::Kind kind = InputEvent::Kind::Move; ///< Its event's kind.
    bool taken = false; ///< The application said it took it.
    std::string error; ///< What the surface's function threw, if it did.
    QString where; ///< Where its event was: " at (20, 20)", " of 'Space'", or empty.
};

/// @brief Where a mouse tool aims, as the agent said it: a place, a point in a space, or a
///        point in the surface's pixels.
struct Aim
{
    QString place; ///< A place's name ("object"), or empty.
    QString space; ///< A space's name ("space"), or empty for the surface's pixels.
    double x = 0; ///< In the space, or from the place's left edge.
    double y = 0; ///< Likewise.
    bool hasPoint = false; ///< x, y were given: for a place, without them, its middle.
};

/// @brief A delivery of steps, one per pump(), shared by the port's thread and the call's.
struct Delivery
{
    /// @brief The steps. Set before the first is posted; after that, only the port's thread
    ///        uses them, which places a mouse tool's steps where its aims are, at the first.
    std::vector<std::optional<InputEvent>> steps;
    std::mutex mutex; ///< Guards what follows.
    std::optional<SurfacePoint> start; ///< Where a mouse tool's aim was, in pixels.
    std::optional<SurfacePoint> end; ///< Where a drag's end was, in pixels.
    std::optional<Values> firstNow; ///< The surface's now() at the first event.
    std::optional<Values> lastNow; ///< Its now() at the last.
    /// @brief The port's objects before the first event and after the last (design 0130's
    ///        "Changed:", for a port).
    std::optional<std::vector<std::pair<std::string, Values>>> before;
    std::optional<std::vector<std::pair<std::string, Values>>> after; ///< Likewise.
    bool abandoned = false; ///< The call gave up on it: no further step runs.
    bool over = false; ///< It finished, failed or was given up: the timeout check stops.
    /// @brief The presses and key downs delivered without their release yet, which a
    ///        delivery given up releases (on the port's thread).
    std::vector<InputEvent> held;
    std::size_t started = 0; ///< Steps started on the port's thread.
    /// @brief The thread didn't pump for the read after the last event in time: the call was
    ///        answered without it, and the read doesn't run.
    bool readSkipped = false;
    std::vector<StepDone> done; ///< Steps finished, with their events.
    std::optional<QString> failed; ///< Why it stopped before the last step.
};

/// @brief What a tool's arguments make: the steps, and what the reply calls them.
///
/// A mouse tool's steps are on a line from (0, 0), its aim, to (1, 0), a drag's end: the
/// first pump finds where those are on the surface, and puts each step on the line between.
struct Planned
{
    std::vector<Step> steps; ///< In order.
    std::optional<Aim> start; ///< A mouse tool's aim.
    std::optional<Aim> end; ///< A drag's end.
    QString heading; ///< What was done, for the reply: "Pressed 'Space'"; or the verb.
};

/// @brief The aim that @p args give with @p objectKey, @p xKey and @p yKey, and "space".
///        @return std::nullopt, with @p error, if they don't give one.
std::optional<Aim> aimOf(const QJsonObject &args, const QString &objectKey, const QString &xKey,
                         const QString &yKey, QString *error)
{
    Aim aim;
    aim.place = args.value(objectKey).toString();
    aim.space = args.value(QStringLiteral("space")).toString();
    const QJsonValue x = args.value(xKey);
    const QJsonValue y = args.value(yKey);
    aim.hasPoint = x.isDouble() && y.isDouble();
    aim.x = x.toDouble();
    aim.y = y.toDouble();
    if (!aim.place.isEmpty()) {
        if (x.isUndefined() != y.isUndefined()) {
            *error = QStringLiteral("Give both %1 and %2 within '%3', or neither for its middle")
                             .arg(xKey, yKey, aim.place);
            return std::nullopt;
        }
        aim.space.clear(); // a place is in the surface's pixels
        return aim;
    }
    if (!aim.hasPoint) {
        *error = QStringLiteral("Give %1 and %2, or %3: a place the application names")
                         .arg(xKey, yKey, objectKey);
        return std::nullopt;
    }
    return aim;
}

/// @brief Where @p aim is on @p surface, or why it isn't there.
std::optional<SurfacePoint> resolve(const Surface &surface, const Aim &aim, QString *error)
{
    if (!aim.place.isEmpty()) {
        const std::vector<SurfacePlace> places =
                surface.places ? surface.places() : std::vector<SurfacePlace>();
        QStringList names;
        for (const SurfacePlace &place : places) {
            if (QString::fromStdString(place.name) == aim.place) {
                return aim.hasPoint
                        ? SurfacePoint{ place.x + aim.x, place.y + aim.y }
                        : SurfacePoint{ place.x + place.width / 2, place.y + place.height / 2 };
            }
            if (names.size() < 20)
                names << QStringLiteral("'%1'").arg(QString::fromStdString(place.name));
        }
        *error = names.isEmpty()
                ? QStringLiteral("The surface names no places now, so no '%1'").arg(aim.place)
                : QStringLiteral("No place '%1' on the surface: it names %2")
                          .arg(aim.place, names.join(QStringLiteral(", ")));
        return std::nullopt;
    }
    if (aim.space.isEmpty())
        return SurfacePoint{ aim.x, aim.y };
    QStringList names;
    for (const SurfaceSpace &space : surface.spaces) {
        if (QString::fromStdString(space.name) == aim.space && space.toSurface)
            return space.toSurface(aim.x, aim.y);
        names << QStringLiteral("'%1'").arg(QString::fromStdString(space.name));
    }
    *error = names.isEmpty()
            ? QStringLiteral("The surface has no space '%1': it aims in pixels only").arg(aim.space)
            : QStringLiteral("No space '%1': the surface has %2")
                      .arg(aim.space, names.join(QStringLiteral(", ")));
    return std::nullopt;
}

/// @brief Whether @p point is on a surface of @p size; if not, @p error says so.
bool onSurface(SurfacePoint point, SurfaceSize size, const QString &what, QString *error)
{
    if (point.x >= 0 && point.y >= 0 && point.x < size.width && point.y < size.height)
        return true;
    *error = QStringLiteral("%1 (%2, %3) is outside the surface, which is %4 × %5 logical "
                            "pixels")
                     .arg(what)
                     .arg(point.x)
                     .arg(point.y)
                     .arg(size.width)
                     .arg(size.height);
    return false;
}

/// @brief An event of @p kind at @p x, @p y, with @p mods' modifiers.
InputEvent eventAt(InputEvent::Kind kind, double x, double y, const InputEvent &mods)
{
    InputEvent e = mods;
    e.kind = kind;
    e.x = x;
    e.y = y;
    return e;
}

/// @brief Adds to @p steps the pumps a button stays down beyond the first of @p frames.
void holdFor(std::vector<Step> &steps, int frames)
{
    for (int i = 1; i < frames; ++i)
        steps.emplace_back(std::nullopt);
}

std::optional<Planned> planClicks(const QJsonObject &args, Planned p, InputEvent press, int frames,
                                  QString *error);
std::optional<Planned> planDrag(const QJsonObject &args, Planned p, InputEvent press, int frames,
                                QString *error);

/// @brief input_click's steps for "release" (design 0185): to the point given, if any, with
///        the button down, then up; else up where the pointer is. None, if it isn't held.
std::optional<Planned> planRelease(const QJsonObject &args, const std::vector<InputEvent> &held,
                                   QString *error)
{
    if (args.contains(QStringLiteral("count")) || args.contains(QStringLiteral("frames"))) {
        *error = QStringLiteral("count and frames are for a click: a release lets go once");
        return std::nullopt;
    }
    const int button = buttonNumber(args.value(QStringLiteral("button")).toString());
    if (button == 0) {
        *error = QStringLiteral("Unknown button '%1'")
                         .arg(args.value(QStringLiteral("button")).toString());
        return std::nullopt;
    }
    InputEvent mods;
    if (!setModifiers(args.value(QStringLiteral("modifiers")), mods, error))
        return std::nullopt;
    Planned p;
    const InputEvent *press = heldPress(held, button);
    if (!press) {
        // Nothing to send: answered at once.
        p.heading = QStringLiteral("Released no button: %1 isn't held").arg(buttonText(button));
        return p;
    }
    using Kind = InputEvent::Kind;
    InputEvent release = eventAt(Kind::Release, press->x, press->y, mods);
    if (args.contains(QStringLiteral("object")) || args.contains(QStringLiteral("x"))
        || args.contains(QStringLiteral("y"))) {
        p.start = aimOf(args, QStringLiteral("object"), QStringLiteral("x"), QStringLiteral("y"),
                        error);
        if (!p.start)
            return std::nullopt;
        InputEvent move = eventAt(Kind::Move, 0, 0, mods);
        move.button = button; // held
        p.steps.emplace_back(move);
        release = eventAt(Kind::Release, 0, 0, mods);
    }
    release.button = button;
    release.clicks = 1;
    p.steps.emplace_back(release);
    p.heading = QStringLiteral("Released the %1 button").arg(buttonText(button));
    return p;
}

/// @brief The steps of @p tool, from @p args, with the buttons @p held down. @return
///        std::nullopt, with @p error, if they aren't valid.
std::optional<Planned> planMouse(const QString &tool, const QJsonObject &args,
                                 const std::vector<InputEvent> &held, QString *error)
{
    const bool hold = args.value(QStringLiteral("hold")).toBool();
    const bool release = args.value(QStringLiteral("release")).toBool();
    if (hold && release) {
        *error = QStringLiteral("Give hold or release, not both");
        return std::nullopt;
    }
    if (release)
        return planRelease(args, held, error);
    Planned p;
    p.start =
            aimOf(args, QStringLiteral("object"), QStringLiteral("x"), QStringLiteral("y"), error);
    if (!p.start)
        return std::nullopt;
    InputEvent mods;
    if (!setModifiers(args.value(QStringLiteral("modifiers")), mods, error))
        return std::nullopt;
    const int frames = args.value(QStringLiteral("frames")).toInt(1);
    if (frames < 1 || frames > 600) {
        *error = QStringLiteral("frames is from 1 to 600");
        return std::nullopt;
    }
    const int button = buttonNumber(args.value(QStringLiteral("button")).toString());
    if (button == 0) {
        *error = QStringLiteral("Unknown button '%1'")
                         .arg(args.value(QStringLiteral("button")).toString());
        return std::nullopt;
    }
    using Kind = InputEvent::Kind;
    // On the line from the aim, (0, 0), to a drag's end, (1, 0): see Planned.
    p.steps.emplace_back(eventAt(Kind::Move, 0, 0, mods));
    if (tool == QLatin1String("input_move"))
        return p;
    if (tool == QLatin1String("input_scroll")) {
        InputEvent wheel = eventAt(Kind::Wheel, 0, 0, mods);
        // The tool's deltaY scrolls down when positive; an event's turns the wheel away.
        wheel.deltaY = -args.value(QStringLiteral("deltaY")).toDouble();
        wheel.deltaX = args.value(QStringLiteral("deltaX")).toDouble();
        if (wheel.deltaX == 0 && wheel.deltaY == 0) {
            *error = QStringLiteral("Give deltaY or deltaX, in notches");
            return std::nullopt;
        }
        p.steps.emplace_back(wheel);
        return p;
    }
    if (heldPress(held, button)) {
        *error = QStringLiteral("The %1 button is held: input_click with release lets go of it")
                         .arg(buttonText(button));
        return std::nullopt;
    }
    InputEvent press = eventAt(Kind::Press, 0, 0, mods);
    press.button = button;
    if (hold) {
        if (args.contains(QStringLiteral("count"))) {
            *error = QStringLiteral("count is for a click: a button is held once");
            return std::nullopt;
        }
        p.steps.emplace_back(press); // and left down (design 0185)
        p.heading = QStringLiteral("Held the %1 button down").arg(buttonText(button));
        return p;
    }
    if (tool == QLatin1String("input_click"))
        return planClicks(args, std::move(p), press, frames, error);
    return planDrag(args, std::move(p), press, frames, error);
}

/// @brief Adds to @p p a click's presses and releases, each press held @p frames pumps.
std::optional<Planned> planClicks(const QJsonObject &args, Planned p, InputEvent press, int frames,
                                  QString *error)
{
    const int count = args.value(QStringLiteral("count")).toInt(1);
    if (count < 1 || count > 3) {
        *error = QStringLiteral("count is 1, 2 or 3");
        return std::nullopt;
    }
    for (int c = 1; c <= count; ++c) {
        press.clicks = c;
        InputEvent release = press;
        release.kind = InputEvent::Kind::Release;
        p.steps.emplace_back(press);
        holdFor(p.steps, frames);
        p.steps.emplace_back(release);
    }
    return p;
}

/// @brief Adds to @p p a drag from its point: @p press, moves, @p frames pumps held at the
///        end, and the release.
std::optional<Planned> planDrag(const QJsonObject &args, Planned p, InputEvent press, int frames,
                                QString *error)
{
    using Kind = InputEvent::Kind;
    const int button = press.button;
    InputEvent mods = press;
    mods.button = 0;
    if (args.contains(QStringLiteral("via"))) {
        *error = QStringLiteral("A surface's drag goes straight to its end: no via");
        return std::nullopt;
    }
    p.end = aimOf(args, QStringLiteral("toObject"), QStringLiteral("toX"), QStringLiteral("toY"),
                  error);
    if (!p.end)
        return std::nullopt;
    const int moves = args.value(QStringLiteral("steps")).toInt(10);
    if (moves < 1 || moves > 100) {
        *error = QStringLiteral("steps is from 1 to 100");
        return std::nullopt;
    }
    press.clicks = 1;
    p.steps.emplace_back(press);
    for (int i = 1; i <= moves; ++i) {
        const double t = static_cast<double>(i) / moves;
        InputEvent move = eventAt(Kind::Move, t, 0, mods);
        move.button = button; // held
        p.steps.emplace_back(move);
    }
    holdFor(p.steps, frames);
    InputEvent release = eventAt(Kind::Release, 1, 0, mods);
    release.button = button;
    release.clicks = 1;
    p.steps.emplace_back(release);
    return p;
}

/// @brief The steps of mouse tool @p tool, from @p args, with the buttons @p held down, with
///        the reply's heading.
std::optional<Planned> plan(const QString &tool, const QJsonObject &args,
                            const std::vector<InputEvent> &held, QString *error)
{
    auto p = planMouse(tool, args, held, error);
    if (!p || !p->heading.isEmpty())
        return p;
    QString verb = QStringLiteral("Moved");
    if (tool == QLatin1String("input_click")) {
        verb = QStringLiteral("Clicked");
    } else if (tool == QLatin1String("input_drag")) {
        verb = QStringLiteral("Dragged");
    } else if (tool == QLatin1String("input_scroll")) {
        verb = QStringLiteral("Scrolled");
    }
    p->heading = std::move(verb); // the reply adds where, once the first pump has found it
    return p;
}

/// @brief A key's name as an InputEvent gives it: a letter upper case, a name capitalised,
///        and Qt's short names in full ("Esc" is "Escape"), as SDL_GetKeyFromName() takes them.
QString keyName(QString key)
{
    static const std::array<std::pair<QLatin1StringView, QLatin1StringView>, 6> aliases{
        { { QLatin1StringView("esc"), QLatin1StringView("Escape") },
          { QLatin1StringView("pgup"), QLatin1StringView("PageUp") },
          { QLatin1StringView("pgdown"), QLatin1StringView("PageDown") },
          { QLatin1StringView("del"), QLatin1StringView("Delete") },
          { QLatin1StringView("ins"), QLatin1StringView("Insert") },
          { QLatin1StringView("enter"), QLatin1StringView("Return") } }
    };
    for (const auto &[from, to] : aliases) {
        if (key.compare(from, Qt::CaseInsensitive) == 0)
            return to;
    }
    if (key.size() == 1)
        return key.toUpper();
    if (key == key.toLower())
        key.replace(0, 1, key.at(0).toUpper());
    return key;
}

/// @brief The modifier @p name names, as SDL names its key ("Left Ctrl"), set on @p event;
///        empty if
///        it isn't one.
QString modifierKey(const QString &name, InputEvent &event)
{
    const QString m = name.toLower();
    if (m == QLatin1String("ctrl") || m == QLatin1String("control")) {
        event.control = true;
        return QStringLiteral("Left Ctrl");
    }
    if (m == QLatin1String("shift")) {
        event.shift = true;
        return QStringLiteral("Left Shift");
    }
    if (m == QLatin1String("alt") || m == QLatin1String("option")) {
        event.alt = true;
        return QStringLiteral("Left Alt");
    }
    if (m == QLatin1String("meta") || m == QLatin1String("cmd") || m == QLatin1String("command")) {
        event.meta = true;
        return QStringLiteral("Left GUI");
    }
    return { };
}

/// @brief What input_keys does with a chord's keys (design 0163).
enum class KeyMode : std::uint8_t {
    Press, ///< Down, then up.
    Hold, ///< Down, left down.
    Release, ///< Up: keys that are held.
};

/// @brief Adds to @p steps one chord, such as "Ctrl+S" or "Shift+W+D": its modifiers down, then
///        its keys, in order, each held @p frames pumps; then the keys up and the modifiers up,
///        in the reverse order. @p mode leaves out the ups (Hold) or the downs (Release). One
///        event a pump, each with the chord's modifiers. @return false, with @p error, if it
///        isn't one.
bool planChord(const QString &chord, int frames, KeyMode mode, std::vector<Step> &steps,
               QString *error)
{
    QStringList parts;
    // "Ctrl++" is Ctrl and the + key; "+" alone is the + key.
    if (chord.size() > 1 && chord.endsWith(QLatin1String("++"))) {
        parts = chord.chopped(2).split(QLatin1Char('+'));
        parts << QStringLiteral("+");
    } else if (chord == QLatin1String("+")) {
        parts << chord;
    } else {
        parts = chord.split(QLatin1Char('+'));
    }
    InputEvent held;
    QStringList modifierKeys;
    QStringList keys;
    for (const QString &part : parts) {
        const QString p = part.trimmed();
        if (p.isEmpty()) {
            *error = QStringLiteral("'%1' has an empty key: write the + key last, as 'Ctrl++'")
                             .arg(chord);
            return false;
        }
        const QString m = modifierKey(p, held);
        if (m.isEmpty()) {
            keys << keyName(p);
        } else {
            modifierKeys << m;
        }
    }
    if (keys.isEmpty() && mode == KeyMode::Press) {
        *error = QStringLiteral("'%1' has no key").arg(chord);
        return false;
    }
    const auto key = [&held](InputEvent::Kind kind, const QString &name) {
        InputEvent e = held;
        e.kind = kind;
        e.key = name.toStdString();
        return e;
    };
    if (mode != KeyMode::Release) {
        for (const QString &m : modifierKeys)
            steps.emplace_back(key(InputEvent::Kind::KeyDown, m));
        for (const QString &k : keys) {
            steps.emplace_back(key(InputEvent::Kind::KeyDown, k));
            holdFor(steps, frames);
        }
    }
    if (mode != KeyMode::Hold) {
        for (auto k = keys.crbegin(); k != keys.crend(); ++k)
            steps.emplace_back(key(InputEvent::Kind::KeyUp, *k));
        for (auto m = modifierKeys.crbegin(); m != modifierKeys.crend(); ++m)
            steps.emplace_back(key(InputEvent::Kind::KeyUp, *m));
    }
    return true;
}

/// @brief Refuses the Qt tools' arguments that a surface can't honour.
bool refuseQtOnly(const QJsonObject &args, QString *error)
{
    if (args.contains(QStringLiteral("object"))) {
        *error = QStringLiteral("A surface takes keys where the application has its focus: it "
                                "names no objects to focus");
        return true;
    }
    if (args.value(QStringLiteral("dryRun")).toBool()) {
        *error = QStringLiteral("Sonde can't tell what a key would do in a surface: no dryRun");
        return true;
    }
    return false;
}

/// @brief input_keys' steps for "release" without keys: every key in @p held up, last first.
Planned releaseAll(const std::vector<InputEvent> &held)
{
    Planned p;
    for (auto e = held.rbegin(); e != held.rend(); ++e) {
        InputEvent up = *e;
        up.kind = InputEvent::Kind::KeyUp;
        p.steps.emplace_back(up);
    }
    p.heading = held.empty() ? QStringLiteral("Released no keys: none were held")
                             : QStringLiteral("Released %1").arg(heldNames(held));
    return p;
}

/// @brief Whether every key @p steps lets up is in @p held; if not, @p error names it and
///        what is held.
bool allHeld(const std::vector<Step> &steps, const std::vector<InputEvent> &held, QString *error)
{
    for (const Step &step : steps) {
        if (!step)
            continue; // a pump between events
        const std::string &key = step->key;
        const bool isHeld = std::any_of(held.begin(), held.end(),
                                        [&key](const InputEvent &h) { return h.key == key; });
        if (isHeld)
            continue;
        const QString name = QString::fromStdString(key);
        if (held.empty()) {
            *error = QStringLiteral("'%1' isn't held: no key is").arg(name);
        } else {
            *error = QStringLiteral("'%1' isn't held: %2 are").arg(name, heldNames(held));
        }
        return false;
    }
    return true;
}

/// @brief The heading of input_keys' reply.
QString keysHeading(KeyMode mode, const QString &keys, int repeat)
{
    switch (mode) {
    case KeyMode::Hold:
        return QStringLiteral("Held '%1' down").arg(keys);
    case KeyMode::Release:
        return QStringLiteral("Released '%1'").arg(keys);
    case KeyMode::Press:
        break;
    }
    if (repeat == 1)
        return QStringLiteral("Pressed '%1'").arg(keys);
    return QStringLiteral("Pressed '%1' %2 times").arg(keys).arg(repeat);
}

/// @brief The mode of input_keys' arguments, or std::nullopt, with @p error, for both.
std::optional<KeyMode> keyMode(const QJsonObject &args, QString *error)
{
    const bool hold = args.value(QStringLiteral("hold")).toBool();
    const bool release = args.value(QStringLiteral("release")).toBool();
    if (hold && release) {
        *error = QStringLiteral("Give hold or release, not both");
        return std::nullopt;
    }
    if (hold)
        return KeyMode::Hold;
    if (release)
        return KeyMode::Release;
    return KeyMode::Press;
}

/// @brief input_keys' steps: each chord of the sequence, @p repeat times; with "hold", left
///        down, and with "release", let up, from the keys @p held (design 0163).
std::optional<Planned> planKeys(const QJsonObject &args, const std::vector<InputEvent> &heldAll,
                                int /*gamepads*/, QString *error)
{
    const std::vector<InputEvent> held = keysOf(heldAll); // not the mouse buttons
    if (refuseQtOnly(args, error))
        return std::nullopt;
    const std::optional<KeyMode> chosen = keyMode(args, error);
    if (!chosen)
        return std::nullopt;
    const KeyMode mode = *chosen;
    const bool release = mode == KeyMode::Release;
    const QString keys = args.value(QStringLiteral("keys")).toString().trimmed();
    if (release && keys.isEmpty())
        return releaseAll(held);
    if (keys.isEmpty()) {
        *error = QStringLiteral("Give keys, such as 'Space' or 'Ctrl+S'");
        return std::nullopt;
    }
    const int repeat = args.value(QStringLiteral("repeat")).toInt(1);
    const int frames = args.value(QStringLiteral("frames")).toInt(1);
    if (repeat < 1 || repeat > 100 || frames < 1 || frames > 600) {
        *error = QStringLiteral("repeat is from 1 to 100, and frames from 1 to 600");
        return std::nullopt;
    }
    if (mode != KeyMode::Press && repeat != 1) {
        *error = QStringLiteral("repeat is for pressing: a key is held or released once");
        return std::nullopt;
    }
    Planned p;
    for (int r = 0; r < repeat; ++r) {
        // A sequence's chords are parted by a comma and a space, as in QKeySequence.
        for (const QString &chord : keys.split(QLatin1String(", "))) {
            if (!planChord(chord.trimmed(), frames, mode, p.steps, error))
                return std::nullopt;
            if (p.steps.size() > kMaxSteps) {
                *error = QStringLiteral("That is more than %1 events and pumps: press fewer "
                                        "keys, fewer times, or for fewer frames")
                                 .arg(kMaxSteps);
                return std::nullopt;
            }
        }
    }
    if (release && !allHeld(p.steps, held, error))
        return std::nullopt;
    p.heading = keysHeading(mode, keys, repeat);
    return p;
}

/// @brief A gamepad's button or axis: its name by position, as input_gamepad takes it and
///        replies give it, and SDL's, as an InputEvent carries it (design 0176).
struct PadControl
{
    const char *name; ///< By position: "south", "left_x".
    const char *sdl; ///< As SDL_GetGamepadButtonFromString() takes it: "a", "leftx".
    bool axis = false; ///< An axis rather than a button.
    bool trigger = false; ///< An axis from 0 to 1 rather than -1 to 1.
};

/// @brief Every button and axis, in SDL's order.
constexpr std::array<PadControl, 32> kPadControls{ {
        { "south", "a" },
        { "east", "b" },
        { "west", "x" },
        { "north", "y" },
        { "back", "back" },
        { "guide", "guide" },
        { "start", "start" },
        { "left_stick", "leftstick" },
        { "right_stick", "rightstick" },
        { "left_shoulder", "leftshoulder" },
        { "right_shoulder", "rightshoulder" },
        { "dpad_up", "dpup" },
        { "dpad_down", "dpdown" },
        { "dpad_left", "dpleft" },
        { "dpad_right", "dpright" },
        { "misc1", "misc1" },
        { "right_paddle1", "paddle1" },
        { "left_paddle1", "paddle2" },
        { "right_paddle2", "paddle3" },
        { "left_paddle2", "paddle4" },
        { "touchpad", "touchpad" },
        { "misc2", "misc2" },
        { "misc3", "misc3" },
        { "misc4", "misc4" },
        { "misc5", "misc5" },
        { "misc6", "misc6" },
        { "left_x", "leftx", true },
        { "left_y", "lefty", true },
        { "right_x", "rightx", true },
        { "right_y", "righty", true },
        { "left_trigger", "lefttrigger", true, true },
        { "right_trigger", "righttrigger", true, true },
} };

/// @brief The control @p name names: by position ("south", "left_x"), as SDL names it ("a",
///        "leftx"), or as a game's binding might ("pad:south"), in any case; or nullptr.
const PadControl *padControl(QString name)
{
    name = name.trimmed().toLower();
    if (name.startsWith(QLatin1String("pad:")))
        name.remove(0, 4);
    for (const PadControl &c : kPadControls) {
        if (name == QLatin1String(c.name) || name == QLatin1String(c.sdl))
            return &c;
    }
    return nullptr;
}

/// @brief The name by position of the control SDL calls @p sdl, for a reply.
QString padName(const std::string &sdl)
{
    for (const PadControl &c : kPadControls) {
        if (sdl == c.sdl)
            return QString::fromLatin1(c.name);
    }
    return QString::fromStdString(sdl);
}

/// @brief The names of the buttons, or with @p axes of the axes, for an error.
QString padNames(bool axes)
{
    QStringList names;
    for (const PadControl &c : kPadControls) {
        if (c.axis == axes)
            names << QString::fromLatin1(c.name);
    }
    return names.join(QStringLiteral(", "));
}

/// @brief What gamepad @p gamepad holds, from @p held: "south, left_x 0.80", or empty.
QString padHolds(const std::vector<InputEvent> &held, int gamepad)
{
    QStringList parts;
    for (const InputEvent &e : held) {
        if (e.gamepad != gamepad)
            continue;
        if (e.kind == InputEvent::Kind::GamepadDown)
            parts << padName(e.gamepadControl);
        if (e.kind == InputEvent::Kind::GamepadAxis)
            parts << QStringLiteral("%1 %2").arg(padName(e.gamepadControl)).arg(e.value, 0, 'f', 2);
    }
    return parts.join(QStringLiteral(", "));
}

/// @brief What @p held says of each gamepad connected, for a reply or window_list:
///        "gamepad 0 holds south, left_x 0.80; gamepad 1 holds nothing", or empty for none.
QString padsText(const std::vector<InputEvent> &held)
{
    QStringList pads;
    for (const InputEvent &e : held) {
        if (e.kind != InputEvent::Kind::GamepadAdded)
            continue;
        const QString holds = padHolds(held, e.gamepad);
        pads << QStringLiteral("gamepad %1 holds %2")
                        .arg(e.gamepad)
                        .arg(holds.isEmpty() ? QStringLiteral("nothing") : holds);
    }
    return pads.join(QStringLiteral("; "));
}

/// @brief A gamepad event of @p kind for gamepad @p gamepad's control @p sdl, at @p value.
InputEvent padEvent(InputEvent::Kind kind, int gamepad, const std::string &sdl = { },
                    double value = 0)
{
    InputEvent e;
    e.kind = kind;
    e.gamepad = gamepad;
    e.gamepadControl = sdl;
    e.value = value;
    return e;
}

/// @brief What input_gamepad was given: buttons, and axes with their values.
struct PadInput
{
    std::vector<const PadControl *> buttons; ///< In the order given.
    std::vector<std::pair<const PadControl *, double>> axes; ///< Likewise.
    QStringList names; ///< What the reply calls them: "south", "left_x 0.80".
};

/// @brief The buttons and axes of input_gamepad's @p args; std::nullopt, with @p error, if
///        one isn't, or a value is out of its range. Values are left out with @p release.
std::optional<PadInput> padInput(const QJsonObject &args, bool release, QString *error)
{
    PadInput in;
    const QString buttons = args.value(QStringLiteral("buttons")).toString().trimmed();
    if (!buttons.isEmpty()) {
        for (const QString &b : buttons.split(QLatin1Char('+'))) {
            const PadControl *c = padControl(b);
            if (c == nullptr || c->axis) {
                *error = QStringLiteral("'%1' isn't a gamepad button: the buttons are %2%3")
                                 .arg(b.trimmed(), padNames(false),
                                      c != nullptr ? QStringLiteral(", and '%1' is an axis: give "
                                                                    "it in axes")
                                                             .arg(b.trimmed())
                                                   : QString());
                return std::nullopt;
            }
            in.buttons.push_back(c);
            in.names << QString::fromLatin1(c->name);
        }
    }
    const QJsonObject axes = args.value(QStringLiteral("axes")).toObject();
    for (auto it = axes.begin(); it != axes.end(); ++it) {
        const PadControl *c = padControl(it.key());
        if (c == nullptr || !c->axis) {
            *error = QStringLiteral("'%1' isn't a gamepad axis: the axes are %2")
                             .arg(it.key(), padNames(true));
            return std::nullopt;
        }
        if (release) {
            in.axes.emplace_back(c, 0);
            in.names << QString::fromLatin1(c->name);
            continue;
        }
        const double low = c->trigger ? 0 : -1;
        if (!it.value().isDouble()) {
            *error = QStringLiteral("%1 is a number from %2 to 1")
                             .arg(QString::fromLatin1(c->name))
                             .arg(low);
            return std::nullopt;
        }
        const double v = it.value().toDouble();
        if (v < low || v > 1) {
            *error = QStringLiteral("%1 is from %2 to 1, not %3")
                             .arg(QString::fromLatin1(c->name))
                             .arg(low)
                             .arg(v);
            return std::nullopt;
        }
        in.axes.emplace_back(c, v);
        in.names << QStringLiteral("%1 %2").arg(QString::fromLatin1(c->name)).arg(v, 0, 'f', 2);
    }
    return in;
}

/// @brief Whether @p held has gamepad @p gamepad connected.
bool padConnected(const std::vector<InputEvent> &held, int gamepad)
{
    return std::any_of(held.begin(), held.end(), [gamepad](const InputEvent &e) {
        return e.kind == InputEvent::Kind::GamepadAdded && e.gamepad == gamepad;
    });
}

/// @brief Adds to @p steps letting go of what gamepad @p gamepad holds in @p held, last
///        first: buttons up and axes back to 0.
void padLetGo(std::vector<Step> &steps, const std::vector<InputEvent> &held, int gamepad)
{
    for (auto e = held.rbegin(); e != held.rend(); ++e) {
        if (e->gamepad != gamepad)
            continue;
        if (e->kind == InputEvent::Kind::GamepadDown)
            steps.emplace_back(padEvent(InputEvent::Kind::GamepadUp, gamepad, e->gamepadControl));
        if (e->kind == InputEvent::Kind::GamepadAxis)
            steps.emplace_back(padEvent(InputEvent::Kind::GamepadAxis, gamepad, e->gamepadControl));
    }
}

/// @brief input_gamepad's steps for "release": the controls in @p in, or all that gamepad
///        @p gamepad holds without any.
std::optional<Planned> planPadRelease(const PadInput &in, const std::vector<InputEvent> &held,
                                      int gamepad, QString *error)
{
    const QString holds = padHolds(held, gamepad);
    if (holds.isEmpty()) {
        *error = padConnected(held, gamepad)
                ? QStringLiteral("Gamepad %1 holds nothing to release").arg(gamepad)
                : QStringLiteral("Gamepad %1 isn't connected: it holds nothing").arg(gamepad);
        return std::nullopt;
    }
    Planned p;
    if (in.buttons.empty() && in.axes.empty()) {
        padLetGo(p.steps, held, gamepad);
        p.heading = QStringLiteral("Released %1 on gamepad %2").arg(holds).arg(gamepad);
        return p;
    }
    const auto isHeld = [&](InputEvent::Kind kind, const char *sdl) {
        return std::any_of(held.begin(), held.end(), [&](const InputEvent &e) {
            return e.kind == kind && e.gamepad == gamepad && e.gamepadControl == sdl;
        });
    };
    for (const PadControl *c : in.buttons) {
        if (!isHeld(InputEvent::Kind::GamepadDown, c->sdl)) {
            *error = QStringLiteral("'%1' isn't held: gamepad %2 holds %3")
                             .arg(QString::fromLatin1(c->name))
                             .arg(gamepad)
                             .arg(holds);
            return std::nullopt;
        }
    }
    for (const auto &[c, v] : in.axes) {
        if (!isHeld(InputEvent::Kind::GamepadAxis, c->sdl)) {
            *error = QStringLiteral("'%1' isn't held: gamepad %2 holds %3")
                             .arg(QString::fromLatin1(c->name))
                             .arg(gamepad)
                             .arg(holds);
            return std::nullopt;
        }
    }
    for (auto a = in.axes.crbegin(); a != in.axes.crend(); ++a)
        p.steps.emplace_back(padEvent(InputEvent::Kind::GamepadAxis, gamepad, a->first->sdl));
    for (auto b = in.buttons.crbegin(); b != in.buttons.crend(); ++b)
        p.steps.emplace_back(padEvent(InputEvent::Kind::GamepadUp, gamepad, (*b)->sdl));
    p.heading = QStringLiteral("Released %1 on gamepad %2")
                        .arg(in.names.join(QStringLiteral(", ")))
                        .arg(gamepad);
    return p;
}

/// @brief input_gamepad's steps for "connect": false: let go of what gamepad @p gamepad holds
///        in @p held, then unplug it; an error if it isn't connected, or the call asked for
///        more, as @p more says.
std::optional<Planned> planUnplug(bool more, const std::vector<InputEvent> &held, int gamepad,
                                  QString *error)
{
    if (more) {
        *error = QStringLiteral("connect: false takes nothing else: it lets go of what the "
                                "gamepad holds, then unplugs it");
        return std::nullopt;
    }
    if (!padConnected(held, gamepad)) {
        *error = QStringLiteral("Gamepad %1 isn't connected").arg(gamepad);
        return std::nullopt;
    }
    Planned p;
    padLetGo(p.steps, held, gamepad);
    p.steps.emplace_back(padEvent(InputEvent::Kind::GamepadRemoved, gamepad));
    p.heading = QStringLiteral("Disconnected gamepad %1").arg(gamepad);
    return p;
}

/// @brief input_gamepad's steps with no buttons or axes: plugging gamepad @p gamepad in, if
///        @p connect asks and it isn't @p connected; otherwise an error.
std::optional<Planned> planPlugIn(bool connect, bool connected, int gamepad, QString *error)
{
    if (!connect) {
        *error = QStringLiteral("Give buttons, such as 'south', or axes, such as "
                                "{\"left_x\": 1}; or connect");
        return std::nullopt;
    }
    if (connected) {
        *error = QStringLiteral("Gamepad %1 is already connected").arg(gamepad);
        return std::nullopt;
    }
    Planned p;
    p.steps.emplace_back(padEvent(InputEvent::Kind::GamepadAdded, gamepad));
    p.heading = QStringLiteral("Connected gamepad %1").arg(gamepad);
    return p;
}

/// @brief input_gamepad's steps (design 0176): the gamepad connected first if it isn't; its
///        buttons down and axes set, one event a pump, kept @p frames pumps; then, unless
///        held, let go in the reverse order. Or, with "release", let go; with "connect":
///        false, unplugged. @p held is the surface's gamepads' state, and @p gamepads how
///        many it takes.
std::optional<Planned> planGamepad(const QJsonObject &args, const std::vector<InputEvent> &held,
                                   int gamepads, QString *error)
{
    const std::optional<KeyMode> chosen = keyMode(args, error);
    if (!chosen)
        return std::nullopt;
    const KeyMode mode = *chosen;
    const int gamepad = args.value(QStringLiteral("gamepad")).toInt(0);
    if (gamepad < 0 || gamepad >= gamepads) {
        *error = gamepads == 1
                ? QStringLiteral("The surface takes one gamepad: gamepad 0")
                : QStringLiteral("gamepad is from 0 to %1: the surface takes %2 gamepads")
                          .arg(gamepads - 1)
                          .arg(gamepads);
        return std::nullopt;
    }
    const std::optional<PadInput> in = padInput(args, mode == KeyMode::Release, error);
    if (!in)
        return std::nullopt;
    const bool none = in->buttons.empty() && in->axes.empty();
    const bool connected = padConnected(held, gamepad);
    const QJsonValue connect = args.value(QStringLiteral("connect"));
    if (connect.isBool() && !connect.toBool())
        return planUnplug(!none || mode != KeyMode::Press, held, gamepad, error);
    if (mode == KeyMode::Release)
        return planPadRelease(*in, held, gamepad, error);
    if (none)
        return planPlugIn(connect.toBool(), connected, gamepad, error);
    const int frames = args.value(QStringLiteral("frames")).toInt(1);
    if (frames < 1 || frames > 600) {
        *error = QStringLiteral("frames is from 1 to 600");
        return std::nullopt;
    }
    Planned p;
    if (!connected)
        p.steps.emplace_back(padEvent(InputEvent::Kind::GamepadAdded, gamepad));
    for (const PadControl *c : in->buttons)
        p.steps.emplace_back(padEvent(InputEvent::Kind::GamepadDown, gamepad, c->sdl));
    for (const auto &[c, v] : in->axes)
        p.steps.emplace_back(padEvent(InputEvent::Kind::GamepadAxis, gamepad, c->sdl, v));
    holdFor(p.steps, frames);
    if (mode == KeyMode::Press) {
        for (auto a = in->axes.crbegin(); a != in->axes.crend(); ++a)
            p.steps.emplace_back(padEvent(InputEvent::Kind::GamepadAxis, gamepad, a->first->sdl));
        for (auto b = in->buttons.crbegin(); b != in->buttons.crend(); ++b)
            p.steps.emplace_back(padEvent(InputEvent::Kind::GamepadUp, gamepad, (*b)->sdl));
    }
    p.heading = QStringLiteral("%1 %2 on gamepad %3%4")
                        .arg(mode == KeyMode::Hold ? QStringLiteral("Holding")
                                                   : QStringLiteral("Pressed"),
                             in->names.join(QStringLiteral(", ")))
                        .arg(gamepad)
                        .arg(connected ? QString() : QStringLiteral(", connecting it first"));
    return p;
}

/// @brief input_text's steps: a text event for each run of text, and Return and Tab pressed
///        for a newline and a tab.
std::optional<Planned> planText(const QJsonObject &args, const std::vector<InputEvent> & /*held*/,
                                int /*gamepads*/, QString *error)
{
    if (refuseQtOnly(args, error))
        return std::nullopt;
    const QString text = args.value(QStringLiteral("text")).toString();
    if (text.isEmpty() || text.size() > 10000) {
        *error = QStringLiteral("Give text, at most 10000 characters");
        return std::nullopt;
    }
    Planned p;
    QString run;
    const auto flush = [&] {
        if (run.isEmpty())
            return;
        InputEvent e;
        e.kind = InputEvent::Kind::Text;
        e.text = run.toStdString();
        p.steps.emplace_back(e);
        run.clear();
    };
    for (const QChar c : text) {
        if (c == QLatin1Char('\n') || c == QLatin1Char('\t')) {
            flush();
            planChord(c == QLatin1Char('\n') ? QStringLiteral("Return") : QStringLiteral("Tab"), 1,
                      KeyMode::Press, p.steps, error);
        } else {
            run += c;
        }
    }
    flush();
    p.heading = QStringLiteral("Typed %1 characters").arg(text.size());
    return p;
}

/// @brief The name of @p kind, for a reply.
QString kindName(InputEvent::Kind kind)
{
    switch (kind) {
    case InputEvent::Kind::Move:
        return QStringLiteral("move");
    case InputEvent::Kind::Press:
        return QStringLiteral("press");
    case InputEvent::Kind::Release:
        return QStringLiteral("release");
    case InputEvent::Kind::Wheel:
        return QStringLiteral("wheel");
    case InputEvent::Kind::KeyDown:
        return QStringLiteral("key down");
    case InputEvent::Kind::KeyUp:
        return QStringLiteral("key up");
    case InputEvent::Kind::Text:
        return QStringLiteral("text");
    case InputEvent::Kind::GamepadAdded:
        return QStringLiteral("gamepad added");
    case InputEvent::Kind::GamepadRemoved:
        return QStringLiteral("gamepad removed");
    case InputEvent::Kind::GamepadDown:
        return QStringLiteral("button down");
    case InputEvent::Kind::GamepadUp:
        return QStringLiteral("button up");
    case InputEvent::Kind::GamepadAxis:
        return QStringLiteral("axis");
    }
    return { };
}

/// @brief Finds where @p planned's aims are on surface @p surface of @p port, checks them
///        against its size, and puts @p delivery's steps there. On the port's thread, at the
///        first step. @return why it couldn't, or none.
std::optional<QString> placeSteps(PortState &port, const std::string &surface,
                                  const Planned &planned, Delivery &delivery)
{
    QString error;
    std::optional<SurfacePoint> start;
    std::optional<SurfacePoint> end;
    const auto used = port.withSurface(surface, [&](const Surface &s) {
        const SurfaceSize size = s.size ? s.size() : SurfaceSize();
        start = resolve(s, *planned.start, &error);
        if (!start || !onSurface(*start, size, QStringLiteral("The point"), &error)) {
            start.reset();
            return;
        }
        if (planned.end) {
            end = resolve(s, *planned.end, &error);
            if (!end || !onSurface(*end, size, QStringLiteral("The end"), &error))
                start.reset();
        }
    });
    using Outcome = PortState::SurfaceCall::Outcome;
    if (used.outcome == Outcome::Removed)
        return QStringLiteral("The surface was removed");
    if (used.outcome == Outcome::Threw) {
        return QStringLiteral("The surface's functions threw: %1")
                .arg(QString::fromStdString(used.error));
    }
    if (!start)
        return error;
    // Each step on the line from start, at 0, to end, at 1 (see Planned).
    const SurfacePoint to = end.value_or(*start);
    for (auto &step : delivery.steps) {
        if (!step)
            continue;
        const double t = step->x;
        step->x = start->x + (to.x - start->x) * t;
        step->y = start->y + (to.y - start->y) * t;
    }
    const std::scoped_lock lock(delivery.mutex);
    delivery.start = start;
    delivery.end = end;
    return std::nullopt;
}

/// @brief Surface @p surface's now(), if it has one and it doesn't throw. On its thread.
std::optional<Values> nowOf(PortState &port, const std::string &surface)
{
    std::optional<Values> now;
    (void)port.withSurface(surface, [&](const Surface &s) {
        if (s.now)
            now = s.now();
    });
    return now;
}

/// @brief @p values as "frame=120, tick=300".
QString valuesText(const Values &values)
{
    QStringList parts;
    for (const auto &[key, value] : values) {
        parts << QStringLiteral("%1=%2").arg(QString::fromStdString(key),
                                             toVariant(value).toString());
    }
    return parts.join(QStringLiteral(", "));
}

/// @brief What changed in a port's objects from @p before to @p after, for a reply: a
///        "Changed in thread T's objects:" block, or that nothing did. Starts with a line break.
QString changesText(const std::vector<std::pair<std::string, Values>> &before,
                    const std::vector<std::pair<std::string, Values>> &after, const QString &thread)
{
    constexpr int kShown = 10; // as 0130's
    QStringList lines;
    int count = 0;
    const auto add = [&](const QString &line) {
        if (++count <= kShown)
            lines << QStringLiteral("  ") + line;
    };
    std::map<std::string, const Values *> was;
    for (const auto &[name, values] : before)
        was[name] = &values;
    for (const auto &[name, values] : after) {
        const auto it = was.find(name);
        const QString object = QString::fromStdString(name);
        if (it == was.end()) {
            add(QStringLiteral("%1: added").arg(object));
            continue;
        }
        const Values &old = *it->second;
        was.erase(it);
        for (const auto &[key, value] : values) {
            const auto o = old.find(key);
            const QVariant now = toVariant(value);
            if (o == old.end()) {
                add(QStringLiteral("%1.%2: %3 (new)")
                            .arg(object, QString::fromStdString(key), now.toString()));
            } else if (const QVariant then = toVariant(o->second); then != now) {
                add(QStringLiteral("%1.%2: %3 → %4")
                            .arg(object, QString::fromStdString(key), then.toString(),
                                 now.toString()));
            }
        }
    }
    for (const auto &[name, values] : was) {
        (void)values;
        add(QStringLiteral("%1: removed").arg(QString::fromStdString(name)));
    }
    if (count == 0)
        return QStringLiteral("\nNothing changed in thread %1's port objects.").arg(thread);
    QString text = QStringLiteral("\nChanged in thread %1's port objects:\n").arg(thread)
            + lines.join(QLatin1Char('\n'));
    if (count > kShown)
        text += QStringLiteral("\n  and %1 more").arg(count - kShown);
    return text;
}

/// @brief Notes in @p held what gamepad @p event changed: a gamepad connected or not, a
///        button down or up, an axis away from 0 or back (design 0176).
void noteGamepad(std::vector<InputEvent> &held, const InputEvent &event)
{
    using Kind = InputEvent::Kind;
    const auto erase = [&held](auto &&match) {
        held.erase(std::remove_if(held.begin(), held.end(), match), held.end());
    };
    const auto same = [&event](Kind kind) {
        return [&event, kind](const InputEvent &h) {
            return h.kind == kind && h.gamepad == event.gamepad
                    && h.gamepadControl == event.gamepadControl;
        };
    };
    switch (event.kind) {
    case Kind::GamepadAdded:
        if (std::none_of(held.begin(), held.end(), same(Kind::GamepadAdded)))
            held.push_back(event);
        return;
    case Kind::GamepadRemoved:
        erase([&event](const InputEvent &h) { return h.gamepad == event.gamepad; });
        return;
    case Kind::GamepadDown:
        if (std::none_of(held.begin(), held.end(), same(Kind::GamepadDown)))
            held.push_back(event);
        return;
    case Kind::GamepadUp:
        erase(same(Kind::GamepadDown));
        return;
    case Kind::GamepadAxis:
        erase(same(Kind::GamepadAxis));
        if (event.value != 0)
            held.push_back(event);
        return;
    default:
        return;
    }
}

/// @brief Notes in @p held that @p event put a key or a button down, or let one up.
void noteHeld(std::vector<InputEvent> &held, const InputEvent &event)
{
    using Kind = InputEvent::Kind;
    if (isGamepad(event)) {
        noteGamepad(held, event);
        return;
    }
    if (event.kind == Kind::Move) {
        // A held button is where the pointer is, for a release that names no point (0185).
        for (InputEvent &h : held) {
            if (h.kind == Kind::Press) {
                h.x = event.x;
                h.y = event.y;
            }
        }
        return;
    }
    if (event.kind == Kind::Press || event.kind == Kind::KeyDown) {
        // A key pressed again while held is a repeat: still one key down (design 0163).
        const bool already = std::any_of(held.begin(), held.end(), [&](const InputEvent &h) {
            return h.kind == event.kind && h.button == event.button && h.key == event.key;
        });
        if (!already)
            held.push_back(event);
        return;
    }
    if (event.kind != Kind::Release && event.kind != Kind::KeyUp)
        return;
    const Kind down = event.kind == Kind::Release ? Kind::Press : Kind::KeyDown;
    const auto same = std::find_if(held.rbegin(), held.rend(), [&](const InputEvent &h) {
        return h.kind == down && h.button == event.button && h.key == event.key;
    });
    if (same != held.rend())
        held.erase(std::next(same).base());
}

/// @brief Lets up, in this pump, what @p held still has down, last first: a delivery given
///        up mustn't leave the application holding a key or a button.
void letGo(PortState &port, const std::string &surface, const std::vector<InputEvent> &held)
{
    using Kind = InputEvent::Kind;
    for (auto e = held.rbegin(); e != held.rend(); ++e) {
        InputEvent up = *e;
        switch (up.kind) {
        case Kind::KeyDown:
            up.kind = Kind::KeyUp;
            break;
        case Kind::Press:
            up.kind = Kind::Release;
            break;
        case Kind::GamepadDown:
            up.kind = Kind::GamepadUp;
            break;
        case Kind::GamepadAxis:
            up.value = 0;
            break;
        default:
            continue; // a gamepad stays connected (design 0176)
        }
        bool taken = false;
        (void)port.deliver(surface, up, taken);
    }
}

/// @brief Counts a step of @p delivery as started, on its port's thread; or, for a delivery
///        given up, lets go of what it holds down. @return whether the step is to run.
bool startStep(PortState &port, const std::string &surface, Delivery &delivery)
{
    std::vector<InputEvent> givenUp;
    {
        const std::scoped_lock lock(delivery.mutex);
        if (!delivery.abandoned) {
            ++delivery.started;
            return true;
        }
        givenUp = delivery.held;
        // A gamepad stays connected (design 0176), and forgetHeld() reads which from here,
        // whether it runs before this or after.
        delivery.held.erase(std::remove_if(delivery.held.begin(), delivery.held.end(),
                                           [](const InputEvent &e) {
                                               return e.kind != InputEvent::Kind::GamepadAdded;
                                           }),
                            delivery.held.end());
    }
    letGo(port, surface, givenUp);
    return false;
}

/// @brief Where @p event was, for a reply: " at (20, 20)" for the mouse, " of 'Space'" for a
///        key, or empty.
QString eventWhere(const InputEvent &event)
{
    switch (event.kind) {
    case InputEvent::Kind::Move:
    case InputEvent::Kind::Press:
    case InputEvent::Kind::Release:
    case InputEvent::Kind::Wheel:
        return QStringLiteral(" at (%1, %2)").arg(event.x).arg(event.y);
    case InputEvent::Kind::KeyDown:
    case InputEvent::Kind::KeyUp:
        return QStringLiteral(" of '%1'").arg(QString::fromStdString(event.key));
    case InputEvent::Kind::Text:
        break;
    case InputEvent::Kind::GamepadAdded:
    case InputEvent::Kind::GamepadRemoved:
        return QStringLiteral(" of gamepad %1").arg(event.gamepad);
    case InputEvent::Kind::GamepadDown:
    case InputEvent::Kind::GamepadUp:
        return QStringLiteral(" of gamepad %1's %2")
                .arg(event.gamepad)
                .arg(padName(event.gamepadControl));
    case InputEvent::Kind::GamepadAxis:
        return QStringLiteral(" of gamepad %1's %2 to %3")
                .arg(event.gamepad)
                .arg(padName(event.gamepadControl))
                .arg(event.value, 0, 'f', 2);
    }
    return { };
}

/// @brief Gives @p step to @p surface, noting in @p delivery how it went and the
///        application's clock. @return false if the surface was removed.
bool deliverStep(PortState &port, const std::string &surface, const InputEvent &step,
                 Delivery &delivery)
{
    StepDone done;
    done.kind = step.kind;
    done.where = eventWhere(step);
    const auto delivered = port.deliver(surface, step, done.taken);
    using Outcome = PortState::SurfaceCall::Outcome;
    if (delivered.outcome == Outcome::Removed)
        return false;
    if (delivered.outcome == Outcome::Threw)
        done.error = delivered.error;
    const std::optional<Values> now = nowOf(port, surface);
    const std::scoped_lock lock(delivery.mutex);
    noteHeld(delivery.held, step);
    if (delivery.done.empty())
        delivery.firstNow = now;
    delivery.lastNow = now;
    delivery.done.push_back(std::move(done));
    return true;
}

/// @brief Reads @p port's objects for what @p delivery changed, in the pump after its last
///        event's, then calls @p finished on the server's thread. A game that pumps just
///        before it polls its events handles an event after the pump that gave it (SDL
///        queues a pushed event for SDL_PollEvent()), so the last event's effect shows only
///        by then. The pump counts as a step: a thread that stops pumping before it fails
///        the call, as for an event.
void readAfter(const std::shared_ptr<PortState> &port, const std::string &surface,
               const std::shared_ptr<Delivery> &delivery, const std::shared_ptr<HomeLink> &home,
               const std::function<void()> &finished)
{
    // NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks): as object_invoke's post()
    const bool posted = port->post({ [=] {
                                        if (!startStep(*port, surface, *delivery))
                                            return;
                                        {
                                            const std::scoped_lock lock(delivery->mutex);
                                            if (delivery->readSkipped)
                                                return; // answered without it
                                        }
                                        auto read = port->readAll();
                                        {
                                            const std::scoped_lock lock(delivery->mutex);
                                            delivery->after = std::move(read);
                                        }
                                        home->post(finished);
                                    },
                                     [=] { home->post(finished); } });
    // NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)
    if (!posted)
        home->post(finished); // every event was delivered: answer, without what changed
}

/// @brief Runs step @p index of @p delivery on @p port's thread, then queues the next, which
///        runs in the next pump(); after the last, or a failure, calls @p finished on the
///        server's thread. The first step of a mouse tool finds where it aims (placeSteps()).
void runStep(const std::shared_ptr<PortState> &port, const std::string &surface,
             const std::shared_ptr<const Planned> &planned, std::size_t index,
             const std::shared_ptr<Delivery> &delivery, const std::shared_ptr<HomeLink> &home,
             const std::function<void()> &finished)
{
    // By value: it runs later, on the port's thread, long after this returns.
    const auto fail = [delivery, home, finished](QString why) {
        {
            const std::scoped_lock lock(delivery->mutex);
            delivery->failed = std::move(why);
        }
        home->post(finished);
    };
    // NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks): as object_invoke's post()
    const auto post =
            port->post({ [=] {
                            if (!startStep(*port, surface, *delivery))
                                return;
                            if (index == 0 && planned->start) {
                                if (auto why = placeSteps(*port, surface, *planned, *delivery)) {
                                    fail(std::move(*why));
                                    return;
                                }
                            }
                            if (index == 0) {
                                auto read = port->readAll();
                                const std::scoped_lock lock(delivery->mutex);
                                delivery->before = std::move(read);
                            }
                            const Step &step = delivery->steps.at(index);
                            if (step && !deliverStep(*port, surface, *step, *delivery)) {
                                fail(QStringLiteral("The surface was removed"));
                                return;
                            }
                            if (index + 1 == delivery->steps.size()) {
                                readAfter(port, surface, delivery, home, finished);
                                return;
                            }
                            // Queued while this pump runs, so it runs in the next one.
                            runStep(port, surface, planned, index + 1, delivery, home, finished);
                        },
                         [=] { fail(QStringLiteral("The surface's thread has ended")); } });
    // NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)
    if (!post)
        fail(QStringLiteral("The surface's thread has ended"));
}

/// @brief Where @p aim was, found at @p point: "(10, 20)", "(120, 40) of space 'world', which
///        was (243, 96)", or "'start', at (160, 40)".
QString whereText(const Aim &aim, SurfacePoint point)
{
    QString pixels = QStringLiteral("(%1, %2)").arg(point.x).arg(point.y);
    if (!aim.place.isEmpty())
        return QStringLiteral("'%1', at %2").arg(aim.place, pixels);
    if (!aim.space.isEmpty()) {
        return QStringLiteral("(%1, %2) of space '%3', which was %4")
                .arg(aim.x)
                .arg(aim.y)
                .arg(aim.space, pixels);
    }
    return pixels;
}

/// @brief How a reply begins when the input function threw on @p first, the first event it
///        threw on: never with the tool's heading ("Clicked"), which says it worked.
QString threwText(const QString &surface, const StepDone &first)
{
    return QStringLiteral("The input function threw on %1%2 in surface '%3': %4.")
            .arg(kindName(first.kind), first.where, surface, QString::fromStdString(first.error));
}

/// @brief How a reply begins when no event threw: the heading and where it aimed.
QString doneText(const QString &surface, const Planned &planned, const Delivery &delivery)
{
    QString text = planned.heading;
    if (planned.start && delivery.start)
        text += QStringLiteral(" at ") + whereText(*planned.start, *delivery.start);
    if (planned.end && delivery.end)
        text += QStringLiteral(" to ") + whereText(*planned.end, *delivery.end);
    return text + QStringLiteral(" in surface '%1':").arg(surface);
}

/// @brief The reply to a delivery of @p tool that finished, without what it logged: its
///        text, and whether it is an error, as it is if the surface's input function threw on
///        any of its events, starting with the first (design 0168).
std::pair<QString, bool> reply(const QString &surface, const QString &thread,
                               const Planned &planned, const Delivery &delivery,
                               const std::vector<InputEvent> &held,
                               const std::vector<InputEvent> &pads)
{
    QStringList taken;
    QStringList refused;
    QStringList threw;
    for (const StepDone &d : delivery.done) {
        const QString k = kindName(d.kind);
        if (!d.error.empty()) {
            threw << QStringLiteral("%1 (%2)").arg(k, QString::fromStdString(d.error));
        } else if (d.taken) {
            taken << k;
        } else {
            refused << k;
        }
    }
    const auto firstThrew = std::find_if(delivery.done.begin(), delivery.done.end(),
                                         [](const StepDone &d) { return !d.error.empty(); });
    const bool failed = firstThrew != delivery.done.end();
    QString text = failed ? threwText(surface, *firstThrew) : doneText(surface, planned, delivery);
    text += QStringLiteral(" %1 events over %2 pumps of its thread.")
                    .arg(delivery.done.size())
                    .arg(planned.steps.size());
    if (refused.isEmpty() && threw.isEmpty()) {
        text += QStringLiteral(" The application took each.");
    } else {
        if (!refused.isEmpty()) {
            text += QStringLiteral(" The application didn't take: %1.")
                            .arg(refused.join(QStringLiteral(", ")));
        }
        if (!threw.isEmpty()) {
            text += QStringLiteral(" Its input function threw on: %1.")
                            .arg(threw.join(QStringLiteral(", ")));
        }
    }
    if (delivery.firstNow && delivery.lastNow) {
        const QString first = valuesText(*delivery.firstNow);
        const QString last = valuesText(*delivery.lastNow);
        text += first == last
                ? QStringLiteral(" The application's clock: %1.").arg(last)
                : QStringLiteral(" The application's clock: %1 at the first event, %2 at the "
                                 "last.")
                          .arg(first, last);
    }
    text += QStringLiteral(" Sonde can't see where in the application an event went: check "
                           "its effect in the surface's port objects.");
    if (const QString keys = heldNames(held); !keys.isEmpty()) {
        text += QStringLiteral(" Keys still held: %1 (input_keys with release lets go).").arg(keys);
    }
    if (const QString buttons = heldButtons(held); !buttons.isEmpty()) {
        text += QStringLiteral(" Buttons still held: %1 (input_click with release lets go).")
                        .arg(buttons);
    }
    if (const QString p = padsText(pads); !p.isEmpty()) {
        text += QStringLiteral(" Connected: %1 (input_gamepad with release lets go, with "
                               "connect false unplugs).")
                        .arg(p);
    }
    // A port with no objects has nothing to say changed or didn't.
    if (delivery.before && delivery.after
        && !(delivery.before->empty() && delivery.after->empty())) {
        text += changesText(*delivery.before, *delivery.after, thread);
    } else if (delivery.readSkipped && delivery.before && !delivery.before->empty()) {
        text += QStringLiteral("\nWhat changed in thread %1's port objects isn't known: it "
                               "hasn't pumped since the last event.")
                        .arg(thread);
    }
    return { text, failed };
}

/// @brief What watchDelivery() does when it stops: @p forget what is held and @p unclaim the
///        surface, for a delivery given up; or call @p finished, when only the read after the
///        last event is late.
struct WatchEnds
{
    std::function<void()> forget; ///< See forgetHeld().
    std::function<void()> unclaim; ///< Gives the surface back.
    std::function<void()> finished; ///< Answers the call, as the delivery's end does.
};

/// @brief Gives up @p delivery for @p call when a whole @p limit passes with no step of it
///        started, as for a thread that stops pumping, with @p ends. If every event was
///        delivered, and only the read after the last is late, the call is answered without
///        it instead: nothing was dropped, and what is held stays held. Server's thread.
void watchDelivery(const ToolCall &call, const std::shared_ptr<Delivery> &delivery,
                   std::chrono::milliseconds limit, const QString &surface, const QString &thread,
                   const WatchEnds &ends)
{
    if (limit <= std::chrono::milliseconds::zero())
        return;
    const auto check = std::make_shared<std::function<void(std::size_t)>>();
    // It goes on after a call that was cancelled, which still holds the surface.
    *check = [call, delivery, limit, surface, thread, ends, weak = std::weak_ptr(check),
              context = QPointer<const QObject>(call.context())](std::size_t before) {
        if (!context)
            return;
        std::size_t now = 0;
        bool readLate = false;
        {
            const std::scoped_lock lock(delivery->mutex);
            if (delivery->over)
                return;
            now = delivery->started;
            readLate = now == before && now >= delivery->steps.size();
            if (readLate) {
                delivery->readSkipped = true;
            } else if (now == before) {
                delivery->abandoned = true;
                delivery->over = true;
            }
        }
        if (readLate) {
            ends.finished();
            return;
        }
        if (now != before) {
            // The timer holds the check until it fires: the check holds only itself weakly.
            QTimer::singleShot(limit, context, [c = weak.lock(), now] { (*c)(now); });
            return;
        }
        ends.forget();
        ends.unclaim();
        if (call.isFinished())
            return;
        call.fail(QStringLiteral("Thread %1, which shows surface '%2', didn't pump its port "
                                 "within %3 s, after %4 of the events: it may be busy, or "
                                 "waiting with no wake set. The rest were dropped and won't be "
                                 "delivered later; a key or button still down is let up at its "
                                 "next pump.")
                          .arg(thread, surface)
                          .arg(static_cast<double>(limit.count()) / 1000.0, 0, 'f', 1)
                          .arg(now));
    };
    QTimer::singleShot(limit, call.context(), [check] { (*check)(0); });
}

/// @brief What makes a tool's steps from its arguments; std::nullopt, with the error, if they
///        aren't valid.
using Planner = std::function<std::optional<Planned>(const QJsonObject &args,
                                                     const std::vector<InputEvent> &held,
                                                     int gamepads, QString *error)>;

/// @brief Adds the modifiers that @p held keys down to each of @p steps: a click with Shift
///        held is a shift-click (design 0163).
void withHeldModifiers(std::vector<Step> &steps, const std::vector<InputEvent> &held)
{
    InputEvent mods;
    for (const InputEvent &h : held) {
        // Under the names modifierKey() gives them, as SDL names them.
        mods.shift = mods.shift || h.key == "Left Shift";
        mods.control = mods.control || h.key == "Left Ctrl";
        mods.alt = mods.alt || h.key == "Left Alt";
        mods.meta = mods.meta || h.key == "Left GUI";
    }
    for (Step &step : steps) {
        if (!step)
            continue;
        step->shift = step->shift || mods.shift;
        step->control = step->control || mods.control;
        step->alt = step->alt || mods.alt;
        step->meta = step->meta || mods.meta;
    }
}

/// @brief Gives each move of @p steps the mouse button @p held has down: a move with it held
///        is a drag (design 0185).
void withHeldButtons(std::vector<Step> &steps, const std::vector<InputEvent> &held)
{
    const auto press = std::find_if(held.begin(), held.end(), [](const InputEvent &e) {
        return e.kind == InputEvent::Kind::Press;
    });
    if (press == held.end())
        return;
    for (Step &step : steps) {
        if (step && step->kind == InputEvent::Kind::Move && step->button == 0)
            step->button = press->button;
    }
}

/// @brief Where a delivery went: the surface, its thread, and its port.
struct DeliveredTo
{
    QString surface; ///< The surface's name, for the reply.
    QString thread; ///< Its thread's name, for the reply.
    std::shared_ptr<PortState> port; ///< Its port.
    std::string name; ///< The surface's name, for what is held.
};

/// @brief Ends @p delivery of @p plan: notes what it left held, with @p keepHeld (the keys, or
///        with @p pads the gamepads' state), gives the surface back with @p unclaim, then
///        answers @p call, so that a call sent on its answer finds the surface free. Server's
///        thread.
void finishDelivery(const ToolCall &call, const DeliveredTo &to, const Planned &plan,
                    Delivery &delivery, const InputEvents &events, bool keepHeld, bool pads,
                    const std::function<void()> &unclaim)
{
    {
        const std::scoped_lock lock(delivery.mutex);
        delivery.over = true;
        if (keepHeld)
            setHeld(to.port, to.name, delivery.held, pads);
    }
    unclaim();
    const std::vector<InputEvent> nowHeld = heldOn(to.port, to.name);
    const std::vector<InputEvent> nowPads = heldOn(to.port, to.name, true);
    const std::scoped_lock lock(delivery.mutex);
    if (call.isFinished())
        return;
    if (delivery.failed) {
        call.finish(ToolResult::error(*delivery.failed));
        return;
    }
    const std::pair<QString, bool> done =
            reply(to.surface, to.thread, plan, delivery, nowHeld, nowPads);
    // What it logged, once the event of a stall that ended meanwhile is in (design 0189).
    events.whenNoStallOwed(call, [call, done, events] {
        const QString text = done.first + events.report().text;
        call.finish(done.second ? ToolResult::error(text) : ToolResult::text(text));
    });
}

/// @brief What a delivery given up does with what is held on surface @p name of @p port: lets
///        go of all the keys, the ones held before it included, with @p keys; with @p pads,
///        of the gamepads' buttons and axes, though a gamepad it connected stays connected.
std::function<void()> forgetHeld(const std::shared_ptr<PortState> &port, const std::string &name,
                                 bool keys, bool pads, const std::shared_ptr<Delivery> &delivery)
{
    return [port, name, keys, pads, delivery] {
        if (keys)
            setHeld(port, name, { });
        if (!pads)
            return;
        std::vector<InputEvent> connected;
        {
            const std::scoped_lock lock(delivery->mutex);
            std::copy_if(
                    delivery->held.begin(), delivery->held.end(), std::back_inserter(connected),
                    [](const InputEvent &e) { return e.kind == InputEvent::Kind::GamepadAdded; });
        }
        setHeld(port, name, connected, true);
    };
}

/// @brief The handler of a tool whose steps @p planner makes.
AsyncToolHandler inputHandler(Server &server, QString tool, Planner planner)
{
    // NOLINTNEXTLINE(clang-analyzer-cplusplus.NewDeleteLeaks): the handler is the server's
    return [&server, tool = std::move(tool), planner = std::move(planner)](const ToolCall &call) {
        QString error;
        const QJsonObject args = call.arguments();
        // input_gamepad carries the gamepads' state, and every other tool the keys and mouse
        // buttons held: its delivery lets them up, or holds more, and what it leaves down stays
        // held (designs 0163, 0176, 0185).
        const bool pads = tool == QLatin1String("input_gamepad");
        const auto found = findSurface(args.value(QStringLiteral("window")).toString(),
                                       pads ? Needs::Gamepads : Needs::Input, &error);
        if (!found) {
            call.finish(ToolResult::error(error));
            return;
        }
        // One tool's events at a time: two at once would mix theirs in each pump. Claimed
        // before planning, so that the keys held can't change in between.
        QString holder;
        const auto claim = claimSurface(found->port.get(), found->name, tool, &holder);
        if (!claim) {
            call.finish(ToolResult::error(
                    QStringLiteral("Surface '%1' is still taking %2's events, one a pump: wait "
                                   "for its answer, then try again")
                            .arg(QString::fromStdString(found->name), holder)));
            return;
        }
        const auto unclaim = [port = found->port, name = found->name, claim = *claim] {
            releaseSurface(port.get(), name, claim);
        };
        const std::vector<InputEvent> held = heldOn(found->port, found->name, pads);
        auto planned = planner(args, held, found->gamepads, &error);
        if (planned && planned->steps.size() > kMaxSteps) {
            error = QStringLiteral("That is more than %1 events and pumps").arg(kMaxSteps);
            planned.reset();
        }
        if (!planned) {
            unclaim();
            call.finish(ToolResult::error(error));
            return;
        }
        if (!pads) {
            withHeldModifiers(planned->steps, held);
            withHeldButtons(planned->steps, held);
        }
        const auto delivery = std::make_shared<Delivery>();
        delivery->steps = planned->steps; // before the first post: the port's thread's after
        // Every tool carries what is held: a mouse tool may hold a button, or let one go
        // (design 0185).
        delivery->held = held;
        const auto plan = std::make_shared<const Planned>(std::move(*planned));
        const QString surface = QString::fromStdString(found->name);
        const InputEvents events = InputEvents::record(call);
        const QString thread = QString::fromStdString(found->port->name);
        const auto port = found->port;
        const std::string name = found->name;
        const std::function<void()> finished = [call, surface, thread, plan, delivery, events,
                                                unclaim, port, name, pads] {
            finishDelivery(call, { surface, thread, port, name }, *plan, *delivery, events, true,
                           pads, unclaim);
        };
        if (plan->steps.empty()) {
            // Nothing to deliver, as a release with nothing held: answered now, rather than
            // when the watch gives up on a step that never runs.
            finished();
            return;
        }
        const auto forget = forgetHeld(port, name, !pads, pads, delivery);
        const auto home = ServerPrivate::get(&server)->homeLink;
        runStep(found->port, found->name, plan, 0, delivery, home, finished);
        watchDelivery(call, delivery, server.limits().guiResponseTimeout, surface, thread,
                      { forget, unclaim, finished });
    };
}

/// @brief The schema of the mouse tools, with @p extra.
QJsonObject mouseSchema(const QJsonObject &extra)
{
    QJsonObject props{
        { QStringLiteral("window"),
          Schema::property(JsonType::String,
                           QStringLiteral("Surface; may be left out if "
                                          "there is one.")) },
        { QStringLiteral("object"),
          Schema::property(JsonType::String,
                           QStringLiteral("A place window_list lists; its middle, or x, y "
                                          "in it.")) },
        { QStringLiteral("x"),
          Schema::property(JsonType::Number, QStringLiteral("X: logical pixels, or in 'space'.")) },
        { QStringLiteral("y"), Schema::property(JsonType::Number, QStringLiteral("Y, likewise.")) },
        { QStringLiteral("space"),
          Schema::property(JsonType::String,
                           QStringLiteral("A space window_list lists, such as world cells.")) },
        { QStringLiteral("modifiers"),
          Schema::arrayProperty(Schema::property(JsonType::String, QString()),
                                QStringLiteral("shift, ctrl, alt, meta.")) },
    };
    for (auto it = extra.begin(); it != extra.end(); ++it)
        props.insert(it.key(), it.value());
    return Schema::object(props);
}

/// @brief Adds tool @p name, unless the server has it (from Qt GUI).
void addMouseTool(Server &server, const char *name, const char *title, const QString &description,
                  const QJsonObject &extra)
{
    ToolDefinition def;
    def.name = QString::fromLatin1(name);
    if (server.hasTool(def.name))
        return;
    def.title = QString::fromLatin1(title);
    def.description = description;
    def.inputSchema = mouseSchema(extra);
    server.addAsyncTool(def,
                        inputHandler(server, def.name,
                                     [tool = def.name](const QJsonObject &args,
                                                       const std::vector<InputEvent> &held,
                                                       int /*gamepads*/, QString *error) {
                                         return plan(tool, args, held, error);
                                     }));
}

/// @brief What window_list says of @p surface: its size, description, spaces and places (design
///        0181). On its thread.
QString surfaceText(const Surface &surface, const std::string &thread)
{
    const SurfaceSize size = surface.size ? surface.size() : SurfaceSize();
    QString text =
            QStringLiteral("'%1' (thread %2): %3 × %4 logical pixels, device pixel "
                           "ratio %5")
                    .arg(QString::fromStdString(surface.name), QString::fromStdString(thread))
                    .arg(size.width)
                    .arg(size.height)
                    .arg(size.devicePixelRatio);
    if (!surface.description.empty())
        text += QStringLiteral(": ") + QString::fromStdString(surface.description);
    if (!surface.input) {
        text += QStringLiteral("; takes no input: for window_screenshot only");
    } else if (surface.gamepads > 0) {
        text += QStringLiteral("; takes %1 (input_gamepad)")
                        .arg(surface.gamepads == 1
                                     ? QStringLiteral("a gamepad")
                                     : QStringLiteral("%1 gamepads").arg(surface.gamepads));
    }
    QStringList spaces;
    for (const SurfaceSpace &space : surface.spaces) {
        spaces << (space.description.empty()
                           ? QStringLiteral("'%1'").arg(QString::fromStdString(space.name))
                           : QStringLiteral("'%1' (%2)")
                                     .arg(QString::fromStdString(space.name),
                                          QString::fromStdString(space.description)));
    }
    if (!spaces.isEmpty())
        text += QStringLiteral("\n  spaces (\"space\"): ") + spaces.join(QStringLiteral(", "));
    const std::vector<SurfacePlace> places =
            surface.places ? surface.places() : std::vector<SurfacePlace>();
    if (places.empty())
        return text;
    constexpr std::size_t kShown = 50; // a game may name many: enough to aim, not a dump
    QStringList shown;
    for (std::size_t i = 0; i < places.size() && i < kShown; ++i) {
        const SurfacePlace &p = places.at(i);
        shown << QStringLiteral("'%1' (%2, %3) %4 × %5")
                         .arg(QString::fromStdString(p.name))
                         .arg(p.x)
                         .arg(p.y)
                         .arg(p.width)
                         .arg(p.height);
    }
    text += QStringLiteral("\n  places (\"object\"): ") + shown.join(QStringLiteral(", "));
    if (places.size() > kShown)
        text += QStringLiteral(", and %1 more").arg(places.size() - kShown);
    return text;
}

/// @brief What window_list gathers from each port's thread.
struct Listing
{
    std::mutex mutex; ///< Guards what follows.
    std::vector<std::optional<QString>> ports; ///< Each port's text, once its thread gave it.
    std::size_t waiting = 0; ///< Ports that haven't answered.
    bool answered = false; ///< The call has its reply.
};

/// @brief Answers window_list's @p call from @p listing: the ports that answered, and the
///        surfaces of those that didn't, by name. Server's thread.
void answerListing(const ToolCall &call, Listing &listing,
                   const std::vector<std::shared_ptr<PortState>> &ports, double seconds)
{
    QStringList blocks;
    {
        const std::scoped_lock lock(listing.mutex);
        if (listing.answered)
            return;
        listing.answered = true;
        for (std::size_t i = 0; i < ports.size(); ++i) {
            if (const std::optional<QString> &text = listing.ports.at(i); text.has_value()) {
                blocks << text.value();
                continue;
            }
            for (const std::string &n : ports.at(i)->surfaceNames()) {
                blocks << QStringLiteral("'%1' (thread %2, which didn't pump its port within "
                                         "%3 s: no size or places)")
                                  .arg(QString::fromStdString(n),
                                       QString::fromStdString(ports.at(i)->name))
                                  .arg(seconds, 0, 'f', 1);
            }
        }
    }
    if (call.isFinished())
        return;
    blocks.removeAll(QString());
    call.finish(ToolResult::text(
            blocks.isEmpty() ? QStringLiteral("The application shows no surface now.")
                             : QStringLiteral("Surfaces, which input_* aim at with \"window\": in "
                                              "logical pixels, in a space, or at a place:\n")
                            + blocks.join(QLatin1Char('\n'))));
}

/// @brief What window_list adds for surface @p name of @p port: the keys and mouse buttons
///        held on it, and its gamepads.
QString heldText(const std::shared_ptr<PortState> &port, const std::string &name)
{
    QString text;
    const auto held = heldOn(port, name);
    if (const QString keys = heldNames(held); !keys.isEmpty())
        text += QStringLiteral("\n  keys held: %1").arg(keys);
    if (const QString buttons = heldButtons(held); !buttons.isEmpty())
        text += QStringLiteral("\n  buttons held: %1").arg(buttons);
    if (const QString p = padsText(heldOn(port, name, true)); !p.isEmpty())
        text += QStringLiteral("\n  connected: %1").arg(p);
    return text;
}

/// @brief window_list: asks each port with surfaces for them, on its thread.
void listSurfaces(const ToolCall &call, Server &server)
{
    const auto ports = portsWithSurfaces();
    const auto listing = std::make_shared<Listing>();
    listing->ports.resize(ports.size());
    listing->waiting = ports.size();
    const std::chrono::milliseconds limit = server.limits().guiResponseTimeout;
    const double seconds = static_cast<double>(limit.count()) / 1000.0;
    const auto home = ServerPrivate::get(&server)->homeLink;
    const auto answer = [call, listing, ports, seconds] {
        answerListing(call, *listing, ports, seconds);
    };
    if (ports.empty()) {
        answer();
        return;
    }
    for (std::size_t i = 0; i < ports.size(); ++i) {
        const auto &port = ports.at(i);
        const auto give = [listing, home, answer, i](QString text) {
            const std::scoped_lock lock(listing->mutex);
            listing->ports.at(i) = std::move(text);
            if (--listing->waiting == 0)
                home->post(answer);
        };
        // NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks): as object_invoke's post()
        const bool posted =
                port->post({ [port, give] {
                                QStringList texts;
                                for (const std::string &n : port->surfaceNames()) {
                                    const auto used = port->withSurface(n, [&](const Surface &s) {
                                        texts << surfaceText(s, port->name);
                                        texts.last() += heldText(port, n);
                                    });
                                    if (used.outcome == PortState::SurfaceCall::Outcome::Threw) {
                                        texts << QStringLiteral("'%1': its functions threw: %2")
                                                         .arg(QString::fromStdString(n),
                                                              QString::fromStdString(used.error));
                                    }
                                }
                                give(texts.join(QLatin1Char('\n')));
                            },
                             [give] { give(QString()); } });
        // NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)
        if (!posted)
            give(QString());
    }
    if (limit > std::chrono::milliseconds::zero())
        QTimer::singleShot(limit, call.context(), answer);
}

/// @brief What window_screenshot gets from a surface's thread.
struct Shot
{
    std::mutex mutex; ///< Guards what follows.
    RgbaImage frame; ///< The frame, rows top first, in device pixels.
    SurfaceSize size; ///< The surface's size when it gave the frame.
    std::optional<QString> failed; ///< Why there is no frame.
    /// @brief The region asked for (design 0182), and its "space". Set before the first ask,
    ///        and only read after.
    Detail::ScreenshotRegion asked;
    QString space; ///< "space", for the rectangle; empty for the surface's pixels.
    /// @brief The region on the surface, in its logical pixels, as found in the pump that
    ///        gave the frame; std::nullopt for the whole surface.
    std::optional<QRectF> region;
};

/// @brief Where @p asked is on @p surface, in its logical pixels, with its margin: a place's
///        rectangle, or the rectangle's corners in @p space (design 0182). On its thread.
std::optional<QRectF> regionOn(const Surface &surface, const Detail::ScreenshotRegion &asked,
                               const QString &space, QString *error)
{
    QRectF rect;
    if (!asked.object.isEmpty()) {
        const std::vector<SurfacePlace> places =
                surface.places ? surface.places() : std::vector<SurfacePlace>();
        const auto place = std::find_if(places.begin(), places.end(), [&](const SurfacePlace &p) {
            return QString::fromStdString(p.name) == asked.object;
        });
        if (place == places.end()) {
            // resolve() says which places there are.
            resolve(surface, Aim{ asked.object, { }, 0, 0, false }, error);
            return std::nullopt;
        }
        rect = QRectF(place->x, place->y, place->width, place->height);
    } else if (asked.rect) {
        const QRectF &r = *asked.rect;
        const auto from = resolve(surface, Aim{ { }, space, r.left(), r.top(), true }, error);
        const auto to = resolve(surface, Aim{ { }, space, r.right(), r.bottom(), true }, error);
        if (!from || !to)
            return std::nullopt;
        // A space may run either way: its corners make the rectangle.
        rect = QRectF(QPointF(std::min(from->x, to->x), std::min(from->y, to->y)),
                      QPointF(std::max(from->x, to->x), std::max(from->y, to->y)));
    }
    return Detail::withMargin(rect, asked.margin);
}

/// @brief What a pump got from a surface for window_screenshot.
struct FrameTaken
{
    bool hasFrame = false; ///< The surface has a frame function.
    bool given = false; ///< It gave a frame.
    SurfaceFrame frame; ///< The frame.
    SurfaceSize size; ///< The surface's size as it gave it.
    std::optional<QRectF> region; ///< Where the region asked for is, as it was drawn.
    QString wrongRegion; ///< Why the region asked for isn't on it.
};

/// @brief Asks @p surface for a frame, and where @p shot's region is on it. On its thread.
FrameTaken takeFrame(const Surface &surface, const Shot &shot)
{
    FrameTaken taken;
    taken.hasFrame = static_cast<bool>(surface.frame);
    if (!taken.hasFrame)
        return taken;
    taken.size = surface.size ? surface.size() : SurfaceSize();
    taken.given = surface.frame(taken.frame);
    // Where the region is as the frame was drawn (design 0182).
    if (taken.given && shot.asked.isRegion())
        taken.region = regionOn(surface, shot.asked, shot.space, &taken.wrongRegion);
    return taken;
}

/// @brief @p frame as an image, rows top first; none, with @p error, if its pixels don't
///        match its size.
std::optional<RgbaImage> imageOf(SurfaceFrame frame, QString *error)
{
    const auto w = static_cast<std::size_t>(std::max(0, frame.width));
    const auto h = static_cast<std::size_t>(std::max(0, frame.height));
    if (w == 0 || h == 0 || frame.rgba.size() != w * h * 4U) {
        *error = QStringLiteral("The surface's frame has %1 bytes for %2 × %3 pixels, not 4 a "
                                "pixel")
                         .arg(frame.rgba.size())
                         .arg(frame.width)
                         .arg(frame.height);
        return std::nullopt;
    }
    RgbaImage image{ frame.width, frame.height, std::move(frame.rgba) };
    if (frame.bottomUp) {
        const std::size_t row = w * 4U;
        const auto rowAt = [&image, row](std::size_t y) {
            return image.pixels.begin() + static_cast<std::ptrdiff_t>(y * row);
        };
        for (std::size_t y = 0; y < h / 2; ++y)
            std::swap_ranges(rowAt(y), rowAt(y + 1), rowAt(h - 1 - y));
    }
    return image;
}

/// How many pumps window_screenshot asks a surface for a frame before it gives up.
constexpr int kFrameAsks = 10;

/// @brief Asks surface @p surface of @p port for a frame, in this pump and, while it has
///        none, in each of the next ones, up to kFrameAsks; then calls @p finished on the
///        server's thread.
void askFrame(const std::shared_ptr<PortState> &port, const std::string &surface, int ask,
              const std::shared_ptr<PortRequestState> &request, const std::shared_ptr<Shot> &shot,
              const std::shared_ptr<HomeLink> &home, const std::function<void()> &finished)
{
    const auto fail = [shot, home, finished](QString why) {
        {
            const std::scoped_lock lock(shot->mutex);
            shot->failed = std::move(why);
        }
        home->post(finished);
    };
    // NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks): as object_invoke's post()
    const bool posted = port->post(
            { [=] {
                 if (ask == 0 && !request->start())
                     return; // the call gave up on it
                 FrameTaken taken;
                 const auto used = port->withSurface(
                         surface, [&](const Surface &s) { taken = takeFrame(s, *shot); });
                 using Outcome = PortState::SurfaceCall::Outcome;
                 if (used.outcome == Outcome::Removed) {
                     fail(QStringLiteral("The surface was removed"));
                     return;
                 }
                 if (used.outcome == Outcome::Threw) {
                     fail(QStringLiteral("Its frame function threw: %1")
                                  .arg(QString::fromStdString(used.error)));
                     return;
                 }
                 if (!taken.hasFrame) {
                     fail(QStringLiteral("The surface gives no frames: it has no frame "
                                         "function. Aim by its spaces and places "
                                         "(window_list)."));
                     return;
                 }
                 if (!taken.given) {
                     if (ask + 1 < kFrameAsks) {
                         askFrame(port, surface, ask + 1, request, shot, home, finished);
                         return;
                     }
                     fail(QStringLiteral("The surface gave no frame in %1 pumps of its thread")
                                  .arg(kFrameAsks));
                     return;
                 }
                 if (!taken.wrongRegion.isEmpty()) {
                     fail(taken.wrongRegion);
                     return;
                 }
                 QString invalid;
                 auto image = imageOf(std::move(taken.frame), &invalid);
                 if (!image) {
                     fail(invalid);
                     return;
                 }
                 {
                     const std::scoped_lock lock(shot->mutex);
                     shot->frame = std::move(*image);
                     shot->size = taken.size;
                     shot->region = taken.region;
                 }
                 home->post(finished);
             },
              [fail] { fail(QStringLiteral("The surface's thread has ended")); } });
    // NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)
    if (!posted)
        fail(QStringLiteral("The surface's thread has ended"));
}

/// @brief window_screenshot's reply for region @p asked of @p shot's frame (design 0182): its device
///        pixels, scaled down only to fit @p maxSize, and how they map to the surface's, which
///        is @p logicalW × @p logicalH.
ToolResult regionReply(const QString &surface, const Shot &shot, const QRectF &asked,
                       double logicalW, double logicalH, int maxSize)
{
    const QRectF bounds(0, 0, logicalW, logicalH);
    const QRectF cut = asked.intersected(bounds);
    if (cut.isEmpty()) {
        return ToolResult::error(
                QStringLiteral("The region (%1, %2) %3 × %4 is outside surface '%5', which is "
                               "%6 × %7 logical pixels")
                        .arg(asked.x())
                        .arg(asked.y())
                        .arg(asked.width())
                        .arg(asked.height())
                        .arg(surface)
                        .arg(logicalW)
                        .arg(logicalH));
    }
    const double dprX = shot.frame.width / logicalW;
    const double dprY = shot.frame.height / logicalH;
    const QRect pixels =
            QRectF(cut.x() * dprX, cut.y() * dprY, cut.width() * dprX, cut.height() * dprY)
                    .toAlignedRect()
            & QRect(0, 0, shot.frame.width, shot.frame.height);
    RgbaImage part{ pixels.width(), pixels.height(), { } };
    const auto row = static_cast<std::size_t>(shot.frame.width) * 4U;
    const auto width = static_cast<std::size_t>(pixels.width()) * 4U;
    part.pixels.reserve(width * static_cast<std::size_t>(pixels.height()));
    for (int y = pixels.top(); y <= pixels.bottom(); ++y) {
        const auto from = shot.frame.pixels.begin()
                + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(y) * row
                                              + static_cast<std::size_t>(pixels.left()) * 4U);
        part.pixels.insert(part.pixels.end(), from, from + static_cast<std::ptrdiff_t>(width));
    }
    const double shrink =
            std::min(1.0, maxSize / static_cast<double>(std::max(part.width, part.height)));
    const int w = std::max(1, static_cast<int>(std::lround(part.width * shrink)));
    const int h = std::max(1, static_cast<int>(std::lround(part.height * shrink)));
    const QByteArray png = encodePng(w == part.width ? part : scaledImage(part, w, h));
    if (png.isEmpty())
        return ToolResult::error(QStringLiteral("Encoding the image failed"));
    const double scale = dprX * shrink; // image pixels a logical pixel
    return ToolResult()
            .addImage(png, QStringLiteral("image/png"))
            .addText(QStringLiteral("Surface '%1', region (%2, %3) %4 × %5 logical pixels, "
                                    "%6x%7 px. Surface pixel = (%2 + px / %8, %3 + py / %8) for "
                                    "image pixel (px, py).")
                             .arg(surface)
                             .arg(cut.x())
                             .arg(cut.y())
                             .arg(cut.width())
                             .arg(cut.height())
                             .arg(w)
                             .arg(h)
                             .arg(scale)
                     + Detail::cutNote(asked, cut, QStringLiteral("the surface's edge")));
}

/// @brief window_screenshot's reply: @p shot's frame scaled to the surface's logical pixels,
///        or smaller to fit @p maxSize, as a PNG, and how its pixels map to the surface's.
ToolResult screenshotReply(const QString &surface, const Shot &shot, int maxSize)
{
    if (shot.failed)
        return ToolResult::error(*shot.failed);
    // Without a size, the frame's own pixels are the surface's.
    const double logicalW = shot.size.width > 0 ? shot.size.width : shot.frame.width;
    const double logicalH = shot.size.height > 0 ? shot.size.height : shot.frame.height;
    if (const std::optional<QRectF> &region = shot.region; region.has_value())
        return regionReply(surface, shot, *region, logicalW, logicalH, maxSize);
    const double scale = std::min(1.0, maxSize / std::max(logicalW, logicalH));
    const int w = std::max(1, static_cast<int>(std::lround(logicalW * scale)));
    const int h = std::max(1, static_cast<int>(std::lround(logicalH * scale)));
    const QByteArray png = encodePng(scaledImage(shot.frame, w, h));
    if (png.isEmpty())
        return ToolResult::error(QStringLiteral("Encoding the image failed"));
    const QString mapping = scale == 1.0
            ? QStringLiteral("Image pixels are the surface's logical pixels, which input_* "
                             "takes.")
            : QStringLiteral("Surface pixel = (px / %1, py / %1) for image pixel (px, py).")
                      .arg(scale);
    const QString hint = scale < 1.0 && maxSize < 1568
            ? QStringLiteral("\nScaled to %1%: pass maxSize (up to 1568) for detail.")
                      .arg(std::lround(scale * 100))
            : QString();
    return ToolResult()
            .addImage(png, QStringLiteral("image/png"))
            .addText(QStringLiteral("Surface '%1', %2x%3 px, from a frame of %4x%5 device "
                                    "pixels. %6")
                             .arg(surface)
                             .arg(w)
                             .arg(h)
                             .arg(shot.frame.width)
                             .arg(shot.frame.height)
                             .arg(mapping)
                     + hint);
}

/// @brief window_screenshot for a surface: its frame, read on its thread.
void screenshotSurface(const ToolCall &call, Server &server)
{
    const QJsonObject args = call.arguments();
    QString error;
    const auto found =
            findSurface(args.value(QStringLiteral("window")).toString(), Needs::Any, &error);
    if (!found) {
        call.finish(ToolResult::error(error));
        return;
    }
    auto asked = Detail::screenshotRegion(args, &error);
    if (!asked) {
        call.finish(ToolResult::error(error));
        return;
    }
    if (!asked->object.isEmpty())
        asked->hasMargin = true; // a place alone is a region too: a surface has no objects
    if (args.value(QStringLiteral("format")).toString() == QLatin1String("jpeg")) {
        call.finish(ToolResult::error(QStringLiteral("A surface's screenshot is a PNG")));
        return;
    }
    const int maxSize = std::clamp(args.value(QStringLiteral("maxSize")).toInt(1024), 64, 8192);
    const auto shot = std::make_shared<Shot>();
    shot->asked = *asked;
    shot->space = args.value(QStringLiteral("space")).toString();
    const auto request = std::make_shared<PortRequestState>();
    const QString surface = QString::fromStdString(found->name);
    const auto finished = [call, shot, surface, maxSize] {
        if (call.isFinished())
            return;
        const std::scoped_lock lock(shot->mutex);
        call.finish(screenshotReply(surface, *shot, maxSize));
    };
    askFrame(found->port, found->name, 0, request, shot, ServerPrivate::get(&server)->homeLink,
             finished);
    const std::chrono::milliseconds limit = server.limits().guiResponseTimeout;
    if (limit <= std::chrono::milliseconds::zero())
        return;
    QTimer::singleShot(
            limit, call.context(),
            [call, request, limit, surface, thread = QString::fromStdString(found->port->name)] {
                if (call.isFinished())
                    return;
                const QString seconds =
                        QString::number(static_cast<double>(limit.count()) / 1000.0, 'f', 1);
                call.fail(request->abandon() ? QStringLiteral("Thread %1, which shows surface "
                                                              "'%2', didn't pump its port within "
                                                              "%3 s: no frame.")
                                                       .arg(thread, surface, seconds)
                                             : QStringLiteral("Surface '%1' gave no frame within "
                                                              "%2 s.")
                                                       .arg(surface, seconds));
            });
}

/// @brief Adds window_screenshot for surfaces, unless the server has it.
void addScreenshot(Server &server)
{
    ToolDefinition def;
    def.name = QStringLiteral("window_screenshot");
    if (server.hasTool(def.name))
        return;
    def.title = QStringLiteral("Screenshot");
    def.description = QStringLiteral("Capture a surface's last frame, or a region (x, y, width, "
                                     "height) of it, as a PNG.");
    def.inputSchema = Schema::object({
            { QStringLiteral("window"),
              Schema::property(JsonType::String,
                               QStringLiteral("Surface; may be left out if there is one.")) },
            { QStringLiteral("object"),
              Schema::property(JsonType::String, QStringLiteral("Place, with margin.")) },
            { QStringLiteral("x"), Schema::property(JsonType::Number, { }) },
            { QStringLiteral("y"), Schema::property(JsonType::Number, { }) },
            { QStringLiteral("width"), Schema::property(JsonType::Number, { }) },
            { QStringLiteral("height"), Schema::property(JsonType::Number, { }) },
            { QStringLiteral("space"),
              Schema::property(JsonType::String, QStringLiteral("Space of the region.")) },
            { QStringLiteral("margin"),
              Schema::property(JsonType::Number, QStringLiteral("Px around object or region.")) },
            { QStringLiteral("maxSize"),
              Schema::property(JsonType::Integer, QStringLiteral("Longest edge.")) },
    });
    def.annotations = QJsonObject{ { QStringLiteral("readOnlyHint"), true } };
    server.addAsyncTool(def, [&server](const ToolCall &call) { screenshotSurface(call, server); });
}

/// @brief Adds window_list for surfaces, unless the server has it.
void addWindowList(Server &server)
{
    ToolDefinition def;
    def.name = QStringLiteral("window_list");
    if (server.hasTool(def.name))
        return;
    def.title = QStringLiteral("List windows");
    def.description = QStringLiteral("List the surfaces the application draws: size, spaces "
                                     "and places to aim at.");
    def.inputSchema = Schema::object({ });
    def.annotations = QJsonObject{ { QStringLiteral("readOnlyHint"), true } };
    server.addAsyncTool(def, [&server](const ToolCall &call) { listSurfaces(call, server); });
}

/// @brief Adds input_keys and input_text for surfaces, unless the server has them.
void addKeyboardTools(Server &server)
{
    const QJsonObject window{ { QStringLiteral("window"),
                                Schema::property(JsonType::String,
                                                 QStringLiteral("Surface; may be left out if "
                                                                "there is one.")) } };
    ToolDefinition keys;
    keys.name = QStringLiteral("input_keys");
    if (!server.hasTool(keys.name)) {
        keys.title = QStringLiteral("Press keys");
        keys.description = QStringLiteral(
                "Press keys on a surface: 'Space', 'Ctrl+S', 'W+D', or a sequence: 'Ctrl+K, "
                "Ctrl+C'. One key event a pump of its thread.");
        QJsonObject props = window;
        props.insert(QStringLiteral("keys"),
                     Schema::property(JsonType::String, QStringLiteral("Key sequence.")));
        props.insert(QStringLiteral("repeat"),
                     Schema::property(JsonType::Integer, QStringLiteral("Times to press.")));
        props.insert(QStringLiteral("frames"),
                     Schema::property(JsonType::Integer,
                                      QStringLiteral("Pumps each key stays down; default 1.")));
        props.insert(QStringLiteral("hold"),
                     Schema::property(JsonType::Boolean, QStringLiteral("Keep them down.")));
        props.insert(QStringLiteral("release"),
                     Schema::property(JsonType::Boolean, QStringLiteral("Let go; no keys: all.")));
        keys.inputSchema = Schema::object(props);
        server.addAsyncTool(keys, inputHandler(server, keys.name, planKeys));
    }
    ToolDefinition text;
    text.name = QStringLiteral("input_text");
    if (!server.hasTool(text.name)) {
        text.title = QStringLiteral("Type text");
        text.description = QStringLiteral("Type text into a surface, as text-input events ('\\n' "
                                          "presses Return, '\\t' Tab).");
        QJsonObject props = window;
        props.insert(QStringLiteral("text"),
                     Schema::property(JsonType::String, QStringLiteral("Text to type.")));
        text.inputSchema = Schema::object(props, { QStringLiteral("text") });
        server.addAsyncTool(text, inputHandler(server, text.name, planText));
    }
}

/// @brief Adds input_gamepad, at the first surface that takes gamepads (design 0176).
void addGamepadTool(Server &server)
{
    ToolDefinition def;
    def.name = QStringLiteral("input_gamepad");
    if (server.hasTool(def.name))
        return;
    def.title = QStringLiteral("Use a gamepad");
    def.description = QStringLiteral(
            "Press a gamepad's buttons and move its sticks and triggers, on a surface that takes "
            "gamepads, one event a pump; the first use plugs it in. Buttons by position: "
            "'south', 'left_shoulder+south'; axes: {\"left_x\": 1}, -1 to 1, triggers 0 to 1.");
    def.inputSchema = Schema::object({
            { QStringLiteral("window"),
              Schema::property(JsonType::String,
                               QStringLiteral("Surface; may be left out if one takes "
                                              "gamepads.")) },
            { QStringLiteral("gamepad"),
              Schema::property(JsonType::Integer, QStringLiteral("Which, from 0; default 0.")) },
            { QStringLiteral("buttons"),
              Schema::property(JsonType::String, QStringLiteral("Chord: 'south', 'east+north'.")) },
            { QStringLiteral("axes"),
              Schema::property(JsonType::Object,
                               QStringLiteral("Values by axis: left_x, left_y, right_x, "
                                              "right_y, left_trigger, right_trigger.")) },
            { QStringLiteral("frames"),
              Schema::property(JsonType::Integer,
                               QStringLiteral("Pumps they stay down or set; default 1.")) },
            { QStringLiteral("hold"),
              Schema::property(JsonType::Boolean, QStringLiteral("Keep them.")) },
            { QStringLiteral("release"),
              Schema::property(JsonType::Boolean, QStringLiteral("Let go; none named: all.")) },
            { QStringLiteral("connect"),
              Schema::property(JsonType::Boolean,
                               QStringLiteral("true plugs it in; false lets go and unplugs.")) },
    });
    server.addAsyncTool(def, inputHandler(server, def.name, planGamepad));
}

/// @brief Adds the tools for surfaces, where Qt GUI hasn't added its own.
void addSurfaceTools(Server &server)
{
    const QJsonObject frames{ { QStringLiteral("frames"),
                                Schema::property(JsonType::Integer,
                                                 QStringLiteral("Pumps the button stays "
                                                                "down; default 1.")) } };
    QJsonObject click = frames;
    click.insert(QStringLiteral("button"),
                 Schema::enumProperty({ QStringLiteral("left"), QStringLiteral("right"),
                                        QStringLiteral("middle"), QStringLiteral("back"),
                                        QStringLiteral("forward") },
                                      QStringLiteral("Mouse button.")));
    click.insert(QStringLiteral("count"),
                 Schema::property(JsonType::Integer,
                                  QStringLiteral("1 click, 2 double-click, 3 triple-click.")));
    click.insert(QStringLiteral("hold"),
                 Schema::property(JsonType::Boolean, QStringLiteral("Keep the button down.")));
    click.insert(QStringLiteral("release"),
                 Schema::property(JsonType::Boolean,
                                  QStringLiteral("Let go; with no point, where it is.")));
    addMouseTool(server, "input_click", "Click",
                 QStringLiteral("Click at a point of a surface: a move, then press and "
                                "release, each in its own pump of the surface's thread."),
                 click);
    addMouseTool(server, "input_move", "Move pointer",
                 QStringLiteral("Move the pointer to a point of a surface."), { });
    QJsonObject drag = frames;
    drag.insert(QStringLiteral("toObject"),
                Schema::property(JsonType::String, QStringLiteral("End place.")));
    drag.insert(QStringLiteral("toX"),
                Schema::property(JsonType::Number, QStringLiteral("End X.")));
    drag.insert(QStringLiteral("toY"),
                Schema::property(JsonType::Number, QStringLiteral("End Y.")));
    drag.insert(QStringLiteral("button"),
                Schema::enumProperty({ QStringLiteral("left"), QStringLiteral("right"),
                                       QStringLiteral("middle") },
                                     QStringLiteral("Button.")));
    drag.insert(QStringLiteral("steps"),
                Schema::property(JsonType::Integer, QStringLiteral("Moves, one a pump.")));
    addMouseTool(server, "input_drag", "Drag",
                 QStringLiteral("Press, move, release on a surface, one event a pump; "
                                "'frames' holds the button at the end."),
                 drag);
    addMouseTool(server, "input_scroll", "Scroll",
                 QStringLiteral("Turn the mouse wheel over a point of a surface."),
                 { { QStringLiteral("deltaY"),
                     Schema::property(JsonType::Number,
                                      QStringLiteral("Notches; positive scrolls down.")) },
                   { QStringLiteral("deltaX"),
                     Schema::property(JsonType::Number,
                                      QStringLiteral("Notches; positive scrolls right.")) } });
    addKeyboardTools(server);
    addWindowList(server);
    addScreenshot(server);
}

} // namespace

QString padControlName(const std::string &sdl)
{
    return padName(sdl);
}

void portHasSurface(bool takesGamepads)
{
    for (const bool gamepads : { false, true }) {
        if (gamepads && !takesGamepads)
            continue;
        std::vector<std::function<void()>> callbacks;
        {
            SurfacesSeen &s = surfacesSeen(gamepads);
            const std::scoped_lock lock(s.mutex);
            if (s.seen)
                continue;
            s.seen = true;
            callbacks.swap(s.waiting);
        }
        for (const auto &c : callbacks)
            c();
    }
}

void installSurfaceTools(Server &server)
{
    installSurfaceHandover(server);
    // At the first surface, which is added on its own thread: the tools are added on the
    // server's, as model_read is at the first port object with rows.
    struct Target
    {
        std::mutex mutex; ///< Guards server.
        Server *server = nullptr; ///< Null once it is being destroyed.
    };
    const auto target = std::make_shared<Target>();
    target->server = &server;
    QObject::connect(&server, &QObject::destroyed, [target] {
        const std::scoped_lock lock(target->mutex);
        target->server = nullptr;
    });
    // input_gamepad at the first surface that takes gamepads (design 0176).
    for (const bool gamepads : { false, true }) {
        whenSurface(gamepads, [target, gamepads] {
            const std::scoped_lock lock(target->mutex);
            if (target->server == nullptr)
                return;
            QMetaObject::invokeMethod(
                    target->server,
                    [server = QPointer<Server>(target->server), gamepads] {
                        if (!server)
                            return;
                        if (gamepads) {
                            addGamepadTool(*server);
                        } else {
                            addSurfaceTools(*server);
                            addSurfaceRecording(*server);
                        }
                    },
                    Qt::QueuedConnection);
        });
    }
}

} // namespace Sonde::Detail
