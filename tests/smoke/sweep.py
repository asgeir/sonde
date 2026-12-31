"""Every tool against the running stream-player, with ordinary arguments (design 0060): on the
whole application, on an object of a worker thread, and on a main-thread object. A call
passes if it is answered, as a result or as a tool error; ThreadSanitizer, in the TSan
workflow, reports a tool that reads the worker object from the main thread."""

import json
import re
import time

from mcptest import check

WORKER = "s1.audio.3.queue"  # the audio queue, on a thread of its own with an event loop
MAIN = "openButton"  # a Qt Quick button in the player's window
PORTED = "s1-audio-decode.loop"  # a decoder loop's state, through its thread's port (0062)
SNAPSHOT = "s1-audio-device"  # the audio device's snapshot (0062)

# For each tool, the calls to make, in order. "<worker>" and "<main>" are the two objects;
# "<snapshot>" and "<trace>" are what an earlier call in the sweep answered.
CALLS = {
    "window_list": [{}],
    "window_screenshot": [{}, {"object": "<worker>"}, {"object": "<main>"}],
    "object_tree": [{"depth": 3}, {"root": "<worker>"}, {"root": "<main>"}],
    "object_inspect": [{"object": "<worker>"}, {"object": "<main>"}, {"object": "<ported>"},
                       {"object": "<snapshot>"},
                       # One value, a part at a time (design 0094), on each kind of object.
                       {"object": "<worker>", "property": "queued", "from": 0},
                       {"object": "<main>", "property": "objectName"},
                       {"object": "<ported>", "property": "extraCostUs"},
                       {"object": "<snapshot>", "property": "tickMs"},
                       # Each signal's connections (design 0125), read on the object's thread.
                       {"object": "<worker>", "connections": True},
                       {"object": "<main>", "connections": True},
                       {"object": "<ported>", "connections": True}],
    "object_at": [{"x": 20, "y": 20}],
    "input_move": [{"object": "<worker>"}, {"object": "<main>"}],
    "input_click": [{"object": "<worker>"}, {"object": "<main>"}],
    "input_text": [{"object": "<worker>", "text": "x"}, {"object": "insertStage1", "text": "gain -1"}],
    "input_keys": [{"object": "<worker>", "keys": "Tab"}, {"object": "<main>", "keys": "Tab"}],
    "input_scroll": [{"object": "<worker>", "deltaY": -120}, {"object": "<main>", "deltaY": -120}],
    "input_drag": [{"object": "<worker>", "toX": 5, "toY": 5}, {"object": "<main>", "toX": 5, "toY": 5}],
    "state_wait": [{"object": "<worker>", "property": "queued", "notEquals": -1, "timeoutMs": 200},
                   {"object": "<main>", "property": "visible", "equals": True, "timeoutMs": 200},
                   {"exists": "<worker>", "timeoutMs": 200},
                   {"still": True, "settleMs": 50, "timeoutMs": 200}],
    "event_read": [{"limit": 5}, {"sources": ["stalls"]}, {"limit": 0}],
    "event_wait": [{"timeoutMs": 100}],
    "mark_read": [{}, {"names": ["decode.*"], "limit": 5}],
    "model_read": [{"object": "<worker>"}, {"object": "<main>"}, {"object": "<ported>"}],
    "model_locate": [{"object": "<worker>", "row": 0}, {"object": "<main>", "row": 0}],
    "action_list": [{}],
    "object_invoke": [{"object": "<worker>", "method": "keyFrameNeeded"},
                      {"object": "<main>", "method": "forceActiveFocus"},
                      # A port's object: its methods, on its thread (design 0102).
                      {"object": "<ported>", "method": "sweep"}],
    "object_set": [{"object": "<worker>", "property": "sweep", "value": 1},
                   {"object": "<main>", "property": "sweep", "value": 1},
                   {"object": "<ported>", "property": "extraCostUs", "value": 0},
                   {"object": "<snapshot>", "property": "tickMs", "value": 1}],
    "state_snapshot": [{}, {"root": "<worker>"}, {"root": "<main>"}, {"root": "<ported>"},
                       {"root": "<snapshot>"}],
    "state_diff": [{"from": "<snapshot>"}],
    "state_record": [{"objects": {"q": "<worker>"}, "series": ["q.queued"], "durationMs": 200},
                     {"objects": {"b": "<main>"}, "series": ["b.width"], "durationMs": 200}],
    "layout_explain": [{"object": "<worker>"}, {"object": "<main>"}],
    "layout_overflow": [{"object": "<worker>"}, {"object": "<main>"}],
    "signal_watch": [{"object": "<worker>", "signal": "output"}, {"object": "<main>", "signal": "clicked"},
                     {"object": "<main>", "signal": "visibility"},
                     {"object": "<worker>", "signal": "output", "slots": True}],
    "signal_unwatch": [{"all": True}],
    "signal_trace_start": [{"object": "<main>"}, {"object": "<worker>"},
                           {"object": "<worker>", "slots": True}],
    "signal_trace_stop": [{"trace": "<trace>"}],
    "app_info": [{}],
    "app_status": [{}],
    "app_stall_arm": [{"forMs": 500}],
    "app_freeze": [{"ms": 100}, {"ms": 100, "object": "<worker>"}, {"ms": 100, "object": "<ported>"}],
    "app_handover": [{"to": "user", "message": "The sweep"}, {"to": "close"}],
    "window_resize": [{"width": 900, "height": 700}],
    "qml_eval": [{"object": "<worker>", "expression": "1 + 1"}, {"object": "<main>", "expression": "text"}],
    "qml_binding": [{"object": "<worker>"}, {"object": "<main>", "property": "text"}],
    "ui_template_list": [{}],
    "ui_template_save": [{"name": "sweep", "qml": "import QtQuick\nRectangle { width: 40; height: 40 }"}],
    "ui_open": [{"template": "sweep"},
                {"qml": "import QtQuick\nItem { property var q }", "objects": {"q": "<worker>"}}],
    "ui_close": [{"all": True}],
    "ui_template_delete": [{"name": "sweep"}],
}

# Tools left out of the sweep, and why. Empty: every tool is called.
LEFT_OUT = {}

# The tools of each profile below full (design 0081); full has every tool.
MONITOR = {"app_info", "app_status", "event_read", "event_wait", "mark_read", "object_inspect"}
OBSERVE = MONITOR | {
    "window_list", "window_screenshot", "object_tree", "object_at", "model_read", "action_list",
    "state_wait", "state_snapshot", "state_diff", "state_record", "layout_explain",
    "layout_overflow", "qml_binding", "signal_watch", "signal_unwatch", "signal_trace_start",
    "signal_trace_stop", "app_stall_arm", "ui_template_list"}
PROFILES = {"monitor": MONITOR, "observe": OBSERVE}
# What a session of a profile is told when it calls a tool its profile doesn't list.
REFUSED = {"monitor": "isn't available: this endpoint is for monitoring.",
           "observe": "isn't available: this endpoint is for observing."}

# Qt's own complaints about an object used from the wrong thread.
WRONG_THREAD = re.compile(r"(another|different) thread|Timers cannot|QBasicTimer can only")


def fill(value, found):
    """value with its placeholders replaced: the two objects, and what earlier calls gave."""
    if isinstance(value, dict):
        return {k: fill(v, found) for k, v in value.items()}
    if isinstance(value, list):
        return [fill(v, found) for v in value]
    if value == "<worker>":
        return WORKER
    if value == "<main>":
        return MAIN
    if value == "<ported>":
        return PORTED
    if value == "<snapshot>":
        return SNAPSHOT
    if isinstance(value, str) and value.startswith("<") and value.endswith(">"):
        return found.get(value[1:-1], "")
    return value


def run_sweep(client, log_path, label="sweep", events=False, profile=None):
    """Calls every tool as CALLS says, and checks each call is answered. log_path is the
    application's output, checked for Qt's warnings about threads. label starts each check's
    name. With events (a 2026-07-28 client), also polls every event type of the Events
    extension (design 0075) for all the sweep left in the buffer. With profile ("monitor" or
    "observe"), only that profile's tools are listed and called; each of the others is
    refused, as a tool error that says why (design 0081)."""
    listed = [t["name"] for t in client.request("tools/list")["result"]["tools"]]
    missing = [t for t in listed if t not in CALLS and t not in LEFT_OUT]
    check(not missing, f"{label}: every tool is in the sweep (missing: {', '.join(missing) or 'none'})")
    expected = [t for t in CALLS if profile is None or t in PROFILES[profile]]
    stale = [t for t in expected if t not in listed]
    check(not stale, f"{label}: every tool in the sweep is served (not served: {', '.join(stale) or 'none'})")
    if profile is not None:
        extra = [t for t in listed if t not in PROFILES[profile]]
        check(not extra, f"{label}: only the {profile} profile's tools are listed "
              f"(others: {', '.join(extra) or 'none'})")
        wrong = []
        for tool in CALLS:
            if tool in PROFILES[profile]:
                continue
            result = client.request("tools/call", {"name": tool, "arguments": {}}).get("result", {})
            text = "".join(c.get("text", "") for c in result.get("content", []))
            if not result.get("isError") or text != f"{tool} {REFUSED[profile]}":
                wrong.append(f"{tool}: {text or result}")
        check(not wrong, f"{label}: every other tool is refused, saying why"
              + ("" if not wrong else ": " + "; ".join(wrong)))

    found = {}
    for tool, calls in CALLS.items():
        if tool not in listed:
            continue
        unanswered = []
        slowest = (0.0, 0, None)  # (seconds, the answer's bytes, arguments)
        for args in calls:
            arguments = fill(args, found)
            started = time.monotonic()
            try:
                body = client.request("tools/call", {"name": tool, "arguments": arguments})
            except Exception as e:  # a dropped connection, a timeout, a status other than 200
                unanswered.append(f"{arguments}: {e}")
                continue
            took = time.monotonic() - started
            if took > slowest[0]:
                slowest = (took, len(json.dumps(body)), arguments)
            if "result" not in body and "error" not in body:
                unanswered.append(f"{arguments}: {body}")
                continue
            structured = body.get("result", {}).get("structuredContent", {})
            for key in ("snapshot", "trace"):
                if key in structured:
                    found[key] = structured[key]
            # The keyboard tools say where focus was and is (design 0099).
            if (tool in ("input_keys", "input_text") and not body.get("result", {}).get("isError")
                    and not {"focusBefore", "focusAfter"} <= set(structured)):
                unanswered.append(f"{arguments}: no focusBefore and focusAfter in {structured}")
        # A call that took a second names itself, with its answer's size: on a Windows CI
        # runner some took ten (the smoke test's slowest steps), where they take milliseconds
        # elsewhere.
        seconds, size, arguments = slowest
        took = f" (slowest {seconds:.1f} s, {size // 1000} kB, {arguments})" if seconds >= 1 else ""
        check(not unanswered, f"{label}: {tool}, {len(calls)} call(s) answered{took}"
              + ("" if not unanswered else ": " + "; ".join(unanswered)))

    if events:
        types = [t["name"] for t in client.request("events/list")["result"]["events"]]
        check({"log", "stalls", "focus", "windows", "signals"} <= set(types),
              f"{label}: events/list has Sonde's sources ({', '.join(types)})")
        for name in types:
            # A cursor from another run: the whole buffer, marked truncated.
            body = client.request("events/poll", {"name": name, "cursor": "0:0", "maxEvents": 1000})
            result = body.get("result", {})
            wrong = [e for e in result.get("events", []) if e.get("name") != name]
            check("events" in result and result.get("truncated") is True and not wrong,
                  f"{label}: events/poll {name}, {len(result.get('events', []))} event(s)"
                  + ("" if "result" in body else f": {body}"))

    with open(log_path, encoding="utf-8", errors="replace") as f:
        complaints = [line.strip() for line in f if WRONG_THREAD.search(line)]
    check(not complaints, f"{label}: no warnings about objects used from another thread"
          + ("" if not complaints else ": " + " | ".join(complaints[:5])))
