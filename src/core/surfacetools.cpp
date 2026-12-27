/// @file surfacetools.cpp
/// @brief The input and window tools for a Surface, a window an application draws without
///        Qt GUI (design 0158): events delivered on the surface's thread, one per pump().

#include "server_p.h"
#include "surfacetools_p.h"
#include "threadport_p.h"
#include <sonde/schema.h>
#include <sonde/server.h>

#include <QtCore/QJsonArray>
#include <QtCore/QPointer>
#include <QtCore/QTimer>

#include <array>
#include <cmath>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace Sonde::Detail {

namespace {

/// @brief Whether a port has had a surface, and what waits for one; process-wide.
struct SurfacesSeen
{
    std::mutex mutex; ///< Guards what follows.
    bool seen = false; ///< A surface has been added.
    std::vector<std::function<void()>> waiting; ///< Called at the first surface.
};

/// @brief The process's SurfacesSeen. Never destroyed: a surface may be added during exit.
SurfacesSeen &surfacesSeen()
{
    static auto *s = new SurfacesSeen;
    return *s;
}

/// @brief Calls @p callback at the first surface, or now if there has been one.
void whenSurface(std::function<void()> callback)
{
    SurfacesSeen &s = surfacesSeen();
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
};

/// @brief The names of every surface, for an error.
QString surfaceList()
{
    QStringList names;
    for (const auto &port : portsWithSurfaces()) {
        for (const std::string &n : port->surfaceNames())
            names << QStringLiteral("'%1'").arg(QString::fromStdString(n));
    }
    return names.isEmpty() ? QStringLiteral("none") : names.join(QStringLiteral(", "));
}

/// @brief The surface @p window names; with none named, the only one. @p error says why
///        there is none.
std::optional<Found> findSurface(const QString &window, QString *error)
{
    std::vector<Found> all;
    for (const auto &port : portsWithSurfaces()) {
        for (const std::string &n : port->surfaceNames())
            all.push_back({ port, n });
    }
    if (window.isEmpty()) {
        if (all.size() == 1)
            return all.front();
        *error = all.empty()
                ? QStringLiteral("The application shows no surface now")
                : QStringLiteral("Name a window: the surfaces are %1").arg(surfaceList());
        return std::nullopt;
    }
    for (const Found &f : all) {
        if (QString::fromStdString(f.name) == window)
            return f;
    }
    *error = QStringLiteral("No surface '%1': the surfaces are %2").arg(window, surfaceList());
    return std::nullopt;
}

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
};

/// @brief A delivery of steps, one per pump(), shared by the port's thread and the call's.
struct Delivery
{
    std::mutex mutex; ///< Guards what follows.
    bool abandoned = false; ///< The call gave up on it: no further step runs.
    std::size_t started = 0; ///< Steps started on the port's thread.
    std::vector<StepDone> done; ///< Steps finished, with their events.
    std::optional<QString> failed; ///< Why it stopped before the last step.
};

/// @brief What a tool's arguments make: the steps, and what the reply calls them.
struct Planned
{
    std::vector<Step> steps; ///< In order.
    double x = 0; ///< Where a mouse tool starts, in the surface's logical pixels.
    double y = 0; ///< Likewise.
    bool aimed = false; ///< A mouse tool's: x, y is checked against the surface's size.
    std::optional<std::pair<double, double>> end; ///< A drag's end.
    QString heading; ///< What was done, for the reply: "Clicked at (10, 20)".
};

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

/// @brief The steps of @p tool, from @p args. @return std::nullopt, with @p error, if they
///        aren't valid.
std::optional<Planned> planMouse(const QString &tool, const QJsonObject &args, QString *error)
{
    if (args.contains(QStringLiteral("object"))) {
        *error = QStringLiteral("This application's surfaces aim by x and y only: it names no "
                                "objects in them");
        return std::nullopt;
    }
    if (!args.value(QStringLiteral("x")).isDouble()
        || !args.value(QStringLiteral("y")).isDouble()) {
        *error = QStringLiteral("Give x and y, in the surface's logical pixels");
        return std::nullopt;
    }
    Planned p;
    p.x = args.value(QStringLiteral("x")).toDouble();
    p.y = args.value(QStringLiteral("y")).toDouble();
    p.aimed = true;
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
    p.steps.emplace_back(eventAt(Kind::Move, p.x, p.y, mods));
    if (tool == QLatin1String("input_move"))
        return p;
    if (tool == QLatin1String("input_scroll")) {
        InputEvent wheel = eventAt(Kind::Wheel, p.x, p.y, mods);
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
    InputEvent press = eventAt(Kind::Press, p.x, p.y, mods);
    press.button = button;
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
    if (!args.value(QStringLiteral("toX")).isDouble()
        || !args.value(QStringLiteral("toY")).isDouble()) {
        *error = QStringLiteral("Give toX and toY, where the drag ends");
        return std::nullopt;
    }
    if (args.contains(QStringLiteral("via")) || args.contains(QStringLiteral("toObject"))) {
        *error = QStringLiteral("A surface's drag goes straight from x, y to toX, toY: no via "
                                "or toObject");
        return std::nullopt;
    }
    const double toX = args.value(QStringLiteral("toX")).toDouble();
    const double toY = args.value(QStringLiteral("toY")).toDouble();
    const int moves = args.value(QStringLiteral("steps")).toInt(10);
    if (moves < 1 || moves > 100) {
        *error = QStringLiteral("steps is from 1 to 100");
        return std::nullopt;
    }
    press.clicks = 1;
    p.steps.emplace_back(press);
    for (int i = 1; i <= moves; ++i) {
        const double t = static_cast<double>(i) / moves;
        InputEvent move = eventAt(Kind::Move, p.x + (toX - p.x) * t, p.y + (toY - p.y) * t, mods);
        move.button = button; // held
        p.steps.emplace_back(move);
    }
    holdFor(p.steps, frames);
    InputEvent release = eventAt(Kind::Release, toX, toY, mods);
    release.button = button;
    release.clicks = 1;
    p.steps.emplace_back(release);
    p.end = std::make_pair(toX, toY);
    return p;
}

/// @brief The steps of mouse tool @p tool, from @p args, with the reply's heading.
std::optional<Planned> plan(const QString &tool, const QJsonObject &args, QString *error)
{
    auto p = planMouse(tool, args, error);
    if (!p)
        return p;
    QString verb = QStringLiteral("Moved");
    if (tool == QLatin1String("input_click")) {
        verb = QStringLiteral("Clicked");
    } else if (tool == QLatin1String("input_drag")) {
        verb = QStringLiteral("Dragged");
    } else if (tool == QLatin1String("input_scroll")) {
        verb = QStringLiteral("Scrolled");
    }
    p->heading = QStringLiteral("%1 at (%2, %3)").arg(verb).arg(p->x).arg(p->y);
    if (p->end)
        p->heading += QStringLiteral(" to (%1, %2)").arg(p->end->first).arg(p->end->second);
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

/// @brief The modifier @p name names, as a key's name ("Ctrl"), set on @p event; empty if
///        it isn't one.
QString modifierKey(const QString &name, InputEvent &event)
{
    const QString m = name.toLower();
    if (m == QLatin1String("ctrl") || m == QLatin1String("control")) {
        event.control = true;
        return QStringLiteral("Ctrl");
    }
    if (m == QLatin1String("shift")) {
        event.shift = true;
        return QStringLiteral("Shift");
    }
    if (m == QLatin1String("alt") || m == QLatin1String("option")) {
        event.alt = true;
        return QStringLiteral("Alt");
    }
    if (m == QLatin1String("meta") || m == QLatin1String("cmd") || m == QLatin1String("command")) {
        event.meta = true;
        return QStringLiteral("Meta");
    }
    return { };
}

/// @brief Adds to @p steps one chord, such as "Ctrl+S": its modifiers down, the key down,
///        held @p frames pumps, the key up and the modifiers up, one event a pump, each with
///        the chord's modifiers. @return false, with @p error, if it isn't one.
bool planChord(const QString &chord, int frames, std::vector<Step> &steps, QString *error)
{
    QString keyPart = chord;
    QStringList modifiers;
    // "Ctrl++" is Ctrl and the + key; "+" alone is the + key.
    if (chord.size() > 1 && chord.endsWith(QLatin1String("++"))) {
        keyPart = QStringLiteral("+");
        modifiers = chord.chopped(2).split(QLatin1Char('+'));
    } else if (chord != QLatin1String("+")) {
        modifiers = chord.split(QLatin1Char('+'));
        keyPart = modifiers.takeLast();
    }
    keyPart = keyPart.trimmed();
    if (keyPart.isEmpty()) {
        *error = QStringLiteral("'%1' has no key").arg(chord);
        return false;
    }
    InputEvent held;
    QStringList modifierKeys;
    for (const QString &m : modifiers) {
        const QString k = modifierKey(m.trimmed(), held);
        if (k.isEmpty()) {
            *error = QStringLiteral("Unknown modifier '%1' in '%2': Ctrl, Shift, Alt or Meta")
                             .arg(m.trimmed(), chord);
            return false;
        }
        modifierKeys << k;
    }
    const auto key = [&held](InputEvent::Kind kind, const QString &name) {
        InputEvent e = held;
        e.kind = kind;
        e.key = name.toStdString();
        return e;
    };
    for (const QString &m : modifierKeys)
        steps.emplace_back(key(InputEvent::Kind::KeyDown, m));
    steps.emplace_back(key(InputEvent::Kind::KeyDown, keyName(keyPart)));
    holdFor(steps, frames);
    steps.emplace_back(key(InputEvent::Kind::KeyUp, keyName(keyPart)));
    for (auto m = modifierKeys.crbegin(); m != modifierKeys.crend(); ++m)
        steps.emplace_back(key(InputEvent::Kind::KeyUp, *m));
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

/// @brief input_keys' steps: each chord of the sequence, @p repeat times.
std::optional<Planned> planKeys(const QJsonObject &args, QString *error)
{
    if (refuseQtOnly(args, error))
        return std::nullopt;
    const QString keys = args.value(QStringLiteral("keys")).toString().trimmed();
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
    Planned p;
    for (int r = 0; r < repeat; ++r) {
        // A sequence's chords are parted by a comma and a space, as in QKeySequence.
        for (const QString &chord : keys.split(QLatin1String(", "))) {
            if (!planChord(chord.trimmed(), frames, p.steps, error))
                return std::nullopt;
        }
    }
    p.heading = repeat == 1 ? QStringLiteral("Pressed '%1'").arg(keys)
                            : QStringLiteral("Pressed '%1' %2 times").arg(keys).arg(repeat);
    return p;
}

/// @brief input_text's steps: a text event for each run of text, and Return and Tab pressed
///        for a newline and a tab.
std::optional<Planned> planText(const QJsonObject &args, QString *error)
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
                      p.steps, error);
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
    }
    return { };
}

/// @brief Why @p aim isn't a point of surface @p surface of @p port; none if it is. On the
///        port's thread.
std::optional<QString> checkAim(PortState &port, const std::string &surface,
                                std::pair<double, double> aim)
{
    const auto [x, y] = aim;
    SurfaceSize size;
    const auto sized = port.surfaceSize(surface, size);
    using Outcome = PortState::SurfaceCall::Outcome;
    if (sized.outcome == Outcome::Removed)
        return QStringLiteral("The surface was removed");
    if (sized.outcome == Outcome::Threw) {
        return QStringLiteral("Its size function threw: %1")
                .arg(QString::fromStdString(sized.error));
    }
    if (x < 0 || y < 0 || x >= size.width || y >= size.height) {
        return QStringLiteral("(%1, %2) is outside the surface, which is %3 × %4 logical pixels")
                .arg(x)
                .arg(y)
                .arg(size.width)
                .arg(size.height);
    }
    return std::nullopt;
}

/// @brief Runs step @p index of @p steps on @p port's thread, then queues the next, which
///        runs in the next pump(); after the last, or a failure, calls @p finished on the
///        server's thread. The first step checks @p aim, if any, against the surface's size.
void runStep(const std::shared_ptr<PortState> &port, const std::string &surface,
             const std::shared_ptr<const std::vector<Step>> &steps, std::size_t index,
             std::optional<std::pair<double, double>> aim,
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
                            {
                                const std::scoped_lock lock(delivery->mutex);
                                if (delivery->abandoned)
                                    return;
                                ++delivery->started;
                            }
                            if (index == 0 && aim) {
                                if (auto outside = checkAim(*port, surface, *aim)) {
                                    fail(std::move(*outside));
                                    return;
                                }
                            }
                            const Step &step = steps->at(index);
                            if (step) {
                                StepDone done;
                                done.kind = step->kind;
                                const auto delivered = port->deliver(surface, *step, done.taken);
                                using Outcome = PortState::SurfaceCall::Outcome;
                                if (delivered.outcome == Outcome::Removed) {
                                    fail(QStringLiteral("The surface was removed"));
                                    return;
                                }
                                if (delivered.outcome == Outcome::Threw)
                                    done.error = delivered.error;
                                const std::scoped_lock lock(delivery->mutex);
                                delivery->done.push_back(std::move(done));
                            }
                            if (index + 1 == steps->size()) {
                                home->post(finished);
                                return;
                            }
                            // Queued while this pump runs, so it runs in the next one.
                            runStep(port, surface, steps, index + 1, aim, delivery, home, finished);
                        },
                         [=] { fail(QStringLiteral("The surface's thread has ended")); } });
    // NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)
    if (!post)
        fail(QStringLiteral("The surface's thread has ended"));
}

/// @brief The reply to a delivery of @p tool that finished.
ToolResult reply(const QString &surface, const Planned &planned, const Delivery &delivery)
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
    QString text = planned.heading;
    text += QStringLiteral(" in surface '%1': %2 events over %3 pumps of its thread.")
                    .arg(surface)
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
    text += QStringLiteral(" Sonde can't see where in the application an event went: check "
                           "its effect in the surface's port objects.");
    return ToolResult::text(text);
}

/// @brief What makes a tool's steps from its arguments; std::nullopt, with the error, if they
///        aren't valid.
using Planner = std::function<std::optional<Planned>(const QJsonObject &args, QString *error)>;

/// @brief The handler of a tool whose steps @p planner makes.
AsyncToolHandler inputHandler(Server &server, Planner planner)
{
    // NOLINTNEXTLINE(clang-analyzer-cplusplus.NewDeleteLeaks): the handler is the server's
    return [&server, planner = std::move(planner)](const ToolCall &call) {
        QString error;
        const QJsonObject args = call.arguments();
        const auto found = findSurface(args.value(QStringLiteral("window")).toString(), &error);
        if (!found) {
            call.finish(ToolResult::error(error));
            return;
        }
        auto planned = planner(args, &error);
        if (!planned) {
            call.finish(ToolResult::error(error));
            return;
        }
        const auto delivery = std::make_shared<Delivery>();
        const auto steps = std::make_shared<const std::vector<Step>>(planned->steps);
        const QString surface = QString::fromStdString(found->name);
        const auto finished = [call, surface, planned = *planned, delivery] {
            if (call.isFinished())
                return;
            const std::scoped_lock lock(delivery->mutex);
            if (delivery->failed) {
                call.finish(ToolResult::error(*delivery->failed));
                return;
            }
            call.finish(reply(surface, planned, *delivery));
        };
        const auto home = ServerPrivate::get(&server)->homeLink;
        std::optional<std::pair<double, double>> aim;
        if (planned->aimed)
            aim = std::make_pair(planned->x, planned->y);
        runStep(found->port, found->name, steps, 0, aim, delivery, home, finished);
        // A thread that stops pumping: each limit with no step started gives up the rest.
        const std::chrono::milliseconds limit = server.limits().guiResponseTimeout;
        if (limit <= std::chrono::milliseconds::zero())
            return;
        const auto check = std::make_shared<std::function<void(std::size_t)>>();
        *check = [call, delivery, limit, surface, weak = std::weak_ptr(check),
                  context = QPointer<const QObject>(call.context()),
                  thread = QString::fromStdString(found->port->name)](std::size_t before) {
            if (call.isFinished() || !context)
                return;
            std::size_t now = 0;
            {
                const std::scoped_lock lock(delivery->mutex);
                now = delivery->started;
                if (now == before)
                    delivery->abandoned = true;
            }
            if (now == before) {
                call.fail(QStringLiteral("Thread %1, which shows surface '%2', didn't pump its "
                                         "port within %3 s, after %4 of the events: it may be "
                                         "busy, or waiting with no wake set. The rest were "
                                         "dropped and won't be delivered later.")
                                  .arg(thread, surface)
                                  .arg(static_cast<double>(limit.count()) / 1000.0, 0, 'f', 1)
                                  .arg(now));
                return;
            }
            // The timer holds the check until it fires: the check holds only itself weakly.
            QTimer::singleShot(limit, context, [c = weak.lock(), now] { (*c)(now); });
        };
        QTimer::singleShot(limit, call.context(), [check] { (*check)(0); });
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
        { QStringLiteral("x"),
          Schema::property(JsonType::Number, QStringLiteral("X, logical pixels.")) },
        { QStringLiteral("y"),
          Schema::property(JsonType::Number, QStringLiteral("Y, logical pixels.")) },
        { QStringLiteral("modifiers"),
          Schema::arrayProperty(Schema::property(JsonType::String, QString()),
                                QStringLiteral("shift, ctrl, alt, meta.")) },
    };
    for (auto it = extra.begin(); it != extra.end(); ++it)
        props.insert(it.key(), it.value());
    return Schema::object(props, { QStringLiteral("x"), QStringLiteral("y") });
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
    server.addAsyncTool(
            def, inputHandler(server, [tool = def.name](const QJsonObject &args, QString *error) {
                return plan(tool, args, error);
            }));
}

/// @brief Adds window_list for surfaces, unless the server has it.
void addWindowList(Server &server)
{
    ToolDefinition def;
    def.name = QStringLiteral("window_list");
    if (server.hasTool(def.name))
        return;
    def.title = QStringLiteral("List windows");
    def.description = QStringLiteral("List the surfaces the application draws, with their "
                                     "threads.");
    def.inputSchema = Schema::object({ });
    def.annotations = QJsonObject{ { QStringLiteral("readOnlyHint"), true } };
    server.addAsyncTool(def, [](const ToolCall &call) {
        QStringList lines;
        for (const auto &port : portsWithSurfaces()) {
            for (const std::string &n : port->surfaceNames()) {
                lines << QStringLiteral("'%1' (thread %2)")
                                 .arg(QString::fromStdString(n),
                                      QString::fromStdString(port->name));
            }
        }
        call.finish(ToolResult::text(
                lines.isEmpty() ? QStringLiteral("The application shows no surface now.")
                                : QStringLiteral("Surfaces, which input_* aim at in logical "
                                                 "pixels:\n")
                                + lines.join(QLatin1Char('\n'))));
    });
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
                "Press keys on a surface: 'Space', 'Ctrl+S', or a sequence: 'Ctrl+K, "
                "Ctrl+C'. One key event a pump of its thread.");
        QJsonObject props = window;
        props.insert(QStringLiteral("keys"),
                     Schema::property(JsonType::String, QStringLiteral("Key sequence.")));
        props.insert(QStringLiteral("repeat"),
                     Schema::property(JsonType::Integer, QStringLiteral("Times to press.")));
        props.insert(QStringLiteral("frames"),
                     Schema::property(JsonType::Integer,
                                      QStringLiteral("Pumps each key stays down; default 1.")));
        keys.inputSchema = Schema::object(props, { QStringLiteral("keys") });
        server.addAsyncTool(keys, inputHandler(server, planKeys));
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
        server.addAsyncTool(text, inputHandler(server, planText));
    }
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
    addMouseTool(server, "input_click", "Click",
                 QStringLiteral("Click at a point of a surface: a move, then press and "
                                "release, each in its own pump of the surface's thread."),
                 click);
    addMouseTool(server, "input_move", "Move pointer",
                 QStringLiteral("Move the pointer to a point of a surface."), { });
    QJsonObject drag = frames;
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
}

} // namespace

void portHasSurface()
{
    std::vector<std::function<void()>> callbacks;
    {
        SurfacesSeen &s = surfacesSeen();
        const std::scoped_lock lock(s.mutex);
        if (s.seen)
            return;
        s.seen = true;
        callbacks.swap(s.waiting);
    }
    for (const auto &c : callbacks)
        c();
}

void installSurfaceTools(Server &server)
{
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
    whenSurface([target] {
        const std::scoped_lock lock(target->mutex);
        if (target->server == nullptr)
            return;
        QMetaObject::invokeMethod(
                target->server,
                [server = QPointer<Server>(target->server)] {
                    if (server)
                        addSurfaceTools(*server);
                },
                Qt::QueuedConnection);
    });
}

} // namespace Sonde::Detail
