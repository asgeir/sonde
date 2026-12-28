#!/usr/bin/env python3
"""Checks that ctest gives each unit test's .worker copy SONDE_THREADED=1 (design 0015).

sonde_add_test (tests/CMakeLists.txt) registers every GoogleTest test twice: plain, and
with the suffix .worker and SONDE_THREADED set. A test can't see its own ctest name, so
this reads the registration from ctest itself. CMake 4.3's GoogleTest module once dropped
SONDE_THREADED from a list-valued ENVIRONMENT, and every .worker test quietly ran the
plain one again.

    check_worker_copies.py CTEST BUILD_DIR
"""

import json
import subprocess
import sys


def threaded(props):
    """Whether the properties set SONDE_THREADED=1, by ENVIRONMENT or its modification."""
    env = props.get("ENVIRONMENT", [])
    mods = props.get("ENVIRONMENT_MODIFICATION", [])
    return "SONDE_THREADED=1" in env or "SONDE_THREADED=set:1" in mods


def without_environment(props):
    return {k: v for k, v in props.items() if k not in ("ENVIRONMENT", "ENVIRONMENT_MODIFICATION")}


def main():
    ctest, build = sys.argv[1], sys.argv[2]
    out = subprocess.run([ctest, "--show-only=json-v1", "--test-dir", build],
                         check=True, capture_output=True, text=True).stdout
    tests = {t["name"]: {p["name"]: p["value"] for p in t.get("properties", [])}
             for t in json.loads(out)["tests"]}
    workers = [name for name in tests if name.endswith(".worker")]
    problems = []
    if len(workers) < 100:
        problems.append(f"only {len(workers)} .worker tests: sonde_add_test registers one per unit test")
    for name in workers:
        props = tests[name]
        plain_name = name[: -len(".worker")]
        plain = tests.get(plain_name)
        if not threaded(props):
            problems.append(f"{name}: no SONDE_THREADED=1, so it runs the plain test again: {props}")
        if plain is None:
            problems.append(f"{name}: no plain test {plain_name}")
            continue
        if threaded(plain):
            problems.append(f"{plain_name}: SONDE_THREADED set on the plain copy")
        if without_environment(props) != without_environment(plain):
            problems.append(f"{name}: other properties than {plain_name}'s:\n"
                            f"  {without_environment(props)}\n  {without_environment(plain)}")
    for p in problems[:20]:
        print(p)
    if problems:
        print(f"{len(problems)} problems in {len(workers)} .worker tests")
        return 1
    print(f"{len(workers)} .worker tests, each threaded, each like its plain copy")
    return 0


if __name__ == "__main__":
    sys.exit(main())
