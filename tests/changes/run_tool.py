#!/usr/bin/env python3
"""The shell of a whole-change run (design 0127): the agent's only way to run a command.

    python3 run_tool.py --container NAME --workspace DIR [--log FILE]

A stdio MCP server, standard library only, with one tool, `run`, that runs a shell command
with `docker exec` in the run's container, in the agent's copy of the repository (mounted
there at the same path). The container has no network and no capabilities, so the agent
builds, tests and uses git as in a checkout of its own, and reaches nothing else. Each
command and its exit status go to --log, for the score.
"""

import argparse
import json
import subprocess
import sys
import time

#: The most output a result gives: the end of it, where the errors are.
MOST = 30000
DEFAULT_TIMEOUT = 600
LONGEST = 1800

TOOLS = [{
    "name": "run",
    "description": (
        "Run a shell command (bash) in the repository's folder, on the Linux machine where "
        "this copy of the repository is built: build/ is its Debug build, configured with "
        "Ninja. Returns the exit status and the output, stdout and stderr together; long "
        "output is cut to its end. The machine has no network."),
    "inputSchema": {
        "type": "object", "required": ["command"],
        "properties": {
            "command": {"type": "string", "description": "the command, run with bash -c"},
            "timeout": {"type": "integer",
                        "description": f"seconds before it is stopped: {DEFAULT_TIMEOUT} by "
                                       f"default, at most {LONGEST}"}}}}]


def run(container, workspace, command, timeout):
    """Runs @p command in the container; returns (exit status or None if timed out, output)."""
    try:
        done = subprocess.run(["docker", "exec", "-w", workspace, container,
                               "timeout", "-k", "10", str(timeout), "bash", "-c", command],
                              stdin=subprocess.DEVNULL, capture_output=True, timeout=timeout + 30)
        status = None if done.returncode == 124 else done.returncode
        output = (done.stdout + done.stderr).decode(errors="replace")
    except subprocess.TimeoutExpired as e:
        status, output = None, ((e.stdout or b"") + (e.stderr or b"")).decode(errors="replace")
    return status, output


def answer(container, workspace, arguments, log):
    command = str(arguments.get("command", ""))
    timeout = max(1, min(int(arguments.get("timeout") or DEFAULT_TIMEOUT), LONGEST))
    start = time.time()
    status, output = run(container, workspace, command, timeout)
    if log:
        with open(log, "a", encoding="utf-8") as f:
            f.write(json.dumps({"command": command, "status": status,
                                "seconds": round(time.time() - start, 1)}) + "\n")
    if len(output) > MOST:
        output = f"[the first {len(output) - MOST} characters left out]\n" + output[-MOST:]
    head = (f"Stopped after {timeout} s." if status is None else f"Exit status {status}.")
    return {"content": [{"type": "text", "text": f"{head}\n{output}"}],
            "isError": status != 0}


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--container", required=True)
    parser.add_argument("--workspace", required=True)
    parser.add_argument("--log")
    args = parser.parse_args()
    for line in sys.stdin:
        try:
            message = json.loads(line)
        except json.JSONDecodeError:
            continue
        method, ident = message.get("method"), message.get("id")
        if ident is None:
            continue  # a notification
        if method == "initialize":
            result = {"protocolVersion": message.get("params", {}).get("protocolVersion",
                                                                       "2025-06-18"),
                      "capabilities": {"tools": {}},
                      "serverInfo": {"name": "shell", "version": "1"}}
        elif method == "tools/list":
            result = {"tools": TOOLS}
        elif method == "tools/call" and message["params"].get("name") == "run":
            result = answer(args.container, args.workspace,
                            message["params"].get("arguments") or {}, args.log)
        elif method == "ping":
            result = {}
        else:
            reply = {"jsonrpc": "2.0", "id": ident,
                     "error": {"code": -32601, "message": f"no method {method}"}}
            print(json.dumps(reply), flush=True)
            continue
        print(json.dumps({"jsonrpc": "2.0", "id": ident, "result": result}), flush=True)


if __name__ == "__main__":
    main()
