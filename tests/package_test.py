#!/usr/bin/env python3
"""Installs Sonde and checks an application can use it through find_package (design 0025).

    python3 tests/package_test.py <build-dir> [<build-dir> ...]

Each build directory (already built) is installed into the same prefix: give a Debug and
a Release build to check that both configurations can share one, as on Windows. Then:

  * the prefix is moved, to check the install is relocatable
  * tests/package is configured and built against it, once per configuration installed,
    with find_package(Sonde <major.minor> REQUIRED COMPONENTS Widgets Quick)
  * the application runs, and the installed sonde-bridge reaches it: app_info answers, and
    ui_template_list has Sonde::Quick's compiled-in instruments (design 0034)
  * the installed sonde (a program, design 0030) runs, knows its version, and computes the
    same instance key as the application
  * an application with no Qt builds against Sonde::Embedded (design 0068), without Qt's
    CMake package when Sonde is static, and `sonde marks` reads its mark
  * a component that doesn't exist, a newer version and another major version are refused;
    an older minor version is found
  * Sonde configures inside an application with its own docs and clang-tidy targets, stops
    with a message for add_subdirectory(sonde), and checks an installed QuickJS's version

Uses only the standard library.
"""

import json
import os
import re
import subprocess
import sys
import tempfile
import time

import mcptest
from mcptest import EXE, ROOT, check, initialize, line_reader


def run(command, **kwargs):
    """Runs command; returns (status, output)."""
    result = subprocess.run(command, capture_output=True, text=True, **kwargs)
    return result.returncode, result.stdout + result.stderr


def cache_value(build, name):
    """A variable's value from build's CMakeCache.txt, or ""."""
    with open(os.path.join(build, "CMakeCache.txt"), encoding="utf-8") as f:
        for line in f:
            if line.startswith(name + ":"):
                return line.split("=", 1)[1].strip()
    return ""


def project_version():
    with open(os.path.join(ROOT, "CMakeLists.txt"), encoding="utf-8") as f:
        m = re.search(r"project\(Sonde\s+VERSION\s+(\d+)\.(\d+)\.(\d+)", f.read())
    return int(m.group(1)), int(m.group(2))



def app_info_through_bridge(bridge, name):
    """(app_info's structured result or None, ui_template_list's or None, what the bridge
    wrote to stderr and the errors it answered), asked through sonde-bridge on local socket
    name, which the application, just started, may not listen on yet."""
    # The requests go in at once, before the application listens. Without --answer-after the
    # bridge waits only 2 s for it before answering initialize itself and refusing the tool
    # calls (design 0038), and a first start of the installed Debug DLLs on Windows can take
    # longer: give the application the same 20 s as --wait-timeout.
    proc = subprocess.Popen([bridge, "--wait", "--wait-timeout", "20", "--answer-after", "20", name],
                            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    info = None
    templates = None
    errors = []
    try:
        for message in (initialize("package-test"),
                        {"jsonrpc": "2.0", "method": "notifications/initialized"},
                        {"jsonrpc": "2.0", "id": 2, "method": "tools/call",
                         "params": {"name": "app_info", "arguments": {}}},
                        {"jsonrpc": "2.0", "id": 3, "method": "tools/call",
                         "params": {"name": "ui_template_list", "arguments": {}}}):
            proc.stdin.write(json.dumps(message) + "\n")
        proc.stdin.flush()
        next_line = line_reader(proc.stdout)
        deadline = time.time() + 30
        while time.time() < deadline:
            line = next_line(deadline - time.time())
            if not line:
                break
            reply = json.loads(line)
            if "error" in reply:
                errors.append(reply["error"].get("message", ""))
            if reply.get("id") == 2:
                info = reply.get("result", {}).get("structuredContent")
            elif reply.get("id") == 3:
                templates = reply.get("result", {}).get("structuredContent")
                break
    except BrokenPipeError:
        pass  # the bridge exited: its stderr says why
    finally:
        try:
            proc.stdin.close()
        except BrokenPipeError:
            pass
        proc.terminate()
        try:
            _, err = proc.communicate(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()
            _, err = proc.communicate()
    return info, templates, "\n".join([(err or "").strip(), *errors]).strip()


def refused(prefix, qt_dir, find_args):
    """Whether find_package(Sonde <find_args>) fails, and its output. The project enables C++:
    a package that is found finds Qt's, which needs a language."""
    with tempfile.TemporaryDirectory() as src:
        with open(os.path.join(src, "CMakeLists.txt"), "w", encoding="utf-8") as f:
            f.write("cmake_minimum_required(VERSION 3.24)\nproject(refused LANGUAGES CXX)\n"
                    f"find_package(Sonde {find_args})\n")
        status, out = run(["cmake", "-S", src, "-B", os.path.join(src, "build"),
                           f"-DCMAKE_PREFIX_PATH={prefix}", f"-DQt6_DIR={qt_dir}"])
    return status != 0, out


def configure_checks(work, qt_dir):
    """Sonde configured as part of an application (add_subdirectory), and against an installed
    QuickJS: what must work, and what must stop with a message that says what to do. Only
    configured, not built."""

    def configure(name, lists, *args):
        src = os.path.join(work, name)
        os.makedirs(src)
        with open(os.path.join(src, "CMakeLists.txt"), "w", encoding="utf-8") as f:
            f.write(lists)
        status, out = run(["cmake", "-S", src, "-B", os.path.join(src, "build"), "-G", "Ninja",
                           f"-DQt6_DIR={qt_dir}", *args])
        # CMake wraps a message to fit, wherever the paths in it put the breaks.
        return status, " ".join(out.split())

    root = ROOT.replace("\\", "/")
    head = "cmake_minimum_required(VERSION 3.24)\nproject(app LANGUAGES CXX)\n"
    # Scripting off: QuickJS would be fetched, and isn't what these check.
    off = "set(SONDE_BUILD_SCRIPTING OFF CACHE BOOL \"\")\n"
    status, out = configure("subproject", head + off
                            + "add_custom_target(docs)\nadd_custom_target(clang-tidy)\n"
                            + f'add_subdirectory("{root}" third_party/sonde)\n')
    check(status == 0, "Sonde configures inside an application that has its own docs and clang-tidy "
          "targets" + ("" if status == 0 else f": {out[-2000:]}"))
    status, out = configure("clash", head + off + f'add_subdirectory("{root}" sonde)\n')
    stopped = status != 0 and "where the sonde program goes" in out
    check(stopped, "add_subdirectory with the build directory sonde stops, and says why"
          + ("" if stopped else ": it configured" if status == 0 else f": {out[-2000:]}"))

    # A stand-in for an installed QuickJS: its package, and the header that has its version.
    def fake_quickjs(name, major, minor):
        prefix = os.path.join(work, name)
        package = os.path.join(prefix, "lib", "cmake", "qjs")
        include = os.path.join(prefix, "include")
        os.makedirs(package)
        os.makedirs(include)
        with open(os.path.join(include, "quickjs.h"), "w", encoding="utf-8") as f:
            f.write(f"#define QJS_VERSION_MAJOR {major}\n#define QJS_VERSION_MINOR {minor}\n")
        with open(os.path.join(package, "qjsConfig.cmake"), "w", encoding="utf-8") as f:
            f.write("add_library(qjs INTERFACE IMPORTED)\n"
                    f'set_target_properties(qjs PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "{include.replace(chr(92), "/")}")\n')
        return prefix

    with open(os.path.join(ROOT, "cmake", "SondeQuickJS.cmake"), encoding="utf-8") as f:
        major, minor = map(int, re.search(r"SONDE_QUICKJS_VERSION (\d+)\.(\d+)", f.read()).groups())
    lists = head + f'add_subdirectory("{root}" third_party/sonde)\n'
    status, out = configure("quickjs-other", lists,
                            f"-DCMAKE_PREFIX_PATH={fake_quickjs('qjs-other', major, minor + 1)}")
    check(status != 0 and f"needs QuickJS {major}.{minor}" in out and f"is {major}.{minor + 1}" in out,
          "an installed QuickJS of another minor version is refused, and named"
          + ("" if status != 0 else ": it configured"))
    status, out = configure("quickjs-same", lists,
                            f"-DCMAKE_PREFIX_PATH={fake_quickjs('qjs-same', major, minor)}")
    check(status == 0, "an installed QuickJS of the pinned version is used"
          + ("" if status == 0 else f": {out[-2000:]}"))


def main():
    builds = [os.path.abspath(b) for b in sys.argv[1:]] or [os.path.join(ROOT, "build")]
    major, minor = project_version()
    qt_dir = cache_value(builds[0], "Qt6_DIR")
    configs = [cache_value(b, "CMAKE_BUILD_TYPE") or "Debug" for b in builds]

    with tempfile.TemporaryDirectory() as work:
        print("install")
        installed = os.path.join(work, "installed")
        for build in builds:
            status, out = run(["cmake", "--install", build, "--prefix", installed])
            check(status == 0, f"cmake --install {os.path.relpath(build, ROOT)}" + ("" if status == 0 else f": {out}"))
        prefix = os.path.join(work, "moved")
        os.rename(installed, prefix)  # an install must work wherever it ends up
        bindir = os.path.join(prefix, "bin")
        sonde = os.path.join(bindir, "sonde" + EXE)
        check(os.path.isfile(sonde) and os.access(sonde, os.X_OK), "the sonde program is installed in bin/")
        check(os.path.isfile(os.path.join(prefix, "include", "sonde", "server.h"))
              and not any(f.endswith("_p.h") for f in os.listdir(os.path.join(prefix, "include", "sonde"))),
              "public headers installed, private ones not")
        check(os.path.isfile(os.path.join(prefix, "share", "sonde", "templates", "skills", "sonde",
                                          "SKILL.md")),
              "the sonde skill is installed in share/sonde/templates/skills/ (design 0088)")
        check(os.path.isfile(os.path.join(prefix, "share", "sonde", "templates", "skills", "sonde",
                                          "references", "driving.md")),
              "the sonde skill's reference files are installed beside it (design 0123)")
        if mcptest.failures():
            return 1

        print("find_package")
        consumers = {}
        for config in dict.fromkeys(configs):
            out_dir = os.path.join(work, f"consumer-{config}")
            status, out = run(["cmake", "-S", os.path.join(ROOT, "tests", "package"), "-B", out_dir, "-G", "Ninja",
                               f"-DCMAKE_BUILD_TYPE={config}", f"-DCMAKE_PREFIX_PATH={prefix}",
                               f"-DQt6_DIR={qt_dir}", f"-DSONDE_EXPECTED_VERSION={major}.{minor}"])
            check(status == 0, f"configure ({config})" + ("" if status == 0 else f": {out[-3000:]}"))
            if status != 0:
                continue
            status, out = run(["cmake", "--build", out_dir])
            check(status == 0, f"build and link ({config})" + ("" if status == 0 else f": {out[-3000:]}"))
            if status == 0:
                consumers[config] = os.path.join(out_dir, "package-consumer" + EXE)
        if not consumers:
            return 1

        print("run")
        consumer = next(iter(consumers.values()))
        name = f"sonde-package-{os.getpid()}"
        # Shared libraries on Windows are found on PATH: the install's bin/.
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen", SONDE_LOCAL=name,
                   PATH=bindir + os.pathsep + os.environ.get("PATH", ""))
        env.pop("SONDE_HTTP", None)
        app_log = open(os.path.join(work, "package-consumer.log"), "w+", encoding="utf-8", errors="replace")
        app = subprocess.Popen([consumer], env=env, stdout=subprocess.DEVNULL, stderr=app_log)
        try:
            info, templates, bridge_err = app_info_through_bridge(os.path.join(bindir, "sonde-bridge" + EXE), name)
            info = info or {}
            app_log.seek(0)
            app_said = app_log.read().strip()
            check(info.get("applicationName") == "package-consumer",
                  "the installed sonde-bridge reaches the application"
                  + ("" if info else f": no answer; the bridge said: {bridge_err[-1500:] or '(nothing)'}"
                     + ("" if app.poll() is None else f"; the application exited with {app.returncode}")
                     + f"; the application said: {app_said[-1500:] or '(nothing)'}"))
            # Sonde::Quick's compiled-in instruments (design 0034) come with the package, even
            # from a static library, where its resources are targets of their own.
            names = [t.get("name") for t in (templates or {}).get("templates", [])
                     if t.get("library") == "sonde"]
            check({"strip-chart", "timeline", "inspector", "model-table"} <= set(names),
                  f"the installed Sonde::Quick has its instruments: {names}")
            key = info.get("instance", "")

            project = os.path.join(work, "project")
            os.makedirs(project)
            os.makedirs(os.path.join(project, ".sonde"))
            with open(os.path.join(project, ".sonde", "config.json"), "w", encoding="utf-8") as f:
                json.dump({"run": [consumer], "local": "x-{instance}"}, f)
            # Not SONDE_LOCAL: sonde reads it, as the application does.
            sonde_env = {k: v for k, v in env.items() if k != "SONDE_LOCAL"}
            status, out = run([sonde, "endpoint"], cwd=project, env=sonde_env)
            check(status == 0 and bool(key) and f"x-{key}" in out,
                  f"the installed sonde computes the application's instance key ({key}, for "
                  f"{info.get('executable')}): {out.strip()}")
        finally:
            app.terminate()
            app.wait(10)
            app_log.close()

        status, out = run([sonde, "--version"], env=env)
        check(status == 0 and out.startswith(f"sonde {major}.{minor}."), f"the installed sonde knows its version: {out.strip()}")
        check(not os.path.exists(os.path.join(prefix, "share", "sonde", "wordlist"))
              and os.path.isfile(os.path.join(prefix, "share", "doc", "Sonde", "LICENSE.wordlist")),
              "the word list is built in: only its license is installed")

        if os.name != "nt":
            # Design 0036: the man pages and completions, written at build time.
            share = os.path.join(prefix, "share")
            shell_files = [os.path.join("man", "man1", "sonde.1"), os.path.join("man", "man1", "sonde-bridge.1"),
                           os.path.join("bash-completion", "completions", "sonde"),
                           os.path.join("bash-completion", "completions", "sonde-bridge"),
                           os.path.join("zsh", "site-functions", "_sonde")]
            if os.path.isfile(os.path.join(prefix, "bin", "sonde-viewer")):
                shell_files.append(os.path.join("man", "man1", "sonde-viewer.1"))
            missing = [f for f in shell_files if not os.path.isfile(os.path.join(share, f))]
            check(not missing, f"the man pages and completions are installed: missing {missing}" if missing
                  else "the man pages and completions are installed")
            if not missing:
                with open(os.path.join(share, "man", "man1", "sonde.1"), encoding="utf-8") as f:
                    page = f.read()
                check(page.startswith(".TH SONDE 1") and f"Sonde {major}.{minor}." in page,
                      "the installed man page has the version")

        # Design 0035: sonde run, with QuickJS built in, and its license.
        script = os.path.join(work, "check.js")
        with open(script, "w", encoding="utf-8") as f:
            f.write('check(args[0] === "x", "args");\n')
        status, out = run([sonde, "run", script, "x"], env=env)
        check(status == 0, f"the installed sonde runs a script: {out.strip()}")
        check(os.path.isfile(os.path.join(prefix, "share", "doc", "Sonde", "LICENSE.quickjs")),
              "QuickJS's license is installed")

        print("Sonde::Embedded")
        if os.path.isfile(os.path.join(prefix, "include", "sonde", "embedded.h")):
            out_dir = os.path.join(work, "embedded-consumer")
            shared = cache_value(builds[0], "BUILD_SHARED_LIBS").upper() in ("ON", "1", "TRUE")
            # Static: Sonde::Core and Qt are inside the library, so Qt's package isn't needed.
            qt_args = [f"-DQt6_DIR={qt_dir}"] if shared else ["-DCMAKE_DISABLE_FIND_PACKAGE_Qt6=ON"]
            status, out = run(["cmake", "-S", os.path.join(ROOT, "tests", "package-embedded"), "-B", out_dir,
                               "-G", "Ninja", f"-DCMAKE_BUILD_TYPE={configs[0]}", f"-DCMAKE_PREFIX_PATH={prefix}",
                               f"-DSONDE_EXPECTED_VERSION={major}.{minor}", *qt_args])
            if status == 0:
                status, out = run(["cmake", "--build", out_dir])
            check(status == 0, "an application with no Qt builds against Sonde::Embedded"
                  + ("" if status == 0 else f": {out[-3000:]}"))
            if status == 0:
                name = f"sonde-package-embedded-{os.getpid()}"
                proc = subprocess.Popen([os.path.join(out_dir, "package-embedded" + EXE)],
                                        env=dict(env, SONDE_LOCAL=name), stdin=subprocess.PIPE,
                                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
                try:
                    line = line_reader(proc.stdout)(20) or ""
                    check(line.strip() == "ready", f"it starts Sonde ({line.strip()!r})")
                    status, out = run([sonde, "marks", f"local:{name}"], env=env, timeout=60)
                    check(status == 0 and "package.mark" in out, f"sonde marks reads its mark: {out.strip()}")
                finally:
                    proc.stdin.close()
                    proc.wait(10)

        print("configure")
        configure_checks(work, qt_dir)

        print("refusals")
        is_refused, out = refused(prefix, qt_dir, "REQUIRED COMPONENTS Nope")
        check(is_refused and "no such component" in out, "an unknown component is refused, and named")
        if minor > 0:
            is_refused, out = refused(prefix, qt_dir, f"{major}.{minor - 1} REQUIRED")
            check(not is_refused, f"{major}.{minor - 1} is found: any {major}.x at least as new builds its code"
                  + ("" if not is_refused else f": {out[-1500:]}"))
        is_refused, out = refused(prefix, qt_dir, f"{major}.{minor + 1} REQUIRED")
        check(is_refused, f"{major}.{minor + 1}, newer than this one, is refused")
        is_refused, out = refused(prefix, qt_dir, f"{major + 1}.0 REQUIRED")
        check(is_refused, f"{major + 1}.0 is refused: another major version")

    return mcptest.report()


if __name__ == "__main__":
    sys.exit(main())
