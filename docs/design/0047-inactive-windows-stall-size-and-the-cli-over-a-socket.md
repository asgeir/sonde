# 0047: Inactive windows, stall size, and the CLI over a socket

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Say when input went to an inactive window, and fold library frames" and "Call tools over a local socket or in a container, as design 0047 decided" (2026-12-04) |
| **Created** | 2026-12-04 |
| **Updated** | 2026-12-13 |
| **Updated by** | [0085](0085-folding-qt-and-sonde-frames.md) (folding Qt's templates and Sonde's frames), [0099](0099-what-input-did.md) (the inactive-window note), [0152](0152-a-stall-in-fewer-frames.md) (the top five frames) |
| **Related** | [0016](0016-main-thread-stack-samples.md) (stack samples), [0040](0040-what-the-model-sees.md) (what the model sees), [0046](0046-feedback-when-asked.md) (feedback when asked) |

## Summary

Three changes from an agent's report on debugging a Graphics View
application with Sonde (2026-12-04):

1. **Inactive windows:** the input tools say when the window they sent to
   wasn't active, and what that changes: keyboard focus and the text caret
   may differ from real use, pointer events don't.
2. **Stall size:** stack samples fold the library frames between the
   application's own frames, keeping the frames at the top of the stack,
   in the text and in the structured content.
3. **The CLI over a socket:** `sonde tools`, `describe`, `call` and
   `sonde TOOL` reach a server on its local socket (`--local NAME`) or in a
   container (`--docker CONTAINER`), and can wait for it (`--wait`).

The guides also say what Sonde's input doesn't cover, and that
`qCritical()` arrives as level "error".

## Motivation

**Inactive windows.** The user was working in another application, so the
agent's target was inactive. Input "worked": clicks and hover arrived. But a
widget shown on a right-click got no focus, where it did once the window was
active. The agent took a while to notice, and only by checking `app_info`.
Today the keyboard tools ask the platform to activate the window and wait up
to 500 ms; if it doesn't happen, they send the keys anyway and say nothing.
The mouse tools don't ask. Nothing in either reply says the window wasn't
active.

**Stall size.** One `app_status` reply was about 25 KB, for a stall of
1.9 s with a few samples. Most of it was demangled template wrappers
(`std::_Bind<...>`, `std::__invoke<...>`) between the application's frames,
once in the text and again, with every field, in the structured content,
which is what Claude Code shows the model (design 0040). The agent used
the application's own frames, top to bottom, and the frames at the top of
the stack, even when those were in a library: they said what the thread was
doing (reading a file, looking up JSON keys). The wrappers in between told
it nothing.

**The CLI.** The agent's harness fixed its MCP servers at startup, so the
documented fallback was the `sonde` command. But `sonde tools` and
`sonde call` speak only HTTP, and the application, in a container, listened
only on its local socket. The agent wrote its own JSON-RPC client over
`docker exec ... sonde-bridge`. `sonde bridge --docker` already finds such
a container and connects to it; the other commands can't.

**Goals:**
- An agent knows, from the reply, when its input went to an inactive
  window, and what that changes.
- A stall's samples cost a model what they are worth.
- Every way Sonde can be reached by an MCP client, the `sonde` command can
  reach too.

**Non-goals:**
- Activating windows on the agent's behalf beyond what the keyboard tools
  do now. Taking the application to the front interrupts the user; handing
  control between the user and the agent is a design of its own.
- Graphics View items and focus: a later design.

## Design

### 1. A note when the window isn't active

When an input tool (`input_click`, `input_move`, `input_drag`,
`input_scroll`, `input_keys`, `input_text`) has sent its events, and the
window they went to isn't active, the reply adds a note, in `$message`:

> Note: window @0x... wasn't active (the application is in the background),
> so keyboard focus and the text caret may differ from real use. Pointer
> events were delivered as usual.

The keyboard tools still ask for activation first, as now; the note says
when that didn't work. The structured content gets a field
`windowActive: false`, only when the window wasn't active.

### 2. Folded library frames in stack samples

A frame is a **library frame** when its module is a Qt library or a system
library (the C and C++ runtimes, the platform's own libraries), or when its
function is in the C++ standard library's namespaces (`std::`, `__gnu_cxx::`,
`__cxx`...; templates instantiated in the application's own binary). Other
frames are the application's.

In each sample:
- The top 5 frames are kept, whatever they are: they say what the thread
  is doing.
- Below them, each run of 2 or more library frames is folded into one line,
  "8 frames in Qt6Core, libc++", in the text, and into one entry
  `{"folded": 8, "modules": ["Qt6Core", "libc++"]}` in the structured
  content's `frames`.
- The application's frames are all kept, and the bottom frame.
- The text keeps its cap of 20 lines per sample, now counted after folding.

This applies wherever samples appear: `app_status`'s `currentStall`, the
`stalls` events in `event_read` and `event_wait`, and what `sonde
symbolize` prints.

### 3. `--local` and `--docker` for the calling commands

`sonde tools`, `describe`, `call`, `sonde TOOL` and `session --reset` take,
instead of `--url`:
- `--local NAME`: the server's local socket, spoken to directly.
- `--docker CONTAINER [SOCKET]`: `docker exec -i CONTAINER sonde-bridge
  SOCKET` as a child process, with `--user` as for `sonde bridge --docker`,
  and the same ways of naming the container (a name, `label=...`,
  `ancestor=...`).
- `--wait SECONDS`: wait for the server to answer, as `sonde bridge --wait`
  does.

`SONDE_LOCAL` in the environment works as `--local` does when neither
`--url` nor `SONDE_URL` is given. Over a socket, each command is a session
of its own: what `--url` remembers between runs (the session, so sequence
numbers and log levels carry over) isn't remembered.

### 4. Guides

- reference.md, under limitations: Sonde's input is sent inside Qt, not
  through the platform. It doesn't activate the application, open an input
  method, or change the platform's focus; drag and drop to other
  applications and native dialogs are out of reach.
- tools.md, events: `qDebug` is "debug", `qInfo` "info", `qWarning`
  "warning", `qCritical` "error", `qFatal` "critical".
- The changelog; tools.md for the note and the folding; agent-loop.md and
  containers.md for the new options.

### Tests

- Input to an inactive window gives the note and `windowActive: false`;
  to an active one, neither. (Offscreen windows can be made inactive by
  activating another.)
- Folding, on a sample made by hand: top frames kept, runs folded with
  their count and modules, the application's frames and the bottom frame
  kept, a single library frame between application frames not folded.
- The CLI: `sonde --local NAME tools` and `call` against a test server;
  `--docker` in the Docker test (`tests/docker_test.py`).

## Implementation notes

- **The note** is taken right after the events are sent, so it reports the
  window as the events found it, not after the settle time. It names why
  the window wasn't active: "the application is in the background" or
  "another of its windows is". A reply with the note has structured
  content, `{"windowActive": false, "$message": ...}`; a reply without it
  is plain text, as before.
- **Three checks changed what they matched:** in `ClickReportsDelivery`,
  `QuickClickReportsDelivery` and a scroll test checked that no "Note:"
  appeared, meaning the note that a press missed its target. The Quick
  window in the test fixture isn't active, so the new note appeared there.
  They now look for that missed-target note by its words, "did not reach".
- **Folding** happens once, where a sample is taken (`StackSampler`), so
  `app_status`, the `stalls` events and `sonde symbolize` all see the same
  frames. A folded entry has no `module`, so `sonde symbolize` passes over
  it. A library module is recognised by its file name (Qt, and the C and
  C++ runtimes wherever they are installed) or by its directory (`/usr/lib`,
  `/lib`, `/System`, `C:\Windows`). A standard library function is
  recognised by its qualified name, which in a template's demangled name
  comes after its return type. On Linux the application's frames are often
  unnamed until `sonde symbolize` names them, so `std::` wrappers in the
  application's own binary are folded there only when named.
- **The text** of a folded run reads "... 8 frames in libQt6Core.so.6,
  libc.so.6", with the modules' file names.

- **The CLI** speaks to `--local` directly, one JSON message per line, and
  to `--docker` through `docker exec -i ... sonde-bridge`, finding the
  container as `sonde bridge --docker` does (that search is now shared). A
  word after CONTAINER is its SOCKET unless it is an option, a command, or
  a tool's name (one with an underscore). Shell completion takes `--docker`
  as one value, so it doesn't know about SOCKET.
- **`--wait`** also works with `--url`, retrying a refused connection; not
  asked for by the design, but the same need. With `--docker` it waits for
  the container, then passes what is left to the bridge.
- **Precedence:** `--url`, `--local` and `--docker` exclude each other; then
  `SONDE_URL`, then `SONDE_LOCAL`, then this checkout's endpoint, then the
  default URL. `sonde start` sets `SONDE_LOCAL` only for the application,
  so a checkout still reaches its own copy.
- **`--user USER`** is a new option, used with `--docker` only.

## Decisions as proposed

1. **Inactive window: note or activate.** Settled; see below.
2. **What a library frame is.** Settled; see below.
3. **Folding in the structured content too.** Settled; see below.
4. **The CLI's connection.** Settled; see below.

The options as proposed, with the recommendation first:

1. **Inactive window: note or activate.** A note in the reply, and the
   keyboard tools' activation as now. *Alternatives:* the mouse tools also
   ask for activation, as a real click would (closer to real use, but it
   takes the application to the front while the user works elsewhere); a
   `window_activate` tool (the agent decides, but it costs bytes in the
   tool list, which is at its budget, and has the same effect on the user).
2. **What a library frame is:** Qt and system modules, and functions in
   the standard library's namespaces, with the top 5 frames always kept.
   *Alternatives:* fold only by module (the `std::_Bind` wrappers,
   instantiated in the application's binary, would stay); or keep only the
   application's frames (loses the top frames that say what it is doing).
3. **Folding in the structured content too.** Recommended, because Claude
   Code shows the model only the structured content, so folding the text
   alone saves nothing there. This is the one place where compatibility is
   at stake: a program reading `frames` meets entries with `folded` and no
   `name`. The stability promise covers tool and argument names and allows
   new fields; it doesn't say a frame list stays complete. *Alternatives:*
   fold the text only, and leave the structured content complete (no change
   for programs, no saving for Claude Code); or leave folding for 2.0.
4. **The CLI's connection:** `--local` spoken to directly, `--docker` through
   `sonde-bridge` in the container, each command a session of its own.
   *Alternatives:* `--docker` only (the agent's case, but a harness on the
   host has the same problem with a local socket); or a long-running
   `sonde` that keeps the session between commands (more to run and to
   stop, for sequence numbers that `event_read`'s `sinceSequence` already
   carries).

## Decisions

All four settled as recommended (2026-12-04).

1. **Inactive window:** a note in the reply, and the keyboard tools'
   activation as now.
2. **What a library frame is:** Qt and system modules, and functions in the
   standard library's namespaces, with the top 5 frames always kept.
3. **Folding in the structured content too:** yes, with folded runs as
   entries with `folded` and `modules`.
4. **The CLI's connection:** `--local` spoken to directly, `--docker`
   through `sonde-bridge` in the container, each command a session of its
   own.

## Alternatives considered

- **A `maxFrames` argument on `app_status`.** The agent's own suggestion.
  It makes the agent choose before it knows what the stack holds, and costs
  bytes in the tool list; folding keeps what matters by default.
- **Publish the HTTP port from the container instead.** Already possible,
  but it opens a port on the container's network, and most set-ups keep to
  the socket (containers.md).

## References

- The Graphics View report and its follow-up answers (private,
  2026-12-04).
