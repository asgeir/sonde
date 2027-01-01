# Sonde in code that isn't Qt, and timing marks

Sonde lives inside a Qt application. This guide covers two things that reach beyond one:

- **Timing marks:** a named point in time with an id, taken from any thread of any
  process with Sonde, Qt or not. `sonde marks` matches them across processes, to time each
  leg of a round trip: a client's command reaching a server, the server's work, and the
  update coming back.
- **Sonde::Embedded:** Sonde in a process with no Qt of its own, such as a server in plain
  C++ around its own event loop. Qt runs inside the library, on a thread of its own.

Why it is built this way: design [0068](../design/0068-sonde-in-code-that-isnt-qt.md).
The examples are [examples/plain-server/](../../examples/plain-server/), a server in plain
C++ and its Qt client, and [examples/grpc-server/](../../examples/grpc-server/), a gRPC
server whose loop Sonde wakes through its completion queue.

## Timing marks

```cpp
#include <sonde/marks.h>   // no Qt types

Sonde::mark("client.send", commandId);    // an id as text
Sonde::mark("decode.done", std::uint64_t{ packet.sequence });   // or as a number
```

- **What a mark holds:** its name, its id, the time (`std::chrono::steady_clock`, in
  nanoseconds) and the thread. The thread is named by its thread port, if it has one
  ([threads without an event loop](extending.md#threads-without-an-event-loop)), else by
  the system's name for it.
- **The id is yours.** Carry it in your own messages, so that each process marks the same
  command with the same id. Sonde knows nothing of your protocol.
- **Cost:** a few tens of nanoseconds. A mark never waits and never allocates, except at a
  thread's first mark: that one makes the thread's ring, and may wait a moment for a lock
  that reading the marks takes too. After that, it is safe in an event loop's callbacks and
  on a real-time thread.
- **As a thread ends,** a mark taken after its ring was given back, by an object destroyed
  late in the thread's end, is dropped.
- **Room:** each thread keeps its latest 8192 marks (about 830 KB), like a flight recorder:
  when the room is full, the oldest go. `Sonde::setMarkCapacity(n)` changes the room for
  threads that take their first mark after the call; without it, the environment variable
  `SONDE_MARK_CAPACITY=n`, from 64 to 1048576 (about 100 MB a thread), sets it when the
  process takes its first mark, so it can change without a rebuild. A name keeps 32 bytes
  and an id 40; longer ones are cut, and the mark says so.
- **Off:** define `SONDE_NO_MARKS` when compiling, and `Sonde::mark()` compiles to nothing.

Marks are in Sonde::Core, so a Qt application has them too, and in Sonde::Embedded.

### Reading marks: `mark_read`

`mark_read` gives the marks after a cursor: each as `[ns after baseNs, name, id, thread]`,
with the next cursor and which clock they are on (design
[0166](../design/0166-marks-lost-and-marks-overwritten.md)). A read from the start, with no
cursor, says how many older marks the rings had already `overwritten`: they keep each
thread's latest. A read from a cursor says how many it `lost`: marks that went between this
read and the last, because a thread took more than its ring keeps. `names` takes
patterns (`"decode.*"`). An application lists it only once it has taken a mark, so one that
never marks doesn't pay for it in its tool list; its clients are told when it appears
(`tools/list_changed`). A cursor past the application's last mark came from an earlier run
of it: `mark_read` then reads from the start of this run, and says `"restarted": true`.

### Timing a round trip: `sonde marks`

Matching thousands of marks by id is a job for a program, not for a model. `sonde marks`
reads the marks of one or more applications, matches them by id, and times each leg:

```text
$ sonde marks client=local:ps-client server=local:ps-server \
      --legs client.send,server.received,server.applied,client.update --for 3
                                    count       p50       p90       p99       max
client.send → server.received         582     97 µs    158 µs    273 µs    479 µs
server.received → server.applied      583    3.4 µs    5.7 µs    7.5 µs     16 µs
server.applied → client.update        582     56 µs    104 µs    180 µs    681 µs
client.send → client.update           583    157 µs    261 µs    440 µs    865 µs
```

- **Each application** is `[LABEL=]WHERE`: `here` (the default: as `--local`, `--url` or
  `--docker` say, before or after the command, so `sonde marks --legs a,b --local NAME`
  reads NAME), the name of one of the project's applications, `local:NAME`, `url:URL` or
  `docker:CONTAINER[:SOCKET]`. An application's name finds it as `--app NAME` does, so
  `sonde marks client server --legs ...` reads both of a project's applications that
  `sonde start --app` started, labelled by their names. `local:NAME` names a socket;
  `--local` is the one `here` is.
- **`--legs`** gives mark names in order. Each pair is a leg, and the last line is the
  whole. An id is counted in a leg if it has both marks; ids that started and didn't reach
  the last mark are counted by where they stopped.
- **Give each pass an id of its own,** such as a frame's number. An id with one of the
  names more than once can't be paired, so it is left out, on a line that says how many
  (`repeatedIds` in `--json`). So is a leg whose end came before its start, on a line for
  that leg (`backwards`): the names may be in the wrong order.
- **`--for SECONDS`** reads the marks taken from now on, for that long. Without it,
  `sonde marks` reads the marks the applications keep now, and says how many older ones
  their rings had overwritten. With it, a mark that went before it was read is lost, and
  `sonde marks` says so: raise `SONDE_MARK_CAPACITY` for that thread's rate. It reads
  every 200 ms, so a thread loses marks only above about 40,000 a second.
- **`--json`** gives the legs, and each id's times, for an analysis or a chart of your own.
- **Without `--legs`** it says how many marks of each name each application has.

**One clock only.** Marks of two processes can be subtracted only if they are on the same
clock: processes on one machine, under one kernel, containers included (Docker gives
containers no clock of their own unless asked to). `sonde marks` checks each
application's clock (on Linux, the kernel's boot id and the container's time namespace)
and refuses to compare marks from different ones. Docker Desktop on macOS and Windows runs
containers in a virtual machine with a kernel, and a clock, of its own: a client on the
host and a server in such a container can't be compared.

## A server with no Qt: Sonde::Embedded

```cmake
find_package(Sonde REQUIRED COMPONENTS Embedded)
target_link_libraries(my-server PRIVATE Sonde::Embedded)   # no Qt in your build
```

```cpp
#include <sonde/embedded.h>

int main()
{
    Sonde::EmbeddedServer sonde("order-server", "1.4.0");
    if (!sonde.start())                         // as SONDE_LOCAL or SONDE_HTTP say
        std::fprintf(stderr, "%s\n", sonde.lastError().c_str());
    runServer();                                // yours, unchanged
}                                               // stops Sonde's thread and joins it
```

- **What it is:** a shared library with Qt (Core and Network) and Sonde::Core inside. Its
  headers, `<sonde/embedded.h>`, `<sonde/marks.h>`, `<sonde/log.h>` and
  `<sonde/threadport.h>`, use no Qt type, so your build needs no Qt headers. The process needs Qt's libraries at run time.
- **`start()`** starts a thread that runs Qt and Sonde's server, and listens where
  `SONDE_LOCAL` or `SONDE_HTTP` say, or where `setLocalName()` and `setHttp()` say.
  Without either, it does nothing, as a Qt application with Sonde does.
- **Start Sonde before anything else uses Qt.** Qt takes the first thread it meets as its
  main thread, and that must be Sonde's. Thread ports and marks don't touch Qt before
  Sonde starts, so the order of those doesn't matter. `start()` refuses, saying why, if
  something else got there first, or in a process that is a Qt application (link
  Sonde::Core there instead).
- **Stop it before `main()` returns** (the destructor does): Qt's static destructors must
  not run while its thread does. A process that exits with Sonde still running says so.
- **Once per process:** Qt stays with the thread it first ran on, so after `stop()`,
  `start()` fails and says why. One EmbeddedServer runs at a time.
- **What the agent sees:** the tools of Sonde::Core, and the state your threads show
  through thread ports and snapshots. `app_info` names the process, its executable and
  where it listens, without the screens and focus of a GUI, so `sonde start` and `sonde
  status` work with it as with a Qt application, `{instance}` included. Stall detection is off: Qt's main thread here is
  Sonde's own, which is never busy.
- **Building it:** `SONDE_BUILD_EMBEDDED` (on by default). On Windows it needs
  `BUILD_SHARED_LIBS=ON`.

### Showing the loop's state

A server's event loop is a thread without a Qt event loop: give it a
[thread port](extending.md#threads-without-an-event-loop), pump it at a point where the
loop's state is consistent, and wake the loop when Sonde has work for it. The plain
server waits in `select()`, so its wake sends a datagram to a socket of its own:

```cpp
Sonde::ThreadPort loop("server-loop");
loop.setWake([wakePort] { sendDatagramTo(wakePort); });  // select() returns, the loop pumps
loop.addObject({ "Stats", "stats",
                 [&] { return Sonde::Values{ { "applied", applied }, { "applyUs", applyUs } }; },
                 [&](const std::string &name, const Sonde::Value &v) { return set(name, v); } });
for (;;) {
    select(...);
    loop.pump();   // Sonde reads and writes the loop's objects here, on its thread
    ...
}
```

An agent can then read and write the loop's state: `object_set` on `stats.applyUs` makes
the example's server slower, and `sonde marks` shows it in the server's own leg. An
object whose values can't all be set names those that can in `settable`, and
`object_inspect` marks the rest read-only
([how a write says no](extending.md#threads-without-an-event-loop)). Which objects to
make, and what is a value and what a method, is in
[designing what a port shows](extending.md#designing-what-a-port-shows); a loop with a
clock also gives the agent a way to pause it and to run a number of steps.

The example's `clients` object is a table, with a method to drop one
([removing, tables and methods](extending.md#removing-tables-and-methods)):

```bash
build/sonde --local ps-server model_read '{"object":"clients"}'
```

```text
@0xa150dabc0 ClientTable#clients: read on its thread, from its port: 1 row(s) x 2 column(s).
```

with the rows in the structured result: `"headers": ["Peer", "Commands"]`, and a row
whose cells are `127.0.0.1:51282` and `62`. `object_invoke` with `"method": "drop"` and
`"args": ["127.0.0.1:51282"]`, or `"args": {"peer": "127.0.0.1:51282"}`, closes that client, on the loop's thread, and says whether it
did, and why not:

```text
Invoked drop -> {"dropped":false,"why":"no client is connected from 10.0.0.1:1"}
```

For a script, `--json` prints the structured result alone, as one line of JSON with the
message in `"$message"`, and `"compact": true` gives each cell as its text alone, so `jq`
can take the cells of each row:

```bash
build/sonde --local ps-server model_read '{"object":"clients","compact":true}' --json | jq -c '.rows[].cells'
```

```text
["127.0.0.1:51968","83"]
```

### Input for a window you draw: Sonde::Surface

A game, or anything else that draws its own window without Qt GUI, can take Sonde's input
tools (`input_click`, `input_move`, `input_drag`, `input_scroll`, `input_keys`,
`input_text`, and `input_gamepad` for a [gamepad](#a-gamepad)) and `window_list`, as a Qt application does. Give its thread port a surface: a name, its size in logical pixels,
and a function that takes an input event into the application's own input handling
(design 0158). An SDL game pushes it onto SDL's queue, so it reaches the game, and Dear
ImGui, as a real mouse's would:

```cpp
Sonde::Surface surface;
surface.name = "main";
surface.size = [&] { return Sonde::SurfaceSize{ widthInPoints, heightInPoints, density }; };
std::deque<std::string> texts;   // what pushed text events point at
surface.input = [&](const Sonde::InputEvent &e) {
    SDL_Event ev{};
    switch (e.kind) {
    case Sonde::InputEvent::Kind::Move:
        ev.type = SDL_EVENT_MOUSE_MOTION;
        ev.motion.windowID = SDL_GetWindowID(window);
        ev.motion.x = float(e.x);
        ev.motion.y = float(e.y);
        break;
    case Sonde::InputEvent::Kind::Press:
    case Sonde::InputEvent::Kind::Release:
        ev.type = e.kind == Sonde::InputEvent::Kind::Press ? SDL_EVENT_MOUSE_BUTTON_DOWN
                                                           : SDL_EVENT_MOUSE_BUTTON_UP;
        ev.button.windowID = SDL_GetWindowID(window);
        ev.button.button = Uint8(e.button);   // numbered as SDL numbers them
        ev.button.down = e.kind == Sonde::InputEvent::Kind::Press;
        ev.button.clicks = Uint8(e.clicks);
        ev.button.x = float(e.x);
        ev.button.y = float(e.y);
        break;
    case Sonde::InputEvent::Kind::KeyDown:
    case Sonde::InputEvent::Kind::KeyUp:
        ev.type = e.kind == Sonde::InputEvent::Kind::KeyDown ? SDL_EVENT_KEY_DOWN
                                                             : SDL_EVENT_KEY_UP;
        ev.key.windowID = SDL_GetWindowID(window);
        ev.key.key = e.key == "Left Alt" ? SDLK_LALT   // SDL on macOS: "Left Option"
                   : e.key == "Left GUI" ? SDLK_LGUI   // and "Left Command"
                   : SDL_GetKeyFromName(e.key.c_str());   // "Space", "S", "Left Ctrl"...
        ev.key.scancode = SDL_GetScancodeFromKey(ev.key.key, nullptr);
        ev.key.mod = (e.shift ? SDL_KMOD_LSHIFT : 0) | (e.control ? SDL_KMOD_LCTRL : 0)
                     | (e.alt ? SDL_KMOD_LALT : 0) | (e.meta ? SDL_KMOD_LGUI : 0);
        ev.key.down = e.kind == Sonde::InputEvent::Kind::KeyDown;
        break;
    case Sonde::InputEvent::Kind::Text:
        if (!SDL_HasEvent(SDL_EVENT_TEXT_INPUT))
            texts.clear();   // the game has read every one pushed
        texts.push_back(e.text);   // SDL keeps the pointer, not the text
        ev.type = SDL_EVENT_TEXT_INPUT;
        ev.text.windowID = SDL_GetWindowID(window);
        ev.text.text = texts.back().c_str();
        break;
    default:
        return false;   // not taken: the reply says so
    }
    return SDL_PushEvent(&ev);
};
const Sonde::SurfaceId shown = loop.addSurface(surface);   // on the loop's thread
// ...
loop.removeSurface(shown);   // or by name; a replaced surface's old id names nothing
```

Sonde calls these functions only in `pump()`, on the loop's thread, and gives the surface
one event a pump. Pumped once a frame, just before the game polls its events, a click's
press and release land in different frames, as a real mouse's do. `frames` holds the
button down for more:

```bash
sonde --local mote input_drag '{"x":100,"y":80,"toX":300,"toY":80,"steps":20,"frames":5}'
```

```text
Dragged at (100, 80) to (300, 80) in surface 'main': 23 events over 27 pumps of its thread. The application took each. Sonde can't see where in the application an event went: check its effect in the surface's port objects.
```

The reply waits for the last event, and says which events the application didn't take.
An event the input function returns `false` for is the application's answer, and the call
still succeeds. One it throws on fails the call, whose error starts with the first event
that threw and its reason ("The input function threw on press at (120, 20) in surface
'world': cell out of the camera's view.") and goes on as the reply would; the call's other
events are still delivered, so a press keeps its release.
Sonde can't see what an event did inside the application, so check its effect in the
port's objects. A loop that stops pumping makes the call fail after the time limit, and the
rest of its events are dropped, never delivered late; a key or button it left down is let
up at the loop's next pump, so the application isn't left holding it. A surface takes one
tool's events at a time: a second tool called meanwhile fails, saying which tool has it,
rather than mix its events with the first's. One call delivers at most 100,000 events and
pumps.

`input_keys` takes a chord such as `Ctrl+S`, or a sequence, `Ctrl+K, Ctrl+C`. It presses a
chord's modifiers first and releases them last, one key event a pump, and names each key
as `SDL_GetKeyFromName()` takes it: a letter in upper case, `Escape`, `PageUp` and `Delete`
for Qt's `Esc`, `PgUp` and `Del`, and `Left Ctrl`, `Left Shift`, `Left Alt` and `Left GUI`
for the modifiers. On macOS, SDL names the last two `Left Option` and `Left Command`, so
`SDL_GetKeyFromName()` doesn't know Sonde's names there, and the example maps them itself. Each event of a chord has its modifiers set too, which a game's own
input, or Dear ImGui, reads from `key.mod` rather than from the modifier keys' events, and
ImGui wants the scancode as well, as in the example. `frames` holds each key down longer. `input_text`
gives a `Text` event for each run of text, for a text field (`SDL_EVENT_TEXT_INPUT`), and
presses Return and Tab for `\n` and `\t`. `SDL_PushEvent()` copies the event but not its
text: the event points at the string it was given, and the game reads it when it polls
the event. So the example keeps a copy, and drops its copies once no text event is left in
SDL's queue, as `pump()` runs before the game polls rather than while it handles an event.
A `std::deque` keeps each string where it is as more are added.

**Dear ImGui** takes the pushed events, but its SDL3 backend also puts the real cursor's
place in every frame, in `ImGui_ImplSDL3_NewFrame()`, while the window has the keyboard
focus and the real mouse isn't over it, as is usual while an agent drives (checked in
ImGui 1.93.1). A pushed event doesn't move SDL's mouse, so a click would land where the
real cursor is, outside the window. Keep where Sonde's pointer is, set in the input
function for each move, press and release, and give it to ImGui again after the backend's
`NewFrame()`:

```cpp
std::optional<ImVec2> sondePointer;   // in surface.input: = ImVec2(float(e.x), float(e.y))
...
ImGui_ImplSDL3_NewFrame();
if (sondePointer && !SDL_GetMouseFocus())   // as the backend put the real cursor in
    ImGui::GetIO().AddMousePosEvent(sondePointer->x, sondePointer->y);
ImGui::NewFrame();
```

While the real mouse is over the window, SDL's own events drive ImGui, as they should.

A chord may have several keys, `W+D`. `"hold": true` leaves the keys down after the call,
so an agent can walk diagonally, or hold W while it presses Space; `"release": true` lets
go of the keys given, or of all of them without `keys`, last pressed first. The surface
keeps no tool's claim while keys are held, so other input goes on meanwhile, and a held
modifier is set in every later event's modifiers. Every input tool's reply ends with
`Keys still held: W, D` while any are, and `window_list` lists them for the surface. Held
keys don't repeat: a game that reads key state, as most do, sees them down until they go
([design 0163](../design/0163-keys-held-down.md)). They are let go when the surface is
removed, and at the end of a `sonde run` script.

A mouse button is held the same way: `input_click` with `"hold": true` presses it and
leaves it down, and with `"release": true` lets go of it where the pointer is, or at the
point given. While it is held, every move carries it, as a drag's do, other input goes on
meanwhile, and a click of the same button is refused. Replies end with
`Buttons still held: left`, and `window_list` lists them for the surface
([design 0185](../design/0185-mouse-buttons-held-down.md)).

#### A gamepad

A surface that sets `gamepads`, how many gamepads it takes, gets `input_gamepad` too
([design 0176](../design/0176-gamepad-input-for-a-surface.md)). It presses buttons and
moves sticks and triggers, one event a pump, and the first use plugs the gamepad in. Its
events have the kinds `GamepadAdded`, `GamepadRemoved`, `GamepadDown`, `GamepadUp` and
`GamepadAxis`, with the gamepad's number in `gamepad`, the control in `gamepadControl` as
`SDL_GetGamepadButtonFromString()` and `SDL_GetGamepadAxisFromString()` take it, and an
axis's value in `value`: -1 to 1 for a stick, right and down positive, and 0 to 1 for a
trigger. A surface without `gamepads` never gets them.

An SDL game turns them into a virtual gamepad of SDL's own. SDL then sends the gamepad
events itself at its next `SDL_PollEvent()`, and `SDL_GetGamepadButton()` and
`SDL_GetGamepadAxis()` read them, so the game can't tell it from a real one; a pushed
event, as for the mouse and keys, would change no state and name no gamepad SDL knows.
SDL drops a gamepad's presses, and a stick moving from rest, while the program has windows
and none has the keyboard, and the game an agent drives is seldom in front: so set
`SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS` while Sonde's gamepad is plugged in, and reset
it when the last is unplugged. Add these cases to the input function above:

```cpp
std::array<SDL_Joystick *, 1> pads{};   // one for each of surface.gamepads
surface.gamepads = int(pads.size());
...
    case Sonde::InputEvent::Kind::GamepadAdded: {
        SDL_VirtualJoystickDesc desc;
        SDL_INIT_INTERFACE(&desc);
        desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;   // SDL maps it as a gamepad itself
        desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
        desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        desc.name = "Sonde gamepad";
        // SDL drops a pad's presses while no window of the program has the keyboard.
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
        pads.at(e.gamepad) = SDL_OpenJoystick(SDL_AttachVirtualJoystick(&desc));
        return pads.at(e.gamepad) != nullptr;
    }
    case Sonde::InputEvent::Kind::GamepadRemoved: {
        const SDL_JoystickID id = SDL_GetJoystickID(pads.at(e.gamepad));
        SDL_CloseJoystick(pads.at(e.gamepad));
        pads.at(e.gamepad) = nullptr;
        if (std::ranges::none_of(pads, [](SDL_Joystick *p) { return p != nullptr; }))
            SDL_ResetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS);   // a real pad's again
        return SDL_DetachVirtualJoystick(id);
    }
    case Sonde::InputEvent::Kind::GamepadDown:
    case Sonde::InputEvent::Kind::GamepadUp:
        return SDL_SetJoystickVirtualButton(
                pads.at(e.gamepad), SDL_GetGamepadButtonFromString(e.gamepadControl.c_str()),
                e.kind == Sonde::InputEvent::Kind::GamepadDown);
    case Sonde::InputEvent::Kind::GamepadAxis: {
        const SDL_GamepadAxis axis = SDL_GetGamepadAxisFromString(e.gamepadControl.c_str());
        const bool trigger = axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER
                || axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER;
        // A stick from -32767 to 32767; a trigger, on the joystick, from -32768 at rest.
        const double v = trigger ? -32768 + e.value * 65535 : e.value * 32767;
        return SDL_SetJoystickVirtualAxis(pads.at(e.gamepad), axis, Sint16(v));
    }
```

The buttons are named by where they are, as SDL's `SDL_GamepadButton` names them: `south`,
`east`, `west`, `north`, `back`, `guide`, `start`, `left_stick`, `right_stick`,
`left_shoulder`, `right_shoulder`, `dpad_up`, `dpad_down`, `dpad_left`, `dpad_right`, and
the rarer ones; the axes are `left_x`, `left_y`, `right_x`, `right_y`, `left_trigger` and
`right_trigger`. SDL's own names (`a`, `leftx`) and a binding's (`pad:south`) are taken too.
`south` is A on an Xbox pad and B on a Nintendo one: what a binding means is the position.

```bash
sonde --local mote input_gamepad '{"buttons":"south","axes":{"left_x":-1},"hold":true}'
```

```text
Holding south, left_x -1.00 on gamepad 0, connecting it first in surface 'main': 3 events over 3 pumps of its thread. The application took each. Sonde can't see where in the application an event went: check its effect in the surface's port objects. Connected: gamepad 0 holds south, left_x -1.00 (input_gamepad with release lets go, with connect false unplugs).
```

Without `hold`, the call lets go after `frames` pumps (1 by default): buttons up and axes
back to 0, in the reverse order. With it, they stay, as `input_keys` holds keys, until
`"release": true` lets go of the controls given, or of all without any. `gamepad` picks
one, from 0. A gamepad stays plugged in until `"connect": false`, which lets go of what it
holds first, or until the surface goes; `"connect": true` alone plugs it in. Every input
tool's reply says which gamepads are connected and what they hold, and so does
`window_list`. A `sonde run` script unplugs, at its end, the gamepads it plugged in.

#### Aiming in the game's own terms

Pixels change when the game scrolls or zooms. A surface can name **spaces** to aim in, such
as a game's world cells, with a function from a point in the space to the surface's pixels,
and **places** to aim at, such as buttons of its own UI or entities on screen. Sonde calls
both on the loop's thread, in the first pump of a call, so they read the game's view as it
is then:

```cpp
surface.spaces = { { "world", [&](double x, double y) {   // a cell, wherever the view is
                        return Sonde::SurfacePoint{ view.x + x * view.scale, view.y + y * view.scale };
                    } } };
surface.places = [&] {
    return std::vector<Sonde::SurfacePlace>{ { "start", 100, 150, 60, 20 } };   // x, y, w, h
};
```

`window_list` lists them, and the size, read on the loop's thread. With the test's surface,
whose world is 4 pixels a cell from (8, 4):

```text
Surfaces, which input_* aim at with "window": in logical pixels, in a space, or at a place:
'main' (thread game-loop): 320 × 200 logical pixels, device pixel ratio 2
  spaces ("space"): 'world'
  places ("object"): 'start' (100, 150) 60 × 20
```

A surface and each space can say what they stand for, in one line `window_list` shows after
the size and after the space's name (design [0181](../design/0181-what-an-object-is-for.md)).
An agent then knows what a logical pixel is before it aims. On a test's surface:

```cpp
surface.description = "a logical pixel is a world cell";
tiles.description = "a tile is 16 cells";   // a Sonde::SurfaceSpace
```

```text
'world' (thread game-loop): 640 × 384 logical pixels, device pixel ratio 8: a logical pixel is a world cell
  spaces ("space"): 'tiles' (a tile is 16 cells), 'screen'
```

`"space": "world"` aims `x` and `y` at a cell, and a drag's `toX` and `toY` too. `object`
aims at a place's middle, or at `x`, `y` from its top-left corner; `toObject` ends a drag at
one. The reply says where each was found:

```bash
sonde --local mote input_click '{"x":10,"y":5,"space":"world"}'
```

```text
Clicked at (10, 5) of space 'world', which was (48, 24) in surface 'main': 3 events over 3 pumps of its thread. The application took each. Sonde can't see where in the application an event went: check its effect in the surface's port objects.
```

A drag goes in a straight line on the surface, from its start to its end, whatever they
are given in.

One window is one surface that takes input. Another way to count on it, such as a
game's cells, is a space on that surface; another picture of the application, such as the
whole map or one of the renderer's passes, is a surface for screenshots only (below). Two
surfaces that take input over one window make the agent choose between them for every
call, list each place twice, and leave the application to choose which one it reports
the user's input on.

#### Seeing it, and when it happened

A surface can give its frames to `window_screenshot`. Sonde asks for one in a pump, and a
game that pumps before it draws has nothing to give yet: its `frame` function returns
false, notes the ask, reads its back buffer before the next swap, and gives that frame at
the next ask. Sonde asks in each pump, up to 10:

```cpp
bool frameWanted = false;
std::optional<Sonde::SurfaceFrame> lastFrame;
surface.frame = [&](Sonde::SurfaceFrame &f) {
    if (!lastFrame) {
        frameWanted = true;   // read it after drawing, below
        return false;
    }
    f = std::move(*lastFrame);
    lastFrame.reset();
    return true;
};
// After drawing, before SDL_GL_SwapWindow():
if (std::exchange(frameWanted, false)) {
    Sonde::SurfaceFrame f{ pixelW, pixelH, std::vector<std::uint8_t>(pixelW * pixelH * 4), true };
    glReadPixels(0, 0, pixelW, pixelH, GL_RGBA, GL_UNSIGNED_BYTE, f.rgba.data());
    lastFrame = std::move(f);   // bottomUp: glReadPixels gives the bottom row first
}
```

Sonde scales the frame to the surface's logical pixels, the ones the input tools take, and
writes a PNG, without the frame's alpha:

```text
Surface 'main', 320x200 px, from a frame of 640x400 device pixels. Image pixels are the surface's logical pixels, which input_* takes.
```

A region of the surface is taken at the frame's own pixels, for its detail: `x`, `y`,
`width` and `height`, in the surface's logical pixels or in a `space`, or a place
(`object`) with a `margin` around it (design
[0182](../design/0182-a-screenshot-of-a-region.md)). On the tests' surface, 40 × 20
logical pixels drawn at 8 device pixels each:

```bash
sonde window_screenshot '{"x":2,"y":3,"width":6,"height":4}'
```

```text
Surface 'world', region (2, 3) 6 × 4 logical pixels, 48x32 px. Surface pixel = (2 + px / 8, 3 + py / 8) for image pixel (px, py).
```

A surface for screenshots only, such as a renderer's buffer that an agent should see but
not click on, leaves `input` empty. `window_list` says it "takes no input: for
window_screenshot only", and an input tool aimed at it fails at once, naming the surfaces
that do take input. A call that names no `window` takes the one surface that takes input,
so a game with one window and such a buffer doesn't need to name its window:

```cpp
Sonde::Surface cells;
cells.name = "render.cells";
cells.size = [&] { return Sonde::SurfaceSize{ grid.width, grid.height, 1 }; };
cells.frame = [&](Sonde::SurfaceFrame &f) { return renderer.copyCells(f); };
port.addSurface(std::move(cells));   // no input: window_screenshot only
```

An input's reply says when it landed, by the application's own clock, if the surface has
a `now` function, such as `[&] { return Sonde::Values{ { "frame", frame }, { "tick", tick } }; }`.
It also says what changed in the port's objects, which the loop's thread reads just before
the first event and in the pump after the last, so that a game that polls its events after
`pump()` has handled the last one by then; and what the application logged meanwhile,
waiting, as in a Qt window, for the event of a stall of the server's thread that ended
during the input ([What did that change?](tools.md#what-did-that-change)). If
the loop doesn't pump again within the time limit, as one that loads a level on that key
might not, the call is answered without what changed: every event was delivered, and a key
it held stays held. From
the test, whose `stats` object counts presses and whose input function logs each one:

```text
Clicked at (1, 1) in surface 'main': 3 events over 3 pumps of its thread. The application took each. The application's clock: frame=337 at the first event, frame=339 at the last. Sonde can't see where in the application an event went: check its effect in the surface's port objects.
Changed in thread game-loop's port objects:
  stats.presses: 7 → 8
Logged:
  #1 16:13:00.115 warning log[game]: pressed {"thread":"game-loop"}
```

A paused game can then be stepped from that tick, and its port objects read as of it.

Three things to know:

- Events pushed onto SDL's queue don't change SDL's device state, as SDL's documentation
  says: a game that reads `SDL_GetMouseState()` instead of events won't see them.
- With Qt GUI in the process, Qt's own input tools stay, and don't reach a surface.
- `input_keys` and `input_text` go where the application has its keyboard focus: a surface
  names no objects to focus, so `object` is refused, and so is `dryRun`.

#### Recording what the user does, and taking turns

`sonde record` and `app_handover` "show" (see [Repro scripts](repro-scripts.md)) record
what the user does as tool calls. In a Qt application Sonde sees the user's input itself;
a window you draw tells it, with `reportInput()`: the same `InputEvent` the surface's
input function takes, mapped back from the application's own event, in the loop that polls
them (design [0183](../design/0183-recording-a-surface.md)):

```cpp
SDL_Event ev;
while (SDL_PollEvent(&ev)) {
    if (const auto e = fromSdl(ev))   // the input function's mapping, the other way
        loop.reportInput("main", *e);
    handle(ev);
}
```

Report every event, the user's and Sonde's alike: Sonde's own come back through SDL's
queue, and Sonde leaves out each one that matches an event it gave that surface and hasn't
seen back yet. When nothing records, `reportInput()` returns at once. Moves aren't
recorded: a press and its release make an `input_click`, or an `input_drag` when the
pointer moved 4 pixels or more; on a place, the click names the place (`object`), with `x`
and `y` within it unless it was near its middle. A key that types text gives way to the
`Text` event that follows it, and text runs into one `input_text`; a key with no `Text`
after it, as in a game that doesn't take text input, and other keys make `input_keys`, a
run of them one sequence; the wheel makes `input_scroll`, and a gamepad's button
`input_gamepad`. With more than one surface, each step names its `window`.

A key or a gamepad's button held for 250 ms or more is a hold: a step with `hold`, the
steps under it, and one with `release`. The time between steps while anything is held is
part of what the user did, so the script waits it, with a real `sleep()`; a pause with
nothing held is written commented out, as in a Qt application. A stick or trigger makes a
step where it turns back and where it comes to rest, and one at least every 250 ms while
it moves; a step holds it where it went (design
[0184](../design/0184-holds-and-sticks-in-a-recording.md)). A mouse button held still as
long is `input_click` with `hold`, the steps under it, and `release`; one that moved is a
drag ([design 0185](../design/0185-mouse-buttons-held-down.md)).

From the test, a click on the place `start`, a right click near its corner, a drag,
typing, a game's `W`, two keys, the wheel, a gamepad's button, W held for 300 ms with
Space tapped under it, a stick flicked right and back, and the left button held on
`start` for 300 ms with the wheel turned under it make this script, which `sonde run`
replays:

```js
input_click({ object: "start" });
input_click({ object: "start", button: "right", x: 2, y: 2 });
input_drag({ toX: 50, toY: 60, x: 10, y: 20 });
input_text({ text: "Hi" });
input_keys({ keys: "W, Return, Ctrl+S" });
input_scroll({ deltaY: 2, x: 10, y: 20 });
input_gamepad({ buttons: "south" });
input_keys({ hold: true, keys: "W" });
sleep(305);  // held while recording
input_keys({ keys: "Space" });
input_keys({ keys: "W", release: true });
input_gamepad({ axes: { left_x: 1 }, hold: true });
input_gamepad({ axes: { left_x: 0 }, hold: true });
input_click({ object: "start", hold: true });
sleep(302);  // held while recording
input_scroll({ object: "start", deltaY: 1 });
input_click({ release: true });
```

A user's event identical to one Sonde gave in the same moment, a click at the same point,
would be taken for Sonde's; it matters only while an agent drives the application during
`sonde record`.

`app_handover` comes to an application without Qt GUI when it sets a handover function.
That is often after the server listens, once the loop's thread runs: a call to
`app_handover` made before then waits up to 5 seconds for it, and is refused, saying so,
if it doesn't come. Sonde has no panel to show there: the application shows the turn in
its own UI, and the user hands control back, or takes it, through the port:

```cpp
loop.setHandover([&](const Sonde::PortHandover &turn) {
    ui.showTurn(turn.userHasControl, turn.message, turn.recording, turn.closed);
});
// The UI's "Hand back" button, on the loop's thread:
loop.handBack(ui.replyText());
// Its "Take control" button, in the agent's turn:
if (!loop.takeControl())
    ui.flash();
```

Sonde calls the function in a pump, on the loop's thread, at each change of turn: `user`,
`question` and `show` give the user control, with the agent's message; `agent` says the
agent works; `close` hides it. While the user has control, the tools that act are refused,
as in a Qt application, and `handBack()` ends the turn. The user can take control in the
agent's turn, as with the Qt panel's "Take back", before the first `app_handover` and after
`close` too: `takeControl()` starts the user's turn, not recorded, and the function is
called with it, with `tookControl` set and no message: say "You took control back". The
agent's tools say "they took it back at 14:05 in the application".
It returns `false` in the user's turn already, with no handover function, and within half
a second of `handBack()`, where a double click on "Hand back" would land its second press.
The `handover` event carries the reply and, after `show`, the steps:

```text
The user handed control to the agent: "that one", and showed you 1 step(s):
  input_click({"object":"start"})
```

Show the turn as Sonde's own panel does, so the user can tell whose it is:

- **A heading:** "Your turn" for `user` and `show`, "Question for you" for `question`,
  "Agent working" for `agent`.
- **The agent's message,** and while `recording`, a line saying that the user's clicks,
  keys and typing are recorded for the agent.
- **In the user's turn,** a reply and a "Hand back" button; **in the agent's,** a "Take
  control" button. Show the agent's turn too, until `closed`, or the user can't tell that
  the agent has it, nor take it back.
- **Leave the panel's own input out of `reportInput()`:** a click on it, or a key or text
  while its reply is being typed. Otherwise a recording of "show me" ends with the reply
  typed as keys and a click on "Hand back", which replay into the application where the
  panel no longer is. If the panel takes the keyboard focus, give it back when the user's
  turn ends, or the application's own keys stop working.

If the port ends during the user's turn, control goes back to the agent, and the event
says the thread ended. `setHandover({})` stops showing turns: a user's turn goes back to
the agent, and `app_handover` refuses until a function is set again.

### Logging: Sonde::log()

```cpp
#include <sonde/log.h>   // no Qt types

Sonde::log(Sonde::LogLevel::Info, "server.clients", peer + " connected");
```

The line becomes a `log` event, as `qInfo()` does in a Qt application: `event_read` and
`event_wait` read it, with its level, category and the thread that logged it in
`data.thread`. From any thread, at any time, before `start()` too: up to 1000 lines wait
for Sonde to read them, and past that lines are dropped; the next line that gets through
says how many in `data.dropped`. It takes a short lock and copies the strings, so a
real-time thread should use a mark instead. It prints nothing: your own log stays as it
is. The levels are MCP's eight, from `Debug` to `Emergency`.

### Telling the agent about the application

```cpp
sonde.setInstructions("Its loop's thread is server-loop: settings has the settings, "
                      "and clients is a table of the connected clients (model_read).");
```

Before `start()`. Sonde adds it to what it tells every client when it connects, after its
own instructions: `sonde describe` shows it. What one object, method, surface or space is for goes in its own
`description`, which `object_inspect` and `window_list` show beside it
([design 0181](../design/0181-what-an-object-is-for.md)).

### A gRPC server's completion queue

A server on gRPC's async API waits in its completion queue's `Next()`, which only a tag
on that queue ends. `<sonde/grpc.h>` gives such a loop a thread port that Sonde wakes
through the queue itself: it sets a `grpc::Alarm`, due at once, whose tag comes out of
`Next()` on the loop's thread. The loop hands every tag to `handles()` first:

```cpp
#include <sonde/grpc.h>   // header-only: you link gRPC, Sonde doesn't

Sonde::CompletionQueuePort port("server-loop", *queue);   // on the loop's thread
port.addObject({ "Stats", "stats", [&] { return stats(); } });

void *tag = nullptr;
bool ok = false;
while (queue->Next(&tag, &ok)) {
    if (port.handles(tag))   // Sonde's wake: the port has pumped, here
        continue;
    static_cast<Call *>(tag)->proceed(ok);
}
```

- **One alarm at a time:** requests that come in together set one alarm, and its tag runs
  them all. A request that comes in while the port pumps sets the next.
- **Shutting down, in this order:** `port.stop()`, so that it sets no more alarms; then
  the queue's `Shutdown()` (gRPC refuses an alarm on a queue that is shutting down); then
  drain the queue, still passing each tag to `handles()`, since an alarm already set
  still comes out; and only then destroy the port. A debug build asserts that no alarm
  is left when the port goes.
- **Requests while stopped** wait for a `pump()`, and fail when the port ends.
- **A loop that waits in `AsyncNext()` with a deadline** doesn't need it: a plain thread
  port, pumped each time round, answers within the deadline.
- **Several queues, several threads:** one port per queue and thread, each named.
- **gRPC 1.51 or later.** The header is installed with Sonde::Core and Sonde::Embedded
  alike, and works in a Qt application too.

The example is [examples/grpc-server/](../../examples/grpc-server/): plain-server's
settings served over gRPC's generic async API, with a plain gRPC client. It builds where
CMake finds gRPC, with `-DSONDE_BUILD_GRPC_EXAMPLE=ON` (off by default; CI builds it on
Linux). On Debian and Ubuntu that needs `libgrpc++-dev`, `libprotobuf-dev` and
`protobuf-compiler-grpc`, since their gRPC CMake package uses all three.

## Watching a daemon: `sonde view`

A process with no windows has no `ui_open`: an agent can't open a strip chart or an
inspector over its objects. `sonde view` gives it one. It is `sonde bridge` that can draw:
the MCP client starts it instead of the bridge, and it relays in the same way, with the same
options (`--docker`, `--hold`, `--answer-after`, `--profile`):

```json
{ "mcpServers": { "server": { "command": "build/sonde", "args": ["view"] } } }
```

- **It adds the window tools the application lacks:** `ui_open`, `ui_close`, the
  `ui_template` tools, `window_list` and `window_screenshot`, after the application's own.
  Their windows open in the viewer, a Qt Quick program (`sonde-viewer`) beside `sonde`. An
  application that lists `ui_open` already gets nothing added, so a project can use
  `sonde view` for every application it has.
- **Beside an application's own windows,** as in a widgets application without Qt Quick,
  which has `window_list` and `window_screenshot` but not `ui_open`: those two show the
  viewer's windows too. `window_list` lists the application's windows, then the viewer's,
  each with `"viewer": true`; `window_screenshot` of a viewer's window, by its id or its
  exact title, is taken by the viewer, and of any other by the application
  ([0114](../design/0114-the-viewers-windows-beside-the-applications.md)). `object_tree`
  and the other tools are always the application's.
- **Objects are mirrors.** `ui_open`'s `objects` are found in the application, as specs
  always are. The window gets a copy of each, which QML reads as it would the object:
  `target.applied`, `target.geometry.width`. The viewer reads them with `object_inspect`
  every `intervalMs`: a template's own setting (the instruments' is 100 ms), or `ui_open`'s
  `intervalMs` for a window of your own (250 ms by default). Assigning a property writes it
  with `object_set`; if the application refuses, the copy goes back to its value. Below the
  `full` [profile](tools.md#profiles-an-endpoint-that-only-watches), the lower of the
  application's for the session and `--profile`'s, it doesn't write.
- **Events are the application's.** `sonde.event` and `sonde.recentEvents()` give its
  events, so `timeline` shows its log, signals and stalls.
- **When the application restarts,** the windows stay open. The viewer finds each object
  again by the spec that found it first, and goes on copying events from the new process.
  An object it can't read, because it went or wasn't found again, is said once, as a
  warning from the event source `sonde-viewer`; the window keeps its last values until the
  object is back. An object's id is its address, so another object can later be made at
  the same address. The viewer takes an object with another class or name there as a new
  one, and says the old one went. An object the application renames is therefore said to
  have gone too.
- **The viewer has a session of its own** with the application, beside the agent's. An
  application that approves its clients (`setSessionApproval()`, see
  [release.md](release.md#step-2-make-it-an-explicit-opt-in)) is asked for it too, as client
  `sonde-viewer`; if it refuses, the event source `sonde-viewer` says why, and `ui_open`
  over its objects fails.
- **Models are copies too.** `sonde.model()` gives a window a copy of the application's
  model (the object, or the model of the view it is), read with `model_read` at the
  window's rate, so `model-table` shows it as it changes. It reads the roles the window
  shows, its `roles` parameter (`["display"]` by default), and at most the first 500 rows
  and 50 columns; `totalRows` on the copy says how many rows there are. Only the top level
  of a tree. An object that isn't a model or a view with one leaves the table empty, and
  the event source `sonde-viewer` says why, once.
- **What it can't do yet:** the windows take no input from the agent. An application with
  windows of its own lists `window_list` and `window_screenshot` itself, so those reach the
  application, not the viewer's windows
  ([rough edges](../rough-edges.md)).

With the plain server running (`SONDE_LOCAL=ps-server`), an agent's call such as:

```json
{"template": "strip-chart", "objects": {"target": "stats"}, "params": {"series": ["target.applied"]}}
```

opens a chart of the server's applied commands in the viewer, and `window_screenshot`
shows it. `build/sonde --local ps-server view` runs the viewer on that socket, without a
project. `SONDE_BUILD_VIEWER` (on by default) builds `sonde-viewer` where Sonde::Quick and
the `sonde` command are built (design
[0071](../design/0071-windows-for-a-process-without-any.md)).
