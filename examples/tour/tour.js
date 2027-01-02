// @ts-check
// The tour's calls, chapter by chapter, as TOUR.md has an agent make them (design 0064),
// each with a check of what that chapter tells the agent to point out. The smoke test runs
// it against the application offscreen, so a change to a tool that breaks a chapter fails
// there, not in a new user's first tour.
//
//   sonde run tour.js          0: every chapter holds; 4: a check failed
//
// The user's turns (app_handover) are left out: nobody is there to take them.

start();

/** @param {{ text: string }} result @param {string} part */
const says = (result, part) => result.text.includes(part);

/** Checks that @p result says @p part; if not, the message has what it said instead.
 *  @param {{ text: string }} result @param {string} part @param {string} message */
function expect(result, part, message) {
    check(says(result, part), `${message} (it said: ${result.text})`);
}

/** The middle of an object, in window coordinates, as its screenshot gives them.
 *  @param {string} object */
function middleOf(object) {
    const shot = window_screenshot({ object }).text;
    const m = /(\d+) ?x ?(\d+) px\. Window coordinate = \(([\d.]+) \+ px[^,]*, ([\d.]+) \+ py/.exec(shot);
    if (!m) throw new Error(`no coordinates in: ${shot}`);
    return { x: Number(m[3]) + Number(m[1]) / 2, y: Number(m[4]) + Number(m[2]) / 2 };
}

// 1. What is on screen ---------------------------------------------------------------

expect(window_list({}), "Sonde tour", "1: the window is listed");
expect(app_info({}), "qtVersion", "1: app_info names the Qt version");
const tree = object_tree({ root: "tourWindow", depth: 3 });
expect(tree, "#itemsTable", "1: the tree shows the table");
expect(tree, "#levelView", "1: and the QML panel");
expect(object_tree({ root: "levelView", depth: 3 }), "#levelPanel", "1: the QML panel's items are below the QQuickWidget");
expect(object_inspect({ object: "addButton" }), "clicked", "1: object_inspect lists the button's signals");
check(window_screenshot({}).images.length === 1, "1: a screenshot of the window");
check(window_screenshot({ object: "levelPanel" }).images.length === 1, "1: a screenshot of the QML panel");

// 2. Driving it ----------------------------------------------------------------------

input_click({ object: "nameEdit" });
input_text({ text: "Tamarind" });
const added = input_click({ object: "addButton" });
expect(added, "QPushButton#addButton", "2: the click's delivery line names the button");
check(state_wait({ object: "nameEdit", property: "text", equals: "", timeoutMs: 2000 }),
      "2: the name field empties once the item is added");
input_text({ object: "nameEdit", text: "Yuzu" });
input_keys({ keys: "Ctrl+N" });
check(event_wait({ contains: "Added Yuzu", sinceSequence: 0, timeoutMs: 2000 }),
      "2: the shortcut adds an item too");
expect(action_list({}), "Ctrl+P", "2: action_list shows the shortcuts");
expect(input_move({ object: "processButton" }), "processButton", "2: hovering the button");
input_scroll({ object: "itemsTable", deltaY: 3 });

// 3. Tables --------------------------------------------------------------------------

const found = model_read({ object: "itemsTable", find: "Tamarind" });
check(found.rows.length === 1, "3: model_read finds the new row");
const cell = model_locate({ object: "itemsTable", row: found.rows[0].row, column: 0, scroll: true });
check(cell.width > 0, "3: model_locate says where the cell is");
input_click({ window: cell.window, x: cell.centerX, y: cell.centerY });
check(state_wait({ object: "selectedName", property: "text", equals: "Tamarind", timeoutMs: 2000 }),
      "3: clicking the cell selects Tamarind");
input_click({ object: "removeButton" });
check(model_read({ object: "itemsTable", find: "Tamarind" }).rows.length === 0, "3: Tamarind is gone");
// A user who types to their agent before clicking the terminal types spaces into the window.
const itemsLeft = model_read({ object: "items", rows: 1 }).rowCount;
input_text({ text: "  " });
check(model_read({ object: "items", rows: 1 }).rowCount === itemsLeft,
      "3: a space after a click on Remove removes nothing");

// 4. What changed --------------------------------------------------------------------

const before = state_snapshot({ root: "detailsPanel" });
const first = model_locate({ object: "itemsTable", row: 0, column: 0 });
input_click({ window: first.window, x: first.centerX, y: first.centerY });
expect(state_diff({ from: before.snapshot }), "selectedName", "4: the diff shows the details changing");
const watch = signal_watch({ object: "items", signal: "itemAdded" });
input_text({ object: "nameEdit", text: "Kumquat\n" });
check(event_wait({ sources: ["signals"], contains: "Kumquat", sinceSequence: watch.lastSequence, timeoutMs: 2000 }),
      "4: the watched signal's arguments");
signal_unwatch({ watch: watch.watch });
expect(event_read({ sources: ["signals"], sinceSequence: watch.lastSequence }), "ItemsModel::addItem",
       "4: and the application's function that emitted it");
const trace = signal_trace_start({ object: "tourWindow", durationMs: 10000 });
const emptyAdd = input_click({ object: "addButton" });
check(emptyAdd.sinceSequence > 0, "4: the click's reply says where its events start");
check(event_wait({ sources: ["signals"], contains: 'messageChanged("")', sinceSequence: emptyAdd.sinceSequence,
                   timeoutMs: 6000 }),
      "4: the click's status message goes after its three seconds");
const traced = signal_trace_stop({ trace: trace.trace });
expect(traced, "clicked", "4: the trace shows what fired on a click");
expect(traced, "timeout()", "4: and the timer that took the message away");

// 5. Layout --------------------------------------------------------------------------

expect(layout_explain({ object: "tagsRow" }), "QFormLayout", "5: layout_explain names the form's layout");
window_resize({ width: 640, height: 560 });
expect(layout_overflow({ object: "tagsRow" }), "tag-on-sale", "5: narrow, the last tag is cut off");
const tag = middleOf("tag-fresh");
expect(object_at(tag), "#tag-fresh", `5: object_at at (${tag.x}, ${tag.y}) names the tag and its parents`);
window_resize({ width: 900, height: 560 });
expect(layout_overflow({ object: "tagsRow" }), "Nothing overflows", "5: wide again, it fits");

// 6. The log and events --------------------------------------------------------------

const mark = event_read({ limit: 0 }).lastSequence;
input_click({ object: "nameEdit" });
input_keys({ keys: "Ctrl+A" });
input_keys({ keys: "Backspace" });
input_click({ object: "addButton" });
check(event_wait({ minLevel: "warning", contains: "needs a name", sinceSequence: mark, timeoutMs: 2000 }),
      "6: adding without a name logs a warning");
expect(event_read({ sources: ["log"], sinceSequence: mark }), "tour.items", "6: with its category");
const beforeSummary = event_read({ limit: 0 }).lastSequence;
expect(input_keys({ keys: "Ctrl+I" }), "TourWindow::showSummary", "6: the reply says what opened the summary");
expect(input_text({ object: "nameEdit", text: "Medlar\n" }), "TourWindow::closeOldSummary",
       "6: adding an item closes it, and the reply says what did");
const windows = event_read({ sources: ["windows"], sinceSequence: beforeSummary });
expect(windows, "#summaryDialog", "6: the windows source has it");
expect(windows, "hidden; by", "6: closed by the application");

// 7. QML -----------------------------------------------------------------------------

check(qml_eval({ object: "levelSlider", expression: "Math.round(value)" }).value === 40, "7: the slider starts at 40");
expect(qml_binding({ object: "levelDial" }), "value", "7: the dial's value is bound");
expect(object_at(middleOf("levelDial")), "QQuickWidget#levelView", "7: object_at finds the dial inside the QQuickWidget");
const groove = middleOf("levelSlider");
input_drag({ x: groove.x, y: groove.y, toX: groove.x + 80, toY: groove.y });
check(qml_eval({ object: "levelDial", expression: "Math.round(value) > 40" }).value === true,
      "7: dragging the slider turns the dial");
input_click({ object: "resetDialButton" });
object_set({ object: "levelSlider", property: "value", value: 70 });
check(qml_eval({ object: "levelDial", expression: "value" }).value === 0,
      "7: after Reset dial, the dial no longer follows");
check(!says(qml_binding({ object: "levelDial" }), "\"value\""), "7: its binding is gone");

// 8. Over time -----------------------------------------------------------------------

expect(ui_template_list({}), "strip-chart", "8: the instruments are listed");
const chart = ui_open({ template: "strip-chart", objects: { items: "items" },
                        params: { series: ["items.done", "items.count"] } });
input_click({ object: "processButton" });
const recorded = state_record({ objects: { items: "items" }, series: ["items.done"], durationMs: 2000 });
expect(recorded, "items.done", "8: the recording follows the items done");
check(window_screenshot({ window: chart.window }).images.length === 1, "8: a screenshot of the chart");
check(state_wait({ object: "selectedState", property: "text", equals: "done", timeoutMs: 5000 }),
      "8: the details follow the selected item's state");
ui_close({ window: chart.window });

// 9. Freezes and threads -------------------------------------------------------------

app_stall_arm({});
const beforeFreeze = event_read({ limit: 0 }).lastSequence;
input_click({ object: "nameEdit" });
input_text({ text: "Persimmon\n" });
input_click({ object: "processButton" });
check(event_wait({ sources: ["stalls"], sinceSequence: beforeFreeze, timeoutMs: 5000 }),
      "9: Process all stalls the main thread");
expect(object_inspect({ object: "processor" }), "tour-worker", "9: the worker's object, on its thread");
const beforeAsked = event_read({ limit: 0 }).lastSequence;
app_freeze({ ms: 1500 });
check(event_wait({ sources: ["stalls"], contains: "app_freeze", sinceSequence: beforeAsked, timeoutMs: 10000 }),
      "9: the stall says the freeze was asked for");
expect(app_status({}), "responding", "9: app_status, after it");
const beforeMenu = event_read({ limit: 0 }).lastSequence;
object_invoke({ object: "freezeAction", method: "trigger" });
check(event_wait({ sources: ["stalls"], contains: "freezeOnPurpose", sinceSequence: beforeMenu,
                   timeoutMs: 20000 }),
      "9: the Tour menu's freeze stalls the main thread, and the stall names its function");
// That event may have come while the freeze lasted ("ongoing").
check(event_wait({ sources: ["log"], contains: "The freeze is over", sinceSequence: beforeMenu, timeoutMs: 20000 }),
      "9: the Tour menu's freeze ends");
check(event_wait({ sources: ["log"], regex: "Processed.*Persimmon", sinceSequence: beforeFreeze, timeoutMs: 20000 }),
      "9: the worker gets to the last item");

// 10. Repro scripts: this file is one. TOUR.md has the agent write a short one.

// 11. Now you try --------------------------------------------------------------------

object_invoke({ object: "plantBugAction", method: "trigger" });
input_text({ object: "filterEdit", text: "an" });
const second = model_locate({ object: "itemsTable", row: 1, column: 0 });
input_click({ window: second.window, x: second.centerX, y: second.centerY });
const selected = model_read({ object: "itemsTable", row: 1, rows: 1 }).rows[0].cells[0].display;
const beforeRemove = event_read({ limit: 0 }).lastSequence;
input_click({ object: "removeButton" });
const removed = event_wait({ contains: "Removed", sinceSequence: beforeRemove, timeoutMs: 2000 });
check(removed.met && !says(removed, `Removed ${selected}`),
      "11: with the bug planted, Remove takes another item than the one selected");
object_invoke({ object: "plantBugAction", method: "trigger" });
const again = model_locate({ object: "itemsTable", row: 1, column: 0 });
input_click({ window: again.window, x: again.centerX, y: again.centerY });
const chosen = model_read({ object: "itemsTable", row: 1, rows: 1 }).rows[0].cells[0].display;
const beforeCheck = event_read({ limit: 0 }).lastSequence;
input_click({ object: "removeButton" });
check(event_wait({ contains: `Removed ${chosen}`, sinceSequence: beforeCheck, timeoutMs: 2000 }),
      "11: without the bug, Remove takes the item selected");
app_handover({ to: "agent", message: "The tour is over." });
app_handover({ to: "close" });
