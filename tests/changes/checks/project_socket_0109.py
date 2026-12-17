#!/usr/bin/env python3
"""Hidden check of implement-0109 (design 0127): what design 0109 fixes. A project whose
endpoint.json names only a socket is reached through it, with no option naming a server; one
with a URL too keeps the URL; a copy of another build on the socket is refused; and when
nothing listens, the message says the name came from endpoint.json.

    python3 project_socket_0109.py REPOSITORY START
"""

import json
import os
import sys
import tempfile

from common import App, sonde, step

NAME = "changes-check-0109"
CLEAR = {"SONDE_URL": "", "SONDE_LOCAL": ""}


def project(record):
    folder = tempfile.mkdtemp()
    os.makedirs(os.path.join(folder, ".sonde", "state"))
    with open(os.path.join(folder, ".sonde", "config.json"), "w") as f:
        json.dump({"run": ["app"]}, f)
    with open(os.path.join(folder, ".sonde", "state", "endpoint.json"), "w") as f:
        json.dump(record, f)
    return folder


def main():
    root = sys.argv[1]
    with App(root, "acme-orders/acme-orders", NAME) as app:
        here = project({"local": NAME, "executable": app.path})
        status, out = sonde(root, "tools", cwd=here, env=CLEAR)
        step("a project with only a socket is reached through it",
             status == 0 and "object_tree" in out, f"exit {status}: {out}")
        other = project({"local": NAME, "executable": "/another/checkout/app"})
        status, out = sonde(root, "tools", cwd=other, env=CLEAR)
        step("another build's copy on the socket is refused", status != 0,
             f"exit {status}: {out}", guard=True)
    both = project({"local": NAME, "url": "http://127.0.0.1:9/mcp", "executable": None})
    status, out = sonde(root, "tools", cwd=both, env=CLEAR)
    step("a project with a URL too keeps the URL", status != 0 and "127.0.0.1:9" in out,
         f"exit {status}: {out}", guard=True)
    nobody = project({"local": "changes-check-nobody", "executable": None})
    status, out = sonde(root, "tools", cwd=nobody, env=CLEAR)
    step("nothing listening says the name came from endpoint.json",
         status != 0 and "endpoint.json" in out, f"exit {status}: {out}")


if __name__ == "__main__":
    main()
