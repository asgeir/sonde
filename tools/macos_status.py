#!/usr/bin/env python3
"""The macos-local commit status (design 0157): the pre-push hook's macOS run, standing in
for CI's hosted macOS job on the maintainer's pull requests.

    python3 tools/macos_status.py post SHA DESCRIPTION

waits until GitHub has commit SHA (at most two minutes, as the push may still be under
way), then posts a "success" status with the context "macos-local" and DESCRIPTION, through
`gh` (GH, if set, names another). `tools/check.py pre-push` starts it, detached, after its
checks pass on macOS for the commit being pushed; it logs to the build directory's
macos-local-status.log. Uses only the standard library.
"""

import os
import platform
import re
import subprocess
import sys
import time
from pathlib import Path

CONTEXT = "macos-local"
WAIT_SECONDS = 120
POLL_SECONDS = 5


def commits_to_post(system, clean, head, pushed):
    """The commits to post a status for: those pushed that are HEAD, when the checks ran on
    macOS (system is platform.system()'s "Darwin") on a working tree that is HEAD's (clean),
    so that what was tested is what is pushed."""
    if system != "Darwin" or not clean or not head:
        return []
    return [head] if head in pushed else []


def description(build_dir, system_version=None, machine=None):
    """What ran where: the macOS version and architecture, Qt's version and the compiler, as
    far as the build directory says. GitHub keeps at most 140 characters."""
    system_version = system_version if system_version is not None else platform.mac_ver()[0]
    machine = machine if machine is not None else platform.machine()
    parts = [f"macOS {system_version} {machine}".strip()]
    cache = Path(build_dir) / "CMakeCache.txt"
    text = cache.read_text(errors="replace") if cache.exists() else ""
    qt_dir = re.search(r"^Qt6Core_DIR:PATH=(.*)$", text, re.M)
    if qt_dir:
        impl = Path(qt_dir.group(1)) / "Qt6CoreConfigVersionImpl.cmake"
        found = re.search(r'set\(PACKAGE_VERSION "([^"]+)"\)', impl.read_text()) if impl.exists() else None
        if found:
            parts.append(f"Qt {found.group(1)}")
    for compiler in sorted(Path(build_dir).glob("CMakeFiles/*/CMakeCXXCompiler.cmake")):
        compiler_text = compiler.read_text(errors="replace")
        ident = re.search(r'set\(CMAKE_CXX_COMPILER_ID "([^"]+)"\)', compiler_text)
        version = re.search(r'set\(CMAKE_CXX_COMPILER_VERSION "([^"]+)"\)', compiler_text)
        if ident:
            parts.append(f"{ident.group(1)} {version.group(1) if version else ''}".strip())
        break
    return ("pre-push passed: " + ", ".join(parts))[:140]


def post(sha, text, gh=None, wait=WAIT_SECONDS, poll=POLL_SECONDS, sleep=time.sleep):
    """Waits for GitHub to have sha, then posts the status. Whether it was posted. gh is the
    command, a path or a list of words."""
    gh = gh or os.environ.get("GH", "gh")
    gh = list(gh) if isinstance(gh, (list, tuple)) else [gh]
    deadline = time.monotonic() + wait
    while True:
        found = subprocess.run([*gh, "api", f"repos/{{owner}}/{{repo}}/commits/{sha}", "--silent"],
                               capture_output=True, text=True)
        if found.returncode == 0:
            break
        if time.monotonic() >= deadline:
            print(f"{sha}: GitHub doesn't have it after {wait} s; no status posted")
            return False
        sleep(poll)
    posted = subprocess.run([*gh, "api", "--method", "POST", f"repos/{{owner}}/{{repo}}/statuses/{sha}",
                             "-f", "state=success", "-f", f"context={CONTEXT}", "-f", f"description={text}",
                             "--silent"], capture_output=True, text=True)
    if posted.returncode != 0:
        print(f"{sha}: posting the status failed: {(posted.stderr or posted.stdout).strip()}")
        return False
    print(f"{sha}: posted {CONTEXT}: {text}")
    return True


def start_posting(commits, text, log):
    """Starts `post` for each of commits in a process of its own, which outlives the hook,
    logging to log."""
    for sha in commits:
        with open(log, "a") as out:
            subprocess.Popen([sys.executable, str(Path(__file__).resolve()), "post", sha, text],
                             stdin=subprocess.DEVNULL, stdout=out, stderr=subprocess.STDOUT,
                             start_new_session=True)
        print(f"    posting {CONTEXT} for {sha[:12]} once GitHub has it (log: {log})")


def main():
    if len(sys.argv) == 4 and sys.argv[1] == "post":
        return 0 if post(sys.argv[2], sys.argv[3]) else 1
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
