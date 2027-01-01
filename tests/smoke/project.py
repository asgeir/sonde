"""The sonde command on a project: start, stop and restart, QML templates and trust, projects
set up before 0.5, and an endpoint for each checkout."""

import json
import os
import re
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time

from mcptest import EXE, ROOT, check, initialize, line_reader, local_listening, same_path, wait_for_port
from smoke.scripts import check_scripts
from smoke.common import BRIDGE, BUILD, DEMO, INSTANCE_PORTS, LOCAL, PORT, config_file, expect_sonde, instance_local, program, tool_args

KEY = r"[a-z]+-[a-z]+-[a-z]+"  # an instance key


def endpoint_file(work):
    """What work's .sonde/state/endpoint.json holds, or {}."""
    try:
        with open(os.path.join(work, ".sonde", "state", "endpoint.json")) as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def check_endpoint_file(work, what, **expected):
    """Checks work's endpoint.json has exactly the keys in expected, with those values (an
    executable compared as a path). Its profile is "full" unless expected says otherwise."""
    expected.setdefault("profile", "full")
    found = endpoint_file(work)
    ok = set(found) == set(expected) and all(
        same_path(found[k], v) if k == "executable" else matches_value(v, found[k]) for k, v in expected.items())
    check(ok, f"endpoint.json, {what}" + ("" if ok else f": {found} (expected {expected})"))


def matches_value(expected, value):
    """value is expected, or matches it in full if it is a compiled pattern."""
    if isinstance(expected, re.Pattern):
        return isinstance(value, str) and expected.fullmatch(value) is not None
    return value == expected


def indented(text, limit=3000):
    """text's last limit characters, each line indented for a failure message."""
    return "\n".join("    " + line for line in text[-limit:].rstrip().splitlines()) or "    (none)"


def other_copy_state(process):
    """Whether process still runs, or how it ended."""
    code = process.poll()
    return "still runs" if code is None else f"had ended, with exit code {code}"


def port_open(port):
    """Whether something accepts connections on 127.0.0.1:port."""
    try:
        with socket.create_connection(("127.0.0.1", port), timeout=1):
            return True
    except OSError:
        return False


def other_copy_output(path):
    """The output of the copy started outside sonde, for a failure message."""
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            text = f.read()
    except OSError as e:
        text = f"(unreadable: {e})"
    return f"\n  the other copy's output:\n{indented(text)}"


def run_launcher():
    """sonde: start, survive a restart (with sonde), refuse a taken name, stop."""
    print("sonde")
    launcher = [program("sonde")]
    port = PORT + 1
    local = LOCAL + "-run"
    with tempfile.TemporaryDirectory() as work:
        config = {"run": [program(DEMO)],
                  "env": {"QT_QPA_PLATFORM": "offscreen"}, "local": local, "http": port}
        with open(config_file(work), "w") as f:
            json.dump(config, f)
        env = dict(os.environ, SONDE_URL=f"http://127.0.0.1:{port}/mcp")
        env.pop("SONDE_HTTP", None)
        env.pop("SONDE_LOCAL", None)

        def run(*args, tool=None):
            command = [*launcher, *tool_args(args)] if tool else [*launcher, *args]
            p = subprocess.run(command, cwd=work, env=env, capture_output=True, text=True, timeout=60)
            return p.returncode, p.stdout + p.stderr

        try:
            status, out = run("start")
            check(status == 0 and "ready:" in out, f"start waits until ready (status {status}): {out.strip()[-500:]}")
            status, out = run("app_info", tool=True)
            check(status == 0 and "sonde-widgets-demo" in out, "sonde talks to it")
            status, out = run("list", tool=True)
            check(status == 0 and "window_resize" in out and "Resize a top-level window" in out,
                  "sonde list gives each tool's first sentence")
            status, out = run("describe", "window_resize", tool=True)
            check(status == 0 and "Arguments:" in out and "settleMs (integer)" in out
                  and "layout_explain" in out, f"sonde describe gives the arguments: {out[:200]}")
            status, out = run("describe", "no_such_tool", tool=True)
            check(status != 0 and "no such tool" in out, "sonde describe names an unknown tool")
            check_tool_commands(work, env, local, port)
            images = os.path.join(work, ".sonde", "state", "images")
            check(os.path.isdir(images), "images are saved in .sonde/state/images/")
            status, out = run("restart")
            check(status == 0 and "ready:" in out, f"restart (status {status}): {out.strip()[-500:]}")
            check(re.search(r"^stopped pid \d+, the copy started earlier$", out, re.M),
                  f"restart says it stopped the copy started earlier: {out.strip()[-500:]}")
            check(not os.path.exists(images), "sonde restart empties .sonde/state/images/")
            status, out = run("app_info", tool=True)
            check(status == 0 and "sonde-widgets-demo" in out,
                  f"sonde carries on after the restart (status {status}): {out.strip()[:300]}")
            status, out = run("status")
            check(status == 0 and "running, pid" in out, f"status (status {status}): {out.strip()}")
            expect_sonde(work, env, "status", what="status names the endpoints",
                         out=re.compile(rf"running, pid \d+: local socket {re.escape(local)}, "
                                        rf"http://127\.0\.0\.1:{port}/mcp\n"))
            # Design 0175: arguments for one start, after "run"'s, only after "--"; --app
            # after it is the application's, not sonde's. The demo takes --local (which
            # SONDE_LOCAL overrides) and, after its own "--", any word.
            given = ["--local", "a b", "--", "--app", "x"]
            status, out = run("restart", "--no-build", "--", *given)
            check(status == 0 and re.search(r"^started pid \d+: \S+ --local 'a b' -- --app x$", out, re.M),
                  f"restart -- ARGS says what it started (status {status}): {out.strip()[-500:]}")
            status, out = run("app_info", "--json", tool=True)
            arguments = json.loads(out).get("arguments", []) if status == 0 else []
            check(arguments[1:] == given,
                  f"the arguments after -- reach the application: {out.strip()[:400]}")
            expect_sonde(work, env, "status", what="status says what the copy was started with",
                         out=re.compile(r"running, pid \d+: .*\nstarted with: --local 'a b' -- --app x\n"))
            expect_sonde(work, env, "start", "--no-build", "stray", status=2,
                         err=re.compile(r"usage: sonde start .*\nsonde start: error: unrecognized arguments: stray "
                                        r"\(the application's arguments go after --\)\n"))
            status, out = run("restart", "--no-build")
            check(status == 0 and re.search(r"^started pid \d+$", out, re.M),
                  f"restart without them starts without them (status {status}): {out.strip()[-500:]}")
            status, out = run("app_info", "--json", tool=True)
            arguments = json.loads(out).get("arguments", []) if status == 0 else []
            check(len(arguments) == 1, f"nothing is remembered from the start before: {out.strip()[:400]}")
            expect_sonde(work, env, "status", what="status without arguments has no such line",
                         out=lambda t: "started with" not in t)
            status, out = run("log", "-n", "200")
            check(status == 0 and "MCP (local)" in out, f"log shows the application's output: {out[-200:]}")
            expect_sonde(work, env, "log", "-n", "x", status=2,
                         err="usage: sonde log [-h] [-n N]\nsonde log: error: argument -n: invalid int value: 'x'\n")

            # Another copy holding the name (as one started from an IDE would).
            run("stop")
            # A pid record without a start time could name anyone's process: never ours.
            pid_file = os.path.join(work, ".sonde", "state", "pid")
            with open(pid_file, "w") as f:
                json.dump({"pid": os.getpid()}, f)
            status, out = run("status")
            check(status == 0 and out.startswith("not running"),
                  f"a pid without a start time isn't taken as ours: {out.strip()}")
            os.remove(pid_file)
            # The other copy's output is kept, so a failure below can show it. On Windows
            # without a console, Qt writes it to the debugger, not to stderr, unless
            # QT_FORCE_STDERR_LOGGING is set, as sonde start sets it (design 0030): a Windows CI
            # run's copy that never listened showed "(none)".
            # An HTTP port of its own says, when the name isn't listened on, whether the copy
            # got as far as listening at all: the demo listens on HTTP just before the name.
            # (Not the demo's own 8765, which both of two runs side by side asked for.)
            other_log_path = os.path.join(work, "other.log")
            other_port = PORT + 2
            with open(other_log_path, "wb") as other_log:
                other = subprocess.Popen(config["run"] + ["--port", str(other_port), "--local", local],
                                         env=dict(env, QT_QPA_PLATFORM="offscreen",
                                                  QT_FORCE_STDERR_LOGGING="1"),
                                         stdout=other_log, stderr=subprocess.STDOUT)
            try:
                # As long as sonde start waits for a copy of its own (readyTimeout's default,
                # 30 s): a Windows CI run's copy wrote nothing in 15 s, in a run where sonde
                # start took 15.9 s to start the tour.
                deadline = time.time() + 30
                while time.time() < deadline and other.poll() is None and not local_listening(local):
                    time.sleep(0.1)
                # Checked on its own: without it, a copy that never listened (or ended) showed
                # only as start not refusing, which a Windows CI run on #80 did once.
                listening = local_listening(local)
                evidence = "" if listening else (
                    f"\n  its HTTP port is {'' if port_open(other_port) else 'not '}listened on"
                    f"\n  sonde status says:\n{indented(run('status')[1])}"
                    + other_copy_output(other_log_path))
                check(listening, f"the other copy listens on the name (exit code {other.poll()})"
                      + evidence)
                if listening:
                    began = time.time()
                    status, out = run("start", "--no-build")
                    refused = status == 1 and "already listening" in out
                    # The cause of that Windows failure isn't known: a repeat says which side
                    # gave way, whether the other copy had ended, and whether the name was held.
                    evidence = "" if refused else (
                        f"\n  start took {time.time() - began:.1f} s, exit status {status}, output:\n"
                        f"{indented(out)}\n"
                        f"  afterwards the other copy {other_copy_state(other)}, and the name is "
                        f"{'still' if local_listening(local) else 'no longer'} listened on"
                        + other_copy_output(other_log_path))
                    check(refused, f"refuses to start when the name is taken: {out.strip()}{evidence}")
            finally:
                other.terminate()
                other.wait(5)
        finally:
            status, out = run("stop")
        check("stopped" in out or "not running" in out, "stop")


def check_shell_files(work, env):
    """Design 0036: the man pages, the completion scripts, and what the scripts ask sonde for,
    with the application running."""
    expect_sonde(work, env, "__man", "sonde", what="__man sonde",
                 out=lambda t: t.startswith(".TH SONDE 1 ") and "\n.SH COMMANDS\n" in t
                 and "sonde completion bash|zsh" in t)
    expect_sonde(work, env, "__man", "sonde-bridge", what="__man sonde-bridge",
                 out=lambda t: t.startswith(".TH SONDE\\-BRIDGE 1 ") and "\\-\\-reconnect" in t)
    expect_sonde(work, env, "completion", "fish", status=2,
                 err="usage: sonde completion [-h] [shell]\nsonde completion: error: argument shell: "
                     "invalid choice: 'fish' (choose from 'bash', 'zsh')\n")
    scripts = {}
    # On Windows, the bash on PATH may be WSL's, which needs a Linux installed; the scripts are
    # for Unix shells anyway.
    shells = () if os.name == "nt" else ("bash", "zsh")
    for shell in ("bash", "zsh"):
        _, scripts[shell] = expect_sonde(work, env, "completion", shell, what=f"completion {shell}",
                                         out=lambda t: "__complete tools" in t and "sonde-bridge" in t)
        if shell in shells and shutil.which(shell):
            p = subprocess.run([shell, "-n"], input=scripts[shell], capture_output=True, text=True, timeout=30)
            check(p.returncode == 0, f"{shell} -n accepts the script" + ("" if p.returncode == 0 else f": {p.stderr}"))
    if "bash" in shells and shutil.which("bash"):
        # The script, as bash runs it for `sonde des<TAB>` and `sonde app_<TAB>`, finding this
        # sonde on PATH.
        probe = (scripts["bash"] + "\n"
                 "COMP_WORDS=(sonde des); COMP_CWORD=1; _sonde; echo \"${COMPREPLY[*]}\"\n"
                 "COMP_WORDS=(sonde app_); COMP_CWORD=1; _sonde; echo \"${COMPREPLY[*]}\"\n")
        path_env = dict(env, PATH=os.path.dirname(program("sonde")) + os.pathsep + env.get("PATH", ""))
        p = subprocess.run(["bash", "-c", probe], cwd=os.path.realpath(work), env=path_env, capture_output=True,
                           text=True, timeout=30)
        lines = p.stdout.splitlines()
        check(len(lines) == 2 and lines[0] == "describe" and "app_info" in lines[1].split(),
              f"bash completes commands and the running application's tools: {p.stdout!r} {p.stderr!r}")
    expect_sonde(work, env, "__complete", "tools", what="__complete tools names the running application's tools",
                 out=lambda t: "app_info" in t.split("\n") and "window_resize" in t.split("\n"))
    expect_sonde(work, env, "__complete", "nothing", what="__complete, something it doesn't know", out="")


def check_tool_commands(work, env, local, port):
    """Design 0030: the commands that start no processes, on a running application."""
    url = f"http://127.0.0.1:{port}/mcp"
    expect_sonde(work, env, "--version", out=re.compile(r"sonde \d+\.\d+\.\d+ \(Sonde for Qt\)\n"))
    # QT_LOGGING_DEBUG is for the application; Qt's notes about its logging set-up stay out of
    # sonde's own output.
    expect_sonde(work, dict(env, QT_LOGGING_DEBUG="1"), "--version", what="--version with QT_LOGGING_DEBUG",
                 out=re.compile(r"sonde \d+\.\d+\.\d+ \(Sonde for Qt\)\n"))
    expect_sonde(work, env, "--help", what="--help lists the commands and options",
                 out=lambda t: t.startswith("sonde: drive a Qt application with Sonde in it")
                 and all(c in t for c in ("sonde restart", "sonde bridge --docker", "sonde trust --all",
                                          "sonde migrate", "--config PATH", "Another NAME runs sonde-NAME")))
    check_shell_files(work, env)
    check_scripts(work, env)
    expect_sonde(work, env, "endpoint", what="endpoint, of a fixed name and port",
                 out=re.compile(rf"instance: {KEY}\nlocal: {re.escape(local)}\nurl: {re.escape(url)}\n"))
    check_endpoint_file(work, "of a fixed name and port", instance=re.compile(KEY), executable=program(DEMO),
                        local=local, url=url)
    expect_sonde(work, env, "tools", what="tools, one line each",
                 out=lambda t: re.search(r"^window_resize +Resize a top-level window", t, re.M)
                 and re.search(r"^app_info +Name/version", t, re.M)
                 and all(re.match(r"[a-z_]+ +\S", line) for line in t.split("\n\n")[0].splitlines())
                 and t.endswith("\n\n`sonde describe` gives what the server tells every client, then each tool's "
                                "description and arguments; `sonde describe <tool>` one tool's.\n"))
    expect_sonde(work, env, "describe", what="describe, every tool",
                 out=lambda t: t.startswith("What the server tells every client when it connects:\n\nEvents go to")
                 and "\n\nUse object_tree" in t
                 and "\n\naction_list: List actions\n  " in t and "Arguments:" in t
                 and "\nwindow_resize: " in t)
    expect_sonde(work, env, "describe", "window_resize", "layout_explain", what="describe, two tools in order",
                 out=lambda t: t.startswith("layout_explain: Layout of an object\n")
                 and "\n    object (string, required): Object spec.\n" in t and "\n\nwindow_resize: Resize" in t
                 and "settleMs (integer)" in t and "action_list" not in t)
    expect_sonde(work, env, "describe", "no_such_tool", status=1,
                 err="sonde: no such tool: no_such_tool (see `sonde tools`)\n")

    def app_info(text):
        try:
            return json.loads(text).get("applicationName") == "sonde-widgets-demo"
        except ValueError:
            return False
    expect_sonde(work, env, "app_info", what="app_info, as indented JSON", out=app_info)
    expect_sonde(work, env, "call", "object_tree", '{"depth": 1}',
                 out=lambda t: re.match(r"@0x[0-9a-f]+ QMainWindow#mainWindow windowTitle=\"Sonde Widgets Demo\"\n", t)
                 and "\n@0x" in t and "QApplication" in t)
    expect_sonde(work, env, "object_tree", "[1]", status=1, err="sonde: 'arguments' must be an object\n")
    # Design 0040: the message first, then the other fields; --json, the structured content.
    expect_sonde(work, env, "state_snapshot", what="state_snapshot, its message, then its fields",
                 out=lambda t: t.startswith('Compare with state_diff {"from": "s')
                 and '\n{\n    "objects": ' in t and "$message" not in t)

    def snapshot_json(text):
        try:
            fields = json.loads(text)
        except ValueError:
            return False
        return text.count("\n") == 1 and fields.get("$message", "").startswith("Compare with")
    expect_sonde(work, env, "call", "state_snapshot", "--json", what="call state_snapshot --json",
                 out=snapshot_json)
    expect_sonde(work, env, "call", status=3,
                 err="sonde: usage: sonde call TOOL ['JSON arguments'] [--json]\n")
    # key=value pairs: the error gives the JSON object to use instead.
    expect_sonde(work, env, "call", "input_click", "object=okButton", "x=3", status=3,
                 err="sonde: sonde call input_click takes the arguments as one JSON object: "
                     "sonde call input_click '{\"object\":\"okButton\",\"x\":3}'\n")
    expect_sonde(work, env, "call", "input_click", "object:okButton", status=3,
                 err="sonde: the arguments are not JSON, which sonde call input_click takes as "
                     "one object, such as '{\"object\": \"okButton\"}' (sonde describe "
                     "input_click lists them): illegal number at character 0\n")
    # The shortcut's errors name the shortcut, and --help describes the tool.
    expect_sonde(work, env, "input_click", "object:okButton", status=3,
                 err="sonde: the arguments are not JSON, which sonde input_click takes as one "
                     "object, such as '{\"object\": \"okButton\"}' (sonde describe "
                     "input_click lists them): illegal number at character 0\n")
    expect_sonde(work, env, "window_screenshot", "--help", what="window_screenshot --help",
                 out=lambda text: text.startswith("window_screenshot") and "maxSize" in text)
    expect_sonde(work, env, "call", "--help", what="call --help gives call's usage, not a tool's",
                 out=lambda text: text.startswith("usage: sonde call TOOL"))
    expect_sonde(work, env, "session", "--reset", out="")
    expect_sonde(work, env, "session", status=3, err="sonde: usage: sonde session --reset\n")
    expect_sonde(work, env, "no-such-command", status=3, err="sonde: no command 'no-such-command' (see sonde --help)\n")
    expect_sonde(work, env, "--url", "http://127.0.0.1:1/mcp", "tools", status=1,
                 err="sonde: nothing is listening at http://127.0.0.1:1/mcp\n")
    expect_sonde(work, env, "--token", status=3, err="sonde: --token needs a value\n")
    expect_sonde(work, env, "--image", "shot.png", "window_screenshot",
                 out=re.compile(r"\[image saved to shot\.png at \d\d:\d\d:\d\d\.\d{3}\]\n"
                                r"@0x[0-9a-f]+ QMainWindow \"Sonde Widgets Demo\", "
                                r"\d+x\d+ px\. Image pixels are window coordinates\.\n"))
    with open(os.path.join(work, "shot.png"), "rb") as f:
        check(f.read(8) == b"\x89PNG\r\n\x1a\n", "sonde saves an image where --image says")
    # Without --image, in the project's .sonde/state/images/, each capture with a name no
    # earlier one used: a viewer that caches by path would otherwise show an old image
    # (design 0067).
    for n in (1, 2):
        expect_sonde(work, env, "window_screenshot", what=f"window_screenshot, saved as sonde-{n}.png",
                     out=re.compile(r"\[image saved to \.sonde/state/images/sonde-%d\.png at [\d:.]+\]\n[\s\S]*" % n))
    check(not any(f.startswith("sonde-") for f in os.listdir(work)),
          "no image is left in the working directory")
    # The options may follow the command; a word call doesn't expect is refused.
    expect_sonde(work, env, "call", "window_screenshot", "{}", "--image", "after.png",
                 what="--image after the JSON",
                 out=re.compile(r"\[image saved to after\.png at [\d:.]+\]\n[\s\S]*"))
    expect_sonde(work, env, "window_screenshot", "--image-dir", "shots", what="--image-dir",
                 out=re.compile(r"\[image saved to shots/sonde-1\.png at [\d:.]+\]\n[\s\S]*"))
    expect_sonde(work, env, "call", "window_list", "{}", "extra", status=3,
                 err="sonde: usage: sonde call TOOL ['JSON arguments'] [--json]\n")
    # --json for a result without structured content: its text and its image files, the
    # image line on stderr as for a structured result.
    def screenshot_json(text):
        try:
            fields = json.loads(text)
        except ValueError:
            return False
        return (text.count("\n") == 1 and fields.get("images") == ["json.png"]
                and "QMainWindow" in fields.get("text", ""))
    expect_sonde(work, env, "window_screenshot", "--json", "--image", "json.png",
                 what="window_screenshot --json", out=screenshot_json,
                 err=re.compile(r"\[image saved to json\.png at [\d:.]+\]\n"))
    # A file name for the image is sonde's, not the tool's: the error says how.
    expect_sonde(work, env, "window_screenshot", '{"path": "x.png"}', status=1,
                 what="window_screenshot with a path",
                 out=re.compile(r"[\s\S]*unknown argument 'path'[\s\S]*"),
                 err="sonde saves a tool's images itself: --image PATH names the first one's file, "
                     "--image-dir DIR where they go.\n")

    def tools_json(text):
        try:
            tools = json.loads(text)
        except ValueError:
            return False
        return (text.count("\n") == 1 and isinstance(tools, list)
                and any(t.get("name") == "window_screenshot" and "inputSchema" in t for t in tools))
    expect_sonde(work, env, "tools", "--json", what="tools --json", out=tools_json)
    expect_sonde(work, env, "tools", "extra", status=3, err="sonde: usage: sonde tools [--json]\n")


def run_templates():
    """QML templates (design 0023): refused until `sonde trust`, then opened by name."""
    print("QML templates and trust")
    port = PORT + 3
    with tempfile.TemporaryDirectory() as work:
        library = os.path.join(work, ".sonde", "qml")
        os.makedirs(library)
        with open(os.path.join(library, "hello.qml"), "w") as f:
            f.write("// sonde-template\n// description: Says hello.\nimport QtQuick\n"
                    "Window { width: 120; height: 40; Text { objectName: 'greeting'; text: 'hello' } }\n")
        config = {"run": [program(DEMO)],
                  "env": {"QT_QPA_PLATFORM": "offscreen"}, "local": LOCAL + "-templates", "http": port}
        with open(config_file(work), "w") as f:
            json.dump(config, f)
        env = dict(os.environ, SONDE_URL=f"http://127.0.0.1:{port}/mcp",
                   XDG_CONFIG_HOME=os.path.join(work, "config"))
        for name in ("SONDE_HTTP", "SONDE_LOCAL", "SONDE_QML_LIBRARY", "SONDE_TRUST_FILE"):
            env.pop(name, None)

        def run(*args, tool=None):
            command = [program("sonde"), *(tool_args(args) if tool else args)]
            p = subprocess.run(command, cwd=work, env=env, capture_output=True, text=True, timeout=60)
            return p.returncode, p.stdout + p.stderr

        try:
            status, out = run("start", "--no-build")
            check(status == 0, f"the demo starts in a checkout with a QML library: {out.strip()[-200:]}")
            status, out = run("ui_template_list", tool=True)
            check('"name": "hello"' in out and '"untrusted": "new"' in out
                  and '"description": "Says hello."' in out,
                  f"ui_template_list finds the project library above the working directory: {out[:300]}")
            status, out = run("ui_open", '{"template": "hello"}', tool=True)
            check(status != 0 and "sonde trust hello" in out, f"an untrusted template is refused: {out[:300]}")
            check_trust(work, env)
            status, out = run("trust", "hello")
            check(status == 0 and "trusted" in out, f"sonde trust: {out.strip()}")
            status, out = run("ui_open", '{"template": "hello"}', tool=True)
            check(status == 0 and "Opened" in out, f"it opens once trusted: {out[:300]}")
            # A Qt Widgets application: ui_open brings the Qt Quick item geometry along.
            status, out = run("input_click", '{"window": "hello", "object": "greeting"}', tool=True)
            check(status == 0 and "Clicked" in out,
                  f"an item in the QML window can be clicked by object in a widgets application: {out[:300]}")
        finally:
            run("stop")


def check_trust(work, env):
    """Design 0023: `sonde trust`, its options and its errors, in work's project library with
    hello.qml in it. Leaves nothing trusted."""
    trust_file = r"trust file: .*trust\.json\n"
    trusted = re.compile(r"trusted .*hello\.qml \(project library, sha256 [0-9a-f]{12}\)\n")
    listed = re.compile(trust_file + r"hello: .*hello\.qml, trusted everywhere \(user, \d{4}-\d\d-\d\dT[\d:]+Z\), matches\n")
    nothing = re.compile(trust_file + "nothing is trusted\n")
    usage = "usage: sonde trust [-h] [--user] [--all] [--list] [--revoke] [names ...]\n"
    expect_sonde(work, env, "trust", "--list", what="trust --list, with nothing trusted", out=nothing)
    expect_sonde(work, env, "trust", "hello", out=trusted)
    expect_sonde(work, env, "trust", "--list", what="trust --list, of what it trusted", out=listed)
    expect_sonde(work, env, "trust", "--all", out=trusted)
    expect_sonde(work, env, "trust", "--list", what="trust --list, trusted twice", out=listed)
    expect_sonde(work, env, "trust", "nope", status=3, err=re.compile(r"sonde: no nope\.qml in .*qml\n"))
    expect_sonde(work, env, "trust", "Nope", what="trust Nope, a component", status=3,
                 err=re.compile(r"sonde: no components/Nope\.qml in .*qml\n"))
    expect_sonde(work, env, "trust", status=3,
                 err="sonde: name the templates or components to trust, or use --all or --list\n")
    expect_sonde(work, env, "trust", "--revoke", status=3, err="sonde: name the files to revoke\n")
    expect_sonde(work, env, "trust", "--user", "--all", status=3, err=re.compile(r"sonde: no QML files in .*qml\n"))
    expect_sonde(work, env, "trust", "-h", out=usage + """
positional arguments:
  names

options:
  -h, --help  show this help message and exit
  --user      the user library
  --all       every file in the library
  --list      show what is trusted
  --revoke    stop trusting the named files
""")
    expect_sonde(work, env, "trust", "hello", "--all", "x", status=2,
                 err=usage + "sonde trust: error: unrecognized arguments: x\n")
    expect_sonde(work, env, "trust", "--revoke", "hello", out="revoked 1 entry\n")
    expect_sonde(work, env, "trust", "--list", what="trust --list, after --revoke", out=nothing)
    expect_sonde(work, env, "trust", "hello", what="trust hello, again", out=trusted)
    expect_sonde(work, env, "trust", "--rev", "hello", what="trust --rev, an abbreviation", out="revoked 1 entry\n")
    if os.name != "nt":
        # A link in the library is left out: one back to its own directory would loop.
        loop = os.path.join(work, ".sonde", "qml", "loop")
        os.symlink(".", loop)
        try:
            expect_sonde(work, env, "trust", "--all", what="trust --all, past a link that loops", out=trusted)
        finally:
            os.remove(loop)
        expect_sonde(work, env, "trust", "--revoke", "hello", what="trust --revoke, after the loop",
                     out="revoked 1 entry\n")
    # Design 0092: what a file imports from outside the libraries is named, as trust doesn't
    # cover it.
    outside = os.path.join(work, ".sonde", "qml", "outside.qml")
    with open(outside, "w", encoding="utf-8") as f:
        f.write('import QtQuick\nimport "../../shared"\nimport "components"\nItem {}\n')
    try:
        expect_sonde(work, env, "trust", "outside", what="trust outside, which imports from outside",
                     out=re.compile(r"trusted .*outside\.qml \(project library, sha256 [0-9a-f]{12}\)\n"
                                    r"  it imports .*shared, outside the libraries: trust doesn't check "
                                    r"what is there\n"))
        expect_sonde(work, env, "trust", "--revoke", "outside", what="trust --revoke outside",
                     out="revoked 1 entry\n")
    finally:
        os.remove(outside)
    expect_sonde(work, env, "trust", "--list", what="trust --list, at the end", out=nothing)


def check_migrate():
    """Design 0028: `sonde migrate` on a project set up before 0.5, with a trust grant for its
    QML file and one for another project's."""
    def canonical(path):
        # As sonde records a grant's path: realpath() (which on Windows expands 8.3 short names
        # such as RUNNER~1), with '/' as the separator, as Qt writes it.
        return os.path.realpath(path).replace("\\", "/")

    with tempfile.TemporaryDirectory() as top:
        config = os.path.join(top, "config")
        # Without git's GIT_* variables: a git hook (the pre-commit hook runs this test) sets
        # GIT_DIR and others, and from a worktree they are absolute paths, so `git init` below,
        # and the git that `sonde migrate` runs, would work on this repository instead of the
        # temporary one. That once set core.bare in the repository's own configuration.
        env = {k: v for k, v in os.environ.items()
               if k not in ("SONDE_QML_LIBRARY", "SONDE_TRUST_FILE") and not k.startswith("GIT_")}
        env["XDG_CONFIG_HOME"] = config
        work = os.path.join(top, "project")
        os.makedirs(os.path.join(work, ".qtmcp", "qml"))
        os.makedirs(os.path.join(work, ".qtmcp-run"))
        files = {".qtmcp-run.json": '{"run": ["app"], "local": "x"}', ".qtmcp-run.local.json": '{"http": 1234}',
                 ".gitignore": ".qtmcp-run/\n", os.path.join(".qtmcp", "qml", "hello.qml"): "Item {}\n",
                 os.path.join(".qtmcp-run", "app.log"): "log\n"}
        for path, text in files.items():
            with open(os.path.join(work, path), "w") as f:
                f.write(text)
        git = shutil.which("git")
        if git:  # so that the configuration moves with git mv
            subprocess.run(["git", "init", "-q"], cwd=work, env=env, check=True)
            subprocess.run(["git", "add", ".qtmcp-run.json"], cwd=work, env=env, check=True)
        elsewhere = canonical(os.path.join(top, "elsewhere", ".qtmcp", "qml", "hello.qml"))
        grants = [{"sha256": "0" * 64, "where": "everywhere", "how": "user", "date": "2026-01-01T00:00:00Z",
                   "path": path, "name": "hello"}
                  for path in (canonical(os.path.join(work, ".qtmcp", "qml", "hello.qml")), elsewhere)]
        os.makedirs(os.path.join(config, "sonde"))
        with open(os.path.join(config, "sonde", "trust.json"), "w") as f:
            json.dump({"version": 1, "files": grants}, f)

        def slashes(text):
            """text with '/' for '\\': Windows spells the paths with '\\', as os.path does there."""
            return text.replace("\\", "/")

        expect_sonde(work, env, "migrate", what="migrate, a project set up before 0.5", normalise=slashes, out=re.compile(
            ("git mv" if git else "moved") + r" \.qtmcp-run\.json -> \.sonde/config\.json\n"
            r"moved \.qtmcp-run\.local\.json -> \.sonde/local\.json\n"
            r"moved \.qtmcp/qml -> \.sonde/qml\n"
            r"removed \.qtmcp-run/ \(logs and state; sonde writes new ones in \.sonde/state/\)\n"
            r"wrote \.sonde/\.gitignore \(local\.json, state/\)\n"
            r"updated 1 trust grant\(s\) in .*trust\.json for the moved QML files\n"
            r"note: .*\.gitignore still lists \.qtmcp-run/, which can go\n"))

        def tree():
            found = {}
            for directory, dirs, names in os.walk(work):
                dirs[:] = [d for d in dirs if d != ".git"]
                for n in names:
                    with open(os.path.join(directory, n)) as f:
                        found[os.path.relpath(os.path.join(directory, n), work).replace(os.sep, "/")] = f.read()
            return found
        expected = {".gitignore": ".qtmcp-run/\n", ".sonde/config.json": files[".qtmcp-run.json"],
                    ".sonde/local.json": files[".qtmcp-run.local.json"], ".sonde/qml/hello.qml": "Item {}\n",
                    ".sonde/.gitignore": "# Written by sonde (design 0028): this machine's files.\nlocal.json\nstate/\n"}
        check(tree() == expected, f"and leaves these files: {tree()}")
        with open(os.path.join(config, "sonde", "trust.json")) as f:
            paths = sorted(e["path"] for e in json.load(f)["files"])
        check(paths == sorted([canonical(os.path.join(work, ".sonde", "qml", "hello.qml")), elsewhere]),
              f"and points the project's trust grant at the moved file, and leaves the other: {paths}")
        expect_sonde(work, env, "migrate", what="migrate, with nothing left to migrate", normalise=slashes,
                     out=re.compile(r"nothing to migrate in .*project\n"))
        with open(os.path.join(work, ".qtmcp-run.json"), "w") as f:
            f.write("{}")
        expect_sonde(work, env, "migrate", what="migrate, with the old and new files both there", status=3,
                     normalise=slashes,
                     err="sonde: both the old and the new files exist (.sonde/config.json): move them by hand\n")
        expect_sonde(work, env, "endpoint", what="endpoint, with the old configuration there too",
                     out="local: x\nurl: http://127.0.0.1:1234/mcp\n")


def run_old_names():
    """Design 0028: a project set up before 0.5 is refused, with `sonde migrate` named, which moves it."""
    print("projects set up before 0.5")
    demo = program(DEMO)
    with tempfile.TemporaryDirectory() as work:
        with open(os.path.join(work, ".qtmcp-run.json"), "w") as f:
            json.dump({"run": [demo], "local": "x-{instance}"}, f)
        sonde = [program("sonde")]
        expect_sonde(work, None, "endpoint", what="endpoint, in a project set up before 0.5, is refused", status=3,
                     err=re.compile(r"sonde: .*\.qtmcp-run\.json is a project set up before Sonde 0\.5: "
                                    r"run `sonde migrate` to move its files to \.sonde/\n"))
        p = subprocess.run([*sonde, "migrate"], cwd=work, capture_output=True, text=True, timeout=60)
        check(p.returncode == 0 and os.path.isfile(os.path.join(work, ".sonde", "config.json"))
              and not os.path.exists(os.path.join(work, ".qtmcp-run.json")),
              f"sonde migrate moves the configuration: {p.stdout.strip()}")
        p = subprocess.run([*sonde, "endpoint"], cwd=work, capture_output=True, text=True, timeout=60)
        check(p.returncode == 0 and "local: x-" in p.stdout, f"and then it works: {p.stdout.strip()}")
    check_migrate()


def run_instances():
    """Design 0018: an endpoint for each checkout, from {instance} in one configuration."""
    print("sonde with {instance}")
    launcher = [program("sonde")]
    # A copy of the demo, of this run's own: the instance key comes from the executable's
    # path, and with it the first-choice port, which two smoke tests running at once would
    # otherwise both want (design 0097). Beside the original, so that it finds the same
    # libraries.
    original = program(DEMO)
    stem = original[:-len(EXE)] if EXE else original
    demo = f"{stem}-smoke-{os.getpid()}{EXE}"
    shutil.copy2(original, demo)
    try:
        run_instances_of(launcher, demo)
    finally:
        os.remove(demo)


def run_instances_of(launcher, demo):
    with tempfile.TemporaryDirectory() as work:
        # On Windows without .exe, as a configuration shared across platforms has it: the
        # instance key is computed from the path, so sonde must find the same file the
        # application reports.
        config = {"run": [demo[:-len(EXE)] if EXE else demo], "env": {"QT_QPA_PLATFORM": "offscreen"},
                  "local": instance_local(LOCAL), "http": f"{{instance:{INSTANCE_PORTS}-{INSTANCE_PORTS + 499}}}",
                  "bridge": program(BRIDGE)}
        with open(config_file(work), "w") as f:
            json.dump(config, f)
        env = {k: v for k, v in os.environ.items() if k not in ("SONDE_URL", "SONDE_HTTP", "SONDE_LOCAL")}

        def run(*args, tool=False, **kwargs):
            command = [*launcher, *(tool_args(args) if tool else args)]
            p = subprocess.run(command, cwd=work, env=env, capture_output=True, text=True, timeout=60, **kwargs)
            return p.returncode, p.stdout + p.stderr

        local = re.escape(f"sonde-smoke-{os.getpid()}-")
        status, out = expect_sonde(work, env, "endpoint", what="endpoint resolves {instance}, with nothing running",
                                   out=re.compile(rf"instance: ({KEY})\nlocal: {local}\1\n"
                                                  r"url: http://127\.0\.0\.1:21\d\d\d/mcp \(the first choice: nothing "
                                                  r"is running; it takes the next free port if this one is taken\)\n"))
        fields = dict(line.split(": ", 1) for line in out.strip().splitlines() if ": " in line)
        fields["url"] = fields.get("url", "").split(" ")[0]
        key = fields.get("instance", "")
        check_endpoint_file(work, "with nothing running: no url", instance=key, executable=demo,
                            local=fields.get("local"))

        def app_info():
            status, out = run("app_info", tool=True)  # no SONDE_URL: from .sonde/state/endpoint.json
            try:
                return json.loads(out)
            except ValueError:
                return {"error": out}

        # Design 0019: another program holds the first-choice port; the application takes the next.
        import socket
        first = int(re.search(r":(\d+)/mcp", fields.get("url", ":0/mcp")).group(1))
        check(INSTANCE_PORTS <= first < INSTANCE_PORTS + 500,
              f"the first choice is in the configured range: {first}")
        holder = socket.socket()
        holder.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        holder.bind(("127.0.0.1", first))
        holder.listen()
        try:
            status, out = run("start", "--no-build")
            check(status == 0 and f"ready: local socket {fields.get('local')}" in out
                  and f":{first}/mcp" not in out, f"start takes the next port when the first is taken: {out.strip()}")
            with open(os.path.join(work, ".sonde", "state", "endpoint.json")) as f:
                recorded = json.load(f).get("url", "")
            fields["url"] = recorded
            expect_sonde(work, env, "endpoint", what="endpoint, asking the running copy",
                         out=f"instance: {key}\nlocal: {fields['local']}\nurl: {recorded}\n")
            check_endpoint_file(work, "asking the running copy", instance=key, executable=demo,
                                local=fields["local"], url=recorded)
            info = app_info()
            # The application and sonde compute the key independently: they must agree.
            check(info.get("instance") == key, f"the application computes the same key: {info.get('instance')} vs {key}")
            check(same_path(info.get("executable"), os.path.realpath(demo)), "app_info names the executable")
            # The next port in the configuration's range, of 500, which wraps: the first
            # choice comes from the executable's path, a new one each run, and is the range's
            # last about one run in 500 (a macOS CI run hit it).
            following = INSTANCE_PORTS + (first - INSTANCE_PORTS + 1) % 500
            check(info.get("endpoints", {}).get("http") == recorded
                  and recorded.endswith(f":{following}/mcp"),
                  f"endpoint.json has the port the application took: {recorded} (first choice {first})")
            holder.close()

            # sonde bridge reaches the same copy, through the local socket.
            # With "bridge" in the configuration, sonde runs that program.
            bridge = subprocess.Popen([*launcher, "bridge"], cwd=work, env=env, stdin=subprocess.PIPE,
                                      stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
            try:
                for message in ({"jsonrpc": "2.0", "id": 1, "method": "initialize",
                                 "params": {"protocolVersion": "2025-06-18", "capabilities": {},
                                            "clientInfo": {"name": "smoke", "version": "1"}}},
                                {"jsonrpc": "2.0", "method": "notifications/initialized"},
                                {"jsonrpc": "2.0", "id": 2, "method": "tools/call",
                                 "params": {"name": "app_info", "arguments": {}}}):
                    bridge.stdin.write(json.dumps(message) + "\n")
                bridge.stdin.flush()
                reply = {}
                deadline = time.time() + 15
                next_line = line_reader(bridge.stdout)
                while time.time() < deadline:
                    line = next_line(deadline - time.time())
                    if not line:
                        break
                    reply = json.loads(line)
                    if reply.get("id") == 2:
                        break
                bridged = reply.get("result", {}).get("structuredContent", {})
                check(bridged.get("instance") == key, "sonde bridge reaches this checkout's copy")
            finally:
                bridge.stdin.close()
                bridge.terminate()
                bridge.wait(5)

            # The endpoint taken: by this checkout's build, then by another build.
            run("stop")
            for name, exe, expect in (("this checkout's build", demo, ": this checkout's build, already running"),
                                      ("another build", os.path.join(work, "other-demo" + EXE), "other-demo" + EXE + " (pid")):
                if exe != demo:
                    shutil.copy2(demo, exe)
                other = subprocess.Popen([exe], env=dict(env, QT_QPA_PLATFORM="offscreen", SONDE_LOCAL=fields["local"]),
                                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                try:
                    deadline = time.time() + 15
                    listening = False
                    while time.time() < deadline and not listening and other.poll() is None:
                        listening = local_listening(fields["local"])
                        time.sleep(0.1)
                    check(listening, f"{name} listens on the checkout's socket")
                    status, out = run("start", "--no-build")
                    check(status == 1 and expect in out, f"says what holds the endpoint ({name}): {out.strip()}")
                finally:
                    other.terminate()
                    other.wait(5)
        finally:
            holder.close()
            run("stop")
    run_instance_details(launcher, demo)


def run_instance_details(launcher, demo):
    """Designs 0018 and 0019: sonde checks the build; case, bundles and the local file."""
    print("sonde details")
    env = {k: v for k, v in os.environ.items() if k not in ("SONDE_URL", "SONDE_HTTP", "SONDE_LOCAL")}

    def run(work, *args, tool=False):
        command = [*launcher, *(tool_args(args) if tool else args)]
        p = subprocess.run(command, cwd=work, env=env, capture_output=True, text=True, timeout=60)
        return p.returncode, p.stdout + p.stderr

    def write(work, name, value):
        os.makedirs(os.path.dirname(os.path.join(work, name)), exist_ok=True)
        with open(os.path.join(work, name), "w") as f:
            json.dump(value, f)

    def fields_of(out):
        return dict(line.split(": ", 1) for line in out.strip().splitlines() if ": " in line)

    with tempfile.TemporaryDirectory() as work:
        os.makedirs(os.path.join(work, ".sonde", "state"))
        write(work, ".sonde/config.json", {"run": [demo], "local": instance_local(f"sonde-details-{os.getpid()}"),
                                        "http": "{instance:23000-23999}"})
        status, out = expect_sonde(work, env, "endpoint", what="endpoint, with a range of ports",
                                   out=re.compile(rf"instance: ({KEY})\nlocal: sonde-details-{os.getpid()}-\1\n"
                                                  r"url: http://127\.0\.0\.1:23\d\d\d/mcp \(the first choice.*\)\n"))
        key = fields_of(out).get("instance")
        check_endpoint_file(work, "with a range of ports", instance=key, executable=demo,
                            local=f"sonde-details-{os.getpid()}-{key}")

        # local.json replaces keys, and adds to "env".
        write(work, ".sonde/local.json", {"http": "{instance:24000-24099}", "env": {"A": "1"}})
        expect_sonde(work, env, "endpoint", what="endpoint: local.json replaces a key",
                     out=re.compile(rf"instance: {key}\nlocal: sonde-details-{os.getpid()}-{key}\n"
                                    r"url: http://127\.0\.0\.1:240\d\d/mcp \(the first choice.*\)\n"))
        os.remove(os.path.join(work, ".sonde", "local.json"))

        # A path written with other capitals gives the same key on a case-insensitive disk.
        # Only macOS and Windows say how the disk spells a path; on Linux, realpath() keeps the
        # capitals it is given, so a case-insensitive disk there (a Mac's, mounted into a
        # container) gives another key, as it does for the application itself.
        upper = demo.replace("/examples/", "/EXAMPLES/")
        if sys.platform in ("darwin", "win32") and os.path.exists(upper):
            write(work, ".sonde/config.json", {"run": [upper], "local": "x-{instance}"})
            expect_sonde(work, env, "endpoint", what="endpoint: the disk's spelling of the path counts",
                         out=f"instance: {key}\nlocal: x-{key}\n")

        # sonde refuses a URL from endpoint.json that another build holds.
        other = os.path.join(work, "other-demo" + EXE)
        shutil.copy2(demo, other)
        port = PORT + 7
        proc = subprocess.Popen([other], env=dict(env, QT_QPA_PLATFORM="offscreen", SONDE_HTTP=str(port)),
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            wait_for_port(port, proc)
            write(work, ".sonde/state/endpoint.json", {"url": f"http://127.0.0.1:{port}/mcp",
                                                     "executable": os.path.realpath(demo)})
            expect_sonde(work, env, "app_info", what="app_info: names another build's copy", status=1,
                         err=re.compile(rf"sonde: http://127\.0\.0\.1:{port}/mcp is .*other-demo{re.escape(EXE)}, "
                                        r"not this checkout's .*sonde-widgets-demo.*\. "
                                        r"Run `sonde endpoint` to find this checkout's copy\.\n"))

            # Without a local socket, sonde finds the copy on the ports {instance} may take.
            config = os.path.join(".sonde", "config.json")
            with open(os.path.join(work, config)) as f:
                saved = f.read()
            write(work, config, {"run": [other], "http": f"{{instance:{port}-{port}}}"})
            status, out = expect_sonde(work, env, "endpoint", what="endpoint asks the copy on the port over HTTP",
                                       out=re.compile(rf"instance: {KEY}\nurl: http://127\.0\.0\.1:{port}/mcp\n"))
            check_endpoint_file(work, "asking over HTTP", instance=fields_of(out).get("instance"),
                                executable=os.path.realpath(other), url=f"http://127.0.0.1:{port}/mcp")
            with open(os.path.join(work, config), "w") as f:
                f.write(saved)
        finally:
            proc.terminate()
            proc.wait(5)

    # An application bundle is run, and hashed, as the binary inside it. (Bundles are a macOS
    # thing; sonde handles them the same way on Linux, so that is checked too.)
    if os.name == "nt":
        return
    with tempfile.TemporaryDirectory() as work:
        import plistlib
        macos = os.path.join(work, "Fake.app", "Contents", "MacOS")
        os.makedirs(macos)
        shutil.copy2(demo, os.path.join(macos, "fakedemo"))
        with open(os.path.join(work, "Fake.app", "Contents", "Info.plist"), "wb") as f:
            plistlib.dump({"CFBundleExecutable": "fakedemo"}, f)
        write(work, ".sonde/config.json", {"run": ["Fake.app"], "env": {"QT_QPA_PLATFORM": "offscreen"},
                                        "local": instance_local(f"sonde-bundle-{os.getpid()}")})
        status, out = expect_sonde(work, env, "endpoint", what="endpoint, of an application bundle",
                                   out=re.compile(rf"instance: ({KEY})\nlocal: sonde-bundle-{os.getpid()}-\1\n"))
        key = fields_of(out).get("instance")
        check_endpoint_file(work, "of an application bundle: the binary inside it", instance=key,
                            executable=os.path.join(os.path.realpath(work), "Fake.app", "Contents", "MacOS", "fakedemo"),
                            local=f"sonde-bundle-{os.getpid()}-{key}")
        try:
            # "ready" means the binary listened on the socket name sonde computed for it.
            status, out = run(work, "start", "--no-build")
            check(status == 0 and "ready:" in out, f"a bundle starts as its binary, with the same key: {out.strip()}")
        finally:
            run(work, "stop")


def check_start_failures():
    """What sonde says when the build fails, the application exits, it doesn't listen, Sonde
    can't listen, or something else holds the endpoint; and that stop then stops what start
    left running. Pids and the build's time are left out."""
    print("sonde start failures")

    def normalise(text):
        # Windows spells the paths with '\\', as os.path does there.
        text = text.replace("\\", "/")
        return re.sub(r"built in [\d.]+ s", "built in T s", re.sub(r"pid \d+", "pid N", text))

    python = [sys.executable, "-c"]
    with tempfile.TemporaryDirectory() as work:
        env = {k: v for k, v in os.environ.items() if k not in ("SONDE_URL", "SONDE_HTTP", "SONDE_LOCAL")}
        local = f"sonde-failures-{os.getpid()}"
        # What it is; the configuration; start's status and output; stop's output.
        cases = (
            ("a build that fails", {"build": [*python, "print('compiling'); raise SystemExit(3)"]},
             2, "build failed (exit 3); last lines of .sonde/state/build.log:\ncompiling\n", "not running\n"),
            ("an application that exits", {"build": [*python, "print('compiled')"],
                                            "run": [*python, "print('bye'); raise SystemExit(4)"]},
             1, "built in T s\nstarted pid N\nthe application exited with status 4; last lines of "
                ".sonde/state/app.log:\nbye\n", "not running\n"),
            ("an application that doesn't listen", {"run": [*python, "import time; print('up'); time.sleep(60)"],
                                                    "readyTimeout": 1},
             1, re.compile(rf"started pid N\nnot listening on local socket {local} after 1 s \(does it call "
                           rf"listenFromEnvironment\(\)\?\)\. If it computed another instance key than {KEY}, "
                           r'"executable" may not be the application\'s path; app_info shows the one it uses\. '
                           r"Last lines of \.sonde/state/app\.log:\n(up\n)?"), "stopped pid N\n"),
            ("Sonde's warning that it can't listen",
             {"run": [*python, "import time; print('Sonde: cannot listen on x', flush=True); time.sleep(60)"]},
             1, "started pid N\nthe application is running, but Sonde could not listen:\nSonde: cannot listen on x\n",
             "stopped pid N\n"),
            ("an endpoint that is taken", None,
             1, re.compile(rf"something else is already listening on local socket {local}: .*sonde-widgets-demo"
                           rf"{re.escape(EXE)} \(pid N\), another build, perhaps another checkout's\. Give this "
                           r'checkout another "local" name or "http" port, or use \{instance\} \(see sonde --help\)\.\n'),
             "not running\n"),
        )
        holder = None
        try:
            for what, change, status, out, stopped in cases:
                config = {"run": [*python, "pass"], "local": local}
                if change is None:  # something else listens on the local name
                    holder = subprocess.Popen([program(DEMO), "--local", local], env=dict(env, QT_QPA_PLATFORM="offscreen"),
                                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                    deadline = time.time() + 15
                    while time.time() < deadline and not local_listening(local):
                        time.sleep(0.1)
                else:
                    config.update(change)
                with open(config_file(work), "w") as f:
                    json.dump(config, f)
                expect_sonde(work, env, "start", what=f"start, {what}", status=status, out=out, normalise=normalise)
                expect_sonde(work, env, "stop", what=f"stop, after {what}", out=stopped, normalise=normalise)
        finally:
            subprocess.run([program("sonde"), "stop"], cwd=work, env=env, capture_output=True, timeout=60)
            if holder:
                holder.terminate()
                holder.wait(5)


def check_log_relay():
    """The application's output goes to .sonde/state/app.log through sonde's relay (design
    0128): every line, stdout and stderr in the order written; the relay is a process of its
    own, which a stop leaves to write the application's last lines, and which ignores
    SIGTERM (POSIX), since the application's next write would end it once the relay is
    gone."""
    print("the log's relay")
    python = [sys.executable, "-c"]
    # Writes 500 lines to each of stdout and stderr, in turn, then waits; on SIGTERM, writes
    # a last line and exits. It doesn't listen: start says so after readyTimeout, and leaves
    # it running, as for "an application that doesn't listen" above.
    app = ("import signal, sys, time\n"
           "def bye(*_):\n"
           "    print('last words', flush=True); sys.exit(0)\n"
           "signal.signal(signal.SIGTERM, bye)\n"
           "for i in range(500):\n"
           "    print(f'out {i}', flush=True); print(f'err {i}', file=sys.stderr, flush=True)\n"
           "print('written', flush=True)\n"
           "time.sleep(60)\n")
    with tempfile.TemporaryDirectory() as work:
        env = {k: v for k, v in os.environ.items() if k not in ("SONDE_URL", "SONDE_HTTP", "SONDE_LOCAL")}
        with open(config_file(work), "w") as f:
            json.dump({"run": [*python, app], "local": f"sonde-relay-{os.getpid()}", "readyTimeout": 1}, f)
        state = os.path.join(work, ".sonde", "state")
        log = os.path.join(state, "app.log")

        def pid_in(name):
            with open(os.path.join(state, name), encoding="utf-8") as f:
                return json.load(f)["pid"]

        def alive(pid):
            if os.name == "nt":
                out = subprocess.run(["tasklist", "/FI", f"PID eq {pid}", "/NH"], capture_output=True, text=True).stdout
                return str(pid) in out
            try:
                os.kill(pid, 0)
                return True
            except OSError:
                return False

        def lines():
            with open(log, encoding="utf-8", errors="replace") as f:
                return f.read().splitlines()

        try:
            subprocess.run([program("sonde"), "start"], cwd=work, env=env, capture_output=True, timeout=60)
            app_pid, relay_pid = pid_in("pid"), pid_in("relay.pid")
            check(app_pid != relay_pid and alive(relay_pid),
                  f"the relay is a process of its own (application {app_pid}, relay {relay_pid})")
            deadline = time.time() + 15
            while time.time() < deadline and "written" not in lines():
                time.sleep(0.1)
            expected = [f"{stream} {i}" for i in range(500) for stream in ("out", "err")] + ["written"]
            got = [line for line in lines() if line.startswith(("out ", "err ", "written"))]
            check(got == expected, f"app.log has every line, stdout and stderr in the order written "
                                   f"({len(got)} of {len(expected)}; first difference at "
                                   f"{next((i for i, (a, b) in enumerate(zip(got, expected)) if a != b), min(len(got), len(expected)))})")
            if os.name != "nt":
                os.kill(relay_pid, signal.SIGTERM)
                time.sleep(0.5)
                check(alive(relay_pid), "the relay ignores SIGTERM, as a pkill would send it")
            subprocess.run([program("sonde"), "stop"], cwd=work, env=env, capture_output=True, timeout=60)
            if os.name != "nt":
                # Windows ends the application at once (taskkill /F): it has no last words.
                check(lines()[-1:] == ["last words"],
                      f"the application's last line, written as it was stopped, is in app.log: {lines()[-3:]}")
            check(not alive(relay_pid), "the relay exits once the application has")
        finally:
            subprocess.run([program("sonde"), "stop"], cwd=work, env=env, capture_output=True, timeout=60)


def check_bridge_commands():
    """`sonde bridge`'s arguments and errors, and `--docker` with a stand-in docker (POSIX)."""
    print("sonde bridge's arguments")
    usage = ("usage: sonde bridge [-h] [--hold HOLD] [--answer-after SECONDS]\n"
             "                    [--profile PROFILE] [--docker CONTAINER] [--user USER]\n"
             "                    [--timeout TIMEOUT]\n"
             "                    [socket]\n")
    with tempfile.TemporaryDirectory() as work:
        env = {k: v for k, v in os.environ.items() if k not in ("SONDE_URL", "SONDE_HTTP", "SONDE_LOCAL")}
        with open(config_file(work), "w") as f:
            json.dump({"run": ["app"], "http": 1234}, f)
        expect_sonde(work, env, "bridge", "-h", out=usage + """
positional arguments:
  socket                with --docker: the socket name

options:
  -h, --help            show this help message and exit
  --hold HOLD           passed on to sonde-bridge --hold
  --answer-after SECONDS
                        passed on to sonde-bridge --answer-after
  --profile PROFILE     monitor or observe: list only that profile's tools (design 0081)
  --docker CONTAINER
  --user USER           with --docker: the user the application runs as
  --timeout TIMEOUT     with --docker: seconds to wait for the first container
""")
        expect_sonde(work, env, "bridge", "a", "b", status=2,
                     err=usage + "sonde bridge: error: unrecognized arguments: b\n")
        expect_sonde(work, env, "bridge", "--timeout", "x", status=2,
                     err=usage + "sonde bridge: error: argument --timeout: invalid int value: 'x'\n")
        expect_sonde(work, env, "bridge", what="bridge, without \"local\"", status=3,
                     err='sonde: `sonde bridge` needs "local": the bridge talks to the local socket\n')
        expect_sonde(work, env, "bridge", "--docker", "label=x", what="bridge --docker, without a socket name",
                     status=3, err='sonde: give the socket name, or set "local" in the configuration\n')
        if os.name == "nt":
            return
        # A docker that finds a container by label or image only, lists c1, c2 and c3 as
        # running, says the socket exists in those named in $WITH_SOCKET, and whose
        # `exec -i` exits with 7: the relay tries again until --timeout (design 0051). Its
        # stderr mustn't name --answer-after, which would say the bridge inside is too old to
        # wait for (design 0038): the command it ran is in its log.
        bin_dir = os.path.join(work, "bin")
        os.makedirs(bin_dir)
        log = os.path.join(work, "docker.log")
        with open(os.path.join(bin_dir, "docker"), "w") as f:
            f.write(f"""#!/bin/sh
echo "$@" >> '{log}'
case "$1" in
ps) case "$4" in label=*|ancestor=*) echo abc123 ;; "") echo c1; echo c2; echo c3 ;; esac ;;
exec) if [ "$3" = sh ]; then case " $WITH_SOCKET " in *" $2 "*) exit 0 ;; esac; exit 1; fi
      echo "no such socket" >&2; exit 7 ;;
esac
""")
        os.chmod(os.path.join(bin_dir, "docker"), 0o755)
        docker_env = dict(env, PATH=bin_dir + os.pathsep + env.get("PATH", ""))

        def expect_relay(relay_env, *args, ran=None, **kwargs):
            """sonde with args, as a client that asks initialize and waits: the relay fails,
            and answers it with why (not after 10 s for a first request, nor at once for a
            client whose stdin has ended). With ran, it ran `docker ran` more than once: it
            tried again until --timeout."""
            def answered_why(stdout):
                replies = [json.loads(line) for line in stdout.splitlines() if line.startswith("{")]
                return any(r.get("id") == 1 and "error" in r for r in replies)
            before = os.path.getsize(log) if os.path.exists(log) else 0
            result = expect_sonde(work, relay_env, *args, request=initialize("smoke"), out=answered_why, **kwargs)
            if ran is not None:
                with open(log) as f:
                    f.seek(before)
                    tries = f.read().splitlines().count(ran)
                check(tries > 1, f"and ran `docker {ran}` {tries} times")
            return result
        inside = "sonde-bridge --reconnect --hold 15 --answer-after 3600 sock"
        gave_up = re.compile(r"(?s).*sonde-bridge: cannot connect to sock in container abc123: .*")
        expect_relay(docker_env, "bridge", "--docker", "label=app=1", "sock", "--user", "me",
                     "--timeout", "1", what="bridge --docker, found by label: runs docker exec until --timeout",
                     status=1, err=gave_up, ran="exec -i --user me abc123 " + inside)
        # The same, with --docker as an option before the command, as `sonde view` passes it
        # on to sonde-viewer.
        expect_relay(docker_env, "--docker", "label=app=1", "sock", "--user", "me", "bridge",
                     "--timeout", "1", what="--docker before bridge: the same container and user",
                     status=1, err=gave_up, ran="exec -i --user me abc123 " + inside)
        if os.path.isfile(os.path.join(BUILD, "sonde-viewer") + EXE):
            expect_relay(dict(docker_env, QT_QPA_PLATFORM="offscreen"), "view", "--docker",
                         "label=app=1", "sock", "--user", "me", "--timeout", "1",
                         what="view --docker: the container, not the project", status=1,
                         err=gave_up, ran="exec -i --user me abc123 " + inside)
        expect_relay(docker_env, "bridge", "--docker", "nope", "sock", "--timeout", "1",
                     what="bridge --docker, with no such container", status=1,
                     err="sonde-bridge: waiting for a container matching 'nope' (none is running)\n"
                         "sonde-bridge: cannot connect to a container matching 'nope': none is running\n")
        expect_relay(dict(docker_env, WITH_SOCKET="c2"), "bridge", "--docker", "auto", "sock",
                     "--timeout", "1", what="bridge --docker auto: the one container with the socket",
                     status=1, err=re.compile(r"(?s).*sonde-bridge: cannot connect to sock in container c2: .*"),
                     ran="exec -i c2 " + inside)
        expect_relay(dict(docker_env, WITH_SOCKET="c1 c3"), "bridge", "--docker", "auto", "sock",
                     what="bridge --docker auto, with the socket in two containers", status=1,
                     err="sonde-bridge: cannot connect to a container with the socket 'sock': 2 running "
                         "containers have the socket 'sock' (c1, c3); name one, or give a filter such "
                         "as ancestor=IMAGE or label=KEY=VALUE\n")
        with open(log) as f:
            calls = f.read().splitlines()
        check("ps -q --filter name=^/nope$" in calls and "ps -q --filter id=nope" in calls,
              f"and asks docker by name, id and label: {sorted(set(calls))}")
        expect_sonde(work, dict(env, PATH=os.path.join(work, "nothing")), "bridge", "--docker", "x", "sock",
                     what="bridge --docker, without docker", status=1, err="sonde: docker is not on PATH\n")


def run_example_configs():
    """The examples' .sonde/config.json name a program the build made, on every platform."""
    print("the examples' sonde configurations")
    if os.path.normcase(os.path.abspath(BUILD)) != os.path.normcase(os.path.join(ROOT, "build")):
        print(f"  skipped: they name ../../build, and this build is {BUILD}")
        return
    examples = os.path.join(ROOT, "examples")
    for name in sorted(os.listdir(examples)):
        path = os.path.join(examples, name, ".sonde", "config.json")
        if not os.path.isfile(path):
            continue
        with open(path, encoding="utf-8") as f:
            run = json.load(f)["run"][0]
        program_path = os.path.normpath(os.path.join(examples, name, run))
        if not os.path.isdir(os.path.dirname(program_path)):
            print(f"  skipped: {name} isn't built here")
            continue
        found = os.path.isfile(program_path) or (EXE and os.path.isfile(program_path + EXE))
        check(found, f"{name}: \"run\" names {run}, which the build made")
