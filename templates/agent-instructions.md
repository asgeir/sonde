<!-- Paste this into your project's CLAUDE.md or AGENTS.md, and adjust the
     paths, names and port. It tells an AI coding agent how to run your
     application and check its own work in it. build/sonde is the sonde
     program Sonde builds at the top of your build directory: change build/
     if yours is elsewhere (CLion: cmake-build-debug/), or write sonde if it
     is installed on PATH. -->

## Running and checking the application

The application embeds a Sonde server in debug builds, so you can look at it
and drive it while it runs. Use this to check your changes in the running
application before saying they work.

- **Build and (re)start:** `build/sonde restart`.
  It builds, replaces the copy it started before, and waits until the
  application is ready. On a build error it prints the end of the build
  output and exits with status 2. Run it after every change you want to try.
- **Talk to it through the `myapp` MCP tools.** They are connected through
  `sonde bridge` (`sonde-bridge --reconnect` on this checkout's socket),
  so they survive restarts. Each tool describes
  itself; read the descriptions, because there is usually a tool that checks
  what you want without asking me. A call that fails with "closed the
  connection before answering" was cut off by a restart; send it again.
- **Only if those tools aren't connected,** use
  `build/sonde <tool> '<json>'`. It finds
  this checkout's copy by itself (`build/sonde endpoint` shows where). Run
  `build/sonde describe` first: it gives what the server tells every client
  (object specs, waiting, checking results) and every tool's arguments.
  Screenshots are saved as PNG files you can open.
- **Its output:** `build/sonde log -n 100`.
  `event_read` and `event_wait` give you the same Qt log, filterable.
- **Stop it** when you are done: `build/sonde stop`.

How to check a change:

1. Reproduce the problem first, with the tools, and note exactly what you saw.
2. Make the change, `build/sonde restart`, and repeat the same steps.
3. Check the result at the Qt level, not only on screen (`layout_explain`
   explains a widget that is cut off or covered, `action_list` lists the
   menu commands): `object_inspect`
   for state, `model_read` for tables and lists, `event_wait` for log
   lines, `signal_watch` before acting to confirm a signal fired,
   `signal_trace_start` before acting (and `signal_trace_stop` after) to see
   everything that fired, `qml_binding` when a QML property stopped
   following its binding,
   `state_snapshot` / `state_diff` to see everything an action changed, and
   `state_record` for a value that changes over time (a position, a level,
   a queue that fills).
   To watch something live, look at `ui_template_list` for a saved window
   before writing a new one with `ui_open`. When I ask for something
   reusable, save it with `ui_template_save`, with a description. If a
   template is refused as untrusted, show me the command the reply gives;
   don't run it yourself.
   `input_click` reports which objects received the press; read it. Wait
   with `state_wait` or `event_wait`, never with `sleep`.
4. Check layout changes yourself: `window_resize` to try other window sizes,
   `layout_overflow` to see what sticks out of a panel or window, and
   `state_snapshot` before an action and `state_diff` after it to see
   whether anything moved (changed `x`, `y`, `width` or `height`).
5. Say what you verified and how. If something could not be checked, say so,
   and say which tool was missing.

When to use it: reach for the running application when the code doesn't
tell you what the screen is doing: state built up by a sequence of actions,
layout problems, which signal and slot path is live, what a model holds, a
freeze (the `stalls` events' stack samples say where the main thread was
stuck; call `app_stall_arm` before an action you expect to freeze), and
checking a fix. Start with the source for logic with its own
tests, for a small bug in a widget the report names, and for crashes (use
the debugger; Sonde can't pause the application).

Each checkout (each git worktree) has its own socket and port, so agents in
other worktrees don't get in your way. `app_info` gives the `executable` you
are talking to: if it isn't in this checkout, stop and tell me.

If `sonde` reports that something else is already listening, it says
what. If it is this checkout's build, I am probably running it from my IDE,
perhaps in the debugger. Don't stop it; ask me. On my running copy, look
first with read-only tools, and don't click or change anything until I say
so. If a screenshot and a property disagree, trust the property and take the
screenshot again. If tool calls time out, the application may be paused at a
breakpoint.

A call that blocks the main thread, such as a method that deadlocks, may not
return. With `SONDE_THREADED=1`, Sonde answers it after 30 s with where the
main thread is and what every other thread is doing; without it, it waits
until the thread runs again. A `stalls` event comes after 2 s of it, with
the same, for `event_wait` on `stalls`. While one call hangs, your client may
hold back your other calls, so don't send more to find out. The `stalls`
event that ends the block says how the call ended.

When you need me to act in the application, or to look at it, give me control
with `app_handover`, and wait for it back with `event_wait` on `handover`.

If I ask you for feedback on Sonde, answer the questions in
<https://raw.githubusercontent.com/asgeir/sonde/master/docs/guide/feedback.md>.
Don't bring it up yourself.
