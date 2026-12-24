# 0150: The code behind an event

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-23 |
| **Updated** | 2026-12-24 |
| **Updates** | [0009](0009-signal-watches.md) (signal watches), [0016](0016-main-thread-stack-samples.md) (names on Linux), [0053](0053-focus-and-hover.md) (the `focus` source) |
| **Updated by** | [0151](0151-who-closed-that-window.md) (windows and widgets shown, hidden or deleted) |
| **Implemented in** | "Name the code behind an event (0150)" (2026-12-23) |
| **Related** | [0040](0040-what-the-model-sees.md) (what the model sees), [0047](0047-inactive-windows-stall-size-and-the-cli-over-a-socket.md) (folding frames), [0093](0093-unwinding-a-copy-on-linux.md) (Sonde's own unwinder), [0103](0103-slots-in-signal-traces.md) (the slots each signal ran), [0149](0149-smaller-stall-replies.md) (smaller stall replies), [rough edges](../rough-edges.md#fixed) (2026-12-19) |

## Summary

A `focus` event says where keyboard focus went and Qt's reason. A `signal_watch` event says
that a signal fired, and with what. Neither says which code did it, so agents attach gdb to
find out. This design records the call stack at the moment of each such event. The event
names the application's function that caused it, in a few words, and the whole stack can be
read afterwards, without repeating the steps. On Linux, functions that aren't exported get
their names from the binary's own symbol table, and calls from QML get the QML function,
file and line.

## Motivation

In the second KDE field test (rough edge of 2026-12-19), four runs with Sonde saw the event
that mattered: focus moving to the wrong widget, or a view becoming active. Each then
attached gdb, or logged a backtrace and rebuilt, to learn what caused it. In design 0134's
measurement a day later, two of three runs on a drag bug set a breakpoint on
`QMenu::hideEvent` to learn what closed a menu.

Sonde takes stacks only while the main thread is stalled (0016).

**Goals**

- An agent that sees the event learns which code caused it, without a debugger or a rebuild.
- It doesn't have to know beforehand that it will want the stack.
- An agent that doesn't care pays little for it, in tokens and in the application's time.

**Non-goals**

- A stack for every event, or for every signal in a trace (D1).
- The cause across a queued call: the stack ends at the event loop. `slots` (0103) ties a
  queued delivery to its emission.
- Local variables, or stopping the application: that is a debugger's work.

## Prior art

### The MCP specification

Checked on 2026-12-23:

- **The [2026-07-28 changelog](https://modelcontextprotocol.io/specification/2026-07-28/changelog)
  and the [draft's](https://modelcontextprotocol.io/specification/draft/changelog):** nothing
  on stacks or diagnostics in messages. The nearest is OpenTelemetry's trace context in
  `_meta`, which ties requests together, not code to an event. *Not suitable.*
- **The Events extension** ([SEP-3415](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/3415)):
  an event type has a schema for its payload and one for a subscription's arguments. Nothing
  found on choosing how much of an event is sent. *Used* as it is: Sonde's payload schemas
  (0075) gain the new field.

### Other prior art

- **Chrome's [DevTools protocol](https://github.com/ChromeDevTools/devtools-protocol/blob/master/pdl/domains/DOM.pdl)**
  has `DOM.setNodeStackTracesEnabled` and `DOM.getNodeStackTraces`: the stack that created a
  node, recorded once enabled, and read later for the node in question. *Used:* the idea of
  recording first and reading on request. It is off by default, which D2 weighs.
- **Its [`setAsyncCallStackDepth`](https://github.com/ChromeDevTools/devtools-protocol/blob/master/pdl/js_protocol.pdl)**
  joins stacks across asynchronous calls, and is off by default. *Not suitable* here: Qt gives
  no public hook where a queued call is posted.
- **Qt's [`%{backtrace}`](https://doc.qt.io/qt-6/qtlogging.html)** in a message pattern adds
  the stack to a log line. Its documentation says that on some platforms only exported
  functions have names. *Not suitable:* it is for log messages, and has the gap D4 closes.
- **glibc's [`backtrace()`](https://sourceware.org/glibc/manual/latest/html_node/Backtraces.html)**
  isn't safe in a signal handler, but is thread-safe. Here a thread reads its own stack from
  ordinary code, so 0090's and 0093's precautions aren't needed. *Usable.*
- **Windows' [`CaptureStackBackTrace()`](https://learn.microsoft.com/en-us/windows/win32/debug/capturestackbacktrace)**
  records the calling thread's return addresses. *Used.*
- **Qt's [`QJSEngine`](https://doc.qt.io/qt-6/qjsengine.html)** has no call for the current
  JavaScript stack, but an `Error` object has a `stack`. *Used,* in D5.
- **Sonde's own** `FrameNamer`, `foldLibraryFrames()` and `sonde symbolize`. *Used.*

### What a spike found

A small program took its own stack in an application event filter, at each `FocusIn` and
`FocusOut`: Homebrew's Qt on macOS (arm64), and the `sonde-dev` image's Qt on Linux (arm64).
Windows wasn't tried.

| | macOS | Linux |
|---|---|---|
| Taking a stack at a focus event, median | 0.12 µs | 2.7 to 3.3 µs |
| Taking 64 frames, median | 0.5 µs | 14 µs |
| Naming and demangling one stack (13 or 15 frames) | about 230 µs | about 400 µs |
| The application's own function, in an anonymous namespace | named | **not named** by `dladdr()` |
| The same function, looked up in the file's `.symtab` | | named |
| Reading and sorting the `.symtab` of a 70 MB binary (53,847 functions) | | 4 ms |
| A JavaScript stack (`new Error().stack`), median | 65 µs | 6 to 11 µs |

- **The stack is the right one.** `QWidget::setFocus()` and `QQuickItem::forceActiveFocus()`
  send their focus events before they return, so the caller is on the stack.
- **Taking a stack is cheap; naming it is a hundred times dearer.**
- **On Linux the one frame that matters has no name.** All of Qt's exported functions did,
  and the function that moved focus didn't.
- **QML's code doesn't show on the C++ stack.** Interpreted, it is a run of Qt's
  interpreter frames. Compiled by QML's JIT, on Linux, `backtrace()` stopped at the compiled
  code, and everything below it was lost. The JavaScript stack was right in both cases:

  ```text
  steal@qrc:/Main.qml:3
  expression for onGo@qrc:/Main.qml:5
  ```

## Decisions

### D1. Which events get a stack

- **A (recommended): `focus` events and `signal_watch` emissions.** These are the two the
  field tests left Sonde for. A watch covers more than it seems to: `aboutToHide()` says what
  closed a menu, `destroyed()` what deleted an object, and a property's notify signal what
  changed it.
- B: A, and each emission in a `signal_trace_start` trace. A trace answers "what fired?", and
  already nests each emission in the one that caused it. It can hold hundreds, so stacks
  would mostly be cost. It can be added later in the same way.
- C: A, and a new watch for widgets being shown, hidden or destroyed, including widgets
  created after it starts, as one run asked. A `QWidget` has no signal for being hidden, so
  this is a real gap. But it is a new kind of watch, with a tool or argument of its own, and
  deserves its own design. This one would give it its stacks.

*Decided (2026-12-23):* A, as recommended.

### D2. When the stack is taken

- **A (recommended): always.** It costs microseconds beside an event that already costs more
  to describe and store. The agent finds the stack there when it turns out to matter, which
  is after the event. The field-test agents saw the event first and wanted the cause second.
  `SONDE_STACK_SAMPLES=off` and `StackSampling::Off` turn it off too: who asks for no stacks
  gets none.
- B: only when asked beforehand, such as `signal_watch {"stack": true}` and some switch for
  the always-on `focus` source. This is what the rough edge proposed. It costs nothing
  unasked, but the agent has to know in advance, or do its steps again. It also costs words
  in the tool list, which is within about 20 bytes of its 23,900.

*Decided (2026-12-23):* A, as recommended.

### D3. What the agent reads

- **A (recommended): the nearest application function in the event's message, and the whole
  stack on request.** The message gains a few words:

  ```text
  @0x... QLineEdit#search (OtherFocusReason), from @0x... QLineEdit#name; by MainWindow::showResults() (myapp)
  ```

  Every event that has such a function gets them, so an agent meets the cause without
  knowing there is something to ask for. `event_read` gets one new argument, `stacks`: true
  adds each event's stack, folded as a stall's samples are. It works for events already
  recorded, so nothing has to be repeated. The argument takes about 70 bytes of the tool
  list, to be cut from other words in the event tools.
- B: the whole folded stack in every event. Nothing to ask for, but some hundreds of bytes
  for each focus change and each emission, in every reply that lists them. 0149 has just
  taken such repetition out of the stalls.
- C: nothing in the message, only on request. The cheapest, but an agent has to know to ask,
  and the field tests show that advice far from the moment of choice isn't followed.

*Decided (2026-12-23):* A, as recommended.

### D4. Names on Linux

`dladdr()` knows only exported functions, so D3's line would often read `by myapp+0x484f`.

- **A (recommended): read the names from the binary's own symbol table.** Sonde reads
  `.symtab` from the module's file, once, when it first needs a name there, and after
  checking that the file's build ID is that of the module in memory. ELF symbols have sizes,
  so a name is given only for an address inside its function: 0016's rule, no wrong names. An
  ordinary build has this table unless it is stripped. A stripped or rebuilt file, or one
  without a build ID, gives module and offset, as today. Stall samples get the names too.
  The cost is a few milliseconds once for each large module, and memory for its table.
- B: leave it to `sonde symbolize`, as for stalls today. Nothing new in the library, and it
  gives file and line. But an agent on MCP alone gets no name, and the message can't have
  one. `symbolize` still adds file and line under A.
- C: 0016's phase 2, symbol files written by the build. File and line in the process, on
  every platform, but it needs a build step in each application, and does nothing for one
  that Sonde was injected into (0117).

*Decided (2026-12-23):* A, as recommended.

### D5. Calls from QML

- **A (recommended): add the JavaScript stack when QML made the call.** If a frame of the
  stack is in QtQml, Sonde asks the engine for `new Error().stack` there and then. The message
  then reads `by steal() (Main.qml:3)`, with the QML frames above the C++ ones in the whole
  stack. It uses only public API. The cost is that Sonde evaluates a small expression inside
  the application's running JavaScript. It reads no property, so it can't become a binding's
  dependency; the implementation has to show that it is harmless while an exception is
  pending, and to leave it out on any thread but the engine's.
- B: C++ frames only. The stack says that QML made the call, but not where, and stops at
  JIT-compiled code. Most of a Qt Quick application's own code is QML, so for those the
  feature would answer little.
- C: QtQml's private API for the stack. No evaluation, but 1.x uses no private headers, and
  it can change in any Qt release.

*Decided (2026-12-23):* A, as recommended.

## Design

### Taking the stack

`StackCapture::here(RawStack &out)` records the calling thread's own stack: by frame pointers
on macOS, with `CaptureStackBackTrace()` on Windows, and on Linux with Sonde's own unwinder
(0093) reading the live stack, since it goes on by frame pointers through code without unwind
tables, as `backtrace()` doesn't. If that proves slower than the spike's figures by more than
it is worth, `backtrace()` is used instead. No signal is sent and no thread is suspended. On a
processor or platform without a way to do it, events have no stack.

- **`focus`:** taken in the source's event filter at `FocusIn`, before the application handles
  it, and at `FocusOut` or `focusWindowChanged` for when nothing gains focus. The event itself
  is made later, once the application settles, so the source keeps the last stack that fits
  where focus ended up.
- **`signal_watch`:** taken in the watcher's slot, on the emitting thread, before the event is
  handed to another thread.

Sonde's own frames, and Qt's frames that only deliver the event to Sonde, are left off the top.

### Whose code it was

The function in the message is the first frame, from the top, that is in neither a Qt, a
system nor one of Sonde's libraries, as `foldLibraryFrames()` tells them apart. `main()` and
what is below it don't count: they are under everything. With D5, a QML function nearer the top
comes first.

If there is none, the message has no "by": a click or a key moved focus through Qt's own code,
or the window system did. The guide says so, and that a stack ends at the event loop for a
queued call.

### Naming

At the event, only the modules and the one function in the message are looked up, with a cache
by address, so that a signal that fires often from one place costs one lookup. The rest is
named when `event_read` asks. A module unloaded or replaced since then gives module and offset,
by the path and build ID noted at the event.

### What is kept and sent

The buffer keeps at most 64 frames for each event, some 500 bytes, and drops them with the
event. Without `stacks`, `data` gains `by` (`function`, `module`, and for QML `file` and
`line`). With it, `data` gains `samples` and `modules`, in the form a stall's have, so `sonde
symbolize` reads them as they are, and adds file and line. The payload schemas (0075) list the
new fields. An event sent as a notification or a subscription has `by` only.

### Tests

- Unit: a function in an anonymous namespace moves focus, and is named; a click that moves
  focus names nobody; the watch's stack from a worker thread is the worker's; a signal emitted
  many times is looked up once; off means off.
- Unit, Linux: a stripped copy of a library, a file with another build ID, and an address
  between two functions all give module and offset.
- Quick: a QML handler is named with its line, interpreted and with the JIT forced on
  (`QV4_JIT_CALL_THRESHOLD=0`), and with an exception pending.
- A ratio, not a limit: a watched emission with its stack against one without.
- Smoke: the application that moves focus in the tour or the widgets demo, through `sonde`.

### Docs

`tools.md` (the `focus` source, `signal_watch`, `event_read`, and names in stack samples),
`features.md`, the skill's step on finding a cause, the changelog, and the rough edge of
2026-12-19, which stays open for a watch on what hides a widget (D1, C).

## Alternatives considered

- **Tell agents how to use gdb better.** 0135 already lets a debugger attach without stopping
  on Sonde's signal. gdb still has to be installed and allowed, and needs the steps done again.
- **A breakpoint of Sonde's own,** at any function, recording a stack each time. It would cover
  everything, but means patching code at run time: a debugger's work.

## Implementation notes

"Name the code behind an event (0150)" (2026-12-23):

- **The whole stack is named when the event is made,** not when it is asked for. It is named
  once for each place, and the events from there share it, so waiting would save little, and
  a module may be unloaded by then. A stack from an unloaded module isn't reused.
- **On Linux, `backtrace()` comes first,** and Sonde's own unwinder only where it stops at
  code the QML JIT compiled: `backtrace()` is faster.
- **QML's stack is left out while an exception is pending.** Evaluating anything then
  swallows it, and the application's `catch` never runs. `QJSEngine::hasError()` tells.
- **More is passed over when looking for the application's function** than the design lists:
  an override of `QApplication::notify()`, which is under every event; everything below an
  event loop or below Sonde's own code; the signal's own function; `QMetaObject`'s templates;
  and Qt's inline functions, such as `QWidget::setFocus()`, which a debug build
  leaves in the application's module. An application's class named like Qt's is
  taken when there is no other. Trying it in the tour's application showed the need: a
  static Sonde's own `input_text` was reported as `QMetaObject::invokeMethod()`, called by
  the application.
- **Libraries the system has installed count second,** for a packaged application whose own
  libraries are in `/usr/lib`.
- **Qt sends the style a copy of each focus event,** after the handlers have run. When a
  handler passes focus on, that copy would have given the first move's stack, so only events
  to widgets, windows and Qt Quick items count.
- **macOS:** asking dyld which image holds an address took some 270 µs in a debug build, as
  long as naming the stack. Whether a module has been unloaded is told by counting the
  images dyld reports as removed.
- **Windows** is built and tested only by CI.

"Read Windows' function names in an event's stack (0150)" (2026-12-23):

- **DbgHelp writes names differently:** without parameters, and with a space in
  `` `anonymous namespace' ``. A static Sonde's own functions weren't recognised by them, so a
  tool's click was blamed on Sonde's code in the application's module. CI's first run on
  Windows found it.
- **`QEventDispatcherWin32::processEvents()` is one of the functions named without Qt's PDBs,**
  as the overloads of `QCoreApplication::processEvents()` with a time limit don't go through
  the others.

"Read no symbols of Qt's where an event happens (0150)" (2026-12-23):

- **Qt's and the system's own symbol tables aren't read for an event's stack.** Each takes
  milliseconds to tens of them, on the thread that emitted the event. With an unstripped
  Qt of one's own that added up to a pause long enough for `input_drag` to answer before the
  drag it had started was over: ThreadSanitizer's run in CI found it. Their internal
  functions stay unnamed there, as with a stripped Qt, and `sonde symbolize` names them.
  A stall's samples are named on another thread, and read them all.
- **The application's own tables, and on Windows its PDBs, are read ahead,** on the thread that
  takes stall samples, when the server starts to listen.
- **A sanitizer's runtime counts as library code.** It is in the application's module, and now
  has names: it hid that a thread was idle, and could have been named as an event's cause.
- **On Windows the stack isn't `CaptureStackBackTrace()`'s,** which stops at code that QML's
  JIT compiled, but unwound with the modules' tables, and by the frame pointers there.

"Copy a stack with Clang on x86-64 too" (2026-12-23):

- **`syscall()` is variadic, and the copy of a stack passed it `int` constants.** The sixth goes
  on the stack on x86-64, where Clang writes four of its eight bytes; what was left in the
  others made the kernel refuse the call. The stall samples of design 0093 and the crash
  record of design 0147 had it too, and fell back without a word. The test of an event's stack
  under ThreadSanitizer, the one build with Clang on x86-64 that runs the tests, found it.

"Fix what the 1.23.0 review found in an event's stack" (2026-12-23):

- **The modules read ahead are listed under the loader's lock,** with their files' names
  copied: a plugin or a driver unloaded while an application starts took its name with it.
  Stopping the server no longer waits for all of them.
- **The program's own symbol table is read from `/proc/self/exe`.** The loader knows the
  program by the name it was started by, which for one found through `PATH` is no file.
- **A sanitizer's functions start with an underscore.** An application's `asanaSync()` was
  taken for one.
- **A dying engine isn't asked for QML's stack:** a test has an object that JavaScript owns
  emit a watched signal as its engine goes.

"Keep the frames of a library built here, wherever it is installed" (2026-12-24):

- **A library in a system folder may be the user's own.** An application whose framework was
  built from source and installed in `/lib64` had that framework's frames folded, as 0047
  has it, and without names. In a field test, agents read such stacks and went on to a
  debugger for the frames that were folded. On Linux, one there that has a symbol table of its own is now the
  application's: FrameNamer marks its module `own`, which `sonde symbolize` goes by too.
- **Why a symbol table tells.** In images of Debian 13 and Fedora 44, with up to 2,838
  libraries, the only ones with a table were the C library, the loader and the compiler's
  sanitizers, all known by name, and those that had been built there. A distribution that
  strips nothing would have more frames kept than needed, not fewer.
- **Checked** on two large applications with such a framework: a focus change, a signal, and
  a menu shown or hidden each name the framework's function that did it, where before 45 to
  50 frames were folded.

## Open questions

1. The cost of Sonde's own unwinder on a live stack, and of the capture on Windows: to be
   measured at the start of the implementation.
2. Whether agents then stop reaching for gdb. The next field test says.

## References

- `src/gui/focuseventsource.cpp`, `src/core/signaltools.cpp` (`SignalWatcher`),
  `src/core/stackcapture.cpp`, `src/core/ehunwind.cpp`, `src/core/events.cpp`,
  `tools/cli/symbolize.cpp`
- [tools.md](../guide/tools.md#did-the-signal-fire), and its stack samples section
