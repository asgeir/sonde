# Rough edges

What we hit while using Sonde on Sonde: something awkward, missing or wrong, found in our
own checks and investigations before a user found it
([AGENTS.md](../AGENTS.md), "Use Sonde on Sonde"). Each is written down when it is hit,
even when there is no time to fix it then, so it gets fixed later.

Add an entry at the top of "Open": the date, what happened, the command or call that
showed it, and a fix if one is clear. When it is fixed, move it to "Fixed" with the
commit's subject. Something that needs a design goes in a design document instead, and
the entry links to it.

Projects that use Sonde keep lists of their own, which are worth reading for entries to
bring here: [Mote](https://github.com/asgeir/mote/blob/main/docs/rough-edges.md), a game
engine in plain C++ with Sonde::Embedded.

## Open

- **2027-01-02: `input_drag`'s drag note comes when the drag did what it was for.** In tour
  run 17, `input_drag {"object": "levelSlider", "toX": 796, "toY": 231.5}` moved the
  slider as asked, and its reply still said "No QDrag started, though the press and 10
  move(s) with the button held reached … Slider_QMLTYPE_1#levelSlider …: whether to start
  one was the application's choice", with `drag: {"started": false, "buttonHeld": true}`.
  A slider is no drag source, so the note is noise there, and the guide read `buttonHeld:
  true` as the button still held after the drag. A fix, which needs a design: give the note
  and `drag` only when the drag changed nothing, or when something under the pointer
  accepts drops; `buttonHeld` stays, as 1.x keeps its fields, with its meaning said in
  [tools.md](guide/tools.md).

- **2027-01-01: a stall that begins while the sampler names a sample is sampled late.**
  Found designing 0190, reading `StackSampler::run()`; not yet seen. The sampler thread
  names each sample before it can take another, so a stall that begins meanwhile is first
  sampled when naming ends. Naming takes tens of milliseconds, so the sample is a little
  late, not missed; but DbgHelp's first names on Windows load PDBs and take seconds, once
  per process, and a short stall then has no samples. A fix, if it is seen: capture on
  the sampler thread and name on another
  ([0190](design/0190-a-stall-soon-after-another-is-sampled.md), D2).

- **2026-12-31: a focus event names its window as the window is now.** In 0179's runs, a
  focus event read later named the window by its title at the time of reading, a
  different document's, not the title when the focus changed, which misled one agent for
  a while. A fix, if it holds: describe the window when the event is recorded, as the
  object is.
  Not reproduced (2027-01-01): the focus source already writes the event's text and its
  `to` and `from` chains when it records the change, after the application has handled
  it, and `event_read` describes nothing again. On the widgets demo, with the focus in
  `nameEdit`, `object_set` of the main window's `windowTitle` to "Other document" and then
  `event_read {"sources":["focus"]}` still named `QMainWindow "Sonde Widgets Demo"`. What
  the agent saw may have been an input reply's focus line, which says where the focus is
  when the reply is written, or a title the application changed while it handled the
  focus change itself, before Sonde recorded it. Open until the transcript shows which.

- **2026-12-19: the skill's "wait with `state_wait`, never with `sleep`" is known and not
  followed.** In the same test, every Sonde run that drove input from outside Sonde
  (xdotool, for real key and drag events) waited with `sleep` between steps, and several
  said so in the interview, quoting the rule. The rule sits in the skill's list
  (SKILL.md, "never with `sleep`"), far from the moment the choice is made, in the middle
  of a shell loop. A fix needs thought: the advice may need to meet the agent where it
  sleeps, such as a line in the instructions on waiting for something driven from
  outside (`state_wait` on the object's property, or `event_wait`), rather than a
  rewording.
  Design 0134's measurement (2026-12-20): the one run that drove the whole bug with
  Sonde's input waited with `state_wait` (4 calls, 5 `sleep`s); the runs that drove with
  xdotool slept as before.
  Design [0179](design/0179-a-wait-as-easy-as-sleep.md) (2026-12-31) proposes a wait that
  needs no condition, `sonde settle`, for the commonest case: 28% of the sleeps in the
  runs with Sonde came between an input and a look. Built in "Wait for the application to
  be still after input from elsewhere (0179)" (2026-12-31); open until 0179's measuring
  runs show whether agents use it.
  Measured (2026-12-31, three runs; 0179's implementation notes): a sleep after an input
  0, 10 and 23 times, against 71 to 214 before, but mostly because the agents sent less
  input from outside. Two of three used `sonde settle`, one in a script after every step;
  of the xdotool inputs sent, most were still followed by a `sleep`, typed between keys
  in one command. Open: the habit is smaller, not gone.

- **2026-12-12: the skill's "before saying a change works" doesn't fire on its own.** In
  the KDE skill-arm rerun, every agent that called a Sonde tool loaded the skill first,
  but the four that never called one didn't load it either, though each said it had read
  the description. Each claimed its fix worked from xdotool and a screenshot, judging a
  visible result (a tab gone, which pane has focus) enough. Each then named a Sonde check
  that would have been stronger. A fix needs thought: the trigger may need to name the
  moment more concretely ("before you claim a fix works, even from a screenshot"), or the
  guidance belongs where the agent reads it when it verifies, such as `CLAUDE.md`'s
  build-and-check section.
  Changed in "Name the screenshot in the skill's trigger (0098)": the trigger now names
  the screenshot and what it misses ([0098](design/0098-checking-through-sonde.md)).
  Whether that is enough is for its four measuring runs. They were run (0098's
  implementation notes): with the new wording, three of four agents loaded the skill and
  checked their fix through Sonde, against none of four before; the fourth again judged
  screenshots enough. Four runs suggest it, not prove it, so it stays open until a field
  test sees it again.
  Since "Say what an input changed in its reply (0130)", every input's reply says what
  it changed, so an agent that drives the application through Sonde sees its fix's
  effect without asking for a check ([0130](design/0130-what-an-input-changed.md)).
  0179's measuring runs (2026-12-31): all three agents loaded the skill before their first
  Sonde call, and the two that fixed the bug checked the fix through Sonde. Their
  `CLAUDE.md` tells them to, as in 0098's runs.

## Fixed

- **2026-12-31: an input's "Changed" list is too long in a large application.** All three
  agents in 0179's runs called it noise: 100 to 120 lines a click or key in a large
  application, of which the first few mattered. They read the reply's first line and skipped
  the rest. A fix needs thought: rank the changes (focus, visibility and the window first,
  then the receiver's own properties) and cut the list shorter, saying how many more.
  Measured on 0179's Kate (2027-01-01): four in five of the changes are sizes and
  positions; design [0199](design/0199-geometry-out-of-an-inputs-changes.md).
  Fixed: the reply counts the objects whose size or position changed rather than listing
  each change, in "Count sizes and positions in an input's reply (0199)" (2027-01-01).

- **2027-01-01: `app_handover` is "Unknown tool" just after `sonde start` says ready.**
  Reported by Mote (a game that draws its own window, on Sonde 1.33.0): `sonde --app
  roguelike start --no-build -- --start dungeon` printed "ready: local socket …", and the
  next command, `sonde call app_handover '{"to": "user", "message": "…"}'`, answered
  "Unknown tool: app_handover"; the same call two seconds later worked. The application
  calls `ThreadPort::setHandover()` on its game-loop thread once the loop starts, after
  the server listens, and the tool exists only from then on, so "ready" comes before it.
  "Unknown tool" reads as if it never will be. Fixes to weigh: a port that is made but
  hasn't yet set its hand-over could say so ("app_handover: the application hasn't set
  up its turns yet (ThreadPort::setHandover); try again in a moment"), or the
  application could declare at the port's creation that it will have turns, so the tool
  is listed from the start and waits for the first pump; `sonde start` waiting for
  tools it can't know of wouldn't help. A change to the port's API or a tool's reply,
  so a design of its own: [0198](design/0198-app-handover-before-the-turns-are-set-up.md).
  Fixed: a call made before the hand-over is set waits up to 5 s for the tool, then
  runs, in "Wait for app_handover before the turns are set up (0198)" (2027-01-01).

- **2027-01-01: with no configuration, `sonde` drives whatever listens on port 8765.**
  Checking a fix on the widgets demo from the worktree, which has no `.sonde/config.json`,
  `build/sonde input_click '{"object": "volumeSlider", "hold": true}'` said "nothing is
  listening at http://127.0.0.1:8765/mcp", and the next command, `build/sonde input_move
  ...`, moved the pointer in a widgets demo another session had just started on the
  default port. On a machine where several agents run applications, the default port is
  anyone's: nothing says whose application answered. A fix: with no URL,
  `SONDE_URL`, `SONDE_LOCAL` or configuration, say in each reply which application
  answered (its executable and pid, from `app_info`), or refuse the default port unless
  `--url` names it; a change to how `sonde` picks its server, so a design of its own:
  [0197](design/0197-naming-the-application-on-the-default-port.md).
  Fixed in "Name the application on the default port (0197)" (2027-01-01): `sonde` names
  the application that answers there on standard error, once a session.

- **2026-12-31: a stack folds the toolkit's frames that hold the cause.** In 0179's
  measuring runs on a KDE application, two agents read focus events with `stacks: true`,
  which named the application's function behind the change, and then attached gdb for
  the frames between: "11 frames in libQt6Widgets" folded the ones that explained the
  change. Folding Qt's frames is right for most questions, but here Qt's own frames were
  the answer. A fix: a way to ask for one event's whole stack, such
  as `event_read` with `stacks: "full"`, named in the folded line ("11 frames in
  libQt6Widgets; `stacks: \"full\"` shows them"). Designed in [0196](design/0196-an-events-whole-stack.md).
  Fixed in "Read an event's whole stack (0196)" (2027-01-01): `"stacks": "full"`, named in the first folded line.

- **2027-01-01: a method returning a `QVariant` shows the variant's debug text.** Checking
  0195 on the widgets demo, `object_invoke {"object": "nameEdit", "method":
  "inputMethodQuery", "args": ["ImSurroundingText", null]}` answered with the string
  `"QVariant(QString, \"Sonde Sonde …\")"`, not the string inside. `invokeWith()` makes
  the return value as `QVariant(m.returnMetaType())`, so a method returning `QVariant` gives a
  variant holding a variant, which `variantToJson()` doesn't unwrap. A fix: unwrap a
  returned `QVariant` once, in `invokeWith()`.
  Fixed in "Show the value inside a returned QVariant" (2027-01-01): `object_invoke` now answers `"Ada Lovelace"` and `12`.

- **2027-01-01: `object_invoke` cuts a long value, and says calling again reads the rest,
  which it doesn't.** From Mote's list (Sonde 1.32.0): `lua.run` returning a string of 3,000
  characters came back cut to its first 2,000 twice, byte for byte, with "Only calling the
  method again reads the rest" (`cutValuesNote()` in `src/core/introspectiontools.cpp`):
  a second call gives the same part, so the rest can't be read at all, unless the method
  itself takes where to start. (Mote also found the value after "Invoked run ->" replaced
  by "201 characters of JSON, in value" from 200 characters on: that is design 0180's
  form, in which a long value is only in the structured `value`, the same for every
  length with `--json`, and not a rough edge.) A fix needs
  thought: say what is true in the note, and give a way to read a long value whole, such
  as a file, as a screenshot is, or `from` and `length`, as `object_inspect` reads a long
  property. Designed in [0195](design/0195-reading-a-long-return-value.md).
  Fixed in "Keep a cut return value to read on (0195)" (2027-01-01): the value is kept, and `object_inspect` reads on.

- **2026-12-31: no way to list an object's event filters.** Two agents in 0179's runs
  suspected an event filter on a view and read the source to find one, on a wrong
  guess; nothing in Sonde says which filters an object has, or the application has. A
  fix, if Qt's private data allows it (not yet checked): `object_inspect` lists the event
  filters installed on an object, and `app_info` the application's.
  Designed in [0194](design/0194-an-objects-event-filters.md): Qt keeps them in
  `QObjectPrivate::extraData`, which Sonde can read through a mirrored layout, as it
  reads a queued call (0103).
  Fixed in "List an object's event filters (0194)" (2027-01-01): `object_inspect` and `app_info` list them.

- **2026-12-31: nothing says a second instance, or a modal dialog, is in the way.** In
  0179's runs an application asked whether to save before it quit, so a restart left the
  old instance running behind its dialog; one agent drove the wrong instance for a while,
  and found the dialogs with `window_list`. A fix: `app_info` says when a modal dialog is
  open, as the input tools' replies do; whether a second instance can serve the same
  name, and what `sonde` then reaches, is not yet checked.
  Designed in [0193](design/0193-a-modal-window-app-info-doesnt-mention.md): a second copy
  is already refused the name and named by `sonde status` (0105); `app_info` and
  `sonde status` will say when a modal window is open.
  Fixed in "Say when a modal window is waiting for an answer (0193)" (2027-01-01): `app_info` has `modalWindow`, and `sonde status` a line.

- **2027-01-01: a `Value` can't hold a list or a record.** From [the Mote case
  study](research/mote-port-interface-2027-01.md), which read Mote's
  `src/introspection/introspection.cpp` at `10a2373a`; line numbers are of that file.
  `Sonde::Value` is nothing, a bool, an integer, a double or a string
  (`sonde/threadport.h`), and a `PortRow`'s cells are text. So Mote packs lists and pairs
  into strings for the agent to parse: `camera.following` is `"body 7"` or `"point 120,
  40"` (1292–1300), `effects.defined` and `input.pads` are lists in one string, and
  `characters.touching` is `"water 12, oil 3"` in a cell. A colour is split into
  `ambient_r`, `_g` and `_b` (1317–1319). A method can return a record (`callForValues`);
  a value can't. A fix needs a design: adding alternatives to `Value::Variant` would break
  code that visits it exhaustively, which 1.x can't, so a new accessor or a `Values` value
  is the likelier shape.
  Designed in [0192](design/0192-what-a-ports-values-and-methods-can-say.md); fixed,
  a value may be a list or a record, in "Lists, records, kinds and rows in a port (0192)" (2027-01-01).

- **2027-01-01: a port method's arguments have names but no kinds.** From the Mote case
  study, as above. `PortMethod` has `arguments`, a list of names, and `object_inspect`
  shows `spawn_circle(x, y, radius, material)`. Mote checks each argument by hand
  (`int_argument`, `float_argument`, `material_argument`: 62–158), and an agent learns
  that `material` is a name such as `"sand"`, or that `ticks` is whole, from the
  description if it says so, and from a refusal if not. A fix needs a design: optional
  kinds (whole number, number, string, one of a list) that `object_inspect` shows and
  Sonde checks before the call. MCP's tool `inputSchema`, which is JSON Schema, is the
  prior art to check.
  Designed in [0192](design/0192-what-a-ports-values-and-methods-can-say.md); fixed,
  `PortMethod::kinds`, shown and checked before the call, in "Lists, records, kinds and rows in a port (0192)" (2027-01-01).

- **2027-01-01: a port object has one table.** From the Mote case study, as above.
  `PortObject::rows` is one function. Mote's `sound` object lists the sounds playing as
  rows, so its buses became values named `music.gain`, `sfx.peak` and so on (733–737).
  [Designing what a port shows](guide/extending.md#designing-what-a-port-shows) now says a
  second list is a second object. A fix, if that proves not enough: named tables on one
  object.
  Designed in [0192](design/0192-what-a-ports-values-and-methods-can-say.md); fixed,
  by the guidance, as decided: a second table is a second object, in "Lists, records, kinds and rows in a port (0192)" (2027-01-01).

- **2027-01-01: a port object's rows take no parameter.** From the Mote case study, as
  above. `rows(first, count)` takes only the page. Mote's `saves` lists the files of one
  folder, chosen by a value an agent sets, `showing` (855–890): state held on the object,
  so two agents, or an agent and a script, change each other's listing. A method can't
  return rows instead, as a method can't return a list (the first entry). A fix: rows for
  a method's result, or a filter argument that `model_read` passes to `rows`; either needs
  a design.
  Designed in [0192](design/0192-what-a-ports-values-and-methods-can-say.md); fixed,
  `PortMethod::callForRows`, in "Lists, records, kinds and rows in a port (0192)" (2027-01-01).

- **2027-01-01: `addSurface()` returns no handle.** From the Mote case study, as above.
  `addObject()` returns a `PortObjectId` for `removeObject()`, but surfaces are removed by
  name, so an application keeps its own list of what it added. Mote's `hide_surfaces()`
  (1992–2018) leaves out `render.cloud`, added at 1914, whose frame function keeps a
  reference to the renderer after the window goes. A fix: `addSurface()` returns an id, as
  `addObject()` does, for a `removeSurface(id)` beside the one by name.
  Designed in [0192](design/0192-what-a-ports-values-and-methods-can-say.md); fixed,
  `addSurface()` returns a `SurfaceId`, in "Lists, records, kinds and rows in a port (0192)" (2027-01-01).

- **2027-01-01: a port method can't say it only reads.** From the Mote case study, as
  above. Mote's `world_debug` has `material_at` and `spawn_circle` side by side, and
  `light_at` beside `sight.reveal`, which changes what the player remembers. An agent that
  means only to look can't tell which is which without reading every description. MCP's
  `readOnlyHint` is per tool, not per method of an object. A fix: an optional flag on
  `PortMethod` that `object_inspect` shows. Low priority.
  Designed in [0192](design/0192-what-a-ports-values-and-methods-can-say.md); fixed,
  `PortMethod::readOnly`, in "Lists, records, kinds and rows in a port (0192)" (2027-01-01).

- **2027-01-01: `object_set` sets one value at a time.** From the Mote case study, as
  above. A colour split into channels (the first entry) is set with three calls, and
  frames may be drawn between them in colours nobody chose. A record value would settle
  it; so would an `object_set` that takes several values, written in one pump. Low
  priority.
  Designed in [0192](design/0192-what-a-ports-values-and-methods-can-say.md); fixed,
  values that belong together are one record, set in one write, in "Lists, records, kinds and rows in a port (0192)" (2027-01-01).

- **2027-01-01: a local name with `{instance}` fits in one checkout and not in another.**
  The smoke test's "plain-server apps" checks failed every time in the worktree
  `.claude/worktrees/port-guide-proposals` on macOS, in the pre-push hook: "cannot listen
  on local socket 'sonde-smoke-18178-apps-client-purchase-elevator-provide': its path ...
  is 104 bytes". macOS's temporary directory leaves about 54 bytes for the name, and the
  instance key, three words from the executable's path, is 11 to 26 characters, so the
  same configuration works in one checkout and fails in the next. The test is fixed:
  its names are shorter, and `instance_local()` in `tests/smoke/common.py` refuses one
  that could be too long with the longest key, in every checkout. A user with a long
  name hits the same; [agent-loop.md](guide/agent-loop.md#several-checkouts) now says to
  keep the rest of the name to 28 characters. Placing sockets in a shorter directory on
  macOS, such as `/tmp`, isn't the fix: `$TMPDIR` is private to the user, `/tmp` is
  shared, and Qt clients that aren't Sonde's look in `$TMPDIR`. A fix for users: `sonde
  start` and `sonde endpoint` warn when a `"local"` with `{instance}` would be too long
  with the longest key, naming how many characters to cut, before it fails in another
  checkout. Designed in
  [0191](design/0191-a-local-name-too-long-for-some-checkouts.md), and fixed in "Warn of
  a local name too long for some checkouts (0191)" (2027-01-01).

- **2027-01-01: "click through its menu" doesn't say how.** Checking 0189 on the tour,
  `input_click {"object": "freezeAction"}` answered that the action "isn't shown as a
  button. Run it with object_invoke ..., or click through its menu". Clicking through it
  took coordinates guessed from the menu bar's geometry, until the guide's way turned up:
  `input_click` on the menu's own entry, `QAction[text=&Tour]`, then on the action. A fix:
  the refusal names the entry that opens the action's menu, as an object spec to click.
  Fixed in "Name the entries that open an action's menu" (2027-01-01).

- **2027-01-01: the sampler misses a stall that follows soon after another.** Found
  writing 0189's tests: a click that blocked the main thread for 400 ms, less than a
  second after a stall the sampler had sampled, got a `stalls` event with no stack
  samples. Once the sampler has taken a sample of a stall, it sleeps until the next is due,
  a second later (`StackSampler::run()`), and the ticks don't wake it: a stall that begins
  meanwhile is first sampled, if it still lasts, when that sleep ends. A fix: `tick()`
  wakes the sampler when it ends a stall, which is rare, so the ticks stay cheap; the
  sampler then works out the new stall's first sample, due a threshold after its start;
  designed in [0190](design/0190-a-stall-soon-after-another-is-sampled.md). Fixed in
  "Sample a stall soon after another (0190)" (2027-01-01).

- **2027-01-01: a stall a click caused can be missing from every input's reply.** Found
  while fixing a flaky `InputLogged` test: a button whose `clicked` blocks the main
  thread for 400 ms, clicked with `input_click` on an idle machine, had no stall in the
  click's "Logged:" in about 1 run in 15. The stall's event was there in `event_read`,
  with `insideCalls` naming the `input_click`, but it was added a moment after the reply
  was built: a stall's event comes on the detector's next tick, once the sampler has
  named its stack samples. The next input's reply then leaves it out as a stall over
  before that input began. So the agent is told of neither, unless it reads `stalls`. A
  fix needs a design: the reply waits, a tick or two at most, for a stall still pending
  when the input ends, or the next reply keeps a stall whose `insideCalls` names an
  earlier input; designed in
  [0189](design/0189-a-stall-in-the-reply-of-the-input-that-caused-it.md). Fixed in
  "Wait in an input's reply for the stall it caused (0189)" (2027-01-01).

- **2027-01-01: stress.js's "rounds don't get slower" fails when the machine's load
  changes during the run.** The pre-push hook stopped a push when the smoke test, run with
  `SONDE_THREADED=1`, said `stress.js repeat: ... median round: 40 ms at the start, 84 ms
  at the end`. Nothing grows: 300 rounds, threaded or not, took a flat median of 21 ms in
  each block of 50. The check compares the median of the first six rounds with the last
  six, in a run of 30 rounds that lasts one or two seconds, and the hook runs two smoke
  tests and clang-tidy side by side, so the load often changes within that second. A
  load of 36 busy processes that starts halfway through the rounds (`burn.py`, which
  stops by itself) failed it in 4 of 8 runs, and none of 8 failed without it. Threaded
  rounds, about 20 to 35 ms on a quiet machine, are the more exposed: the same load is a
  larger ratio, and the `first + 20` floor is small. The rounds aren't quantised: their
  times spread from 20 to 500 ms under load. The fix compares the fastest round of each
  fifth instead of the median. Load only adds time, so the fastest round is the one it
  missed, while a list that grows or a leak slows every round, the fastest included. A
  copy of the script that sleeps 2 ms more each round failed it in all 4 quiet runs and
  all 8 under the load. Under a load starting halfway through the rounds, the median
  failed 7 of 8 runs and the fastest round 1 of 8, by 1 ms (20 ms at the start, 41 at
  the end), with 36 busy processes on 12 CPUs covering every round of the last fifth:
  a comparison within one run can't tell load that lasts to its end from a slowdown.
  Fixed in "Compare stress.js's fastest rounds, not their medians" (2027-01-01).

- **2027-01-01: `sonde marks` doesn't take an app's name as `--app` does.** From Mote's
  list (2026-12-28, still so in 1.30.0): `sonde marks roguelike --legs
  frame.start,render.done --for 1` fails with "APP is [LABEL=]here, local:NAME, url:URL or
  docker:CONTAINER[:SOCKET], not 'roguelike'", where `sonde --app roguelike call …` takes
  the name as it is, and `sonde --app roguelike marks …` works. A fix, which needs a
  design as it changes the command: let `marks` take a bare app name, as `here` for that
  app; designed in [0188](design/0188-sonde-marks-takes-an-apps-name.md). Fixed in "Let
  sonde marks take an app's name (0188)" (2027-01-01).

- **2027-01-01: a port object can't say which properties can be set, nor why a write was
  refused.** From Mote's list: `sonde --app roguelike call object_set
  '{"object":"sight","property":"following","value":0}'` answered that the port refused
  it, "so it may be read-only there, or not take this value", and `object_inspect` lists
  `following` beside the properties that can be set, with nothing to tell them apart.
  `Sonde::PortObject::write` returns only a bool. A fix, which needs a design: let a port
  object name its writable properties, for `object_inspect` to mark the others read-only,
  and let its write give a reason, as a method's throw does; designed in
  [0187](design/0187-which-port-values-can-be-set.md). Fixed in "Let a port object say
  which values can be set (0187)" (2027-01-01).

- **2027-01-01: an application that draws its own window can't let its user take control
  back.** From Mote's list: checking its hand-over in its roguelike, Mote's maintainer
  handed back before reading the agent's message, then wanted their turn again, and there
  was no way: the agent's turn showed only "Agent working". `Sonde::ThreadPort` has
  `handBack()` for the user's turn, but nothing for the user to take control during the
  agent's, as the Qt panel's "Take back" does. A fix, which needs a design: a
  `ThreadPort::takeControl()`, for a button in the agent's turn; designed in
  [0186](design/0186-taking-control-without-qt-gui.md). Fixed in "Let the user take
  control without Qt GUI (0186)" (2027-01-01).

- **2027-01-01: an application that draws its own window isn't told when its user hands
  back.** From Mote's list: its user clicked "Hand back", which calls
  `ThreadPort::handBack()`, and the `handover` event came with the steps, but the game
  went on showing "Your turn": Sonde called the function `setHandover()` gave only for
  `app_handover`, though `without-qt.md` says "at each change of turn". Fixed in
  "Tell the application when its user hands back, and other rough edges from Mote" (2027-01-01): after a hand-back, Sonde calls it with the agent's
  turn.

- **2027-01-01: the hand-over panel's title "Show me (recording)" confused.** From Mote's
  list: Mote's own hand-over took its titles from Sonde's Qt panel, and its maintainer found
  a title that always said "(recording)" confusing. Fixed in
  "Tell the application when its user hands back, and other rough edges from Mote" (2027-01-01): the heading says whose turn it is, "Your turn",
  and the red light and the line under the message say that it records.

- **2027-01-01: on macOS, SDL doesn't know the names Sonde gives Alt and GUI.** From
  Mote's list: `sonde --app roguelike call input_keys '{"window":"window","keys":"Alt+S"}'`
  answered "The application didn't take: key down, key up", and so did `Meta+S`. Sonde
  names them `Left Alt` and `Left GUI`, as SDL does elsewhere, but SDL's macOS backend
  names them `Left Option` and `Left Command`, so the guide's `SDL_GetKeyFromName()` gave
  `SDLK_UNKNOWN`. Fixed in "Tell the application when its user hands back, and other rough edges from Mote" (2027-01-01): the guide's example
  maps the two names itself, and says why. Renaming them in Sonde would break the names
  scripts use.

- **2026-12-31: a script that held keys on a surface and let them go took 10 seconds more
  to end.** Found replaying a recording with a hold (design 0184): `sonde run` lets go of
  the keys a script held, at its end, with `input_keys {"release": true}`; with none held
  that plans no events, and the delivery's first step never ran, so the call was answered
  only when the watch for a thread that stopped pumping gave up, twice its 5 seconds.
  `input_keys '{"release":true}'` with nothing held showed it alone. Fixed in "Record holds
  and stick moves (0184)" (2026-12-31): a plan with no events is answered at once.

- **2026-12-31: the bridge's waiting line says "Connection refused" for a stale socket
  file.** A smoke run's check "the bridge says nothing listens yet" failed once, on macOS:
  `sonde-bridge --wait-timeout 20 sonde-smoke-61754-before` printed "waiting for
  'sonde-smoke-61754-before' (QLocalSocket::connectToServer: Connection refused)"; the next
  run passed. Connecting to a socket file nobody listens on gives ECONNREFUSED, and the
  temporary folder held about 53,000 `sonde-*` files, so a file left by an earlier process
  with the same pid is the likely cause (not confirmed). The bridge waits either way, as
  `transient` covers both errors; only the line misleads. A fix: in
  `tools/bridge/upstream.h`, word `ConnectionRefusedError` as "nothing listens there yet",
  as `ServerNotFoundError` is; and the smoke test's socket names could carry more than the
  pid.

- **2026-12-31: "show me" and `sonde record` can't record an application that draws its own
  window.** From Mote's list: the hand-over to "show" and the recorder see input through a
  Qt application event filter, on Qt windows, and the hand-over panel is a Qt window. Mote's
  window is SDL's, a `Sonde::Surface`, whose input Sonde only ever sends, never sees, so the
  user can't show a bug for the agent to get as a repro script. Mote's proposal: a surface
  reports the input its user gave, as the `Sonde::InputEvent`s it already takes, for the
  recorder; and an application that draws its own hand-over panel learns of a hand-over and
  hands control back, through the port. Design [0183](design/0183-recording-a-surface.md);
  fixed in "Record what the user does in a window the application draws (0183)"
  (2026-12-31).

- **2026-12-31: a screenshot is always of the whole window or surface.** From Mote's list:
  checking an arrow a few cells beside the player in a 1280 × 768 window, each screenshot
  was cropped and enlarged by hand, four times. `window_screenshot` takes only `window` and
  `maxSize`. Mote's proposal: a region (`x`, `y`, `width`, `height`), or an `object` to take
  it around, with a margin. Fixed in "Take a screenshot of a region (0182)" (2026-12-31),
  design [0182](design/0182-a-screenshot-of-a-region.md): a rectangle, or an object with a
  margin, at the device pixels.

- **2026-12-31: a port object or method can't say what it is for.** From Mote's list:
  Mote's port objects already gave the positions and velocities that its checks read
  with Lua probes, again and again, and nothing said so when the probe was written.
  `Sonde::PortObject` and `Sonde::PortMethod` have names and argument names, but no
  description. Mote's proposal: an optional description on each, shown by `object_inspect`
  and in the object tree. Fixed in "Let a port object, method and surface say what they are for (0181)"
  (2026-12-31), design [0181](design/0181-what-an-object-is-for.md): an optional
  `description`, which `object_inspect` and `window_list` show.

- **2026-12-31: a surface can't say what its logical pixels stand for.** From Mote's list:
  Mote's `world` surface counts in cells, but `window_list` shows "640 × 384 logical
  pixels, device pixel ratio 8", so an agent took them for screen pixels and worked out a
  cell's pixel by hand. Mote's proposal: a line of text on `Sonde::Surface` that
  `window_list` shows, such as "a logical pixel is a world cell". Fixed in "Let a port object, method and surface say what they are for (0181)"
  (2026-12-31), design [0181](design/0181-what-an-object-is-for.md): an optional
  `description`, which `object_inspect` and `window_list` show.

- **2026-12-31: a script gets `object_invoke`'s result only as text.** From Mote's list: in a
  `sonde run` script, each `object_invoke` returned `{"images":[],"text":"Invoked step ->
  238"}`, so the script parses "Invoked NAME -> " off the text, and a string comes back
  quoted. Since 0178 the structured content has `durationMs` when `timed`, and never the
  value. A fix: the method's value in the structured content, on both the Qt and the port
  paths. Fixed in "Give an invoked method's value as data (0180)" (2026-12-31), design
  [0180](design/0180-a-methods-value-as-data.md): `value` in the structured content, and
  in the text while short.

- **2026-12-31: a build without `sonde run` doesn't say so.** From Mote's list: an install
  built with `-DSONDE_BUILD_SCRIPTING=OFF` answered `sonde run` with "no command 'run'",
  while `sonde types` and the skill's `references/repro-scripts.md` offered it. Fixed in
  "Say why sonde run is missing from a build without scripting" (2026-12-31): it says the
  build had the option off, and `sonde types` warns of it.

- **2026-12-30: a call's reply doesn't say how long the call took.** From Mote's list:
  timing how long its Lua takes to make a world, through `sonde call object_invoke` on
  `lua.run`. `--json` answers `{"images":[],"text":"Invoked run -> \"1\""}`, and the
  `sonde` process's own start costs about 100 ms, so a method's time is a difference with
  a bare call: two noisy numbers. A fix needs a design, as it changes what the tools and
  `sonde` answer: a duration in the reply, measured in the application around the call.
  Fixed by design [0178](design/0178-how-long-a-call-took.md), in "Say how long a method
  took (0178)" (2026-12-31): `object_invoke` with `"timed": true`.
- **2026-12-30: a port method's arguments can't be left out, and a second method of the
  same name is never called.** From Mote's list: giving `world_debug.clear` an optional
  size. With the arguments `{"chunks_x", "chunks_y"}`, `object_invoke` with none answered
  "clear takes chunks_x, chunks_y: 'chunks_x' is missing, 'chunks_y' is missing". Two
  `PortMethod`s named `clear`, one with no arguments and one with both, made the second
  unreachable, and nothing warned when the object was made. Mote named the sized one
  `clear_to`. A fix needs a design, as it adds to the public API: choose between methods
  of one name by the arguments given, as for a QObject's overloads
  ([tools.md](guide/tools.md)), or mark an argument optional; and refuse, or warn about,
  two methods that can't be told apart.
  Fixed by design [0177](design/0177-a-port-methods-overloads.md), in "Make a port's
  methods of one name overloads (0177)" (2026-12-31): Mote's two `clear`s each work, and
  two that can't be told apart are warned about and refused.
- **2026-12-31: `window_list` calls them surfaces, but the input tools take `window`.**
  From Mote's list: `window_list` listed "Surfaces, which input_* aim at", so
  `input_keys '{"surface":"window","keys":"Return"}'` seemed right, and failed with
  "unknown argument 'surface'". Fixed in "Bring Mote's surface, gamepad and port method
  rough edges here" (2026-12-31): the listing says "which input_* aim at with
  \"window\"". The replies still say "in surface 'window'", the name of what was aimed at.
- **2026-12-30: the guide's SDL gamepad example loses presses while the window is in the
  background.** From Mote's list: with `input_gamepad`, the game's `jump` stayed up, and a
  stick moved after plugging in didn't move the player. SDL drops a gamepad's presses,
  and a stick moving from rest, while the program has windows and none has the keyboard
  (`SDL_PrivateJoystickShouldIgnoreEvent`, SDL 3.5), and an agent's game is rarely in
  front. Mote sets `SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS` while Sonde's gamepad is
  plugged in. Fixed in the same commit: the guide's example does too, and says why.
- **2026-12-30: an input's "Changed" lists the window going inactive, which Sonde caused.**
  In tour run 15, 30 input replies, most of the keyboard tools', said `isActiveWindow true
  -> false (the same in 42 objects in it)`, and runs 13 and 14 did too, never `false ->
  true`. The tour's window is in the background, behind the terminal: the keyboard tools
  make it active inside Qt for the call
  ([0079](design/0079-activating-a-window-inside-qt.md)), and what changed is read across
  that, active before and inactive after. It is noise in every reply, and says the input
  deactivated the window. A fix: read the before state before activating, or leave out
  what activating inside Qt changes, as it is undone by the call's end.
  Fixed in "Read an input's changes before lending the activation back" (2026-12-31).
- **2026-12-30: a surface input's "Changed" misses the last event's effect.** Checking
  0176's guide code in an SDL program, `sonde --local padcheck input_gamepad
  '{"buttons":"south","axes":{"left_x":-1,"right_trigger":1},"hold":true}'` said
  `game.right_trigger: 0 (new)`, though the game read 32767 a frame later. Sonde reads the
  port's objects "after the last event" in the same pump that delivers it, and a game that
  pumps just before it polls its events, as the guide says to, hasn't seen that event yet:
  SDL applies it at the next `SDL_PollEvent()`. The same holds for a pushed key or click.
  A fix: read the objects after one more pump, so the reply waits a frame longer.
  Fixed so in "Read a surface input's changes a pump later" (2026-12-30).
- **2026-12-29: the input tools can't send a gamepad.** From Mote's list: the roguelike's
  actions (Mote's design 0045) bind gamepad buttons, sticks and triggers as well as keys,
  but `InputEvent` has only the kinds Move, Press, Release, Wheel, KeyDown, KeyUp and Text,
  so `input_keys` and `input_click` reach the keyboard and mouse bindings and nothing
  drives `pad:south`, `pad:left_x`, or a gamepad plugged in or out. Mote's workaround is
  methods of its own that hold an action rather than a control: they show what the game
  does with a gamepad's input, but not that SDL's gamepad events reach the actions. A fix
  needs a design, as it adds to the public API: `InputEvent` kinds for a gamepad's buttons
  and axes, and for one added and removed, which an embedding application turns into SDL's
  gamepad events as it does keys; and how a stick held over time is sent.
  Fixed by design [0176](design/0176-gamepad-input-for-a-surface.md), in "Give a surface a
  gamepad (0176)" (2026-12-30): `input_gamepad`, and a virtual SDL gamepad in the guide.
  Mote confirmed it with 1.31.0: south jumped, east picked up, and the left stick walked
  the player and came back to 0 when let go.
- **2026-12-29: a port method seems to return one value, not a record.** From Mote's
  list: the `saves` object's `write(name)` would say how big the save was and how long it
  took, and returns the text "3956947 bytes in 230.0 ms", as Mote read `Value`, which holds
  one value, and `PortMethod::call`, which returns one. Mote proposed letting a `Value` hold
  `Values`. That exists: `PortMethod::callForValues` returns `Values`, which `object_invoke`
  shows as a map (design [0160](design/0160-a-port-method-that-returns-values.md), 1.28.0),
  and the [extending guide](guide/extending.md) shows it, but neither `Value`'s comment nor
  `call`'s in the header pointed to it. Fixed in "Bring Mote's gamepad and record rough
  edges here" (2026-12-30): both now name `callForValues`.

- **2026-12-29: `sonde start` can't pass arguments to the program.** From Mote's list: its
  showcase needs `--scene showcase`, and a repeatable shot `--paused` too, and `sonde start`
  offers only `--no-build`. Mote's workaround is an app of its own in `.sonde/config.json`
  that always starts paused. A fix needs a design, as it changes the `sonde` command: Mote
  proposes `sonde start -- ARGS...`, added to the app's `run`.
  Fixed by design [0175](design/0175-arguments-for-sonde-start.md), as Mote proposed, in
  "Give the application arguments for one start" (2026-12-29): `sonde start -- --scene showcase --paused`, and `start({ args })` in a
  script.
  Mote confirmed it with 1.31.0: the showcase started paused at tick 0, and `sonde
  status` said "started with: --scene showcase --paused".
- **2026-12-29: a call that outlasts the 5 s wait is reported as failed, but goes on.**
  From Mote's list: `sonde --app showcase call object_invoke
  '{"object":"sim_stats","method":"step","args":{"ticks":600}}'` answered "request started
  on thread game-loop but hasn't finished within 5.0 s", yet the 600 ticks ran, and the next
  calls waited behind it. The answer reads as a failure of something that succeeded, and
  `sonde call` has no way to wait longer; Mote now steps 100 ticks at a time. A fix needs a
  design: a `--timeout` for `sonde call`, or a longer wait for a method that says it is
  slow, and an answer that says the call goes on.
  Fixed by design [0174](design/0174-a-port-request-that-takes-its-time.md), in "Let a port
  request that has started take its time" (2026-12-29): the 5 s were the server's, not
  `sonde call`'s, which waits up to 330 s. A started request now runs on for 30 s, with
  progress, and is then answered as going on; a call behind it names it.
  Mote confirmed it with 1.31.0: a step of 120 ticks answered after 7.0 s; one of 600
  answered after 30 s that it goes on, and the tick was 600 after it.
- **2026-12-29: Sonde's clicks reach an SDL application's world but not its ImGui
  panels.** From Mote's list: `sonde --app sandbox call input_click
  '{"window":"window","x":1043,"y":70}'` on a radio button in the sandbox's Brush panel,
  and `input_drag` with `"frames":3`, left the button unchanged and painted under the panel
  instead. Mote's surface pushes real SDL events, and each reaches
  `ImGui_ImplSDL3_ProcessEvent`, so the cause isn't known yet. Mote's guess, not checked
  here: ImGui's SDL3 backend reads the real cursor position each frame, which overrides
  the pushed one. If so, the guide's SDL example, which Mote follows, leads every
  application with ImGui into it, and the fix is in the example and the guide. To do:
  reproduce it with the example and ImGui.
  Reproduced with an SDL 3.4 and ImGui 1.93.1 program on macOS, the window focused and the
  real mouse outside it: ImGui's mouse stayed at the real cursor's (154, 453), below the
  window, and `input_click` on its button counted no press. Mote's guess was right:
  `ImGui_ImplSDL3_UpdateMouseData()` puts the real cursor in each frame when
  `SDL_GetMouseFocus()` is null, and a pushed event doesn't change it. Fixed in "Show how
  Sonde's clicks reach Dear ImGui" (2026-12-29): the guide gives ImGui Sonde's pointer again
  after the backend's `NewFrame()`; then three clicks counted three presses.

- **2026-12-28: `object_set` doesn't say why it couldn't set a port object's property.**
  From Mote's list: `sonde --app roguelike call object_set
  '{"object":"sight","property":"following","value":8}'` answered "couldn't set
  'following'". The property is read-only in Mote's port, which is Mote's to change. Sonde
  learns only that the port's write returned false (`onPortObject()` in
  `src/core/introspectiontools.cpp`), so it can't say why, but it could say who refused:
  "the port refused it: it may be read-only there". Letting a port say why would change the
  port API, which needs a design.
  Fixed in "Say when a thread's port refused a value" (2026-12-29): the answer now says the
  application's port refused it, as its write function returned false or it has none, so
  the value may be read-only there. Letting a port say why is left for a design, if one is
  needed.

- **2026-12-29: the guide's SDL input function has no `Text` case, so `input_text` reaches
  no SDL application that copies it.** From Mote's list: the effects editor's New field
  is the first text field in Mote, and `sonde --app showcase call input_text
  '{"window":"window","text":"spark_test"}'` answered "The application didn't take: text",
  as Mote's input function refuses text (its design 0007, D4), so New then refused an empty
  name. Mote's workaround was to make the effect from Lua. Mote's refusal is Mote's
  decision, but it follows Sonde's example in
  [without-qt.md](guide/without-qt.md#input-for-a-window-you-draw-sondesurface), which handles
  moves, buttons and keys and returns false for everything else. The prose below it says
  to keep a pushed text event's string alive "at least until the next frame", but shows
  no code, and SDL's documentation doesn't back that up: `SDL_PushEvent()` copies the event,
  and says nothing about what `text.text` points at (checked in SDL 3.4.20's
  `SDL_events.h`). Mote stopped there: "how SDL3 wants a pushed event's text owned needs
  checking first". A fix: read SDL's `SDL_events.c` for what a pushed text event's string
  must outlive, then add a `Text` case to the guide's example that does it, checked by an
  SDL test application driven through Sonde.
  SDL 3.5's `SDL_events.c` settles it: a pushed text event keeps the pointer, and SDL takes
  the string over only if it came from its own temporary memory, which an application
  can't allocate. Fixed in "Show an SDL application taking Sonde's text" (2026-12-29): the
  guide's example keeps a copy of each string until no text event is left in SDL's queue.
  Checked with an SDL 3.4 program under ASan, through `input_text`: three texts, one past
  any small-string buffer and one in UTF-8, each read by the program as typed.

- **2026-12-28: `sonde marks` gives negative times when a mark's id repeats, and doesn't
  say why.** From Mote's list: timing a frame with marks that all used the id 0, `sonde
  --app roguelike marks --legs extra.start,extra.glow,extra.done --for 2` gave
  "extra.start → extra.glow 1 -57 ms" as its median, pairing one frame's start with
  another's end. With an id a frame, the same call gave 44 pairs and 11 ms. A fix: when a
  leg ends before it starts, or an id comes again before its leg ended, say so, as the
  "unmatched" line does, and leave such pairs out of the times.
  Reproduced with an id whose end came, then its start and its end again: the median was
  -208 ns. Fixed in "Leave out the marks of an id that repeats" (2026-12-29): such an id is
  left out and counted, and so is a leg that runs backwards.

- **2026-12-29: an input's `minimumSizeHint` changes were ranked as ordinary values.** In
  tour run 13, Remove's reply listed four `minimumSizeHint` changes ahead of the scroll bar's
  `maximum` and `sliderPosition`, and the guide called the size hints noise. `rankOf()` in
  `src/core/statetools.cpp` matched the ending `sizeHint`, case-sensitively, so
  `minimumSizeHint` never matched. Fixed in "Rank a minimumSizeHint with the size hints, and
  say what set a held limit" (2026-12-29). `state_diff` still lists its changes unranked, in
  object order, as design 0130 ranks only an input's.
- **2026-12-29: `layout_explain` didn't say what set the limit a widget is held at.** In tour
  run 13, the tour's `tagsRow` was "held at its minimum height (26)", and the guide had to
  guess where 26 came from (`setMinimumHeight(26)` in the tour's `main.cpp`). Qt's layouts
  set a widget's limits only through their `sizeConstraint`, or for a window, so the note
  now says which. Fixed in "Rank a minimumSizeHint with the size hints, and say what set a
  held limit" (2026-12-29).

- **2026-12-29: threads that block every signal cost the stall sampler 50 ms each.** In tour
  run 13, the `stalls` event while chapter 9's freeze lasted came at 3.3 s, not 2.1 s: 25
  threads were listed as not sampled, "as it didn't take the signal in time". They are
  Mesa's, which starts its threads with every signal blocked (`SigBlk` `fffffffe3ffbfaff` in
  `/proc/<pid>/task/<tid>/status`, seen with the Quick demo in the tour's image under
  llvmpipe). Each waits out `kThreadTimeout`, so the capture took about 1.3 s, and a stall
  that ends first gets no event while it lasts (the open question of design
  [0172](design/0172-an-ongoing-stall-decided-when-sampled.md)). A fix: before signalling a
  thread on Linux, read its `SigBlk`, and list one that blocks the signal at once, saying so.
  Fixed by design [0173](design/0173-threads-that-block-the-signal.md), "List a thread that
  blocks the signal at once" (2026-12-29): in the tour's image, the Quick demo's event while a
  5 s freeze lasted came at 2004 ms, not 3351 ms.

- **2026-12-28: twice, on CI's TSan job, a 3 s deadlock was never reported while it lasted.**
  In the stream-player smoke test, without `SONDE_THREADED`, `object_invoke` of
  `supervisor.stallWithPool` with 3000 blocked the main thread, but no `stalls` event with
  `ongoing` came after it, in 10 s of `event_read`: "a deadlock of 3 s is reported while it
  lasts" failed on pull request #225, whose change is in `tools/cli` only (job 161780410762,
  x86_64, 4 CPUs, both smoke tests side by side). It didn't come again: 14 rounds of that
  section under TSan on 4 CPUs (arm64), 6 of them with four CPU hogs as well, all reported
  it. Ruled out: `event_read` from `sinceSequence` skipping an event (it reads oldest first),
  and the deadlock joining a stall already reported before `since`, forced on macOS and on
  Linux (a tick always came between). Left: the sampler thread more than about 0.9 s late
  (the report is due 2.1 s in), or something of x86_64's. The check now prints, when it
  fails, when the call was sent and returned and every stall event since, with `ongoing`,
  `blockedMs` and `beganAt`, to tell which.
  It came again on pull request #228, whose change is in the docs and the tour harness only
  (job 161940788922, x86_64, 4 CPUs): the call was sent at 18:38:37.882 and returned at
  18:38:41.207, and the only stall event since was #67, `ongoing` false, `blockedMs` 3092,
  `beganAt` 18:38:37.891. So the sampler saw the deadlock from its start, alone, and only
  the report while it lasted is missing: the sampler thread was late. Not checked yet: whether
  naming the first sample, outside the lock, takes over 2 s under TSan, after which the loop
  finds the next stall and the report is never made.
  The cause, measured in the TSan image with a spike build: before the event, the sampler
  captures every other thread and names their frames, about 370 ms on 4 busy CPUs (arm64),
  and dropped the event if the stall had ended meanwhile; a 2250 ms deadlock lost it four
  times of four. Fixed by design [0172](design/0172-an-ongoing-stall-decided-when-sampled.md),
  "Decide an ongoing stall when its threads are captured" (2026-12-28): whether the stall
  still lasts is decided before the naming.

- **2026-12-28: after "Hand to agent", the next space typed into the window took control
  back.** Tour run 12's freeze turn: the user pressed "Hand to agent" and clicked the
  terminal while the tour was frozen. When the freeze ended, the queued press activated the
  window, and Qt had moved the hidden button's focus to "Take back", so the space in the
  user's message took control back (event #106), and the agent's `app_handover` was
  refused. Reproduced in the tour container with `app_handover {"to": "show"}`, a click on
  "Hand to agent" and `xdotool key space`. Fixed by design
  [0171](design/0171-the-hand-over-panel-and-the-keyboard.md), "Keep the keyboard with the
  application after a hand-over press" (2026-12-28).

- **2026-12-28: `sonde log` with no `--app` reads the first application's log, not the
  running one's.** From Mote's list: with two applications under `"apps"` and only the
  second, the roguelike, running, `sonde log -n 2` printed an old line of the sandbox's;
  `sonde --app roguelike log` read the running one's. Checked here: without `--app`,
  `withApp()` in `project.cpp` takes the first application of the configuration for
  every command, whichever is running. A fix: with no `--app`, read the one application
  that is running, or say that several are configured and name them, as `sonde status`
  does. Design [0170](design/0170-the-running-application-by-default.md) does that for
  every command that uses a running copy, not only `log`.
  Fixed in "Take the running application without --app (0170)" (2026-12-28).

- **2026-12-28: a surface for screenshots only still needs an input function.** From
  Mote's list: design 0019 of Mote shows its renderer's cell image as a surface for
  `window_screenshot` alone, but `Sonde::Surface::input` is required, so Mote gives one
  that throws, and `window_list` still offers the surface to the input tools. Checked
  here: a surface whose `input` is empty is taken, and `PortState::deliver()` then
  answers as for a surface that is gone, so an input tool says "The surface was removed".
  A fix: let `input` be empty, and have the input tools refuse such a surface with a
  message of their own; `window_list` says it takes no input. Design
  [0169](design/0169-a-surface-for-screenshots-only.md) does that.
  Fixed in "Let a surface be for screenshots only (0169)" (2026-12-28).

- **2026-12-28: a click whose every event the surface refused still says "Clicked".**
  From Mote's list: with its camera panned away, `sonde --app roguelike call input_click
  '{"window":"world","x":20,"y":20}'` answered "Clicked at (20, 20) in surface 'world': 3
  events over 3 pumps of its thread. Its input function threw on: move (...), press
  (...), release (...)", and the call succeeded. An agent that reads the first words, or
  only the exit status, thinks the click landed. Checked here: `reply()` in
  `surfacetools.cpp` returns a result, not an error, whatever the events' outcomes. A
  fix: fail the call when the input function threw on every event, with the first
  reason. Design [0168](design/0168-a-surface-input-that-threw-fails-its-call.md) fails it
  when the function threw on any event.
  Fixed in "Fail a surface input that threw (0168)" (2026-12-28).

- **2026-12-19: `signal_trace`'s summary is mostly QAction noise in a large application.**
  In the same test, a trace on a text editor's view during one Ctrl+F gave about 190
  emissions, most of them QActions' `enabledChanged` and `changed`, and about 2000 objects
  with their unseen connections; one run called it "very large", another went to gdb
  instead. `exclude` exists, but an agent doesn't know beforehand what to leave out. Fix:
  leave QAction's `changed` and `enabledChanged` out by default (named in the summary, so
  `include` can bring them back), or group repeated emissions of one signal across many
  senders into one line.
  Measured on 2026-12-21 in the same image, with Sonde 1.20.1 injected, without the
  test's bug: the field test's trace was on the view manager alone (depth 0, with
  `slots`), and its 190 emissions were other objects' signals nested inside the view
  manager's. The same trace during Ctrl+F, a new document, a switch between split views
  and a view created in the other split gave 1 to 29 emissions, none of them a QAction's.
  A trace of the whole window gave 51 to 135 emissions: none from QActions during a
  search, 16 of 49 on a switch between split views and 16 of 64 for a view created in
  the other split. So QActions are at most a third of a trace here, and the 190 came
  from the state the bug left the window in. Leaving them out by default would help
  less than this entry first said. The argument that brings signals back is `signals`;
  there is no `include`.
  Closed (2026-12-28) with nothing to fix in Sonde: the measurement above found QActions
  a third of a trace at most, and the 190 emissions came from the state the field test's
  bug left the window in. Grouping one signal's repeated emissions across senders stays
  an idea, for when a trace is seen to need it.

- **2026-12-13: with `slots`, an application connected by member-function pointers shows
  only counts.** On the widgets demo a click's `clicked()` said "connected 1, unseen 1",
  the tour's trace chapter run again with `slots` showed no delivery either, and on
  stream-player a watch on `s1.video.2.deinterlace`'s `output` ended "10 not seen
  over 10 emission(s)": every direct connection there is to a member-function pointer or
  a lambda, which call no hook ([0103](design/0103-slots-in-signal-traces.md), section
  8). It is the gap the design accepted, and the counts are what keep it from reading as
  "no receivers"; queued deliveries are all seen. Seeing direct calls needs the slot
  object's function replaced, which 0103 rejected for now. Since design
  [0126](design/0126-naming-the-unseen-slots.md), the end of the trace or watch names the
  connections no delivery matched (the demo's watch names `MainWindow`'s lambda), so the
  counts have names; the calls themselves, when each ran and what it took, are still
  unseen, and this stays open for them.
  Closed (2026-12-28) as a known limit, not a rough edge waiting for a fix: seeing direct
  calls needs the slot object's function replaced, which 0103 rejected, and it is on
  the [roadmap](roadmap.md)'s "Later" until someone needs it.

- **2026-12-28: on a Mac, a SIGSEGV that is sent can still leave the application
  running.** The smoke step "a crash during a call" failed once in a pre-push run: the
  bridge never answered the call, and `sonde-widgets-demo` was still alive 10 s after its
  SIGSEGV. The unified log showed that it never began to exit, until the test killed it
  30 s later. The fix of 2026-12-24 took a sent signal for a fault unless the thread's
  exception state said "system call", but that state is only what last stopped the thread
  by itself: after a page fault, a thread that runs on until the signal arrives seems to
  have faulted. Fixed in "End a busy application on a sent SIGSEGV, on macOS" (2026-12-28):
  on macOS the signal is sent again either way. With an application that ignores SIGSEGV,
  such a signal still writes a record and a line in the log, though the application runs on.
- **2026-12-27: the mark buffer overflows within seconds in a game loop.** From the Mote
  session, whose loop marks four times a frame at 120 Hz and twice a tick: in three
  seconds `sonde marks` said `lost 13136 marks before they were read: raise
  Sonde::setMarkCapacity()`. A fix: a capacity in `.sonde/config.json` (or the
  environment) rather than a larger default for every application, and a line in `sonde
  marks`' help that a run without `--for` sees only what is still in the buffer.
  Fixed in "Tell marks lost from marks overwritten (0166)" (2026-12-28,
  [0166](design/0166-marks-lost-and-marks-overwritten.md)): the count was wrong, not the
  capacity. `mark_read` now calls lost only what went after a reader's cursor, and
  `SONDE_MARK_CAPACITY` sets the capacity without a rebuild.
- **2026-12-27: a port object of Sonde::Embedded shows Qt in `object_inspect`.** From the
  Mote session, and in `examples/plain-server`: `object_inspect` on `#settings` lists
  `objectName: QString = "settings"`, and the port's own values as `mode (dynamic) =
  "idle"`. Harmless, but noise for an application with no Qt in its API. A fix: list a
  port's values as the object's own, without "(dynamic)", and leave Qt's `objectName` out
  for port objects. What `object_inspect` returns must stay compatible.
  Fixed in "Show a stand-in's own values (0165)" (2026-12-27,
  [0165](design/0165-a-stand-ins-own-values.md)): a stand-in lists its values as
  `name = value`, without `objectName` or "(dynamic)".
- **2026-12-27: `object_invoke` takes arguments only by position.** From the Mote session,
  and in `examples/plain-server`: `object_inspect` shows `drop(peer)`, but `object_invoke`
  with `"args": {"peer": "nobody"}` says `argument 'args' must be of type array`; with
  `"args": ["nobody"]` it works. A fix: accept an object of named arguments as well as an
  array. (The names are shown: the Mote session saw none on `step_once()` because it has
  no arguments.)
  Fixed in "Take a method's arguments by name (0164)" (2026-12-27,
  [0164](design/0164-arguments-by-name.md)): `args` may be an object of every argument by
  its exact name, for a port's methods and a QObject's.
- **2026-12-27: `state_diff` misses every change to a port object.** Checking Mote's report
  that Qt shows through a port object (`objectName: QString`, values marked "(dynamic)"),
  on plain-server: `state_snapshot {"root":"#settings"}`, then `object_set` of `mode` from
  "busy" to "idle", then `state_diff {"from":"s4"}` said "No changes". The snapshot read only
  the meta-object's properties, and a stand-in's values are dynamic ones. Fixed in "Show a
  stand-in's own values (0165)" (2026-12-27,
  [0165](design/0165-a-stand-ins-own-values.md)), with Mote's report: a stand-in shows and
  compares its own values, read on a port's thread first.
- **2026-12-27: `sonde marks --for` reports marks lost that went before it began.**
  Reproducing Mote's report that "the mark buffer overflows within seconds in a game": on
  stream-player, once its rings had wrapped, `sonde marks local:marks-loss --legs
  decode.start,decode.done --for 1` matched 166 pairs and said "local:marks-loss lost 1841
  marks before they were read: raise Sonde::setMarkCapacity()". Nothing was lost while it
  read: `mark_read` counted every mark overwritten since the start. Fixed in "Tell marks
  lost from marks overwritten (0166)" (2026-12-27,
  [0166](design/0166-marks-lost-and-marks-overwritten.md)).
- **2026-12-28: `sonde marks` and `sonde types` refuse `--local` after their name.** From
  Mote's list, checked here: `sonde marks --legs a,b --local x` said "unrecognized
  arguments: --local", and so did `sonde types --local x`, while `sonde call --local x`
  worked. Fixed in "Take the endpoint options after sonde marks and sonde types (0167)"
  (2026-12-28, [0167](design/0167-the-endpoint-options-after-every-command.md)).

- **2026-12-27: `model_read` has no compact form for a table.** From Mote's list: each cell
  is `{"display": "…"}` in its row's `"cells"`, and reading `pixel_bodies` took a Python
  one-liner that cut the JSON out of the output. `--json` already prints only the JSON
  (the guide now shows it, with `jq`, in [without-qt.md](guide/without-qt.md)), but the
  cells stay verbose. Fixed in "Read a table compactly with model_read (0161)"
  (2026-12-27, [0161](design/0161-a-compact-model-read.md)): `"compact": true` gives each
  cell as its display text.

- **2026-12-27: a port method returns one plain value, so it can't say "false,
  because…".** From Mote's list: `lua.reload` is to return false and the error, but
  `PortMethod::call` returns a `Value`, so a failed reload throws, and the agent reads
  `reload threw: reloading main.lua: main.lua:45: '=' expected near 'is'`. A method with a
  result and a reason (`{ok, error}`, `{id, warnings}`) can't return both. Fixed in
  "Let a port method return values (0160)" (2026-12-27, [0160](design/0160-a-port-method-that-returns-values.md)):
  `callForValues`, beside `call`, returns `Values`.
- **2026-12-27: `sonde start` runs one application per checkout.** From Mote's list: it has
  two programs, a sandbox and a roguelike, and `.sonde/config.json` names one `run`. To
  check the roguelike, its `build` and `run` were edited by hand and put back after.
  `--config PATH` can name a second configuration, but both keep their pid and log in the
  same `.sonde/state/`, so starting one stops the other. Fixed in
  "Run several applications of a project (0159)" (2026-12-27, [0159](design/0159-several-applications-in-a-project.md)):
  named applications under `"apps"`, each with its own state, picked with `--app NAME`.
- **2026-12-27: a table row with more cells than headers was padded with an empty header,
  without a word.** From Mote's list: `pixel_bodies` gave 10 cells a row for 9 headers, by
  mistake, and `sonde call model_read '{"object":"pixel_bodies"}'` returned a tenth header,
  `""`, with no warning. Fixed in "Say when a port's rows don't match their headers"
  (2026-12-27): `model_read` says how many of the rows read have how many cells, for how
  many headers.

- **2026-12-27: A surface's modifier keys had names SDL doesn't know.** From the Mote
  session, the first application with a `Sonde::Surface`: `input_keys '{"keys":"Ctrl+R"}'`
  gave the key events `Ctrl` and `R`, and `SDL_GetKeyFromName("Ctrl")` is `SDLK_UNKNOWN`:
  SDL 3.5.2 calls it `Left Ctrl`, so the guide's example pushed an unknown key, though the
  guide said the names suit `SDL_GetKeyFromName()`. Fixed in "Aim at a surface's spaces and
  places (0158)" (2026-12-27): the modifiers are `Left Ctrl`, `Left Shift`, `Left Alt` and
  `Left GUI`.
- **2026-12-27: The guide's SDL example lost a chord's modifiers on the way to Dear
  ImGui.** From the Mote session: the example set a key event's `key` only, and ImGui's
  SDL3 backend reads the modifiers from `key.mod` and the key from `key.scancode` too, so
  `Ctrl+S` reached ImGui as a bare S. Fixed in the same commit: the example sets the
  scancode, and `mod` from the event's modifiers.
- **2026-12-27: `window_list` named a surface but didn't give its size.** From the Mote
  session: `'world' (thread game-loop)`, when an agent aiming a click wants the width,
  height and pixel ratio. Fixed in the same commit: `window_list` reads the size, spaces and
  places on the surface's thread. The session also worked out where an ImGui button was
  from ImGui's layout and a debug print, which `window_screenshot` for a surface
  ([0158](design/0158-input-for-an-application-without-qt-gui.md), D5) will spare.

- **2026-12-27: `sonde start` and `sonde status` take a Sonde::Embedded application for
  one that doesn't answer.** Found by a session embedding Sonde in Mote, a game engine in
  plain C++, and reproduced with `examples/plain-server`: with `"local": "plain-{instance}"`
  and `"http": "{instance}"` in `.sonde/config.json`, `sonde start` waited out its timeout
  and said `not listening on local socket plain-cabin-remember-leaf, … (does it call
  listenFromEnvironment()?)`; `sonde status` said the socket's holder `doesn't answer`; and
  `sonde tools` without `--local` found no endpoint file. `sonde --local
  plain-cabin-remember-leaf call app_info` said `Unknown tool: app_info`: only Sonde::Gui
  registers `app_info`, and `sonde` asks it to learn that an application answers and which
  port it took. Fixed by design [0156](design/0156-app-info-without-a-gui.md): `app_info` in
  Sonde::Core, in "Answer app_info without a GUI (0156)" (2026-12-27).
- **2026-12-24: an optimised build with GCC 16 fails on a false warning.** On Fedora 44 (GCC
  16.2, `RelWithDebInfo`): `src/core/elfsymbols.cpp:69`, "memcpy forming offset [1, 7] is out of
  the bounds [0, 1] of object QByteArray::_empty" (`-Warray-bounds`), an error in Sonde's
  build. The copy is made only when there is something to copy, so nothing is wrong at run
  time. Since 1.23.0; it is the only warning there. CI and `docker-test` build with GCC 14.
  `cmake --compile-no-warning-as-error` gets past it. Fix: write the copy so that GCC sees
  its bounds, and build with a newer GCC in CI.
  The warning is gone since "Say that a call crashed the application, and where (0153)"
  (2026-12-24), which reads the file straight into the table: the same build there has no
  warnings.
  Fixed by "Build with GCC 16, optimised, in CI" (2026-12-26): CI's gcc job builds everything
  so on Fedora 44 and runs the unit tests. Two more false warnings, in tests, had come since,
  and some tests relied on an unoptimised build, or on where Debian's Qt logs.

- **2026-12-25: a crash while the application starts leaves no record.** Sonde puts its
  crash handlers in on the main thread's first turn of its event loop, so that an application
  that installs its own as it starts keeps them. With
  `SONDE_THREADED=1` the server already answers before that, and a crash then gets "There is
  no record of a crash": a slow macOS CI runner showed it, in the smoke test's crash during a
  call, which sent the signal after a `ping`. The test waits for the main thread now.
  Without `SONDE_THREADED=1` it is the same: a widgets application that crashed 2.5 s after it began
  to listen, just before `exec()`, gave the call in progress "there is no record of a crash" either
  way (macOS). [The guide](guide/agent-loop.md#the-application-crashed) says it since "Say what a
  drag's end counts from, and that a start-up crash leaves no record" (2026-12-26).
  Fixed by "Record a crash while the application starts (0155)" (2026-12-26): Sonde
  records from when it listens (design [0155](design/0155-a-crash-while-it-starts.md)).

- **2026-12-26: `input_drag` doesn't say that its end counts from the window.** With an
  `object`, `x` and `y` count from the object's corner, but `toX` and `toY` from the window's,
  unless there is a `toObject`. Their descriptions are only "End X." and "End Y.". A guide agent
  in the tour sent `{"object": "levelSlider", "x": 167, "y": 21.5, "toX": 247, "toY": 21.5}`,
  all four counted from the slider, and the drag missed it. The answer said so, and gave both
  points in the window.
  Fixed by "Say what a drag's end counts from, and that a start-up crash leaves no record"
  (2026-12-26): the descriptions say it, with as many bytes cut from the tool's own, and so does
  [the guide](guide/tools.md#driving-the-application).

- **2026-12-25: a stall names each thread it couldn't sample, with the same reason every time.**
  In [tour run 9](field-tests/tour-runs.md#runs-8-and-9-after-1250), `event_wait {"sources":
  ["stalls"], "limit": 1}` during `app_freeze {"ms": 15000}` answered with 14.2 kB: 25
  threads, `llvmpipe-0` and on, each with "the thread didn't take the signal in time (it may
  block it)", in `data` and again in `message`. Fix: in the message, give the reason once with
  the names after it, as for the idle threads (`formatThreads()` in
  `src/core/stackcapture.cpp`), and number runs of like names: `llvmpipe-0` to `-11`.
  Fixed by "Fix what tour runs 8 and 9 found" (2026-12-25), in the message; `data` still has
  the reason for each thread.

- **2026-12-25: nothing says which of several actions a shortcut would trigger now.** In a
  field test, a text editor had an action for Ctrl+F in each split view, and the agent
  suspected that two were active at once, in which case Qt triggers neither. `input_keys`
  names the action that fired, afterwards; `action_list` gives shortcuts and whether an
  action is enabled, but not which widgets an action answers in, whether the focus is in one
  of them, or that two clash. It read the source instead, and the suspicion stayed unproven.
  Worse, when two do clash, `input_keys` shows the first as `(shortcut) QAction#...`, as if it
  had fired; only Qt's own warning in the log says otherwise. Fix: design
  [0154](design/0154-which-action-a-shortcut-triggers.md).
  Fixed by "Say which action a shortcut triggers (0154)" (2026-12-25).

- **2026-12-25: a crash reply names `_start` when no function of the application's is on the
  stack.** A SIGSEGV sent to an application idle in its event loop, during an `event_wait`:
  "Where: __syscall_cancel_arch (libc.so.6), ..., in _start (the application)". `_start` is in the
  application's file, so it counts as the application's, and says nothing. Fix: leave out
  the C runtime's start-up functions when choosing the application's frame.
  Fixed by "Leave the program's start out of a crash message (0153)"
  (2026-12-25).

- **2026-12-24: when the application crashes during a call, Sonde says only that the connection
  closed.** In a field test, two of four agents crashed the application with their first fix,
  in the drop of an `input_drag`. The reply said the connection had closed, and the
  application's log had nothing, so both attached gdb, reproduced the drop again and read
  the backtrace.
  The crash's record was there all along: the answer to a call that is cut off doesn't read
  it, and starting the application again removes it. Design
  [0153](design/0153-the-call-that-crashed-it.md) has the answer say it.
  Fixed by "Say that a call crashed the application, and where (0153)" (2026-12-24).

- **2026-12-24: on a Mac, the first SIGSEGV that is sent to an application doesn't end it.**
  Trying design 0153 with acme-orders: `kill -SEGV PID` left it running and answering calls,
  with a `NAME.crash` beside its socket, and only a second one ended it. Sonde's handler
  returns so that a fault happens again, and macOS gives a sent signal a fault's code, with
  no sender. Fixed in "End the application on a fault's signal that is sent, on macOS"
  (2026-12-24), on Apple silicon: the thread's exception state says that it was in a system
  call. On an Intel Mac, where this can't be tried here, it is as before.

- **2026-12-24: a library of one's own in a system folder is taken for the system's.** Trying
  the events' stacks on a large application whose framework was built from source and
  installed over the distribution's, in `/lib64`: a window's event said "through
  QMenu::exec()" without "by", and the framework's frames were offsets, though the library
  had its symbols and debug information. `isLibraryModule()` goes by the folder.
  `sonde symbolize -` on the event's JSON named the frame, with its file and line. In a
  field test the same day, it sent agents to gdb: two of three that asked for an event's
  stack got 45 and 50 frames folded, their own framework's among them, and set breakpoints
  to see those frames. Nothing in the reply said how to get them. Fixed in "Keep the frames
  of a library built here, wherever it is installed" (2026-12-24): on Linux, such a library
  that isn't stripped is one's own.

- **2026-12-24: stall replies are large again, now that their frames have names.** In
  [tour run 7](field-tests/tour-runs.md#run-7-1240), one 1.2 s stall in a debug build on
  Linux made `event_wait {"sources": ["stalls"]}` answer with 11.3 kB, from 7.7 kB in run 6,
  and `app_status` during the next freeze with 11.8 kB, from 10.3. Since design
  [0150](design/0150-the-code-behind-an-event.md) the application's own frames have names
  there. A sample's top five library frames are kept, and in a debug build those are
  often templates, such as `std::enable_if<…>::type std::swap<long long>(…)`, above the
  application's own function, `prepareBatch()`. The stacks are also in both `message` and
  `data`, and 10.1 kB of `app_status`'s reply is earlier stalls, which the agent had
  mostly read already. Fixed in "Keep two library
  frames above the application's, and one stall's stacks (0152)" (2026-12-24): design
  [0152](design/0152-a-stall-in-fewer-frames.md).

- **2026-12-24: a recorded drag of a slider starts outside its handle, and a button's click
  names `#label`.** Trying the tour's chapter 7 with a recorded turn and a real mouse, after
  [tour run 7](field-tests/tour-runs.md#run-7-1240), gave `input_drag({"object":
  "#levelSlider/SliderHandle", "x": -71, …})` and `input_click({"object": "#label"})` for the
  Reset dial button. The recorder worked out where a press was at its release, when the
  handle had moved, and Qt names the text in each of its buttons "label". Fixed in "Fix what
  tour run 7 found" (2026-12-24).

- **2026-12-19: no call stack behind an event, so agents leave Sonde for gdb.** In the
  same test, four Sonde runs saw the event that mattered (focus moving to the wrong
  widget, a view becoming active) in `event_read {sources: [focus]}` or a signal trace,
  then attached gdb, or logged a backtrace and rebuilt, to learn what caused it: the focus
  event says where focus went and why (the reason), not from where in the code. Stack
  samples exist for stalls only. Fix: an opt-in stack on focus events and on
  `signal_watch` emissions (the main thread's stack at the moment, symbolised as the stall
  samples are); it needs a design, for its cost and for where the symbols come from.
  Design 0134's measurement (2026-12-20) again: two of three runs on a drag bug used gdb
  on `QMenu::hideEvent` to learn what closed a menu, and one asked for a watch for what
  hides or destroys a widget, covering widgets created after it starts.
  Focus events and watched signals name the code that caused them since "Name the code
  behind an event (0150)" (2026-12-23), with the whole stack in `event_read`
  ([0150](design/0150-the-code-behind-an-event.md)). The watch followed in "Say which
  code shows, hides and deletes a window (0151)" (2026-12-23): the `windows` source, and
  `signal_watch` of `visibility` ([0151](design/0151-who-closed-that-window.md)).

- **2026-12-22: `object_inspect` with `properties` leaves out the object's thread.** In tour
  runs 5 and 6, the guide asked `object_inspect {"object": "processor", "properties":
  ["objectName"]}` to see that `processor` lives on `tour-worker`, and the reply had only the
  name. Without `properties` it has the line `thread: tour-worker`. Fixed in
  "Fix what tour run 6 found" (2026-12-22): the short reply has that line too.

- **2026-12-22: a `handover` event's `steps` name a click on a cell `cell_click`,** which no
  tool is called. The event's message has it as `model_locate` and `input_click`, since "Fix
  what the tour runs found" (2026-12-22); its data didn't (tour run 6). Fixed in
  "Fix what tour run 6 found" (2026-12-22): the step has those calls as `script`. Its `call`
  stays, as a program may read it already.

- **2026-12-22: a stall's replies are large, and say it twice.** One 1.2 s stall in the
  tour (a debug build on macOS) is 17.6 kB of compact JSON, with its samples in both
  `message` and `data`. `app_status` repeats every recent stall in full, and `sonde
  symbolize` prints every stall in the buffer, with no way to ask for the last. Fixed in
  "Make stall replies smaller (0149)" (2026-12-22) as
  [0149](design/0149-smaller-stall-replies.md) decided.

- **2026-12-22: Sonde makes Qt log "fontInfo: item has no JS engine".** Tour run 5: most
  inputs' replies list, under "Logged:", `QML IconLabel (parent or ancestor of
  MnemonicLabel): fontInfo: item has no JS engine`. Nothing in the application logs it. In
  `examples/tour`, `state_snapshot {"root": "levelView"}` alone adds one: it reads
  every property, and the getter of a text's `fontInfo` warns, apparently because the
  label inside a button is made without an engine. It goes to the application's own log too,
  and `event_wait {"minLevel": "warning"}` finds it instead of the application's warning.
  Fixed in "Fix what tour run 5 found" (2026-12-22): `fontInfo` of a text with no
  engine isn't read by snapshots, comparisons and `object_inspect`.

- **2026-12-22: `input_drag`'s `x` and `y` aren't what its description says.** They are
  "in window coordinates", but with `object` they count from the object's corner, while
  `toX` and `toY` stay in window coordinates. In tour run 5 the guide passed the middle
  that `input_move` had given and got "Point (1265, 456.5) is outside". Fixed in "Fix what tour run 5 found" (2026-12-22): the description of every pointer tool says it, and so does the error when
  an `object` was given.

- **2026-12-22: `qml_eval`'s "is not defined" doesn't name the ids it could have used.** In
  tour runs 4 and 5 the guide wrote `levelSlider.value`, an `objectName`; the id is
  `slider`. The error says that ids of the file are in scope, but not which. Fixed in "Fix what tour run 5 found" (2026-12-22): the error gives the id of the object with that `objectName`, or says to
  give the object as `object`.

- **2026-12-22: an input that changes only the status bar says "Nothing changed in the
  window".** Checking the tour runs' findings: in `examples/tour`, `input_click {"object":
  "addButton"}` with the name field empty shows "Type a name first" for 3 s, and the reply
  says "Nothing changed in the window." `QStatusBar::currentMessage()` isn't a property, so
  the comparison doesn't see it, and neither do `object_inspect` or a snapshot. An agent
  is told that nothing happened where a person sees the application answer. Fix: count the
  status bar's message among what an input's comparison and `object_inspect` read. Fixed in "Fix what the tour runs found" (2026-12-22):
  the comparisons and `object_inspect` give it as `currentMessage`.

- **2026-12-22: "show me" lists a step as `cell_click`, which isn't a tool.** The
  `handover` event says to call the same tools to reproduce the turn, but a click on a
  table's cell is printed by the recorder's own name for it (`showedSteps()` in
  `src/gui/handover.cpp`). `sonde record`'s script already turns it into `model_locate` and
  `input_click` (`stepLine()` in `src/core/reproscript.cpp`). Fix: print the same there. Fixed in "Fix what the tour runs found" (2026-12-22): the
  event's message prints the script's line.

- **2026-12-22: `layout_explain` gives a size hint of -1 without saying what it means.**
  A widget with no layout and no hint of its own, such as the tour's `tagsRow`, has
  `"sizeHint": {"width": -1, "height": -1}`. Fix: a note that it has no size hint. Fixed in "Fix what the tour runs found" (2026-12-22),
  with a finding that says so.

- **2026-12-22: the fuzzers hadn't built since 2026-12-10.** `python3 tests/fuzz/run.py`
  failed twice over while adding a target for crash records: its image has no git to fetch
  QuickJS with, and `fuzz_jsonrpc` called `createSession()` as it was before design 0081.
  Once it built, its check refused the empty response of a cancelled call, which is right
  since design 0074. All three are fixed, but nothing in CI builds the fuzzers, so they can
  break unseen again. Fix: a CI job that builds them and runs each on its seeds.
  Fixed in "Build the fuzzers in CI, and run them on their seeds" (2026-12-22).

- **2026-12-22: a crash in C++ that JIT-compiled QML called shows nothing below the JIT.**
  Found while designing how a crash is unwound, with a small program outside Sonde: on
  Linux, `backtrace()`, which Sonde's crash handler uses, stops at code that Qt's QML
  engine compiled at run time (`QV4_JIT_CALL_THRESHOLD=0` makes it compile everything).
  `sonde` then names the crash, but not what led to it. Fix: design
  [0147](design/0147-unwinding-a-crash-afterwards.md).
  Fixed in "Unwind a crash from its record, not in its handler (0147)" (2026-12-22).

- **2026-12-22: on Windows, `input_drag` freezes an application that starts a `QDrag`.** On
  CI's Windows runner, with Qt 6.8's `windows` platform, `input_drag` from a widget that
  calls `QDrag::exec()` didn't come back: no timer of the application fired for 5 s, and
  the call wasn't answered. Before it starts the drag, Qt waits for a `WM_MOUSEMOVE`
  (`startDoDragDrop()` in `qwindowsdrag.cpp`), and Sonde's input makes none, so it lasts
  until someone moves the real mouse. The guide says only that the drag can't be driven.
  A `WM_MOUSEMOVE` with no button, posted to the window from another thread, ended it at
  once: `exec()` returned without a drop, and the next `input_click` worked. A fix: Sonde
  posts that itself while a drag's step doesn't return:
  [design 0146](design/0146-a-drag-that-waits-for-the-mouse.md).
  Fixed in "End a drag that waits for the real mouse on Windows (0146)" (2026-12-22).

- **2026-12-21: a spec that matches an action of a deleted menu picks it over the one
  in the open menu.** Checking design 0144 in Dolphin (X11): a second drag into the
  location bar's folder menu, ending on `QAction[text=target2]`, was cancelled. Dolphin
  parents each menu's actions to the location bar's button and keeps them after the
  menu is deleted, so the spec matched two actions, and "the first visible one"
  (`choose()` in `src/core/objecttree.cpp`) was the old one: an action's `visible`
  stays true when no menu shows it. The reply said so ("matched 2 objects; used …,
  the first visible one. Others: …"), and the cancel dropped nothing. Fix: when a spec
  matches several actions, prefer one shown in a visible menu, menu bar or toolbar,
  which Sonde::Gui knows and Core doesn't. Fixed in "Find
  the action on screen when a spec matches several (0145)" (2026-12-21), design
  [0145](design/0145-the-action-that-is-on-screen.md).

- **2026-12-20: `input_drag`'s `via` and `toObject` can't name a popup the drag opens.**
  In design 0134's measurement, a drag held over a location bar's arrow until its folder
  menu opened, then went on to an entry in that menu. Every point is resolved when the
  call starts, and must be in the start window (`resolveVia()` in
  `src/gui/inputtools.cpp`: "via[i] is in another window than the start"), so the
  entry had to be given as coordinates guessed from where the menu would appear; two of
  three runs said so. Fix: resolve a point when the drag reaches it, after the hold
  before it, and allow a popup of the start window. Fixed in "Let
  input_drag go on into a menu it opens (0144)" (2026-12-21), design
  [0144](design/0144-a-drag-into-a-popup.md).

- **2026-12-21: when another of the application's windows has the focus, the window
  manager may refuse Sonde's activation.** Checking design 0141 in Dolphin on X11 under
  Openbox, with the focus in a window the same application opened (`ui_open`): the
  drag's `requestActivate()` on the main window was ignored, so after the 500 ms wait the
  drag ran in the inactive window, and Qt ignored its QDrag (no source). `input_keys`
  `Escape` left the focus on the other window too, so the keyboard tools have had this
  since 0079. Fix, to decide in a design: when the platform hasn't activated the window
  by the end of the wait, make it active inside Qt for the call, and give the focus back
  to the window that had it.
  That window didn't accept focus (`ui_open` without `acceptFocus`), and `xdotool
  windowfocus` goes around the window manager, so the check was repeated (2026-12-21):
  with a window opened with `acceptFocus: true` and focused by a click through Openbox,
  the drag's activation was refused the same way. Design
  [0142](design/0142-when-the-platform-refuses-activation.md) proposes the fix.
  Checking 0142's implementation in Dolphin showed that the platform was never asked:
  `ui_open` gives its windows the application's window as transient parent, and
  `QWindow::isActive()` is true for a window whose transient child has the focus, so
  `whenActive()` took the main window for active and went on at once. The QDrag had no
  source because the focus was in a Qt Quick window, so `QApplication::activeWindow()`,
  which names widget windows only, was null. With a second window that had no transient
  parent, Openbox granted the activation and the drag started. So the entry's title is
  wrong: the window manager didn't refuse; Sonde took a window whose transient child has
  the focus for the active one. 0142 is withdrawn; design
  [0143](design/0143-a-window-whose-dialog-has-the-focus.md) proposes the fix. A spike
  showed the keyboard tools miss a window's shortcut the same way while one of its
  dialogs has the focus.
  Fixed in "Activate a window whose dialog has the focus before keys and drags (0143)"
  (2026-12-21): a window counts as active only when it is Qt's focus window, so Sonde
  asks the platform to activate it, and Openbox does.

- **2026-12-21: `input_drag` can't drag in a KDE file view whose window isn't active.**
  Checking design 0140 in Dolphin, with the keyboard focus in another window: every move
  made a QDrag with no source, parented to `QApplication::activeWindow()`, and Qt ignored
  them; the reply now says so. A person's press activates the window first; Sonde's
  doesn't, though its keyboard tools make a window active inside Qt for the call
  ([0079](design/0079-activating-a-window-inside-qt.md)). Fix: make the drag's window
  active inside Qt for the call, as the keyboard tools do, when the application is in the
  background; it needs a design, since the application then sees its window gain and
  lose focus during a drag.
  Fixed in "Make input_drag's window active inside Qt from the background (0141)"
  (2026-12-21): `input_drag` now makes the window active inside Qt for the call, as the
  keyboard tools do ([0141](design/0141-a-drag-from-the-background.md)).

- **2026-12-20: "No QDrag started" gives no reason when the same steps had started one.**
  In the same measurement, one run sent the same `input_drag` four times (a press on a
  file in Dolphin's view, then `via` to the location bar). The first and last started a
  QDrag; the two between, after xdotool drags and gdb had been run against the
  application, replied "No QDrag started: the application got a press, moves and a
  release." The run guessed that the window wasn't active, and restarted. Fix: when no
  drag starts, say what may have stopped it: the window inactive, the press not on what
  it hit, the moves shorter than the platform's drag distance.
  Fixed in "Say why no drag started (0140)" (2026-12-21): the reply names the first of a
  drag's needs Sonde's events didn't meet, or says they met all of them. Checking it in
  Dolphin found the likely cause: its file view parents its QDrag to
  `QApplication::activeWindow()`, which is null when its window isn't active, and Qt
  ignores a QDrag with no source. Sonde didn't see such a QDrag at all; the reply now says
  the application made one, and where the keyboard focus was
  ([0140](design/0140-why-no-drag-started.md)).

- **2026-12-20: a crash shows only as "not running".** In the second KDE field
  test, three runs' applications crashed (a fix that closed a menu inside its own drop
  handler).
  `sonde-bridge` answered "The application is not running (it may be restarting or have
  crashed); waited 15 s for it." and the runs attached gdb and repeated the steps to
  learn that it had crashed, and where. Fix: where Sonde started the application
  (`sonde start`), say that it exited, with its signal or exit code, and the end of its
  log.
  None of the three was started by `sonde start`, so only something that works however
  the application was started would have helped. Design:
  [0139](design/0139-saying-that-the-application-crashed.md).
  Fixed in "Say that the application crashed, and where (0139)" (2026-12-21): on Linux
  and macOS the bridge, `sonde` and `sonde status` say "The application (pid N)
  crashed: SIGSEGV, …" with the top frames, and `sonde symbolize NAME.crash` names them.

- **2026-12-21: Sonde's own comparison after an input counts as the application freezing.**
  In PR 159's Windows MSVC job (a Debug build), `stress.js repeat 30` in the smoke test
  failed "the UI never froze": the main thread was blocked for about 277 ms. The stack
  sample put the block in Sonde, not in acme-orders: `InputChanges::report`, reading
  property values for the walk after the input (`takeSnapshot`, `propertyValues`,
  `geometryToJson`), inside `input_keys` (197 ms) and `input_text` (174 ms). That walk
  takes the same objects as on master, or fewer, and it hasn't failed this check in the
  40 earlier CI runs, so the comparison is close to the stall threshold in a Debug
  Windows build rather than slower in this change. Sonde reports its own work on the GUI
  thread as the application's stall. A fix could time the comparison and give it up past
  a budget ("Not compared: it took too long"), or leave Sonde's own calls out of a stall
  the way the stall's message already names them.
  Design: [0138](design/0138-how-long-an-input-may-compare.md).
  Fixed in "Give an input's comparison a time budget, and compare values as read (0138)"
  (2026-12-21): a walk compares values as read and turns only the changes into text, and
  a window that takes longer than 100 ms to read before the input isn't compared.

- **2026-12-20: every input reply in a large application says "Not compared".** In the
  KDE field test, each input reply in Kate and Dolphin ended "Not compared: 501 objects
  in …, more than 500; to see what changed, use state_snapshot and state_diff."
  (`kMaxInputObjects`, `src/core/inputchanges_p.h`), and two runs called it noise. Fix:
  compare only the window that got the events, or say it once in a session.
  Fixed in "Compare what can be seen of a large window after an input (0137)"
  (2026-12-20): most of such a window is under hidden widgets and in QActions, which
  the comparison now leaves out; Kate's window goes from 626 objects to 164
  ([0137](design/0137-what-an-input-compares-in-a-large-window.md)).

- **2026-12-19: the `sonde` command inside a container gives no hint about `--local`.**
  In the same test, `sonde app_info` run inside the application's container, where the
  server listens on the local socket `kde-mcp`, said "nothing is listening at
  127.0.0.1:8765" in one run and asked for a `.sonde/config.json` in another, while the
  MCP tools (through `sonde bridge --docker`) worked; `--local /tmp/kde-mcp` was the
  answer. Fix: when nothing is configured and the default HTTP endpoint refuses, say
  which configuration was looked for, and list the local sockets found (as `sonde bridge
  --docker auto` finds them), with the `--local` to use.
  Fixed in "Name Sonde's local sockets when sonde finds no server (0136)" (2026-12-20):
  the refusal says where `sonde` looked and names the sockets Sonde's servers listen on,
  with the `--local` for each; a record beside each socket keeps other programs' out,
  which on a desktop are many ([0136](design/0136-pointing-to-the-local-socket.md)).

- **2026-12-20: gdb stops on the stack samples' signal.** In the KDE field test and
  design 0134's measurement, seven runs attached gdb to an application with Sonde, and
  each stopped on `SIG37` (Sonde's `SIGRTMIN + 3`, `src/core/stackcapture.cpp`) until it
  found `handle SIG37 nostop noprint pass`. The guides name the signal
  ([stack samples](guide/tools.md#where-the-main-thread-was-stack-samples)) but not what
  it does to a debugger. Fix: a line in the guide and the skill on debugging alongside
  Sonde (the `handle` command, or `SONDE_STACK_SAMPLES=off`).
  Fixed in "Sample with SIGURG, which debuggers pass through (0135)" (2026-12-20):
  samples use `SIGURG`, which gdb passes through by default, as Go's runtime does for its
  own signal; `SIGRTMIN + 3` only when the application handles `SIGURG`, and
  `app_status` says so ([0135](design/0135-stack-samples-a-debugger-lets-through.md)).

- **2026-12-19: agents don't trust `input_drag` with a real drag, and it can't wait over a
  target.** In the second KDE field test, all three Sonde runs on a drag-and-drop bug
  drove the drag with xdotool instead, each saying `input_drag` "probably" sends
  synthetic events that wouldn't start the application's drag; none tried it. The tool's
  description ("Press, move in steps, and release: for sliders, scrollbars, splitters,
  selections and dragging items") says nothing about `QDrag::exec()`; only the skill's
  `references/driving.md` does, and none of them read it. Behind the belief is a real
  limit: the bug needed the pointer held over a button until a menu opened on hover, and
  `input_drag` has `steps` but no pause. Fix: say in the description whether a
  `QDrag::exec()` drag is dropped (and on which platforms), and add a hold, such as
  `holdMs` at the end point before the release, or waypoints with pauses.
  Fixed by design 0134 in "Report the application's drag, and let a drag hold on its
  way (0134)" (2026-12-20): the description names `QDrag`, the reply says where the drag
  went, and `via` holds over points. Measured again with three runs: one used
  `input_drag` with `via` throughout and called it the most helpful tool; the other two
  read the new wording, "they drop a drag the application starts", as "discard it", and
  used xdotool. "Drop" means both. Reworded in "Say that input_drag carries an
  application's drag to the end, not that it drops it" (2026-12-20): the drag "is carried
  to the end and released there".

- **2026-12-19: an input's "Logged:" lists a stall that ended before the input.** Running
  `python3 tools/check.py pre-push`,
  `InputLogged.WarningsComeFirstAndTheRestAreInEventRead` failed: the fixture's
  `buildForm()` blocked the main thread for 295 ms (font loading, from 56.703), the click
  came after it ended (its log lines at 57.110), and the stall event, reported at 57.200,
  was listed first under the click's "Logged:" as a warning. `InputEvents::report()`
  (`src/core/events.cpp`) takes every event whose sequence is after the one recorded when
  the input began, and a stall's event is added only when the stall is reported, after it
  ends. An agent's click just after a freeze is told the click froze the application. Fix:
  record the time the input began, and leave out a `stalls` event whose `beganAt` plus
  `blockedMs` is before it. Fixed in "Leave a stall that was over before an input out of
  what it logged" (2026-12-19), by that rule: a stall that began a sampler tick or more
  before the input, and whose `blockedMs` ended before it.

- **2026-12-19: every input crashed Konsole.** In a field test's dry run, with Sonde
  1.20.0 injected into Konsole on Fedora 44, every `input_click`, `input_text` and
  `object_invoke` ended with "closed the connection before answering": the comparison
  of 0130 read every property in the window, and `KCodecAction::currentCodecName()`
  dereferences a null action. The agent fell back to xdotool.
  *Fixed* by "Read only Qt's and QML's properties around an input (0133)" (2026-12-19):
  the comparison reads the properties of Qt's own classes and QML's; inputs then went
  through in Konsole.

- **2026-12-19: Sonde 1.20.0's `libsonde-inject-quick.so` didn't link on Fedora 44,
  aarch64.** Building a static Sonde with GCC and Qt 6.11.3, the linker refused
  `qrc_sonde_instruments_init.cpp.o` ("relocation R_AARCH64_ADR_PREL_PG_HI21 ... recompile
  with -fPIC"): `src/inject` made Sonde::Quick position-independent but not the object
  library `qt_add_resources` makes for its instruments, whose objects are linked into the
  shared library directly. Ubuntu's and Debian's GCC default to PIE, which hides it:
  built with `-fPIE`, the old rules linked on aarch64 too, so CI on an arm runner
  wouldn't have caught it either.
  *Fixed* by "Build the inject parts' resource objects position-independent" (2026-12-19):
  `src/inject` sets it on each library's `SONDE_RESOURCE_TARGETS` too, the
  `OUTPUT_TARGETS` the install rules already carry.

- **2026-12-18: a release build following the guides still fetched and built Sonde.**
  Following for-agents.md in a clean, offline container, the release build (with
  `MYAPP_ENABLE_MCP` off) still cloned Sonde and downloaded QuickJS at configure time,
  failing without internet access, and with QuickJS given compiled all of Sonde in 177
  steps, `sonde-viewer` and the injection libraries included. Nothing of it shipped,
  since Sonde adds no install rules as a subproject, but the guides put
  `FetchContent_MakeAvailable` outside the option that links it.
  *Fixed* by "Add Sonde inside the build option, and say when SONDE_LOCAL named the socket" (2026-12-18): for-agents.md
  and using.md add it inside the same `if()`, and say why; the release build then
  configured offline and built the application alone, in 4 steps.

- **2026-12-18: `SONDE_LOCAL` in the environment sent calls to another socket than
  `sonde restart` had just reported.** In a container whose image sets
  `SONDE_LOCAL=acme-orders-mcp`, `sonde restart` started the application on the
  project's socket and printed `ready:`; the next `sonde tools` said only "nothing is
  listening at the local socket 'acme-orders-mcp'". The precedence is documented, but
  the message didn't say where the name came from.
  *Fixed* by "Add Sonde inside the build option, and say when SONDE_LOCAL named the socket" (2026-12-18): the
  message now ends "(from SONDE_LOCAL)" and, in a project, says that the variable comes
  before the project's endpoint and that unsetting it reaches the application
  ([agent-loop.md](guide/agent-loop.md#3-choose-how-the-agent-connects)).

- **2026-12-18: "Nothing changed in the window" after a click that worked.** Rerunning
  the invisible-overlay walkthrough with 0130's replies, the click on Place order that
  placed an order said "Nothing changed in the window.", as did the click the toast
  swallowed: placing an order only writes a log line. The delivery lines tell the two
  apart, and the guide says the sentence is about the window only, but an agent could
  read it as "nothing happened". A fix could name the log lines the input wrote, as a
  count with `event_read`'s `sinceSequence`
  ([0130](design/0130-what-an-input-changed.md)).
  *Fixed* by "Say what an input logged in its reply (0131)" (2026-12-18): the click
  that placed an order now ends with `Logged:` and the order's log line, and the
  swallowed click with nothing logged
  ([0131](design/0131-what-an-input-logged.md)).

- **2026-12-17: stress.js's "the UI never froze" fails when Windows CI's disk is slow.**
  In PR 135's Windows MSVC job, `stress.js repeat 30` in the smoke test (run with
  `SONDE_THREADED=1`) failed: Sonde's stall detector saw acme-orders' main thread
  blocked for about 481 ms. The stack sample put the block in `placeOrder()`'s
  `qCInfo`, below Sonde's message handler and Qt's, in the debug C runtime's write to
  stderr, which `sonde run` sends to `app.log` with `QT_FORCE_STDERR_LOGGING` on Windows.
  Re-running the job passed. Sonde reported a real stall correctly; the check is what's
  fragile: the application logs synchronously to a file on its GUI thread, and on a
  loaded runner one write can take longer than the stall threshold. The planted
  application can't change, so a fix belongs to the smoke test or to how `sonde run`
  writes the log: for example, a pipe that `sonde run` drains to the file, so a slow
  disk doesn't block the application. Making the check ignore the stall would hide what
  it is for.
  Fixed in "Write the application's log through a relay (0128)": the application writes
  to a pipe, read by a process of `sonde`'s own that writes the file
  ([0128](design/0128-the-application-log-without-waiting-on-the-disk.md)).

- **2026-12-17: a first-time user's build warns, and the README doesn't say how to build.**
  Following the "try it" paths from a fresh clone of v1.19.0, as a reader of a public
  post would: the README's "Try the tour" said "Build Sonde (below)", and nothing below
  says how; an application adding Sonde with using.md's FetchContent block got Qt's
  warning, twice, that the target `Qt6::Network` doesn't exist, since Sonde finds Qt in
  its own directory scope; and a fresh build of Sonde on Linux with GCC printed 20
  warnings, one for each of Sonde's C++-only warning options on each of QuickJS's four C
  files. The tour itself held on macOS and Linux (`sonde run tour.js`). Fixed in "Build
  Sonde cleanly for a first-time user": the README has the two commands, Sonde's found
  targets are global when it is part of another build, and QuickJS gets none of Sonde's
  warning options.

- **2026-12-17: `layout_explain` says a widget in a nested layout isn't in a layout.**
  Found by a run of the [whole-change test](field-tests/changes.md), and checked on
  acme-orders: `sonde layout_explain '{"object":"#couponEdit"}' --json` gave `inLayout`
  as the window's `QVBoxLayout`, with `"index": -1` and "this widget is not managed by its
  parent's layout", though the line edit is in a `QHBoxLayout` row of a `QFormLayout`
  inside it. `QLayout::indexOf()` doesn't look into nested layouts. Fixed in "Find a
  widget's layout among nested layouts in layout_explain": the parent's layout and those
  nested in it are searched, and `inLayout` is the one that holds the widget, with its
  index.

- **2026-12-16: an agent can't learn what a button does without pressing it.** In the
  guidance test's `users-copy` task ([field test](field-tests/guidance.md)), a Sonnet
  agent told not to touch the user's running copy said the Greet button's `clicked()`
  connections weren't visible, and asked to press it. It was right: no tool lists what a
  signal is connected to. `signal_watch` and `signal_trace_start` count connections
  (`connected`) only at an emission, so the button has to be clicked first. A fix: a
  read-only listing of an object's signals and their receivers, each receiver's object
  and, where Qt keeps one, its method. Lambdas and member-function pointers have no
  method name (as with `slots`, above), but the receiving object is still known. Fixed by
  `object_inspect`'s `connections` (design [0125](design/0125-what-a-signal-is-connected-to.md)):
  on the widgets demo, `"filter": "clicked", "connections": true` shows `clicked(bool)`
  calling a lambda in `MainWindow::MainWindow()` of `QMainWindow#mainWindow`.

- **2026-12-16: `sonde-bridge --wait --wait-timeout 20` refuses a tool call after 2 s.**
  The package test on Windows (MSVC, Qt 6.8) failed now and then with "the installed
  sonde-bridge reaches the application: no answer", the bridge saying only "waiting for
  '\\.\pipe\sonde-package-…'" and "answering the client until the application is there",
  the whole check over in 2 s. The test starts the installed consumer, then the bridge,
  and writes `initialize` and two tool calls at once. `--wait-timeout 20` reads as "wait
  up to 20 s for the application", but a client that has spoken waits only
  `--answer-after`, 2 s by default: then the bridge answers `initialize` itself and
  refuses the tool calls with "not running yet" (design 0038), and the test, which
  looked only for results, reported "no answer". A first start of the freshly installed
  Debug Qt DLLs on a CI runner can take more than 2 s. The test now passes
  `--answer-after 20` and reports the bridge's errors and the application's stderr, as
  does the smoke test's "sonde-bridge when the application exits", which had the same
  race. A fix in the bridge needs a design: an explicit `--wait-timeout` could raise
  the default `--answer-after` to match, since a client that names how long to wait has
  said it can wait that long. The waiting line also carries Qt's error text for a name
  nobody listens on yet, "Invalid name" (on macOS too), which reads as if the name were
  wrong: the bridge could say "not there yet" itself. Reproduced by starting the bridge,
  writing `initialize` and `app_info`, and starting parts-bin 3 s later: the same two
  lines and "The application isn't running yet", and with `--answer-after 20`, the result.
  Fixed in "Hold requests sent before the application is there (0121)": the bridge holds
  such a call, for `--hold` or for as long as `--wait-timeout` allows, and passes it on
  when the application comes; `initialize` keeps its 2 s, since raising it with
  `--wait-timeout` would bring back the MCP client's timeout 0038 fixed. The waiting line
  says "nothing listens there yet" ([0121](design/0121-requests-before-the-application.md)).

- **2026-12-16: a server made after worker threads are running races with them in Qt's
  callback table.** The first `installSignalTools()` in a process (through
  `installIntrospectionTools()`) calls `QInternal::registerCallback()` for the slots'
  queued deliveries (0103), and Qt's table of callbacks isn't guarded: a worker thread
  delivering an event meanwhile reads it while it grows. ThreadSanitizer showed it in 0119's
  first tests, which started a busy worker before the server
  (`tests/tsan/run.py --tests 'WorkerObjects\.ABinding'`, "registerEventNotify" against
  "QInternal::activateCallbacks"). An application that makes its server after its pipeline
  starts would hit it. A fix: register the callback as `QCoreApplication` starts, with a
  `Q_COREAPP_STARTUP_FUNCTION`, as `threadport.cpp` does for its own start, before an
  application usually starts threads; it does nothing until a trace asks for slots.
  It was not new: 0103 accepted the race (decision 3), and the guide said to install the
  tools before starting threads. Fixed in "Register the event callback as Sonde loads
  (0120)": with `SONDE_LOCAL` or `SONDE_HTTP` set, the callback is registered before
  `main()` ([0120](design/0120-registering-the-event-callback-early.md)).

- **2026-12-15: a stall that Sonde's own tool call causes doesn't name the call.** The
  stream player's stalls on Windows CI were `state_snapshot` and `mark_read` themselves,
  but their events' `calls` was empty: it lists only calls Sonde answered early, during
  the stall, that finished after it. Only the stack samples said which tool it was, and
  only where Sonde's own frames have symbols. A fix: a `call` field naming the tool call
  the stalled thread was running, from the server's own record of calls in progress.
  Fixed in "Name the calls a stall was in (0116)" (2026-12-15): the event's `insideCalls` names them
  ([0116](design/0116-the-call-a-stall-was-in.md)).

- **2026-12-15: on a Windows CI runner, some calls against stream-player take seconds.**
  The smoke test's slowest steps ("Show the smoke test's slowest steps, not only its
  sections", 2026-12-15) put most of Windows' 115 s stream player section in the tool
  sweeps: two `mark_read` calls over HTTP took 19 s, five `state_snapshot` calls 12 s,
  and two `mark_read` calls through `sonde-bridge` 9 s. On a Mac they take 1 to 40 ms,
  and `mark_read`'s first answers about 290 kB, `state_snapshot`'s 500 B, so neither the
  work nor the size alone explains it. An agent on Windows would wait as long. The sweep
  now names a call that takes a second, with its answer's size, to find which.
  Fixed in "Keep Windows CI's smoke tests one after the other, and record why" (2026-12-15): the calls were starved, not slow. Each stall was the call
  itself, in Sonde's frames, and its time went in allocating; but on an AMD Milan runner
  the same `state_snapshot` took 0.75 s at best and 23.5 s in the sweep of one run. With
  the two smoke tests run one after the other instead of side by side on the runner's four
  cores, the longest stall there fell to 0.67 s and the section from 123 s to 31 s, at the
  same cost per property value (about 40 µs on Milan in a Debug build, 15 µs on Zen 5,
  3 µs on a Mac). An agent on Windows waits as long only on a machine as overloaded.

- **2026-12-10: `sonde view`'s windows can't be seen over an application with windows of
  its own.** Checking design [0071](design/0071-windows-for-a-process-without-any.md)'s
  phase 2 on ticket-triage's `chores`, a widgets application without Qt Quick: the viewer
  added `ui_open` and the `ui_template` tools, but `chores` lists `window_list` and
  `window_screenshot` itself, so those calls reach the application, which doesn't know the
  viewer's windows. `window_screenshot {"window": "Model: choreList"}` said no window
  matches, though `ui_open`'s reply says `window_screenshot` works on it. A fix: the
  viewer answers `window_list` and `window_screenshot` for its own windows too, adding its
  windows to the application's list; a design of its own, since it changes how a tool the
  application has is answered.
  Fixed in "Answer window_list and window_screenshot beside the application's (0114)": the
  viewer lists and captures its own windows beside the application's
  ([0114](design/0114-the-viewers-windows-beside-the-applications.md)).

- **2026-12-13: a queued member-function slot is named by its class only.** Checking 0103
  on stream-player, `signal_watch` with `slots` on `s1.video.3.scale` recorded each
  delivery to the video buffer as "-> @… Player::VideoBuffer#s1.video.4.buffer (a member
  function of Player::Stage) queued from #1". The slot object's function is one per
  member-function type, so its name says `Stage`, not `input`. A fix: read the member
  function pointer stored after the slot object's header (the Itanium ABI's pair of
  function address and adjustment) and name its address as stack samples do. It needs
  the slot object's layout checked as `QMetaCallEvent`'s is, so it is for a later change.
  Fixed in "Name a queued member-function slot (0113)": the delivery reads "Player::Stage::input(Player::Media const&)"
  ([0113](design/0113-naming-a-member-function-slot.md)).

- **2026-12-14: `sonde` can't list or read resources.** Checking design
  [0111](design/0111-resource-templates.md)'s templates through Sonde, as with any other
  change, there was no command for it: `sonde tools`, `describe`, `call` and `sonde TOOL`
  reach tools only, so neither `resources/list`, `resources/templates/list` nor
  `resources/read` can be tried from the shell. The check went through the conformance
  suite instead, a real MCP client. A fix: `sonde resources` to list resources and
  templates, and `sonde read URI` to print one; new commands, so a design of their own.
  Fixed in "List and read resources from the command line (0112)": `sonde resources`
  and `sonde read URI` ([0112](design/0112-resources-from-the-command-line.md)).

- **2026-12-09: `Server` can't register a resource template.** MCP's conformance suite
  reads `test://template/123/data` from the template `test://template/{id}/data`; Sonde has
  only resources with fixed URIs, so an application can't offer one resource per object
  (a resource per window, say) without registering each. Found by design
  [0089](design/0089-the-conformance-suite.md); the scenario is an expected failure
  marked "API gap". A fix would be a design of its own: `ResourceTemplate` and
  `Server::addResourceTemplate`.
  Fixed in "Offer resource templates (0111)": `Server::addResourceTemplate()`, with
  `{name}` and `{+name}`; the scenario passes
  ([0111](design/0111-resource-templates.md)).

- **2026-12-13: the TSan run can't start on Apple silicon.** Checking a TSan failure on
  [#89](https://github.com/asgeir/sonde/pull/89) with `python3 tests/tsan/run.py --tests
  'SlotsTest'` on an M-series Mac, `docker pull` said "no matching manifest for
  linux/arm64": `ghcr.io/asgeir/sonde-tsan-qt:6.8.5` is built for amd64 only, and TSan
  under emulation is unlikely to work. The report had to come from the run's
  `tsan-reports` artifact. A fix: build the image for arm64 as well in
  `tsan-image.yml`, or say in developing.md that the local run needs an amd64 Linux
  host.
  Fixed in "Build the TSan image for arm64 too": tsan-image.yml builds the image for both
  architectures, each on a runner of its own kind, under the one tag. The arm64 image is
  published once the change is on master.

- **2026-12-14: with a server thread, `event_read` can miss what the last call logged.**
  The Windows job of "Reach a project's socket when it has no URL (0109)" failed the smoke
  check "debug-level category logging captured" with `SONDE_THREADED=1`: `object_set` on
  `colorCombo` logs "Color changed to Blue" on the main thread, and the `event_read`
  straight after found nothing. The log handler queues a main-thread line, the reply
  doesn't wait for it, and `event_read` is answered on the server thread. A spike test
  reproduced it every time on macOS. A fix: record the queued lines just before the reply
  leaves the main thread; a change to threading, so a design of its own,
  [0110](design/0110-a-calls-log-before-its-reply.md).
  Fixed in "Record a call's log before its reply (0110)": the main thread records the
  queued lines just before each reply it sends.

- **2026-12-14: `sonde layout_explain` prints its notes twice.** Checking 0108,
  `sonde call layout_explain` on a pooled delegate printed the two notes as its message,
  then again in the JSON below as `"notes": [...]`: design
  [0106](design/0106-fields-that-repeat-the-message.md) leaves out a string the message
  repeats, not an array of them. A fix: leave out an array whose strings the message
  all contains, as 0106 does for one string.
  Fixed in "Reach a project's socket when it has no URL (0109)": `sonde TOOL` leaves out a
  list of strings the message contains each of, as it leaves out one string (an
  implementation note in [0106](design/0106-fields-that-repeat-the-message.md)).

- **2026-12-13: `sonde call` doesn't use a project's local socket.** Checking 0099 on
  acme-orders in a project whose configuration names only `"local"`, `sonde start` said
  "ready: local socket acme-0099", and `sonde call input_keys` then said "nothing is
  listening at http://127.0.0.1:8765/mcp": without `"http"`, the command falls back to the
  default port, not to the configuration's socket. `--local` needs the name given again
  (`sonde call --local input_click` took the tool's name as the socket's). A fix: with no
  `"http"` and no `--url`, `SONDE_URL` or `SONDE_LOCAL`, use the configuration's
  `"local"`, as `--local` would; a change to how `sonde` picks its server, so a design of
  its own.
  Fixed in "Reach a project's socket when it has no URL (0109)": with no URL in
  `endpoint.json`, `sonde` reaches its socket, checks that it is this checkout's build, and
  says where the name came from when nothing listens
  ([0109](design/0109-a-project-with-only-a-socket.md)).

- **2026-12-12: agents that start before Sonde connects may never use it.** In the same
  rerun three of the four agents that didn't use Sonde said its server was still
  connecting when they started, and they had reproduced the bug with xdotool by the time
  it came up. Three of seven runs used Sonde, against seven of eight in the rerun the day
  before with the same bugs.
  Measured from the transcripts of all 53 KDE runs that had Sonde: the connection was not
  slower. In each group Sonde's waiting text arrived 4 to 9 s after the session started,
  and the application's tools a median 9 to 10 s after the agent ran `./kde start`, of
  which the start script itself sleeps 5 s (median 33 s from the start of the session in
  the field test, 37 s in both reruns). The tools come when the application runs, and the
  agent starts it; "still connecting" is what an agent sees before that. So the drop is
  the agents' choice, on too few runs to say more, not a slower Sonde. Nothing to fix in
  the connection; whether agents use Sonde once it is up is the skill's question (in Open).
  Closed (2026-12-14) with nothing to fix in Sonde: the measurement above found the
  connection no slower, and whether agents use Sonde once it is up is the skill entry's
  question.

- **2026-12-11: a deleted delegate lingers in `object_tree`.** In KClock a removed
  row's delegate stays listed as "(disabled)" until it is destroyed. A fix: mark
  delegates being removed, or leave them out with `visibleOnly`.
  Fixed in "Tell the rows a Qt Quick view let go from live ones (0108)": a delegate
  pooled for reuse, or in its remove transition, is culled but still visible, and
  `input_click` on one clicked the row in its place; `object_tree` now leaves it out
  and names it "(released by its view)", and the input tools refuse it
  ([0108](design/0108-delegates-a-view-let-go.md)).

- **2026-12-11: a stale instance keeps the local socket and nothing says so.** A
  Dolphin left running held `kde-mcp`; the next one started without Sonde and a fixer
  spent time on why the tools had gone. A fix: when listening fails because the name is
  in use, log it where `sonde doctor` and the bridge can report it.
  Fixed in "Say who holds a refused socket name (0105)": the refused copy names the holder in its warning
  and in a record beside the socket; a bridge that reaches a holder that doesn't answer
  says who it is and which copy was refused, `sonde status` says the same, and once the
  holder answers, its first answer to a call notes the newer copy
  ([0105](design/0105-a-name-another-copy-holds.md)).

- **2026-12-13: `signal_unwatch` with `all` dropped a watch's slot counts.** Checking
  0103 on stream-player, `signal_unwatch {"all": true}` said only "Ended 1 watch(es)",
  though one watch had recorded slots, and an unwatch by id gave its counts. A watch also
  never said how many deliveries no hook saw, so 0 recorded read as no receivers. Fixed
  in "Record the slots each signal ran (0103)": each watch with slots is listed with its
  counts, "not seen" included.

- **2026-12-13: "functions and lambdas" read as free functions.** The reply to a trace
  with `slots` said "Direct connections to functions and lambdas aren't seen"; on
  stream-player, whose stages connect `&Stage::input`, nothing was seen, and the line
  hadn't said why. Fixed in the same change: it says "member-function pointers and
  lambdas".

- **2026-12-13: `sonde bridge --docker` can fail without telling the client.** A CI run
  on #80 had a client get no answer to `initialize` from a relay whose container held a
  `sonde-bridge` older than 1.4. The relay fails at once there, and if that came before the
  client's first request, it exited with only a line on stderr. Fixed: a waiting bridge
  keeps the reason and answers the first request with it.

- **2026-12-13: in an embedded server, `model_read` speaks of views.** Checking 0102 on
  plain-server, `sonde --local ps-server tools` listed `model_read` as "Read the rows of a
  view, from its item model or without one, or of a model", and its title is "Read an
  item model", though there it reads only port objects' tables. An agent may not think
  of it for a service's table. A fix: Core's definition says "or a port object's table"
  when it is Core's tool, which costs no words in a Qt application's list.

- **2026-12-11: a custom item view can't be read as text.** Dolphin draws its items in
  a `KItemListView` with no `QAbstractItemModel` and no names on the item widgets, so
  "what order are the files in?" (asked for in every run on one bug) has no answer but a
  screenshot. Needs a design: read `QAccessible` text, or a hook for an application to
  expose its items.
  Fixed in "Read views without a model (0101)": `model_read` reads such a view's rows
  from a rows provider, or from what it tells screen readers. Dolphin's accessible
  interface gives its files in order (checked through `QAccessible` itself, not yet
  through `model_read`; [0101](design/0101-item-views-without-a-model.md)).

- **2026-12-13: `input_text` with `object` said "Focus: unchanged".** Checking design
  0099, typing into an object that didn't have focus reported "Focus: unchanged" and
  the object: the tool gave the object focus before it noted where focus was.
  Fixed in "Fix five small rough edges": focus is noted before the object is given it,
  in `input_keys` too.

- **2026-12-11: `input_scroll`'s `modifiers` and synthetic wheel events aren't
  explained.** Two fixers distrusted Shift + `input_scroll` and checked with real X input
  instead, because it builds the `QWheelEvent` itself and skips the platform's own
  handling of Shift + wheel; one asked whether it goes through that conversion. A fix:
  say in the description that modifiers are set on the event (no key is pressed, the
  pointer isn't moved) and that the event doesn't pass through the platform. (See also
  the entry on `deltaY`'s direction.)
  Fixed in "Fix five small rough edges": the description and the tools guide say the modifiers are set on the event, which enters Qt after the platform's own handling.

- **2026-12-11: `object_at` under a toast gives the overlay.** In KClock,
  `object_at` at a button under a toast returns the full-window `QQuickOverlay`, while
  `input_click` at the same point reaches the button and says so. A fix: skip items that
  don't take the point's input, as `input_click` does.
  Fixed in "Fix five small rough edges": `object_at` passes over the overlay where no popup is, unless a modal one is open.

- **2026-12-10: `input_scroll`'s `deltaY` doesn't say which way is down.** The tool's
  description says only "Notches"; that positive scrolls down is only in the tools guide.
  In the field test I scrolled up from the top, nothing moved, and the false note above
  sent me looking for something covering the view. A fix: "Notches; positive scrolls
  down (or right)" in the schema, weighed against the token budget.
  Fixed in "Fix five small rough edges": "Notches; positive scrolls down" in the schema.

- **2026-12-10: `sonde TOOL --help` says the arguments aren't JSON.** Setting up a field
  test, `sonde window_screenshot --help` answered "the arguments are not JSON, which sonde
  call takes as one object", naming a command that wasn't typed, and not saying that
  `sonde describe window_screenshot` is how to see a tool's arguments. A fix: `--help` (and
  `-h`) after a tool's name prints what `sonde describe TOOL` prints, and the JSON error
  for a tool shortcut names the tool, not `sonde call`.
  Fixed in "Fix five small rough edges": `sonde TOOL --help` prints `sonde describe TOOL`, and the error names the command typed.

- **2026-12-12: two notes that agents called noise.** In the KDE rerun, one agent got
  "Note: '…' matched 2 objects (1 hidden); used …, the first visible one" on every call
  with the same object spec, though the visible one was the one it meant. Another, filtering
  `object_tree` by class with `visibleOnly`, got the long "hidden subtree(s) omitted" list
  after the matches it asked for. A fix to weigh: give the several-matches note once per
  spec in a session, and shorten the hidden-subtree note to a count when `visibleOnly` was
  passed explicitly.
  Fixed in "Read values in fewer calls (0100)": the note comes once a session for each spec, and `visibleOnly` passed gives a count
  ([0100](design/0100-reading-values.md)).

- **2026-12-11: object specs don't find a KDE action by its objectName.** In Dolphin,
  `object_inspect {"object": "renamefile"}` says "No object matches", though
  `action_list` lists the action as `renamefile`; its `@0x…` id works. The action's
  parent is a `KActionCollection`, which isn't in the object tree (see the fixed
  `action_list` entry below). A fix: resolve a name through the actions `action_list`
  already finds.
  Fixed in "Read values in fewer calls (0100)": a spec's first part falls back to the actions shown in menus and tool bars
  ([0100](design/0100-reading-values.md)).

- **2026-12-11: `object_tree` by `className` doesn't say where each match is.** In a
  Dolphin split view, `object_tree {"className": "QScrollBar", "visibleOnly": true}` gave
  four bare ids, with nothing to tell which pane each belongs to; I paired them by
  address while scoring, and a fixer gave up and used screenshots. A fix: print each
  match's parent (or its nearest named ancestor) beside it.
  Fixed in "Read values in fewer calls (0100)": each match is printed with its nearest named ancestor
  ([0100](design/0100-reading-values.md)).

- **2026-12-11: `object_inspect` reads one property, or a substring filter.** Reading a
  scroll bar's `value` and `maximum` took two calls, or a filter that matched other
  properties too; one fixer passed `filter: "a"` to get "most properties". A fix: accept
  a list of property names (and several objects at once).
  Fixed in "Read values in fewer calls (0100)": `properties` takes a list of names
  ([0100](design/0100-reading-values.md)).

- **2026-12-11: a getter that isn't a property can't be read.** Fixers wanted Dolphin's
  `viewPropertiesContext()` and `verticalScrollBar()->isVisible()`; neither is a
  property or invokable, so no tool reaches them. Not fixable in general; the guide
  could say what to try instead (the child object's own properties, as with the scroll
  bar's `visible`).
  Fixed in "Read values in fewer calls (0100)": the error says why, and what to try; the guide has a section on it
  ([0100](design/0100-reading-values.md)).

- **2026-12-11: signal arguments of a type QVariant can't print show only the type.** A
  Dolphin fixer traced the directory lister's `refreshItems` and saw
  `QList<std::pair<KFileItem,KFileItem>>` with no values and no hint why, so it fell
  back to gdb. A fix: say the value can't be shown and why (no `QDebug` or `QVariant`
  conversion), and suggest `object_inspect` on the sender afterwards.
  Fixed in "Read values in fewer calls (0100)": such a value is shown as `qDebug()` prints it, or as `<TypeName: no text form>`
  ([0100](design/0100-reading-values.md)).

- **2026-12-11: `input_scroll` doesn't say when nothing accepted the event.** In the same
  rerun, a scroll at a scroll bar already at its limit was ignored all the way up, and the
  reply listed the whole parent chain, as for an event passed on and accepted. The agent
  read it as a propagation bug. A fix: say "no object accepted it" at the end of the
  chain. The agent also wanted the delivered `angleDelta` and modifiers, and the scroll
  bars' value changes the event caused.
  Fixed in "Say what an input did (0099)", another way: Qt doesn't say whether anything
  accepted it (a spike, 2026-12-13), so `input_scroll` says what moved instead, each
  scroll bar, slider or Flickable whose position changed, or "Nothing scrolled". The
  delivered event's details are still to do.

- **2026-12-12: no direct way to read which widget has focus.** In the 0098 measuring
  runs three agents checking Konsole's focus shortcuts looked for one. One read
  `app_info` after every key, which repeats the whole application summary; one tried a
  `focusWidget` property that doesn't exist; one found `[focus=true]` in an object spec by
  trying. A fix to weigh: name the focus widget in a short reply (a `focus` argument to
  `object_inspect`, or `state_wait` on it), and say in the skill which tool answers "what
  has focus".
  Fixed in "Say what an input did (0099)": the keyboard tools say whether focus moved,
  and the skill and the tools guide point to `event_read` with the `focus` source for
  keys sent from outside Sonde.

- **2026-12-12: `input_scroll` and `object_at` take window coordinates, xdotool screen
  ones.** An agent in the KDE rerun mixed the two, kept converting by hand, and got
  "outside the window" from `object_at` for a screen point. A fix: say "window
  coordinates" in the error and give the window's position on screen, or accept a
  `screen` flag.
  Fixed in "Say what an input did (0099)": the error gives the window's position on the
  screen and says to subtract it.

- **2026-12-12: `input_keys` doesn't say when focus didn't move.** In the KDE rerun, two
  agents checking Konsole's focus shortcuts used `input_keys`' "Focus:" line as their test,
  and compared the ids with the previous call's by hand to see a key that did nothing. A
  fix: report focus before and after, or say "focus unchanged".
  Fixed in "Say what an input did (0099)": "Focus: unchanged, ..." or "Focus: A -> B",
  with `focusBefore` and `focusAfter` in the structured content.

- **2026-12-11: a tab in a `QTabBar` can't be aimed at.** In the KDE rerun, an agent
  middle-clicking Dolphin's tabs had to read the tabs' positions off a screenshot: no tool
  gives `tabRect(i)`, and the tabs aren't objects or model rows. Like headers in an item view
  (Wireshark field test). A fix: accept a tab index where input tools take an object, or
  report the tabs' rectangles in `object_inspect` of a `QTabBar`.
  Fixed in "Say what an input did (0099)": `object_inspect` of a `QTabBar` lists its
  tabs with their centres and rectangles in window coordinates. Header sections
  followed in "Fix five small rough edges".

- **2026-12-11: a widget that acts on release looks as if it ignored the click.** In the
  same rerun, `input_click` with the middle button on a `QTabBar` reported the press passed
  on to the main window, and the tab closed: `QTabBar` acts on the release. The agent read
  the chain as the click being ignored. A fix: report the release's delivery too, or say
  that the chain is the press's.
  Fixed in "Say what an input did (0099)": the report has the release, on its own line
  when it went elsewhere.

- **2026-12-11: the delivery report reads oddly for events forwarded inside a
  handler.** Dolphin's smooth scroller sends a wheel event on to a scroll bar from
  inside the container's handler; `input_scroll`'s report lists the scroll bar between
  the viewport and the container, as if Qt had passed it up. Another click named a bare
  `QWidget` as the receiver, not the item view it belongs to. A fix: mark a nested
  delivery as such, and name the nearest named ancestor of an anonymous receiver.
  Fixed in "Say what an input did (0099)": an event a widget didn't get from Qt passing
  it up is marked "(sent on, not passed up)", and a plain unnamed `QWidget` or
  `QQuickItem` is named with its nearest named ancestor.

- **2026-12-11: the "wasn't active" note reads as a cause.** In Dolphin under Xvfb the
  input tools' first reply in a session says the window wasn't active, and later ones
  "(Window inactive.)", though the input arrived; a fixer took it for the reason a key
  did nothing. A fix: say whether it made a difference to this input, or give it only
  with keyboard input, where focus matters.
  Fixed in "Say what an input did (0099)": only the keyboard tools print it; the pointer
  tools keep `windowActive: false` in their structured content.

- **2026-12-11: a tool result that is empty looks broken next to the late instructions.**
  In the KDE rerun of design 0096, `object_tree {"className": "KItemListRoleEditor"}`
  matched nothing (no editor was open yet) and its text was empty; the bridge's block with
  the application's instructions followed it, and the agent took the instructions for the
  reason it "returned no tree", and called it again. Two fixes: `object_tree` says "No
  object matches" when nothing does, and the instructions block says the tool's own
  result is the text before it.
  Fixed in "Answer a call the application quit during, and three clearer errors"
  (`object_tree`) and "Name the screenshot in the skill's trigger (0098)" (the block's
  lead).

- **2026-12-12: a server that is a child of the `QApplication` hangs the exit under
  `SONDE_THREADED=1`.** Found while fixing the "Internal error" on quit: a test
  application made like the KDE field test's patch (`new Sonde::Server(&app)`), run with
  `SONDE_THREADED=1`, never exits after `QApplication::quit()`, with or without a
  client. `~Server` runs inside `~QCoreApplication`, and `close()` waits for a job it
  posted to the `sonde-io` thread, whose event loop spins at full CPU without running it.
  The same on master. A server on `main()`'s stack, as the guides show, exits normally. A
  fix: close the server on `aboutToQuit`, while the application is whole, or don't post
  to the worker once the application is being destroyed.
  Fixed in "Let an application exit whose server it owns, with a worker thread": once
  `QCoreApplication`'s destructor has started deleting its children, no thread gets
  events, so the job `close()` posted to the worker was never run. A server with a worker
  now registers a post routine, which runs at the start of that destructor, while events
  still flow, and closes the server and stops its worker there.

- **2026-12-11: quitting through a tool says "Internal error".** `input_keys
  {"keys": "Ctrl+Q"}` in Kate quit it, as asked, and the reply was "Internal error: the
  tool handler for 'input_keys' did not produce a result". The application exiting
  during a call is an outcome, not an internal error. A fix: when the application is
  quitting, answer that it quit (with what was delivered so far), before the server
  goes.
  Fixed in "Answer a call the application quit during, and three clearer errors": once the application has left its event loop, a call it dropped is answered
  "The application quit before 'input_keys' finished; the call may have been what made
  it quit.", not as an error, and calls still open when the server closes get the same
  answer. Before, a server on `main()`'s stack gave no answer at all: the bridge said the
  application closed the connection, and HTTP closed it without a response.

- **2026-12-11: an id without `@` says only "No object matches".** Copying `0x…` from
  another tool's output, without the `@`, fails with no hint. A fix: when a spec looks
  like a bare id, say to add the `@` (or accept it).
  Fixed in "Answer a call the application quit during, and three clearer errors": the error adds "an object's id needs its '@', as in '@0x…'". Accepting the id
  without it would change the spec grammar, which needs a design.

- **2026-12-11: `object_tree`'s `className` needs the namespace.** In Konsole,
  `className: "TerminalDisplay"` matches nothing; `Konsole::TerminalDisplay` works. A
  fix: match the class name without its namespace too, or say so when nothing matches.
  Fixed in "Answer a call the application quit during, and three clearer errors": `object_tree` says "No object of class 'TerminalDisplay'. A class name needs its
  namespace: Konsole::TerminalDisplay" (any `className` that matches nothing used to give
  an empty reply). Matching without the namespace would change `isOfClass()` and every
  spec, which needs a design.

- **2026-12-11: `model_read` gives Qt Quick advice in a widgets application.** On
  Dolphin's `KFileItemModel` (a `KItemModelBase`, not a `QAbstractItemModel`) it says
  the model must be a `QAbstractItemModel` "for a Qt Quick view" and suggests
  `qml_eval`, which doesn't apply. A fix: name the class it got and leave out the
  Qt Quick advice when there's no QML engine.
  Fixed in "Answer a call the application quit during, and three clearer errors": the Qt Quick advice is given only for a Qt Quick item; anything else is told it
  "is not a QAbstractItemModel, nor a view or combo box showing one".

- **2026-12-11: agents in the KDE field test never got to Sonde's guidance.** In 55
  runs on Dolphin, Konsole and KClock, no agent loaded the sonde skill (18 runs had it)
  and none read `docs/for-agents.md` or ran `sonde describe`, though the server's
  instructions ask for it. Two causes. The tools come late: the bridge answers
  `initialize` itself, so the agent first sees only the "still connecting" text, and
  the application's own instructions, sent once it connects, never reach it (MCP has no
  notification for changed instructions). By the time the tools appear, the agent has
  read the code and found the cause. And nothing at the moment of use points to the
  guidance: several runs said afterwards that the skill applied and they skipped it.
  Needs a design: the bridge could answer `initialize` with the instructions of the last
  connection, or the waiting text and the tools' own descriptions could carry what
  matters.
  Fixed in "Give the application's instructions in the first tool result (0096)", as
  design [0096](design/0096-guidance-that-reaches-the-agent.md) says: a bridge that
  answered `initialize` itself adds the application's instructions to the first tool
  result, once; its waiting text says what Sonde is for and to load the skill; and the
  skill's description, the agent-instructions template and `for-agents.md` say when to
  load it. Claude Code 2.1.332 and 2.1.341 don't ask for skills over MCP, so the server
  can't hand it the skill itself. Whether this reaches agents is for the rerun 0096
  plans.

- **2026-12-11: `action_list` misses a KDE application's menu commands.** In Kate (field
  test), `action_list {"text": "Quit"}` found nothing, though File > Quit is there, and
  no `file_save` or `file_open` was listed either. KXMLGUI puts a window's actions in a
  `KActionCollection` that `KXMLGUIClient` creates with no QObject parent, so it isn't
  in the object tree, and `action_list` lists actions by owner. Its description
  promises "closed menus included". Every KDE application builds its menus this way. A
  fix: also list the actions shown by menus, menu bars and toolbars in the tree
  (`QWidget::actions()`), and let object specs find them. Fixed: the Widgets integration says
  which actions a widget shows (`shownactions_p.h`), and `action_list` and lookup by id
  follow them; recorded in `tests/gui/test_actions.cpp`. Specs by name still don't find
  them.

- **2026-12-10: aiming at a Graphics View itself gives a false "did not reach" note.** In
  Dolphin (field test), `input_scroll {"object": <the KItemListContainerViewport>}` reported
  "the wheel event did not reach … KItemListContainerViewport or anything inside it",
  though the delivery list just above it starts inside that viewport. `missedTargetNote`
  treats the view (or its viewport) like an item: `inGraphicsView()` holds for it, so the
  top item under the point (`DolphinItemListView`, a scene item, never a QObject child of
  the view) is checked with `isOrIsInside` and fails. From design
  [0092](design/0092-tools-that-do-what-they-say.md)'s Graphics View aiming, in 1.15.0. A
  fix: use the item-on-top check only when the target is itself a scene item; for the view
  or its viewport, use the delivery chain as before. Fixed: `inGraphicsView()` stops at the first widget it meets, unless
  it reached a view from a plain item's stand-in; recorded in
  `tests/gui/test_graphicsview.cpp`.

- **2026-12-09: a QML handler's effect came before its signal in a trace.** Qt calls a
  QML handler (`onClicked:`) before it calls the signal-spy callback that a trace orders
  by, so what the handler emitted was listed first, and not inside the signal. Slots
  connected in C++ are nested. Found implementing design
  [0086](design/0086-traces-in-the-order-signals-began.md), recorded in `tests/gui/test_signaltrace.cpp`, and said in
  [tools.md](guide/tools.md#what-fired-signal_trace_start). A fix would mean hooking QML's
  own signal handling: a design of its own, if it is worth it. Bindings were out of order
  too: a binding's `Changed` came before the change it follows. Fixed by design
  [0095](design/0095-qml-inside-its-signal.md), which wraps QtCore's one call into QML:
  what QML does for a signal is now inside it.

- **2026-12-10: an application without Qt Quick can't read past a cut value.** On the
  graphics-scene example, a dynamic property holding 1,000 numbers comes back with its
  first 200 and `"… 800 more"`, as design
  [0092](design/0092-tools-that-do-what-they-say.md) says. The design's way to read the
  rest is `qml_eval` on a slice, but that tool comes with the Quick library, and a widgets
  application has none, so the rest can't be read at all. The note now suggests `qml_eval`
  only where the server has it. A fix: a tool or argument that reads part of a value,
  such as `object_inspect` with a property and a range, weighed against the tool list's
  token budget.
  Fixed in "Read a long value a part at a time (0094)": `object_inspect` takes
  `property`, a name or a path into the value, and `from`, as design
  [0094](design/0094-reading-past-a-cut-value.md) says. Checking it showed the gap was
  wider: a line of `object_inspect`'s text is cut at 200 characters, silently, so even a
  300-character string couldn't be read without `qml_eval`. Such a line now ends
  `... (cut)`.

- **2026-12-10: `sonde call` with `key=value` arguments says only "not JSON".** Checking
  design [0081](design/0081-tool-profiles.md) on the widgets demo, `sonde --local NAME
  call input_click object=okButton` failed with "the arguments are not JSON: illegal
  number at character 0", and exit status 3. It takes one JSON object, so the call had
  to be `call input_click '{"object": "okButton"}'`, as `sonde help` says. A fix: say in
  the error that it takes one JSON object, with an example; or accept `key=value` pairs.
  Fixed in "Say what sonde call takes when given key=value": key=value words now fail
  with the JSON object they mean, ready to paste (`sonde call input_click
  '{"object":"okButton"}'`), and other text that isn't JSON says the command takes one
  object, with an example. Accepting key=value pairs would change the command's
  interface, which needs a design first; the error was enough here.

- **2026-12-10: the stack sampler can hang a thread of an application on llvmpipe.**
  Checked for design [0090](design/0090-a-sampler-that-cant-hang.md)'s open question
  (see its implementation notes): Qt's QML JIT registers no frames with libgcc on Linux,
  but Mesa's llvmpipe does, once for each shader it compiles. A sample taken while the
  thread is in that registration waits on libgcc's lock from inside the signal handler;
  Sonde stops sampling, as 0090 designed, but the thread stays stuck. Seen with an
  interposer on `__register_frame` (Debian 13, Mesa 25.0, LLVM 19), and reproduced: a
  thread registering frames in a loop, sampled with `backtrace()` in the handler, hung
  or crashed within tens of samples. Fixed by design
  [0093](design/0093-unwinding-a-copy-on-linux.md): on x86_64 and arm64 the handler
  copies the registers and the stack, and Sonde unwinds the copy afterwards.

- **2026-12-10: `input_click` can't aim at an action in an open menu.** With the File
  menu of the widgets demo open, `input_click {"object": "QAction[text=&About]"}` still
  says the action "isn't shown as a button" and to "click through its menu", which is
  what is open. Clicking the menu at the item's position (`{"object": "QMenu", "x": 40,
  "y": 34}`, found from the menu's geometry) works. Found checking design
  [0092](design/0092-tools-that-do-what-they-say.md)'s phase 2 with `build/sonde`. A fix:
  aim at the action's rectangle in a visible `QMenu` that holds it
  (`QMenu::actionGeometry()`), as for a tool bar's button.
  Fixed in "Click an action in an open menu or the menu bar": the Widgets integration
  gives such an action its entry's rectangle, from the menu bar too, and the reply
  doesn't call the menu's press a miss. Its test then found that with Qt 6.8 a click in
  a menu opened without the pointer moving closed it without choosing: `input_click`
  now moves into a menu in steps.

- **2026-12-10: an object's id can name another object after the first is deleted.**
  An id is the object's address (`@0x…`), and `findById()` takes whatever live object is
  at that address now. An agent holding the id of a deleted object can read or change an
  unrelated one made at the same address, and `sonde view` showed such an object's values
  in place of the deleted one's. Found as an intermittent failure of
  `ViewerTest.AnObjectThatGoesIsReported` under load, and made certain by
  `AnObjectMadeWhereTheLostOneWasIsNotTakenForIt`, which builds another object in the
  same memory. The viewer now checks the class and name. Fixed by design
  [0091](design/0091-ids-that-outlive-their-objects.md): Sonde remembers each id it hands
  out with a `QPointer`, refuses an id whose object has gone, and gives a later object at
  the address another id (`@0x…~2`).

- **2026-12-09: `model_read` on parts-bin repeats every custom role in every cell, and
  Haiku misreads it.** In the tool-list task `lowest-stock`, Haiku read the 10 µF
  capacitor's 3 as the lowest stock, not the 7805's 2, in 6 of 7 runs; the reply's hint
  to pass `roles` was ignored. Fixed in "Say when model_read should read display only
  (0087)" (2026-12-09): the `roles` description says to give `["display"]` for such
  tables, and agents do; 9 of 10 runs passed.
- **2026-12-09: `input_click` on a toolbar's action failed** with "No integration knows
  where QAction#addAction is on screen". Fixed in "Fix two rough edges, and propose 0087"
  (2026-12-09): it clicks the action's button, and an action without one is refused with
  a pointer to `object_invoke` and `trigger`.
- **2026-12-09: `layout_overflow` gave how far past the object asked about, beside the
  parent that clips,** so the tour's tag read as cut off by 21 px, not 42. Fixed in the
  same commit: the line says how far past the clipping parent too, where that differs.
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
