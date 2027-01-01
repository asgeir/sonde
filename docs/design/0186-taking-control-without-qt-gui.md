# 0186: Taking control without Qt GUI

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2027-01-01 |
| **Updated** | 2027-01-01 |
| **Implemented in** | "Let the user take control without Qt GUI (0186)" (2027-01-01) |
| **Updates** | [0183](0183-recording-a-surface.md) (turns without Qt GUI) |
| **Related** | [0048](0048-handing-control-between-user-and-agent.md) (the hand-over panel), [0084](0084-a-take-back-button-out-of-the-way.md) (the Take back button), [0049](0049-show-me-recording-the-users-turn.md) (show me) |

## Summary

An application without Qt GUI shows the turns in its own UI (0183). Its user can hand
control back to the agent with `ThreadPort::handBack()`, but can't take control during the
agent's turn, as the Qt panel's "Take back" lets them. `ThreadPort::takeControl()` starts
the user's turn from the application, with the same event and refusals as the Qt panel's
button.

## Motivation

From Mote's rough edges (2027-01-01 here): checking its hand-over in its roguelike, Mote's
maintainer handed back before reading the agent's message, then wanted their turn again,
and there was no way: the agent's turn showed only "Agent working". In a Qt application
the panel's "Take back" does it (0048), so the user can stop an agent that is doing the
wrong thing, or finish what they were showing. 0183 gave an application without Qt GUI
everything of the panel but this.

## Prior art

### The MCP specification

- [Cancellation](https://modelcontextprotocol.io/specification/2026-07-28/basic/utilities/cancellation)
  in the current specification: the client cancels a request it made; a server may send
  `notifications/cancelled` only to end a `subscriptions/listen` stream. *Not suitable:*
  the user here acts in the application, not in the client, and no request is cancelled;
  the agent's next acting call is refused, as in a Qt application.
- [Elicitation](https://modelcontextprotocol.io/specification/2026-07-28/client/elicitation):
  the server asks the user through the client. *Not suitable,* as 0048 and 0183 found: the
  user is in the application.
- [The SEP survey](../research/mcp-seps-2026-12.md): Tasks (SEP-2663) and Events are
  watched for the `handover` event's delivery (0048); nothing lets a server say that the
  user took over. *Nothing to use;* the `handover` event says it, as now.

### In Sonde

- The Qt panel's "Take back" (0048, moved to the heading row by 0084): the user's turn
  starts, unrecorded; the `handover` event says "The user took control back", with `to:
  "user"`; acting tools are refused, saying "they took it back at 14:05 with the
  hand-over panel's button". A press of a button whose meaning changed less than half a
  second ago is ignored (0084). *Used:* the same, from the application.

## Decisions

### D1. How the application gives its user control

- **A (recommended): `bool ThreadPort::takeControl()`,** on the loop's thread, the
  counterpart of `handBack()`: the user's turn starts, not recorded, and it returns whether
  it did. Named for what the user does, as Mote proposed, and it reads right at a button's
  handler.
- B: `takeBack()`, the Qt button's label. Shorter, but "take back" what, in code that
  doesn't show the panel.
- C: A, with a note for the agent, `takeControl(const std::string &note)`, as `handBack()`
  takes a reply. The Qt button has none; a default argument can be added later without
  breaking anything, if an application wants one.

*Decided (2027-01-01):* A, as recommended.

### D2. When the user can take control

- **A (recommended): whenever the agent has the turn and the application shows turns**
  (it has set a handover function), before the first `app_handover` and after `close` too.
  The application decides when to show its button; Sonde refuses only what can't be: the
  user's turn already, or no turns shown. It returns false then.
- B: only between an `app_handover` and its `close`, as the Qt panel shows its button only
  while it is up. Sonde would track whether the application shows the panel, which it
  doesn't know, and refuse a call the application made on purpose.

*Decided (2027-01-01):* A, as recommended.

### D3. A press that comes too soon

- **A (recommended): ignored within half a second of the user's hand-back,** returning
  false, as the Qt panel's buttons are (0084): an application that puts "Take control"
  where "Hand back" was, as the Qt panel first did, would otherwise take back on a double
  click of "Hand back". Mote's panel shows "Hand back" only in the user's turn, at the
  bottom, where its button would likely go. The application could keep the time of its own
  `handBack()` call, but every application with one button would have to; in Sonde it is
  written once, beside the hand-back.
- B: no guard: the application's buttons are its own. Simpler, and testable without
  waiting, but every application with one button repeats 0084's bug.

*Decided (2027-01-01):* A, as recommended.

### D4. Whether the handover function hears of it

- **A (recommended): yes, with the user's turn** (`userHasControl`, no message), as at
  each change of turn: the application draws the turns in one place, the function, and
  the guide says so.
- B: no: the application called it, so it knows. But it then draws the user's turn in
  two places, and a turn taken on another thread's button would be drawn late or not at
  all.

*Decided (2027-01-01):* A, as recommended.

## Design

Assuming the recommendations.

```cpp
// The UI's "Take control" button, on the loop's thread:
if (!loop.takeControl())
    ui.flash();   // the user has the turn already, no turns are shown, or it came too soon
```

`ThreadPort::takeControl()` runs on the port's thread. If the application shows turns,
the agent has the turn, and the user didn't hand back less than half a second ago, the
user's turn starts, not recorded, and it returns true. Then, as with the Qt panel's "Take
back":

- the `handover` event says "The user took control back", with `to: "user"` and an empty
  reply;
- acting tools are refused: "The user has control: they took it back at 14:05 in the
  application. ...";
- in the next pump, the handover function is called with the user's turn
  (`userHasControl: true`, no message), as at each change of turn;
- `handBack()` ends the turn as after `app_handover`.

An `app_handover` the agent calls meanwhile is refused, as during any user turn.
`without-qt.md` gets the button beside "Hand back" in its example, and the paragraph
on turns says that the user can take control.

### Tests

An embedded test, with a port that shows turns:

- before any `app_handover`, `takeControl()` returns true; the function is called with
  the user's turn; `input_click` is refused saying they took it back; the event says "The
  user took control back";
- a second `takeControl()` returns false; `handBack()` ends the turn;
- `takeControl()` right after that returns false, and half a second later true;
- with no handover function, it returns false.

## Alternatives considered

The options under each decision.

## Implementation notes

"Let the user take control without Qt GUI (0186)" (2027-01-01):

- The guard starts when the application calls `handBack()`, on its thread, not when the
  server has handled the hand-back: that is when the user pressed. A `takeControl()` before
  the server has handled it is refused as in the user's turn. The time is forgotten when
  another port starts showing turns, so its user isn't refused for the last one's hand-back.
- `takeControl()` returns false, too, where Qt GUI shows the turns with its own panel, as
  no turns of the port's are shown then.
- The embedded test shows that a second press right after `handBack()` is refused, and a
  press half a second later taken; but the first is refused by the hand-back still on its
  way as much as by the guard. A test of the guard alone needs it to be set shorter or
  longer, as the Qt panel's tests do, which the public API of `Sonde::Embedded` has no way
  to; none was added.
- The `handover` event's schema without Qt GUI gains `to: "user"`.
- `PortHandover` gains `tookControl`, set in the turn a `takeControl()` starts, beside D4's
  user's turn with no message. Mote's session, reviewing a "Take control" button for its
  panel, found that a panel could otherwise say "You took control back", as the Qt panel
  does, only by remembering the click itself. Added before release, as a field at the end
  with a default, it keeps aggregate and designated initialisers compiling.

## Open questions

- None.

## References

- Mote's rough edges, 2026-12-31: "an application that draws its own window can't let its
  user take control".
