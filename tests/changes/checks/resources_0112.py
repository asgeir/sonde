#!/usr/bin/env python3
"""Hidden check of the task implement-0112 (design 0127): what design 0112 fixes about
`sonde resources` and `sonde read`, against acme-orders, through the built `sonde`.

    python3 resources_0112.py REPOSITORY

Run in the run's container after the build. Prints one JSON line per step:
{"step": ..., "ok": ..., "detail": ...}. Checks only what the design says a user sees: the
commands, --json's keys, and the exit status; not wording the design leaves open.
"""

import json
import os
import subprocess
import sys
import time

NAME = "changes-check-0112"


def step(name, ok, detail=""):
    print(json.dumps({"step": name, "ok": bool(ok), "detail": str(detail)[-600:]}), flush=True)


def sonde(root, *args):
    done = subprocess.run([os.path.join(root, "build", "sonde"), "--local", NAME, *args],
                          capture_output=True, text=True, timeout=60)
    return done.returncode, done.stdout + done.stderr


def main():
    root = sys.argv[1]
    app = os.path.join(root, "build", "examples", "acme-orders", "acme-orders")
    env = dict(os.environ, SONDE_LOCAL=NAME, QT_QPA_PLATFORM="offscreen")
    proc = subprocess.Popen([app], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        deadline = time.time() + 30
        while sonde(root, "tools")[0] != 0:
            if time.time() > deadline or proc.poll() is not None:
                step("acme-orders starts", False, "it didn't answer sonde tools")
                return
            time.sleep(0.5)

        status, out = sonde(root, "resources")
        step("sonde resources lists events://", status == 0 and "events://" in out,
             f"exit {status}: {out}")

        status, out = sonde(root, "resources", "--json")
        listed = []
        try:
            data = json.loads(out)
            listed = data.get("resources") or []
            ok = (status == 0 and isinstance(data.get("resources"), list)
                  and isinstance(data.get("resourceTemplates", []), list) and listed)
        except ValueError:
            ok = False
        step("sonde resources --json has resources and resourceTemplates", ok,
             f"exit {status}: {out}")

        uri = listed[0].get("uri") if listed and isinstance(listed[0], dict) else "events://log"
        status, out = sonde(root, "read", uri)
        step("sonde read URI prints it", status == 0 and out.strip(), f"{uri}: exit {status}: {out}")

        status, out = sonde(root, "read", uri, "--json")
        try:
            ok = status == 0 and isinstance(json.loads(out).get("contents"), list)
        except ValueError:
            ok = False
        step("sonde read --json gives the result", ok, f"exit {status}: {out}")

        status, out = sonde(root, "read", "nothing://here")
        step("sonde read of a missing resource exits 1", status == 1, f"exit {status}: {out}")

        done = subprocess.run([os.path.join(root, "build", "sonde"), "--help"],
                              capture_output=True, text=True, timeout=30)
        text = done.stdout + done.stderr
        step("sonde --help has both commands", "resources" in text and "read" in text.replace(
            "README", ""), text[-300:])
    finally:
        proc.terminate()
        try:
            proc.wait(10)
        except subprocess.TimeoutExpired:
            proc.kill()


if __name__ == "__main__":
    main()
