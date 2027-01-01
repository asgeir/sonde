# 0049: Show me: recording the user's turn

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Record the user's turn when the agent asks to be shown" (2026-12-04) |
| **Created** | 2026-12-04 |
| **Updated** | 2026-12-04 |
| **Related** | [0048](0048-handing-control-between-user-and-agent.md) (the hand-over panel), [0035](0035-repro-scripts.md) (repro scripts and `sonde record`) |

## Summary

When an agent hands control to the user, it is often to be shown something:
"show me how you get the wrong total". This design lets the agent ask for
exactly that. `app_handover {"to": "show"}` hands control to the user as
`"user"` does, and records what they do with the recorder `sonde record`
uses. The panel says it is recording. When the user hands control back, the
`handover` event carries the steps, each a tool call with its arguments,
which the agent can run to reproduce what it was shown, and keep as a repro
script.

## Motivation

**Being shown beats being told.** A user describing a bug in words leaves
out the step that matters: which field had focus, the double-click, the
order of two clicks. The recorder writes down what actually reached the
application, in the form the agent's own tools take.

**Today it needs a terminal.** The recorder is reached through `sonde
record`, run by a person in a terminal, who presses Enter when done. An
agent working with a user in the application has no way to start it, and
the user would have to leave the application to stop it, which the
hand-over panel is there to avoid.

**The pieces exist.** The recorder already leaves out the input tools' own
events, windows Sonde opened, passwords, and, since 0048, the user's use of
the panel. The panel already marks the user's turn and its end.

**Goals:**
- The agent asks to be shown, and gets what the user did as steps it can
  run.
- The user always knows they are being recorded.

**Non-goals:**
- Writing the steps as a script file in the application: the agent writes
  the file if it wants one, and `sonde record` stays as it is.
- Recording sound, video or screenshots.

## Design

### Asking to be shown

`to` gets a new value, `"show"`:

```
app_handover {"to": "show", "message": "Show me how you get the wrong total"}
```

It hands control to the user, as `"user"` does, and starts the recorder on
the application as it is (as `sonde record --no-restart` does, so no
`start()`). The reply says the user's turn is being recorded.

### The panel says so

While recording, the panel's light is red with a white dot, its heading is
"Show me (recording)", and under the message it says: "Your clicks, keys
and typing are recorded for the agent. Passwords aren't." The user can
still take the turn back without showing anything: the recording is then
thrown away.

### The steps come back in the event

When the user presses "Hand to agent", the recorder stops, and the
`handover` event has the steps in its data, as `sonde/recordStop` returns
them: `{"to": "agent", "reply": "...", "steps": [{"call": "input_click",
"args": {"object": "#applyCoupon"}}, ...], "loggedAfterLastStep": [...]}`. Its
message lists them one per line, the way the script would:

```
The user handed control to the agent, and showed you 3 steps:
  input_text({ object: "#couponEdit", text: "SAVE10" })
  input_click({ object: "#applyCoupon" })
  input_click({ object: "#placeOrder" })
```

The agent can call the same tools to reproduce it, or write them into a
repro script with a check, and run it with `sonde run`.

### Limits

- At most 200 steps in the event; a longer recording keeps the first 200,
  and the message says how many were left out.
- One recording at a time: `"show"` is refused while `sonde record` is
  recording, and `sonde record` is refused while a turn is being recorded,
  each saying why.

### What stays

- `sonde record` and the `sonde/record*` methods don't change.
- The steps are the recorder's, with the same names for objects, waits and
  pauses as `sonde record` writes.

### Guides

- tools.md, "Taking turns with the user": "Show me".
- repro-scripts.md: recording through the panel, beside `sonde record`.
- The changelog.

### Tests

- `"show"`: the panel shows the recording state; clicks and typing in the
  form, done as a person would (spontaneous events), come back as steps in
  the event, and the message lists them.
- Taking the turn back throws the recording away.
- `"show"` while `sonde record` records is refused, and the other way round.
- The tool list stays within its budget.

## Implementation notes

- **The heading says whose turn it is** since "Tell the application when its user hands
  back, and other rough edges from Mote" (2027-01-01): "Your turn", as without a
  recording, not "Show me (recording)". Mote's maintainer, using a copy of this panel,
  found a title that always said "(recording)" confusing; the red light and the line under
  the message already say that it records.

- **Taking the turn back, decision 4:** during the user's turn the user
  already has control, so there is nothing to take back with the panel's
  one button. A second button, "Hand back without it", shown only while
  recording, ends the turn and throws the recording away; the event says
  the user chose not to share it. Closing the panel, or its window, throws
  it away too.
- **The lines in the message** are each step's tool and its arguments as
  compact JSON, `input_click({"object":"#edit"})`, with a comment line for
  a pause of a second or more. The steps themselves, with `waitFor`,
  `pauseMs` and notes, are in the event's data, with the log lines after
  the last step.
- **The recorder** is the same object `sonde/recordStart` uses; it knows
  who started it, so each side says why it is busy.
- **The tool list** stays within 23,100 bytes: `"show"` and a few words in
  the description cost about 30 bytes, and `event_read` and `ui_open` say
  the same in fewer words.
- **A test that raced:** `TheToolsInputIsLeftOut` failed about one run in
  twenty. Its person stamped events from 1,000 ms, and the input tools'
  own clock, counting from the first tool call in the test program, could
  be just below that, so Qt took the person's click as a double-click after
  the tool's. The person now stamps from far above it, as a real mouse
  does.

## Decisions as proposed

1. **How the agent asks.** Settled; see below.
2. **Where the steps go.** Settled; see below.
3. **Telling the user.** Settled; see below.
4. **Taking the turn back.** Settled; see below.
5. **The step limit.** Settled; see below.

The options as proposed, with the recommendation first:

1. **How the agent asks:** a new value of `to`, `"show"`. *Alternative:* a
   `record` argument, which says more but costs more of the tool list (at
   23,096 of its 23,100 bytes, so a few words go elsewhere either way).
2. **Where the steps go:** in the `handover` event, as the recorder's
   steps, listed one per line in the message. *Alternatives:* a script
   file written by the application (the script writer is in the `sonde`
   command, so it would move or be copied into the library); or a new tool
   to fetch the steps (costs bytes, and one more call).
3. **Telling the user:** the panel's heading and a line under the message,
   for the whole turn. *Alternative:* say it only when the turn starts
   (easy to forget during a long turn).
4. **Taking the turn back:** throws the recording away. *Alternative:* send
   what was recorded anyway (the user took it back, perhaps because they
   didn't want to show it).
5. **The step limit:** 200 in the event, the rest left out with a note.
   *Alternative:* no limit (a long session could make one event very
   large).

## Decisions

All five settled as recommended (2026-12-04).

1. **How the agent asks:** a new value of `to`, `"show"`.
2. **Where the steps go:** in the `handover` event, as the recorder's
   steps, listed one per line in the message.
3. **Telling the user:** the panel's heading and a line under the message,
   for the whole turn.
4. **Taking the turn back:** throws the recording away.
5. **The step limit:** 200 in the event, the rest left out with a note.

## Alternatives considered

- **Record every user turn.** Simpler for the agent, but users would be
  recorded when nobody asked to be shown anything.
- **Start `sonde record` from the agent's shell.** Possible today, but it
  restarts the application, or records until Enter is pressed in a
  terminal the user may not see.

## References

- The user's suggestion (2026-12-04), after design 0048.
