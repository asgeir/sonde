#!/usr/bin/env python3
"""Where a CI build's time went, for the logs (design 0097).

    python3 tools/ci_build_report.py [--profile FILE] [--sccache-log FILE
                                     [--sccache-about TEXT]...] BUILD_DIR...

For each build directory, its ninja log's slowest steps and their total. With --profile, a
CMake configure profile (cmake --profiling-format=google-trace --profiling-output=FILE):
the slowest commands it ran. With --sccache-log, sccache's log (SCCACHE_ERROR_LOG): its
errors, counted by kind, and with --sccache-about, its lines that mention TEXT, such as a
source file it never finds in its cache. Each part says so when its file is missing, and the script
always exits 0: it reports, it doesn't judge.
"""

import argparse
import collections
import json
import os
import re

SHOWN = 12


def ninja_log(build):
    """The slowest steps in build/.ninja_log, which keeps the latest run of each, and their
    total: in CI, one build from scratch."""
    path = os.path.join(build, ".ninja_log")
    if not os.path.exists(path):
        print(f"{build}: no .ninja_log")
        return
    steps = {}
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            if line.startswith("#"):
                continue
            fields = line.rstrip("\n").split("\t")
            if len(fields) < 4:
                continue
            start, end, output = int(fields[0]), int(fields[1]), fields[3]
            # One step with several outputs has a line for each: count it once.
            steps.setdefault((start, end), output)
    if not steps:
        print(f"{build}: an empty .ninja_log")
        return
    total = sum(end - start for start, end in steps)
    wall = max(end for _, end in steps) - min(start for start, _ in steps)
    kinds = collections.Counter()
    for (start, end), output in steps.items():
        kinds[kind(output)] += end - start
    print(f"{build}: {len(steps)} steps, {total / 1000:.1f} s of work in {wall / 1000:.1f} s; "
          + ", ".join(f"{name} {ms / 1000:.1f} s" for name, ms in kinds.most_common()))
    for (start, end), output in sorted(steps.items(), key=lambda s: s[0][0] - s[0][1])[:SHOWN]:
        print(f"  {(end - start) / 1000:6.1f} s  {output}")


def kind(output):
    """What a ninja step made, from its output's name."""
    name = output.lower()
    if name.endswith((".obj", ".o")):
        return "compiling"
    if name.endswith((".exe", ".dll", ".lib", ".a", ".so", ".dylib")) or ".so." in name:
        return "linking"
    if "autogen" in name or name.endswith(".moc"):
        return "moc and rcc"
    return "other"


def cmake_profile(path):
    """The slowest commands of a CMake configure, from its google-trace profile."""
    if not os.path.exists(path):
        print(f"configure profile: no {path}")
        return
    with open(path, encoding="utf-8") as f:
        events = json.load(f)
    if isinstance(events, dict):
        events = events.get("traceEvents", [])
    # Complete events carry their duration; begin and end events are paired per thread.
    spans = []
    open_spans = collections.defaultdict(list)
    for e in events:
        if e.get("ph") == "X":
            spans.append((e.get("dur", 0), e))
        elif e.get("ph") == "B":
            open_spans[e.get("tid")].append(e)
        elif e.get("ph") == "E" and open_spans[e.get("tid")]:
            begin = open_spans[e.get("tid")].pop()
            spans.append((e.get("ts", 0) - begin.get("ts", 0), begin))
    if not spans:
        print("configure profile: no events")
        return
    whole = max(d for d, _ in spans)
    # What runs another process: where a configure's time goes, beside CMake's own work.
    runs = [(d, e) for d, e in spans if e.get("name") in RUNS]
    print(f"configure profile: {whole / 1e6:.1f} s, of which {sum(d for d, _ in runs) / 1e6:.1f} s "
          f"in commands that run another process; the slowest:")
    per = collections.defaultdict(list)
    for duration, e in runs:
        per[e.get("name")].append(duration)
    print("  " + ", ".join(f"{name}: {len(ds)}, {sum(ds) / 1e6:.1f} s" for name, ds in sorted(per.items())))
    for duration, e in sorted(runs, key=lambda s: -s[0])[:5]:
        args = e.get("args", {})
        print(f"  {duration / 1e6:6.1f} s  {e.get('name')}({args.get('functionArgs', '')[:80]})"
              f"  {args.get('location', '')}")


# Commands that run another process: a compiler, a build, a program.
RUNS = {"try_compile", "try_run", "execute_process"}


def sccache_log(path):
    """sccache's errors, counted by kind: the message with its numbers and names taken out."""
    if not os.path.exists(path):
        print(f"sccache log: no {path}")
        return
    kinds = collections.Counter()
    example = {}
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            if not re.search(r"\b(ERROR|WARN)\b|error", line):
                continue
            # The message, without the time, level and module in front of it, and with
            # paths, hashes and numbers made alike.
            message = re.sub(r"^\[?[0-9T:.\-Z ]+", "", line.strip())
            shape = re.sub(r"[A-Za-z]:\\\S+|/\S+|\b[0-9a-f]{16,}\b|\d+", "#", message)[:160]
            kinds[shape] += 1
            example.setdefault(shape, message[:300])
    if not kinds:
        print("sccache log: no errors or warnings")
        return
    print(f"sccache log: {sum(kinds.values())} errors and warnings, of {len(kinds)} kinds:")
    for shape, count in kinds.most_common(SHOWN):
        print(f"  {count:5d}  {example[shape]}")


def sccache_about(path, text, limit=40):
    """The lines of sccache's log that mention @p text: at SCCACHE_LOG=debug, why it looked a
    file up, what it found, and what it stored."""
    if not os.path.exists(path):
        return
    lines = []
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            if text in line:
                lines.append(line.strip()[:400])
    print(f"sccache log, {len(lines)} lines about {text}" + (":" if lines else ""))
    # The first and the last: the lookup, and what became of it.
    shown = lines if len(lines) <= limit else lines[:limit // 2] + ["..."] + lines[-limit // 2:]
    for line in shown:
        print(f"  {line}")


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("builds", nargs="*", help="build directories with a .ninja_log")
    parser.add_argument("--profile", help="a CMake google-trace configure profile")
    parser.add_argument("--sccache-log", help="sccache's log (SCCACHE_ERROR_LOG)")
    parser.add_argument("--sccache-about", action="append", default=[],
                        help="print the sccache log's lines that mention this")
    args = parser.parse_args()
    for build in args.builds:
        ninja_log(build)
    if args.profile:
        cmake_profile(args.profile)
    if args.sccache_log:
        sccache_log(args.sccache_log)
        for text in args.sccache_about:
            sccache_about(args.sccache_log, text)


if __name__ == "__main__":
    main()
