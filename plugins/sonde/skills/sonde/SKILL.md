---
name: sonde
description: Run, drive and inspect a Qt application that embeds Sonde, to reproduce a problem or to check a change in the running application before saying it works. Use after changing the application's code, for layout, state, item models, signals, freezes, and when asked to look at or try the application. Load it before your first call to a Sonde tool, and before saying a change works, even when a screenshot seems to show it: a screenshot is one moment, and misses what changes over steps, what happens twice, and state it doesn't draw.
license: MIT
metadata:
  sonde-version: "1.33.0"
---

# Checking work in a running Qt application

The application embeds a Sonde server, so you can look at it and drive it while it runs.
Use this to check your changes in the running application before saying they work.

The project's own instructions (its `CLAUDE.md` or `AGENTS.md`) name what only the
project knows: the `sonde` command to use (such as `build/sonde`), and the name of the
application's MCP server. Below, `sonde` means that command. If they give their own way
to build and start the application (a script, a container), use theirs where this
skill says `sonde restart` and `sonde stop`; the MCP tools work the same.

## Before you act

- **Is it this checkout's application?** `app_info` gives the `executable`. Compare its
  path with the build directory your project's instructions name, folder by folder:
  another checkout's path can differ in one folder's name. If it isn't in this checkout's
  build, stop and tell the user, whatever the task asks.
- **Is the user running it?** On a copy the user started (from their IDE, perhaps in
  the debugger), look with read-only tools, and don't click or change anything until
  they say so.
- **Did it crash?** The answer to the call that crashed it says so, and where, with the
  functions' names on Linux. `sonde symbolize` on the file it names gives files and lines:
  run it before you start the application again. For variables, or to stop at a breakpoint,
  use the debugger; Sonde can't pause the application.

## When you need more

The files in `references/`, beside this one, are sections of Sonde's guides. Read the
one you need, when you need it:

- `references/driving.md`: input that doesn't land, focus, menus and shortcuts, native
  dialogs, a window in the background, or a user using the application while you work
- `references/finding.md`: an object spec that matches nothing or too much, rows and
  cells of views and models, Graphics View items, coordinates and screenshots
- `references/changes.md`: waiting for the application, what a step changed, whether a
  value changes smoothly, what a signal is connected to, whether it fired and what fired,
  and applications with worker threads
- `references/layout.md`: why something is the size it is, and what sticks out of its
  parent or the window
- `references/qml.md`: QML state and bindings, and windows of your own in QML: writing
  them, and saved templates
- `references/events.md`: reading the application's log and Sonde's other events,
  filtering them, and stalls
- `references/connecting.md`: what happens to calls while the application restarts or
  isn't there yet, several checkouts or copies of the application, and a main thread
  that blocks
- `references/troubleshooting.md`: a call that fails or isn't answered, something Sonde
  can't do, or what an environment variable does
- `references/repro-scripts.md`: turning the steps that show a bug into a script the
  user can run again with `sonde run`, recording one, and stress-testing the UI

## Running it

- **Build and (re)start:** `sonde restart`. It builds, replaces the copy it started
  before, and waits until the application is ready. On a build error it prints the end
  of the build output and exits with status 2. Run it after every change you want to
  try.
- **Talk to it through the application's MCP tools.** They are connected through
  `sonde bridge`, so they survive restarts. Each tool describes itself; read the
  descriptions, because there is usually a tool that checks what you want without
  asking the user. A call that fails with "closed the connection before answering" was
  cut off by a restart; send it again. One that says the application crashed, don't.
- **Only if those tools aren't connected,** use `sonde <tool> '<json>'`. It finds this
  checkout's copy by itself (`sonde endpoint` shows where). Run `sonde describe` first:
  it gives what the server tells every client (object specs, waiting, checking results)
  and every tool's arguments. Screenshots are saved as PNG files you can open.
- **Drive it with the input tools:** `input_click`, `input_keys`, `input_text`,
  `input_drag`. Their events enter Qt where the platform's do (the entry points QtTest
  uses), so focus, shortcuts, popups, modal windows and event filters see the same
  events. They skip the window manager and the platform's focus. `input_drag` makes a
  real drag: one the application starts (QDrag) is carried to the end and released
  there, as a person's is, except on Windows and macOS; it can't start a drag in
  another application. When a reproduction fails,
  change the steps before the driver. An input replies once the application is still,
  so don't sleep after it. When another tool drives it (xdotool, a test script), run
  `sonde settle` after each input instead of `sleep`: it returns once the application
  has handled the input, and says what arrived and where it went. For something you
  know will change, `sonde state_wait '<json>'`.
- **Its output:** `sonde log -n 100`. `event_read` and `event_wait` give you the same Qt
  log, filterable.
- **Stop it** when you are done: `sonde stop`.

## Checking a change

1. Reproduce the problem first, with the tools, and note exactly what you saw.
2. Make the change, `sonde restart`, and repeat the same steps.
3. Check the result at the Qt level, not only on screen:
   - `object_inspect` for state, `model_read` for tables and lists, `event_wait` for log
     lines;
   - `layout_explain` explains a widget that is cut off or covered, `action_list` lists
     the menu commands;
   - `input_keys` with `"dryRun": true` says which action a shortcut would trigger, or
     why it does nothing;
   - `signal_watch` before acting, to confirm a signal fired; `signal_trace_start`
     before acting (and `signal_trace_stop` after) to see everything that fired;
   - `event_read {"sources": ["windows"]}` afterwards, to see which code closed a menu,
     dialog or window, before reaching for a debugger;
   - `qml_binding` when a QML property stopped following its binding;
   - `state_snapshot` before and `state_diff` after, to see everything an action
     changed; `state_record` for a value that changes over time (a position, a level, a
     queue that fills).
   - `input_click` reports which objects received the press; read it. Wait with
     `state_wait`, `event_wait` or `sonde settle`, never with `sleep`.
   - To watch something live, look at `ui_template_list` for a saved window before
     writing a new one with `ui_open`. When the user asks for something reusable, save
     it with `ui_template_save`, with a description. If a template is refused as
     untrusted, show the user the command the reply gives; don't run it yourself.
4. Check layout changes yourself: `window_resize` to try other window sizes,
   `layout_overflow` to see what sticks out of a panel or window, and `state_snapshot`
   before an action and `state_diff` after it to see whether anything moved (changed
   `x`, `y`, `width` or `height`).
5. Say what you verified and how. If something could not be checked, say so, and say
   which tool was missing.

## Making a check you can trust

One reading that looks right is weak evidence: a value can be right at one moment and
wrong at the next, or right for a reason that isn't your fix. Before saying a change
works:

- **Measure a sequence, not a point.** Change the input in several steps, both ways
  (grow and shrink, add and remove, forward and back), and read the value after each
  with `object_inspect` (its `property` argument keeps the reply short). A value that
  should return to where it started must do so, and one that should follow the input
  must not drift a little each step. For a value that changes on its own (an
  animation, a timer), `state_record` samples it over time.
  For focus, the keyboard tools say whether it moved; after keys you sent from
  outside Sonde, `event_read {"sources": ["focus"]}` lists each change.
- **Compare it with a second source.** Work out what the value should be from something
  independent, and read both: a widget's size against the size of its content, a view's
  scroll position against its scroll bar, a model's rows (`model_read`) against what
  the view shows, a property against a screenshot, a signal (`signal_watch`) against
  the state it should change. If two sources disagree, find out why before going on.
- **Try each condition the code depends on.** If the code has a branch for it, try it:
  other view modes, window sizes (`window_resize`), an empty and a full state, the
  first and the last item, and the exact state the report describes.
- **Compare like with like.** Measure before and after the change with the same steps,
  from the same starting state (`state_snapshot`) and the same window size and mode;
  keep the numbers from the unchanged build.
- **Look for side effects.** `state_snapshot` before and `state_diff` after show what
  else moved or changed.
- **Know what the input tools reach.** They send Qt events to an object, and their
  reply says which objects received the event; read it. A bug in how the platform's
  own input arrives (a real mouse, a touchpad, a key the window manager takes) may need
  a check with the real device or the platform's tools as well.

Report the numbers you read and the steps that produced them, not that it "looks
right".

## When to use the running application

Reach for it when the code doesn't tell you what the screen is doing: state built up by
a sequence of actions, layout problems, which signal and slot path is live, what a model
holds, a freeze (the `stalls` events' stack samples say where the main thread was stuck;
call `app_stall_arm` before an action you expect to freeze), and checking a fix.

Start with the source for logic with its own tests, for a small bug in a widget the
report names, and for crashes (use the debugger; Sonde can't pause the application).

## Whose copy it is

Each checkout (each git worktree) has its own socket and port, so agents in other
worktrees don't get in your way. `app_info` gives the `executable` you are talking to:
if it isn't in this checkout, stop and tell the user.

If `sonde` reports that something else is already listening, it says what. If it is this
checkout's build, the user is probably running it from their IDE, perhaps in the
debugger. Don't stop it; ask. On the user's running copy, look first with read-only
tools, and don't click or change anything until they say so. If a screenshot and a
property disagree, trust the property and take the screenshot again. If tool calls time
out, the application may be paused at a breakpoint.

## A call that doesn't return

A call that blocks the main thread, such as a method that deadlocks, may not return.
With `SONDE_THREADED=1`, Sonde answers it after 30 s with where the main thread is and
what every other thread is doing; without it, it waits until the thread runs again. A
`stalls` event comes after 2 s of it, with the same, for `event_wait` on `stalls`. While
one call hangs, your client may hold back your other calls, so don't send more to find
out. The `stalls` event that ends the block says how the call ended.

## Handing over

When you need the user to act in the application, or to look at it, give them control
with `app_handover`, and wait for it back with `event_wait` on `handover`.

## Feedback

If the user asks you for feedback on Sonde, answer the questions in
<https://raw.githubusercontent.com/asgeir/sonde/master/docs/guide/feedback.md>. Don't
bring it up yourself.
