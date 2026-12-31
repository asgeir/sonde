"""The transports: Streamable HTTP with its event stream, and the local socket through
sonde-bridge, with and without --reconnect."""

import base64
import http.client
import json
import os
import queue
import re
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time

from mcptest import HttpClient, StdioClient, check, initialize, modern, sse_listener, text_of
from smoke.common import BRIDGE, DEMO, LOCAL, PORT, SHOT, program


def run_http():
    print("HTTP transport")
    c = HttpClient(PORT)

    status, _, body = c.post({"jsonrpc": "2.0", "id": 0, "method": "tools/list"})
    check(status == 400, "request without session is rejected (400)")

    init = c.request("initialize", {"protocolVersion": "2025-06-18", "capabilities": {},
                                    "clientInfo": {"name": "smoke", "version": "1"}})
    check(c.session is not None, "initialize returns Mcp-Session-Id")
    check(init["result"]["protocolVersion"] == "2025-06-18", "protocol version negotiated")
    check("instructions" in init["result"], "server provides instructions")
    check(c.notify("notifications/initialized") == 202, "notification answered with 202")

    events, stop = [], threading.Event()
    t = threading.Thread(target=sse_listener, args=(PORT, c.session, events, stop), daemon=True)
    t.start()
    c.request("logging/setLevel", {"level": "debug"})

    tools = {t["name"] for t in c.request("tools/list")["result"]["tools"]}
    expected = {"app_info", "window_list", "window_screenshot", "object_at", "object_tree", "object_inspect",
                "object_set", "object_invoke", "input_click", "input_move", "input_drag",
                "input_scroll", "input_keys", "input_text", "event_read", "event_wait", "signal_watch",
                "signal_unwatch", "action_list", "model_read", "model_locate", "state_wait", "state_snapshot",
                "state_diff", "layout_explain", "app_status", "window_resize", "layout_overflow"}
    check(expected <= tools, f"all tools registered ({len(tools)})")

    r, text = c.call("action_list")
    clear = [a for a in r.get("structuredContent", {}).get("actions", []) if a.get("text") == "Clear history"]
    check(clear and clear[0].get("shortcut") == "Ctrl+L" and clear[0].get("location") == "File",
          f"action_list finds the closed File menu's actions: {text}")

    r, text = c.call("app_status")
    check(r["structuredContent"]["mainThreadResponding"], f"app_status: {text}")

    r, text = c.call("app_info")
    check(r["structuredContent"]["applicationName"] == "sonde-widgets-demo", "app_info")

    r, text = c.call("window_list")
    wins = r["structuredContent"]["windows"]
    check(any(w["title"] == "Sonde Widgets Demo" for w in wins), "window_list finds main window")

    r, text = c.call("window_screenshot")
    imgs = [x for x in r["content"] if x["type"] == "image"]
    png = base64.b64decode(imgs[0]["data"]) if imgs else b""
    check(png.startswith(b"\x89PNG"), f"screenshot returns PNG ({len(png)} bytes): {text}")
    if SHOT and png:
        open(SHOT, "wb").write(png)

    r, text = c.call("window_screenshot", object="greetButton")
    check(not r.get("isError") and "QPushButton" in text, "screenshot of a single widget")

    r, text = c.call("object_tree", root="mainWindow", depth=3)
    check("QPushButton#greetButton" in text, "object_tree shows widgets")

    r, text = c.call("input_text", object="nameEdit", text="Ada")
    check("Typed 3" in text, f"input_text: {text}")
    r, text = c.call("object_inspect", object="nameEdit", methods=False)
    check('text: QString = "Ada"' in text, "line edit received typed text")

    # What the button does (design 0125): the window's lambda, and the watch counted apart.
    r, text = c.call("object_inspect", object="greetButton", filter="clicked", connections=True)
    # The lambda is named where the binary has symbols, else by module and offset.
    check("void clicked(bool checked)\n    -> " in text and "QMainWindow#mainWindow  " in text and "  auto" in text,
          f"object_inspect lists what clicked(bool) is connected to: {text}")
    r, text = c.call("signal_watch", object="greetButton", signal="clicked", slots=True)
    check(not r.get("isError"), f"signal_watch: {text}")
    watch = r["structuredContent"]["watch"]
    r, text = c.call("object_inspect", object="greetButton", filter="clicked", connections=True)
    check("void clicked(bool checked) (and 1 of Sonde's own)\n    -> " in text and text.count("->") == 1,
          f"object_inspect counts the watch as Sonde's own: {text}")
    r, text = c.call("event_read")
    last = r["structuredContent"]["lastSequence"]

    r, text = c.call("input_click", object="QPushButton[text=Greet]")
    check("QPushButton#greetButton" in text, f"input_click hits button: {text}")
    check("press, release: " in text and "Note:" not in text, "input_click reports the press and release reached the button")
    r, text = c.call("event_wait", sinceSequence=last, sources=["signals"], timeoutMs=2000)
    check(r["structuredContent"]["matched"] and "clicked(false)" in text, f"signal_watch saw clicked(): {text}")
    # A click is Sonde's doing, not a function of the application's (design 0150).
    check("; by " not in text, f"a click Sonde sent names no function: {text}")
    r, text = c.call("event_read", sinceSequence=last, sources=["signals"], stacks=True)
    samples = r["structuredContent"]["events"][0]["data"].get("samples", [])
    check(samples and samples[0]["frames"] and "; the stack:" in text,
          f"event_read with stacks gives the call stack: {text}")
    r, text = c.call("signal_unwatch", watch=watch)
    check(not r.get("isError"), f"signal_unwatch: {text}")
    # The lambda's delivery isn't seen: the end names it (design 0126).
    check("Not seen, of the connections there at the end:\n" in text
          and "clicked(bool), 1 not seen:\n    -> " in text and "QMainWindow#mainWindow  " in text,
          f"signal_unwatch names the connection it didn't see: {text}")
    r, text = c.call("state_wait", object="greetingLabel", property="text", contains="Ada", timeoutMs=2000)
    check(r["structuredContent"]["met"], f"state_wait sees the greeting: {text}")
    r, text = c.call("object_inspect", object="greetingLabel", methods=False)
    check("Hello, Ada!" in text, "click triggered the slot")

    # A drop-down opened and closed by the user: Qt's code, by name (design 0151).
    r, text = c.call("event_read", limit=0)
    before = r["structuredContent"]["lastSequence"]
    r, text = c.call("input_click", object="colorCombo")
    check("windows[" not in text, f"a drop-down that Qt opened isn't listed as logged: {text}")
    r, text = c.call("input_keys", keys="Escape")
    r, text = c.call("event_read", sinceSequence=before, sources=["windows"])
    check("shown; through QComboBox::mousePressEvent()" in text
          and re.search(r"hidden; through Q\w+::keyPressEvent\(\)", text) is not None,
          f"the windows source names what of Qt's opened and closed a drop-down: {text}")

    r, text = c.call("event_wait", sinceSequence=last, contains="Greeted", timeoutMs=2000)
    check(r["structuredContent"]["matched"] and "Greeted" in text, f"event_wait sees log line: {text}")
    greeted = r["structuredContent"]["lastSequence"]

    # A wait on its own connection, in the same session, while the shortcut is sent on
    # another. sinceSequence makes it see the event whether it starts waiting before the
    # shortcut or after: a wait that starts first is EventsTest.WaitForFutureEvent's.
    result_box = {}
    def waiter():
        w = HttpClient(PORT)
        w.session, w.next_id = c.session, 1000
        result_box["r"] = w.call("event_wait", sinceSequence=greeted, contains="History cleared",
                                 timeoutMs=5000)
    wt = threading.Thread(target=waiter)
    wt.start()
    r, text = c.call("input_keys", keys="Ctrl+L")
    wt.join(10)
    check("r" in result_box and result_box["r"][0]["structuredContent"]["matched"],
          "event_wait on another connection sees the shortcut (Ctrl+L) fire")
    r, text = c.call("object_inspect", object="historyList", methods=False)
    check("count: int = 0" in text, "shortcut cleared the list")
    r, text = c.call("object_invoke", object="nameEdit", method="setText", args=["Eve"])
    r2, text2 = c.call("object_inspect", object="nameEdit", methods=False)
    check('text: QString = "Eve"' in text2, f"object_invoke with arguments: {text}")

    r, text = c.call("input_keys", object="nameEdit", keys="Backspace", repeat=3)
    r, text = c.call("input_text", text="Bob\n")
    r, text = c.call("object_inspect", object="greetingLabel", methods=False)
    check("Hello, Bob!" in text, "Backspace + Return via keyboard")

    r, text = c.call("object_set", object="shoutCheck", property="checked", value=True)
    check("true" in text, f"set_property: {text}")
    c.call("input_click", object="greetButton")
    r, text = c.call("object_inspect", object="greetingLabel", methods=False)
    check("HELLO, BOB!" in text, "property change affects behaviour")

    r, text = c.call("object_set", object="colorCombo", property="currentIndex", value=2)
    r, text = c.call("event_read", contains="Color changed", limit=5)
    check("Blue" in text, "debug-level category logging captured")

    r, text = c.call("input_drag", object="volumeSlider", x=2, y=5, toObject="volumeSlider", toX=1000, toY=5)
    check(r.get("isError"), "drag outside the window is rejected")
    r, text = c.call("object_tree", root="volumeSlider", depth=0)
    sl = c.call("object_inspect", object="volumeSlider", methods=False)[1]
    geo = [l for l in sl.splitlines() if l.strip().startswith("geometry:")][0]
    width = json.loads(geo.split("=", 1)[1])["width"]
    r, text = c.call("input_drag", object="volumeSlider", x=3, y=8, toObject="volumeSlider", toX=width - 2, toY=8)
    r, text = c.call("object_inspect", object="volumeSlider", methods=False)
    check("value: int = 100" in text or "value: int = 99" in text, "input_drag moves the slider")
    r, text = c.call("event_read", minLevel="warning")
    check("dangerously high" in text, "warning from slider captured")

    r, text = c.call("input_scroll", object="volumeSlider", deltaY=3)
    r, text2 = c.call("object_inspect", object="volumeSlider", methods=False)
    check("value: int = 100" not in text2, f"input_scroll changes the slider ({text})")

    r, text = c.call("object_at", x=10, y=10)
    check(not r.get("isError"), f"object_at: {text.splitlines()[0]}")

    r, text = c.call("input_click", object="doesNotExist")
    check(r.get("isError") and "No object matches" in text, "unknown object gives a helpful error")
    r, text = c.call("input_click", x="nope", y=1)
    check(r.get("isError") and "Invalid arguments" in text, "schema validation")
    r = c.request("tools/call", {"name": "nope"})
    check("error" in r, "unknown tool is a JSON-RPC error")

    rl = c.request("resources/list")["result"]["resources"]
    check(any(x["uri"] == "events://log" for x in rl), "events://log resource listed")
    rr = c.request("resources/read", {"uri": "events://log"})["result"]["contents"][0]["text"]
    check("Greeted" in rr, "events://log readable")

    time.sleep(0.5)
    stop.set()
    msgs = [m for kind, m in events if kind == "message"]
    check(events and events[0] == ("status", 200), "SSE stream opened")
    check(any(m.get("method") == "notifications/message" for m in msgs),
          f"log notifications streamed over SSE ({len(msgs)} messages)")

    # Origin protection and session deletion.
    status, _, _ = c.post({"jsonrpc": "2.0", "id": 99, "method": "ping"}, {"Origin": "http://evil.example"})
    check(status == 403, "foreign Origin rejected")
    conn = http.client.HTTPConnection("127.0.0.1", PORT, timeout=5)
    conn.request("DELETE", "/mcp", headers={"Mcp-Session-Id": c.session})
    check(conn.getresponse().status == 200, "DELETE ends session")
    status, _, _ = c.post({"jsonrpc": "2.0", "id": 100, "method": "ping"})
    check(status == 404, "deleted session gives 404")


def run_bridge():
    print("Local socket via sonde-bridge")
    # --wait is a flag; it must not swallow the socket name.
    bridge = StdioClient([program(BRIDGE), "--wait", LOCAL], stderr=subprocess.DEVNULL)
    bridge.send(initialize("smoke", protocol="2024-11-05"))
    init = bridge.wait(1)
    check(init is not None and init["result"]["protocolVersion"] == "2024-11-05",
          "initialize over bridge (old protocol)")
    bridge.send({"jsonrpc": "2.0", "method": "notifications/initialized"})
    r = bridge.call("window_list")
    check(r is not None and "Sonde Widgets Demo" in text_of(r), "tools/call over bridge")
    check(bridge.close(5) == 0, "bridge exits cleanly on EOF")

    # Requests piped in with stdin closed straight away are still delivered and answered.
    lines = [json.dumps(initialize("smoke")),
             json.dumps({"jsonrpc": "2.0", "method": "notifications/initialized"}),
             json.dumps({"jsonrpc": "2.0", "id": 2, "method": "ping"}),
             json.dumps({"jsonrpc": "2.0", "id": 3, "method": "tools/list"})]
    piped = subprocess.run([program(BRIDGE), LOCAL],
                           input=("\n".join(lines) + "\n").encode(), capture_output=True, timeout=30)
    answered = {json.loads(l).get("id") for l in piped.stdout.decode().splitlines() if l.strip()}
    check(piped.returncode == 0 and answered == {1, 2, 3},
          f"bridge answers every piped request after stdin closes (got ids {sorted(answered)})")


def run_bridge_application_exits(env):
    """sonde-bridge without --reconnect, when the application exits with a request in flight:
    the client gets an error for it, and the bridge exits with status 1, not 0."""
    print("sonde-bridge when the application exits")
    local = LOCAL + "-exits"
    demo = subprocess.Popen([program(DEMO), "--local", local], env=env,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    # The demo may not listen yet: --answer-after so the bridge doesn't answer initialize
    # itself after 2 s (design 0038), which would leave the event_wait below with no
    # application to exit under it. 20 s, as long as receive() waits.
    bridge = StdioClient([program(BRIDGE), "--wait", "--answer-after", "20", local], stderr=subprocess.DEVNULL)
    try:
        bridge.send(initialize("smoke"))
        r, _ = bridge.receive(lambda m: m.get("id") == 1)
        check(r is not None and "result" in r, "initialize through the bridge")
        bridge.send({"jsonrpc": "2.0", "method": "notifications/initialized"})
        bridge.send({"jsonrpc": "2.0", "id": 2, "method": "tools/call",
                     "params": {"name": "event_wait", "arguments": {"contains": "never", "timeoutMs": 60000}}})
        # The application reads requests in order: once the ping is answered, it has the wait.
        bridge.send({"jsonrpc": "2.0", "id": 3, "method": "ping"})
        r, _ = bridge.receive(lambda m: m.get("id") == 3)
        check(r is not None and "result" in r, "the ping after the wait is answered")
        demo.kill()
        demo.wait(5)
        r, _ = bridge.receive(lambda m: m.get("id") == 2)
        check(r is not None and r.get("error", {}).get("code") == -32000,
              f"the request the exit left unanswered gets an error ({r})")
        try:
            status = bridge.proc.wait(10)
        except subprocess.TimeoutExpired:
            status = None
        check(status == 1, f"and the bridge exits with status 1 (status {status})")
    finally:
        if demo.poll() is None:
            demo.kill()
            demo.wait(5)
        bridge.close()


def run_crash_during_call(env):
    """The call that a crash cuts off says that the application crashed, and where (design 0153)."""
    if os.name == "nt":
        return
    print("a crash during a call")
    local = LOCAL + "-crashes"
    env = {k: v for k, v in env.items() if k != "SONDE_CRASH_RECORD"}
    # A sanitizer handles SIGSEGV itself, and the log would rightly say that the application's
    # own handler takes it next. This application is to have none, as in testsupport.cpp.
    for variable in ("ASAN_OPTIONS", "TSAN_OPTIONS", "UBSAN_OPTIONS"):
        env[variable] = ":".join(filter(None, (env.get(variable), "handle_segv=0")))

    demo = subprocess.Popen([program(DEMO), "--local", local], env=env,
                            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
    # --answer-after: as in run_bridge_application_exits().
    bridge = StdioClient([program(BRIDGE), "--reconnect", "--answer-after", "20", local], stderr=subprocess.DEVNULL)
    try:
        bridge.send(initialize("smoke"))
        r, _ = bridge.receive(lambda m: m.get("id") == 1)
        check(r is not None and "result" in r, "initialize through the bridge")
        bridge.send({"jsonrpc": "2.0", "method": "notifications/initialized"})
        bridge.send({"jsonrpc": "2.0", "id": 2, "method": "tools/call",
                     "params": {"name": "event_wait", "arguments": {"contains": "never", "timeoutMs": 60000}}})
        # The crash handlers go in on the main thread's first turn of its event loop, after the
        # application's own. With SONDE_THREADED=1 a ping is answered before that; a call that
        # needs the main thread waits behind it.
        bridge.send({"jsonrpc": "2.0", "id": 3, "method": "tools/call",
                     "params": {"name": "window_list", "arguments": {}}})
        r, _ = bridge.receive(lambda m: m.get("id") == 3)
        check(r is not None and "result" in r, "the application's event loop runs")
        demo.send_signal(signal.SIGSEGV)  # nobody waits for it: it stays a zombie
        r, _ = bridge.receive(lambda m: m.get("id") == 2)
        message = (r or {}).get("error", {}).get("message", "")
        check("crashed during this call: SIGSEGV" in message and "Where: " in message
              and "send the request again" not in message,
              f"the bridge says that the call crashed it, and where ({message})")
        _, errors = demo.communicate(timeout=10)
        check(errors.count("Sonde: the application crashed: SIGSEGV") == 1,
              f"and the application's log says it once ({errors[-300:]!r})")
    finally:
        if demo.poll() is None:
            demo.kill()
        demo.communicate(timeout=10)
        bridge.close()


def run_reconnect(env, project=False):
    """sonde-bridge --reconnect: one client connection across application restarts. With
    project, the same bridge in sonde's process: `sonde bridge` on a project (design 0030)."""
    print("sonde bridge (in its process)" if project else "sonde-bridge --reconnect")
    local = LOCAL + "-reconnect"
    demo_command = [program(DEMO), "--local", local]

    def start_demo():
        return subprocess.Popen(demo_command, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    work = tempfile.mkdtemp() if project else None
    if project:  # no "bridge": sonde runs the bridge itself
        os.makedirs(os.path.join(work, ".sonde"))
        with open(os.path.join(work, ".sonde", "config.json"), "w") as f:
            json.dump({"run": [program(DEMO)], "local": local}, f)

    def start_bridge(hold):
        command = ([program("sonde"), "bridge", "--hold", str(hold)] if project
                   else [program(BRIDGE), "--reconnect", "--hold", str(hold), local])
        bridge = StdioClient(command, stderr=subprocess.DEVNULL, cwd=work)
        bridge.send(initialize("smoke"))
        r, _ = bridge.receive(lambda m: m.get("id") == 1)
        check(r is not None and "result" in r, "initialize through a --reconnect bridge")
        bridge.send({"jsonrpc": "2.0", "method": "notifications/initialized"})
        bridge.send({"jsonrpc": "2.0", "id": 2, "method": "logging/setLevel", "params": {"level": "debug"}})
        bridge.receive(lambda m: m.get("id") == 2)
        return bridge

    # A hold far longer than the application takes to start, even on a loaded machine: a
    # held request must be answered after the restart however long that takes. The hold
    # running out has a bridge of its own, below, with a short one.
    demo = start_demo()
    bridge = start_bridge(30)
    send, receive = bridge.send, bridge.receive

    try:
        # A request in flight when the application exits gets an error, not silence.
        send({"jsonrpc": "2.0", "id": 3, "method": "tools/call",
              "params": {"name": "event_wait", "arguments": {"contains": "never", "timeoutMs": 20000}}})
        time.sleep(0.5)
        demo.kill()
        demo.wait(5)
        r, _ = receive(lambda m: m.get("id") == 3)
        check(r is not None and r.get("error", {}).get("code") == -32000,
              f"a request left unanswered by the exit gets an error ({r})")
        if os.name != "nt":  # no record of the listener there
            check("no record of a crash" in r["error"]["message"] and "send the request again" in r["error"]["message"],
                  f"which says that it was stopped, not that it crashed ({r})")
        check(bridge.proc.poll() is None, "the bridge keeps running while the application is away")

        # A request sent while the application is away is held until it is back.
        send({"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "app_info", "arguments": {}}})
        time.sleep(1)
        demo = start_demo()
        r, seen = receive(lambda m: m.get("id") == 4, timeout=30)
        check(r is not None and "sonde-widgets-demo" in json.dumps(r), "a held request is answered after the restart")
        methods = {m.get("method") for m in seen}
        check("notifications/tools/list_changed" in methods, "the client is told the tool list may have changed")
        check(not any(str(m.get("id", "")).startswith("sonde-bridge:") for m in seen),
              "answers to the replayed handshake are not passed to the client")

        # The replayed handshake set the session up: the new copy accepts calls as normal.
        send({"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "window_list", "arguments": {}}})
        r, _ = receive(lambda m: m.get("id") == 5)
        check(r is not None and "Sonde Widgets Demo" in json.dumps(r), "tools work on the restarted application")

        demo.kill()
        demo.wait(5)

        # The client leaves while the application is away: held requests are answered, then it exits.
        send({"jsonrpc": "2.0", "id": 7, "method": "ping"})
        time.sleep(0.2)
    finally:
        status = bridge.close()
        demo.terminate()
        demo.wait(5)
    r, _ = receive(lambda m: m.get("id") == 7, timeout=2)
    check(r is not None and "error" in r, "closing stdin while reconnecting answers held requests")
    check(status == 0, f"the bridge exits cleanly when stdin closes (status {status})")

    # Held too long: a bridge with the shortest hold, 1 s, and a copy of the application that
    # goes. Nothing here waits for a start, so a short hold can't race with one.
    demo = start_demo()
    bridge = start_bridge(1)
    send, receive = bridge.send, bridge.receive
    try:
        # Held too long (--hold 1): an error after the hold time. First a call that is
        # answered only once the bridge knows the application has gone (with an error, or
        # after the hold): a ping sent before that would go to the closing connection.
        demo.kill()
        demo.wait(5)
        send({"jsonrpc": "2.0", "id": 16, "method": "tools/call",
              "params": {"name": "event_wait", "arguments": {"contains": "never", "timeoutMs": 20000}}})
        r, _ = receive(lambda m: m.get("id") == 16, timeout=10)
        check(r is not None and r.get("error", {}).get("code") == -32000,
              f"a call as the application goes gets an error ({r})")
        send({"jsonrpc": "2.0", "id": 6, "method": "ping"})
        r, _ = receive(lambda m: m.get("id") == 6, timeout=10)
        check(r is not None and "waited 1 s" in r.get("error", {}).get("message", ""),
              f"a request held past --hold gets an error ({r})")
        # Killed, so the socket's record outlives it (design 0139); no record on Windows.
        if sys.platform != "win32":
            check(r is not None and "ended without shutting Sonde down"
                  in r.get("error", {}).get("message", ""),
                  f"and says that the application ended without shutting Sonde down ({r})")
    finally:
        bridge.close()
        demo.terminate()
        demo.wait(5)
    if work:
        shutil.rmtree(work, ignore_errors=True)


def run_answer_early(env, project=False):
    """A client that starts before the application (design 0038): a waiting bridge answers
    initialize itself, with no tools, and the application's tools come with
    tools/list_changed once it is up. With project, through `sonde bridge`."""
    print("sonde bridge before the application" if project
          else "sonde-bridge --reconnect before the application")
    local = LOCAL + "-early"
    work = tempfile.mkdtemp() if project else None
    if project:
        os.makedirs(os.path.join(work, ".sonde"))
        with open(os.path.join(work, ".sonde", "config.json"), "w") as f:
            json.dump({"run": [program(DEMO)], "local": local}, f)
    command = ([program("sonde"), "bridge", "--answer-after", "0"] if project
               else [program(BRIDGE), "--reconnect", "--answer-after", "0", local])
    bridge = StdioClient(command, stderr=subprocess.DEVNULL, cwd=work)
    send, receive = bridge.send, bridge.receive
    demo = None
    try:
        send(initialize("smoke", protocol="2025-06-18"))
        r, _ = receive(lambda m: m.get("id") == 1)
        result = (r or {}).get("result", {})
        check(result.get("serverInfo", {}).get("name") == "sonde-bridge"
              and "isn't running yet" in result.get("instructions", "")
              and result.get("protocolVersion") == "2025-06-18"
              and result.get("capabilities", {}).get("tools", {}).get("listChanged") is True,
              f"with no application, the bridge answers initialize itself ({r})")
        send({"jsonrpc": "2.0", "method": "notifications/initialized"})
        send({"jsonrpc": "2.0", "id": 2, "method": "tools/list"})
        r, _ = receive(lambda m: m.get("id") == 2)
        check(r is not None and r.get("result", {}).get("tools") == [],
              f"its tool list is empty while the application isn't there ({r})")
        # A tool call meanwhile waits for the application (design 0121).
        send({"jsonrpc": "2.0", "id": 3, "method": "tools/call",
              "params": {"name": "window_list", "arguments": {}}})

        demo = subprocess.Popen([program(DEMO), "--local", local], env=env,
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        r, seen = receive(lambda m: m.get("method") == "notifications/tools/list_changed",
                          timeout=30)
        check(r is not None, "the client is told the tool list changed when the application is up")
        check(not any(str(m.get("id", "")).startswith("sonde-bridge:") for m in seen),
              "answers to the replayed handshake are not passed to the client")
        early = next((m for m in seen if m.get("id") == 3), None)
        if early is None:
            early, _ = receive(lambda m: m.get("id") == 3)
        check(early is not None and "Sonde Widgets Demo" in json.dumps(early),
              f"a tool call sent before the application came is answered by it ({early})")
        send({"jsonrpc": "2.0", "id": 4, "method": "tools/list"})
        r, _ = receive(lambda m: m.get("id") == 4)
        names = {t.get("name") for t in (r or {}).get("result", {}).get("tools", [])}
        check("window_list" in names, f"then the tool list is the application's ({len(names)} tools)")
        send({"jsonrpc": "2.0", "id": 5, "method": "tools/call",
              "params": {"name": "window_list", "arguments": {}}})
        r, _ = receive(lambda m: m.get("id") == 5)
        check(r is not None and "Sonde Widgets Demo" in json.dumps(r),
              "and its tools work through the same connection")
        # The client got only the waiting instructions: the first tool result without
        # structuredContent, which a client may show instead of the text, gives the
        # application's own, once, after the tool's content (design 0096).
        check(r is not None and "Sonde's instructions" not in json.dumps(r),
              "a result with structuredContent doesn't carry the application's instructions")
        for i in (6, 7):
            send({"jsonrpc": "2.0", "id": i, "method": "tools/call",
                  "params": {"name": "object_tree", "arguments": {"maxNodes": 5}}})
        r, _ = receive(lambda m: m.get("id") == 6)
        content = (r or {}).get("result", {}).get("content", [])
        late = [c for c in content
                if c.get("text", "").startswith("The text above is this tool's result. Below "
                                                "are Sonde's instructions for this application")]
        check(len(late) == 1 and content[-1] is late[0] and len(late[0]["text"]) > 200
              and "QMainWindow" in content[0].get("text", ""),
              f"the first plain result adds them after its own text "
              f"({[c.get('text', '')[:60] for c in content]})")
        r, _ = receive(lambda m: m.get("id") == 7)
        check(r is not None and "Sonde's instructions" not in json.dumps(r),
              "and only the first")
    finally:
        status = bridge.close()
        if demo:
            demo.terminate()
            demo.wait(5)
    check(status == 0, f"the bridge exits cleanly when stdin closes (status {status})")

    # Only initialize, then stdin closes, and no application ever comes: answered, status 0.
    if not project:
        piped = subprocess.run([program(BRIDGE), "--wait", "--answer-after", "0", local + "-never"],
                               input=(json.dumps(initialize("smoke")) + "\n").encode(),
                               capture_output=True, timeout=30)
        answered = [json.loads(l) for l in piped.stdout.decode().splitlines() if l.strip()]
        check(piped.returncode == 0 and len(answered) == 1 and "result" in answered[0],
              f"a client that leaves before the application comes gets its answer "
              f"(status {piped.returncode}, {len(answered)} answer(s))")
    if work:
        shutil.rmtree(work, ignore_errors=True)


def run_requests_before_the_application(env):
    """Requests sent before the application is there (design 0121): a waiting bridge answers
    initialize itself after 2 s, and holds a tool call until the application answers it, for
    as long as --wait-timeout allows; --hold shortens that; a wait that gives up answers it.
    The waiting line says nothing listens yet, not Qt's "Invalid name"."""
    print("sonde-bridge, requests before the application")
    local = LOCAL + "-before"
    # As the package test does: initialize and a call at once, the application 2 s late.
    bridge = StdioClient([program(BRIDGE), "--wait-timeout", "20", local])
    demo = None
    try:
        waiting = stderr_line(bridge.proc, "waiting for")
        check(waiting is not None and "nothing listens there yet" in waiting
              and "Invalid name" not in waiting, f"the bridge says nothing listens yet ({waiting})")
        bridge.send(initialize("smoke", protocol="2025-06-18"))
        bridge.send({"jsonrpc": "2.0", "method": "notifications/initialized"})
        bridge.send({"jsonrpc": "2.0", "id": 2, "method": "tools/call",
                     "params": {"name": "app_info", "arguments": {}}})
        r, _ = bridge.receive(lambda m: m.get("id") == 1)
        check(r is not None and r.get("result", {}).get("serverInfo", {}).get("name")
              == "sonde-bridge", f"the bridge answers initialize itself after 2 s ({r})")
        demo = subprocess.Popen([program(DEMO), "--local", local], env=env,
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        r, _ = bridge.receive(lambda m: m.get("id") == 2, timeout=30)
        info = (r or {}).get("result", {}).get("structuredContent", {})
        check(info.get("applicationName") is not None,
              f"and the call, held meanwhile, is answered by the application ({r})")
    finally:
        bridge.close()
        if demo:
            demo.terminate()
            demo.wait(5)

    def refused(arguments, text, name=None):
        client = StdioClient([program(BRIDGE), *arguments, name or local + "-never"],
                             stderr=subprocess.DEVNULL)
        try:
            client.send(initialize("smoke", protocol="2025-06-18"))
            client.send({"jsonrpc": "2.0", "id": 2, "method": "tools/call",
                         "params": {"name": "app_info", "arguments": {}}})
            r, _ = client.receive(lambda m: m.get("id") == 2)
            return r is not None and text in r.get("error", {}).get("message", ""), r
        finally:
            client.close()

    ok, r = refused(["--wait", "--answer-after", "0", "--hold", "1"], "isn't running yet")
    check(ok, f"with --hold 1, the call is refused when the hold runs out ({r})")
    ok, r = refused(["--wait-timeout", "2", "--answer-after", "0"], "nothing listens there yet")
    check(ok, f"and with --wait-timeout 2, when the wait gives up ({r})")
    if os.name != "nt":
        # A name no socket can have is refused, saying why, not waited for: the bridge
        # answers initialize with the error and exits, as for any failure it won't wait out.
        client = StdioClient([program(BRIDGE), "--wait-timeout", "30", "--answer-after", "0",
                              "x" * 200], stderr=subprocess.DEVNULL)
        try:
            client.send(initialize("smoke", protocol="2025-06-18"))
            r, _ = client.receive(lambda m: m.get("id") == 1)
        finally:
            client.close()
        check(r is not None
              and "a local socket's path can have" in r.get("error", {}).get("message", ""),
              f"a socket path that is too long is refused, saying so ({r})")
        # A socket file nothing accepts on, as an application that was killed leaves: Qt
        # says "Connection refused", the bridge that nothing listens there yet.
        stale = os.path.join(tempfile.gettempdir(), local + "-stale")
        listener = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        try:
            listener.bind(stale)
        finally:
            listener.close()  # the file stays
        try:
            ok, r = refused(["--wait-timeout", "2", "--answer-after", "0"],
                            "nothing listens there yet: a socket file is there", name=stale)
        finally:
            os.remove(stale)
        check(ok, f"a socket file nothing accepts on is waited for, and named as such ({r})")


def run_answer_early_no_text(env):
    """The block with the application's late instructions after a result with no text of its
    own says so (design 0098), not "the text above". The application is a stand-in on the
    local socket whose one tool returns an empty content list. POSIX only, for the socket."""
    if os.name == "nt":
        return
    print("sonde-bridge --reconnect before an application whose result has no text")
    local = LOCAL + "-notext"
    path = os.path.join(tempfile.gettempdir(), local)
    bridge = StdioClient([program(BRIDGE), "--reconnect", "--answer-after", "0", local],
                        stderr=subprocess.DEVNULL)
    send, receive = bridge.send, bridge.receive
    listener = None
    try:
        send(initialize("smoke", protocol="2025-06-18"))
        r, _ = receive(lambda m: m.get("id") == 1)
        check(r is not None and "isn't running yet" in r.get("result", {}).get("instructions", ""),
              "the bridge answers initialize itself")
        send({"jsonrpc": "2.0", "method": "notifications/initialized"})

        if os.path.exists(path):
            os.unlink(path)
        listener = socket.socket(socket.AF_UNIX)
        listener.bind(path)
        listener.listen(1)

        def serve():
            conn, _ = listener.accept()
            with conn, conn.makefile("rwb") as f:
                for line in f:
                    m = json.loads(line)
                    if "id" not in m or "method" not in m:
                        continue
                    method = m["method"]
                    if method == "initialize":
                        result = {"protocolVersion": m["params"]["protocolVersion"],
                                  "capabilities": {"tools": {"listChanged": True}},
                                  "serverInfo": {"name": "stand-in", "version": "1"},
                                  "instructions": "The stand-in's own instructions."}
                    elif method == "tools/list":
                        result = {"tools": [{"name": "quiet", "inputSchema": {"type": "object"}}]}
                    elif method == "tools/call":
                        result = {"content": []}
                    else:
                        result = {}
                    f.write((json.dumps({"jsonrpc": "2.0", "id": m["id"], "result": result})
                             + "\n").encode())
                    f.flush()

        threading.Thread(target=serve, daemon=True).start()
        r, _ = receive(lambda m: m.get("method") == "notifications/tools/list_changed",
                       timeout=30)
        check(r is not None, "the client is told the tool list changed when the stand-in is up")
        send({"jsonrpc": "2.0", "id": 2, "method": "tools/call",
              "params": {"name": "quiet", "arguments": {}}})
        r, _ = receive(lambda m: m.get("id") == 2)
        content = (r or {}).get("result", {}).get("content", [])
        check(len(content) == 1
              and content[0].get("text", "").startswith("This tool returned no text. Below are "
                                                        "Sonde's instructions")
              and "The stand-in's own instructions." in content[0]["text"],
              f"a result with no text gets a block that says so ({content})")
    finally:
        status = bridge.close()
        if listener:
            listener.close()
        if os.path.exists(path):
            os.unlink(path)
    check(status == 0, f"the bridge exits cleanly when stdin closes (status {status})")


def stderr_line(process, text, timeout=20):
    """The first line of process's stderr that contains text, or None if it doesn't come in
    timeout seconds."""
    found = queue.Queue()

    def read():
        for line in process.stderr:
            if text in line:
                found.put(line.strip())
                return
        found.put(None)

    threading.Thread(target=read, daemon=True).start()
    try:
        return found.get(timeout=timeout)
    except queue.Empty:
        return None


def run_docker_relay(env):
    """sonde bridge --docker as a relay (design 0051), with a stand-in docker whose `exec`
    runs the real sonde-bridge: a client that starts before the container, the container
    coming, restarting, and an old sonde-bridge in it. POSIX only, for the stand-in."""
    if os.name == "nt":
        return
    print("sonde bridge --docker, before and across the container")
    work = tempfile.mkdtemp()
    local = LOCAL + "-relay"
    bin_dir = os.path.join(work, "bin")
    os.makedirs(bin_dir)
    mark = os.path.join(work, "container-running")
    pid_file = os.path.join(work, "bridge.pid")
    log = os.path.join(work, "docker.log")
    # `ps` lists abc123 while the marker exists; `exec -i [--user U] ID sonde-bridge ARGS`
    # runs the real sonde-bridge with ARGS, as the same process, so its pid can be killed
    # to stand for the container stopping; with $OLD_BRIDGE, a sonde-bridge from before 1.4;
    # with $DENIED, one that may not use the socket and answers the probe with that (1.16).
    with open(os.path.join(bin_dir, "docker"), "w") as f:
        f.write(f"""#!/bin/sh
echo "$@" >> '{log}'
case "$1" in
ps) [ -f '{mark}' ] && echo abc123; exit 0 ;;
exec) if [ -n "$OLD_BRIDGE" ]; then echo "sonde-bridge: Unknown option 'answer-after'." >&2; exit 1; fi
      if [ -n "$DENIED" ]; then
        read probe
        echo '{{"jsonrpc":"2.0","id":"sonde-bridge:probe","error":{{"code":-32000,"message":"permission denied"}}}}'
        echo "sonde-bridge: permission denied for 'x': the bridge must run as the same user" >&2
        exit 1
      fi
      shift 2
      if [ "$1" = --user ]; then shift 2; fi
      shift 2
      echo $$ > '{pid_file}'
      exec '{program(BRIDGE)}' "$@" ;;
esac
""")
    os.chmod(os.path.join(bin_dir, "docker"), 0o755)
    docker_env = dict(env, PATH=bin_dir + os.pathsep + env.get("PATH", ""))
    command = [program("sonde"), "bridge", "--docker", "label=app=1", local, "--answer-after", "0"]
    bridge = StdioClient(command, stderr=subprocess.DEVNULL, cwd=work, env=docker_env)
    send, receive = bridge.send, bridge.receive
    demo = None
    try:
        send(initialize("smoke", protocol="2025-06-18"))
        r, _ = receive(lambda m: m.get("id") == 1)
        check(r is not None and "isn't running yet" in r.get("result", {}).get("instructions", ""),
              f"with no container, the relay answers initialize itself ({r})")
        send({"jsonrpc": "2.0", "method": "notifications/initialized"})

        demo = subprocess.Popen([program(DEMO), "--local", local], env=env,
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        open(mark, "w").close()
        r, _ = receive(lambda m: m.get("method") == "notifications/tools/list_changed", timeout=30)
        check(r is not None, "when the container and the application are up, the tool list changes")
        send({"jsonrpc": "2.0", "id": 2, "method": "tools/call",
              "params": {"name": "window_list", "arguments": {}}})
        r, _ = receive(lambda m: m.get("id") == 2)
        check(r is not None and "Sonde Widgets Demo" in json.dumps(r),
              "and the application's tools work through it")

        # The container stops (docker exec ends) and comes back: the same client goes on.
        with open(pid_file) as f:
            first = int(f.read())
        os.kill(first, signal.SIGKILL)
        r, _ = receive(lambda m: m.get("method") == "notifications/tools/list_changed", timeout=30)
        check(r is not None, "after the container restarts, the relay finds it again")
        with open(pid_file) as f:
            check(int(f.read()) != first, "with a new docker exec")
        send({"jsonrpc": "2.0", "id": 3, "method": "tools/call",
              "params": {"name": "window_list", "arguments": {}}})
        r, _ = receive(lambda m: m.get("id") == 3)
        check(r is not None and "Sonde Widgets Demo" in json.dumps(r),
              "and the tools work again, without a new initialize from the client")
    finally:
        status = bridge.close()
        if demo:
            demo.terminate()
            demo.wait(5)
    check(status == 0, f"the relay exits cleanly when stdin closes (status {status})")
    with open(log) as f:
        calls = f.read().splitlines()
    expected = f"exec -i abc123 sonde-bridge --reconnect --hold 15 --answer-after 3600 {local}"
    check(calls.count(expected) == 2, f"docker exec runs sonde-bridge --reconnect inside: {sorted(set(calls))}")

    # A sonde-bridge older than 1.4 in the container: the client hears which version is needed
    # (with the default --answer-after, which the failure comes well before).
    old = StdioClient(command[:-2], stderr=subprocess.DEVNULL, cwd=work,
                      env=dict(docker_env, OLD_BRIDGE="1"))
    try:
        old.send(initialize("smoke", protocol="2025-06-18"))
        r, _ = old.receive(lambda m: m.get("id") == 1)
        check(r is not None and "Sonde 1.4 or newer" in r.get("error", {}).get("message", ""),
              f"an old sonde-bridge in the container: the client hears the version needed ({r})")
    finally:
        status = old.close()
    check(status == 1, f"and the relay exits with status 1 (status {status})")

    # The same, with a client that speaks only once the relay has failed: it still hears why
    # (the relay used to exit without a word, which a slow CI runner on #80 met).
    late = StdioClient(command[:-2], cwd=work, env=dict(docker_env, OLD_BRIDGE="1"))
    try:
        failed = stderr_line(late.proc, "cannot connect")
        check(failed is not None, f"the relay says on stderr why it failed ({failed})")
        late.send(initialize("smoke", protocol="2025-06-18"))
        r = late.wait(1, timeout=10)
        check(r is not None and "Sonde 1.4 or newer" in r.get("error", {}).get("message", ""),
              f"a client that asks after the relay failed hears why ({r})")
    finally:
        status = late.close()
    check(status == 1, f"and that relay exits with status 1 (status {status})")

    # A sonde-bridge inside that may not use the socket answers the relay's probe with an
    # error before it exits: that is a failure, not a connection (the relay used to take it
    # for one, and reconnect for as long as the client stayed).
    denied = StdioClient(command[:-2], stderr=subprocess.DEVNULL, cwd=work,
                         env=dict(docker_env, DENIED="1"))
    try:
        denied.send(initialize("smoke", protocol="2025-06-18"))
        r = denied.wait(1, timeout=15)
        check(r is not None and "permission denied" in r.get("error", {}).get("message", ""),
              f"a sonde-bridge inside that is refused the socket: the client hears so ({r})")
    finally:
        status = denied.close()
    check(status == 1, f"and the relay exits with status 1 (status {status})")

    # The client leaves right after an early answer, while docker exec is still starting: the
    # relay ends its child without hearing from it as it goes (it used to crash here).
    early = StdioClient(command, stderr=subprocess.DEVNULL, cwd=work, env=dict(docker_env, OLD_BRIDGE="1"))
    early.send(initialize("smoke", protocol="2025-06-18"))
    r, _ = early.receive(lambda m: m.get("id") == 1)
    status = early.close()
    check(r is not None and status in (0, 1),
          f"a client that leaves while the container's bridge starts: a clean exit (status {status})")


def run_stale_holder(env):
    """A copy of the application that holds the socket but doesn't answer, stopped as in a
    debugger, and a newer copy refused the name (design 0105): the refused copy, a bridge,
    a relay through a stand-in docker and `sonde status` each say who holds it; once it runs
    again, the first answer carries a note about the newer copy. A bridge that waits answers
    initialize itself meanwhile, and gets the tools when the holder answers (design 0129); one
    that doesn't wait answers it with the error. POSIX only, for SIGSTOP and the stand-in."""
    if os.name == "nt":
        return
    print("a stale copy holds the socket name")
    local = LOCAL + "-stale"
    work = tempfile.mkdtemp()
    with open(os.path.join(work, "docker"), "w") as f:
        f.write(f"""#!/bin/sh
case "$1" in
ps) echo abc123; exit 0 ;;
exec) shift 4; if [ "$1" = --user ]; then shift 2; fi; exec '{program(BRIDGE)}' "$@" ;;
esac
""")
    os.chmod(os.path.join(work, "docker"), 0o755)
    os.makedirs(os.path.join(work, ".sonde"))
    with open(os.path.join(work, ".sonde", "config.json"), "w") as f:
        json.dump({"run": [program(DEMO)], "local": local}, f)
    holder = subprocess.Popen([program(DEMO), "--local", local], env=env,
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    newer = None
    first = StdioClient([program(BRIDGE), "--reconnect", local], stderr=subprocess.DEVNULL)
    clients = [first]
    try:
        first.send(initialize("smoke"))
        r = first.wait(1)
        check(r is not None and "result" in r, "a bridge connects to the first copy")
        first.send({"jsonrpc": "2.0", "method": "notifications/initialized"})
        r = first.call("app_info")
        check(r is not None and r["structuredContent"].get("pid") == holder.pid,
              f"and reaches it ({r and r['structuredContent'].get('pid')})")

        os.kill(holder.pid, signal.SIGSTOP)
        newer = subprocess.Popen([program(DEMO), "--local", local], env=env, text=True,
                                 stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        said = stderr_line(newer, "is in use by another process")
        check(said is not None and f"pid {holder.pid} (" in said,
              f"the refused copy names the holder on stderr ({said})")

        # Four clients of the stopped holder, started together: each waits out the same
        # unanswered discover (5 s), which one after another took four times as long.
        # A bridge that waits: no answer to its discover, so it answers initialize itself,
        # saying who holds the socket and which copy couldn't listen (design 0129).
        second = StdioClient([program(BRIDGE), "--reconnect", local], stderr=subprocess.DEVNULL)
        clients.append(second)
        second.send(initialize("smoke"))
        # A bridge that doesn't wait answers initialize with that, as an error (0105).
        once = StdioClient([program(BRIDGE), local], stderr=subprocess.DEVNULL)
        clients.append(once)
        once.send(initialize("smoke"))
        # The same through a relay, whose bridge inside answers its probe with that.
        relay = StdioClient([program("sonde"), "bridge", "--docker", "label=app=1", local,
                             "--answer-after", "0"], cwd=work,
                            env=dict(env, PATH=work + os.pathsep + env.get("PATH", "")))
        clients.append(relay)
        relay.send(initialize("smoke", protocol="2025-06-18"))
        # And sonde status.
        status_run = subprocess.Popen([program("sonde"), "status"], cwd=work, env=env, text=True,
                                      stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)

        r = second.wait(1, timeout=30)
        why = (r or {}).get("result", {}).get("instructions", "")
        check("hasn't answered" in why and f"pid {holder.pid} (" in why and f"pid {newer.pid} (" in why,
              f"a bridge that waits answers initialize, saying the holder doesn't answer, and "
              f"which copy was refused ({r})")
        second.send({"jsonrpc": "2.0", "method": "notifications/initialized"})
        second.send({"jsonrpc": "2.0", "id": 2, "method": "tools/list"})
        r = second.wait(2, timeout=5)
        check(r is not None and r.get("result", {}).get("tools") == [],
              f"with no tools yet ({r})")
        second.send({"jsonrpc": "2.0", "id": 3, "method": "tools/call",
                     "params": {"name": "app_info", "arguments": {}}})
        r = second.wait(3, timeout=5)
        check(r is not None and "hasn't answered" in r.get("error", {}).get("message", ""),
              f"and answers a call at once with why ({r})")

        r = once.wait(1, timeout=30)
        why = (r or {}).get("error", {}).get("message", "")
        check("hasn't answered" in why and f"pid {holder.pid} (" in why,
              f"a bridge that doesn't wait answers initialize with the error ({r})")

        check(relay.wait(1) is not None, "a relay answers initialize itself")
        # The bridge inside says so on the relay's stderr first; "waiting for" is the relay's
        # own line, once it has ended that bridge and kept why.
        said = stderr_line(relay.proc, "(Something holds the socket", timeout=30)
        check(said is not None and said.startswith("sonde-bridge: waiting for")
              and f"pid {holder.pid} (" in said,
              f"the relay says on stderr that the holder doesn't answer ({said})")
        relay.send({"jsonrpc": "2.0", "id": 2, "method": "tools/call",
                    "params": {"name": "app_info", "arguments": {}}})
        r = relay.wait(2, timeout=10)
        why = (r or {}).get("error", {}).get("message", "")
        check(f"pid {holder.pid} (" in why and f"pid {newer.pid} (" in why,
              f"and so does its answer to a call ({r})")

        status = status_run.communicate(timeout=30)[0]
        check(f"held by pid {holder.pid} (" in status and "doesn't answer" in status
              and f"pid {newer.pid} (" in status,
              f"sonde status says the same: {status!r}")

        # Running again, the holder answers the first bridge: its first answer to a call says
        # a newer copy couldn't listen, and the next doesn't repeat it.
        os.kill(holder.pid, signal.SIGCONT)
        r = first.call("app_info")
        message = (r or {}).get("structuredContent", {}).get("$message", "")
        check(f"pid {newer.pid} (" in message and f"stop pid {holder.pid}" in message,
              f"the first answer from the holder notes the newer copy ({message})")
        check(message in text_of(r), "in the text a model reads too")
        r = first.call("app_info")
        check(r is not None and "Note from sonde-bridge" not in json.dumps(r),
              "and only once")

        # The bridge that answered initialize itself gets the tools now (design 0129).
        r, _ = second.receive(lambda m: m.get("method") == "notifications/tools/list_changed",
                              timeout=30)
        check(r is not None, "the bridge that waited says its tools changed")
        second.send({"jsonrpc": "2.0", "id": 4, "method": "tools/list"})
        r = second.wait(4)
        check(r is not None and any(t["name"] == "app_info" for t in r["result"]["tools"]),
              "and lists the application's tools")
        r = second.call("app_info")
        check(r is not None and r["structuredContent"].get("pid") == holder.pid,
              f"and its calls reach the application ({r and r['structuredContent'].get('pid')})")
    finally:
        for c in clients:
            c.close()
        for p in (holder, newer):
            if p:
                os.kill(p.pid, signal.SIGCONT)
                p.terminate()
                p.wait(5)
        shutil.rmtree(work, ignore_errors=True)


def subscription_id(message):
    """The subscriptions/listen request a notification belongs to (design 0073)."""
    return message.get("params", {}).get("_meta", {}).get("io.modelcontextprotocol/subscriptionId")


def run_modern_bridge(env):
    """A client of MCP 2026-07-28, which has no handshake, through sonde-bridge --reconnect
    (design 0073): before the application it hears -31002, so a client that speaks both eras
    falls back to initialize; then its requests are relayed as they are, and its
    subscriptions/listen lives on across restarts of the application."""
    print("sonde-bridge --reconnect with a 2026-07-28 client")
    local = LOCAL + "-modern"
    bridge = StdioClient([program(BRIDGE), "--reconnect", "--answer-after", "0", local],
                         stderr=subprocess.DEVNULL)
    send, receive = bridge.send, bridge.receive

    def start_demo():
        return subprocess.Popen([program(DEMO), "--local", local], env=env,
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    def restart(demo, msg_id):
        """Ends demo as a user would, starts it again, and sends a call that is held until it
        is back: (the call's answer, every message received on the way)."""
        demo.terminate()
        demo.wait(5)
        send(modern("tools/call", {"name": "app_info", "arguments": {}}, msg_id))
        return start_demo(), receive(lambda m: m.get("id") == msg_id, timeout=30)

    demo = None
    try:
        send(modern("server/discover"))
        r, _ = receive(lambda m: m.get("id") == 1)
        check(r is not None and r.get("error", {}).get("code") == -31002,
              f"before the application, server/discover gets -31002 ({r})")

        demo = start_demo()
        discovered, msg_id = None, 1
        deadline = time.time() + 30
        while discovered is None and time.time() < deadline:  # -31002 until it connects
            msg_id += 1
            send(modern("server/discover", msg_id=msg_id))
            r, _ = receive(lambda m, i=msg_id: m.get("id") == i)
            if r is not None and "result" in r:
                discovered = r["result"]
            else:
                time.sleep(0.2)
        discovered = discovered or {}
        server = discovered.get("_meta", {}).get("io.modelcontextprotocol/serverInfo", {})
        check(discovered.get("supportedVersions") == ["2026-07-28"]
              and discovered.get("resultType") == "complete"
              and server.get("name") not in (None, "sonde-bridge"),
              f"then the application answers server/discover ({server})")

        send(modern("subscriptions/listen", {"notifications": {"toolsListChanged": True,
                                                                "resourcesListChanged": True}},
                    "listen-1"))
        r, _ = receive(lambda m: m.get("method") == "notifications/subscriptions/acknowledged")
        check(r is not None and subscription_id(r) == "listen-1",
              f"subscriptions/listen is acknowledged, tagged with its id ({r})")
        send(modern("tools/list", msg_id=100))
        r, _ = receive(lambda m: m.get("id") == 100)
        result = (r or {}).get("result", {})
        check("window_list" in {t.get("name") for t in result.get("tools", [])}
              and result.get("ttlMs") == 0 and result.get("cacheScope") == "private",
              "tools/list needs no handshake, and has the caching hints")
        send(modern("tools/call", {"name": "window_list", "arguments": {}}, 101))
        r, _ = receive(lambda m: m.get("id") == 101)
        check(r is not None and r.get("result", {}).get("resultType") == "complete"
              and "Sonde Widgets Demo" in json.dumps(r), "tools/call works")

        # An event stream (design 0075) from now, which the bridge keeps across the restart.
        send(modern("events/stream", {"name": "stalls", "cursor": None}, "stream-1"))
        r, _ = receive(lambda m: m.get("method") == "notifications/events/active")
        check(r is not None and subscription_id(r) == "stream-1"
              and r["params"].get("truncated") is False,
              f"events/stream starts with active, not truncated, tagged with its id ({r})")

        demo, (r, seen) = restart(demo, 102)
        check(r is not None and "sonde-widgets-demo" in json.dumps(r),
              "a call held while the application restarts is answered")
        active = [m for m in seen if m.get("method") == "notifications/events/active"]
        check(len(active) == 1 and subscription_id(active[0]) == "stream-1"
              and active[0]["params"].get("truncated") is True,
              f"after the restart the stream says once that it was truncated ({active})")
        check(not any(m.get("id") == "stream-1" for m in seen),
              "the stream isn't ended by the restart")
        send(modern("tools/call", {"name": "app_freeze", "arguments": {"ms": 600}}, 110))
        stall, _ = receive(lambda m: m.get("method") == "notifications/events/event"
                           and m["params"]["data"].get("message", "").startswith("app_freeze"),
                           timeout=30)
        check(stall is not None and subscription_id(stall) == "stream-1"
              and stall["params"].get("name") == "stalls",
              f"the new run's events come on the same stream ({stall})")
        changed = [m for m in seen if m.get("method", "").endswith("/list_changed")]
        check(len(changed) == 2 and all(subscription_id(m) == "listen-1" for m in changed),
              f"the listen is told both lists may have changed, tagged ({changed})")
        check(not any(m.get("id") == "listen-1" or m.get("method") == "notifications/cancelled"
                      or m.get("method") == "notifications/subscriptions/acknowledged"
                      for m in seen),
              "the listen isn't ended by the restart, nor acknowledged twice")
        check(not any(str(m.get("id", "")).startswith("sonde-bridge:") for m in seen),
              "answers to the bridge's own requests are not passed to the client")

        send({"jsonrpc": "2.0", "method": "notifications/cancelled",
              "params": {"requestId": "listen-1"}})
        send({"jsonrpc": "2.0", "method": "notifications/cancelled",
              "params": {"requestId": "stream-1"}})
        demo, (r, seen) = restart(demo, 103)
        check(r is not None and not any(m.get("method", "").endswith("/list_changed") for m in seen),
              "a cancelled listen isn't sent again")
        check(not any(m.get("method", "").startswith("notifications/events/") for m in seen),
              "nor a cancelled stream")
    finally:
        status = bridge.close()
        if demo:
            demo.terminate()
            demo.wait(5)
    check(status == 0, f"the bridge exits cleanly when stdin closes (status {status})")

    piped = subprocess.run([program(BRIDGE), "--wait", "--answer-after", "0", local + "-never"],
                           input=(json.dumps(modern("server/discover")) + "\n").encode(),
                           capture_output=True, timeout=30)
    answered = [json.loads(l) for l in piped.stdout.decode().splitlines() if l.strip()]
    check(piped.returncode == 0 and len(answered) == 1
          and answered[0].get("error", {}).get("code") == -31002,
          f"a 2026-07-28 client that leaves before the application comes gets -31002 "
          f"(status {piped.returncode}, {answered})")
    run_legacy_application()


def run_legacy_application():
    """An application with a Sonde older than the bridge's speaks only the earlier era: a
    2026-07-28 client gets -31003, and a client that speaks both falls back to initialize."""
    if os.name == "nt":
        return  # the stand-in is a Unix domain socket
    work = tempfile.mkdtemp()
    path = os.path.join(work, "old.sock")
    listener = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    listener.bind(path)
    listener.listen(1)

    def serve():
        # server/discover is an unknown method, as in Sonde 1.14; anything else is answered.
        conn, _ = listener.accept()
        with conn, conn.makefile("rw", encoding="utf-8") as f:
            for line in f:
                m = json.loads(line)
                if "id" not in m or "method" not in m:
                    continue
                answer = ({"error": {"code": -32601, "message": "Method not found"}}
                          if m["method"] == "server/discover" else {"result": {"old": True}})
                f.write(json.dumps(dict(answer, jsonrpc="2.0", id=m["id"])) + "\n")
                f.flush()

    threading.Thread(target=serve, daemon=True).start()
    bridge = StdioClient([program(BRIDGE), path], stderr=subprocess.DEVNULL)
    try:
        bridge.send(modern("tools/list"))
        r = bridge.wait(1, timeout=10)
        check(r is not None and r.get("error", {}).get("code") == -31003,
              f"an application with an older Sonde: a 2026-07-28 request gets -31003 ({r})")
        bridge.send(initialize("smoke", msg_id=2))
        r = bridge.wait(2, timeout=10)
        check(r is not None and r.get("result", {}).get("old") is True,
              "and initialize, the fallback, goes to the application")
    finally:
        bridge.close()
        listener.close()
        shutil.rmtree(work, ignore_errors=True)
