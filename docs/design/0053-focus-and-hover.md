# 0053: Focus and hover

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Follow focus to where it is, and say what hover entered" (2026-12-05) |
| **Created** | 2026-12-05 |
| **Updated** | 2026-12-23 |
| **Updated by** | [0070](0070-hover-that-was-delivered.md) (hover that was delivered), [0099](0099-what-input-did.md) (focus), [0150](0150-the-code-behind-an-event.md) (the code behind a focus event) |
| **Related** | [0052](0052-objects-that-arent-qobjects.md) (stand-ins), [0047](0047-inactive-windows-stall-size-and-the-cli-over-a-socket.md) (inactive windows) |

## Summary

Sonde reports focus as Qt's `focusObject()`: in a Graphics View, the view.
Which item has focus in its scene, and which widget inside a proxied widget,
it doesn't say, and focus changes aren't events. This design follows focus
down to where it really is, wherever Sonde reports it (`app_info`, and the
"Focus:" line of every input reply), adds a `focus` event source with each
change and its reason, and has the pointer tools say which items the pointer
entered and left.

## Motivation

**What the report found** (the Graphics View report, 2026-12-04). The
agent's hardest bug was a text editor in a `QGraphicsProxyWidget` that
never got a focus-out. `app_info` always said the focus object was the view,
which was true and no use; the widget's own `focus` property, for a proxied
widget, is a composite, which it misread twice. Asked what would have
settled it in one call: the application's focus widget, the window's, the
scene's focus item, whether the proxy has focus, and the embedded widget's
own focus widget. And focus changes as events, with the reason: "a missing
focus-out would have shown up in the event stream immediately".

**Hover.** A single `input_move` over a label produced no hover enter the
agent could see; a hover leave came later. It couldn't tell whether hover
happened late or not at all. Its request: report which item got hover enter
or leave.

**Goals:**
- Where focus is, to the deepest object, in the replies that already talk
  about focus.
- Focus changes as events, with the reason, so a missing one shows.
- After a pointer action, which items the pointer is now over that react to
  hover, and which it left.

**Non-goals:**
- Changing focus (`object_invoke` on `setFocus` already does it).
- Hover on plain widgets: they all get enter and leave, and the delivery
  report and `object_at` already say what is under the pointer.

## Design

### The focus chain

Focus is followed from the focus window down, each step saying how:

```
Focus: @0x... QLineEdit#freeTextEdit (in @0x... QGraphicsProxyWidget, the scene's focus item, in @0x... MapView, the window's focus widget)
```

- **Widgets:** the window's focus widget; if it is a `QGraphicsView`, its
  scene's focus item; if that is a proxy, the embedded widget's own focus
  widget; and on, through views in proxies.
- **Qt Quick:** the window's active focus item, as now (it is already the
  deepest).
- **Items that aren't QObjects** appear as their stand-ins (0052).

`app_info` keeps `focusObject` as Qt reports it, and adds `focus`: the chain
from the deepest object up, each with its description and how it holds
focus. The input tools' "Focus:" line names the deepest, with the chain in
brackets when it is longer than one.

A new hook, `GuiIntegration::focusChain()`, gives each toolkit's steps.

### The `focus` event source

`installStandardTools()` adds a source called `focus`. Each change is an
event:

```
focus: @0x... QLineEdit#freeTextEdit (MouseFocusReason), from @0x... QLineEdit#search
```

with `data` holding the new and old focus chains and the reason
(`MouseFocusReason`, `TabFocusReason`, `ActiveWindowFocusReason`, ...). A
scene's focus item changing is an event too, with the reason Qt gives it.
Focus leaving the application (the window losing activation) is an event,
so "the editor never got a focus-out" shows as one that is missing.

### Hover in the pointer tools' replies

`input_move`, `input_click`, `input_drag` and `input_scroll` compare, before
and after, the objects under the pointer that react to hover: Graphics View
items that accept hover events, and Qt Quick items that accept hover or have
a hover handler. The reply adds a line when it changed:

```
Hover: entered @0x... BoatLabel; left @0x... Boat
```

measured after the settle time, so it says what the application has done,
not what was sent. A new hook, `GuiIntegration::hoverAt()`, gives what
reacts to hover at a point.

### What the agent reads

- The `focus` source's name is in `event_read`'s and `event_wait`'s
  `sources`: a few bytes of the tool list, which is at 23,096 of its 23,100
  bytes, so a few words go elsewhere.
- tools.md: the focus chain, the `focus` events, and the hover line.

### Tests

- A proxied line edit in a scene: `app_info`'s `focus` and the input reply
  name it, through the proxy and the view; clicking another gives a `focus`
  event with `MouseFocusReason` and both chains.
- Focus leaving with the window's activation is an event.
- Moving over an item that accepts hover says "entered"; moving off,
  "left"; in a Qt Quick window, an item with a `HoverHandler`.

## Decisions as proposed

1. **Where the focus chain is reported.** Settled; see below.
2. **Focus changes.** Settled; see below.
3. **Hover.** Settled; see below.
4. **Room in the tool list.** Settled; see below.

The options as proposed, with the recommendation first:

1. **Where the focus chain is reported:** in `app_info` (`focus`) and the
   input tools' "Focus:" line, which already talk about focus.
   *Alternative:* a tool of its own, `focus_info` (the agent's own
   suggestion, because a field in `app_info` is easy to miss; but it costs
   about 300 bytes of a tool list at its budget, and the input replies,
   which the agent reads after every action, would still say "the view").
2. **Focus changes:** a `focus` event source, always on. *Alternatives:*
   only while asked for (one more thing to remember to switch on, and the
   missing focus-out happens before the agent thinks of it); or focus
   changes in the `log` source (mixes Sonde's observations with the
   application's own messages).
3. **Hover:** a line in the pointer tools' replies, measured after the
   settle time. *Alternatives:* hover changes as events too (more noise in
   the stream; a reply already follows each move); or a `path` argument on
   `input_move` (the agent's workaround, not what it asked for, and bytes
   in the tool list).
4. **Room in the tool list:** cut a few words in other descriptions, as
   for 0048 and 0049. *Alternative:* raise the budget by 50 bytes.

## Decisions

All four settled as recommended (2026-12-05).

1. **Where the focus chain is reported:** in `app_info` (`focus`) and the
   input tools' "Focus:" line.
2. **Focus changes:** a `focus` event source, always on.
3. **Hover:** a line in the pointer tools' replies, measured after the
   settle time.
4. **Room in the tool list:** cut a few words in other descriptions.

## Implementation notes

Implemented in "Follow focus to where it is, and say what hover entered"
(2026-12-05).

- **The hooks** are `GuiIntegration::focusBelow()`, one step down from an
  object with focus, and `GuiIntegration::hoverAt()`, rather than the one
  `focusChain()` hook proposed: `Gui::focusChain()` starts at Qt's focus
  object and asks the integrations for each step, at most eight, so a view
  in a proxy in a view is followed without any toolkit knowing about the
  others.
- **The "Focus:" line** is in the keyboard tools' replies (`input_keys`,
  `input_text`), the input replies that had one; the pointer tools' replies
  say what was clicked and where the event went.
- **A scene's focus item** changing is heard through
  `QGraphicsScene::focusItemChanged`, connected once per scene by an event
  filter that sees each scene's first event. Its reason is the one Qt gives.
- **A proxied widget accepts hover**, so clicking or moving onto one says
  the pointer entered its proxy. That is what the application sees, so it
  stays.
- **The tool list:** the `focus` source's name in `event_read` and
  `event_wait` was paid for by two shorter filter descriptions ("Text in the
  message or category.", "Most events to return.").

## Alternatives considered

- **`object_inspect` on the window, showing focus.** The agent asks for
  focus without knowing which window or object to ask about.

## References

- The Graphics View report and its follow-up answers (private,
  2026-12-04): "what hindered", item 1; follow-up questions 2 and 7.
