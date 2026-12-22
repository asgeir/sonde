# 0146: A drag that waits for the mouse

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "End a drag that waits for the real mouse on Windows (0146)" (2026-12-22) |
| **Created** | 2026-12-22 |
| **Updated** | 2026-12-22 |
| **Related** | [0092](0092-tools-that-do-what-they-say.md) (answering while a nested loop runs), [0134](0134-beliefs-at-the-point-of-choice.md) (what `input_drag` says of a `QDrag`), [0140](0140-why-no-drag-started.md) (why no drag started), [0144](0144-a-drag-into-a-popup.md) (a drag that is cancelled) |

## Summary

On Windows, an application that starts a `QDrag` from Sonde's input freezes. Before the
drag begins, Qt waits for the real mouse to move, and Sonde's input doesn't move it. The
main thread does nothing else meanwhile, so no tool that needs it answers, until someone
touches the mouse.

This design proposes that Sonde ends that wait itself: while one of its mouse tools has
the main thread stuck, it posts the window a mouse move with no button, which Qt takes as
the end of the drag. The drag still can't be dropped on Windows, and the reply says so.

## Motivation

**CI's Windows runner** (2026-12-22, Qt 6.8's `windows` platform; until then every drag
test had run on `offscreen` or `minimal`). `input_drag` from a widget that calls
`QDrag::exec()`: no timer of the application fired for 5 s, and the call wasn't answered.
Seven of Sonde's drag tests run there hung until they were ended at 40 s.

**Why.** `QWindowsDrag::drag()` calls `startDoDragDrop()`
([qwindowsdrag.cpp](https://github.com/qt/qtbase/blob/6.8/src/plugins/platforms/windows/qwindowsdrag.cpp)),
which calls `GetMessage()` for one window until a `WM_MOUSEMOVE` comes, and only then
`DoDragDrop()`. It passes what else it gets straight to Qt's window procedure, so neither
timers nor posted events run. The code is the same in 6.12 and in Qt's `dev` branch
(read 2026-12-22).

**It isn't only `input_drag`.** An application may start its drag from the press, as Qt's
own drag and drop examples do. Then a plain `input_click` freezes it.

The guide says of Windows only that such a drag can't be driven. An agent that reads that
expects a drop that doesn't happen, not an application that hangs.

### Goals

- No mouse tool leaves the application frozen by a drag it made the application start.
- The call is answered, and says that the application started a drag and what became of it.
- An application that starts no drag sees nothing of this, even with a slow handler.
- It is tested on Qt's `windows` platform, on every pull request.

### Non-goals

- Dropping a `QDrag` on Windows. That takes the real mouse (D1, option C).
- macOS. There AppKit runs the drag. The same test on the `cocoa` platform was answered
  (2026-12-22, on macOS 26), without a drop, as the guide says.
- A drag that nothing of Sonde's mouse input started, such as one from
  `object_invoke`.

## Prior art

### The MCP specification

- [Tools, 2026-07-28](https://modelcontextprotocol.io/specification/2026-07-28/server/tools):
  a tool that couldn't do what was asked answers with `isError: true`, so that the model
  can correct itself. *Used* in D3.
- The same page tells clients to time out tool calls, and says nothing on a tool that
  blocks its server or on what a platform allows. *Nothing to use* for the freeze itself.

### Elsewhere

- **[`GetMessage()`](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getmessagew)**
  with a window gets the messages of that window and its children; with none, those of
  all the thread's windows. *Used:* it says where the message must go.
- **[`PostMessage()`](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-postmessagew)**
  puts a message in the queue of the window's thread and doesn't wait, and
  **[`GetGUIThreadInfo()`](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getguithreadinfo)**
  answers about another thread. *Used:* the main thread is the one that is stuck.
- **[`QAbstractNativeEventFilter`](https://doc.qt.io/qt-6/qabstractnativeeventfilter.html)**
  sees each native message that Qt dispatches, and can stop it. *Used,* to keep the
  message from an application that isn't in that wait.
- **[`QDrag::cancel()`](https://doc.qt.io/qt-6/qdrag.html#cancel)** cancels a drag on
  Windows. *Not suitable:* it sets a flag that `DoDragDrop()`'s loop reads, and the wait
  comes before that. The flag isn't atomic either, so another thread can't set it.
- **[pywinauto](https://github.com/pywinauto/pywinauto/blob/master/pywinauto/windows/mouse.py)**
  drags by moving the real cursor (`SetCursorPos()`, `mouse_event()`). *Not suitable* as
  what Sonde does by itself: see D1, option C.

## Design

### 1. The guard

It exists only where `QGuiApplication::platformName()` is `windows`. While it is on
(D2):

- A timer on the main thread counts every 20 ms.
- A thread of Sonde's checks the count. When it hasn't changed for 100 ms, the thread
  posts `WM_MOUSEMOVE` with no button to the window with the mouse capture and to the one
  with the keyboard focus, as `GetGUIThreadInfo()` gives them. If the main thread has
  neither, as in the background, it posts to the window the tool's events go to. It posts
  again every 100 ms, until the count goes on.

Qt's wait takes such a move as "the button was released before the drag began":
`exec()` returns `Qt::IgnoreAction`, the application's handler goes on, and so does the
tool.

100 ms is below the 250 ms at which Sonde reports a stall, so a drag that is ended
doesn't look like one.

### 2. Nothing for the application to see

The main thread may be stuck for another reason, such as a slow handler. The message then
waits in the queue, and Qt would deliver it as a move of the pointer. So it carries a mark
(a position no screen has), and a native event filter of Sonde's drops every
`WM_MOUSEMOVE` with that mark. The filter stays installed once the guard was first used:
a message may be left over when the call ends.

Qt's wait doesn't ask the filters, so there the message arrives.

### 3. The rest of the drag

Nothing changes. After `exec()` returns, Qt has let go of the button, so the remaining
moves go to whatever is under the pointer, as hovers. The widget that started the drag
gets no more of them, and starts no second one.

### 4. The reply

- `input_drag`: "The application started a drag (QDrag); Sonde ended it without a drop: on
  Windows Qt waits for the real mouse before it begins one." It is an error (D3), and
  `drag` in the structured content is `{"started": true, "ended": "platform"}`.
- `input_click`: the same line after "Delivered to". Not an error: the click was
  delivered.
- A drag that starts between two steps, from a timer, is noticed too. Today the reply says
  "No QDrag started", because the `QDrag` is gone before anything looks for it. Sonde
  will note it as Qt deletes it, as it does for one with no source (0140).

### 5. Guides

`reference.md`, "Limitations", and `tools.md`: what happens on Windows, in place of "waits
for the real mouse". The tool's description stays: "except on Windows and macOS" is still
right.

### Tests

New tests that run on CI's Windows runner with `QT_QPA_PLATFORM=windows`, one at a time,
since they need the keyboard focus:

- A drag started by the press, by a move, and by a timer while `input_drag` holds: each
  call is answered, with the line above, and the next `input_click` works.
- `input_click` on a widget that starts its drag on the press.
- The same with no window active, as in the background.
- A slow handler and no drag: the widget gets no move that Sonde didn't send, and the
  reply is as before.

The other platforms skip them.

## Decisions

### D1. How the wait ends

- **A (recommended): a guard thread posts a move with no button when the main thread is
  stuck** (sections 1 and 2). It ends the drag wherever in the call it starts. It costs a
  thread for the length of a mouse tool's call, and about 100 ms for each drag. Tried on
  the runner with a longer limit: drags from the press, a move and a timer, and a click,
  were each answered in about 0.6 s, and both messages posted during a slow handler were
  kept from the application.
- B: post the move before each event Sonde delivers, and take it back after. No thread,
  and no delay. But it misses a drag that a timer starts between two events, and it goes
  to the wrong window if the handler moves the focus first. Not tried.
- C: move the real mouse, with `SendInput()`. It is the only one that could drop. It
  takes the pointer from whoever is using the computer, presses a real button wherever it
  then is, and goes against what the guide promises: input is sent inside Qt. If it is
  ever wanted, it should be something the agent asks for, in a design of its own.
- D: only say so in the guide. The freeze stays.

*Decided (2026-12-22):* A, as recommended.

### D2. When the guard is on

- **A (recommended): during every mouse tool's call that presses a button,**
  `input_click` and `input_drag`, from the press until the call is answered and the
  button released. That is every way Sonde's mouse input can start a drag.
- B: only during `input_drag`. Less code runs for a click, but an application that drags
  on press still freezes.
- C: always, on Windows. It would also cover `object_invoke`, but it would cancel the
  drag of a person who presses, holds still, and then moves.

*Decided (2026-12-22):* A, as recommended.

### D3. Whether `input_drag` then answers with an error

- **A (recommended): yes.** The drag it was asked for didn't happen, as when a point is
  never found (0144). The agent sees at once that it has to go another way, and nothing
  that worked before now fails: the call used to hang.
- B: no, with the line only, as on macOS today. A script that only checks for errors
  would go on as if the drop had happened.

*Decided (2026-12-22):* A, as recommended. macOS keeps its line without an error: its
calls are answered today, and scripts may rely on that.

## Alternatives considered

- **Refusing `input_drag` on Windows.** Sonde can't know that a drag will start until it
  does, and sliders, splitters and selections work.
- **Replacing Qt's platform drag.** It needs Qt's private headers, and would change the
  application.
- **Reporting it to Qt.** A wait with no limit is hard on any test tool, `QTest`
  included, and worth a report. It wouldn't help the versions people use now.

## Implementation notes

"End a drag that waits for the real mouse on Windows (0146)" (2026-12-22):

- **The guard** is `DragGuard` in `src/gui/dragguard.cpp`. `DragWatch` has it from the
  press until the reply is made, so a drag that starts during the settle time is ended
  too, and the call then fails like the others: whether the reply is an error is now
  asked when it is made.
- **The reply says "it ended without a drop", not "Sonde ended it".** In one of
  the first ten runs of the test without the focus, the drag ended before the guard
  posted: Windows makes a move with no button
  itself, as when a window opens under a pointer that stands still, and a person may move
  the mouse. The drag failed all the same, so on Windows every drag that ends without a
  drop has the line, `"ended": "platform"` and D3's error, whoever ended it.
- **What a review before the merge changed.** The guard now ends about 100 ms after the
  call is answered, and starts again for input that is left then: a click that opened a
  dialog kept it on until the dialog closed, where it could have ended a person's drag.
  It posts only when the main thread takes messages (`SendMessageTimeout()`), so a busy one
  gets none: the filter misses a message that a native loop dispatches, such as a message
  box's. It posts only to the main thread's own windows, and to the thread itself if the
  input's window has closed. And a `QDrag` that is made but never run is no longer
  reported as one that ended, nor fails the call: Qt deletes later one that it ran.
- **`input_click` has a `DragWatch`** on Windows only, for its line.
- **The first line of the reply** is "Pressed at … and released at …" when the
  drag ended this way, as for one that is cancelled (0144), not "Dragged from … to …".
- **A drag a timer starts** is noticed when Qt deletes the `QDrag`, on every platform.
- **The test without the focus** takes the keyboard focus from the window
  (`SetFocus(nullptr)`), so that Qt waits on all the thread's windows, as it does in the
  background. No test has another application in front.
- **Checked on the runner,** before the review: the six tests there were then, ten times
  over. With the native filter switched off, the one with a slow handler failed, with two
  moves the application shouldn't have seen.

## Open questions

- None.

## References

- `DragWatch`, `platformRunsDragLoop()`, `mouseClick()` and `startDrag()` in
  `src/gui/inputtools.cpp`.
- [docs/rough-edges.md](../rough-edges.md), 2026-12-22.
