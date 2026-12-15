# 0035: Repro scripts: running and recording

| | |
|---|---|
| **Status** | Implemented (phase 1 released in 1.2.0, phase 2 in 1.3.0) |
| **Implemented in** | "Add repro scripts, as design 0035's phase 1 decided" (2026-12-02); "Record repro scripts, as design 0035's phase 2 decided" (2026-12-03) |
| **Created** | 2026-12-02 |
| **Updated** | 2026-12-13 |
| **Updated by** | [0115](0115-building-quickjs-ourselves.md) (how QuickJS is built) |
| **Related** | [0028](0028-one-command-and-one-directory.md) and [0030](0030-sonde-command-in-cpp.md) (`sonde`'s commands), [0031](0031-public-api-for-1-0.md) (what 1.x promises), [0036](0036-man-pages-and-completions.md) (the command catalogue, completions) |

## Summary

`sonde` was made for agents, but a person can drive an application with it
too, one step at a time. Written down, those steps are a **repro script**:
it does what the bug report says, and ends in success if the application
did the right thing and in failure if it didn't. A script like that is a
bug report that checks itself, a regression test, and, with
`git bisect run`, a way to find the commit that broke something without a
person at the keyboard.

A repro script is **JavaScript, run by `sonde run`**, in an engine built
into `sonde` (QuickJS). Every tool of the running application is a
function that takes its arguments as an object and returns its result.

```js
// repro.js: placing an order after applying a coupon does nothing (ticket 412)
input_text({ object: "#couponEdit", text: "SAVE10" });
input_click({ object: "#applyCoupon" });
input_click({ object: "#placeOrder" });
check(event_wait({ contains: "Order placed", sinceSequence: 0, timeoutMs: 2000 }));
```

This document has two phases:

1. **Scripting** (next release): `sonde run`, the functions a script has,
   how a script fails, what `sonde run` exits with, declarations for
   editors, and an example, [repro-scripts](#the-example), on
   `acme-orders` with `git bisect run`.
2. **Recording** (later): a person uses the application while Sonde writes
   down what they did, as a script in the same form, to edit and rerun.
   Phase 2's questions are listed below and decided after phase 1, once the
   example has shown what real scripts look like.

## Motivation

- **Bug reports that run.** "Type SAVE10, click Apply, click Place order:
  nothing happens" is a script already. Run, it says whether the bug is
  still there, on any build, in CI, in a container.
- **Bisecting.** `git bisect run` builds and tests each commit and finds
  the one that broke it. It needs a test whose exit status means good,
  bad, or "can't test this one".
- **No AI needed.** Sonde's tools are useful to people who don't use an
  agent, and a script is how people automate.
- **Recording needs a target.** A recorder has to write something a person
  can read and change. Deciding the form first, with recording in view,
  means phase 2 writes the scripts phase 1 runs.

What we found trying it with today's `sonde` in a shell script
(2026-12-02, on `acme-orders`):

- **The arguments are JSON in shell quotes:**
  `sonde input_click '{"object": "#placeOrder"}'`. Fine for an agent; no
  person wants to write a script of them. Flattening them into
  `name=value` arguments works for plain values, but lists, objects
  (`ui_open`'s `objects` and `params`) and values of any type
  (`object_invoke`'s `args`) each need a rule of their own.
- **A check can't fail.** `state_wait` and `event_wait` that time out
  return a normal result, and `sonde` exits 0. A script has to `grep` the
  text for "Condition met", which is wording, not promised.
- **Results are text.** A few tools return structured results (`met`,
  `value`, `matched`), but `sonde` prints only the text, so a script
  can't use a value without parsing it.
- **Exit status 1 means too many things:** the application isn't
  reachable, a tool refused, and (with the `grep`) "the bug is there". A
  bisect has to tell "bad" from "couldn't test".
- **`event_wait` waits for new events only,** so a check written after
  the click misses the log line the click caused, unless it passes
  `sinceSequence`.

Goals (phase 1):
- scripts a person would write by hand, in a language Qt developers know;
- a check that fails the script, told apart from a script that couldn't
  run;
- results a script can use as values;
- completion and documentation in the editor, without a language server
  of our own;
- an example that reproduces a bug, works as a regression test, and finds
  the commit that broke it with `git bisect run`.

Non-goals (phase 1):
- recording (phase 2);
- a test framework: no test discovery, fixtures or reports. A script is a
  program; `ctest`, CI or a shell loop can run many;
- anything an agent sees: tool results and descriptions don't change;
- driving several applications from one script.

## Design

### Phase 1: scripting

#### The language: JavaScript, in QuickJS

`sonde run SCRIPT [ARG...]` runs a JavaScript file against the
application, found as every other `sonde` command finds it (the
project's endpoint, or `--url`).

- **JavaScript,** because Qt developers write it already, in QML, and its
  object literals are the tools' arguments as they are: no quoting, no
  flattening rules, lists and nested objects included.
- **QuickJS, the quickjs-ng fork** (MIT): small, ES2023, embeddable, and,
  unlike the original QuickJS, built with MSVC as well as GCC and Clang.
  Linked into the `sonde` program only, never into the libraries an
  application links. `sonde` stays a QtCore and QtNetwork program, so
  `sonde run` works wherever `sonde` does, Widgets-only Qt installs
  included. (`QJSEngine`, QML's engine, would have made `sonde` need
  QtQml.)
- **Fetched, pinned:** CMake's FetchContent, from a release archive with
  a `URL_HASH`, after `find_package` for a copy of the system's or a
  package manager's. Offline builds point `FETCHCONTENT_SOURCE_DIR_QUICKJS`
  at a copy. Compiled as third-party code, without Sonde's strict
  warnings. `SONDE_BUILD_SCRIPTING` (ON) turns it off, and `sonde` is
  built without `run` and `types`. Dependabot doesn't watch FetchContent,
  so the release checklist gets a step: check for a newer QuickJS.

#### What a script has

- **Every tool, as a function of the same name:** `input_click(args)`,
  made from the application's tool list when the script starts, so an
  application's own tools are there too. Tool names have an underscore,
  helpers don't, so the two never clash.
- **A call waits for the result and returns it:** the tool's
  `structuredContent` as an object, with the text output as `text`, and
  images saved to files, their paths in `images`. A tool with no
  structured content returns `{ text }`.
- **A tool error throws** a `ToolError` with the message. Uncaught, it
  ends the script (exit status 1).
- **`check(result, message)`** fails the script, with exit status 4, if
  `result.met` is `false`; `check(condition, message)` does the same for
  a plain `false`. The message, or the result's text, is printed.
- **A few helpers:**
  - `log(...)` prints a line (to standard error, as `console.log` does);
  - `sleep(ms)`, for the rare case nothing can be waited for;
  - `args`, the script's own arguments after the file name;
  - `start()`, `restart()` and `stop()` do what `sonde start`, `restart`
    and `stop` do, from `.sonde/config.json`; a build that fails ends the
    script with exit status 2.
- **`event_wait` gets a `met` field** (the same as its `matched`), so one
  rule covers both waiting tools.

A script is a plain, synchronous program: each call returns when the tool
has finished. No `await`, no promises; a recorder writes plain lines.

An application a script started with `start()` is stopped when the script
ends, passing or failing, unless the script called `stop()` itself: a
bisect must not test one commit against the build of the one before.

A script has no files, processes or network beyond the application: it is
a list of steps against one application, and anything more is the job of
the shell or CI around `sonde run`. That also keeps a script from a bug
report safe to run.

#### Exit statuses

`sonde run` exits with:

| Status | Meaning |
|---|---|
| 0 | the script finished; every check passed |
| 1 | the script threw: a tool refused, the application isn't reachable, or a mistake in the script |
| 2 | a build failed (`start()`, `restart()`) |
| 3 | a configuration or usage error |
| 4 | **new:** a check failed |

With `--bisect`, it exits as `git bisect run` expects: 0 when it passes,
1 when a check failed, and 125 ("can't test this commit") for anything
else. So:

```bash
git bisect run sonde run --bisect repro.js
```

Without it, a bisect would call a commit bad because the script broke on
it (a renamed button, a build that failed), not because the bug was there.

`sonde TOOL` on the command line keeps its exit statuses, plus 4 when a
result says `met: false`, so a shell script can check too. A wait that
timed out exited 0 before, printing "Timed out"; the changelog says it
now exits 4.

#### Declarations for editors: `sonde types`

`sonde types` writes TypeScript declarations for the running
application's tools and the helpers: a function per tool, its arguments
as an interface from the tool's input schema, its description as the
comment. Saved next to the scripts as `sonde.d.ts`, it gives completion,
argument checking and documentation in a plain `.js` file, in any editor
with a TypeScript service (VS Code, CLion, Qt Creator), with a
`// @ts-check` line at the top for checking. No language server of our
own.

#### The example

`examples/repro-scripts/`, on `acme-orders` (its bug is known and
deterministic):

- `repro.js`: the script from the [summary](#summary), commented, starting
  the application with `start()`;
- `sonde.d.ts`, from `sonde types`, and a `jsconfig.json`, so an editor
  completes it; a test checks the declarations match the demo's tools;
- `make-history.sh`: builds a throwaway git repository, in a temporary
  directory, of a small order form over about eight commits: the form,
  the total, coupons, the toast that brings the bug, then a few unrelated
  commits. Its own CMake project, built against the installed Sonde, so
  every commit really builds;
- a walkthrough, *The commit that broke Place order*, in `docs/examples/`:
  writing the script from the bug report, running it as a test (exit 4,
  then 0 on a fixed build), then
  `git bisect run sonde run --bisect repro.js` finding the toast commit,
  with real output;
- a row in `examples/README.md`, and a place in the README's "See it in
  action": the one example without an agent.

`acme-orders` keeps its bug; the other walkthroughs need it. CI runs
`repro.js` against the demo and checks it exits 4, and checks that
`make-history.sh` makes its repository; it doesn't run the bisect, which
builds every commit.

### Phase 2: recording

A person uses the application while Sonde writes down what they did, as a
script in phase 1's form, to read, edit, add a check to, and run. The
example showed what such a script should look like: `start()`, a few
steps naming objects by `objectName`, and a check on something the
application logs or shows.

```
$ sonde record repro.js
restarted: local socket ..., http://127.0.0.1:.../mcp
Recording. Use the application, then press Enter here.

wrote repro.js: 4 steps; add a check where it says TODO
```

```js
// Recorded by `sonde record` on 2026-12-03 from acme-orders.
start();
input_text({ object: "#couponEdit", text: "SAVE10" });
input_click({ object: "#applyCoupon" });
input_click({ object: "#placeOrder" });

// TODO: check what should be true now. The application logged, after the last step:
// check(event_wait({ contains: "Order placed", sinceSequence: 0, timeoutMs: 2000 }));
```

#### Starting and stopping: `sonde record`

`sonde record [--no-restart] SCRIPT` restarts the application from the
project's `.sonde/config.json`, so the recording starts from the same state
a script's `start()` does, records until Enter (or Ctrl+C) in the terminal,
and writes the script. `--no-restart` records from the application as it is,
and leaves `start()` out.

It talks to the application through two methods of Sonde's own,
`sonde/recordStart` and `sonde/recordStop`, not tools: an agent never needs
them (it knows its own calls already), so they cost no tokens in its tool
list. `recordStop` returns the steps as JSON; `sonde` writes the
JavaScript, so the library stays out of the script's form.

#### What is recorded

Only input from the person: spontaneous events in the application's own
windows, not the input tools' events, and not windows Sonde opened
(`ui_open`). Each becomes the call that does the same:

| The person | The script |
|---|---|
| clicks, double-clicks | `input_click` (with `count`, `button`, `modifiers`) |
| types into one field | `input_text`, one call per field, keystrokes merged |
| presses Return, Tab, arrows, a shortcut | `input_keys` |
| drags (press, a move past the drag distance, release) | `input_drag`, to an object where it lands on one |
| turns the wheel | `input_scroll`, notches added up per object |
| chooses a menu item, or a toolbar action | `object_invoke({ object: <the action>, method: "trigger" })`, from the action's `triggered`, instead of the clicks through the menus |
| resizes a window | `window_resize` |
| clicks a cell of a view | `model_locate` for the cell, then `input_click` at it |

Hovering and focus changes are not recorded.

#### Naming objects

A step names its object with the shortest spec that finds that object and
no other, from what survives a restart: `#objectName`, then
`Class[text=...]` (or `title`, `placeholderText`, `accessibleName`), then a
path below the nearest ancestor that has one (`#form/QLineEdit[placeholderText=Email]`).
Never an `@0x` id. Where nothing works, the click is recorded in the
coordinates of the nearest ancestor that has a spec, with a comment
suggesting an `objectName`. This needs a function that makes a spec from an
object, which Sonde doesn't have yet (`ObjectTree::find()` only goes the
other way); each spec it makes is checked to find that object and no other.
It stays private to start with. The comment where nothing is unique reads:

```js
// No unique spec for this QLineEdit; an objectName (setObjectName("...")) would make this line robust.
input_click({ object: "#form", x: 120, y: 64 });
```

A click near the middle of its object (within the middle half each way) is
recorded at the object; elsewhere, with `x` and `y` in it, for sliders,
canvases and the like.

#### Waiting

A step whose object didn't exist (or wasn't visible) when the step before it
finished gets a `state_wait({ exists: ... })` before it: a dialog, a page
loaded, a result shown. The input tools already let the application settle
after each step.

The person's pauses aren't replayed by default, but they aren't lost: a
pause of a second or more before a step is written above it as a wait,
commented out, with the time measured (the maintainer's suggestion):

```js
input_click({ object: "#applyCoupon" });
// sleep(2100);  // paused 2.1 s here while recording
input_click({ object: "#placeOrder" });
```

A timing bug can depend on just that pause (acme-orders' click fails only
once the toast has been cleared, 1.5 s after redeeming), so uncommenting it
replays what the person saw. Shorter pauses, mostly reaction time, are left
out, so the comments that matter stand out.

#### Checks

A recorder can't know what "right" is. The script ends with a `TODO`, and,
commented out, `event_wait` checks for the application's own log lines (not
Qt's `qt.*` categories) seen after the last step, the commonest check in
the examples. The person picks one, or writes their own.

#### Secrets

Text typed into a password field (a `QLineEdit` in `Password` or
`PasswordEchoOnEdit` mode, a Qt Quick `TextInput` or `TextField` with a
password `echoMode`) is never written. The recorder drops the keystrokes in
the application, so they never reach `sonde`, the terminal or the file. The
step reads the password from the script's arguments, in the order typed:

```js
// Recorded by `sonde record` on 2026-12-03 from myapp.
// Run with the password as an argument: sonde run login.js PASSWORD
start();
input_text({ object: "#userEdit", text: "ada" });
input_text({ object: "#passwordEdit", text: args[0] /* the password for #passwordEdit */ });
input_click({ object: "#signIn" });
```

Secrets in ordinary fields (a key pasted into a plain line edit) can't be
told apart, so `sonde record` reminds the person that the script holds what
they typed, to read before sharing it.

## Alternatives considered

- **Shell scripts calling `sonde`:** nothing new to build, and every CI
  and `git bisect` runs one, but each step's arguments are JSON in
  quotes, and reading a value or looping needs `jq` and text parsing.
- **`name=value` arguments for `sonde TOOL`:** fixes plain values, but
  lists, objects and values of any type need a rule each (comma lists,
  dotted names, a raw-JSON escape): a small language of its own. Worth
  having at a terminal some day; not the way to write scripts.
- **`QJSEngine`:** the engine of QML itself, so the same quirks Qt
  developers know, but `sonde` would need QtQml, which a Widgets-only Qt
  install may not have.
- **Lua:** small and easy to embed, with tables that suit tool arguments,
  but a language most Qt developers don't write.
- **A script format of our own** (YAML or JSON steps): easy for a recorder
  to write, but no variables, loops or conditions, and a new format to
  document.
- **A language server of our own:** completion for exactly our functions,
  but a project of its own to maintain. Declarations give the same in
  editors that already have a TypeScript service.
- **A failing tool result for unmet waits** (`isError` when `state_wait`
  times out): one rule, no `check()`, but it changes what agents see, and
  an error reads as "the call went wrong", not "the answer is no".

Phase 2, recording:

- **Recording tools** (`input_record_start`, `input_record_stop`): easy to
  find, but a cost in every agent's tool list for something only people
  use.
- **An environment variable that records from start-up:** no clear end, and
  nowhere to put the script.
- **A "Stop recording" window in the application:** handy, but it is part
  of the application's input, to be left out of the recording.
- **An index in the spec syntax** (`QLineEdit:2`): always finds something,
  but breaks as soon as the form changes, and changes the public syntax.
- **Replaying every pause as a `sleep`:** faithful, slow, and hides which
  pauses matter. **A `state_wait` for whatever changed in a pause:** a guess
  at what the person waited for.
- **A shortcut that records a check on the property under the pointer,** or
  **checks from a `state_diff`:** a hotkey may clash with the
  application's; a diff has dozens of irrelevant changes.
- **A placeholder for a password,** or an environment variable: fails until
  edited, or a second way of giving a script its input.

## Implementation notes

Phase 1, on the branch `repro-script`:

- **Tool functions come from a Proxy, not the tool list.** The global
  object's prototype is a Proxy that makes a function for any name with an
  underscore the script hasn't defined itself. So nothing is asked of the
  application before the script runs, which matters because a script
  usually starts it first. A misspelt tool name is the server's "unknown
  tool", a `ToolError`, at the line that called it.
- **A prelude in JavaScript** makes the globals (`check`, `ToolError`,
  `log`, ...) over six native functions; the C++ side only calls tools,
  starts and stops, sleeps, prints and ends the script.
- **Ending a script** (a failed check, a failed start) throws an error
  marked uncatchable (`JS_SetUncatchableError`), so a `try` in the script
  can't hide it; the status is kept on the C++ side. Its message names the
  script's line: the first stack frame that isn't the prelude's or native.
- **`sonde types`** needs no QuickJS, so it is there even with
  `SONDE_BUILD_SCRIPTING=OFF`. Checked with a TypeScript checker (Deno):
  the declarations type-check, and a misspelt argument is reported.
- **QuickJS 0.18.0** (quickjs-ng, 2026-11-01): its header is marked as a
  system header, so Sonde's strict warnings don't apply to it, and its
  programs aren't built. Its license is installed as `LICENSE.quickjs` when
  it was fetched.
- **The history to bisect** is seven `git format-patch` files, replayed by
  `make-history.sh` with `git am --committer-date-is-author-date` and a
  fixed committer, so the hashes in the walkthrough are everyone's. Its
  build configures and builds with CMake against an installed Sonde, so
  each commit really builds. The bisect takes about ten seconds.
- **Not done:** reading a script from a module (`import`), and a timeout
  for a whole script; a tool call's own timeout applies.

Phase 2, on the branch `recording`:

- **Sonde's own methods** are a registry on `ServerPrivate`
  (`addMethod()`), next to the tools: dispatch looks there before answering
  "method not found", and runs the handler on the server's thread, as it
  does a tool. They need the session admitted, like any request but
  `initialize` and `ping`. `installInputTools()` registers the two.
- **The recorder** (`src/gui/recorder.cpp`) is an application event filter
  that takes each spontaneous input event as its window receives it, in
  window coordinates, and the object under it as `object_at` finds it. The
  input tools' events are spontaneous too, to Qt, so the tools now mark
  their injections (`Input::Injecting`) and the recorder skips those.
- **What existed when a step finished** is a walk of the visible objects,
  taken just after the step is handled. People are slow, so the walk's cost
  doesn't show.
- **Menu items:** the recorder listens to the `triggered()` of every action
  it finds when recording starts, and records one only within a few seconds
  of input in a menu. Actions created later, in menus built when they open,
  aren't heard: their clicks are left out.
- **The spec function** is `ObjectTree::uniqueSpecFor()`, private
  (`objectspec_p.h`). It counts matches the way `find()` walks the tree, and
  checks a path by finding it.
- **A click goes to the object under the pointer,** even one the person
  couldn't see: in acme-orders, the click on Place order after a coupon is
  recorded on `#toast`. It is what Qt delivered, and the guide says to edit
  it. Telling what the person meant would need the stacking order below an
  object, which Sonde doesn't know in general.
- **The recording outlives the application.** The maintainer's first
  recording was lost: they closed the application before pressing Enter,
  and the steps lived only in the application. A third method,
  `sonde/recordSteps`, returns the steps so far without stopping;
  `sonde record` fetches them every second, so closing the application ends
  the recording and the script is still written, and the message says so.
  Its "Recording." line is flushed at once, for anything reading `sonde`
  through a pipe.
- **From that recording, too:** Qt's own object names (`qt_spinbox_lineedit`)
  aren't used in specs; an input field (one with a `readOnly` property) isn't
  named by its `text`, which the script itself changes; a double-click is
  merged only with a click at the same place; and a key pressed again at
  once is added to the same `input_keys` (`"Backspace, Backspace"`).
- **Stopping:** Enter, the end of the input (Ctrl+D), or closing the
  application. Ctrl+C ends `sonde` without stopping the recording; the next
  `sonde record`'s start is then refused until the application restarts,
  which `sonde record` does by default.
- **Tested** by `RecordingTest` in `sonde_gui_tests`, with a "person" that
  calls Qt's own input entry points, as a mouse and keyboard do; by
  `RecordedScript` in `sonde_cli_tests` for the JavaScript; and by the smoke
  test, which records nothing and runs the script.
- **"Record menu items added after recording starts" (2026-12-03):**
  actions created later, in menus built when they open (`aboutToShow`), are
  now heard too. The recorder's event filter catches `QEvent::ActionAdded`,
  which Qt sends to a widget when an action is added to it, and listens to
  that action. Each action is connected once (`Qt::UniqueConnection`, to a
  member slot), however often it is found. An outside review of the
  architecture pointed out that these clicks were dropped without a word.

## Decisions

Discussed with the maintainer on 2026-12-02, one at a time:

1. **Two phases, one design:** scripting now, recording after the
   example, so recording writes the scripts phase 1 runs.
2. **The script form:** JavaScript, run by `sonde run`, in QuickJS (the
   quickjs-ng fork, fetched and pinned). Every tool is a function taking
   its arguments as an object and returning its structured result;
   `sonde types` writes `.d.ts` declarations for editors, so there is no
   language server of our own.

3. **How a script fails:** `check(result)` fails it with exit status 4
   when `result.met` is `false`, and `check(condition, message)` for a
   plain `false`; `event_wait` gets `met` beside `matched`. A tool error
   throws a `ToolError`, which a script may catch; uncaught, it ends the
   script with exit status 1. Waits don't throw by themselves, and tool
   results don't change for agents.

4. **What a call returns, and the helpers:** a call returns the tool's
   `structuredContent` with `text` and `images` (the saved files' paths),
   synchronously. The helpers are `check`, `log` (to standard error),
   `sleep`, `args`, and `start`, `restart` and `stop`; an application
   started by the script is stopped when it ends. No files, processes or
   network beyond the application.

5. **Exit statuses:** 0, 1, 2 and 3 keep their meaning, and 4 is a
   failed check, for `sonde run` and for `sonde TOOL` when a result says
   `met: false`. `sonde run --bisect` exits 0, 1 (a failed check) or 125
   (anything else), as `git bisect run` expects.

6. **The example:** `examples/repro-scripts/` on `acme-orders`, with
   `repro.js`, its declarations, `make-history.sh` (a throwaway history to
   bisect, built against the installed Sonde), and a walkthrough with real
   output. In the README's "See it in action". CI runs the script, not the
   bisect.

Phase 2, discussed with the maintainer on 2026-12-03:

7. **Starting and stopping:** `sonde record SCRIPT` restarts the
   application first (`--no-restart` records from where it is, without
   `start()`), records until Enter in the terminal, and writes the script.
   It uses two methods of Sonde's own, `sonde/recordStart` and
   `sonde/recordStop`, not tools, so agents pay nothing for it; the library
   returns steps as JSON and `sonde` writes the JavaScript.

8. **What is recorded:** only the person's input, in the application's
   own windows, as the call that does the same (the table in "What is
   recorded"): menu and toolbar items as their actions' `trigger`, cells
   through `model_locate`, keystrokes merged per field; no hovering or
   focus changes.

9. **Naming objects:** the shortest spec that finds the object and no
   other: `#objectName`, then `Class[text=...]` (or `title`,
   `placeholderText`, `accessibleName`), then a path below the nearest
   ancestor that has one; never an `@0x` id. Where none is unique, the
   click is recorded in that ancestor's coordinates with a comment
   suggesting an `objectName`. No index in the spec syntax. The function
   that makes a spec stays private for now.

10. **Waiting:** a step whose object didn't exist, or wasn't visible, when
    the step before it finished gets `state_wait({ exists: ... })` first.
    A pause of a second or more is written as a commented-out `sleep()`
    with the time measured, the maintainer's suggestion, so a timing bug
    can be replayed by uncommenting it. Nothing else waits.

11. **Checks:** the script ends with a `TODO` for the check, and,
    commented out, `event_wait` checks for the application's own log lines
    (not `qt.*`) seen after the last step; `sonde record` says to add one.
    No in-application shortcut for checks, and no checks made from
    `state_diff`.

12. **Secrets:** text typed into a password field (`QLineEdit`'s
    `Password` or `PasswordEchoOnEdit`, a Qt Quick password `echoMode`)
    becomes a script argument, `args[0]` and on, and is dropped in the
    application, so it never reaches `sonde` or the file. `sonde record`
    reminds the person that the script holds everything else they typed.

## References

- quickjs-ng: <https://github.com/quickjs-ng/quickjs>
- `git bisect run`: <https://git-scm.com/docs/git-bisect#_bisect_run>
- [Stability](../guide/reference.md#stability): scripts should use exit
  statuses, and `--json` where there is one.
