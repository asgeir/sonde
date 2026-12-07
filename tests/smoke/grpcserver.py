"""The grpc-server example (examples/grpc-server/, design 0068): a gRPC server whose loop waits
in its completion queue's Next() and nothing else. Sonde reads and writes the loop's state
through a CompletionQueuePort, which wakes the loop with an alarm on that queue: while the
server is idle, after a client's calls, and as it shuts down on SIGTERM. Built only with
SONDE_BUILD_GRPC_EXAMPLE, so it is skipped where gRPC isn't (CI's Linux job builds it)."""

import json
import os
import signal
import subprocess

from mcptest import EXE, check, line_reader, local_listening
from smoke.common import BUILD, LOCAL, program
from smoke.plainserver import wait_until

SERVER = "examples/grpc-server/grpc-server"
CLIENT = "examples/grpc-server/grpc-client"


def sonde(env, name, tool, args):
    """`sonde --local name TOOL ARGS`: (status, output)."""
    p = subprocess.run([program("sonde"), "--local", name, tool, json.dumps(args)],
                       env=env, capture_output=True, text=True, timeout=60)
    return p.returncode, p.stdout + p.stderr


def run_grpc_server(env):
    if not os.path.isfile(os.path.join(BUILD, SERVER) + EXE):
        print("  skip grpc-server: not built (SONDE_BUILD_GRPC_EXAMPLE is off)")
        return
    name = f"{LOCAL}-grpc-server"
    server = subprocess.Popen([program(SERVER), "--port", "0"], env={**env, "SONDE_LOCAL": name},
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    try:
        line = line_reader(server.stdout)(15) or ""
        check(line.startswith("listening on "), f"grpc-server: listens ({line.strip()!r})")
        port = line.split()[-1] if line.startswith("listening on ") else "0"
        check(wait_until(lambda: local_listening(name)), "grpc-server: Sonde listens, with no Qt in main()")

        # Idle: the loop waits in Next(), and only the port's alarm wakes it.
        status, out = sonde(env, name, "object_inspect", {"object": "stats"})
        check(status == 0 and "applied (dynamic) = 0" in out,
              f"grpc-server: an idle loop is woken through its queue ({out.strip()[:200]})")

        client = subprocess.run([program(CLIENT), "--port", port, "--count", "5"],
                                env=env, capture_output=True, text=True, timeout=60)
        check(client.returncode == 0 and client.stdout.strip().endswith("update speed 5 c5"),
              f"grpc-server: answers the client's calls ({(client.stdout + client.stderr).strip()[-200:]})")
        status, out = sonde(env, name, "object_inspect", {"object": "stats"})
        check(status == 0 and "applied (dynamic) = 5" in out, f"grpc-server: counted on its loop ({out.strip()[:200]})")

        # Written on the loop's thread, between calls; the next call sees it.
        status, out = sonde(env, name, "object_set", {"object": "settings", "property": "mode", "value": "busy"})
        check(status == 0, f"grpc-server: object_set through the loop's port ({out.strip()[:200]})")
        status, out = sonde(env, name, "object_inspect", {"object": "settings"})
        check(status == 0 and 'mode (dynamic) = "busy"' in out, f"grpc-server: the setting changed ({out.strip()[:200]})")

        # Shutting down in <sonde/grpc.h>'s order: the server, the port's alarms, the queue.
        server.send_signal(signal.SIGTERM)
        try:
            code = server.wait(15)
        except subprocess.TimeoutExpired:
            code = None
        check(code == 0, f"grpc-server: shuts down cleanly on SIGTERM (exit {code})")
    finally:
        if server.poll() is None:
            server.kill()
            server.wait(5)
