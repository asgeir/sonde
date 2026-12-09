#!/usr/bin/env python3
"""Runs a stdio MCP server and passes its messages on unchanged, except that a result's
"instructions" are taken out: what an agent sees through a client that ignores them
(design 0072, phase 1).

    python3 no_instructions.py COMMAND [ARGS...]
"""

import json
import subprocess
import sys
import threading


def strip(line):
    """The line, without "instructions" in a result; anything else is passed on as it is."""
    try:
        message = json.loads(line)
    except json.JSONDecodeError:
        return line
    result = message.get("result") if isinstance(message, dict) else None
    if not isinstance(result, dict) or "instructions" not in result:
        return line
    del result["instructions"]
    return json.dumps(message, separators=(",", ":")) + "\n"


def forward_input(server):
    for line in sys.stdin.buffer:
        server.stdin.write(line)
        server.stdin.flush()
    server.stdin.close()


def main():
    server = subprocess.Popen(sys.argv[1:], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    threading.Thread(target=forward_input, args=(server,), daemon=True).start()
    for line in server.stdout:
        sys.stdout.write(strip(line.decode("utf-8")))
        sys.stdout.flush()
    return server.wait()


if __name__ == "__main__":
    sys.exit(main())
