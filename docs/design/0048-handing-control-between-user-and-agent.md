# 0048: Handing control between user and agent

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Take turns with the user through a panel in the window" (2026-12-04) |
| **Created** | 2026-12-04 |
| **Updated** | 2026-12-04 |
| **Updated by** | [0084](0084-a-take-back-button-out-of-the-way.md) (the Take back button), [0171](0171-the-hand-over-panel-and-the-keyboard.md) (activating the window on a press) |
| **Related** | [0047](0047-inactive-windows-stall-size-and-the-cli-over-a-socket.md) (inactive windows), [0034](0034-instruments.md) (instruments) |

## Summary

When an agent and its user work in the same running application, they take
turns: the user sets something up, the agent tries it, the user looks. Today
they have to invent how to say "your turn". This design adds a small
**hand-over panel** that Sonde shows inside the application's window: a
light that says who has control, the agent's latest message, a box for the
user's reply, and one button to pass control. The agent shows and updates it
with one new tool, `app_handover`, and waits for the user with `event_wait`
on a new `handover` source. While the user has control, the input tools
refuse, so the agent can't act behind the user's back.

## Motivation

**What happened.** A user and an agent debugged a Graphics View application
together (2026-12-04). Focus behaved as in real use only while the
application's window was active, so the application had to stay in front,
and the agent's terminal, with everything it said, was hidden behind it.
They agreed a protocol of their own: the user pressed the application's
"play" button to say "your turn", and the agent typed "done" into one of the
application's text boxes when it had finished. It worked, but it used the
application's own controls, which the agent then had to avoid disturbing,
and the user saw nothing of what the agent was doing until it said "done".

**Anyone using an agent on an interactive bug meets this.** A bug that
needs a person's input (a drag, a gesture, a sequence the agent can't
know), or a check only a person can make ("does this look right?"), means
taking turns, in the application, with the agent's own window out of sight.

**Goals:**
- A standard way to pass control both ways, the same in every application,
  with nothing for the application to add.
- The user sees what the agent is doing and saying, inside the application.
- Handing control to the agent makes the application's window active, as a
  person's click does, so focus behaves as in real use.
- The agent doesn't act while the user has control.

**Non-goals:**
- Chat. The panel shows the agent's latest message and takes one reply; the
  conversation stays in the agent's own window.
- Several agents, or several users, at once.

## Design

### The panel

A small panel, about 300 × 90 logical pixels, drawn over a corner of the
application's window (bottom right by default):

- **A light:** green while the agent has control ("Agent working"), red
  while the user has control ("Your turn"), amber while the agent waits for
  an answer ("Question").
- **The agent's message:** its latest status or question, up to a few
  lines, wrapped, with the time it was set.
- **A text box** for the user's reply, optional.
- **One button:** "Hand to agent" when the user has control, "Take back"
  when the agent has it.

The user can drag it to another corner, and fold it to the light alone.
Sonde draws it as part of the window: a child widget in a Qt Widgets
window, an item above the content in a Qt Quick window. Clicking it is a
click in the application's window, so handing control to the agent leaves
that window active. The application adds nothing; the Widgets and Quick
integrations each provide their kind.

### The tool: `app_handover`

```
app_handover {"to": "user", "message": "Fixed the caret. Type in the editor and tell me if it blinks.", "window": "..."}
```

- `to`: `"user"` passes control to the user with a message (red, or amber
  with `question: true`); `"agent"` tells the user the agent is working
  (green), with a status message; `"close"` removes the panel.
- `message`: what the panel shows.
- `question`: with `to: "user"`, the message is a question (amber).
- `corner`: where the panel sits: `"bottomRight"` (default), `"bottomLeft"`,
  `"topRight"` or `"topLeft"`.
- `window`: where to show it; the default window as for the other tools.

The reply says who has control and, if the user has already answered,
what they typed.

### The `handover` event source

Each press of the panel's button is an event: `{"to": "agent", "reply":
"done, it blinks"}` or `{"to": "user"}` (the user took control back). The
agent waits for its turn with `event_wait {"sources": ["handover"]}` and a
long enough `timeoutMs`.

### Input waits its turn

While the panel says the user has control, the input tools (`input_*`,
`object_invoke`, `object_set`) refuse, with: "The user has control (the
hand-over panel). Wait for your turn with event_wait on source
'handover'." Reading tools work as always. Without a panel, nothing
changes.

### Out of the way of the tools

The panel is Sonde's, not the application's: `object_tree`, `object_at`,
`state_snapshot`, the layout tools and the recorder leave it out. It is in
screenshots, because the user sees it. A click the agent sends to a point
under the panel goes to the panel, and the delivery report says so; the
agent can move it with `app_handover`'s `corner`.

### Guides

- tools.md: a section "Taking turns with the user".
- The agent instructions template: one sentence, "When I need to act in the
  application myself, use app_handover to give me control, and wait for it
  back."
- The changelog.

### Tests

- The panel appears in a Widgets window and in a Quick window, with the
  message, the light's state and the right button.
- Pressing the button gives a `handover` event with the reply, and
  activates the window.
- Input tools refuse while the user has control, and work after the hand
  back; reading tools always work.
- The panel isn't in `object_tree`, `object_at` or a snapshot.

## Implementation notes

- **The tool is smaller than designed,** to fit the budget: it cost about
  500 bytes, not 250, with the `handover` source's name in the event tools.
  `question` is a value of `to` (`"question"`), not an argument of its own,
  and there is no `corner` argument: the user drags the panel, and it stays
  in the corner they leave it in. `input_drag`, `state_wait` and
  `event_wait` say the same in fewer words, so the list is 23,096 bytes,
  within the 23,100 decided.
- **Held tools:** besides the input tools, `object_set` and
  `object_invoke`, also `qml_eval` (it can assign) and `window_resize`. The
  server refuses them in one place, where a call starts, so a tool needs
  nothing of its own (`ServerPrivate::holdTools()`).
- **The hook:** `GuiIntegration::createHandoverPanel(window, state)` gets
  the state as a QObject with properties, so an integration of the
  application's own can draw a panel without Sonde's private headers.
- **Qt Quick:** the panel is plain Qt Quick (no Controls, which the
  application may not have), made with the window's QML engine, or one of
  its own for a window made in C++.
- **Left out:** the object tree drops the panel wherever it walks children;
  Widgets hit-testing makes the panel transparent for the one `childAt()`;
  Quick hit-testing skips it; the recorder ignores the user's clicks on it
  and keys while it has focus.

## Decisions as proposed

1. **Where the panel lives.** Settled; see below.
2. **How the agent drives it.** Settled; see below.
3. **Input while the user has control.** Settled; see below.
4. **The panel in screenshots.** Settled; see below.
5. **The user's reply.** Settled; see below.

The options as proposed, with the recommendation first:

1. **Where the panel lives:** inside the application's window, drawn by
   the Widgets and Quick integrations. *Alternatives:* a window of its own
   (an instrument, 0034): it would take activation from the application's
   window when clicked, which is the problem we are solving, and it needs
   Sonde::Quick; or a component the application adds itself (a QML item and
   a widget in Sonde's API): more work for every application, and the agent
   can't add it when it needs it.
2. **How the agent drives it:** one new tool, `app_handover`, and a
   `handover` event source. The tool costs about 250 bytes of the tool
   list, which is at its 22,800-byte budget, so the budget goes up to
   23,100. *Alternatives:* no tool, with the agent setting the panel's
   properties through `object_set` (no budget, but the agent has to know
   the panel's name and properties from the guides, and Sonde would have to
   create the panel some other way); or cut 250 bytes from other
   descriptions instead of raising the budget.
3. **Input while the user has control:** refused. *Alternative:* allowed,
   with a note in the reply (the agent may still click by mistake while the
   user is typing, which is what the panel is there to prevent).
4. **The panel in screenshots:** shown, as the user sees it.
   *Alternative:* hidden for the grab (an image of the application alone,
   but hiding and showing it makes the window flicker for the user).
5. **The user's reply:** one optional text box, sent with the hand-back.
   *Alternative:* the button only, and replies go through the agent's own
   window (simpler, but the user would have to switch to it, which is what
   the panel is there to avoid).

## Decisions

All five settled as recommended (2026-12-04).

1. **Where the panel lives:** inside the application's window, drawn by the
   Widgets and Quick integrations.
2. **How the agent drives it:** one new tool, `app_handover`, and a
   `handover` event source; the tool-list budget goes up to 23,100 bytes.
3. **Input while the user has control:** refused.
4. **The panel in screenshots:** shown, as the user sees it.
5. **The user's reply:** one optional text box, sent with the hand-back.

## Alternatives considered

- **Leave it to agents and users.** It works, as the field report shows,
  but each pair invents a protocol, borrows the application's own controls
  and sees nothing of the agent while it works.
- **A keyboard shortcut to hand over.** Nothing to see, nothing to read the
  agent's message in, and it may clash with the application's shortcuts.

## References

- The Graphics View report (private, 2026-12-04), and the user's own
  account of how they took turns.
