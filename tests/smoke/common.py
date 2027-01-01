"""What the smoke test's parts share: the build directory, ports and names, and the programs."""

import json
import os
import re
import subprocess
import sys
import tempfile

from mcptest import EXE, check

BUILD = sys.argv[1] if len(sys.argv) > 1 and not sys.argv[1].startswith("--") else "build"
SHOT = sys.argv[sys.argv.index("--screenshot") + 1] if "--screenshot" in sys.argv else None
# A block of 20 ports for this run, PORT to PORT + 19 (the sections use offsets up to 13).
# Two runs side by side (tools/check.py) never ask for the same port: each is given its own
# half of the blocks with SONDE_SMOKE_PORT_HALF (0 or 1), and the process id picks one in it.
# Between 22000 and 31800: above `sonde start`'s first choices (21000-21999) and below the
# ports the system hands out itself (32768 and up).
PORT = 22000 + ((os.getpid() % 245) * 2 + int(os.environ.get("SONDE_SMOKE_PORT_HALF", "0")) % 2) * 20
# The range of first-choice ports run_instances configures for {instance}, which takes one
# from a hash of the executable's path: a half of 21000-21999 for each of two runs side by
# side, so neither's application holds the port the other's test takes to make its own
# application move on.
INSTANCE_PORTS = 21000 + 500 * (int(os.environ.get("SONDE_SMOKE_PORT_HALF", "0")) % 2)
LOCAL = f"sonde-smoke-{os.getpid()}"
# The longest instance key: three words of the BIP 39 list, of up to 8 letters each.
LONGEST_INSTANCE_KEY = "x" * (3 * 8 + 2)


def instance_local(prefix):
    """The local socket name PREFIX-{instance}. Exits if the name could be too long for a
    socket's path in some checkout: the key depends on the executable's path, so a name that
    fits here may not fit in another worktree, and macOS's temporary directory leaves about 54
    bytes for the name (103 for the whole path)."""
    name = f"{prefix}-{{instance}}"
    if os.name != "nt":
        longest = os.path.join(tempfile.gettempdir(), name.replace("{instance}", LONGEST_INSTANCE_KEY))
        if len(os.fsencode(longest)) > 103:
            sys.exit(f"smoke_test.py: the local name {name} is too long: with the longest instance "
                     f"key its path, {longest}, is over the 103 bytes a socket's path can have")
    return name


def remove_stale_sockets():
    """Removes socket files under this run's names that an earlier process with the same
    pid left in the temporary folder, as one that was killed does. Connecting to one is
    refused, where a check expects nothing there yet. No live process has this pid, so they
    are all stale. Windows' local sockets are named pipes, which leave no file."""
    if os.name == "nt":
        return
    folder = tempfile.gettempdir()
    for name in os.listdir(folder):
        # This run's names, and theirs with a suffix: not those of a pid that starts the same.
        if name == LOCAL or name.startswith(LOCAL + "-") or name.startswith(LOCAL + "."):
            try:
                os.remove(os.path.join(folder, name))
            except OSError:
                pass
DEMO = "examples/widgets/sonde-widgets-demo"
BRIDGE = "tools/bridge/sonde-bridge"


def program(path):
    """Absolute path of a program in the build directory (with .exe on Windows). Exits with
    what the directory holds instead if it isn't there, which says more than CreateProcess.

    On Windows, qt_standard_project_setup() puts every executable at the top of the build
    directory (next to the DLLs), not in its target's directory, so that is tried too."""
    full = os.path.abspath(os.path.join(BUILD, path)) + EXE
    top = os.path.abspath(os.path.join(BUILD, os.path.basename(path))) + EXE
    if not os.path.isfile(full) and os.name == "nt" and os.path.isfile(top):
        return top
    if not os.path.isfile(full):
        folder = os.path.dirname(full)
        found = sorted(os.listdir(folder)) if os.path.isdir(folder) else "(no such directory)"
        sys.exit(f"smoke_test.py: {full} is missing. Was it built? {folder} holds: {found}")
    return full


def tool_args(args):
    """sonde's arguments for what mcpcall.py was given: list became `sonde tools`."""
    return ["tools", *args[1:]] if args and args[0] == "list" else list(args)


def config_file(work):
    """The path of work's .sonde/config.json (design 0028), its directory created."""
    os.makedirs(os.path.join(work, ".sonde"), exist_ok=True)
    return os.path.join(work, ".sonde", "config.json")


def sonde(work, env, *args, timeout=60, request=None):
    """Runs the sonde command (<build>/sonde, design 0030) with args in work; returns (status,
    stdout, stderr).

    With request, a JSON-RPC message, it is written to sonde's stdin, which stays open until
    sonde exits, as a client's does: a bridge that fails answers it and exits, where one whose
    client has said nothing waits for its first request, and one whose stdin has ended stops
    at once.

    work is given as realpath() spells it, as the application does: on Windows, a temporary
    directory's path may have 8.3 short names in it, which os.getcwd() keeps."""
    if request is None:
        p = subprocess.run([program("sonde"), *args], cwd=os.path.realpath(work), env=env, capture_output=True,
                           text=True, timeout=timeout)
        return p.returncode, p.stdout, p.stderr
    with tempfile.TemporaryFile("w+") as out, tempfile.TemporaryFile("w+") as err:
        p = subprocess.Popen([program("sonde"), *args], cwd=os.path.realpath(work), env=env, text=True,
                             stdin=subprocess.PIPE, stdout=out, stderr=err)
        try:
            p.stdin.write(json.dumps(request) + "\n")
            p.stdin.flush()
            status = p.wait(timeout)
        finally:
            if p.poll() is None:
                p.kill()
                p.wait()
            p.stdin.close()
        out.seek(0)
        err.seek(0)
        return status, out.read(), err.read()


def matches(expected, text):
    """Whether text is as expected: None for anything, a string it equals, a compiled pattern
    it matches in full, or a function that says."""
    if expected is None:
        return True
    if isinstance(expected, str):
        return text == expected
    if isinstance(expected, re.Pattern):
        return expected.fullmatch(text) is not None
    return bool(expected(text))


def expect_sonde(work, env, *args, what=None, status=0, out=None, err="", normalise=None, timeout=60,
                 request=None):
    """Runs sonde with args in work, writing request to it if given (see sonde()), and checks
    its exit status, its stdout and its stderr (see matches()); normalise, if given, is applied
    to both first. Returns (status, stdout + stderr)."""
    code, stdout, stderr = sonde(work, env, *args, timeout=timeout, request=request)
    if normalise:
        stdout, stderr = normalise(stdout), normalise(stderr)
    ok = code == status and matches(out, stdout) and matches(err, stderr)
    check(ok, f"sonde {what or ' '.join(args)}" + ("" if ok else f": status {code}, {stdout!r}, {stderr!r}"))
    return code, stdout + stderr
