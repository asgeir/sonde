#!/usr/bin/env python3
"""Builds Sonde with ThreadSanitizer and runs its tests, against a Qt built with it too
(design 0032).

    python3 tests/tsan/run.py [--image IMAGE] [--no-pull] [--chaos-steps N] [--chaos-random N]
                              [--chaos-seed SEED]... [--chaos-only] [--tests REGEX]

Runs tests/tsan/run-in-container.sh in the image (default ghcr.io/asgeir/sonde-tsan-qt:6.8.5)
with this checkout mounted: it builds build-tsan/, then runs the unit tests (each in both
threading modes) and the smoke test, also with SONDE_THREADED=1. Then it runs the chaos test
(design 0029) on that build, in a second container of the same image, locked down as
tests/chaos/run.py locks its own: seeds 1, 2 and 3 and --chaos-random more, in both modes
(design 0060). --chaos-only skips the tests, for a longer chaos run on a build made before.
--tests REGEX runs only the unit tests whose names match (ctest -R; both threading modes, as
each test's ".worker" copy matches too), and neither the smoke test nor the chaos test: for
checking a fix under TSan without the whole run.
Every process writes its ThreadSanitizer reports to build-tsan-out/tsan.<pid>.

Exits with status 1 if a test failed or anything was reported. On GitHub Actions each report
also becomes an error annotation, naming its first frame in Sonde's code. Needs Docker, on a
host whose vm.mmap_rnd_bits is 28 or less (TSan can't map its memory around more; Docker's
seccomp profile stops it working around that itself).
"""

import argparse
import glob
import os
import re
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
IMAGE = "ghcr.io/asgeir/sonde-tsan-qt:6.8.5"


def summarise(path):
    """(kind, where) for each report in one of TSan's log files: the kind of report, and its
    first frame in Sonde's own code (else its first frame)."""
    reports, kind, frames = [], None, []

    def flush():
        if kind:
            ours = [f for f in frames if "/sonde/" in f and "/_deps/" not in f]
            where = (ours or frames or ["no stack"])[0]
            reports.append((kind, re.sub(r" \(BuildId: \w+\)", "", where).replace("/sonde/", "")))
    with open(path, errors="replace") as log:
        for line in log:
            warning = re.match(r"WARNING: ThreadSanitizer: (.*?)(?: \(pid=\d+\))?$", line.strip())
            if warning:
                flush()
                kind, frames = warning.group(1), []
            elif kind and re.match(r"\s+#\d+ ", line):
                frames.append(re.sub(r"^\s+#\d+ (0x[0-9a-f]+ )?", "", line.rstrip()))
    flush()
    return reports


def mmap_bits_ok():
    try:
        with open("/proc/sys/vm/mmap_rnd_bits") as f:
            return int(f.read()) <= 28
    except OSError:
        return True  # not Linux: Docker's own VM decides, and the container says if it fails


def run_chaos(args, user, out):
    """The chaos test on build-tsan/, in a disposable container of the TSan image, locked down
    as tests/chaos/run.py locks its own (design 0029): no network, no capabilities, a read-only
    root, the build and the scripts mounted read-only. Only the reports directory is writable."""
    program = os.path.join(ROOT, "build-tsan/tests/chaos/sonde_chaos_tests")
    if not os.path.isfile(program):
        print("run.py: build-tsan/ has no chaos test; it builds with the tests")
        return 1
    seeds = ["1", "2", "3"] + args.chaos_seed + ["random"] * args.chaos_random
    print(f"chaos test: {len(seeds)} seeds x 2 modes, {args.chaos_steps} steps each", flush=True)
    return subprocess.run([
        "docker", "run", "--rm", *user,
        "--network", "none",
        "--cap-drop", "ALL", "--security-opt", "no-new-privileges",
        "--memory", "3g", "--cpus", "2", "--pids-limit", "512",
        "--read-only", "--tmpfs", "/tmp:exec,size=512m",
        # At the paths the build was made at, so that what it names is where it was.
        "-v", f"{os.path.join(ROOT, 'build-tsan')}:/sonde/build-tsan:ro",
        "-v", f"{os.path.join(ROOT, 'tests')}:/sonde/tests:ro",
        "-v", f"{out}:/out",
        "-w", "/tmp",
        "-e", "QT_QPA_PLATFORM=offscreen", "-e", "LANG=C.UTF-8", "-e", "QT_NO_GLIB=1",
        "-e", "SONDE_CHAOS_CONTAINER=1", "-e", "SONDE_CHAOS_OUT=/out",
        "-e", "SONDE_CHAOS_BIN=/sonde/build-tsan/tests/chaos/sonde_chaos_tests",
        "-e", "TSAN_OPTIONS=log_path=/out/tsan:halt_on_error=0:second_deadlock_stack=1:"
              "history_size=4:suppressions=/sonde/tests/tsan/tsan.supp",
        args.image, "sh", "/sonde/tests/chaos/run-in-container.sh", str(args.chaos_steps), "0 1", *seeds,
    ]).returncode


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--image", default=IMAGE)
    parser.add_argument("--no-pull", action="store_true", help="use the local image as it is")
    parser.add_argument("--chaos-steps", type=int, default=300, help="steps per chaos seed")
    parser.add_argument("--chaos-random", type=int, default=3, help="random chaos seeds besides 1, 2, 3")
    parser.add_argument("--chaos-seed", action="append", default=[], metavar="SEED",
                        help="a chaos seed to run besides 1, 2, 3, such as one a CI run names; may be repeated")
    parser.add_argument("--chaos-only", action="store_true", help="only the chaos test, on build-tsan/")
    parser.add_argument("--tests", metavar="REGEX",
                        help="only the unit tests matching REGEX (ctest -R), without the smoke and chaos tests")
    args = parser.parse_args()
    if args.tests is not None and (args.chaos_only or args.chaos_seed):
        parser.error("--tests runs no chaos test: leave out --chaos-only and --chaos-seed")
    if not shutil.which("docker"):
        print("run.py: Docker is needed: the TSan build runs in its image (design 0032)")
        return 1
    if not mmap_bits_ok():
        print("run.py: vm.mmap_rnd_bits is above 28, so ThreadSanitizer can't start. Run:\n"
              "    sudo sysctl vm.mmap_rnd_bits=28")
        return 1
    if not args.no_pull and subprocess.run(["docker", "pull", "-q", args.image]).returncode != 0:
        # "no matching manifest": the image has no build for this machine's architecture.
        print(f"run.py: couldn't pull {args.image}. If Docker found no build of it for this "
              "machine, build one (about 40 minutes) and use it:\n"
              "    docker build -t sonde-tsan-qt:local tests/tsan\n"
              "    python3 tests/tsan/run.py --image sonde-tsan-qt:local --no-pull ...")
        return 1

    out = os.path.join(ROOT, "build-tsan-out")
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    user = [] if os.name == "nt" else ["--user", f"{os.getuid()}:{os.getgid()}"]
    status = 0
    if not args.chaos_only:
        status = subprocess.run(["docker", "run", "--rm", *user, "-v", f"{ROOT}:/sonde", "-v", f"{out}:/out",
                                 "-e", "GITHUB_ACTIONS", "-e", f"SONDE_TSAN_TESTS={args.tests or ''}",
                                 args.image, "sh", "/sonde/tests/tsan/run-in-container.sh"]).returncode
    if args.tests is None and run_chaos(args, user, out) != 0:
        status = 1

    logs = sorted(glob.glob(os.path.join(out, "tsan.*")))
    reports = [(os.path.basename(log), *r) for log in logs for r in summarise(log)]
    for log, kind, where in reports:
        print(f"{log}: {kind}, at {where}")
        if os.environ.get("GITHUB_ACTIONS") == "true":
            print(f"::error title=ThreadSanitizer: {kind}::{where} (see {log} in the tsan-reports artifact)")
    if logs:
        print(f"\n{len(reports)} reports in {len(logs)} files, in {os.path.relpath(out, ROOT)}/")
    ok = status == 0 and not logs
    print("PASSED" if ok else "FAILED")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
