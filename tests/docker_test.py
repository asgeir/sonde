#!/usr/bin/env python3
"""End-to-end test of Sonde in a Docker container.

    python3 tests/docker_test.py [--no-build | --full]

Needs the sonde program built on the host, in build/ (or SONDE_TEST_SONDE names it): it runs
`sonde bridge --docker` there, as a user's MCP client would.

Builds examples/docker/Dockerfile, which compiles sonde-bridge and the demos against
Debian's Qt 6.8 (with --full, all of Sonde, and runs the unit tests: the weekly run, design
0162), then checks the workflows described in
docs/guide/containers.md against real containers:

  * stdio through `sonde bridge --docker` (docker exec + sonde-bridge),
    including a container that starts after the client
  * tools work in the container: screenshots, clicks, log events
  * requests wait while the application is stopped (as in a debugger)
  * HTTP published on the host's loopback, with a bearer token
  * a bridge running as the wrong user gets a clear error
  * the calling commands through `sonde --docker` (`tools`, `sonde TOOL`, `--wait`,
    `--user`)

Skips (exit 0) when Docker isn't available, or fails if SONDE_REQUIRE_TOOLS is
set (as in CI). Uses only the standard library.
"""

import base64
import http.client
import json
import os
import shutil
import subprocess
import sys
import time

from mcptest import EXE, ROOT, StdioClient, check, initialize, report, text_of

IMAGE = "sonde-dev"
LABEL = f"sonde.test={os.getpid()}"
SOCKET = "acme-orders-mcp"
# The sonde program on the host (design 0030): build/sonde, or SONDE_TEST_SONDE.
SONDE = os.environ.get("SONDE_TEST_SONDE") or os.path.join(ROOT, "build", "sonde" + EXE)
DOCKER_BRIDGE = [SONDE, "bridge", "--docker"]


def docker(*args, **kwargs):
    return subprocess.run(["docker", *args], capture_output=True, text=True, **kwargs)



def run_container(*extra):
    out = docker("run", "-d", "--init", "--label", LABEL, *extra, IMAGE)
    if out.returncode != 0:
        raise RuntimeError(out.stderr)
    return out.stdout.strip()


def wait_for_socket(container, timeout=15):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if docker("exec", container, "test", "-S", f"/tmp/{SOCKET}").returncode == 0:
            return True
        time.sleep(0.2)
    return False


def test_stdio_and_tools():
    print("stdio through sonde bridge --docker")
    # The client starts first; the container appears later, as after an IDE relaunch.
    client = StdioClient([*DOCKER_BRIDGE, f"label={LABEL}", SOCKET])
    client.send(initialize("docker-test"))
    time.sleep(2)
    container = run_container()
    # The relay answers initialize itself if there is still no container after 2 seconds
    # (design 0051), and the application's tools come with tools/list_changed once it is
    # up. If the container wins that race, the application answers initialize itself.
    init = client.wait(1, 60)
    check(init is not None and "serverInfo" in init["result"], "a client started before the container is answered")
    client.send({"jsonrpc": "2.0", "method": "notifications/initialized"})
    if init["result"]["serverInfo"].get("name") == "sonde-bridge":
        changed, _ = client.receive(lambda m: m.get("method") == "notifications/tools/list_changed",
                                    timeout=60)
        check(changed is not None, "the relay answered: then the tools change once the application is up")
    else:
        check(True, f"the application answered, through the container ({init['result']['serverInfo']})")

    info = json.loads(text_of(client.call("app_info")))
    major, minor = (int(x) for x in info["qtVersion"].split(".")[:2])
    check((major, minor) >= (6, 8) and info["platform"] == "offscreen",
          f"app_info: Qt {info['qtVersion']} on {info['platform']}")

    shot = client.call("window_screenshot")
    png = base64.b64decode([c for c in shot["content"] if c["type"] == "image"][0]["data"])
    check(png.startswith(b"\x89PNG") and len(png) > 2000, f"screenshot from the container ({len(png)} bytes)")

    seq = client.call("event_read", {"limit": 1})["structuredContent"]["lastSequence"]
    client.call("input_click", {"object": "QPushButton[text=Place order]"})
    waited = client.call("event_wait", {"sinceSequence": seq, "contains": "Order placed", "timeoutMs": 5000})
    check(waited["structuredContent"]["matched"], "clicks work and log events arrive")
    return client, container


def test_paused(client, container):
    print("application stopped as in a debugger")
    pid = docker("exec", container, "pgrep", "-x", "acme-orders").stdout.strip()
    docker("exec", container, "kill", "-STOP", pid)
    client.send({"jsonrpc": "2.0", "id": 50, "method": "ping"})
    time.sleep(2)
    check(50 not in client.responses, "requests wait while the application is stopped")
    docker("exec", container, "kill", "-CONT", pid)
    check(client.wait(50, 10) is not None, "and are answered once it continues")



def test_restart(client, container):
    print("the container restarts under a connected client")
    # The relay (design 0051) keeps the client's connection: docker exec ends with the
    # container, and the relay finds it again when it is back.
    docker("restart", "-t", "1", container)
    check(wait_for_socket(container, 60), "the container is back")
    changed, _ = client.receive(lambda m: m.get("method") == "notifications/tools/list_changed", timeout=60)
    check(changed is not None, "the client is told the tools changed again")
    info = json.loads(text_of(client.call("app_info")))
    check(info.get("platform") == "offscreen", "and the tools work, with no new initialize from the client")
    check(client.proc.poll() is None, "the relay kept running through the restart")


def test_http():
    print("HTTP published on the host's loopback")
    port = 18000 + os.getpid() % 1000
    container = run_container("-e", "SONDE_HTTP=0.0.0.0:8765", "-e", "SONDE_TOKEN=docker-test-token",
                              "-p", f"127.0.0.1:{port}:8765")
    wait_for_socket(container)
    time.sleep(0.5)
    body = json.dumps(initialize("docker-test"))

    def post(headers):
        conn = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
        conn.request("POST", "/mcp", body, {"Content-Type": "application/json", **headers})
        response = conn.getresponse()
        response.read()
        return response.status

    check(post({}) == 401, "requests without the token are refused")
    check(post({"Authorization": "Bearer docker-test-token"}) == 200, "requests with the token are served")
    published = docker("port", container, "8765/tcp").stdout.strip()
    check(published.startswith("127.0.0.1:"), f"published on loopback only ({published})")


def test_wrong_user():
    print("bridge user")
    container = run_container()
    wait_for_socket(container)
    out = subprocess.run([*DOCKER_BRIDGE, container, SOCKET, "--user", "nobody"],
                         input=json.dumps(initialize("docker-test")) + "\n", capture_output=True, text=True, timeout=30)
    check(out.returncode == 1 and "permission denied" in out.stderr,
          "a bridge running as another user gets a clear error")


def test_cli_calls():
    print("calling tools with sonde --docker (design 0047)")
    label = f"sonde.cli={os.getpid()}"

    def sonde(*args, timeout=60):
        return subprocess.run([SONDE, *args], capture_output=True, text=True, timeout=timeout)

    out = sonde("--docker", f"label={label}", SOCKET, "tools")
    check(out.returncode == 1 and "no running container matching" in out.stderr,
          f"without --wait, no container is a clear error: {out.stderr.strip()}")

    # Started before the container: --wait waits for it, and for the application in it.
    waiting = subprocess.Popen([SONDE, "--docker", f"label={label}", SOCKET, "--wait", "60", "app_info"],
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    time.sleep(2)
    container = run_container("--label", label)
    try:
        stdout, stderr = waiting.communicate(timeout=90)
    except subprocess.TimeoutExpired:
        waiting.kill()
        stdout, stderr = waiting.communicate()
    check(waiting.returncode == 0 and '"applicationName": "acme-orders"' in stdout,
          f"--wait waits for the container and the application: {stderr.strip()[-500:]}")

    out = sonde("--docker", container, SOCKET, "tools")
    check(out.returncode == 0 and "window_screenshot" in out.stdout, "sonde tools through the container")
    out = sonde("--docker", container, SOCKET, "input_click", json.dumps({"object": "QPushButton[text=Place order]"}))
    check(out.returncode == 0, f"sonde TOOL through the container: {out.stderr.strip()}")
    out = sonde("--docker", container, SOCKET, "--user", "nobody", "app_info")
    check(out.returncode == 1 and "permission denied" in out.stderr,
          f"sonde-bridge as another user gets a clear error: {out.stderr.strip()}")


def main():
    if not shutil.which("docker") or docker("info").returncode != 0:
        if os.environ.get("SONDE_REQUIRE_TOOLS"):
            print("FAILED: Docker is not available (SONDE_REQUIRE_TOOLS is set)")
            return 1
        print("SKIPPED: Docker is not available")
        return 0
    if not os.path.isfile(SONDE):
        print(f"FAILED: {SONDE} is missing: build it with `cmake --build build --target sonde-cli`, "
              "or set SONDE_TEST_SONDE")
        return 1
    if "--no-build" not in sys.argv:
        # --full: everything, and the unit tests, against Debian's Qt; the weekly run's
        # (design 0162). Without it, only what this test uses.
        full = ["--build-arg", "TARGETS=all", "--build-arg", "TESTS=ON"] if "--full" in sys.argv else []
        print(f"building {IMAGE} (compiles " + ("all of Sonde and runs the unit tests" if full else
              "sonde-bridge and the demos") + " in the container)...")
        build = docker("build", *full, "-f", os.path.join(ROOT, "examples/docker/Dockerfile"), "-t", IMAGE, ROOT)
        if build.returncode != 0:
            print(build.stderr[-3000:])
            print("FAILED: image build")
            return 1
    try:
        client, container = test_stdio_and_tools()
        test_paused(client, container)
        test_restart(client, container)
        check(client.close() == 0, "the relay exits cleanly when the client goes")
        test_http()
        test_wrong_user()
        test_cli_calls()
    finally:
        ids = docker("ps", "-aq", "--filter", f"label={LABEL}").stdout.split()
        if ids:
            docker("rm", "-f", *ids)
    return report()


if __name__ == "__main__":
    sys.exit(main())
