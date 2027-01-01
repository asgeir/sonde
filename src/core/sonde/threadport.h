#pragma once

/// @file threadport.h
/// @brief Threads without an event loop (design 0062): a ThreadPort the thread pumps, and a
///        Snapshot it publishes. No Qt types, so code that doesn't use Qt can call it.

#include <sonde/sonde_core_export.h>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <limits>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace Sonde {

namespace Detail {
class PortState;
class SnapshotState;
} // namespace Detail

/// @brief One value a thread shows: nothing, a bool, a 64-bit integer, a double or a string.
///
/// Constructed from any of those, from every other integer type (std::size_t and
/// std::uint64_t included), and from C strings and std::string_view, without the ambiguity a
/// bare std::variant has with an int. An unsigned value above INT64_MAX is held as its
/// decimal string, so that it is shown exactly (design 0102). For more than one, such as a
/// point's x and y or a method's result and a reason, see Values and
/// PortMethod::callForValues.
///
/// It may also hold a list or a record (design 0192), which the tools show as a JSON array
/// or object. Those are kept beside variant(), which then holds std::monostate, so that
/// code that visits every alternative of it keeps building: tell them from nothing with
/// isList() and isRecord().
class SONDE_CORE_EXPORT Value
{
public:
    /// @brief What a Value holds.
    using Variant = std::variant<std::monostate, bool, std::int64_t, double, std::string>;

    /// @brief Nothing.
    Value() = default;
    /// @brief @p b.
    Value(bool b) : m_value(b) { } // NOLINT(*-explicit-constructor): a value, as written
    /// @brief @p i.
    Value(int i) : m_value(std::int64_t{ i }) { } // NOLINT(*-explicit-constructor)
    /// @brief @p i.
    Value(long i) : m_value(static_cast<std::int64_t>(i)) { } // NOLINT(*-explicit-constructor)
    /// @brief @p i.
    Value(long long i) : m_value(static_cast<std::int64_t>(i)) { } // NOLINT(*-explicit-constructor)
    /// @brief @p i.
    // NOLINTNEXTLINE(*-explicit-constructor)
    Value(unsigned int i) : m_value(static_cast<std::int64_t>(i)) { }
    /// @brief @p i; above INT64_MAX, its decimal string.
    // NOLINTNEXTLINE(*-explicit-constructor)
    Value(unsigned long i) : m_value(fromUnsigned(i)) { }
    /// @brief @p i; above INT64_MAX, its decimal string.
    // NOLINTNEXTLINE(*-explicit-constructor)
    Value(unsigned long long i) : m_value(fromUnsigned(i)) { }
    /// @brief @p d.
    Value(double d) : m_value(d) { } // NOLINT(*-explicit-constructor)
    /// @brief @p f.
    Value(float f) : m_value(static_cast<double>(f)) { } // NOLINT(*-explicit-constructor)
    /// @brief @p s.
    Value(std::string s) : m_value(std::move(s)) { } // NOLINT(*-explicit-constructor)
    /// @brief @p s.
    Value(std::string_view s) : m_value(std::string(s)) { } // NOLINT(*-explicit-constructor)
    /// @brief @p s, or nothing for nullptr.
    Value(const char *s) // NOLINT(*-explicit-constructor)
    {
        if (s != nullptr)
            m_value = std::string(s);
    }

    /// @brief A list of @p list (design 0192).
    Value(std::vector<Value> list); // NOLINT(*-explicit-constructor): a value, as written
    /// @brief A record of @p record: values by name (design 0192).
    Value(std::map<std::string, Value> record); // NOLINT(*-explicit-constructor)

    /// @brief What it holds; std::monostate for a list or a record, as for nothing.
    const Variant &variant() const { return m_value; }
    /// @brief Whether it is a list (design 0192).
    bool isList() const { return static_cast<bool>(m_list); }
    /// @brief Whether it is a record (design 0192).
    bool isRecord() const { return static_cast<bool>(m_record); }
    /// @brief Its items, if it is a list; nullptr otherwise.
    const std::vector<Value> *list() const { return m_list.get(); }
    /// @brief Its values by name, if it is a record; nullptr otherwise.
    const std::map<std::string, Value> *record() const { return m_record.get(); }

private:
    /// @brief @p i as an integer, or as its decimal string if it doesn't fit one.
    static Variant fromUnsigned(unsigned long long i)
    {
        if (i > static_cast<unsigned long long>(std::numeric_limits<std::int64_t>::max()))
            return std::to_string(i);
        return static_cast<std::int64_t>(i);
    }

    Variant m_value; ///< What it holds.
    /// A list's items, shared between copies: it doesn't change once made.
    std::shared_ptr<const std::vector<Value>> m_list;
    /// A record's values, shared between copies: it doesn't change once made.
    std::shared_ptr<const std::map<std::string, Value>> m_record;
};

/// @brief Values by name.
using Values = std::map<std::string, Value>;

/// @brief One row of a PortObject's table (design 0102): what model_read shows of it.
struct PortRow
{
    std::vector<std::string> cells; ///< Each column's text, in the order of the headers.
    bool selected = false; ///< Whether it is selected, if the table has a selection.
    bool current = false; ///< Whether it is the current row.
    Values data = { }; ///< Anything else worth reading, added to the row: an id, say.
};

/// @brief What a PortMethod's argument takes (design 0192): object_inspect shows it in the
///        method's signature, and Sonde checks it before calling the method, refusing a call
///        that doesn't fit without calling it. Made with its functions: PortKind::whole(),
///        PortKind::oneOf({"sand", "water"}), and so on.
struct SONDE_CORE_EXPORT PortKind
{
    /// @brief The kinds.
    enum class Type {
        Any, ///< Anything but a list or a record, as an argument without a kind.
        Whole, ///< A whole number: an integer, or a number with no fraction, given as one.
        Number, ///< A number, given as a double.
        Text, ///< A string.
        Flag, ///< A bool.
        OneOf, ///< One of the strings in names.
        List, ///< A list.
        Record, ///< A record.
    };

    /// @brief A whole number; @p description, if any, says what it is.
    static PortKind whole(std::string description = { });
    /// @brief A number, whole or not, passed as a double.
    static PortKind number(std::string description = { });
    /// @brief A string.
    static PortKind text(std::string description = { });
    /// @brief A bool.
    static PortKind flag(std::string description = { });
    /// @brief One of @p names, as a string.
    static PortKind oneOf(std::vector<std::string> names, std::string description = { });
    /// @brief A list.
    static PortKind list(std::string description = { });
    /// @brief A record.
    static PortKind record(std::string description = { });

    Type type = Type::Any; ///< Its kind.
    std::vector<std::string> names = { }; ///< For OneOf: the strings it takes.
    std::string description = { }; ///< Optional: what the argument is, in a few words.
};

/// @brief Rows of a PortObject's table, from a range of them, and what is known of all.
struct PortRows
{
    int total = 0; ///< How many rows there are in all.
    std::vector<std::string> headers = { }; ///< Column headers; may be empty.
    std::vector<PortRow> rows = { }; ///< The rows asked for, from the first asked for.
};

/// @brief A method of a PortObject, for object_invoke (design 0102). Methods of one name are
///        overloads, chosen by the names given or, in order, by their count: an argument
///        that may be left out is an overload without it (design 0177). Two with the same
///        names can't be told apart, and are refused.
struct PortMethod
{
    std::string name; ///< Its name.
    std::vector<std::string> arguments = { }; ///< Its arguments' names, in order.
    /// @brief Calls it with the arguments by name; returns its result, or nothing. To fail,
    ///        throw a std::exception: its what() is the tool's error. To return several values
    ///        by name, a record, set callForValues instead.
    std::function<Value(const Values &arguments)> call = { };
    /// @brief Instead of call(), for a method that gives more than one value, such as a
    ///        point's x and y, or a result and a reason
    ///        (`{ { "ok", false }, { "error", why } }`): returns them by
    ///        name, which object_invoke shows as a map (design 0160). A throw still fails
    ///        the call, for a method that couldn't run. If both are set, Sonde calls this.
    std::function<Values(const Values &arguments)> callForValues = { };
    /// @brief Optional: one line saying what it does and returns, which object_inspect shows
    ///        after its signature (design 0181).
    std::string description = { };
    /// @brief Optional: what its arguments take, by name (design 0192). object_inspect shows
    ///        them, and Sonde checks them before the call. An argument without one takes a
    ///        bool, a number, a string or nothing, as before; only one of kind list or record
    ///        is given a list or a record.
    std::map<std::string, PortKind> kinds = { };
    /// @brief Instead of call() and callForValues(), for a method that answers with rows,
    ///        such as the files of a folder it is given: object_invoke shows them as
    ///        model_read shows a table (design 0192). A throw still fails the call.
    std::function<PortRows(const Values &arguments)> callForRows = { };
    /// @brief Whether it only reads, changing nothing (design 0192): object_inspect says so.
    ///        The application's word, as MCP's readOnlyHint is a server's: Sonde doesn't
    ///        check it.
    bool readOnly = false;
};

/// @brief Something a ThreadPort shows: its class, its name, and how to read and write its
///        values. Sonde calls its functions only inside ThreadPort::pump(), on the thread,
///        and what they throw is the request's error: it doesn't reach the thread's loop.
struct PortObject
{
    std::string className; ///< Its class, as the object tree shows it and specs match it.
    std::string name; ///< Its name (objectName).
    std::function<Values()> read; ///< Its values now.
    /// @brief Optional: sets value @p name; returns whether it could. Its default
    ///        initializer, as every optional member's, lets `{ class, name, read }` leave it
    ///        out without -Wmissing-field-initializers.
    std::function<bool(const std::string &name, const Value &value)> write = { };
    /// @brief Optional: rows @p first to at most @p first + @p count - 1 of its table, read by
    ///        model_read; std::nullopt if it has none now (design 0102).
    std::function<std::optional<PortRows>(int first, int count)> rows = { };
    /// @brief Optional: methods object_invoke calls (design 0102).
    std::vector<PortMethod> methods = { };
    /// @brief Optional: one line saying what it is for and what its values hold, which
    ///        object_inspect shows (design 0181).
    std::string description = { };
    /// @brief Optional: the names of the values write() may set (design 0187). The others
    ///        are read-only: object_inspect marks them so, and object_set refuses them without
    ///        calling write(). Left empty, write() may set any; without write(), none can be.
    std::vector<std::string> settable = { };
};

/// @brief Which object of a ThreadPort, from addObject(), for removeObject() (design 0102).
///
/// Opaque: it can be compared and kept, and an id of an object that was removed never
/// names another one. A default-made id names nothing.
class PortObjectId
{
public:
    /// @brief An id that names nothing.
    PortObjectId() = default;

    /// @brief Whether both name the same object.
    friend bool operator==(PortObjectId a, PortObjectId b) { return a.m_value == b.m_value; }
    /// @brief Whether they name different objects.
    friend bool operator!=(PortObjectId a, PortObjectId b) { return a.m_value != b.m_value; }
    /// @brief An order, for keeping ids in a std::map or std::set.
    friend bool operator<(PortObjectId a, PortObjectId b) { return a.m_value < b.m_value; }

private:
    friend class Detail::PortState;
    /// @brief The id @p value.
    explicit PortObjectId(std::uint64_t value) : m_value(value) { }

    std::uint64_t m_value = 0; ///< A generation and a slot; 0 names nothing.
};

/// @brief Which surface of a ThreadPort, from addSurface(), for removeSurface() (design 0192).
///
/// Opaque, as PortObjectId: an id of a surface that was removed, or replaced by one of the
/// same name, never names another one. A default-made id names nothing.
class SurfaceId
{
public:
    /// @brief An id that names nothing.
    SurfaceId() = default;

    /// @brief Whether both name the same surface.
    friend bool operator==(SurfaceId a, SurfaceId b) { return a.m_value == b.m_value; }
    /// @brief Whether they name different surfaces.
    friend bool operator!=(SurfaceId a, SurfaceId b) { return a.m_value != b.m_value; }
    /// @brief An order, for keeping ids in a std::map or std::set.
    friend bool operator<(SurfaceId a, SurfaceId b) { return a.m_value < b.m_value; }

private:
    friend class Detail::PortState;
    /// @brief The id @p value.
    explicit SurfaceId(std::uint64_t value) : m_value(value) { }

    std::uint64_t m_value = 0; ///< 0 names nothing.
};

/// @brief One input event that Sonde's input tools give a Surface (design 0158), in the order
///        a real device would: a click is a Press, then a Release in a later pump().
struct InputEvent
{
    /// @brief What happened.
    enum class Kind {
        Move, ///< The pointer moved to x, y (with button held, if one is: a drag).
        Press, ///< button went down at x, y.
        Release, ///< button went up at x, y.
        Wheel, ///< The wheel turned by deltaX, deltaY, with the pointer at x, y.
        KeyDown, ///< key went down.
        KeyUp, ///< key went up.
        Text, ///< text was typed, as a text-input event (SDL_EVENT_TEXT_INPUT) carries it.
        /// @brief Gamepad @p gamepad was plugged in. Only to a surface that takes gamepads
        ///        (Surface::gamepads), as are the other gamepad kinds (design 0176).
        GamepadAdded,
        GamepadRemoved, ///< Gamepad @p gamepad was unplugged.
        GamepadDown, ///< Button @p gamepadControl of gamepad @p gamepad went down.
        GamepadUp, ///< Button @p gamepadControl of gamepad @p gamepad went up.
        GamepadAxis, ///< Axis @p gamepadControl of gamepad @p gamepad moved to @p value.
    };
    Kind kind = Kind::Move; ///< What happened.
    double x = 0; ///< Logical pixels from the surface's left edge.
    double y = 0; ///< Logical pixels from the surface's top edge.
    /// @brief The button, numbered as SDL numbers them: 1 left, 2 middle, 3 right, 4 back,
    ///        5 forward. 0 for events without one.
    int button = 0;
    int clicks = 0; ///< On a Press and its Release: 1 for a click, 2 for a double click.
    double deltaX = 0; ///< Wheel: notches to the right; negative to the left.
    double deltaY = 0; ///< Wheel: notches away from the user (up); negative towards.
    /// @brief KeyDown, KeyUp: the key's name, as SDL_GetKeyFromName() takes it ("A",
    ///        "Space", "Return", "Escape", "F5"), modifiers too ("Left Ctrl", "Left Shift",
    ///        "Left Alt", "Left GUI").
    std::string key = { };
    std::string text = { }; ///< Text: what was typed, as UTF-8.
    bool shift = false; ///< Whether Shift is held.
    bool control = false; ///< Whether Ctrl is held.
    bool alt = false; ///< Whether Alt (Option) is held.
    bool meta = false; ///< Whether Meta (Command, the Windows key) is held.
    /// @brief The gamepad kinds: which gamepad, from 0 to Surface::gamepads - 1.
    int gamepad = 0;
    /// @brief GamepadDown, GamepadUp, GamepadAxis: the button or axis, as
    ///        SDL_GetGamepadButtonFromString() and SDL_GetGamepadAxisFromString() take it:
    ///        "a" (the bottom face button), "b" (right), "x" (left), "y" (top), "start",
    ///        "dpup", "leftshoulder", ...; "leftx", "lefty", "rightx", "righty",
    ///        "lefttrigger", "righttrigger".
    std::string gamepadControl = { };
    /// @brief GamepadAxis: a stick's position, -1 to 1 (right and down positive), or a
    ///        trigger's, 0 to 1.
    double value = 0;
};

/// @brief A Surface's size: logical pixels, which events and screenshots count in, and how
///        many device pixels each is.
struct SurfaceSize
{
    double width = 0; ///< Logical pixels.
    double height = 0; ///< Logical pixels.
    double devicePixelRatio = 1; ///< Device pixels per logical pixel.
};

/// @brief A point of a Surface, in its logical pixels.
struct SurfacePoint
{
    double x = 0; ///< From its left edge.
    double y = 0; ///< From its top edge.
};

/// @brief A space an application aims in, other than its surface's pixels: a game's world
///        cells, say (design 0158). The tools' "space" argument names it.
struct SurfaceSpace
{
    std::string name; ///< Its name, such as "world".
    /// @brief Where point @p x, @p y of the space is on the surface now, in logical pixels.
    std::function<SurfacePoint(double x, double y)> toSurface;
    /// @brief Optional: one line saying what a unit of the space is, which window_list shows
    ///        (design 0181).
    std::string description = { };
};

/// @brief Something an application names on its surface, such as a button of its own UI or
///        an entity on screen: the tools' "object" aims at its middle (design 0158).
struct SurfacePlace
{
    std::string name; ///< Its name.
    double x = 0; ///< Its left edge, in the surface's logical pixels.
    double y = 0; ///< Its top edge.
    double width = 0; ///< Its width.
    double height = 0; ///< Its height.
};

/// @brief A frame a Surface drew, for window_screenshot (design 0158): 8-bit RGBA pixels, in
///        device pixels.
struct SurfaceFrame
{
    int width = 0; ///< Device pixels.
    int height = 0; ///< Device pixels.
    std::vector<std::uint8_t> rgba = { }; ///< width × height × 4 bytes; alpha is ignored.
    /// @brief Whether the rows go from the bottom up, as glReadPixels() gives them.
    bool bottomUp = false;
};

/// @brief A window an application draws itself, without Qt GUI, such as a game's SDL window
///        (design 0158): its size, and a way to take input events. With one, the input tools
///        (input_click, input_drag, ...) and window_list work as in a Qt application. Sonde
///        calls its functions only inside ThreadPort::pump(), on the thread, one input event
///        per pump(); what they throw is the call's error.
struct Surface
{
    std::string name; ///< Its name, as window_list shows it and the tools' "window" takes it.
    std::function<SurfaceSize()> size; ///< Its size now.
    /// @brief Takes @p event into the application's own input handling (an SDL game:
    ///        SDL_PushEvent); returns whether the application took it. Optional: left
    ///        empty, the surface is for window_screenshot only, and the input tools refuse
    ///        it (design 0169).
    std::function<bool(const InputEvent &event)> input;
    /// @brief Optional: spaces the tools aim in with "space", besides the surface's pixels.
    std::vector<SurfaceSpace> spaces = { };
    /// @brief Optional: the places on the surface now, which the tools aim at with "object"
    ///        and window_list lists.
    std::function<std::vector<SurfacePlace>()> places = { };
    /// @brief Optional: fills @p frame with a frame drawn, for window_screenshot; returns
    ///        false if it has none yet, and Sonde asks again in each of the next pumps, up
    ///        to 10. So a game that pumps before it draws can note the ask, read its back
    ///        buffer before the next swap, and give that frame at the next ask.
    std::function<bool(SurfaceFrame &frame)> frame = { };
    /// @brief Optional: the application's own clock now, such as its frame and tick; an
    ///        input's reply gives it at the first event and at the last.
    std::function<Values()> now = { };
    /// @brief Optional: how many gamepads it takes. Above 0, input_gamepad gives it the
    ///        gamepad kinds of InputEvent, which input() must then handle (design 0176).
    int gamepads = 0;
    /// @brief Optional: one line saying what it shows and what a logical pixel stands for,
    ///        such as "a logical pixel is a world cell", which window_list shows (design 0181).
    std::string description = { };
};

/// @brief What app_handover tells an application without Qt GUI that shows the turns itself
///        (design 0183), through ThreadPort::setHandover().
struct PortHandover
{
    /// @brief The user's turn: show it, with the agent's message, and a way to hand back
    ///        (ThreadPort::handBack()). Otherwise the agent works, and says so in message.
    bool userHasControl = false;
    bool question = false; ///< The user's turn is to answer the agent's question.
    /// @brief The user's turn is recorded ("show me"): say so, as what they type is kept.
    bool recording = false;
    bool closed = false; ///< The agent is done with turns: hide what shows them.
    std::string message = { }; ///< The agent's message.
    /// @brief The user's turn began with ThreadPort::takeControl(), not the agent's
    ///        app_handover, so there is no message: say "You took control back" (design 0186).
    bool tookControl = false;
};

/// @brief A way into a thread without an event loop (design 0062). Made on the thread, which
///        calls pump() at points where its state is consistent; Sonde's requests for its
///        objects run there. Goes with the thread: requests still waiting then fail.
///
/// A QObject that lives on this thread (a QThread whose run() makes the port) is reached
/// through it too, by object_inspect, object_set, object_invoke and signal_watch.
class SONDE_CORE_EXPORT ThreadPort
{
public:
    /// @brief A port for the calling thread, called @p name in the object tree.
    explicit ThreadPort(std::string name);
    /// @brief Ends it: its objects leave the tree, and waiting requests fail. If Sonde is
    ///        calling the wake function just then, it waits for that call to return, so
    ///        don't end a port while holding a lock the wake function takes.
    ~ThreadPort();
    ThreadPort(const ThreadPort &) = delete;
    ThreadPort &operator=(const ThreadPort &) = delete;

    /// @brief Sets how to wake the thread when it waits for work of its own: Sonde calls
    ///        @p wake, from another thread, after queuing a request, so that the thread
    ///        pumps. Keep it short, and safe from any thread. Once setWake() or the
    ///        destructor returns, the previous wake function is never called again, and it
    ///        and what it captured have been destroyed: each waits for a call of it
    ///        already running. So don't call either from the wake function, or while
    ///        holding a lock the previous wake function takes.
    void setWake(std::function<void()> wake);
    /// @brief Shows @p object, until removeObject() or the port's end. Call it on the
    ///        port's thread. @return Its id, for removeObject().
    PortObjectId addObject(PortObject object);
    /// @brief Stops showing object @p id (design 0102). Call it on the port's thread. Once it
    ///        returns, Sonde never calls the object's functions again, and they and what they
    ///        captured have been destroyed; called from one of the object's own functions, the
    ///        copy that runs goes when that function returns. A request on its way to the
    ///        object fails. An id that isn't one of this port's objects is ignored.
    void removeObject(PortObjectId id);
    /// @brief Shows @p surface, until removeSurface() or the port's end, and gives the
    ///        application the input tools if it has none (design 0158). Call it on the
    ///        port's thread. One of the same name on this port is replaced, and its id then
    ///        names nothing. @return Its id, for removeSurface() (design 0192).
    SurfaceId addSurface(Surface surface);
    /// @brief Stops showing the surface called @p name. Call it on the port's thread. Once
    ///        it returns, Sonde never calls its functions again.
    void removeSurface(const std::string &name);
    /// @brief Stops showing surface @p id (design 0192), as removeSurface() by name. An id
    ///        that names no surface of this port is ignored.
    void removeSurface(SurfaceId id);
    /// @brief Reports @p event, input the application's user gave surface @p surface, for
    ///        sonde record and "show me" (design 0183): the same InputEvent the surface's
    ///        input function takes, mapped back from the application's own event. Call it on
    ///        the port's thread, as the application polls its events; report each the user
    ///        gave, and those Sonde gave, which come back the same way: Sonde leaves those
    ///        out. When nothing records, it returns at once.
    void reportInput(const std::string &surface, const InputEvent &event);
    /// @brief Gives the application app_handover (design 0183): Sonde calls @p handover on
    ///        the port's thread, in a pump, at each change of turn, for the application to
    ///        show in its own UI. Call it on the port's thread. An application that sets none
    ///        has no app_handover, without Qt GUI. An empty function stops showing them:
    ///        app_handover refuses, and a user's turn goes back to the agent.
    void setHandover(std::function<void(const PortHandover &)> handover);
    /// @brief The user hands control back to the agent, with @p reply, what they say, if
    ///        any (design 0183). Call it on the port's thread. Outside the user's turn, it
    ///        does nothing.
    void handBack(const std::string &reply = { });
    /// @brief The user takes control during the agent's turn, with the application's own
    ///        button, as with the Qt hand-over panel's "Take back" (design 0186). Call it on
    ///        the port's thread. The agent's acting tools wait, the handover event says so,
    ///        and in the next pump the handover function is called with the user's turn,
    ///        which handBack() ends.
    /// @return Whether the user's turn started: false in the user's turn already, without
    ///         a handover function (or where Qt GUI shows the turns), and within half a
    ///         second of handBack(), where a double click's second press would land.
    bool takeControl();
    /// @brief Runs the requests that have come in, on this thread. With none, one atomic
    ///        load. Call it only from the thread that made the port.
    void pump();

private:
    std::shared_ptr<Detail::PortState> d; ///< Shared with Sonde, which queues requests.
};

/// @brief State a thread that must never wait hands over (design 0062): a few values,
///        published as often as it likes, which Sonde shows with their age. Read-only.
class SONDE_CORE_EXPORT Snapshot
{
public:
    /// @brief A snapshot called @p name, of class @p className, in the object tree.
    Snapshot(std::string name, std::string className);
    /// @brief Ends it: it leaves the tree.
    ~Snapshot();
    Snapshot(const Snapshot &) = delete;
    Snapshot &operator=(const Snapshot &) = delete;

    /// @brief Hands over @p values. Never waits: if Sonde is reading the last ones at this
    ///        moment, these are dropped, and the next ones get through. Allocates nothing
    ///        beyond the values: in a real-time thread, publish numbers.
    void publish(Values values);

private:
    std::shared_ptr<Detail::SnapshotState> d; ///< Shared with Sonde, which reads it.
};

} // namespace Sonde
