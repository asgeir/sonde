#!/usr/bin/env python3
"""Runs the chaos test (design 0029) in a disposable, locked-down container.

    python3 tests/chaos/run.py [--variant none|address] [--steps N]
                               [--modes 0|1|both] [--random N] [SEED ...]

Builds the image from tests/chaos/Dockerfile (sonde-chaos-<variant>), then runs every seed
in both threading modes (SONDE_THREADED=0 and 1) in one new container, started with --rm,
no network, no capabilities, no new privileges, a read-only root filesystem, and limits on
memory, CPUs and processes. Only build-chaos-out/ is mounted, for the failure logs.

Seeds default to 1, 2 and 3, plus --random N random ones (default 3). A failure prints the
seed and the last operations; the same is written to build-chaos-out/. Exits with status 1
if any run failed. Needs Docker.
"""

import argparse
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    # ThreadSanitizer runs against the Qt built with it: tests/tsan/run.py (design 0060).
    parser.add_argument("--variant", choices=["none", "address"], default="none")
    parser.add_argument("--steps", type=int, default=300)
    parser.add_argument("--modes", choices=["0", "1", "both"], default="both")
    parser.add_argument("--random", type=int, default=3, help="random seeds besides the given ones")
    parser.add_argument("seeds", nargs="*", default=["1", "2", "3"])
    args = parser.parse_args()
    if not shutil.which("docker"):
        print("run.py: Docker is needed: the chaos test runs only in its container (design 0029)")
        return 1

    image = f"sonde-chaos-{args.variant}"
    print(f"building {image}...", flush=True)
    build = subprocess.run(["docker", "build", "-f", os.path.join(ROOT, "tests/chaos/Dockerfile"),
                            "--build-arg", f"SANITIZER={args.variant}", "-t", image, ROOT],
                           capture_output=True, text=True)
    if build.returncode != 0:
        print((build.stdout + build.stderr)[-4000:])
        return 1

    out = os.path.join(ROOT, "build-chaos-out")
    os.makedirs(out, exist_ok=True)
    os.chmod(out, 0o777)
    modes = "0 1" if args.modes == "both" else args.modes
    seeds = list(args.seeds) + ["random"] * args.random
    command = [
        "docker", "run", "--rm",
        "--network", "none",
        "--cap-drop", "ALL", "--security-opt", "no-new-privileges",
        "--memory", "3g", "--cpus", "2", "--pids-limit", "512",
        "--read-only", "--tmpfs", "/tmp:exec,size=512m",
        "-v", f"{out}:/out",
        image, str(args.steps), modes, *seeds,
    ]
    print(f"running {len(seeds)} seeds x {len(modes.split())} modes, {args.steps} steps each "
          f"({args.variant})...", flush=True)
    # Streamed as it comes; on GitHub Actions each failing seed also becomes an annotation.
    process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                               errors="replace")
    failures = []
    for line in process.stdout:
        print(line, end="", flush=True)
        if line.startswith("seed ") and ("FAILED" in line or " failed with status" in line):
            failures.append(line.strip())
    status = process.wait()
    if os.environ.get("GITHUB_ACTIONS") == "true":
        for failure in failures:
            print(f"::error title=Chaos test ({args.variant})::{failure}", flush=True)
    print("\nPASSED" if status == 0 else f"\nFAILED (logs in {os.path.relpath(out, ROOT)}/)")
    return 0 if status == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
