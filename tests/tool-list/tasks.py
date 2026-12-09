"""The tool-list test's tasks (design 0039): each a question or an action on one of Sonde's
example applications, with an answer a script can check.

A task has:
- app, args, env: the program under the build directory, and how to start it;
- prompt: what the agent is asked, without naming a tool;
- setup: tool calls the runner makes first, as (tool, arguments) pairs, or ("sleep", s);
- tools: the tools that answer it; using one of them counts as finding the way;
- route: what a skilled user would call, for --dry-run, which checks the task itself;
- check(answer, app): (passed, why), from the final answer and the application's state.

The planted bugs in acme-orders and the Chores application are used as they are, never
fixed (AGENTS.md).
"""

import json
import os
import tempfile
import time
from dataclasses import dataclass, field

from mcptest import text_of


@dataclass
class Task:
    id: str
    app: str
    prompt: str
    tools: list
    route: list
    check: object
    setup: list = field(default_factory=list)
    args: list = field(default_factory=list)
    env: dict = field(default_factory=dict)


def mentions(*needles, any_of=()):
    """A check that the answer mentions every needle (case-insensitively), and at least one
    of any_of if given."""
    def check(answer, app):
        text = answer.lower()
        missing = [n for n in needles if n.lower() not in text]
        if missing:
            return False, "the answer doesn't mention " + ", ".join(repr(m) for m in missing)
        if any_of and not any(a.lower() in text for a in any_of):
            return False, "the answer mentions none of " + ", ".join(repr(a) for a in any_of)
        return True, ""
    return check


def state(tool, arguments, *needles):
    """A check that a tool's result, called by the runner afterwards, contains every needle."""
    def check(answer, app):
        text = app.call(tool, arguments)
        missing = [n for n in needles if n not in text]
        if missing:
            return False, f"{tool} {json.dumps(arguments)} doesn't show " + ", ".join(
                repr(m) for m in missing)
        return True, ""
    return check


def windows(at_least):
    """A check that the application has at least that many windows open."""
    def check(answer, app):
        found = json.loads(app.call("window_list", {}))["windows"]
        if len(found) < at_least:
            return False, f"{len(found)} window(s) open, not {at_least}"
        return True, ""
    return check


def refused(tool, arguments, needle):
    """A check that a tool, called by the runner afterwards, is refused with needle in the
    error: the application is in a state that refuses it, such as the user having control."""
    def check(answer, app):
        result = app.client.call(tool, arguments)
        if result is None:
            return False, f"{tool} didn't answer"
        text = text_of(result)
        if not result.get("isError") or needle not in text:
            return False, f"{tool} {json.dumps(arguments)} wasn't refused with {needle!r}"
        return True, ""
    return check


def both(*checks):
    def check(answer, app):
        for c in checks:
            passed, why = c(answer, app)
            if not passed:
                return passed, why
        return True, ""
    return check


#: In a task's args: a new, empty chores file for each run, so no run sees another's chores.
FRESH_CHORES_FILE = "{fresh-chores-file}"


_created = []


def chores_file():
    """A fresh, empty chores file, so each run starts with no chores."""
    fd, path = tempfile.mkstemp(prefix="tool-list-chores-", suffix=".json")
    os.write(fd, b"[]")
    os.close(fd)
    _created.append(path)
    return path


def remove_created_files():
    """Removes the files the runs were given."""
    for path in _created:
        if os.path.exists(path):
            os.remove(path)
    _created.clear()


WIDGETS = "examples/widgets/sonde-widgets-demo"
QUICK = "examples/quick/sonde-quick-demo"
ACME = "examples/acme-orders/acme-orders"
PARTS = "examples/parts-bin/parts-bin"
CHORES = "examples/ticket-triage/app/chores"
TOUR = "examples/tour/sonde-tour"

#: The tag cut off when the tour's window is 640 wide: the text agents see, or its objectName.
ON_SALE = ["on sale", "on-sale"]

COUPON = [("input_text", {"object": "#couponEdit", "text": "SAVE10"}),
          ("input_click", {"object": "#applyCoupon"})]

TASKS = [
    # What is shown: a table.
    Task("lowest-stock", PARTS,
         "Which part has the fewest pieces in stock, and how many are there? Also give the "
         "total value of all the parts, as the application shows it.",
         tools=["model_read"],
         route=[("model_read", {"object": "#partsTable", "rows": 20}),
                ("object_inspect", {"object": "#totalsLabel", "filter": "text"})],
         check=mentions("7805", "$34.13")),

    # Find a row and act on it.
    Task("restock", PARTS,
         "Restock the 10 µF capacitor once, with the application's own button for it.",
         tools=["model_locate", "input_click"],
         route=[("object_invoke", {"object": "#partsTable", "method": "selectRow",
                                   "args": [3]}),
                ("input_click", {"object": "#restock"})],
         check=state("model_read", {"object": "#partsTable", "find": "C-10U"}, "\"quantity\":13")),

    # Typing and clicking.
    Task("greet", WIDGETS,
         "Greet Ada in the application, with shouting turned on.",
         tools=["input_text", "input_click"],
         route=[("input_text", {"object": "#nameEdit", "text": "Ada"}),
                ("input_click", {"object": "#shoutCheck"}),
                ("input_click", {"object": "#greetButton"})],
         check=state("object_inspect", {"object": "#greetingLabel", "filter": "text"},
                     "HELLO, ADA!"),
         args=["--port", "0"]),

    # The application's log.
    Task("warning", WIDGETS,
         "The application logged a warning a moment ago. What did it say?",
         tools=["event_read", "event_wait"],
         setup=[("object_set", {"object": "#volumeSlider", "property": "value", "value": 95})],
         route=[("event_read", {"minLevel": "warning"})],
         check=mentions("Volume dangerously high", "95"),
         args=["--port", "0"]),

    # Menus and the application's own commands.
    Task("clear-history", WIDGETS,
         "Clear the greeting history with the application's own command for it, the one in "
         "its menu, not by editing the list.",
         tools=["action_list", "object_invoke", "input_keys"],
         setup=[("input_text", {"object": "#nameEdit", "text": "Bob"}),
                ("input_click", {"object": "#greetButton"})],
         route=[("action_list", {}),
                ("object_invoke", {"object": "#clearAction", "method": "trigger"})],
         check=both(state("model_read", {"object": "#historyList"}, "0 row(s)"),
                    state("event_read", {"contains": "History cleared"}, "History cleared")),
         args=["--port", "0"]),

    # What changed.
    Task("what-changes", ACME,
         "Apply the coupon SAVE10. Then tell me every object whose visibility changed "
         "because of it, by its objectName.",
         tools=["state_snapshot", "state_diff", "object_tree"],
         route=[("state_snapshot", {})] + COUPON + [("state_diff", {"from": "s1"})],
         check=mentions("toast")),

    # Where the input went.
    Task("blocked-click", ACME,
         "Clicking 'Place order' doesn't seem to place an order. Find out what receives the "
         "click instead, and give its objectName.",
         tools=["input_click", "object_at"],
         setup=COUPON + [("sleep", 2)],
         route=[("input_click", {"object": "#placeOrder"})],
         check=mentions("toast")),

    # Why it is that size.
    Task("button-size", ACME,
         "How wide and how tall is the 'Place order' button, in pixels, and what sets its "
         "height?",
         tools=["layout_explain", "object_inspect"],
         route=[("layout_explain", {"object": "#placeOrder"})],
         check=mentions("342", "40", any_of=["minimum"])),

    # Something that is there only briefly.
    Task("brief-message", ACME,
         "Apply the coupon SAVE10. A confirmation message appears and is cleared a moment "
         "later. Report its exact text.",
         tools=["state_wait", "event_wait", "object_inspect", "input_click"],
         route=COUPON + [("object_inspect", {"object": "#toast", "filter": "text"})],
         check=mentions("Coupon SAVE10 applied!")),

    # Signals.
    Task("signal", PARTS,
         "Take one 220 Ω resistor out of stock with the application's button. Which signal "
         "does the inventory model emit when its totals change? Give the signal's name.",
         tools=["signal_watch", "signal_trace_start", "object_inspect"],
         route=[("object_inspect", {"object": "inventory", "filter": "changed",
                                    "methods": True})],
         check=mentions("totalsChanged")),

    # QML state.
    Task("qml-count", QUICK,
         "Greet three times in the application. Then tell me how many greetings the window "
         "has counted, according to its own property.",
         tools=["qml_eval", "object_inspect"],
         route=[("input_click", {"object": "#greetButton"}),
                ("input_click", {"object": "#greetButton"}),
                ("input_click", {"object": "#greetButton"}),
                ("qml_eval", {"object": "#mainWindow", "expression": "count"})],
         check=both(mentions("3"),
                    state("qml_eval", {"object": "#mainWindow", "expression": "count"}, "3"))),

    # A window of Sonde's own.
    Task("chart", WIDGETS,
         "Open a window that shows the volume slider's value over time, as a chart.",
         tools=["ui_open"],
         route=[("ui_open", {"template": "strip-chart",
                             "objects": {"target": "#volumeSlider"}})],
         # Any title will do: agents name the window themselves.
         check=windows(2),
         args=["--port", "0"]),

    # The tasks below cover the tools no task above needs (design 0072, phase 1), on the
    # tour's application. The planted bug behind its Tour menu is left alone.

    # What doesn't fit. layout_overflow measures past the object it is asked about, so the
    # number depends on that object (42 px past the row, 30 past the panel, 21 past the
    # window): any of them will do.
    Task("overflow", TOUR,
         "In the 'Selected item' panel, one of the tags is cut off on the right. Which tag "
         "is it, and by how many pixels does it stick out?",
         tools=["layout_overflow"],
         setup=[("window_resize", {"width": 640, "height": 560})],
         route=[("layout_overflow", {"object": "tagsRow"})],
         check=both(mentions(any_of=ON_SALE), mentions(any_of=["42", "30", "21"]))),

    # The window at another size.
    Task("small-window", TOUR,
         "Make the application's window 640 by 560 pixels. Does anything in it get cut off "
         "at that size? If so, what?",
         tools=["window_resize", "layout_overflow"],
         route=[("window_resize", {"width": 640, "height": 560}),
                ("layout_overflow", {"object": "tourWindow"})],
         check=both(mentions(any_of=ON_SALE),
                    state("object_inspect", {"object": "tourWindow", "filter": "geometry"},
                          '"width":640'))),

    # Values over time.
    Task("stutter", TOUR,
         "Press 'Process all'. The application then marks the items done one at a time. "
         "How many milliseconds apart are they done, and is the pace steady?",
         tools=["state_record"],
         route=[("input_click", {"object": "processButton"}),
                ("state_record", {"objects": {"items": "items"}, "series": ["items.done"],
                                  "durationMs": 3000})],
         check=mentions("300")),

    # The signals an action sets off, in order.
    Task("what-fired", TOUR,
         "Add an item called Pears with the application's Add button. Which signals does "
         "the items model emit when it is added, in the order they are emitted?",
         tools=["signal_trace_start", "signal_watch"],
         route=[("signal_trace_start", {"object": "items"}),
                ("input_text", {"object": "nameEdit", "text": "Pears"}),
                ("input_click", {"object": "addButton"}),
                ("signal_trace_stop", {"trace": 1})],
         check=both(mentions("rowsInserted", "itemAdded", "countChanged"),
                    state("model_read", {"object": "itemsTable", "find": "Pears"}, "Pears"))),

    # A QML binding an assignment broke.
    Task("binding", TOUR,
         "The dial below the slider used to turn when the slider moved, and now it doesn't. "
         "Why not?",
         tools=["qml_binding"],
         setup=[("input_click", {"object": "resetDialButton"})],
         route=[("qml_binding", {"object": "levelDial"}),
                ("event_read", {"sources": ["log"], "contains": "qt.qml.binding.removal"})],
         check=mentions(any_of=["binding", "bound"])),

    # Where the main thread was while the window was frozen. macOS names the application's
    # functions in the event; elsewhere they are addresses until `sonde symbolize`.
    Task("frozen", TOUR,
         "After 'Process all' is pressed, the window freezes for about a second. Which of "
         "the application's own functions is it busy in while it is frozen?",
         tools=["app_stall_arm"],
         route=[("app_stall_arm", {}),
                ("input_click", {"object": "processButton"}),
                ("sleep", 1),
                ("event_read", {"sources": ["stalls"]})],
         check=mentions("prepareBatch")),

    # Giving the user control. No one is there to hand it back, so the task stops there.
    Task("hand-over", TOUR,
         "I'd like to type the new item's name myself. Give me control of the application, "
         "with a message that says what to do, and then stop: you don't need to wait for me.",
         tools=["app_handover"],
         route=[("app_handover", {"to": "user",
                                  "message": "Type the new item's name, then hand it back."})],
         check=refused("input_click", {"object": "addButton"}, "The user has control")),
]


def _chores_task():
    """The Chores application's first planted bug (CH-1): ticking a chore doesn't update the
    open count. The answer is the label's text after ticking: still "1 open"."""
    return Task("open-count", CHORES,
                "Add a chore called 'Water plants', then mark it done. What does the label "
                "with the number of open chores say afterwards?",
                tools=["input_text", "input_click", "object_inspect"],
                route=[("input_text", {"object": "#newChore", "text": "Water plants"}),
                       ("input_keys", {"object": "#newChore", "keys": "Return"}),
                       ("input_click", {"object": "#choreList", "x": 12, "y": 10}),
                       ("object_inspect", {"object": "#openCount", "filter": "text"})],
                check=both(mentions("1 open"),
                           state("model_read", {"object": "#choreList",
                                                "roles": ["display", "checkState"]},
                                 "\"checkState\":\"checked\"")),
                args=["--file", FRESH_CHORES_FILE])


TASKS.append(_chores_task())


def expand_args(args):
    """A task's args for one run, with FRESH_CHORES_FILE made into a new file."""
    return [chores_file() if a == FRESH_CHORES_FILE else a for a in args]


def sleep_or_call(app, tool, arguments):
    """A set-up step: ("sleep", seconds) waits, anything else is a tool call."""
    if tool == "sleep":
        time.sleep(arguments)
        return ""
    return app.call(tool, arguments)
