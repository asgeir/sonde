// @ts-check
// Stress-testing acme-orders' order form: the same flow many times, or random actions with a
// seed, checking after each that nothing went wrong.
//
//   sonde run stress.js repeat 300        place 300 orders, checking for freezes, warnings
//                                         and rounds that get slower
//   sonde run stress.js monkey 500 1234   500 random actions from seed 1234, checking the
//                                         form's rules after each; a failure prints the
//                                         seed and the steps, to replay it
//
// Exit status 0: nothing went wrong; 4: a check failed. Like any repro script, it runs in CI
// and with `git bisect run`.

const mode = args[0] || "repeat";
const count = Number(args[1] || (mode === "monkey" ? 300 : 200));
const seed = Number(args[2] || Date.now() % 100000);

start();

// --- reading the form --------------------------------------------------------------------

/** A property of an object, as object_inspect shows it: `value: int = 3` gives "3". */
function prop(object, name) {
  const text = object_inspect({ object, filter: name }).text;
  const m = text.match(new RegExp(`^\\s*${name}: [^=]+= (.*)$`, "m"));
  return m ? m[1].replace(/^"(.*)"$/, "$1") : undefined;
}

/** The last event's sequence number: what came before it is old news. */
function mark() {
  return /** @type {number} */ (event_read({ limit: 1 }).lastSequence);
}

/** The application's own warnings (not Qt's) since sequence `since`. */
function warningsSince(since) {
  const events = /** @type {any[]} */ (
      event_read({ sources: ["log"], minLevel: "warning", sinceSequence: since, limit: 50 }).events);
  return events.filter((e) => !(e.category || "").startsWith("qt."));
}

/**
 * Stalls (the main thread blocked for more than 250 ms) that began at `startedAt` (a
 * Date.now()) or later, reported since sequence `since`. A stall's event comes when it ends,
 * so one from before, such as the application's start, can come after `since`.
 */
function stallsSince(since, startedAt) {
  const events = /** @type {any[]} */ (
      event_read({ sources: ["stalls"], sinceSequence: since }).events);
  return events.filter((e) => new Date(e.data.beganAt).getTime() >= startedAt);
}

// --- repeat: one flow, many times --------------------------------------------------------

function repeat() {
  const begin = mark();
  const startedAt = Date.now();
  const times = [];
  for (let round = 1; round <= count; ++round) {
    const quantity = 1 + (round % 99);
    const before = mark();
    const started = Date.now();
    input_click({ object: "#quantity", settleMs: 0 });
    input_keys({ keys: "Ctrl+A", settleMs: 0 });
    input_text({ text: String(quantity), settleMs: 0 });
    input_keys({ keys: "Ctrl+Return", settleMs: 0 }); // the order form's shortcut
    check(event_wait({ contains: `Order placed: quantity ${quantity} `, sinceSequence: before,
                       timeoutMs: 2000 }),
          `round ${round}: the order for ${quantity} is placed`);
    times.push(Date.now() - started);
    if (round % 50 === 0)
      log(`${round} orders placed; this round took ${times[times.length - 1]} ms`);
  }

  const stalls = stallsSince(begin, startedAt);
  check(stalls.length === 0, `the UI never froze (${stalls.length} stall(s): ` +
                             stalls.map((s) => s.message).join("; ") + ")");
  const warnings = warningsSince(begin);
  check(warnings.length === 0, `no warnings (${warnings.length}: ` +
                               warnings.map((w) => w.message).join("; ") + ")");

  // Rounds that get slower point at something that grows: a list never cleared, a leak.
  // Compare the last fifth with the first, the same machine timing both, by their fastest
  // round: the machine's other work only adds time, so the fastest is the round it missed,
  // while something that grows slows every round, the fastest too.
  const fifth = Math.max(1, Math.floor(times.length / 5));
  const first = Math.min(...times.slice(0, fifth));
  const last = Math.min(...times.slice(-fifth));
  log(`fastest round: ${first} ms at the start, ${last} ms at the end`);
  check(last <= Math.max(2 * first, first + 20),
        `rounds don't get slower (fastest ${first} ms at the start, ${last} ms at the end)`);
}

// --- monkey: random actions, checked against the form's rules ----------------------------

/** A small seeded generator (mulberry32), so a run can be repeated exactly. */
function generator(s) {
  return () => {
    s |= 0; s = (s + 0x6d2b79f5) | 0;
    let t = Math.imul(s ^ (s >>> 15), 1 | s);
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

function monkey() {
  const begin = mark();
  const startedAt = Date.now();
  const random = generator(seed);
  const pick = (xs) => xs[Math.floor(random() * xs.length)];
  const codes = ["SAVE10", "save10", "SAVE20", "", "x"];
  /** What a person might do to this form, each as a step that can be replayed. */
  const actions = [
    () => ({ call: "input_click", args: { object: "#quantity" } }),
    () => ({ call: "input_keys", args: { keys: pick(["Up", "Down", "PgUp", "PgDown"]) } }),
    () => ({ call: "input_text", args: { object: "#couponEdit", text: pick(codes) } }),
    () => ({ call: "input_keys", args: { object: "#couponEdit", keys: "Ctrl+A, Backspace" } }),
    () => ({ call: "input_click", args: { object: "#applyCoupon" } }),
    () => ({ call: "input_click", args: { object: "#placeOrder" } }),
    () => ({ call: "input_keys", args: { keys: "Ctrl+Return" } }),
  ];
  const tools = { input_click, input_keys, input_text };
  const steps = [];
  log(`monkey: ${count} actions from seed ${seed}`);
  for (let n = 1; n <= count; ++n) {
    const step = pick(actions)();
    steps.push(step);
    const before = mark();
    tools[step.call]({ ...step.args, settleMs: 0 });
    /** Fails with `message` unless `ok`; first prints how to replay it, and the last steps. */
    const rule = (ok, message, result) => {
      if (!ok) {
        log(`To replay: sonde run stress.js monkey ${n} ${seed}`);
        log("The last steps:");
        for (const s of steps.slice(-8)) log(`  ${s.call}(${JSON.stringify(s.args)});`);
      }
      check(result || ok, `action ${n} of seed ${seed}: ${message}`);
    };

    // Rule 1: the total is the quantity at $12.50, with at most 10% off.
    const quantity = Number(prop("#quantity", "value"));
    const total = Number(String(prop("#totalLabel", "text")).replace("$", ""));
    const full = quantity * 12.5;
    rule(total <= full + 0.005 && total >= full * 0.9 - 0.005,
         `the total ($${total}) is ${quantity} at $12.50, at most 10% off`);

    // Rule 2: placing the order, by the button or the shortcut, places it.
    if (step.args.object === "#placeOrder" || step.args.keys === "Ctrl+Return") {
      const placed = event_wait({ contains: "Order placed", sinceSequence: before, timeoutMs: 1000 });
      rule(placed.met !== false, `${step.call} on Place order places the order`, placed);
    }
  }
  const stalls = stallsSince(begin, startedAt);
  check(stalls.length === 0, `the UI never froze (${stalls.length} stall(s))`);
  log(`monkey: ${count} actions, every rule held`);
}

if (mode === "monkey") monkey(); else repeat();
