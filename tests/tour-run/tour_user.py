#!/usr/bin/env python3
"""tour-user: the user agent's only tools in a tour run (design 0076).

    python3 tour_user.py --container NAME --shots DIR

A stdio MCP server, standard library only. Its tools look at the container's X screen and
act on it with xdotool, as a person's mouse and keyboard do: through the X server and the
window manager, never through Sonde. Every action answers with a screenshot taken after it,
so the agent sees what it did; each screenshot is also saved in --shots.
"""

import argparse
import base64
import json
import os
import subprocess
import sys
import time

WIDTH, HEIGHT = 1280, 800
SETTLE = 0.4  # seconds between an action and the screenshot after it

POINT = {"x": {"type": "integer", "description": "pixels from the left of the screenshot"},
         "y": {"type": "integer", "description": "pixels from the top"}}

TOOLS = [
    {"name": "screenshot", "description": "Look at the whole screen.",
     "inputSchema": {"type": "object", "properties": {}}},
    {"name": "click", "description": "Click at a point, with the left button unless told.",
     "inputSchema": {"type": "object", "required": ["x", "y"], "properties": dict(
         POINT, button={"type": "string", "enum": ["left", "middle", "right"]})}},
    {"name": "double_click", "description": "Double-click at a point.",
     "inputSchema": {"type": "object", "required": ["x", "y"], "properties": POINT}},
    {"name": "drag", "description": "Press the left button at one point, move to another, "
                                    "and release.",
     "inputSchema": {"type": "object", "required": ["x", "y", "toX", "toY"],
                     "properties": dict(POINT, toX={"type": "integer"},
                                        toY={"type": "integer"})}},
    {"name": "scroll", "description": "Turn the mouse wheel over a point.",
     "inputSchema": {"type": "object", "required": ["x", "y", "direction"], "properties": dict(
         POINT, direction={"type": "string", "enum": ["up", "down", "left", "right"]},
         clicks={"type": "integer", "description": "wheel steps, 3 by default"})}},
    {"name": "type_text", "description": "Type text with the keyboard, into whatever has "
                                         "the keyboard focus.",
     "inputSchema": {"type": "object", "required": ["text"],
                     "properties": {"text": {"type": "string"}}}},
    {"name": "press_keys", "description": "Press keys or combinations, in order: "
                                          "\"Return\", \"ctrl+n\", \"Tab Tab space\".",
     "inputSchema": {"type": "object", "required": ["keys"],
                     "properties": {"keys": {"type": "string"}}}},
]

BUTTONS = {"left": "1", "middle": "2", "right": "3"}
WHEEL = {"up": "4", "down": "5", "left": "6", "right": "7"}


class Screen:
    def __init__(self, container, shots):
        self.container = container
        self.shots = shots
        self.count = 0
        os.makedirs(shots, exist_ok=True)

    def run(self, *command, binary=False):
        done = subprocess.run(["docker", "exec", self.container, *command],
                              capture_output=True, timeout=30)
        if done.returncode != 0:
            raise RuntimeError(done.stderr.decode(errors="replace").strip()
                               or f"{command[0]} failed")
        return done.stdout if binary else done.stdout.decode(errors="replace")

    def xdotool(self, *args):
        self.run("xdotool", *args)

    def screenshot(self):
        png = self.run("import", "-silent", "-window", "root", "png:-", binary=True)
        self.count += 1
        with open(os.path.join(self.shots, f"{self.count:04d}.png"), "wb") as f:
            f.write(png)
        return png

    def act(self, name, a):
        if name == "click":
            self.xdotool("mousemove", "--sync", str(a["x"]), str(a["y"]),
                         "click", BUTTONS[a.get("button", "left")])
        elif name == "double_click":
            self.xdotool("mousemove", "--sync", str(a["x"]), str(a["y"]),
                         "click", "--repeat", "2", "--delay", "80", "1")
        elif name == "drag":
            # In steps, as a hand moves: a press and a single jump isn't a drag to Qt.
            self.xdotool("mousemove", "--sync", str(a["x"]), str(a["y"]), "mousedown", "1")
            for i in range(1, 11):
                x = a["x"] + (a["toX"] - a["x"]) * i // 10
                y = a["y"] + (a["toY"] - a["y"]) * i // 10
                self.xdotool("mousemove", "--sync", str(x), str(y))
                time.sleep(0.02)
            self.xdotool("mouseup", "1")
        elif name == "scroll":
            self.xdotool("mousemove", "--sync", str(a["x"]), str(a["y"]),
                         "click", "--repeat", str(a.get("clicks", 3)), "--delay", "50",
                         WHEEL[a["direction"]])
        elif name == "type_text":
            self.xdotool("type", "--delay", "30", "--", a["text"])
        elif name == "press_keys":
            self.xdotool("key", "--delay", "60", "--", *a["keys"].split())
        elif name != "screenshot":
            raise RuntimeError(f"no tool {name}")
        if name != "screenshot":
            time.sleep(SETTLE)


def answer(message_id, result=None, error=None):
    reply = {"jsonrpc": "2.0", "id": message_id}
    if error is not None:
        reply["error"] = {"code": -32601, "message": error}
    else:
        reply["result"] = result
    sys.stdout.write(json.dumps(reply) + "\n")
    sys.stdout.flush()


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--container", required=True)
    parser.add_argument("--shots", required=True)
    args = parser.parse_args()
    screen = Screen(args.container, args.shots)
    for line in sys.stdin:
        try:
            message = json.loads(line)
        except json.JSONDecodeError:
            continue
        method, message_id = message.get("method"), message.get("id")
        if message_id is None:
            continue  # a notification
        if method == "initialize":
            answer(message_id, {
                "protocolVersion": message.get("params", {}).get("protocolVersion",
                                                                 "2025-06-18"),
                "capabilities": {"tools": {}},
                "serverInfo": {"name": "tour-user", "version": "1"},
                "instructions": f"The screen is {WIDTH}x{HEIGHT} pixels; points are in "
                                "the screenshot's pixels."})
        elif method == "tools/list":
            answer(message_id, {"tools": TOOLS})
        elif method == "tools/call":
            params = message.get("params", {})
            try:
                screen.act(params.get("name"), params.get("arguments") or {})
                png = screen.screenshot()
                answer(message_id, {"content": [
                    {"type": "image", "mimeType": "image/png",
                     "data": base64.b64encode(png).decode()}]})
            except Exception as e:  # tell the agent, and go on
                answer(message_id, {"isError": True,
                                    "content": [{"type": "text", "text": str(e)}]})
        elif method == "ping":
            answer(message_id, {})
        else:
            answer(message_id, error=f"no method {method}")


if __name__ == "__main__":
    main()
