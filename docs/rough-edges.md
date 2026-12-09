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
