# 0131: What an input logged

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-18 |
| **Updated** | 2026-12-18 |
| **Implemented in** | "Say what an input logged in its reply (0131)" (2026-12-18) |
| **Updated by** | [0149](0149-smaller-stall-replies.md) (a stall in one line), [0151](0151-who-closed-that-window.md) (window events in the reply), [0189](0189-a-stall-in-the-reply-of-the-input-that-caused-it.md) (a stall whose event comes after the reply) |
| **Updates** | [0130](0130-what-an-input-changed.md) (what an input's reply says), [0005](0005-events.md) (events) |
| **Related** | [0099](0099-what-input-did.md) (what input did), [0110](0110-a-calls-log-before-its-reply.md) (a call's log before its reply), [rough edges](../rough-edges.md#open) (2026-12-18) |

## Summary

Since 0130, an input's reply says what it changed in its window. An input whose only
effect is a log line, such as acme-orders' Place order, says "Nothing changed in the
window.", the same as a click that something swallowed. This design adds the events the
input caused to its reply: the application's log lines, and Sonde's other events, such as
a freeze or a watched signal, with a count and where `event_read` finds the rest.

## Motivation

- **The rough edge of 2026-12-18** ([rough edges](../rough-edges.md#open)): rerunning the
  invisible-overlay walkthrough after 0130, the click that placed an order and the click
  the toast swallowed both said "Nothing changed in the window." The delivery lines tell
  them apart, and the walkthrough's `event_wait` shows the order, but an agent that reads
  "nothing changed" may conclude the click did nothing and stop.
- **The log is often the effect.** An action that talks to a server, writes a file or
  starts work on another thread changes nothing on screen at once; what it logs says it
  ran. The walkthrough uses the log as its test oracle, as the guide advises.
- **The agent has to ask today:** `event_read {"limit": 0}` before the input for
  `lastSequence`, then `event_read` or `event_wait` after it, two calls more per input.
  0110 made sure a call's log is in the buffer by the time its reply arrives, so the
  reply can read it itself.
- **A freeze during the input** goes to the `stalls` source, and today the reply doesn't
  say so: the agent finds it only if it reads the events.

## Prior art

### The MCP specification

Checked on 2026-12-18:

- **Logging** ([2026-07-28/server/utilities/logging](https://modelcontextprotocol.io/specification/2026-07-28/server/utilities/logging)):
  deprecated by [SEP-2577](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2577)
  (merged 2026-05-15); "New implementations SHOULD NOT adopt it". Sonde sends log
  notifications only to older clients (0073), and clients rarely put them in front of the
  model. *Not suitable:* the point is that the agent reads the events with the reply.
- **The Events extension** ([SEP-3415](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/3415),
  merged 2026-11-19, Beta): typed events with a cursor, by poll, push or webhook. Sonde
  offers it (0073). *Not suitable* for this: a subscription delivers events apart from the
  call that caused them. *Used:* the cursor idea, as `event_read`'s `sinceSequence`, which
  the reply names.
- **Tool results** (2026-07-28/server/tools): nothing on a result reporting side effects,
  as 0130 found. *Nothing to use.*

### Other prior art

- **Playwright MCP** (`microsoft/playwright`, `packages/playwright-core/src/tools/backend/`,
  read 2026-12-18): each action's reply has the page's console counts, "Console: 2 errors,
  1 warnings" (`renderTabMarkdown()` in `response.ts`), and "New console entries:" with a
  link to a file that holds them. *Used:* counts in the reply and a pointer to the rest.
  *Not used:* the file, which needs a workspace both sides share (as in 0130); `event_read`
  is the pointer.
- **0130's change block:** ranked, ten lines, a count in the structured content, "(N more:
  state_diff ...)". *Used* as the model for the form, so the two blocks read alike.

## Decisions

### D1. Which events the reply gives

- **A (recommended): every source's events from the input,** except `focus`, which the
  reply already gives as its focus line: the log, `stalls`, watched signals, and an
  application's own sources. A freeze during the input matters as much as a log line.
- B: the log only. Simpler to describe, but a freeze or a watched signal the input caused
  goes unmentioned.
- C: warnings and errors only, of any source. Short, but "Order placed" is info, and it is
  the line the rough edge needs.

*Decided (2026-12-18):* A, as recommended.

### D2. What the reply shows of them

- **A (recommended): up to five events, warnings and errors first, then in order,** one
  line each as `event_read` prints them, in a "Logged:" block after "Changed:", with "(N
  more: event_read {"sinceSequence": S})" when there are more. The structured content
  gets `logged`, the count, and `sinceSequence`, the buffer's sequence before the input:
  0130's lesson, no list repeated in JSON.
- B: counts only, by level, as Playwright does ("Logged: 1 info"), and the pointer.
  Shortest, but the line itself is usually the answer, and the agent would need another
  call for it.
- C: up to ten, as for changes. Log lines are longer than change lines, and five is enough
  to see what happened.

*Decided (2026-12-18):* A, as recommended.

### D3. An application that logs all the time

An application may log steadily, a frame counter or a poll every 100 ms, and every reply
would then list those lines. None of Sonde's examples does (stream-player wrote nothing in
a second, measured 2026-12-18), but real applications do.

- **A (recommended): a category that also logged in the second before the input is counted,
  not listed:** "(and 12 from categories that were logging before: decoder.stats)". What
  is new with the input stays in front; nothing is hidden, as the count and `event_read`
  give it.
- B: list them like the others. Simple, but a steady category can fill all five lines.
- C: an argument naming categories to leave out. Precise, but a new argument on eight tools
  costs the tool list (0130, D1), and the agent must first see the noise to name it.

*Decided (2026-12-18):* A, as recommended.

### D4. Which tools, and which threads

- **A (recommended): the tools 0130 covers,** the input tools, `object_invoke` and
  `object_set`, with the same rule for objects of other threads: nothing is added to a
  call answered from another thread, whose reply is as before.
- B: also `object_invoke` on objects of other threads. Their log lines are in the buffer
  too, but the call answers from the object's thread, at a time the settle doesn't cover;
  a later change if wanted.

*Decided (2026-12-18):* A, as recommended.

## Design

Assuming the recommendations:

1. **Before the input** is delivered, the tool notes the buffer's `lastSequence()`. The
   input tools get the server from `installInputTools()`; `object_invoke` and `object_set`
   have it already.
2. **After the settle time** (where 0130 compares the window), it reads the events after
   that sequence, leaves out `focus`, and finds which categories logged in the second
   before the input.
3. **The reply** gets a "Logged:" block after "Changed:" (or after "Nothing changed in the
   window."): up to five lines, warnings and errors first, "(and N from categories that
   were logging before: ...)", and "(N more: event_read {"sinceSequence": S})". With no
   events, nothing is added. The structured content gets `logged` and `sinceSequence`;
   `sonde` leaves them out when the message has the block, as it does `changes`.
4. **The guide** says the reply gives what the input logged; the walkthrough's step 2 can
   then say the click worked from its own reply.

## Alternatives considered

- **Waiting for events after the settle time** (as `event_wait` does): an input's reply
  can't know what it waits for. `event_wait` with the reply's `sinceSequence` does it.
- **Attributing events to the input** by thread or by call stack: Qt doesn't record which
  input caused a log line; events in the input's time window, with the steady categories
  set apart (D3), are the honest approximation.

## Open questions

- Whether the second before the input (D3) is the right window. The implementation can
  measure it on an application that logs steadily, such as one made to for the test.

## References

- `src/core/events.cpp` (`EventBuffer`, `lastSequence()`), `src/core/statetools.cpp`
  (`InputChanges`), `src/gui/inputtools.cpp` (`finishWhenStill()`)
- Playwright: `packages/playwright-core/src/tools/backend/response.ts`, `tab.ts`, in
  `microsoft/playwright` (Apache-2.0)
- [invisible-overlay.md](../examples/invisible-overlay.md), [rough edges](../rough-edges.md)

## Implementation notes

"Say what an input logged in its reply (0131)" (2026-12-18):

- **"Logging before" needed a count, not one event (D3).** With any event in the second
  before counting, the invisible-overlay walkthrough's Apply click reported its
  "Coupon applied" line only as "(and 1 from categories that were logging before:
  log[acme.order])", because the agent's previous action had logged in the same
  category a moment earlier. A category now counts as logging steadily when it logged
  at least three times in the two seconds before the input (`kSteadyLoggingEvents`,
  `kSteadyLoggingMs`). The open question is answered for now; a poller that logs less
  often than that is listed, and its lines show where it is.
- **A log line shows where it was written, not its data.** The `log` source's data holds
  the full path of the source file, which made each line some 200 characters long. The
  reply gives the file's name and line instead, "(main.cpp:122)"; `event_read` keeps
  the data in full.
- **Recorded where 0130 records.** `InputEvents::record()` takes the call, whose server
  it reaches through the call's private state, so the input tools needed no new
  argument: the server stays out of `installInputTools()`'s signature, unlike the
  design's sketch.
- **A reply with `settleMs: 0` lists no log line from the main thread.** In the
  walkthrough's step 9 the click placed an order during its own release, yet its reply
  said nothing was logged: the log source hands a main thread's line to the buffer
  through a queued call (`post()` in `logeventsource.cpp`, so the message handler never
  re-enters the server), and a reply with no settle time is built before the event loop
  delivers it. Any settle time, the default included, lets it through. Delivering the
  source's queued calls before reading was possible, but would run the server's
  receiver inside the input tool; the guide says to keep a settle time instead.

"Fix what the 1.20.0 review found in input replies" (2026-12-18):

- **A steady category's warnings are listed (D3).** The release review found that D3, as
  built, hid every event of a steady category, warnings and errors too. An application
  that prints uncategorized `qDebug()` lines steadily makes `log[default]` steady, and
  then every uncategorized `qWarning()` an input caused showed only as a count. Only
  events below Warning are counted now; warnings and errors are listed whatever their
  category.

"Leave a stall that was over before an input out of what it logged" (2026-12-19):

- **"Since the input began" by sequence counted a stall from before it.** A `stalls`
  event is added when the block ends, at the stall sampler's next tick, so a freeze that
  ended just before a click was added during it. The unit test that clicks right after
  the fixture builds its form failed this way, the font loading's 295 ms listed first
  under the click. The reply now leaves out a stall that began a tick or more before the
  input and whose `blockedMs` ended before it; a short stall the input caused began
  within a tick of it, and stays. Telling them apart exactly would need the sampler to
  know when the main thread came back, which it learns only at that tick.
