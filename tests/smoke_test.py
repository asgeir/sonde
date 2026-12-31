#!/usr/bin/env python3
"""End-to-end smoke test for Sonde using the widgets demo.

    python3 tests/smoke_test.py [build-dir] [--screenshot out.png]

Starts sonde-widgets-demo on the offscreen platform, then talks MCP to it
over Streamable HTTP (including the SSE notification stream) and over the
local socket via sonde-bridge. Uses only the Python standard library.
"""

import os
import subprocess
import sys
import time

from mcptest import report, slowest_steps, wait_for_port
from smoke.common import DEMO, LOCAL, PORT, program, remove_stale_sockets
from smoke.grpcserver import run_grpc_server
from smoke.plainserver import run_plain_server, run_plain_server_apps, run_plain_server_project
from smoke.viewer import run_viewer, run_viewer_beside_windows
from smoke.project import (check_bridge_commands, check_log_relay, check_start_failures, run_example_configs, run_instances, run_launcher,
                           run_old_names, run_templates)
from smoke.scripts import run_repro_example, run_tour
from smoke.streamplayer import run_stream_player
from smoke.transports import (run_answer_early, run_answer_early_no_text, run_requests_before_the_application, run_bridge, run_bridge_application_exits, run_crash_during_call, run_docker_relay, run_http,
                              run_modern_bridge, run_reconnect, run_stale_holder)


def timed(times, name, run, *args, **kwargs):
    """Runs a section, run(*args, **kwargs), and notes how long it took in times."""
    start = time.monotonic()
    try:
        run(*args, **kwargs)
    finally:
        times.append((time.monotonic() - start, name))


def main():
    env = dict(os.environ)
    env.setdefault("QT_QPA_PLATFORM", "offscreen")
    env.pop("SONDE_HTTP", None)
    env.pop("SONDE_LOCAL", None)
    env.pop("SONDE_PROFILE", None)
    remove_stale_sockets()
    times = []
    start = time.monotonic()
    demo = subprocess.Popen([program(DEMO),
                             "--port", str(PORT), "--local", LOCAL],
                            env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        wait_for_port(PORT, demo)
        timed(times, "http", run_http)
        timed(times, "bridge", run_bridge)
    finally:
        demo.terminate()
        demo.wait(5)
    sections = [
        ("bridge, application exits", run_bridge_application_exits, env),
        ("crash during a call", run_crash_during_call, env),
        ("reconnect", run_reconnect, env),
        ("reconnect, project", lambda: run_reconnect(env, project=True)),
        ("answer early", run_answer_early, env),
        ("answer early, project", lambda: run_answer_early(env, project=True)),
        ("answer early, no text", run_answer_early_no_text, env),
        ("requests before the application", run_requests_before_the_application, env),
        ("modern bridge", run_modern_bridge, env),
        ("docker relay", run_docker_relay, env),
        ("stale holder", run_stale_holder, env),
        ("launcher", run_launcher),
        ("instances", run_instances),
        ("start failures", check_start_failures),
        ("the log's relay", check_log_relay),
        ("bridge commands", check_bridge_commands),
        ("templates", run_templates),
        ("old names", run_old_names),
        ("example configs", run_example_configs),
        ("repro example", run_repro_example),
        ("tour", run_tour),
        ("stream player", run_stream_player, env),
        ("plain server", run_plain_server, env),
        ("plain server project", run_plain_server_project, env),
        ("plain server apps", run_plain_server_apps, env),
        ("grpc server", run_grpc_server, env),
        ("viewer", run_viewer, env),
        ("viewer beside windows", run_viewer_beside_windows, env),
    ]
    for name, run, *args in sections:
        timed(times, name, run, *args)
    # check.py shows this line when the test passes, so CI's logs say where the time goes.
    slowest = ", ".join(f"{name} {seconds:.1f} s" for seconds, name in sorted(times, reverse=True)[:5])
    print(f"\nslowest sections, of {time.monotonic() - start:.1f} s: {slowest}", flush=True)
    # A check's text may run over several lines: its first is enough, and keeps this one line.
    steps = "; ".join(f"{seconds:.1f} s before \"{(what.splitlines() or [''])[0][:120]}\""
                      for seconds, what in slowest_steps(8))
    print(f"slowest steps: {steps}", flush=True)
    return report()


if __name__ == "__main__":
    sys.exit(main())
