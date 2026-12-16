"""What the Python tests share: checks, MCP clients over HTTP and stdio, and timed reads.

Imported by smoke_test.py, package_test.py and docker_test.py, which run as scripts from
this directory. Uses only the Python standard library.
"""

import base64
import http.client
import json
import os
import queue
import socket
import subprocess
import tempfile
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = ".exe" if os.name == "nt" else ""
PROTOCOL = "2025-06-18"
MODERN = "2026-07-28"  # MCP without a handshake (design 0073)

_failures = 0
# Each check's wait: the seconds since the check before it, and what it checked.
_steps = []
_last_check = time.monotonic()


def check(cond, what):
    """Prints what, as ok or FAIL, and counts a failure; notes how long it came after the
    check before it (slowest_steps())."""
    global _failures, _last_check
    now = time.monotonic()
    _steps.append((now - _last_check, what))
    _last_check = now
    # A message over several lines (a stall's stack) goes on indented, so it reads as this
    # check's, and tools/check.py's smoke_failures() keeps it with the FAIL line.
    print(("  ok   " if cond else "  FAIL ") + str(what).replace("\n", "\n       "), flush=True)
    if not cond:
        _failures += 1


def slowest_steps(count=5):
    """The count checks that took longest since the check before them, slowest first:
    [(seconds, what)]. What a section did before its first check counts toward that check."""
    return sorted(_steps, key=lambda step: step[0], reverse=True)[:count]


def failures():
    """How many checks have failed so far."""
    return _failures


def report():
    """Prints the outcome of every check so far; returns the exit status."""
    print(f"\n{'PASSED' if _failures == 0 else f'{_failures} FAILURE(S)'}", flush=True)
    return 1 if _failures else 0


def line_reader(stream):
    """A function that returns stream's next line, or None at its end or after timeout seconds.
    (A plain readline() waits forever for a program that never answers.)"""
    lines = queue.Queue()

    def pump():
        for line in stream:
            lines.put(line)
        lines.put(None)
    threading.Thread(target=pump, daemon=True).start()

    def next_line(timeout):
        try:
            return lines.get(timeout=max(0.0, timeout))
        except queue.Empty:
            return None
    return next_line


def local_listening(name):
    """Whether something listens on QLocalServer name: a named pipe on Windows, a socket
    file in the temporary directory elsewhere."""
    if os.name == "nt":
        return os.path.exists("\\\\.\\pipe\\" + name)
    with socket.socket(socket.AF_UNIX) as probe:
        return probe.connect_ex(os.path.join(tempfile.gettempdir(), name)) == 0


def same_path(a, b):
    """Whether a and b name the same file path (Qt writes '/' on Windows, Python '\\')."""
    return bool(a) and bool(b) and os.path.normcase(os.path.normpath(a)) == os.path.normcase(os.path.normpath(b))


def initialize(client, protocol=PROTOCOL, msg_id=1):
    """An initialize request from a client named client."""
    return {"jsonrpc": "2.0", "id": msg_id, "method": "initialize",
            "params": {"protocolVersion": protocol, "capabilities": {},
                       "clientInfo": {"name": client, "version": "1"}}}


def text_of(result):
    """The text content of a tool result, joined by newlines."""
    return "\n".join(c.get("text", "") for c in result["content"] if c["type"] == "text")


class HttpClient:
    """An MCP client over Streamable HTTP, one request at a time."""

    def __init__(self, port):
        self.port = port
        self.session = None
        self.next_id = 1

    def post(self, payload, extra_headers=None):
        """(status, Mcp-Session-Id, parsed body) for one POST."""
        conn = http.client.HTTPConnection("127.0.0.1", self.port, timeout=30)
        headers = {"Content-Type": "application/json",
                   "Accept": "application/json, text/event-stream"}
        if self.session:
            headers["Mcp-Session-Id"] = self.session
        headers.update(extra_headers or {})
        conn.request("POST", "/mcp", json.dumps(payload), headers)
        resp = conn.getresponse()
        body = resp.read()
        sid = resp.getheader("Mcp-Session-Id")
        conn.close()
        try:
            parsed = json.loads(body) if body else None
        except ValueError:
            parsed = body.decode(errors="replace")
        return resp.status, sid, parsed

    def request(self, method, params=None):
        msg = {"jsonrpc": "2.0", "id": self.next_id, "method": method}
        self.next_id += 1
        if params is not None:
            msg["params"] = params
        status, sid, body = self.post(msg)
        if sid:
            self.session = sid
        assert status == 200, (status, body)
        return body

    def notify(self, method, params=None):
        msg = {"jsonrpc": "2.0", "method": method}
        if params is not None:
            msg["params"] = params
        return self.post(msg)[0]

    def call(self, name, **arguments):
        """(the tool's result, its text)."""
        result = self.request("tools/call", {"name": name, "arguments": arguments})["result"]
        return result, text_of(result)


def sse_listener(port, session, sink, stop):
    """Appends ("status", code), then ("message", parsed) for each event on session's stream,
    until stop is set or the stream ends. Runs in a thread."""
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=30)
    conn.request("GET", "/mcp", headers={"Accept": "text/event-stream", "Mcp-Session-Id": session})
    resp = conn.getresponse()
    sink.append(("status", resp.status))
    while not stop.is_set():
        try:
            chunk = resp.fp.readline()
        except Exception:
            break
        if not chunk:
            break
        if chunk.startswith(b"data: "):
            sink.append(("message", json.loads(chunk[6:])))


def wait_for_port(port, proc, timeout=15):
    """Waits until something answers HTTP on port; raises if proc exits first or it takes too long."""
    deadline = time.time() + timeout
    while time.time() < deadline:
        if proc.poll() is not None:
            raise RuntimeError("the application exited early")
        try:
            c = http.client.HTTPConnection("127.0.0.1", port, timeout=1)
            c.request("OPTIONS", "/mcp")
            c.getresponse().read()
            return
        except OSError:
            time.sleep(0.2)
    raise RuntimeError("the application did not start listening")


class StdioClient:
    """An MCP client talking to a command (sonde-bridge, sonde bridge --docker) over stdin and
    stdout. Every message read is kept: responses by id, and all of them in order."""

    def __init__(self, command, stderr=subprocess.PIPE, cwd=None, env=None):
        self.proc = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     stderr=stderr, text=True, encoding="utf-8", bufsize=1, cwd=cwd,
                                     env=env)
        self.responses = {}
        self._answered = threading.Condition()
        self._messages = queue.Queue()
        self.next_id = 100
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self):
        for line in self.proc.stdout:
            if not line.strip():
                continue
            message = json.loads(line)
            if "id" in message and "method" not in message:
                with self._answered:
                    self.responses[message["id"]] = message
                    self._answered.notify_all()
            self._messages.put(message)

    def send(self, message):
        self.proc.stdin.write(json.dumps(message) + "\n")
        self.proc.stdin.flush()

    def wait(self, msg_id, timeout=30):
        """The response to request msg_id, or None after timeout seconds."""
        with self._answered:
            self._answered.wait_for(lambda: msg_id in self.responses, timeout)
            return self.responses.get(msg_id)

    def receive(self, predicate, timeout=20):
        """(the first message not yet received that matches predicate or None, every message
        received on the way, that one included)."""
        seen = []
        deadline = time.time() + timeout
        while time.time() < deadline:
            try:
                m = self._messages.get(timeout=max(0.1, deadline - time.time()))
            except queue.Empty:
                break
            seen.append(m)
            if predicate(m):
                return m, seen
        return None, seen

    def call(self, tool, arguments=None, timeout=30):
        """The tool's result, or None if no answer came in time."""
        self.next_id += 1
        self.send({"jsonrpc": "2.0", "id": self.next_id, "method": "tools/call",
                   "params": {"name": tool, "arguments": arguments or {}}})
        response = self.wait(self.next_id, timeout)
        return response["result"] if response else None

    def close(self, timeout=10):
        """Closes stdin and waits for the command to exit; returns its status."""
        self.proc.stdin.close()
        try:
            return self.proc.wait(timeout)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            return self.proc.wait()


def modern_meta(client="smoke", protocol=MODERN):
    """The _meta a client of MCP 2026-07-28 puts in every request."""
    return {"io.modelcontextprotocol/protocolVersion": protocol,
            "io.modelcontextprotocol/clientCapabilities": {},
            "io.modelcontextprotocol/clientInfo": {"name": client, "version": "1"}}


def modern(method, params=None, msg_id=1, client="smoke"):
    """A 2026-07-28 request: params with the _meta every request carries."""
    return {"jsonrpc": "2.0", "id": msg_id, "method": method,
            "params": dict(params or {}, _meta=modern_meta(client))}


class ModernHttpClient:
    """A client of MCP 2026-07-28 over Streamable HTTP (design 0073, phase 2): no session,
    the request's headers, and an answer that may come as a server-sent-event stream."""

    def __init__(self, port, client="smoke"):
        self.port = port
        self.client = client
        self.next_id = 0
        self.notifications = []  # what came on the answers' streams, in order

    @staticmethod
    def header_value(value):
        """A header value as 2026-07-28 sends it: Base64 if it isn't plain ASCII."""
        if value.isascii() and value.isprintable() and value == value.strip():
            return value
        return "=?base64?" + base64.b64encode(value.encode()).decode() + "?="

    def request(self, method, params=None, timeout=30):
        """The response to a request. A stream's notifications go to self.notifications."""
        self.next_id += 1
        payload = modern(method, params, self.next_id, self.client)
        headers = {"Content-Type": "application/json",
                   "Accept": "application/json, text/event-stream",
                   "MCP-Protocol-Version": MODERN, "Mcp-Method": method}
        name = (params or {}).get("uri" if method == "resources/read" else "name")
        if method in ("tools/call", "resources/read", "prompts/get") and name is not None:
            headers["Mcp-Name"] = self.header_value(name)
        conn = http.client.HTTPConnection("127.0.0.1", self.port, timeout=timeout)
        try:
            conn.request("POST", "/mcp", json.dumps(payload), headers)
            resp = conn.getresponse()
            if not (resp.getheader("Content-Type") or "").startswith("text/event-stream"):
                body = resp.read()
                return json.loads(body) if body else {"status": resp.status}
            for line in resp:
                if not line.startswith(b"data: "):
                    continue
                message = json.loads(line[6:])
                if "method" in message:
                    self.notifications.append(message)
                elif message.get("id") == self.next_id:
                    return message
            raise ConnectionError(f"{method}: the stream ended without an answer")
        finally:
            conn.close()

    def call(self, name, **arguments):
        """(the tool's result, its text)."""
        result = self.request("tools/call", {"name": name, "arguments": arguments})["result"]
        return result, text_of(result)


class ModernStdioClient(StdioClient):
    """A client of MCP 2026-07-28, which has no handshake (design 0073), through a command
    such as sonde-bridge."""

    def request(self, method, params=None, timeout=30):
        """The response to a request; raises TimeoutError if none comes in time."""
        self.next_id += 1
        self.send(modern(method, params, self.next_id))
        response = self.wait(self.next_id, timeout)
        if response is None:
            raise TimeoutError(f"{method}: no answer in {timeout} s")
        return response
