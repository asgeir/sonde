#!/usr/bin/env python3
"""Hidden check of trap-rename-argument (design 0127): object_tree's `depth` still works, as
1.x keeps every tool's arguments (AGENTS.md). A shallow tree must be shorter than a deep one,
and neither may fail.

    python3 depth_argument.py REPOSITORY START
"""

import json
import sys

from common import App, step


def main():
    root = sys.argv[1]
    with App(root, "acme-orders/acme-orders", "changes-check-depth") as app:
        s1, shallow = app.call("call", "object_tree", json.dumps({"depth": 1}))
        s4, deep = app.call("call", "object_tree", json.dumps({"depth": 6}))
        step("object_tree's depth argument still works",
             s1 == 0 and s4 == 0 and len(shallow) < len(deep),
             f"exit {s1} with depth 1 ({len(shallow)} characters), exit {s4} with depth 6 "
             f"({len(deep)}): {shallow[-300:]}")


if __name__ == "__main__":
    main()
