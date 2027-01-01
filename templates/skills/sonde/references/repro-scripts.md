<!-- Written by tools/skill_references.py from docs/guide/repro-scripts.md: edit those, then run it. -->

# Repro scripts

Read this for turning the steps that show a bug into a script the user can run again with `sonde run`, recording one, and stress-testing the UI. Sections of Sonde's guides, as of Sonde 1.33.0.


A repro script is a bug report that runs: the steps, then a check. Written in
JavaScript, it is run by `sonde run`, against the application of the current
project, and exits 0 if the check passed and 4 if it failed (design
[0035](https://github.com/asgeir/sonde/blob/v1.33.0/docs/design/0035-repro-scripts.md)). [The commit that broke Place
order](https://github.com/asgeir/sonde/blob/v1.33.0/docs/examples/commit-that-broke.md) writes one and bisects with it.

A script is also the way to ask one question of many objects: every label,
every row, every window. One loop in one process and one session does what
would otherwise be a separate command for each. This one doesn't call
`start()`, so it looks at the application as it is now:

```js
// overlaps.js: which texts have something drawn over them?
for (const line of object_tree({ className: "QQuickText", maxNodes: 500 }).text.split("\n")) {
  const id = line.trim().split(" ")[0];
  const above = layout_explain({ object: id }).itemsAbove;
  if (above && above.length) log(id, "is under", above.join(", "));
}
```

`sonde run` finds the application the way `sonde start` does, from the
project's `.sonde/config.json` ([agent-loop.md, step
2](https://github.com/asgeir/sonde/blob/v1.33.0/docs/guide/agent-loop.md#2-describe-the-application-to-sonde)); set that up first.

```js
// repro.js
start();
input_text({ object: "#couponEdit", text: "SAVE10" });
input_click({ object: "#applyCoupon" });
input_click({ object: "#placeOrder" });
check(event_wait({ contains: "Order placed", sinceSequence: 0, timeoutMs: 2000 }),
      "clicking Place order places the order");
```

```bash
sonde run repro.js                                # 0, or 4 if the check failed
git bisect run sonde run --bisect repro.js        # finds the commit that broke it
```

- **Each tool is a function** of the same name, taking its arguments as an
  object (what `sonde describe TOOL` lists) and returning its result: the
  tool's structured content, with its `$message` if it has one, `text` (the
  text the tool sent: for a tool with structured content, the same object as
  JSON) and `images` (the files its images were saved to). A method's value is
  `object_invoke({...}).value`. An application's own tools
  are there too. Each call returns when the tool has finished.
- **A tool that refuses throws** a `ToolError`, and so does one the
  application can't be reached for. A script may catch it; uncaught, it ends
  the script with exit status 1.
- **`check(value, message)`** fails the script, with exit status 4, if
  `value` is a result whose `met` is `false` (`state_wait` and `event_wait`
  that timed out), or is otherwise false. No `catch` stops it. It prints the
  message, the tool's answer (its `$message`, else its text), and the line.
- **Helpers:** `log(...)` prints a line on standard error; `sleep(ms)`
  waits, when nothing can be waited for; `args` is the script's own
  arguments (`sonde run repro.js SAVE10`); `start()`, `restart()` and
  `stop()` do what `sonde start`, `restart` and `stop` do.
  `start({ args: ["--scene", "demo"], build: false })` gives the application
  arguments after `run`'s, as `sonde start -- ARGS` does, and starts it
  without building, as `--no-build` does; either may be left out. So `start()`
  first stops an instance of the application that is already running, and
  says so ("stopped pid 4127, the copy started earlier"); one you were
  working in is gone: leave `start()` out to run against it instead. An application the script started is stopped when it ends,
  however it ends.
- **Nothing else:** no files, processes or network beyond the application.
  The shell or CI around `sonde run` does the rest.
- **Exit statuses:** 0 the script finished; 1 it threw; 2 a build failed;
  3 a usage or configuration error; 4 a check failed. With `--bisect`: 0, 1
  for a failed check, and 125, which `git bisect run` takes as "can't test
  this commit", for anything else.
- **In an editor:** `sonde types > sonde.d.ts` writes declarations of the
  running application's tools and the helpers. With it next to the scripts,
  and a `jsconfig.json` like the
  [example's](https://github.com/asgeir/sonde/blob/v1.33.0/examples/repro-scripts/jsconfig.json), an editor with a
  TypeScript service completes tool names and arguments and shows their
  descriptions; `// @ts-check` at the top of a script checks it.

`sonde run` uses QuickJS ([quickjs-ng](https://github.com/quickjs-ng/quickjs)),
built into `sonde`. A build with `-DSONDE_BUILD_SCRIPTING=OFF` has no
`sonde run`: it says so, and `sonde types` warns of it. A script that recurses too deeply gets a `RangeError` it can
catch; on Windows, `sonde.exe` is linked with an 8 MB stack for that, as
QuickJS's own programs are.

On the command line, `sonde TOOL` exits with 4 too when a result says a
condition was not met, so a shell script can check with `state_wait` or
`event_wait`.

## Recording a script: `sonde record`

(An agent working with you in the application can also ask you to show it,
without a terminal: `app_handover` with `"to": "show"` records your turn and
gives the agent the same steps. See
[Taking turns with the user](driving.md#taking-turns-with-the-user).)

Instead of writing the steps, do them, and let Sonde write them down:

```
$ sonde record repro.js
built in 0.0 s
started pid 4127
ready: local socket ..., http://127.0.0.1:.../mcp
Recording. Use the application, and press Enter here when you're done. Closing the application ends the recording too.

wrote repro.js: 3 steps; add a check where it says TODO
It holds everything else you typed: read it before you share it.
```

```js
// Recorded by `sonde record` on 2026-12-03.
start();
input_text({ object: "#couponEdit", text: "SAVE10" });
input_click({ object: "#applyCoupon" });
// sleep(2140);  // paused 2.1 s here while recording
input_click({ object: "#placeOrder" });

// TODO: check what should be true now. The application logged, after the last step:
// check(event_wait({ contains: "Coupon applied: SAVE10", sinceSequence: 0, timeoutMs: 2000 }));
```

`sonde record` restarts the application first, so the recording starts
where a script's `start()` does; `--no-restart` records from the
application as it is, without `start()`. Press Enter (or Ctrl+D) to stop,
or close the application: `sonde record` fetches the steps as you go, so
they are written either way. Then read the script, add the check, and run
it.

- **What is recorded:** your clicks, typing (one `input_text` per field),
  keys and shortcuts (`input_keys`, a key pressed again at once added to
  the same line: `"Backspace, Backspace"`), drags, the mouse wheel, menu items
  (as their action's `trigger`), window sizes, and clicks on cells of
  tables, lists and trees (found with `model_locate`, by row and column).
  Not hovering, and not the input tools' own events. Windows Sonde opened
  (`ui_open`) are left out.
- **In a window the application draws itself** (a `Sonde::Surface`, without
  Qt GUI), the application reports its user's input, and the steps are the
  surface's input tools: clicks on its places or at its pixels, drags, text,
  keys, the wheel and gamepad buttons. See
  [Recording what the user does](https://github.com/asgeir/sonde/blob/v1.33.0/docs/guide/without-qt.md#recording-what-the-user-does-and-taking-turns).
- **How objects are named:** the shortest spec that finds the object and no
  other: `#objectName`, then its text (`QPushButton[text=Save]`), then a
  path below a named ancestor. Qt's own names (`qt_...`) aren't used, nor
  an input field's text, which changes as the script runs. Where nothing names it, the click is
  recorded in the coordinates of the nearest ancestor that has a name, with
  a comment suggesting an `objectName`. A click near an object's middle is
  recorded at the object; elsewhere, with `x` and `y` in it.
- **Waiting:** a step on an object that wasn't there when the step before
  it finished (a dialog, a result) gets a `state_wait` for it first. Your
  pauses of a second or more are written as commented-out `sleep()`s, with
  the time you waited: uncomment one when the bug depends on the timing.
  In a window the application draws, a wait while a key, a gamepad's
  button, a mouse button held still or a stick is held is part of what you did, so it is a real
  `sleep()`, marked "held while recording"
  ([without-qt.md](https://github.com/asgeir/sonde/blob/v1.33.0/docs/guide/without-qt.md#recording-what-the-user-does-and-taking-turns)).
- **Checks:** Sonde can't know what should be true, so the script ends with
  a `TODO`, and the application's own log lines after the last step as
  commented-out checks to start from.
- **Passwords** typed into a password field are never written, nor sent to
  `sonde`: the script reads them from its arguments (`args[0]`), and its
  first lines say so. Anything else you typed is in the script.
- **A click goes to the object under the pointer,** as Qt delivered it,
  even one you couldn't see. In acme-orders, after a coupon, a click on
  Place order is recorded on `#toast`, the invisible label in front of it:
  that is what happened, but name the button in the script, so it still
  runs once the bug is fixed.

## Stress-testing the UI

A script is a loop away from a stress test: the same flow hundreds of
times, or random actions, checking after each that nothing went wrong. It
finds what only shows after many tries, such as a freeze, a warning on the
fortieth order, a list that keeps getting slower, or a state no one tried.
[examples/repro-scripts/stress.js](https://github.com/asgeir/sonde/blob/v1.33.0/examples/repro-scripts/stress.js)
does both against acme-orders' order form.

**The same flow, many times.** `repeat` places 300 orders with the form's
shortcut, each with another quantity, and checks that each one is placed.
At the end it checks that the main thread never froze (no `stalls` events),
that the application logged no warnings of its own, and that the last
rounds aren't slower than the first, comparing the fastest round of the
last fifth with the fastest of the first, both timed on the same machine.
The fastest, not the median: whatever else the machine is doing only adds
time to a round, so the fastest round is the one it missed, while a list
that grows or a leak slows every round, the fastest too:

```
$ sonde run stress.js repeat 300
built in 0.1 s
started pid 19208
ready: local socket repro-scripts-sketch-wedding-crime, http://127.0.0.1:29148/mcp
50 orders placed; this round took 23 ms
100 orders placed; this round took 24 ms
150 orders placed; this round took 23 ms
200 orders placed; this round took 23 ms
250 orders placed; this round took 24 ms
300 orders placed; this round took 24 ms
fastest round: 22 ms at the start, 22 ms at the end
```

The input tools reply after `settleMs` (100 ms by default); `settleMs: 0`
makes a round take milliseconds, and the script waits where it matters,
with `event_wait`. A round still goes through the server, so this finds
what builds up over many actions, not races between threads.

**Random actions, with a seed.** `monkey` picks actions a person might
take on the form, from a small generator seeded from the arguments, and
after each checks the form's rules: the total is the quantity at $12.50,
at most 10% off, and placing the order places it. With seed 4 it finds
acme-orders' planted bug at the ninth action:

```
$ sonde run stress.js monkey 200 4
built in 0.0 s
started pid 49540
ready: local socket repro-scripts-side-drastic-news, http://127.0.0.1:29329/mcp
monkey: 200 actions from seed 4
To replay: sonde run stress.js monkey 9 4
The last steps:
  input_text({"object":"#couponEdit","text":"save10"});
  input_click({"object":"#quantity"});
  input_keys({"keys":"PgUp"});
  input_click({"object":"#quantity"});
  input_keys({"keys":"Ctrl+Return"});
  input_click({"object":"#applyCoupon"});
  input_click({"object":"#applyCoupon"});
  input_click({"object":"#placeOrder"});
sonde run: stress.js: check failed: action 9 of seed 4: input_click on Place order places the order: Timed out after 1000 ms; no matching events.
    at rule (stress.js:126:59)
```

The same seed takes the same actions, so the line it prints runs it again,
and stops at the same step. Cut the steps down to the ones that matter (a
valid coupon, then Place order) and you have a repro script like
[repro.js](https://github.com/asgeir/sonde/blob/v1.33.0/examples/repro-scripts/repro.js). Seed 5 never applies a
valid coupon, and every rule holds for its 200 actions.

- **Rules, not expected values.** A random run has no script of what should
  happen, so check what is always true: totals add up, an action that
  should do something does it, no warnings, no freezes.
- **Print the seed,** and take it from the arguments, so a failure in CI can
  be replayed on your machine.
- **Exit statuses** are a repro script's: 0 if every check held, 4 if one
  failed, so a stress run works in CI and with `git bisect run`.

## Recordings from testers

A tester can record a bug in a QA build without a terminal, with "Record a
bug" and the hand-over panel ([Recording bugs in QA builds](https://github.com/asgeir/sonde/blob/v1.33.0/docs/guide/release.md#recording-bugs-in-qa-builds)).
What arrives is a folder: `repro.js`, `end.png` (how it ended),
`recording.json`, and any files the application kept with it, such as the
exercise that was loaded.

`repro.js` is written as `sonde record` writes, with a header that says
what went wrong, the build it was found in, the screen and window size,
and what the application knew at the start and the end:

```js
// Recorded in Acme Orders 2.4.1 on 2026-12-05 14:05 with Sonde's bug recorder.
// What went wrong: "The total stays at 0.00 after the coupon".
// Qt 6.8.3, Sonde 1.8.0, macOS 15.2.
// Screen 1512 x 982 at 2x; "Acme Orders" was 900 x 640.
// At the start: exercise "Harbour approach 3", simulationTime "00:12:41.200".
// At the end:   exercise "Harbour approach 3", simulationTime "00:14:02.950".
// Kept with it: files/harbour-approach-3.exercise.
// Started from where the tester was, not from a fresh start: start() is left out.
input_click({ object: "#couponEdit" });
input_text({ object: "#couponEdit", text: "SAVE10" });
input_click({ object: "#applyCoupon" });
```

To replay it, run a debug build of the same version, bring it to where the
tester started (load the exercise in `files/`, say), and `sonde run
repro.js`. Or add the steps that get there, and `start()` at the top, so the
script starts the application itself. Then add the check, as for any
recorded script. An agent given the folder can do the same, and compare
its screenshot with `end.png`.
