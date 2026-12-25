# 0154: Which action a shortcut triggers

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-25 |
| **Updated** | 2026-12-25 |
| **Implemented in** | "Say which action a shortcut triggers (0154)" (2026-12-25) |
| **Updates** | [0008](0008-input-delivery-reports.md) (what a key's delivery report says of a shortcut) |
| **Related** | [0012](0012-discoverable-actions.md) (`action_list`), [0078](0078-acting-on-an-inactive-window.md) and [0079](0079-activating-a-window-inside-qt.md) (keys and an inactive window), [rough edges](../rough-edges.md#open) (2026-12-25) |

## Summary

When two actions answer to one shortcut, Qt triggers neither. `input_keys` reports that today
as if the first had fired. It should say that nothing did, and name the actions that clash.
And an agent should be able to ask which action a shortcut would trigger, without triggering
it. Qt can answer that itself: Sonde has it match the keys, and takes the event that would
have triggered the action.

## Motivation

In a field test, a text editor had an action for Ctrl+F in each of its split views. The agent
suspected that two were active at once, so that Qt triggered neither. It read the source for
that, and never found out. Afterwards it said that "which actions match this key right now"
would have settled it.

A small program with such actions showed two things:

- **A clash is reported as success.** Three actions of one window had Ctrl+G. The reply:

  ```
  Delivered to (in order; each object before the last ignored it):
    key: (shortcut) @0xc4b2301b0 QAction#amb1
  Nothing changed in the window.
  Logged:
    #5 12:04:35.647 warning log: QAction::event: Ambiguous shortcut overload: ?G
  ```

  A shortcut that fires has the same line. The log line is Qt's, and only `QAction` writes
  it: `QShortcut` and Qt Quick's `Shortcut` emit `activatedAmbiguously()` and log nothing.
- **`action_list` can't tell.** It shows two enabled actions with Ctrl+F whether they are in
  two views, and work, or in one window, and clash.

**Goals:** a reply that never calls a clash a success; a way to ask, without triggering
anything. **Not a goal:** finding every clash in an application.

## Prior art

### The MCP specification

Checked on 2026-12-25, revision 2026-07-28, the current one:

- [Tools](https://modelcontextprotocol.io/specification/2026-07-28/server/tools) and the
  [changelog](https://modelcontextprotocol.io/specification/2026-07-28/changelog) have no way
  to ask what a call would do without doing it. *Nothing to use.*
- The SEPs in `docs/research/mcp-seps-2026-12.md`: nothing on previewing a call.

### Qt

- **[`QShortcutMap`](https://github.com/qt/qtbase/blob/6.8/src/gui/kernel/qshortcutmap.cpp)**
  holds the shortcuts of `QAction`, `QShortcut` and Qt Quick alike. An entry matches if it is
  enabled and its context fits: the active window, the focus, a modal dialog. If several
  match, one is sent a `QShortcutEvent` marked ambiguous, and the next one at the next press,
  in turn. *Used:* the event says what Qt decided.
- **[`QAction::event()`](https://github.com/qt/qtbase/blob/6.8/src/gui/kernel/qaction.cpp)**
  logs a warning for an ambiguous event, and doesn't trigger. *Used,* as the meaning of the
  mark.
- **`qt_sendShortcutOverrideEvent()`**, which Qt Test uses, matches a key against the map, and
  never sends a key press. It is exported beside `qt_handleKeyEvent()`, which `input_keys`
  uses, in Qt 6.8 on Linux and 6.12 on macOS. *Used,* for D3.
- **[The widgets' context rules](https://github.com/qt/qtbase/blob/6.8/src/widgets/kernel/qshortcut_widgets.cpp)**
  cover popups, modal dialogs, tool windows, MDI, graphics views and platform menu bars.
  *Not suitable* to copy: see D3.

GammaRay has an action inspector. Its manual's page wasn't found, and Sonde doesn't read its
source, so what it does here isn't known.

## Decisions

### D1. What `input_keys` says when a shortcut is ambiguous

- **A (recommended): that nothing was triggered, and all that clash.** In place of today's
  line:

  ```
  key: (ambiguous shortcut, nothing triggered) QAction#amb1; also QAction#amb2, QAction#amb3
  ```

  and `ambiguousShortcut` in the structured content, with the keys and the objects. The
  others are found by asking Qt again, as in D3, only when the event was ambiguous.
- B: that nothing was triggered, and the one that got the event. Simpler, but the next
  question is always which other action it clashes with.
- C: nothing new; the log line says it. It doesn't for `QShortcut` and Qt Quick, and the line
  above it says the opposite.

*Decided (2026-12-25):* A, as recommended.

### D2. How to ask without triggering anything

- **A (recommended): `input_keys` with `"dryRun": true`.** The same call, with the same keys,
  window and activation inside Qt (0079), so the answer is about the call an agent would make
  next. One boolean in the tool list, which has almost no room left. It isn't offered in the
  profile that only observes, as `input_keys` isn't.
- B: `action_list` with `"shortcut": "Ctrl+F"`. Where one may look first. But it is marked
  read-only, and to answer for a window in the background it would have to activate it
  inside Qt, which the application sees; without that, the answer there is always "none".
- C: no way to ask. D1 alone tells what a press did, once it has been pressed. That is enough
  for a clash, but not for a shortcut that quits or deletes.

*Decided (2026-12-25):* A, as recommended.

### D3. Who decides which action it would be

- **A (recommended): Qt, by a dry run.** Sonde calls `qt_sendShortcutOverrideEvent()` with an
  event filter of its own on the application, which takes each `QEvent::Shortcut` before
  anything sees it. Asking again gives the next action that clashes, until the first comes
  back. Tried in the small program: right for actions in split views, three that clash, a
  disabled one, a chord (`Ctrl+K, Ctrl+C`), a `QShortcut`, and with a modal dialog open;
  nothing was triggered and no text changed. The cost: the focused widget gets the
  `ShortcutOverride` event that a real key would send it.
- B: Sonde's own reading of the context rules, from public API. No event is sent, but it
  would copy Qt's private rules, get rare cases wrong, and wouldn't see a
  matcher that Qt Quick or an application replaced.
- C: read `QShortcutMap` through Qt's private headers. Sonde doesn't use those (0077, 0079).

*Decided (2026-12-25):* A, as recommended.

### D4. What a dry run says of the actions that wouldn't fire

- **A (recommended): each other action with that shortcut, and the facts.** Whether it is
  enabled, its shortcut context, and the widgets it was added to, with no verdict:

  ```
  Ctrl+F would trigger QAction#findLeft. Nothing was pressed.
  Not now: QAction#findRight (only with the focus in QPlainTextEdit#right)
  ```

  An agent sees at once why one is out. At most five, then a count.
- B: only the action that would fire. Shorter, but "none" would leave the agent where the
  field test's was.
- C: a reason worked out for each. That needs B of D3 after all.

*Decided (2026-12-25):* A, as recommended.

## Design

1. **The delivery report** (`DeliveryRecorder`, `inputtools_p.h`) reads
   `QShortcutEvent::isAmbiguous()`. An ambiguous event gets D1's line. `sawShortcut()` still
   counts it, as the window was active and the key was used.
2. **The dry run** is a function in `src/gui/`: a window and a `QKeySequence` in, and out one
   of: an action or shortcut fires; several clash; the focused object keeps the key (it
   accepted the `ShortcutOverride`, as a text field does for Ctrl+Z); a chord has begun; none.
   - It sends the `ShortcutOverride` itself first, to learn whether it was accepted.
   - Every combination of a chord is sent. One left unfinished is ended with a key that
     matches nothing, so that the next real key isn't taken as its continuation.
   - It asks at most 20 times, and goes round once more at the end, so that the next real
     press reaches the action it would have.
   - Its filter exists only during the call, on the main thread, with no event loop run.
3. **`input_keys` with `dryRun`** resolves the window and activates it as without, then runs
   2 in place of the key events. It refuses `object`, which moves the focus. There is no
   settling, no "Changed" and no "Logged".
4. **D4's facts** come from `QAction::shortcutContext()` and `associatedObjects()`, and for
   other classes from their `context` property and parent, by name, so that Gui needn't link
   Widgets or Quick.
5. **Guides:** [tools.md](../guide/tools.md#menus-toolbars-and-shortcuts), and a line in the
   skill on a shortcut that does nothing.

**Tests:** the small program's cases; Qt Quick's `Shortcut`, alone and clashing; a menu's
action; an unfinished chord followed by a real key; a real press after a dry run on a clash; an
inactive window. On Windows, CI's runner.

## Alternatives considered

- **A tool of its own.** The tool list has no room for one, and it would repeat
  `input_keys`' arguments.
- **Marking clashes in `action_list`.** Two actions with the same keys clash only while both
  contexts fit, so a mark would be a guess, or a dry run of every shortcut at each call.

## Implementation notes

"Say which action a shortcut triggers (0154)" (2026-12-25), in `src/gui/shortcutmatch.cpp`:

- **A sixth outcome.** A key that isn't the next one of a chord begun is lost: no shortcut
  matches, and the focused object doesn't get it either. The dry run calls that `ends`, apart
  from `none`.
- **Several keys that aren't a chord,** such as "Ctrl+J, Ctrl+K", are tried only up to the first
  that does something, since that may change what the rest would do. The reply says so.
- **A `QShortcut` without a name** is given with what it belongs to ("QShortcut of
  QMainWindow#orderWindow"): the class alone said nothing.
- **The facts name `QAction` and `QShortcut` directly,** not by name: both are in Qt Gui since
  Qt 6. Only Qt Quick's classes are read by property.
- **Room in the tool list** came from shorter words in `input_keys` and `action_list`.
- **`sonde`** leaves a dry run's fields, and `ambiguousShortcut`, out of what it prints, as its
  text says them. `--json` has them.

## Open questions

- Whether `qt_sendShortcutOverrideEvent()` behaves the same on Windows. It is exported in the
  same way there; CI's runner will say.

## References

- `src/gui/keyboardtools.cpp`, `src/gui/inputtools_p.h` (`DeliveryRecorder`),
  `src/gui/actiontools.cpp`
- [tools.md, "Menus, toolbars and shortcuts"](../guide/tools.md#menus-toolbars-and-shortcuts)
