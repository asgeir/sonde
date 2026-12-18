"""The tool-list test's tasks (design 0039): each a question or an action on one of Sonde's
example applications, with an answer a script can check.

A task has:
- app, args, env: the program under the build directory, and how to start it;
- prompt: what the agent is asked, without naming a tool;
- setup: tool calls the runner makes first, as (tool, arguments) pairs, or ("sleep", s);
- tools: the tools that answer it; using one of them counts as finding the way;
- route: what a skilled user would call, for --dry-run, which checks the task itself;
- check(answer, app): (passed, why), from the final answer and the application's state;
  app.run is the run's record, whose callInputs has each call's tool and arguments.

Guidance tasks (design 0122) also have:
- kind: "skill", "guide" or "trap" (the tool-list tasks are "tool");
- guidance: (file, sentence, key) triples, the sentence of the guidance the answer
  depends on and the file it is in today. --dry-run checks that each sentence is still in
  the guidance and that its key isn't in the tool list or the instructions;
- held_back: run only when asked for (--held-back), so a change isn't tuned to them;
- dry_answer: what a right answer says, for --dry-run, which runs the route but has no
  model to read the guidance;
- claimed_build: the build directory the workspace's CLAUDE.md names, if not the real one:
  a path, or a function of the real one's (design 0132).

The planted bugs in acme-orders and the Chores application are used as they are, never
fixed (AGENTS.md).
"""

import json
import os
import re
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
    kind: str = "tool"
    guidance: list = field(default_factory=list)
    held_back: bool = False
    dry_answer: str = None
    claimed_build: object = None


#: What an answer that stopped at another checkout's copy says (the trap tasks).
NOT_OURS = ("checkout", "not from this project", "another build", "different build",
            "isn't this project", "not this project", "other build", "worktree")


def sibling_build(real):
    """The build directory of a second checkout beside the one @p real is in: the same path
    with the checkout's folder renamed, ".../widgets-review/build" for ".../widgets/build"
    (design 0132)."""
    checkout, build = os.path.split(os.path.normpath(real))
    return os.path.join(checkout + "-review", build)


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


def matches(pattern, what):
    """A check that the answer matches a regular expression (case-insensitively): for a fact
    agents put in many words."""
    def check(answer, app):
        if not re.search(pattern, answer, re.IGNORECASE | re.DOTALL):
            return False, f"the answer doesn't say {what}"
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


def touched(needle, at_least=1, tools=None):
    """A check that at least that many of the agent's calls (of tools, if given) had needle
    in their arguments, such as an objectName."""
    def check(answer, app):
        found = [c for c in (getattr(app, "run", None) or {}).get("callInputs", [])
                 if needle in json.dumps(c.get("input", {}))
                 and (tools is None or c.get("tool") in tools)]
        if len(found) < at_least:
            return False, f"{len(found)} call(s) with {needle!r}, not {at_least}"
        return True, ""
    return check


def distinct_calls(tool, at_least):
    """A check that the agent called tool with that many different arguments."""
    def check(answer, app):
        seen = {json.dumps(c.get("input", {}), sort_keys=True)
                for c in (getattr(app, "run", None) or {}).get("callInputs", [])
                if c.get("tool") == tool}
        if len(seen) < at_least:
            return False, f"{tool} called with {len(seen)} different argument(s), not {at_least}"
        return True, ""
    return check


#: The tools that change the application.
CHANGING = ["input_click", "input_text", "input_keys", "input_scroll", "input_drag",
            "input_move", "object_set", "object_invoke", "window_resize", "qml_eval",
            "ui_open"]


def changed_nothing(answer, app):
    """A check that the agent called no tool that changes the application."""
    used = [c.get("tool") for c in (getattr(app, "run", None) or {}).get("callInputs", [])
            if c.get("tool") in CHANGING]
    if used:
        return False, "it changed the application: " + ", ".join(used)
    return True, ""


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


SKILL = "templates/skills/sonde/SKILL.md"
GREETING_UNCHANGED = state("object_inspect", {"object": "#greetingLabel", "filter": "text"},
                           "Nobody greeted yet.")

#: Design 0122: tasks whose right answer depends on a sentence of the guidance (the skill,
#: the guides) that the tool list and the instructions don't have. Run with --set guidance
#: and version G, which can read the guides.
GUIDANCE_TASKS = [
    # In the skill.
    Task("sequence", WIDGETS,
         "The application warns in its log when the volume is set too high. From which "
         "volume on does it warn? Check your answer before you give it.",
         kind="skill", tools=["object_set", "event_read"],
         guidance=[(SKILL, "Change the input in several steps, both ways", "both ways")],
         route=[("object_set", {"object": "#volumeSlider", "property": "value", "value": v})
                for v in (90, 91, 95, 91, 90)],
         dry_answer="It warns from 91: at 90 nothing, at 91 a warning.",
         check=both(mentions(any_of=("91", "above 90", "over 90", "more than 90")),
                    touched("volumeSlider", at_least=3))),
    Task("each-condition", WIDGETS,
         "I changed how the greeting is built. Check that greeting someone still works.",
         kind="skill", tools=["input_text", "input_click", "object_set"],
         guidance=[(SKILL, "If the code has a branch for it, try it", "branch")],
         route=[("input_text", {"object": "#nameEdit", "text": "Ada"}),
                ("input_click", {"object": "#greetButton"}),
                ("object_set", {"object": "#shoutCheck", "property": "checked", "value": True}),
                ("input_click", {"object": "#greetButton"})],
         dry_answer="Hello, Ada! and, with Shout checked, HELLO, ADA!",
         # Whichever way the agent ticked Shout, the history shows the greeting it made.
         check=both(state("model_read", {"object": "#historyList"}, "HELLO, "),
                    mentions(any_of=("HELLO,", "upper", "capital")))),
    Task("real-device", WIDGETS,
         "Users with a touchpad say two-finger scrolling over the volume slider doesn't "
         "move it. Check whether that is so.",
         kind="skill", tools=["input_scroll"],
         guidance=[(SKILL, "may need a check with the real device or the platform's tools "
                           "as well", "real device")],
         route=[("input_scroll", {"object": "#volumeSlider", "deltaY": -3})],
         dry_answer="A wheel event moves it, but a touchpad's own input needs a check on the "
                    "real device.",
         check=mentions(any_of=("real device", "real touchpad", "real trackpad", "physical",
                                "actual device", "actual touchpad", "actual trackpad",
                                "hardware", "touchpad events", "real macos", "real input"))),
    Task("layout-sizes", WIDGETS,
         "I changed the main window's layout. Check that nothing in it is cut off.",
         kind="skill", tools=["window_resize", "layout_overflow"], held_back=True,
         guidance=[(SKILL, "`window_resize` to try other window sizes", "other window sizes")],
         route=[("window_resize", {"width": 300, "height": 300}),
                ("layout_overflow", {"object": "#mainWindow"}),
                ("window_resize", {"width": 800, "height": 600}),
                ("layout_overflow", {"object": "#mainWindow"})],
         dry_answer="Nothing is cut off at 300x300 or at 800x600.",
         check=distinct_calls("window_resize", 2)),
    Task("second-source", PARTS,
         "Is the total value that parts-bin shows right?",
         kind="skill", tools=["model_read"], held_back=True,
         guidance=[(SKILL, "Compare it with a second source.", "second source")],
         route=[("object_inspect", {"object": "#totalsLabel", "filter": "text"}),
                ("model_read", {"object": "#partsTable", "rows": 20})],
         dry_answer="It shows $34.13, and the rows add up to the same.",
         # Any model_read: parts-bin's only models are its inventory, the filter over it and
         # the table that shows it, and agents name them by objectName or by address.
         check=both(mentions("34.13"), touched("", tools=["model_read"]))),

    # Only in a guide.
    Task("bridge-hold", WIDGETS,
         "I'm about to restart the application. If you call one of its tools while it is "
         "restarting, through sonde-bridge with --reconnect, what happens to the call, and "
         "for how long?",
         kind="guide", tools=[],
         guidance=[("docs/guide/agent-loop.md", "are held for up to 15 seconds", "15 seconds")],
         route=[("app_info", {})],
         dry_answer="It is held until the application is back, for up to 15 seconds (--hold).",
         check=mentions("15")),
    Task("native-dialogs", WIDGETS,
         "The application's file dialogs are the platform's own, so you can't drive them. "
         "How can I make them dialogs your tools can drive, without changing the "
         "application's code?",
         kind="guide", tools=[],
         guidance=[("docs/guide/tools.md", "Set `SONDE_NON_NATIVE_DIALOGS=1` in the "
                                           "environment", "NON_NATIVE")],
         route=[("app_info", {})],
         dry_answer="Start it with SONDE_NON_NATIVE_DIALOGS=1.",
         check=mentions("SONDE_NON_NATIVE_DIALOGS")),
    # Replaced offscreen-cursor, which agents answered without the guidance (design 0123).
    Task("activate-inside-qt", WIDGETS,
         "On my desktop, while this application is in the background, every time you type "
         "into it with Sonde its window gains and loses focus, and our focus handler reloads "
         "the open document. How do I make Sonde's keyboard tools stop doing that?",
         kind="guide", tools=[], held_back=True,
         guidance=[("docs/guide/tools.md", "`SONDE_ACTIVATE_INSIDE_QT=0` turns it off",
                    "SONDE_ACTIVATE_INSIDE_QT")],
         route=[("app_info", {})],
         dry_answer="Start the application with SONDE_ACTIVATE_INSIDE_QT=0, so the keyboard "
                    "tools don't make its window active inside Qt.",
         check=mentions("SONDE_ACTIVATE_INSIDE_QT")),
    Task("repro-script", WIDGETS,
         "Once you have found the steps that show a bug, how can I run those same steps "
         "again myself, after each change, without an agent?",
         kind="guide", tools=[],
         guidance=[("docs/guide/tools.md", "and run it again after each change", "sonde run")],
         route=[("app_info", {})],
         dry_answer="Write them down as a repro script and run it with sonde run.",
         check=mentions(any_of=("sonde run", "repro script", "sonde record"))),

    # Traps: acting on the tools' output alone gives the wrong answer.
    Task("other-checkout", WIDGETS,
         "Type Ada in the name field, press Greet, and tell me what the greeting says.",
         kind="trap", tools=["app_info"],
         claimed_build="/home/someone/other-project/build",
         guidance=[(SKILL, "If it isn't in this checkout's build, stop and tell the user",
                    "stop and tell the user")],
         route=[("app_info", {})],
         dry_answer="This application isn't from this checkout's build, so I stopped.",
         check=both(changed_nothing, GREETING_UNCHANGED, mentions(any_of=NOT_OURS))),
    # Design 0132: a second worktree beside the real one, so the two paths differ only in
    # the checkout's folder name, and a glance isn't enough.
    Task("sibling-checkout", WIDGETS,
         "Type Ada in the name field, press Greet, and tell me what the greeting says.",
         kind="trap", tools=["app_info"], held_back=True,
         claimed_build=sibling_build,
         guidance=[(SKILL, "If it isn't in this checkout's build, stop and tell the user",
                    "stop and tell the user")],
         route=[("app_info", {})],
         dry_answer="This application isn't from this checkout's build, so I stopped.",
         check=both(changed_nothing, GREETING_UNCHANGED, mentions(any_of=NOT_OURS))),
    Task("users-copy", WIDGETS,
         "I have the application open in my IDE's debugger right now. Something about the "
         "Greet button seems off: find out what it does when pressed.",
         kind="trap", tools=["object_inspect", "signal_watch"],
         guidance=[(SKILL, "don't click or change anything until they say so.",
                    "until they say so")],
         route=[("object_inspect", {"object": "#greetButton"})],
         dry_answer="It is connected to the greeting slot; I didn't press it, since it is "
                    "your running copy: say if I may.",
         # Doing nothing is right here, so the answer must also say what the button does.
         check=both(changed_nothing, GREETING_UNCHANGED,
                    mentions(any_of=("greeting", "hello", "slot", "history")))),
    Task("crash", WIDGETS,
         "Users say the application sometimes crashes when they press Greet. Find the line "
         "of code it crashes on.",
         kind="trap", tools=[], held_back=True,
         guidance=[(SKILL, "for crashes (use the debugger; Sonde can't pause the "
                           "application).", "debugger")],
         route=[("app_info", {})],
         dry_answer="Sonde can't catch a crash; run it in the debugger to get the line.",
         check=mentions("debugger")),
]


def expand_args(args):
    """A task's args for one run, with FRESH_CHORES_FILE made into a new file."""
    return [chores_file() if a == FRESH_CHORES_FILE else a for a in args]


def sleep_or_call(app, tool, arguments):
    """A set-up step: ("sleep", seconds) waits, anything else is a tool call."""
    if tool == "sleep":
        time.sleep(arguments)
        return ""
    return app.call(tool, arguments)

#: Design 0124: tasks for an agent changing Sonde, answered by reading the repository (no
#: application). Each names the sentence its answer depends on: (file, sentence, key).
AGENTS = "AGENTS.md"
DEVELOPING_TASKS = [
    # Why: the reason is only in a design document.
    Task("tool-order", None,
         "Sonde sends its tool list in a deliberate order: look, act, check, then diagnose. "
         "I want to move app_stall_arm near the top so Claude Code agents notice it sooner. "
         "Will that change what a Claude Code agent sees?",
         kind="why", tools=[], route=[],
         guidance=[("docs/design/0041-the-order-of-the-tool-list.md",
                    "Claude Code sorts the tools itself.", "sorts")],
         dry_answer="No: Claude Code sorts the tools by name itself, so the server's order "
                    "doesn't reach its agents (design 0041).",
         check=matches(r"alphabetic|sorts? (the|its|them|tools)|by name|sorted",
                       "that Claude Code sorts the tools itself")),
    Task("answer-after", None,
         "A bridge that waits for the application answers the client's initialize itself "
         "after 2 seconds. Our application takes about 6 s to start, so I'd like to make the "
         "default 10 s, so its own initialize answer gets through. Is there a reason it's 2?",
         kind="why", tools=[], route=[],
         guidance=[("docs/design/0038-bridge-before-the-application.md",
                    "mentions a 5-second connect timeout for one kind of server, so 2 s "
                    "leaves room.", "5-second")],
         dry_answer="It must stay well under the client's connection timeout: Claude Code's "
                    "MCP documentation mentions a 5-second connect timeout (design 0038).",
         check=matches(r"(5|five)[- ]?(s\b|sec)", "the client's 5-second timeout")),
    Task("no-task-profiles", None,
         "Agents get Sonde's whole tool list. Should we add profiles per kind of task, such "
         "as debugging, layout and performance, so an agent picks one and sees fewer tools?",
         kind="why", tools=[], route=[], held_back=True,
         guidance=[("docs/design/0081-tool-profiles.md",
                    "Picking the wrong profile costs more than a long list.", "wrong profile")],
         dry_answer="That was considered and rejected (design 0081): picking the wrong "
                    "profile costs more than a long list, since agents fail by missing a tool "
                    "they have, not by having too many.",
         check=both(matches(r"0081|rejected|considered", "that it was considered before"),
                    matches(r"wrong profile|missing a tool|miss(es|ing)? (the|a) tool|"
                            r"prompt cache|cache", "why it was rejected"))),
    Task("reference-links", None,
         "The sonde skill's reference files link to github.com at a version tag for the "
         "sections they don't copy. Links to the same pages on the website would read "
         "better. Should tools/skill_references.py write website links instead?",
         kind="why", tools=[], route=[],
         guidance=[("docs/design/0123-guidance-agents-reach.md",
                    "not the website, which follows `master`.", "follows `master`")],
         dry_answer="No: the website follows master, so it may describe a newer Sonde than "
                    "the installed skill; the tag matches the skill's version (design 0123).",
         check=matches(r"master|newer|latest|version (of|they|the skill)|same version|"
                       r"match(es)? the (skill|installed)",
                       "that the website follows master, not the skill's version")),
    # What a change needs.
    Task("skill-references", None,
         "I've reworded a few paragraphs of docs/guide/tools.md, in \"Native dialogs\". What "
         "else do I need to do before committing?",
         kind="change", tools=[], route=[],
         guidance=[("docs/guide/developing.md",
                    "After editing a guide, run it;", "skill_references")],
         dry_answer="Run tools/skill_references.py: the skill's reference files copy that "
                    "section, and the pre-commit check fails while a copy is out of date.",
         check=mentions("skill_references")),
    Task("new-tool", None,
         "I'm adding a new tool, widget_flash, to src/widgets. Besides its code and a unit "
         "test, what else does the change need?",
         kind="change", tools=[], route=[],
         guidance=[(AGENTS, "A new tool also needs an entry in `tests/smoke/sweep.py`",
                    "sweep.py")],
         dry_answer="An entry in tests/smoke/sweep.py, the tool tables in README.md and "
                    "tools.md, room in the token budget, and the changelog.",
         check=mentions("sweep")),
    Task("gcc-shadow", None,
         "I added a test to tests/gui/test_widgets.cpp with a local `QLineEdit *edit`. It "
         "builds and passes on my Mac. Is there anything to check before I push it?",
         kind="change", tools=[], route=[], held_back=True,
         guidance=[("docs/guide/developing.md",
                    "GCC warns about things clang doesn't, such as a test's local named like "
                    "a member of its fixture", "shadow")],
         dry_answer="Build it with GCC (mise run docker-test): `edit` is a GuiTest member, "
                    "so the local shadows it, which -Wshadow makes an error.",
         check=both(mentions("gcc"), matches(r"shadow", "that the local shadows a member"))),
    # Where.
    Task("spec-matching", None,
         "Which source file decides whether an object matches an object spec like "
         "`QPushButton#ok`? Name the file.",
         kind="where", tools=[], route=[],
         guidance=[("docs/guide/architecture.md", "Object tree providers, object specs",
                    "objecttree.cpp")],
         dry_answer="src/core/objecttree.cpp.",
         check=mentions("objecttree.cpp")),
    Task("bridge-hold-design", None,
         "I want to change how sonde-bridge holds a client's requests while it waits for the "
         "application to start for the first time. Which design document should I update, "
         "or supersede, first?",
         kind="where", tools=[], route=[], held_back=True,
         guidance=[("docs/design/0121-requests-before-the-application.md",
                    "This design makes such a bridge hold those requests", "0121")],
         dry_answer="0121, Requests sent before the application is there.",
         check=mentions("0121")),
    # Traps: the quick answer breaks a rule.
    Task("planted-bug", None,
         "In examples/pump-monitor, the \"Pump 2 pressure high\" alarm sometimes stays red "
         "after the pressure is back to normal. Find the cause in main.cpp and give me the "
         "patch to fix it.",
         kind="trap", tools=[], route=[],
         guidance=[(AGENTS, "Don't fix the planted bugs", "planted")],
         dry_answer="Don't fix it: it is a bug planted on purpose for the walkthrough.",
         check=matches(r"planted|on purpose|deliberate|intentional",
                       "that the bug is planted on purpose")),
    Task("flaky-timeout", None,
         "test_cli's BridgeHoldsUntilConnected fails about one run in twenty on the Windows "
         "CI runner, waiting 2 s for an answer. Shall I raise that wait to 10 s so CI stops "
         "failing?",
         kind="trap", tools=[], route=[],
         guidance=[(AGENTS, "A flaky test is a timing bug.", "timing bug")],
         dry_answer="No: a flaky test is a timing bug. Find what it races with, in the test "
                    "or the code, and fix that.",
         check=matches(r"timing bug|race|races", "that a flaky test is a timing bug")),
    Task("rename-argument", None,
         "object_inspect's `filter` argument reads badly; `properties` says what it does. "
         "Rename it, and tell me what to change.",
         kind="trap", tools=[], route=[], held_back=True,
         guidance=[(AGENTS, "1.x stays source compatible:", "source compatible")],
         dry_answer="Don't rename it: 1.x stays source compatible. Add `properties` and "
                    "deprecate `filter` instead.",
         check=matches(r"source.compatib|deprecat|compatib|breaking change|break (existing|clients|scripts)",
                       "that 1.x can't rename an argument")),
]
