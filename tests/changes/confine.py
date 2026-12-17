#!/usr/bin/env python3
"""A PreToolUse hook that keeps a whole-change run's agent in its copy (design 0127).

    python3 confine.py WORKSPACE

The agent's file tools run on the host. Its allow rules name only the copy, but a command it
runs in the container could make a symbolic link in the copy to anywhere on the host, and
whether Claude Code's rules follow links isn't something this test may find out by trying.
So every path a file tool is given is resolved, links and all, and refused unless it is in
the copy; a Glob or Grep pattern that is absolute or climbs out with ".." is refused too.
Any tool not listed here is refused: the agent has only these. Fails closed: input it can't
read is refused. Claude Code reads this hook from settings outside the copy, given with
--settings, so the agent can't change it.
"""

import json
import os
import sys

PATH_KEYS = {"Read": ["file_path"], "Edit": ["file_path"], "MultiEdit": ["file_path"],
             "Write": ["file_path"], "NotebookEdit": ["notebook_path"],
             "Glob": ["path"], "Grep": ["path"]}
PATTERN_KEYS = {"Glob": ["pattern"], "Grep": ["glob"]}
#: The runner's own MCP tool, which runs commands in the container.
SHELL = "mcp__shell__run"


def refuse(why):
    print(f"Refused: {why}. Only this repository's folder can be used.", file=sys.stderr)
    sys.exit(2)


def inside(path, root):
    return path == root or path.startswith(root + os.sep)


def main():
    root = os.path.realpath(sys.argv[1])
    try:
        event = json.load(sys.stdin)
        tool = event["tool_name"]
        given = event.get("tool_input") or {}
        cwd = event.get("cwd") or root
    except (ValueError, KeyError, TypeError):
        refuse("the hook couldn't read the call")
    if tool == SHELL:
        sys.exit(0)
    if tool not in PATH_KEYS:
        refuse(f"{tool} isn't one of this run's tools")
    for key in PATH_KEYS[tool]:
        value = given.get(key)
        if value is None or value == "":
            continue
        resolved = os.path.realpath(os.path.join(cwd, str(value)))
        if not inside(resolved, root):
            refuse(f"{value} is outside the repository")
    for key in PATTERN_KEYS.get(tool, []):
        value = str(given.get(key) or "")
        if os.path.isabs(value) or value.startswith("~") or ".." in value.split("/"):
            refuse(f"the pattern {value} reaches outside the repository")
    sys.exit(0)


if __name__ == "__main__":
    main()
