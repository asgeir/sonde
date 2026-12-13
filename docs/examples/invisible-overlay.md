# Walkthrough: the button that stopped working

This walkthrough follows one bug from the first report to a verified fix, using
only Sonde's tools against the running application. The bug is the kind that is
hard to find by reading code or by looking at the screen, and easy to find by
asking the application what is actually there.

**What it demonstrates:**

- seeing the application the way the code sees it (the object tree), not only
  the way it looks (screenshots)
- using the application's own log as the test oracle, with `event_wait`
- testing a theory in the running process before editing any code
- checking a fix by running exactly the same steps again

**Who it's for:** anyone who wants to see what Sonde is good for, from
application developers to people driving it through an AI agent. You need
the project built (see [developing.md](../guide/developing.md#build)) and about
15 minutes.

> **Try it yourself first?** The application, `examples/acme-orders`,
> contains the bug. If you want to hunt for it yourself, stop after
> [Set up](#set-up) and come back when you are stuck. Don't read
> `examples/acme-orders/main.cpp`; that would spoil it.

All outputs below are real, though some are trimmed to the relevant lines.
Object ids (`@0x…`), timestamps and event sequence numbers will be different
when you run it.

## The report

> "Since the coupon feature went in, customers say 'Place order' sometimes does
> nothing. Clicking does nothing, but Ctrl+Return works. QA can't reproduce it
> reliably, and the code review found nothing."

## Set up

From the repository root, after building:

```bash
SONDE_HTTP=8799 build/examples/acme-orders/acme-orders &
```

Add `QT_QPA_PLATFORM=offscreen` in front to run it without a window on screen.
Everything in this walkthrough still works, screenshots included.

We'll talk to it with `sonde`, the command-line client built along with
Sonde (`build/sonde`). It keeps one session between calls:

```bash
export SONDE_URL=http://127.0.0.1:8799/mcp
mcp() { build/sonde "$@"; }
mcp tools
```

```
window_list            Top-level windows: id, class, title, type, geometry, visibility and focus.
window_screenshot      Capture a window, or one object in it, as an image.
object_tree            The QObject tree as indented lines '@id Class#objectName text="..."', from the windows and the application object, or root.
object_inspect         An object's classes, properties with values, signals, slots and invokables.
object_at              The deepest widget or Qt Quick item at a window coordinate, with its ancestors.
input_click            Click (or double-click) at a window coordinate or on an object.
...
```

You could hand all of this to an AI agent instead; see [Doing this with an
AI agent](#doing-this-with-an-ai-agent).

## Step 1: look at the application

```bash
mcp window_screenshot
```

```
[image saved to sonde-1.png at 20:53:00.724]
@0x16f825948 QMainWindow "Acme Orders", 360x300 px. Image pixels are window coordinates.
```

![The order form at startup](images/01-start.png)

The screenshot shows what a user sees. `object_tree` shows what the code sees,
including the `objectName`s we can use to target things:

```bash
mcp object_tree '{"root": "orderWindow", "className": "QWidget"}'
```

```
@0x16f825948 QMainWindow#orderWindow windowTitle="Acme Orders"
  @0x84b0bc660 QWidget
    @0x84b4240c0 QLabel text="Quantity:"
    @0x84ac29500 QSpinBox#quantity text="1"
      @0x84b0e0690 QLineEdit#qt_spinbox_lineedit text="1"
    @0x84a405ef0 QLabel text="Coupon:"
    @0x84b408390 QLineEdit#couponEdit placeholderText="Coupon code"
    @0x84a406100 QPushButton#applyCoupon text="Apply"
    @0x84b4240f0 QLabel text="Total:"
    @0x84b0bcb40 QLabel#totalLabel text="$12.50"
    @0x84b4142a0 QPushButton#placeOrder text="Place order"
    @0x84b408330 QLabel#toast (hidden)
  @0x84a406010 QStatusBar
    @0x84b4086c0 QSizeGrip
```

Keep `QLabel#toast (hidden)` in mind: a label nobody sees on screen, right
after the button.

## Step 2: get a baseline

Before chasing a bug, check that the feature works when the bug is *not*
triggered. Otherwise you can't tell "broken" from "never worked".

We want proof that an order was placed, and the application logs every order.
So first note where the event log is now:

```bash
mcp event_read '{"limit": 1}'
```

```
1 event(s); the buffer holds #1..#3; older matches omitted (raise limit or use sinceSequence)
{
    "count": 1,
    "events": [
        {
            "data": {
                "from": [
                ],
                "reason": "ActiveWindowFocusReason",
                "to": [
                    "@0x84ac29500 QSpinBox#quantity (the focus object of @0x16f825948 QMainWindow \"Acme Orders\")"
                ]
            },
            "level": "info",
            "message": "@0x84ac29500 QSpinBox#quantity text=\"1\" (ActiveWindowFocusReason), from none",
            "sequence": 3,
            "source": "focus",
            "timestamp": "2026-12-13T20:53:00.607"
        }
    ],
    "lastSequence": 3,
    "more": true
}
```

Then click the button, and wait for the log line the click should produce.
Use the `lastSequence` *you* got as `sinceSequence`:

```bash
mcp input_click '{"object": "QPushButton[text=Place order]"}'
mcp event_wait '{"sinceSequence": 3, "contains": "Order placed", "timeoutMs": 2000}'
```

```
Clicked at (180, 249) in @0x16f825948 QMainWindow "Acme Orders" on @0x84b4142a0 QPushButton#placeOrder text="Place order"
Delivered to (in order; each object before the last ignored it):
  press, release: @0x84b4142a0 QPushButton#placeOrder
{
    "events": [
        {
            "category": "acme.order",
            "data": {
                "file": ".../examples/acme-orders/main.cpp",
                "function": "void OrderWindow::placeOrder()",
                "line": 122
            },
            "level": "info",
            "message": "Order placed: quantity 1 total \"$12.50\"",
            "sequence": 5,
            "source": "log",
            "timestamp": "2026-12-13T20:53:00.862"
        }
    ],
    "lastSequence": 5,
    "matched": true,
    "met": true
}
```

Two things to notice:

- `input_click` targeted the button **by its label**, not by pixel position,
  and its reply says what was under the pointer, and which objects the press
  and the release were delivered to: here, the button itself.
- In a debug build, the log event includes the **source location** of the
  `qCInfo` that produced it. That is a free pointer into the code.

## Step 3: reproduce the report

Now follow the report's steps: apply a coupon, then try to order.

```bash
mcp input_text '{"object": "couponEdit", "text": "save10"}'
mcp input_click '{"object": "applyCoupon"}'
mcp --image toast.png window_screenshot
```

```
Typed 6 character(s) in @0x16f825948 QMainWindow "Acme Orders". Focus: @0x84b4142a0 QPushButton#placeOrder -> @0x84b408390 QLineEdit#couponEdit text="save10"
Delivered to (in order; each object before the last ignored it):
  key x6: @0x84b408390 QLineEdit#couponEdit
Clicked at (311, 53.5) in @0x16f825948 QMainWindow "Acme Orders" on @0x84a406100 QPushButton#applyCoupon text="Apply"
Delivered to (in order; each object before the last ignored it):
  press, release: @0x84a406100 QPushButton#applyCoupon
[image saved to toast.png at 20:53:01.398]
@0x16f825948 QMainWindow "Acme Orders", 360x300 px. Image pixels are window coordinates.
```

![A "Coupon SAVE10 applied!" message is drawn over the Place order button](images/02-toast.png)

A confirmation message (a "toast") appears over the button for a moment. Wait a
couple of seconds for it to go away, take another screenshot, and click again:

```bash
sleep 2
mcp --image after.png window_screenshot
mcp input_click '{"object": "placeOrder"}'
mcp event_wait '{"sinceSequence": 5, "contains": "Order placed", "timeoutMs": 3000}'
```

```
[image saved to after.png at 20:53:03.480]
@0x16f825948 QMainWindow "Acme Orders", 360x300 px. Image pixels are window coordinates.
Clicked at (180, 249) in @0x16f825948 QMainWindow "Acme Orders" on @0x84b408330 QLabel#toast
Delivered to (in order; each object before the last ignored it):
  press, release: @0x84b408330 QLabel#toast -> @0x84b0bc660 QWidget -> @0x16f825948 QMainWindow#orderWindow
Note: the press did not reach @0x84b4142a0 QPushButton#placeOrder text="Place order" or anything inside it; something else is receiving input at that point.
Timed out after 3000 ms; no matching events.
{
    "lastSequence": 8,
    "matched": false,
    "met": false
}
```

**Reproduced:** no order was placed. And the click's reply says where the
press went. We asked for `placeOrder`, the click landed at the centre of the
button, and what was under the pointer there was **`QLabel#toast`**, the
label that was hidden in step 1. The toast received the press, ignored it,
and Qt passed it up through the central widget to the main window. The
button never saw it.

That is a strong lead, not yet a diagnosis. The next steps check it the way
you would check any report: why nobody could see it, what the toast is, and
whether it explains every clue.

## Step 4: notice why nobody could see it

Here is the screenshot taken just before that failed click:

![The form after the toast has gone: it looks completely normal](images/03-after-toast.png)

It looks perfect. The status bar even says "Order placed. Thank you!", but
that message is left over from the order in step 2. A tester who looked at
the screen after clicking would believe the order went through. This is why
step 2 matters, and why we check the log rather than the screen.

## Step 5: find out what is in the way

The object tree now shows the toast. It was hidden in step 1:

```bash
mcp object_tree '{"root": "orderWindow", "depth": 2}'
```

```
    @0x84b4142a0 QPushButton#placeOrder text="Place order"
    @0x84b408330 QLabel#toast
```

Note that it has no `text="..."` in its description, and is not marked
`(hidden)`. Ask what is at the point we clicked:

```bash
mcp object_at '{"x": 180, "y": 249}'
```

```
@0x84b408330 QLabel#toast
  geometry in window: 1,221 358x56
  in @0x84b0bc660 QWidget
  in @0x16f825948 QMainWindow#orderWindow windowTitle="Acme Orders"
```

and compare the toast with the button:

```bash
mcp object_inspect '{"object": "toast", "methods": false}'
mcp object_inspect '{"object": "placeOrder", "methods": false}'
```

```
@0x84b408330 QLabel#toast
  geometry: QRect = {"height":56,"width":358,"x":1,"y":221}
  visible: bool = true
  styleSheet: QString = "QLabel#toast { color: #1b5e20; font-weight: bold; background: transparent; }"
  text: QString = ""
  ...
  geometry: QRect = {"height":40,"width":342,"x":9,"y":229}      (placeOrder)
```

(Output shortened to the interesting properties.)

This is the whole story:

| Property | Value | Meaning |
|----------|-------|---------|
| `visible` | `true` | The toast was never hidden. |
| `text` | `""` | Its text was cleared instead. |
| `styleSheet` | `background: transparent` | With no text, nothing is drawn: it is invisible. |
| `geometry` | 1,221 358×56 | It completely covers the button at 9,229 342×40. |

An invisible, empty label sits on top of the button and receives the clicks.
`QLabel` ignores them, so they never reach the button underneath.

## Step 6: check it explains every clue

A good diagnosis explains *all* the symptoms, not just the main one.

- **"Clicking does nothing":** the label takes the clicks.
- **"Sometimes":** the toast is only created by applying a coupon.
- **"Ctrl+Return works":** a keyboard shortcut doesn't go through the mouse,
  so the overlay doesn't matter. Let's confirm:

```bash
mcp input_keys '{"keys": "Ctrl+Return"}'
mcp event_wait '{"sinceSequence": 8, "contains": "Order placed", "timeoutMs": 2000}'
```

```
Pressed Ctrl+Return in @0x16f825948 QMainWindow "Acme Orders". Focus: unchanged, @0x84a406100 QPushButton#applyCoupon text="Apply"
Delivered to (in order; each object before the last ignored it):
  key: (shortcut) @0x84b0cdff0 QShortcut
{
    "events": [
        {
            "category": "acme.order",
            "data": {
                "file": ".../examples/acme-orders/main.cpp",
                "function": "void OrderWindow::placeOrder()",
                "line": 122
            },
            "level": "info",
            "message": "Order placed: quantity 1 total \"$11.25\"",
            "sequence": 9,
            "source": "log",
            "timestamp": "2026-12-13T20:53:07.107"
        }
    ],
    "lastSequence": 9,
    "matched": true,
    "met": true
}
```

## Step 7: prove it before changing code

We have a theory. Test it in the running application by hiding the toast and
clicking again:

```bash
mcp object_set '{"object": "toast", "property": "visible", "value": false}'
mcp input_click '{"object": "placeOrder"}'
mcp event_wait '{"sinceSequence": 9, "contains": "Order placed", "timeoutMs": 2000}'
```

```
@0x84b408330 QLabel#toast (hidden).visible = false
Clicked at (180, 249) in @0x16f825948 QMainWindow "Acme Orders" on @0x84b4142a0 QPushButton#placeOrder text="Place order"
Delivered to (in order; each object before the last ignored it):
  press, release: @0x84b4142a0 QPushButton#placeOrder
{
    "events": [
        {
            "category": "acme.order",
            "data": {
                "file": ".../examples/acme-orders/main.cpp",
                "function": "void OrderWindow::placeOrder()",
                "line": 122
            },
            "level": "info",
            "message": "Order placed: quantity 1 total \"$11.25\"",
            "sequence": 11,
            "source": "log",
            "timestamp": "2026-12-13T20:53:07.364"
        }
    ],
    "lastSequence": 11,
    "matched": true,
    "met": true
}
```

Hiding the toast fixes the click. The theory is confirmed, and we haven't
edited or rebuilt anything yet.

## Step 8: fix it

Now open `examples/acme-orders/main.cpp`. Knowing exactly what to look for
(code that clears the toast instead of hiding it), the bug is the timer in
`applyCoupon()`. The fix changes two places, the constructor and
`applyCoupon()`:

```diff
@@ -75,4 +75,5 @@ OrderWindow()
         m_toast->setStyleSheet(QStringLiteral(
                 "QLabel#toast { color: #1b5e20; font-weight: bold; background: transparent; }"));
+        m_toast->setAttribute(Qt::WA_TransparentForMouseEvents); // never swallow clicks
         m_toast->hide();
 
@@ -114,5 +115,5 @@ void applyCoupon()
         m_toast->raise();
         m_toast->show();
-        QTimer::singleShot(1500, m_toast, [this] { m_toast->clear(); });
+        QTimer::singleShot(1500, m_toast, [this] { m_toast->hide(); });
     }
```

Two changes:

1. **The bug:** `hide()` instead of `clear()`.
2. **Defence in depth:** `Qt::WA_TransparentForMouseEvents` makes the toast let
   clicks through even while it is showing. A notification should never block
   the controls under it.

Read the original line again: `m_toast->clear()` looks perfectly reasonable.
Nothing about it says "this leaves a widget on screen", which is why the code
review didn't catch it.

## Step 9: verify the fix

Rebuild, restart the application, and repeat the reproduction, adding a
stricter case the report didn't mention: clicking *while* the toast is visible.

```bash
cmake --build build --target acme-orders
kill %1; SONDE_HTTP=8799 build/examples/acme-orders/acme-orders &
mcp input_text '{"object": "couponEdit", "text": "save10"}'
mcp input_click '{"object": "applyCoupon"}'
mcp input_click '{"object": "placeOrder", "settleMs": 0}'      # during the toast
sleep 2
mcp input_click '{"object": "placeOrder"}'                     # after the toast
mcp event_read '{"contains": "Order placed"}'
```

```
Clicked at (180, 249) in @0x16f1f9948 QMainWindow "Acme Orders" on @0xa21332ac0 QPushButton#placeOrder text="Place order"
Delivered to (in order; each object before the last ignored it):
  press, release: @0xa21332ac0 QPushButton#placeOrder
Clicked at (180, 249) in @0x16f1f9948 QMainWindow "Acme Orders" on @0xa21332ac0 QPushButton#placeOrder text="Place order"
Delivered to (in order; each object before the last ignored it):
  press, release: @0xa21332ac0 QPushButton#placeOrder
2 event(s); the buffer holds #1..#9
{
    "count": 2,
    "events": [
        {
            "category": "acme.order",
            "data": {
                "file": ".../examples/acme-orders/main.cpp",
                "function": "void OrderWindow::placeOrder()",
                "line": 123
            },
            "level": "info",
            "message": "Order placed: quantity 1 total \"$11.25\"",
            "sequence": 8,
            "source": "log",
            "timestamp": "2026-12-13T20:53:09.560"
        },
        {
            "category": "acme.order",
            "data": {
                "file": ".../examples/acme-orders/main.cpp",
                "function": "void OrderWindow::placeOrder()",
                "line": 123
            },
            "level": "info",
            "message": "Order placed: quantity 1 total \"$11.25\"",
            "sequence": 9,
            "source": "log",
            "timestamp": "2026-12-13T20:53:11.649"
        }
    ],
    "lastSequence": 9,
    "more": false
}
```

Both clicks reach the button, the first even while the toast is showing,
and both orders are logged. The object specs
(`couponEdit`, `placeOrder`) still work after the rebuild, even though every
object id changed. That's why you should target objects by name, not by id or
pixel position.

To leave the example in its original state for the next reader, undo your
edit with `git checkout examples/acme-orders/main.cpp`.

## What made the difference

| Technique | Tool | Why it mattered here |
|-----------|------|----------------------|
| Look at the object tree, not just pixels | `object_tree`, `object_at`, `object_inspect` | The overlay was invisible in every screenshot. |
| Read what the tool actually did | `input_click`'s reply | "on QLabel#toast" pointed at the cause on the first failure. |
| Use the log as the test oracle | `event_read`, `event_wait` | The screen said "Order placed"; the log said no order was placed. |
| Establish a baseline first | the same tools, before the trigger | Proved the feature works until a coupon is applied. |
| Test the theory live | `object_set` | Confirmed the cause without editing or rebuilding. |
| Explain every symptom | `input_keys` | The keyboard clue fit the theory, which gave confidence it was complete. |
| Repeat the exact steps | the same commands | A repeatable check of the fix, not "seems fine now". |

## Applying this to your own application

The same recipe works for most "the UI doesn't do what I expect" bugs:

1. **Give important widgets and QML items an `objectName`.** It makes them easy
   to target and recognise in the tree.
2. **Log meaningful actions** (`qCInfo(lcOrders) << "Order placed" ...`), so
   `event_wait` can confirm them. Logging is cheap, and it turns "did that
   work?" into a question with a definite answer.
3. **Baseline, reproduce, inspect, experiment, fix, re-run.** In that order.
4. **When a click "does nothing", ask what was clicked.** Check the target in
   `input_click`'s reply, or use `object_at`. Overlays, disabled parents,
   modal dialogs and widgets that are outside their parent's area all show up
   there.

## Doing this with an AI agent

With the server connected to an agent (Claude Code shown here), you can hand
over the whole investigation:

> The Acme Orders app is running with MCP. Users report that after applying a
> coupon, clicking "Place order" does nothing, though Ctrl+Return works.
> Reproduce it, find the cause in the running app, prove it before changing
> code, then fix examples/acme-orders/main.cpp and verify the fix.

The agent gets the same information you did: tool descriptions, the server's
usage instructions and every tool reply. The steps in this walkthrough are a
good checklist for judging its work. Did it get a baseline, prove the cause,
and re-run the reproduction? Every action it takes is a tool call you can read
in the transcript.

## Things to try

- Apply an *invalid* coupon and find the warning it logs, using
  `event_read` with `minLevel: "warning"`.
- Change the quantity with `input_keys` (`Up`, with `object: "quantity"`) or
  `input_text`, and check the total with `object_inspect totalLabel`.
- Re-introduce the bug, then write a repro script that catches it, as in
  [The commit that broke Place order](commit-that-broke.md).
