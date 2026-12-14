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

from mcptest import report, wait_for_port
from smoke.common import DEMO, LOCAL, PORT, program
from smoke.grpcserver import run_grpc_server
from smoke.plainserver import run_plain_server
from smoke.viewer import run_viewer, run_viewer_beside_windows
from smoke.project import (check_bridge_commands, check_start_failures, run_example_configs, run_instances, run_launcher,
                           run_old_names, run_templates)
from smoke.scripts import run_repro_example, run_tour
from smoke.streamplayer import run_stream_player
from smoke.transports import (run_answer_early, run_answer_early_no_text, run_bridge, run_bridge_application_exits, run_docker_relay, run_http,
                              run_modern_bridge, run_reconnect, run_stale_holder)


def main():
    env = dict(os.environ)
    env.setdefault("QT_QPA_PLATFORM", "offscreen")
    env.pop("SONDE_HTTP", None)
    env.pop("SONDE_LOCAL", None)
    env.pop("SONDE_PROFILE", None)
    demo = subprocess.Popen([program(DEMO),
                             "--port", str(PORT), "--local", LOCAL],
                            env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        wait_for_port(PORT, demo)
        run_http()
        run_bridge()
    finally:
        demo.terminate()
        demo.wait(5)
    run_bridge_application_exits(env)
    run_reconnect(env)
    run_reconnect(env, project=True)
    run_answer_early(env)
    run_answer_early(env, project=True)
    run_answer_early_no_text(env)
    run_modern_bridge(env)
    run_docker_relay(env)
    run_stale_holder(env)
    run_launcher()
    run_instances()
    check_start_failures()
    check_bridge_commands()
    run_templates()
    run_old_names()
    run_example_configs()
    run_repro_example()
    run_tour()
    run_stream_player(env)
    run_plain_server(env)
    run_grpc_server(env)
    run_viewer(env)
    run_viewer_beside_windows(env)
    return report()


if __name__ == "__main__":
    sys.exit(main())
