#!/usr/bin/env python3
"""Runs MCP's conformance suite against Sonde (design 0089).

    python3 tests/conformance/run.py <build-dir> [--revision 2025-11-25] [--scenario NAME]

Starts the fixture (sonde-conformance-fixture, which registers the suite's test tools
and resources through Sonde's public API), and runs the scenarios each protocol revision
requires (`conformance server --requirements <revision>`) with that revision's
expected-failures file, expected-<revision>.yaml. The suite is the version pinned in
package.json and package-lock.json, installed here with `npm ci` when it isn't yet.

Needs Node and npm, and the network the first time. Its exit status is non-zero if any
check fails that isn't expected to, or one that is expected to fail passes. Not part of
tools/check.py: CI runs it in the conformance job.
"""

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
REVISIONS = ["2025-11-25", "2026-07-28"]
EXE = ".exe" if os.name == "nt" else ""
SUITE = os.path.join(HERE, "node_modules", "@modelcontextprotocol", "conformance", "dist",
                     "index.js")


def install_suite():
    """Installs the pinned suite if it isn't, or if the lock file has changed since."""
    stamp = os.path.join(HERE, "node_modules", ".package-lock.json")
    lock = os.path.join(HERE, "package-lock.json")
    if os.path.isfile(SUITE) and os.path.isfile(stamp) \
            and os.path.getmtime(stamp) >= os.path.getmtime(lock):
        return
    npm = shutil.which("npm")
    if not npm:
        sys.exit("run.py: needs npm (Node.js) to install the conformance suite")
    subprocess.run([npm, "ci", "--ignore-scripts", "--no-audit", "--no-fund"], cwd=HERE,
                   check=True)


def start_fixture(build):
    program = os.path.join(build, "tests", "sonde-conformance-fixture" + EXE)
    if not os.path.isfile(program):
        sys.exit(f"run.py: {program} isn't built (it is built with the tests)")
    proc = subprocess.Popen([program, "0"], stdout=subprocess.PIPE, text=True,
                            env=dict(os.environ, QT_QPA_PLATFORM="offscreen"))
    url = proc.stdout.readline().strip()
    if not url.startswith("http"):
        proc.kill()
        sys.exit(f"run.py: the fixture didn't print its URL (got {url!r})")
    return proc, url


ANSI = re.compile(r"\x1b\[[0-9;]*m")


def failing_checks(results_dir):
    """{scenario: [(check id, status, message)]} for each check that failed or warned:
    the suite counts a warning (a SHOULD) as a failure too."""
    found = {}
    for base, _, files in os.walk(results_dir):
        if "checks.json" not in files:
            continue
        # server-<scenario>-<YYYY-MM-DDTHH-MM-SS-mmmZ>
        scenario = re.sub(r"-\d{4}-\d\d-\d\dT[\dZ-]+$", "",
                          os.path.basename(base).removeprefix("server-"))
        with open(os.path.join(base, "checks.json"), encoding="utf-8") as f:
            for c in json.load(f):
                if c.get("status") in ("FAILURE", "WARNING"):
                    found.setdefault(scenario, []).append(
                        (c.get("id", "?"), c["status"], str(c.get("errorMessage") or "")[:200]))
    return found


def run_revision(url, revision, scenario, out_dir):
    command = ["node", SUITE, "server", "--url", url, "--output-dir", out_dir]
    if scenario:
        command += ["--scenario", scenario, "--spec-version", revision]
    else:
        command += ["--requirements", revision]
        expected = os.path.join(HERE, f"expected-{revision}.yaml")
        if os.path.isfile(expected):
            command += ["--expected-failures", expected]
    print(f"--- conformance {revision}" + (f" ({scenario})" if scenario else ""), flush=True)
    done = subprocess.run(command, capture_output=True, text=True)
    output = ANSI.sub("", done.stdout + done.stderr)
    # The suite's verdict, without the scenarios that passed.
    for line in output.strip().splitlines():
        if not line.lstrip().startswith("\u2713"):
            print("    " + line)
    if done.returncode != 0:
        # Why each unexpected failure failed, which the suite doesn't print.
        flagged = set(re.findall(r"^\s*\u2717 (\S+)$", output, re.MULTILINE))
        checks = failing_checks(out_dir)
        for name in sorted(flagged):
            s, _, check = name.partition(":")
            for cid, status, message in checks.get(s, []):
                if not check or cid == check:
                    print(f"    {status.lower()}: {s}: {cid}: {message}")
    return done.returncode == 0


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("build", help="the build directory")
    parser.add_argument("--revision", choices=REVISIONS, action="append",
                        help="a protocol revision (default: both)")
    parser.add_argument("--scenario", help="one scenario, without the expected failures")
    parser.add_argument("--results", help="where the suite writes its results "
                        "(default: a temporary folder)")
    args = parser.parse_args()

    install_suite()
    proc, url = start_fixture(args.build)
    ok = True
    try:
        with tempfile.TemporaryDirectory() as tmp:
            for revision in args.revision or REVISIONS:
                out = os.path.join(args.results or tmp, revision)
                os.makedirs(out, exist_ok=True)
                ok = run_revision(url, revision, args.scenario, out) and ok
    finally:
        proc.terminate()
        try:
            proc.wait(5)
        except subprocess.TimeoutExpired:
            proc.kill()
    print("PASSED" if ok else "FAILED")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
