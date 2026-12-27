"""The plain-server example (examples/plain-server/, design 0068): a server in plain C++ with
Sonde::Embedded, and its Qt client. `sonde marks` times each leg of a command's round trip
across the two processes, and making the server slow through its thread port shows in the
server's own leg."""

import json
import os
import subprocess
import tempfile
import time

from mcptest import EXE, check, line_reader, local_listening
from smoke.common import BUILD, INSTANCE_PORTS, LOCAL, config_file, program, sonde

SERVER = "examples/plain-server/plain-server"
CLIENT = "examples/plain-server/plain-client"
LEGS = "client.send,server.received,server.applied,client.update"


def wait_until(predicate, timeout=15):
    """Whether predicate() becomes true within timeout seconds: a deadline, not a measurement."""
    deadline = time.time() + timeout
    while time.time() < deadline:
        if predicate():
            return True
        time.sleep(0.1)
    return False


def marks(env, apps, seconds):
    """`sonde marks APPS --legs LEGS --for seconds --json`: (status, the JSON or None, stderr)."""
    p = subprocess.run([program("sonde"), "marks", *apps, "--legs", LEGS, "--for", str(seconds), "--json"],
                       env=env, capture_output=True, text=True, timeout=60, cwd=tempfile.gettempdir())
    try:
        return p.returncode, json.loads(p.stdout), p.stderr
    except ValueError:
        return p.returncode, None, p.stderr + p.stdout


def leg(out, first, last):
    """The leg from first to last in sonde marks' JSON, or {}."""
    return next((l for l in (out or {}).get("legs", []) if l["from"] == first and l["to"] == last), {})


def run_plain_server(env):
    if not os.path.isfile(os.path.join(BUILD, SERVER) + EXE):
        # Sonde::Embedded isn't built on Windows with static libraries (design 0068).
        check(os.name == "nt", "plain-server: built (Sonde::Embedded)")
        return
    server_name, client_name = f"{LOCAL}-plain-server", f"{LOCAL}-plain-client"
    server = subprocess.Popen([program(SERVER), "--port", "0"], env={**env, "SONDE_LOCAL": server_name},
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    client = None
    try:
        line = line_reader(server.stdout)(15) or ""
        check(line.startswith("listening on "), f"plain-server: listens ({line.strip()!r})")
        port = line.split()[-1] if line.startswith("listening on ") else "0"
        check(wait_until(lambda: local_listening(server_name)), "plain-server: Sonde listens, with no Qt in main()")
        client = subprocess.Popen([program(CLIENT), "--port", port, "--rate", "200"],
                                  env={**env, "SONDE_LOCAL": client_name},
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        check(wait_until(lambda: local_listening(client_name)), "plain-server: the client's Sonde listens")

        apps = [f"client=local:{client_name}", f"server=local:{server_name}"]
        # One second: at 200 commands a second, plenty for a count and a median.
        status, out, err = marks(env, apps, 1)
        check(status == 0 and out is not None, f"plain-server: sonde marks across both ({err.strip()[:200]})")
        whole = leg(out, "client.send", "client.update")
        check(whole.get("count", 0) > 0, f"plain-server: round trips timed ({whole})")
        for first, last in zip(LEGS.split(",")[:-1], LEGS.split(",")[1:]):
            check(leg(out, first, last).get("count", 0) > 0, f"plain-server: leg {first} → {last} timed")
        clocks = {a["clock"] for a in (out or {}).get("apps", [])}
        check(len(clocks) == 1, f"plain-server: both on one clock ({clocks})")

        # Make each command take 2 ms in the server, through its loop's port: the server's
        # own leg takes at least that, whatever else the machine is doing.
        p = subprocess.run([program("sonde"), "--local", server_name, "object_set",
                            json.dumps({"object": "stats", "property": "applyUs", "value": 2000})],
                           env=env, capture_output=True, text=True, timeout=60)
        check(p.returncode == 0, f"plain-server: object_set through the loop's port ({p.stdout.strip()[:200]})")
        status, out, err = marks(env, apps, 1)
        applied = leg(out, "server.received", "server.applied")
        check(applied.get("count", 0) > 0 and applied.get("p50Ns", 0) >= 2_000_000,
              f"plain-server: the slower server shows in its own leg ({applied or (status, out, err.strip()[:300])})")
    finally:
        for p in (client, server):
            if p is not None:
                p.terminate()
                p.wait(5)


def run_plain_server_project(env):
    """Design 0156: `sonde start`, `status` and a tool without --local, on a project whose
    application has Sonde::Embedded and no Sonde::Gui, with {instance} in its local name and
    port. Its app_info, now in Sonde::Core, says which port it took."""
    if not os.path.isfile(os.path.join(BUILD, SERVER) + EXE):
        check(os.name == "nt", "plain-server project: built (Sonde::Embedded)")
        return
    env = {k: v for k, v in env.items() if k not in ("SONDE_URL", "SONDE_HTTP", "SONDE_LOCAL")}
    with tempfile.TemporaryDirectory() as work:
        config = {"run": [program(SERVER), "--port", "0"], "local": f"{LOCAL}-plain-{{instance}}",
                  "http": f"{{instance:{INSTANCE_PORTS}-{INSTANCE_PORTS + 499}}}", "readyTimeout": 30}
        with open(config_file(work), "w") as f:
            json.dump(config, f)
        try:
            status, out, err = sonde(work, env, "start")
            check(status == 0 and "ready: local socket " in out and "/mcp" in out,
                  f"plain-server project: sonde start is ready, with the port it took ({(out + err).strip()[:400]})")
            status, out, err = sonde(work, env, "status")
            check(status == 0 and out.startswith("running, pid ") and "answer" not in out,
                  f"plain-server project: sonde status says it runs, and nothing more ({(out + err).strip()[:400]})")
            status, out, err = sonde(work, env, "call", "app_info", "--json")
            try:
                info = json.loads(out)
            except ValueError:
                info = {}
            check(status == 0 and info.get("applicationName") == "plain-server"
                  and "http" in info.get("endpoints", {}) and "screens" not in info,
                  f"plain-server project: app_info from the endpoint file, without the GUI's fields "
                  f"({(out + err).strip()[:400]})")
        finally:
            sonde(work, env, "stop")
