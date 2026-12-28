"""The stream-player example (examples/stream-player/, design 0057), driven through Sonde as an
agent would: two sessions play, a stage goes into a running pipeline, and closing a session
stops the threads it started. Then every tool is called against it (design 0060)."""

import datetime
import os
import platform
import subprocess
import tempfile
import time

from mcptest import EXE, HttpClient, ModernHttpClient, ModernStdioClient, check, initialize, text_of, wait_for_port
from smoke.common import BRIDGE, BUILD, LOCAL, PORT, program
from smoke.sweep import run_sweep


def first_line(result):
    """The first line of a tool's reply: its $message's, now that object_invoke says what it
    changed after it (design 0130), else its text's."""
    message = (result.get("structuredContent") or {}).get("$message")
    return (message if message is not None else text_of(result)).split("\n")[0]


PLAYER = "examples/stream-player/stream-player"


def properties(client, name):
    """object_inspect's properties of name, as {property: text of its value}."""
    _, text = client.call("object_inspect", object=name)
    values = {}
    for line in text.splitlines():
        head = line.split("=")[0]
        if "=" not in line:
            continue
        if ":" not in head and "(" not in head:  # a stand-in's value: "  name = v"
            key = head.strip()
        elif ":" in line and "(" not in head:
            key = line.split(":")[0].strip()
        else:
            continue
        values[key] = line.split("=", 1)[1].split("(read-only)")[0].strip().strip('"')
    return values


def number(client, name, prop):
    """The value of name's property prop, as a number."""
    return float(properties(client, name).get(prop, "nan"))


def wait_until(predicate, timeout=30):
    """Whether predicate() becomes true within timeout seconds: a deadline for something that
    takes a second or two, not a measurement."""
    deadline = time.time() + timeout
    while time.time() < deadline:
        if predicate():
            return True
        time.sleep(0.2)
    return False


def playback(client, name, since):
    """What session name has played, and the time since since, for a failure's message: a
    stall, a crawl and a failed read look different."""
    values = properties(client, name)
    return (f"framesShown {values.get('framesShown', '(not read)')}, "
            f"audioPlayedMs {values.get('audioPlayedMs', '(not read)')}, "
            f"after {time.time() - since:.1f} s")


def report_stalls(client, since, most=3, least_ms=250):
    """Prints the longest stalls since sequence since, of least_ms or more, on a line of their
    own that tools/check.py shows from a run that passes: how long each lasted, the calls made
    during it, and the functions seen most in its samples. What a slow call waited for, or spent
    its time in, on a runner that can't be watched."""
    result, _ = client.call("event_read", sources=["stalls"], sinceSequence=since, limit=500)
    stalls = [e.get("data", {}) for e in result.get("structuredContent", {}).get("events", [])]
    stalls = [d for d in stalls if not d.get("ongoing") and d.get("blockedMs", 0) >= least_ms]
    # The machine: CI's runners of one image differ, and a call's time with them.
    machine = f"{platform.processor() or platform.machine()}, {os.cpu_count()} CPUs"
    if not stalls:
        print(f"slowest stalls: none of {least_ms} ms or more, on {machine}")
        return
    parts = []
    for d in sorted(stalls, key=lambda d: -d.get("blockedMs", 0))[:most]:
        calls = ", ".join(f"{c.get('call')} {c.get('tookMs')} ms" for c in d.get("calls", [])[:4])
        # Each sample's innermost named frames, where the time is spent: the outer ones are
        # the same in every sample (the tool, the transport, the event loop).
        # A frame with no name, in a library without symbols (Qt's, the C runtime's), by
        # its module: whether the time is in Qt, the allocator or the system.
        modules = d.get("modules", [])

        def label(frame):
            if frame.get("name"):
                return frame["name"]
            if frame.get("folded"):
                return f"({frame['folded']} in {'+'.join(frame.get('modules', []))})"
            index = frame.get("module")
            if isinstance(index, int) and 0 <= index < len(modules):
                return f"({modules[index].get('name', '?')})"
            return "(?)"

        names = {}
        for sample in d.get("samples", []):
            inner = [label(f) for f in sample.get("frames", [])][:4]
            key = " < ".join(name[:50] for name in inner)
            names[key] = names.get(key, 0) + sample.get("repeats", 1)
        top = sorted(names.items(), key=lambda kv: -kv[1])[:4]
        frames = "; ".join(f"{count}x {key}" for key, count in top)
        # calls: those Sonde answered during the stall, which finished after it.
        early = f" [answered early: {calls}]" if calls else ""
        parts.append(f"{d.get('blockedMs')} ms{early} {len(d.get('samples', []))} samples: "
                     f"{frames or 'none named'}")
    print(f"slowest stalls ({len(stalls)} of {least_ms} ms or more, on {machine}): " + " | ".join(parts))


def log_tail(path, lines=15):
    """The last lines of the player's output, indented, for a failure's message."""
    with open(path, "rb") as f:
        text = f.read().decode(errors="replace").splitlines()[-lines:]
    return "\n".join("        " + line for line in text) or "        (no output)"


def event_read_last(client):
    """The sequence number of the newest event."""
    result, _ = client.call("event_read", limit=1)
    return result.get("structuredContent", {}).get("lastSequence", 0)


def ongoing_stall(client, since):
    """The stalls event since sequence since that was reported while its stall lasted, or None."""
    result, _ = client.call("event_read", sources=["stalls"], sinceSequence=since)
    for event in result.get("structuredContent", {}).get("events", []):
        if event.get("data", {}).get("ongoing"):
            return event
    return None


def stalls_since(client, since):
    """The stalls events since sequence since, a line each, for a failure message: whether each
    was reported while it lasted, how long, and when it began."""
    result, _ = client.call("event_read", sources=["stalls"], sinceSequence=since)
    lines = []
    for event in result.get("structuredContent", {}).get("events", []):
        data = event.get("data", {})
        lines.append(f"#{event.get('sequence')}: ongoing {bool(data.get('ongoing'))}, "
                     f"blockedMs {data.get('blockedMs')}, beganAt {data.get('beganAt')}")
    return "\n".join(lines) or "none"


def run_stream_player(env):
    """Starts stream-player with two sessions and checks it through Sonde's tools."""
    print("the stream-player example")
    built = os.path.join(BUILD, PLAYER) + EXE
    if not os.path.isfile(built) and not (os.name == "nt" and os.path.isfile(os.path.join(BUILD, "stream-player" + EXE))):
        print("  skipped: not built (it needs Qt Quick)")
        return
    port = PORT + 11
    work = tempfile.TemporaryDirectory()
    log_path = os.path.join(work.name, "player.log")
    log = open(log_path, "wb")
    # The sweep saves a template: into a library of its own, not the checkout's.
    local = LOCAL + "-player"
    player_env = dict(env, SONDE_HTTP=str(port), SONDE_LOCAL=local,
                      SONDE_QML_LIBRARY=os.path.join(work.name, "qml"))
    player = subprocess.Popen([program(PLAYER), "--sessions", "2", "--loss", "0", "--jitter", "0"],
                              env=player_env, stdout=log, stderr=subprocess.STDOUT)
    try:
        wait_for_port(port, player)
        client = HttpClient(port)
        client.request("initialize", initialize("smoke")["params"])
        client.notify("notifications/initialized")

        started = time.time()
        for name in ("session1", "session2"):
            played = wait_until(lambda: number(client, name, "framesShown") >= 30
                                and number(client, name, "audioPlayedMs") >= 1000)
            check(played, f"stream-player: {name} shows frames and plays audio"
                  + ("" if played else f" ({playback(client, name, started)}; the player's "
                                        f"output ends:\n{log_tail(log_path)})"))
        # The network thread, and five for each session: two decoders, the audio queue, the
        # audio device and the video buffer.
        check(wait_until(lambda: number(client, "supervisor", "threadsRunning") == 11),
              f"stream-player: 11 threads run ({properties(client, 'supervisor').get('threadsRunning')})")

        # A stage on a thread of its own, read there (design 0059): the audio queue.
        _, queue = client.call("object_inspect", object="s1.audio.3.queue", methods=False)
        check("thread: s1-audio-queue" in queue and "queued: int =" in queue,
              f"stream-player: the audio queue is inspected on its own thread: {queue[:200]}")

        result, said = client.call("object_invoke", object="session1", method="insertStage",
                                   args=["video", 2, "overlay inserted"])
        check(first_line(result).endswith('-> ""'), f"stream-player: a stage goes into a running pipeline: {said}")
        check("overlay inserted" in properties(client, "session1").get("videoPipeline", ""),
              "stream-player: the pipeline's description has the inserted stage")

        result, said = client.call("object_invoke", object="supervisor", method="closeSession",
                                   args=[2])
        check(first_line(result).endswith("-> true"), f"stream-player: session 2 closes: {said}")
        check(number(client, "supervisor", "threadsRunning") == 6,
              "stream-player: closing session 2 stopped its five threads")
        frames = number(client, "session1", "framesShown")
        closed = time.time()
        played = wait_until(lambda: number(client, "session1", "framesShown") >= frames + 10)
        check(played, "stream-player: session 1 plays on"
              + ("" if played else f" (framesShown was {frames}; now "
                                   f"{playback(client, 'session1', closed)}; the player's "
                                   f"output ends:\n{log_tail(log_path)})"))

        # A deadlock between the main thread and a pool thread, for 3 s (design 0061): the
        # stalls event while it lasts shows the pool thread waiting. In ServerThread mode
        # the call itself waits for it, and the event is there once it returns.
        since = event_read_last(client)
        sent = datetime.datetime.now().isoformat(timespec="milliseconds")
        client.call("object_invoke", object="supervisor", method="stallWithPool", args=[3000])
        returned = datetime.datetime.now().isoformat(timespec="milliseconds")
        reported = wait_until(lambda: ongoing_stall(client, since) is not None, timeout=10)
        # Which side was late, if it fails (rough edge 2026-12-28): the stalls Sonde saw since.
        check(reported, "stream-player: a deadlock of 3 s is reported while it lasts"
              + ("" if reported else f"; the call was sent at {sent} and returned at {returned}; "
                                     f"the stalls since #{since}:\n{stalls_since(client, since)}"))
        ongoing = ongoing_stall(client, since) or {}
        pooled = [t for t in ongoing.get("data", {}).get("threads", [])
                  if t.get("name") == "Thread (pooled)" and not t.get("idle")]
        # ThreadSanitizer holds the signal back until the thread wakes, so there the thread is
        # listed as not sampled, and why (as in ADeadlockShowsTheOtherThreadWaiting).
        if "TSAN_OPTIONS" in os.environ:
            pooled = [t for t in pooled if "didn't take the signal" in t.get("notSampled", "")]
        else:
            pooled = [t for t in pooled if "frames" in t]
        check(pooled, "stream-player: the event shows the pool thread waiting: "
              + ongoing.get("message", "")[-600:])

        # Threads without an event loop (design 0062): the device's snapshot, with its real
        # tick period, and a decoder loop read and written on its own thread.
        device = properties(client, "s1-audio-device")
        check(float(device.get("tickMs", "nan")) > 0 and "updatedMsAgo" in device,
              f"stream-player: the audio device's snapshot shows its tick: {device}")
        loop = properties(client, "s1-video-decode.loop")
        check(float(loop.get("decoded", "nan")) > 0,
              f"stream-player: the video decoder's loop is read on its thread: {loop}")
        _, said = client.call("object_set", object="s1-video-decode.loop", property="extraCostUs", value=1000)
        check(said.endswith("extraCostUs = 1000"), f"stream-player: the decoder's loop is written on its thread: {said}")

        # A stall on purpose (design 0063): a decoder's thread, then the main thread.
        _, said = client.call("app_freeze", ms=1500, object="s1-video-decode.loop")
        check(said.startswith("Freezing thread s1-video-decode for 1500 ms"), f"stream-player: app_freeze on a decoder: {said}")
        start = time.time()
        properties(client, "s1-audio-decode.loop")
        other = time.time() - start
        properties(client, "s1-video-decode.loop")
        frozen = time.time() - start
        check(frozen * 2 >= 1.5 and other * 3 < frozen,
              f"stream-player: the frozen decoder's loop waits for the freeze ({frozen:.2f} s), "
              f"the other answers ({other:.2f} s)")
        since = event_read_last(client)
        _, said = client.call("app_freeze", ms=1500)
        check(said.startswith("Freezing the main thread for 1500 ms"), f"stream-player: app_freeze: {said}")

        def frozen_stall():
            # The freeze's stall: one that ended and lasted about as long, not just the first
            # after `since`, which may be another one ending.
            result, _ = client.call("event_read", sources=["stalls"], sinceSequence=since)
            for event in result.get("structuredContent", {}).get("events", []):
                data = event.get("data", {})
                if not data.get("ongoing") and data.get("blockedMs", 0) * 2 >= 1500:
                    return event
            return None
        check(wait_until(lambda: frozen_stall() is not None, timeout=10),
              "stream-player: the freeze ends in a stalls event")
        stall = frozen_stall() or {}
        check(stall.get("data", {}).get("cause") == "app_freeze"
              and stall.get("message", "").startswith("app_freeze:"),
              f"stream-player: the stalls event says app_freeze caused it: {stall.get('message', '')[:200]}")

        swept_from = event_read_last(client)
        run_sweep(client, log_path)
        check(player.poll() is None, "stream-player: still running after the sweep")
        # Once more as a client of MCP 2026-07-28, with no handshake (design 0073).
        bridge = ModernStdioClient([program(BRIDGE), local], stderr=subprocess.DEVNULL)
        try:
            run_sweep(bridge, log_path, label="sweep (2026-07-28)", events=True)
        finally:
            check(bridge.close() == 0, "stream-player: the bridge exits cleanly after the sweep")
        check(player.poll() is None, "stream-player: still running after the second sweep")
        # And as a client of MCP 2026-07-28 over HTTP, without a session (0073, phase 2).
        run_sweep(ModernHttpClient(port), log_path, label="sweep (2026-07-28, HTTP)", events=True)
        check(player.poll() is None, "stream-player: still running after the HTTP sweep")
        report_stalls(client, swept_from)
        # Narrowed by the bridge, for the agent's sake (design 0081): the application would
        # answer more, but the bridge lists and passes on only the monitor profile's tools.
        # Before the tools are listed it can't tell which those are, so it passes on none.
        bridge = ModernStdioClient([program(BRIDGE), "--profile", "monitor", local],
                                   stderr=subprocess.DEVNULL)
        try:
            def call(tool):
                result = bridge.request("tools/call", {"name": tool, "arguments": {}})["result"]
                return result, text_of(result)

            for tool in ("app_info", "object_set"):
                result, text = call(tool)
                check(result.get("isError") and text.startswith(f"{tool} can't be called yet")
                      and "Ask for tools/list first." in text,
                      f"stream-player: the narrowed bridge refuses {tool} before listing: {text}")
            bridge.request("tools/list")
            result, text = call("app_info")
            check(not result.get("isError"),
                  f"stream-player: the narrowed bridge passes app_info on once listed: {text}")
        finally:
            check(bridge.close() == 0, "stream-player: the first narrowed bridge exits cleanly")
        bridge = ModernStdioClient([program(BRIDGE), "--profile", "monitor", local],
                                   stderr=subprocess.DEVNULL)
        try:
            run_sweep(bridge, log_path, label="sweep (sonde-bridge --profile monitor)",
                      profile="monitor")
        finally:
            check(bridge.close() == 0, "stream-player: the narrowed bridge exits cleanly")
    finally:
        stop_player(player)

    # Each profile below full, as the application's own limit (design 0081): stream-player
    # started again with SONDE_PROFILE, swept over HTTP.
    for profile in ("monitor", "observe"):
        player = subprocess.Popen([program(PLAYER), "--sessions", "1", "--loss", "0", "--jitter", "0"],
                                  env=dict(player_env, SONDE_PROFILE=profile), stdout=log,
                                  stderr=subprocess.STDOUT)
        try:
            wait_for_port(port, player)
            client = HttpClient(port)
            init = client.request("initialize", initialize("smoke")["params"])
            client.notify("notifications/initialized")
            check(init["result"].get("instructions", "").startswith("This endpoint is for monitoring"),
                  f"stream-player ({profile}): the instructions say it only reads")
            info, _ = client.call("app_info")
            check(info.get("structuredContent", {}).get("profile") == profile,
                  f"stream-player ({profile}): app_info says {profile}")
            # mark_read is added at the application's first Sonde::mark(), which a slow
            # start (ThreadSanitizer) makes after this point: the sweep needs it listed.
            check(wait_until(lambda: "mark_read" in [
                      t["name"] for t in client.request("tools/list")["result"]["tools"]]),
                  f"stream-player ({profile}): mark_read is listed once the player marks")
            run_sweep(client, log_path, label=f"sweep ({profile})", profile=profile)
            check(player.poll() is None, f"stream-player ({profile}): still running after the sweep")
        finally:
            stop_player(player)
    log.close()
    work.cleanup()


def stop_player(player):
    """Asks stream-player to quit, and checks it does."""
    player.terminate()
    try:
        player.wait(10)
    except subprocess.TimeoutExpired:
        player.kill()
        player.wait()
        check(False, "stream-player: it quits when asked")
