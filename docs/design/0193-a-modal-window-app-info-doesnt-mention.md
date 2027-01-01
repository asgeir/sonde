# 0193: A modal window app_info doesn't mention

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Say when a modal window is waiting for an answer (0193)" (2027-01-01) |
| **Created** | 2027-01-01 |
| **Updated** | 2027-01-01 |
| **Related** | [0092](0092-tools-that-do-what-they-say.md) (a modal window named in an input's reply), [0105](0105-a-name-another-copy-holds.md) (a name another copy holds), [0156](0156-app-info-without-a-gui.md) (app_info without a GUI), [rough edges](../rough-edges.md#open) (2026-12-31) |

## Summary

An application waiting for an answer in a modal dialog takes no input elsewhere, and
won't quit until the dialog is answered. Sonde says so when an input opens such a dialog,
or is kept out by one, but `app_info`, the first call of an agent that reconnects, doesn't
mention it. This document adds `modalWindow` to `app_info` while one is open, and a line
to `sonde status`.

## Motivation

**The rough edge of 2026-12-31** ([rough edges](../rough-edges.md#open)): in 0179's
measuring runs, an application asked whether to save before it quit, so a restart left
the old copy running behind its dialog. One agent drove the wrong copy for a while, and
found the dialog with `window_list`.

**What Sonde says now:**

- An input that opens a modal window says "A modal window opened and is waiting for an
  answer: …", with `waiting` in its structured content (design 0092).
- An input kept out by one says "Note: … is modal, so Qt gives … no input: answer or close
  it".
- `window_list` gives each window's `modality`, among a dozen other fields.
- `app_info` gives the focus window, but not whether a modal window is open. The focus
  window is usually the dialog, but with the application in the background, or the dialog
  opened by a timer, nothing says it is modal.

**The second copy is already covered** (design 0105). A copy started while another holds
the name is refused, says so on stderr and beside the socket, and `sonde status`, the
bridge and `sonde start` name the holder. `sonde start` stops the copy it started first,
and refuses to start when the name still answers after that. An agent that started the
application some other way reaches the old copy, which answers as it should; what it
lacked was a sign that the old copy was stuck behind a dialog. `app_info`'s `pid`
already tells the copies apart.

## Prior art

### The MCP specification

Checked on 2027-01-01, the 2026-07-28 revision:
[server/tools](https://modelcontextprotocol.io/specification/2026-07-28/server/tools) lets
a result carry any structured content; nothing in it describes an application's state.
[Elicitation](https://modelcontextprotocol.io/specification/2026-07-28/client/elicitation)
is a server asking the *user* a question through the client. *Not suitable:* the dialog is
the application's, asked of whoever is at its screen, and Sonde doesn't answer it for
them. The SEP survey (`docs/research/mcp-seps-2026-12.md`) has nothing on it either.

### Elsewhere

- **`QGuiApplication::modalWindow()`**: the modal window on top, the one that blocks
  input. *Used,* as the input tools use it.
- **The input reply's `waiting`** (`waitingFor()` in `src/gui/inputtools.cpp`): the
  window's id and title. *Used* as the shape, with its modality added.
- **Qt Quick Controls' modal `Popup`:** not a window; it blocks input to the rest of its
  own window only. The input tools know of one (`modalPopupOpen()` in
  `src/quick/quickintegration.cpp`). See D2.
- **Accessibility:** AT-SPI's `STATE_MODAL` and UI Automation's `IsModal` mark a window
  modal, as `window_list`'s `modality` does. *Nothing more to take.*

## Decisions

### D1. What app_info says

- **A (recommended): `modalWindow`, only while one is open:** `{"window": "@0x…",
  "title": "Save Document", "modality": "ApplicationModal"}`, the id and title an input's
  `waiting` gives, and its modality. An agent reading `app_info` sees at once what is in
  the way, and can pass the id to the input tools. Absent, nothing is.
- B: a string, as `focusWindow` is: `"@0x… QDialog \"Save Document\""`. Shorter, but an
  agent has to parse the id out of it, and it can't say which modality.
- C: a list of every window the modal one keeps input from. It says what an agent can't
  reach, but is long in an application with many windows, and follows from the modality.

*Decided (2027-01-01):* A, as recommended.

### D2. Qt Quick Controls' modal popups

- **A (recommended): windows only, for now.** The rough edge is about a dialog that keeps
  an application from quitting, which a popup in a window doesn't do: an agent sees it in
  that window's tree, and the input tools say when it keeps a click out.
- B: also `modalPopup`, from the Quick integration through `GuiIntegration::appInfo()`:
  the popup's id and its window. More complete, but for a case nobody has hit.

*Decided (2027-01-01):* A, as recommended.

### D3. `sonde status`

- **A (recommended): a line, from `app_info`,** after the one that says it is running:
  `waiting for an answer in a modal window: @0x… "Save Document"`. `sonde status` is what
  an agent runs when a restart looks wrong, and it already asks `app_info` when the name
  is held.
- B: no change: `app_info` is enough.

*Decided (2027-01-01):* A, as recommended.

## Design

Assuming the recommendations.

- **`app_info`** (`moreAppInfo()` in `src/gui/windowtools.cpp`): when
  `QGuiApplication::modalWindow()` is set, `modalWindow` is the object from
  `waitingFor()`, moved to `Gui` so both use it, with `modality` added
  (`ApplicationModal` or `WindowModal`). Its description gains "a modal window", within
  the tool list's token budget.
- **`sonde status`** (`status()` in `tools/cli/run.cpp`): when the copy that answers has
  `modalWindow`, a line `waiting for an answer in a modal window: <window> "<title>"`.

### Tests

- In `tests/gui/`: `app_info` has no `modalWindow` with none open; with a `QDialog` open
  application-modal, it has its id, title and `ApplicationModal`; with a window-modal one,
  `WindowModal`; once the dialog closes, none again.
- In `tests/cli/`: `sonde status` with a modal dialog open in a test application prints
  the line.

### Documentation

- [tools.md](../guide/tools.md): `app_info`'s fields.
- The changelog, under Added, and [features.md](../guide/features.md).
- The rough edge moves to Fixed, saying the second copy was covered by 0105.

## Implementation notes

In "Say when a modal window is waiting for an answer (0193)" (2027-01-01):

- **`waitingFor()` stayed with the input tools,** as `Input::waitingFor()` in
  `inputtools_p.h`, rather than moving to `Gui`: `windowtools.cpp` already uses the input
  tools' private header. `app_info` adds `modality` to it; an input's `waiting` is
  unchanged.
- **`sonde status` leaves the title out when it is empty,** as a message box's is on
  macOS: `waiting for an answer in a modal window: @0x85af2f090`.
- **The check through Sonde needed a modal window the demo doesn't have.**
  `QMessageBox::about()`, the widgets demo's only dialog, is modeless on macOS, as Qt
  documents, and `app_info` rightly named none. Made application-modal through Sonde
  (`object_set` of `windowModality`, then `hide` and `show`), `app_info` named it with
  `ApplicationModal`, and `sonde status` from a project pointing at the demo printed the
  line.
- **`app_info`'s description** went 13 bytes over the tool list's budget with "and any
  modal window", so it now begins "Name/version" rather than "Application name/version":
  "Name/version, pid, Qt version, endpoints; with a GUI, also platform, screens, focus, a
  modal window." The repro-scripts example's `sonde.d.ts` was written again from
  acme-orders with `sonde types`.
- **The CLI test runs `status()` on a thread of its own,** as a separate process would:
  the test's `app_info` answers on the main thread.

## Alternatives considered

- **Every tool's reply notes an open modal window.** The input tools do, where it
  matters; on a read such as `object_tree` it would be noise, on every call while a dialog
  is open.
- **Sonde answers the dialog on `sonde stop`.** Which answer is right (save, discard,
  cancel) is the user's to choose; `sonde stop` already ends the process without asking.
