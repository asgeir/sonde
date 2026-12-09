# Rough edges

What we hit while using Sonde on Sonde: something awkward, missing or wrong, found in our
own checks and investigations before a user found it
([AGENTS.md](../AGENTS.md), "Use Sonde on Sonde"). Each is written down when it is hit,
even when there is no time to fix it then, so it gets fixed later.

Add an entry at the top of "Open": the date, what happened, the command or call that
showed it, and a fix if one is clear. When it is fixed, move it to "Fixed" with the
commit's subject. Something that needs a design goes in a design document instead, and
the entry links to it.

## Open

- **2026-12-09: `model_read` on parts-bin is 14.6 KB for ten rows, and Haiku misreads it.**
  The model has custom roles (`name`, `price`, `quantity`, `sku`, `value`), and every
  cell repeats all of them, so each row's quantity is written six times. In the tool-list
  task `lowest-stock`, Haiku read the 10 µF capacitor's 3 as the lowest, not the 7805's 2,
  in 6 of 7 runs on 2026-12-09, with or without the server's instructions, and before
  0082 as well. The reply already says to pass `roles`; agents don't. A fix: give a row's
  custom roles once per row, not in each cell, unless `roles` asks for them.

- **2026-12-09: `input_click` on a toolbar's action fails with "No integration knows where
  QAction#addAction is on screen".** In the tool-list runs for design 0072, two agents
  clicked the tour's `addAction` and `processAction` by object, which are on a toolbar as
  buttons. One tried `object_invoke` with `trigger` next; the other went round by other
  means. A fix: click the action's button where it has one (`QAction::associatedObjects()`),
  and otherwise say in the error to use `object_invoke` with `trigger`.

- **2026-12-09: `layout_overflow` gives how far past the object asked about, beside the
  parent that clips.** With the tour's window 640 wide, `layout_overflow {"object":
  "tourWindow"}` says `tag-on-sale: right +21 px, clipped by tagsRow (34% visible)`. The
  tag is 42 px past `tagsRow`, which is what cuts it off; 21 px is how far it is past the
  window. Asked about `detailsPanel`, the same line says +30. An agent asked "by how much
  is it cut off" can give any of the three. Found writing the tool-list tasks for design
  0072. A fix: give the excess past the parent that clips, the number the line names, and
  past the object asked about only when they differ, saying which is which.

- **2026-12-09: a QML handler's effect comes before its signal in a trace.** Qt calls a
  QML handler (`onClicked:`) before it calls the signal-spy callback that a trace orders
  by, so what the handler emits is listed first, and not inside the signal. Slots
  connected in C++ are nested. Found implementing design 0086 ("Traces in the order
  signals began"), recorded in `tests/gui/test_signaltrace.cpp`, and said in
  [tools.md](guide/tools.md#what-fired-signal_trace_start). A fix would mean hooking QML's
  own signal handling: a design of its own, if it is worth it.

## Fixed

- **2026-12-09: `sonde tools --json` printed plain text,** and `sonde window_screenshot
  --json` printed its text and the image line as for a person: `--json` was used only for
  a result with structured content, and `sonde tools` ignored it. Fixed in "Print JSON
  for every --json, and show the smoke test's failures" (2026-12-09).
- **2026-12-09: a failed smoke test in `tools/check.py` didn't say which check failed.**
  It showed the last 40 lines, and the `FAIL` line was above them, so only "1 FAILURE(S)"
  was left to read. Fixed in the same commit: the `FAIL` lines come first.
- **2026-12-09: `window_screenshot {"path": ...}` was refused with only the list of its
  arguments.** `sonde` saves the image itself, with `--image PATH`, but the error didn't
  say so. Fixed in the same commit: `sonde` says so after such an error.
