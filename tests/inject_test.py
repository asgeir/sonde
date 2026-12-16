#!/usr/bin/env python3
"""Sonde injected into applications that don't embed it (design 0117).

Usage: inject_test.py BUILD_DIR PLAIN_WIDGETS PLAIN_QUICK WIDGETS_DEMO

Starts each application with libsonde-inject in the loader's variable, and checks through
Sonde's own tools that it works: the integrations the process has, app_info's "injected",
input, QML binding inspection, that the application's children would start without it, that
it steps aside in an application that embeds Sonde, and `sonde start` with "inject".
"""

import os
import json
import shutil
import socket
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mcptest import HttpClient, check, initialize, report, wait_for_port  # noqa: E402

LOADER = "DYLD_INSERT_LIBRARIES" if sys.platform == "darwin" else "LD_PRELOAD"
SUFFIX = ".dylib" if sys.platform == "darwin" else ".so"


def free_port():
    """A port nothing listens on now."""
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def start(program, port, extra=None):
    """Starts program with Sonde injected, listening on port; (process, client)."""
    env = dict(os.environ, QT_QPA_PLATFORM="offscreen", SONDE_HTTP=str(port))
    env[LOADER] = os.path.join(BUILD, "libsonde-inject" + SUFFIX)
    env.update(extra or {})
    proc = subprocess.Popen([program], env=env, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True)
    wait_for_port(port, proc)
    client = HttpClient(port)
    client.request("initialize", initialize("inject")["params"])
    client.notify("notifications/initialized")
    return proc, client


def stop(proc):
    """Ends proc; its output."""
    proc.terminate()
    try:
        out, _ = proc.communicate(timeout=10)
    except subprocess.TimeoutExpired:
        proc.kill()
        out, _ = proc.communicate()
    return out


def structured(client, tool, **arguments):
    """A tool's structured result."""
    result, text = client.call(tool, **arguments)
    check(not result.get("isError"), f"{tool} answers: {text[:200]}")
    return result.get("structuredContent", {})


def text(client, tool, **arguments):
    """A tool's text answer, checked to be no error."""
    result, answer = client.call(tool, **arguments)
    check(not result.get("isError"), f"{tool} answers: {answer[:120]!r}")
    return answer


def widgets(program):
    """A widgets application: its button clicked through Sonde, and its environment."""
    proc, client = start(program, free_port())
    try:
        info = structured(client, "app_info")
        check(info.get("injected") is True, "widgets: app_info says injected")
        button = text(client, "object_inspect", object="counter")
        check("clicks (dynamic) = 0" in button, "widgets: the button has no clicks yet")
        check(f'{LOADER} (dynamic) = ""' in button,
              f"widgets: {LOADER} is gone for the application's children")
        check('SONDE_HTTP (dynamic) = ""' in button,
              "widgets: SONDE_HTTP is gone for the application's children")
        text(client, "input_click", object="counter")
        check("clicks (dynamic) = 1" in text(client, "object_inspect", object="counter"),
              "widgets: input_click clicked the application's own button")
    finally:
        out = stop(proc)
    check("Sonde injected: listening (widgets)" in out,
          f"widgets: it says so on stderr ({out.strip()[:200]!r})")


def space_in_path(program):
    """macOS: the library in a folder whose path has a space, which DYLD_INSERT_LIBRARIES
    can hold, is still removed whole from what the application's children get (the 1.17.0
    review: it was split at the space, leaving half a path behind)."""
    if sys.platform != "darwin":
        return
    folder = tempfile.mkdtemp(prefix="sonde inject ")
    try:
        for name in os.listdir(BUILD):
            if name.startswith("libsonde-inject") and name.endswith(SUFFIX):
                shutil.copy2(os.path.join(BUILD, name), folder)
        proc, client = start(program, free_port(),
                             {LOADER: os.path.join(folder, "libsonde-inject" + SUFFIX)})
        try:
            button = text(client, "object_inspect", object="counter")
            check(f'{LOADER} (dynamic) = ""' in button,
                  f"space in path: {LOADER} is gone whole ({button[:300]!r})")
        finally:
            stop(proc)
    finally:
        shutil.rmtree(folder, ignore_errors=True)


def quick(program):
    """A Qt Quick application whose engine main() creates: qml_binding sees its bindings."""
    proc, client = start(program, free_port())
    try:
        info = structured(client, "app_info")
        check(info.get("injected") is True, "quick: app_info says injected")
        binding = text(client, "qml_binding", object="main", property="doubled")
        check('"bound":true' in binding.replace(" ", ""),
              f"quick: qml_binding sees doubled's binding ({binding[:200]!r})")
    finally:
        out = stop(proc)
    check("Sonde injected: listening (quick)" in out,
          f"quick: it says so on stderr ({out.strip()[:200]!r})")


def not_asked(program):
    """Without SONDE_LOCAL or SONDE_HTTP, nothing listens, and it says why."""
    env = dict(os.environ, QT_QPA_PLATFORM="offscreen")
    env[LOADER] = os.path.join(BUILD, "libsonde-inject" + SUFFIX)
    env.pop("SONDE_HTTP", None)
    env.pop("SONDE_LOCAL", None)
    proc = subprocess.Popen([program], env=env, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True)
    time.sleep(1)
    out = stop(proc)
    check("not started: set SONDE_LOCAL or SONDE_HTTP" in out,
          f"without a variable it starts nothing, and says why ({out.strip()[:200]!r})")


def embedded(program):
    """An application that embeds Sonde: the injected library steps aside, and the
    application's own server listens where the variables say."""
    proc, client = start(program, free_port())
    try:
        info = structured(client, "app_info")
        check("injected" not in info, "embedded: the application's own server answers")
    finally:
        out = stop(proc)
    check("Sonde injected: not started: this application embeds Sonde" in out,
          f"embedded: the injected library steps aside, and says so ({out.strip()[:300]!r})")


def sonde(work, *args):
    """Runs build/sonde in the project at work: (exit status, output)."""
    done = subprocess.run([os.path.join(BUILD, "sonde"), *args], cwd=work, text=True,
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
    return done.returncode, done.stdout


def sonde_start(program):
    """sonde start with "inject": true, in a project whose application has no Sonde."""
    work = tempfile.mkdtemp(prefix="sonde-inject-")
    try:
        os.mkdir(os.path.join(work, ".sonde"))
        config = {"run": [program], "local": f"sonde-inject-{os.getpid()}", "inject": True,
                  "env": {"QT_QPA_PLATFORM": "offscreen"}}
        with open(os.path.join(work, ".sonde", "config.json"), "w") as f:
            json.dump(config, f)
        status, out = sonde(work, "start")
        check(status == 0, f"sonde start: it starts ({out.strip()!r})")
        try:
            status, out = sonde(work, "status")
            check("Sonde injected" in out, f"sonde status: it says so ({out.strip()!r})")
            status, out = sonde(work, "call", "app_info")
            check('"injected": true' in out, "sonde call app_info: the injected server answers")
        finally:
            sonde(work, "stop")
        config["inject"] = 3
        with open(os.path.join(work, ".sonde", "config.json"), "w") as f:
            json.dump(config, f)
        status, out = sonde(work, "start")
        check(status != 0 and '"inject" must be true, false or the path' in out,
              f"sonde start: a wrong \"inject\" is refused ({out.strip()!r})")
        config["inject"] = ""
        with open(os.path.join(work, ".sonde", "config.json"), "w") as f:
            json.dump(config, f)
        status, out = sonde(work, "start")
        check(status != 0 and '"inject" must be true, false or the path' in out,
              f"sonde start: an empty \"inject\" is refused ({out.strip()!r})")
        config["inject"] = "/no/such:path/libsonde-inject" + SUFFIX
        with open(os.path.join(work, ".sonde", "config.json"), "w") as f:
            json.dump(config, f)
        status, out = sonde(work, "start")
        check(status != 0 and "which splits paths at ':'" in out,
              f"sonde start: a path the loader can't name is refused ({out.strip()!r})")
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    BUILD = os.path.abspath(sys.argv[1])
    widgets(sys.argv[2])
    space_in_path(sys.argv[2])
    quick(sys.argv[3])
    not_asked(sys.argv[2])
    embedded(sys.argv[4])
    sonde_start(sys.argv[2])
    sys.exit(report())
