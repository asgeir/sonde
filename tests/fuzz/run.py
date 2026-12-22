#!/usr/bin/env python3
"""Builds Sonde's fuzz targets in a Debian container and runs them.

    python3 tests/fuzz/run.py [--seconds N | --seeds] [target ...]

Targets: fuzz_http_parser, fuzz_jsonrpc, fuzz_json_variant, fuzz_crash_record
(default: all).
Each runs for N seconds (default 60) with AddressSanitizer and
UndefinedBehaviorSanitizer. The corpus each run builds up is kept in
build-fuzz/corpus/<target> and reused next time; the seeds in
tests/fuzz/corpus/<target> are always included. Inputs that crash are written
to build-fuzz/crashes/ and the script exits with status 1.

With --seeds, each target runs each of its seeds once and nothing else, as CI does: that
the targets build, and that their checks still hold.

To reproduce a crash:
    docker run --rm -v "$PWD/build-fuzz:/out" sonde-fuzz build/tests/fuzz/<target> /out/crashes/<file>

Apple's clang has no libFuzzer, which is why this runs in a container.
"""

import argparse
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
IMAGE = "sonde-fuzz"
TARGETS = ["fuzz_http_parser", "fuzz_jsonrpc", "fuzz_json_variant", "fuzz_crash_record"]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    how = parser.add_mutually_exclusive_group()
    how.add_argument("--seconds", type=int, default=60, help="how long to run each target")
    how.add_argument("--seeds", action="store_true", help="only run each target's seeds, once")
    parser.add_argument("targets", nargs="*", default=TARGETS, help="targets to run")
    args = parser.parse_args()

    print(f"building {IMAGE}...", flush=True)
    build = subprocess.run(["docker", "build", "-f", os.path.join(ROOT, "tests/fuzz/Dockerfile"), "-t", IMAGE, ROOT],
                           capture_output=True, text=True)
    if build.returncode != 0:
        print(build.stderr[-12000:])
        return 1

    out = os.path.join(ROOT, "build-fuzz")
    os.makedirs(os.path.join(out, "crashes"), exist_ok=True)
    os.chmod(os.path.join(out, "crashes"), 0o777)
    failed = []
    for target in args.targets:
        seeds = os.path.join(ROOT, "tests/fuzz/corpus", target)
        if args.seeds:
            names = sorted(os.listdir(seeds)) if os.path.isdir(seeds) else []
            print(f"--- {target}: {len(names)} seeds", flush=True)
            if not names:
                failed.append(target)
                print(f"no seeds in tests/fuzz/corpus/{target}/")
                continue
            what = [f"/seeds/{name}" for name in names]
        else:
            corpus = os.path.join(out, "corpus", target)
            os.makedirs(corpus, exist_ok=True)
            os.chmod(corpus, 0o777)
            print(f"--- {target}: {args.seconds} s", flush=True)
            what = [f"/out/corpus/{target}", "/seeds", f"-max_total_time={args.seconds}"]
        run = subprocess.run([
            "docker", "run", "--rm",
            "-v", f"{out}:/out", "-v", f"{seeds}:/seeds:ro",
            IMAGE, f"build/tests/fuzz/{target}", *what, "-artifact_prefix=/out/crashes/" + target + "-",
            "-print_final_stats=1", "-max_len=65536", "-rss_limit_mb=4096",
        ], capture_output=True, text=True)
        log = run.stdout + run.stderr
        stats = [line for line in log.splitlines() if line.startswith(("stat::number_of_executed_units",
                                                                         "stat::peak_rss_mb", "Done ", "Executed "))]
        print("\n".join(stats))
        if run.returncode != 0:
            failed.append(target)
            print("\n".join(log.splitlines()[-60:]))
    print(f"\n{'PASSED' if not failed else 'FAILED: ' + ', '.join(failed)} (crash inputs: build-fuzz/crashes/)")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
