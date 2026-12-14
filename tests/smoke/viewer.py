"""`sonde view` (design 0071) on the plain-server example: a daemon with no windows. The
viewer adds the window tools; its windows read the server's objects through mirrors, and
write to them."""

import os
import re
import subprocess
import time

from mcptest import EXE, StdioClient, check, initialize, line_reader, local_listening, modern, text_of
from smoke.common import BUILD, LOCAL, program

SERVER = "examples/plain-server/plain-server"
CLIENT = "examples/plain-server/plain-client"
ADDED = ["ui_open", "ui_close", "ui_template_list", "ui_template_save", "ui_template_delete",
         "window_list", "window_screenshot"]

# A window of the agent's own: the server's count of applied commands, and a write.
WINDOW = """import QtQuick
Window {
    visible: true; width: 240; height: 80
    title: "applied=" + stats.applied
    Component.onCompleted: settings.mode = "viewer"
}"""


def wait_until(predicate, timeout=15):
    """Whether predicate() becomes true within timeout seconds: a deadline, not a measurement."""
    deadline = time.time() + timeout
    while time.time() < deadline:
        if predicate():
            return True
        time.sleep(0.1)
    return False


def titles(viewer):
    r = viewer.call("window_list") or {}
    return [w["title"] for w in r.get("structuredContent", {}).get("windows", [])]


def run_viewer(env):
    print("sonde view (design 0071)")
    if not os.path.isfile(os.path.join(BUILD, SERVER) + EXE) or not os.path.isfile(program("sonde-viewer")):
        # Sonde::Embedded isn't built on Windows with static libraries (design 0068).
        check(os.name == "nt", "sonde view: plain-server and sonde-viewer built")
        return
    server_name = f"{LOCAL}-viewer-server"
    server = subprocess.Popen([program(SERVER), "--port", "0"], env={**env, "SONDE_LOCAL": server_name},
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    client = viewer = None
    try:
        line = line_reader(server.stdout)(15) or ""
        port = line.split()[-1] if line.startswith("listening on ") else "0"
        check(wait_until(lambda: local_listening(server_name)), "sonde view: plain-server listens")
        client = subprocess.Popen([program(CLIENT), "--port", port, "--rate", "50"],
                                  env={**env, "SONDE_LOCAL": f"{server_name}-client"},
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

        viewer = StdioClient([program("sonde"), "--local", server_name, "view"], env=env,
                             stderr=subprocess.DEVNULL)
        viewer.send(initialize("smoke"))
        init = viewer.wait(1)
        check(init is not None and init["result"]["serverInfo"]["name"] == "plain-server",
              "sonde view: initialize answered by the server")
        viewer.send({"jsonrpc": "2.0", "method": "notifications/initialized"})
        viewer.send({"jsonrpc": "2.0", "id": 2, "method": "tools/list"})
        listed = viewer.wait(2)
        names = [t["name"] for t in (listed or {}).get("result", {}).get("tools", [])]
        check("object_inspect" in names and names[-len(ADDED):] == ADDED,
              f"sonde view: the window tools added after the server's ({names})")

        r = viewer.call("ui_open", {"template": "strip-chart", "objects": {"target": "stats"},
                                    "params": {"series": ["target.applied"]}}) or {}
        check(not r.get("isError") and "Stats#stats" in text_of(r) and "Mirror" not in text_of(r),
              f"sonde view: a strip chart of the server's stats ({text_of(r)[:200]})")
        chart = r.get("structuredContent", {}).get("window")
        r = viewer.call("ui_open", {"template": "inspector", "objects": {"target": "settings"}}) or {}
        check(not r.get("isError") and "Settings#settings" in text_of(r),
              f"sonde view: an inspector of its settings ({text_of(r)[:200]})")

        r = viewer.call("ui_open", {"qml": WINDOW, "objects": {"stats": "stats", "settings": "settings"},
                                    "intervalMs": 100}) or {}
        check(not r.get("isError"), f"sonde view: a window of the agent's own ({text_of(r)[:200]})")
        seen = set()

        def counts():
            for t in titles(viewer):
                m = re.fullmatch(r"applied=(\d+)", t)
                if m:
                    seen.add(int(m.group(1)))
            return len(seen) >= 3
        check(wait_until(counts, 20), f"sonde view: the window follows the server's count ({sorted(seen)})")

        r = viewer.call("object_inspect", {"object": "settings"}) or {}
        check('mode (dynamic) = "viewer"' in text_of(r),
              f"sonde view: the window's write reached the server ({text_of(r)[-120:]})")

        r = viewer.call("window_screenshot", {"window": chart}) or {}
        images = [c for c in r.get("content", []) if c.get("type") == "image"]
        check(len(images) == 1 and len(images[0].get("data", "")) > 1000,
              "sonde view: a screenshot of the strip chart")
        # A batch with one of the viewer's tools and one of the server's: one array back.
        viewer.send([{"jsonrpc": "2.0", "id": 801, "method": "tools/call",
                      "params": {"name": "window_list", "arguments": {}}},
                     {"jsonrpc": "2.0", "id": 802, "method": "tools/call",
                      "params": {"name": "object_inspect", "arguments": {"object": "settings"}}}])
        batch, _ = viewer.receive(lambda m: isinstance(m, list))
        ids = sorted(m.get("id") for m in batch or [])
        check(ids == [801, 802] and all("result" in m for m in batch),
              f"sonde view: a batch with a viewer tool gets one array back ({batch})")

        # A request of MCP 2026-07-28 (design 0073): the viewer's answer has the fields such
        # a result has, and its tools are added to the server's list with the caching hints.
        viewer.send(modern("tools/call", {"name": "window_list", "arguments": {}}, 803))
        r = (viewer.wait(803) or {}).get("result", {})
        check(r.get("resultType") == "complete"
              and r.get("_meta", {}).get("io.modelcontextprotocol/serverInfo", {}).get("name")
              == "plain-server", f"sonde view: a 2026-07-28 call of a viewer tool ({r.get('_meta')})")
        viewer.send(modern("tools/list", msg_id=804))
        r = (viewer.wait(804) or {}).get("result", {})
        names = [t["name"] for t in r.get("tools", [])]
        check(names[-len(ADDED):] == ADDED and r.get("ttlMs") == 0,
              f"sonde view: a 2026-07-28 tools/list has the window tools ({names[-len(ADDED):]})")

        # The server goes, a call the viewer answers comes, and the client closes stdin at
        # once: the viewer's answer still reaches it before sonde view exits.
        server.terminate()
        server.wait(5)
        viewer.send({"jsonrpc": "2.0", "id": 900, "method": "tools/call",
                     "params": {"name": "window_list", "arguments": {}}})
        status = viewer.close(10)
        answer = viewer.wait(900, 5) or {}  # read to the end of its output
        check(status == 0 and "result" in answer,
              f"sonde view: answers its own tools' calls before it exits ({status}, {answer})")
        viewer = None
    finally:
        if viewer is not None:
            viewer.close(5)
        for p in (client, server):
            if p is not None:
                p.terminate()
                p.wait(5)


CHORES = "examples/ticket-triage/app/chores"


def run_viewer_beside_windows(env):
    """`sonde view` on a widgets application without Qt Quick (design 0114): it has
    window_list and window_screenshot but not ui_open. The viewer's window is listed after
    the application's, and captured by the viewer; the application's by the application."""
    print("sonde view beside an application's windows (design 0114)")
    if not os.path.isfile(os.path.join(BUILD, CHORES) + EXE) or not os.path.isfile(program("sonde-viewer")):
        print("  skipped: chores or sonde-viewer isn't built")
        return
    app_name = f"{LOCAL}-viewer-chores"
    app = subprocess.Popen([program(CHORES)], env={**env, "SONDE_LOCAL": app_name},
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    viewer = None
    try:
        check(wait_until(lambda: local_listening(app_name)), "sonde view beside: chores listens")
        viewer = StdioClient([program("sonde"), "--local", app_name, "view"], env=env,
                             stderr=subprocess.DEVNULL)
        viewer.send(initialize("smoke"))
        viewer.wait(1)
        viewer.send({"jsonrpc": "2.0", "method": "notifications/initialized"})
        viewer.send({"jsonrpc": "2.0", "id": 2, "method": "tools/list"})
        names = [t["name"] for t in (viewer.wait(2) or {}).get("result", {}).get("tools", [])]
        check("ui_open" in names and names.count("window_list") == 1,
              f"sonde view beside: ui_open added, window_list listed once ({names})")
        r = viewer.call("ui_open", {"template": "model-table", "objects": ["choreList"]}) or {}
        check(not r.get("isError") and "object_tree and the other tools are the application's" in text_of(r),
              f"sonde view beside: ui_open says what works on its window ({text_of(r)[:300]})")
        listed = (viewer.call("window_list") or {}).get("structuredContent", {}).get("windows", [])
        mine = [w for w in listed if w.get("viewer")]
        theirs = [w for w in listed if not w.get("viewer")]
        check([w["title"] for w in mine] == ["Model: choreList"] and [w["title"] for w in theirs] == ["Chores"],
              f"sonde view beside: both windows listed ({[(w['title'], w.get('viewer')) for w in listed]})")
        for window, what in (("Model: choreList", "Model: choreList"), ("Chores", "\"Chores\"")):
            r = viewer.call("window_screenshot", {"window": window}) or {}
            images = [c for c in r.get("content", []) if c.get("type") == "image"]
            check(len(images) == 1 and what in text_of(r),
                  f"sonde view beside: a screenshot of {window} ({text_of(r)[:200]})")
    finally:
        if viewer is not None:
            viewer.close(5)
        app.terminate()
        app.wait(5)
