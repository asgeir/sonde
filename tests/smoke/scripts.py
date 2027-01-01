"""Repro scripts (design 0035): `sonde run`, its exit statuses and `--bisect`, `sonde types`,
exit status 4 from `sonde TOOL`, and the repro-scripts example on acme-orders."""

import json
import os
import re
import shutil
import subprocess
import tempfile
import time

from mcptest import EXE, ROOT, check
from smoke.common import BUILD, PORT, config_file, expect_sonde, program, sonde


def scripting_built(work, env):
    """Whether this sonde has `sonde run` (SONDE_BUILD_SCRIPTING)."""
    _, out, _ = sonde(work, env, "--help")
    return "sonde run" in out


def run_script(work, env, text, *args, name="script.js"):
    """Writes text to name in work and runs it with sonde run and args; returns (status,
    stdout, stderr)."""
    with open(os.path.join(work, name), "w", encoding="utf-8") as f:
        f.write(text)
    return sonde(work, env, "run", *args)


def check_scripts(work, env):
    """`sonde run` on the running widgets demo, and `sonde types`."""
    if not scripting_built(work, env):
        print("  (sonde run not built: SONDE_BUILD_SCRIPTING is OFF)")
        return

    status, out, err = run_script(work, env, """
const info = app_info();
check(typeof info.text === "string" && info.text.includes("sonde-widgets-demo"), "app_info");
input_text({ object: "#nameEdit", text: "Ada" });
input_click({ object: "#greetButton" });
check(event_wait({ contains: "Greeted", sinceSequence: 0, timeoutMs: 5000 }), "greeted");
const label = state_wait({ object: "#greetingLabel", property: "text", contains: "Ada", timeoutMs: 5000 });
check(label.met && label.value.includes("Ada"), "the label");
let caught = false;
try { object_inspect({ object: "#noSuchObject" }); } catch (e) { caught = e instanceof ToolError; }
check(caught, "a tool error is a ToolError");
const rows = object_invoke({ object: "QStandardItemModel", method: "rowCount" });
check(rows.value === 3, "a method's value as data (design 0180)");
const my_own = (x) => x + 1;
check(my_own(1) === 2, "a script's own name with an underscore");
check(args.join(",") === "a,b", "args");
log("done", { n: 1 });
""", "script.js", "a", "b")
    check(status == 0 and 'done {"n":1}' in err,
          f"sonde run: tools as functions, results, ToolError, args, log (status {status}): {err.strip()[-600:]}")

    failing = 'check(event_wait({ contains: "never logged", timeoutMs: 100 }), "the event");\n'
    status, _, err = run_script(work, env, failing, "fail.js", name="fail.js")
    check(status == 4 and "check failed: the event: Timed out" in err and "(fail.js:1:" in err,
          f"a failed check exits with 4, saying what and where (status {status}): {err.strip()}")
    status, _, _ = run_script(work, env, failing, "--bisect", "fail.js", name="fail.js")
    check(status == 1, f"--bisect: a failed check is bad, 1 (status {status})")

    status, _, err = run_script(work, env, 'try { check(false, "kept"); } catch (e) { }\n', "keep.js",
                                name="keep.js")
    check(status == 4, f"a failed check can't be caught (status {status}): {err.strip()}")

    status, _, err = run_script(work, env, 'object_inspect({ object: "#noSuchObject" });\n', "throw.js",
                                name="throw.js")
    check(status == 1 and "ToolError: object_inspect: No object matches" in err and "<sonde>" not in err,
          f"an uncaught tool error exits with 1, without the prelude's frames (status {status}): {err.strip()}")
    status, _, _ = run_script(work, env, 'object_inspect({ object: "#noSuchObject" });\n', "--bisect",
                              "throw.js", name="throw.js")
    check(status == 125, f"--bisect: a script that couldn't do its steps is skipped, 125 (status {status})")
    status, _, _ = sonde(work, env, "run", "--bisect", "no-such-script.js")
    check(status == 125, f"--bisect: a script that can't be read is skipped, 125 (status {status})")

    # Unbounded recursion is a RangeError the script can catch, not a crash: on Windows only
    # if sonde.exe's main thread has more stack than QuickJS's 1 MB limit (design 0115).
    status, _, err = run_script(work, env, """
function deeper(n) { return deeper(n + 1) + 1; }
let caught = "";
try { deeper(0); } catch (e) { caught = e.name; }
check(caught === "RangeError", "caught " + caught);
""", "deep.js", name="deep.js")
    check(status == 0, f"deep recursion is a RangeError, not a crash (status {status}): {err.strip()[-300:]}")

    # Keys a script holds down and doesn't let go of are let go at its end (design 0163).
    status, _, err = run_script(work, env, """
const held = input_keys({ keys: "Shift+W", hold: true });
check(held.text.includes("Keys still held: Shift, W"), "held");
""", "hold.js", name="hold.js")
    _, out, _ = sonde(work, env, "window_list")
    check(status == 0 and '"held"' not in out,
          f"sonde run lets go of the keys a script held (status {status}): {err.strip()[-300:]} {out[-300:]}")

    status, out, err = sonde(work, env, "state_wait",
                             '{"object": "#greetingLabel", "property": "text", "equals": "never", "timeoutMs": 0}')
    check(status == 4 and "Timed out" in out, f"sonde TOOL exits with 4 when a condition wasn't met (status {status})")

    # sonde settle (design 0179): with no input from elsewhere, still after its settle time.
    status, out, err = sonde(work, env, "settle", "--ms", "50")
    check(status == 0 and out.startswith("No input arrived; still after") and '"met"' not in out,
          f"sonde settle waits for the application to be still (status {status}): {out.strip()} {err.strip()}")

    # sonde record (design 0035, phase 2): with nobody at the keyboard, Enter at once gives an
    # empty recording, written as a script sonde run runs.
    p = subprocess.run([program("sonde"), "record", "--no-restart", "recorded.js"], cwd=os.path.realpath(work),
                       env=env, input="\n", capture_output=True, text=True, timeout=60)
    path = os.path.join(work, "recorded.js")
    written = open(path, encoding="utf-8").read() if os.path.exists(path) else ""
    check(p.returncode == 0 and "wrote recorded.js: 0 steps" in p.stdout and written.startswith("// Recorded by")
          and "start();" not in written and "// TODO" in written,
          f"sonde record writes a script (status {p.returncode}): {p.stdout} {p.stderr} {written[:200]}")
    status, _, err = sonde(work, env, "run", "recorded.js")
    check(status == 0, f"sonde run runs what sonde record wrote (status {status}): {err.strip()}")

    status, out, _ = sonde(work, env, "types")
    check(status == 0 and "declare function window_resize(args?: WindowResizeArgs): SondeResult;" in out
          and "declare function check<T>" in out and "interface InputClickArgs {" in out
          and '    button?: "left" | "right" | "middle" | "back" | "forward";' in out,
          f"sonde types declares the tools and helpers: {out[:300]}")

    # Last, as it ends with the application stopped: a script that restarts twice. Each restart
    # starts a new copy, which answers; the second once reused the first's QProcess, which
    # hadn't noticed that copy was stopped. The script stops what it started, so start it again
    # for the checks after this one.
    status, out, err = run_script(work, env, """
restart();
check(app_info().text.includes("sonde-widgets-demo"), "after the first restart");
restart();
check(app_info().text.includes("sonde-widgets-demo"), "after the second restart");
""", "restart.js", name="restart.js")
    started = re.findall(r"^started pid (\d+)$", out, re.M)
    check(status == 0 and len(started) == 2 and started[0] != started[1],
          f"a script's restart() twice starts two copies (status {status}): {out.strip()[-400:]} {err.strip()[-400:]}")
    # Design 0175: a script gives the application arguments, and may skip the build.
    status, out, err = run_script(work, env, """
start({ args: ["--local", "a b"], build: false });
check(JSON.stringify(app_info().arguments.slice(1)) === '["--local","a b"]', "its arguments");
""", "startargs.js", name="startargs.js")
    check(status == 0 and re.search(r"^started pid \d+: \S+ --local 'a b'$", out, re.M),
          f"a script's start({{ args, build }}) (status {status}): {out.strip()[-400:]} {err.strip()[-400:]}")
    status, out, err = run_script(work, env, "start({ arg: [] });", "startwrong.js", name="startwrong.js")
    check(status == 3 and "start() takes args and build, not 'arg'" in err,
          f"start() with a wrong option is a usage error (status {status}): {err.strip()[-400:]}")
    status, out, _ = sonde(work, env, "start", "--no-build")
    check(status == 0 and "ready:" in out, f"start again after the script (status {status}): {out.strip()[-300:]}")


def run_repro_example():
    """The repro-scripts example: repro.js finds acme-orders' bug (exit 4), starts and stops
    the application itself, and make-history.sh makes the history to bisect."""
    print("the repro-scripts example")
    example = os.path.join(ROOT, "examples", "repro-scripts")
    env = dict(os.environ)
    for name in ("SONDE_HTTP", "SONDE_LOCAL", "SONDE_URL"):
        env.pop(name, None)
    with tempfile.TemporaryDirectory() as work:
        if not scripting_built(work, env):
            print("  (sonde run not built)")
            return
        os.makedirs(os.path.join(work, ".sonde"))
        with open(config_file(work), "w") as f:
            json.dump({"run": [program("examples/acme-orders/acme-orders")],
                       "env": {"QT_QPA_PLATFORM": "offscreen"},
                       "local": f"repro-{os.getpid()}", "http": PORT + 7}, f)
        shutil.copy(os.path.join(example, "repro.js"), work)
        # The example's declarations are acme-orders' tools, as `sonde types` writes them now.
        sonde(work, env, "start", timeout=120)
        _, declared, _ = sonde(work, env, "types")
        sonde(work, env, "stop")
        with open(os.path.join(example, "sonde.d.ts"), encoding="utf-8") as f:
            kept = f.read()
        check(declared == kept, "examples/repro-scripts/sonde.d.ts is what `sonde types` writes for acme-orders "
              "(run it again there)" + ("" if declared == kept else f": {len(declared)} vs {len(kept)} characters"))
        status, out, err = sonde(work, env, "run", "repro.js", timeout=120)
        check(status == 4 and "check failed: clicking Place order places the order" in err
              and re.search(r"\(repro\.js:\d+:\d+\)", err) and "ready:" in out,
              f"repro.js finds acme-orders' bug: exit status 4 (status {status}): {out.strip()} {err.strip()}")
        expect_sonde(work, env, "status", what="the script stopped the application it started",
                     out=lambda t: t.startswith("not running"))

        # stress.js: the same flow many times holds; random actions from seed 4 run into
        # acme-orders' bug at action 9, and say how to replay it.
        shutil.copy(os.path.join(example, "stress.js"), work)
        status, out, err = sonde(work, env, "run", "stress.js", "repeat", "30", timeout=120)
        check(status == 0 and "fastest round:" in err,
              f"stress.js repeat: 30 orders, no freeze, warning or slowdown (status {status}): {err.strip()}")
        status, out, err = sonde(work, env, "run", "stress.js", "monkey", "40", "4", timeout=120)
        check(status == 4 and "action 9 of seed 4: input_click on Place order places the order" in err
              and "To replay: sonde run stress.js monkey 9 4" in err,
              f"stress.js monkey from seed 4 finds the bug at action 9 (status {status}): {err.strip()}")

        # Closing the application ends a recording, and the script is still written: sonde
        # record fetches the steps as it goes (design 0035, phase 2).
        record = subprocess.Popen([program("sonde"), "record", "closed.js"], cwd=os.path.realpath(work), env=env,
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        said = ""
        try:
            deadline = time.time() + 120
            while time.time() < deadline and "Recording." not in said:
                line = record.stdout.readline()
                if not line:
                    break
                said += line
            sonde(work, env, "stop")
            out, _ = record.communicate(timeout=30)
            said += out
        finally:
            if record.poll() is None:
                record.kill()
        path = os.path.join(work, "closed.js")
        written = open(path, encoding="utf-8").read() if os.path.exists(path) else ""
        check(record.returncode == 0 and "The application closed" in said and written.startswith("// Recorded by")
              and "start();" in written,
              f"closing the application ends a recording, and it is written (status {record.returncode}): {said}")

    if os.name == "nt" or not shutil.which("git") or not shutil.which("sh"):
        return
    with tempfile.TemporaryDirectory() as work:
        history = os.path.join(work, "history")
        p = subprocess.run(["sh", os.path.join(example, "make-history.sh"), history],
                           capture_output=True, text=True, timeout=60)
        lines = p.stdout.splitlines()
        check(p.returncode == 0 and len(lines) == 8 and lines[0].startswith("51bf6ec Show the total in bold")
              and lines[4].startswith("68345ef Add coupons"),
              f"make-history.sh makes the same seven commits everywhere: {p.stdout} {p.stderr}")
        p = subprocess.run(["sh", os.path.join(example, "make-history.sh"), history],
                           capture_output=True, text=True, timeout=60)
        check(p.returncode != 0 and "is a git repository already" in p.stderr,
              "make-history.sh won't write into a repository")


def run_tour():
    """The tour (design 0064): tour.js makes every chapter's calls against the tour's
    application, and checks what each chapter of TOUR.md tells the agent to point out."""
    print("the tour")
    example = os.path.join(ROOT, "examples", "tour")
    built = os.path.join(BUILD, "examples", "tour", "sonde-tour") + EXE
    env = dict(os.environ)
    for name in ("SONDE_HTTP", "SONDE_LOCAL", "SONDE_URL"):
        env.pop(name, None)
    with tempfile.TemporaryDirectory() as work:
        if not os.path.isfile(built):
            print("  (sonde-tour not built: no Qt Quick Widgets)")
            return
        if not scripting_built(work, env):
            print("  (sonde run not built)")
            return
        os.makedirs(os.path.join(work, ".sonde"))
        with open(config_file(work), "w") as f:
            # The worker at 30 ms an item, not 300, and the Tour menu's freeze of 1.5 s, not
            # 10: chapter 9 waits for both to finish.
            json.dump({"run": [program("examples/tour/sonde-tour"), "--pace", "30",
                               "--freeze", "1500"],
                       "env": {"QT_QPA_PLATFORM": "offscreen"},
                       "local": f"tour-{os.getpid()}", "http": PORT + 13}, f)
        shutil.copy(os.path.join(example, "tour.js"), work)
        status, out, err = sonde(work, env, "run", "tour.js", timeout=180)
        check(status == 0 and "ready:" in out,
              f"tour.js: every chapter of the tour holds (status {status}): {out.strip()} {err.strip()}")
        expect_sonde(work, env, "status", what="tour.js stopped the application it started",
                     out=lambda t: t.startswith("not running"))
