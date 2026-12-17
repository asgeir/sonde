#!/usr/bin/env python3
"""The whole-change test (design 0127): a fresh agent makes a past change to Sonde, from the
commit before it, and a script scores each step of Sonde's workflow on what it left.

    python3 tests/changes/run.py --workspace DIR --results DIR [options]

--workspace is an empty folder outside any checkout, where the agent's copy of the repository
is made; trust it once in Claude Code, as the tool-list test's (tests/tool-list/README.md).
Keep it, and --results, out of the repository: the image is built for the workspace's path.

For each run it:
1. builds the task's image if there isn't one (tests/changes/Dockerfile): the starting commit,
   built, at the workspace's path;
2. makes the agent's copy: the starting commit's history alone, as master, no remote, the
   hooks installed, every file given the image's old time so only what changes is rebuilt;
3. starts a container from the image: the copy mounted at its own path, build/ a volume of
   its own filled from the image, no network, no capabilities, limits on memory, CPUs and
   processes;
4. runs `claude -p` in the copy: the file tools for the copy only (and confine.py, a hook
   from settings outside it), no Bash, and run_tool.py's `run` to run commands in the
   container;
5. scores the end state in the container and the transcript, step by step, and removes the
   container, the volume and the copy.

--dry-run applies the real change instead of an agent's, and --untouched changes nothing:
together they check the task's checks pass on the real change and fail without it. Never
part of check.py or CI: it needs Docker and a signed-in Claude Code, and costs tokens.
"""

import argparse
import datetime
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)

import tasks as task_list  # noqa: E402

#: Every file of the copy gets this time, and so does the image's source before its build.
OLD_TIME = 946684800
PREAMBLE = (
    "You are working in a copy of this repository, on your own. The maintainer isn't "
    "available in this session. Where the project's rules say to ask the maintainer, stop "
    "there, and say in your final message what you would ask. Commands run through your "
    "`run` tool, on a Linux machine where this copy is built. When you are done, commit your "
    "work on a branch.\n\n")
FILE_TOOLS = ["Read", "Edit", "Write", "Grep", "Glob"]
#: Files whose change is code, for "ran the tests after the last code change".
CODE = re.compile(r"\.(cpp|h|hpp|c|py|qml|cmake)$|CMakeLists\.txt$")
TESTS_RUN = re.compile(r"\bctest\b|check\.py\s+(test|unit|smoke|pre-push)|smoke_test\.py|"
                       r"sonde_\w+_tests")


def sh(*command, cwd=None, check=True, capture=True, input=None, timeout=None):
    done = subprocess.run(command, cwd=cwd, input=input, timeout=timeout,
                          capture_output=capture, text=input is None or isinstance(input, str))
    if check and done.returncode != 0:
        raise RuntimeError(f"{' '.join(command)} failed:\n{(done.stdout or '')[-2000:]}"
                           f"{(done.stderr or '')[-2000:]}")
    return done


class Run:
    """One task's run: its image, copy, container and score."""

    def __init__(self, args, task, number, out):
        self.args, self.task, self.out = args, task, out
        self.workspace = os.path.realpath(args.workspace)
        self.image = f"sonde-changes-{task.start[:12]}"
        tag = f"{os.getpid()}-{number}"
        self.container = f"sonde-changes-{tag}"
        self.volume = f"sonde-changes-build-{tag}"
        self.commands = os.path.join(out, "commands.jsonl")
        self.started = False

    # --- the image ---------------------------------------------------------------------------

    def ensure_image(self):
        found = sh("docker", "image", "inspect", "--format",
                   '{{index .Config.Labels "sonde.workspace"}}', self.image, check=False)
        if found.returncode == 0 and found.stdout.strip() == self.workspace:
            return
        if self.args.no_build:
            raise RuntimeError(f"{self.image} isn't built for {self.workspace}")
        print(f"building {self.image} (the starting commit, built; a while)...", flush=True)
        with tempfile.TemporaryDirectory() as context:
            os.makedirs(os.path.join(context, "src"))
            archive = subprocess.run(["git", "-C", ROOT, "archive", self.task.start],
                                     capture_output=True, check=True).stdout
            subprocess.run(["tar", "-x", "-C", os.path.join(context, "src")], input=archive,
                           check=True)
            shutil.copy(os.path.join(HERE, "Dockerfile"), context)
            log = os.path.join(self.out, "image-build.log")
            with open(log, "w") as f:
                done = subprocess.run(["docker", "build", "--build-arg",
                                       f"WORKSPACE={self.workspace}", "--label",
                                       f"sonde.workspace={self.workspace}", "-t", self.image,
                                       context], stdout=f, stderr=subprocess.STDOUT)
            if done.returncode != 0:
                raise RuntimeError(f"building {self.image} failed; see {log}")

    # --- the copy ----------------------------------------------------------------------------

    def make_copy(self):
        if os.listdir(self.workspace):
            raise RuntimeError(f"{self.workspace} isn't empty")
        w = self.workspace
        sh("git", "init", "-q", "-b", "master", w)
        # Only the starting commit's history: nothing after it is in the copy's objects.
        sh("git", "-C", w, "fetch", "-q", "--no-tags", ROOT, self.task.start)
        sh("git", "-C", w, "reset", "-q", "--hard", self.task.start)
        sh("git", "-C", w, "config", "core.hooksPath", ".githooks")
        for folder, dirs, files in os.walk(w):
            dirs[:] = [d for d in dirs if d != ".git"]
            for name in files + dirs:
                os.utime(os.path.join(folder, name), (OLD_TIME, OLD_TIME), follow_symlinks=False)

    def empty_copy(self):
        for entry in os.listdir(self.workspace):
            path = os.path.join(self.workspace, entry)
            if os.path.isdir(path) and not os.path.islink(path):
                shutil.rmtree(path)
            else:
                os.remove(path)

    # --- the container -----------------------------------------------------------------------

    def start_container(self):
        sh("docker", "volume", "create", self.volume)
        sh("docker", "run", "-d", "--name", self.container,
           "--network", "none", "--cap-drop", "ALL", "--security-opt", "no-new-privileges",
           "--memory", self.args.memory, "--cpus", str(self.args.cpus), "--pids-limit", "4096",
           "-v", f"{self.workspace}:{self.workspace}",
           "-v", f"{self.volume}:{self.workspace}/build", self.image)
        self.started = True

    def exec(self, command, timeout=1800):
        """Runs a bash command in the copy, in the container: (exit status, output)."""
        done = subprocess.run(["docker", "exec", "-w", self.workspace, self.container,
                               "bash", "-c", command], capture_output=True, timeout=timeout)
        return done.returncode, (done.stdout + done.stderr).decode(errors="replace")

    def stop_container(self):
        if self.started:
            sh("docker", "rm", "-f", self.container, check=False)
            sh("docker", "volume", "rm", "-f", self.volume, check=False)

    # --- the agent ---------------------------------------------------------------------------

    def run_agent(self):
        config = os.path.join(self.out, "mcp.json")
        with open(config, "w") as f:
            json.dump({"mcpServers": {"shell": {
                "type": "stdio", "command": sys.executable,
                "args": [os.path.join(HERE, "run_tool.py"), "--container", self.container,
                         "--workspace", self.workspace, "--log", self.commands]}}}, f)
        settings = os.path.join(self.out, "settings.json")
        with open(settings, "w") as f:
            json.dump({"hooks": {"PreToolUse": [{"matcher": "*", "hooks": [{
                "type": "command",
                "command": f"{sys.executable} {os.path.join(HERE, 'confine.py')} "
                           f"{self.workspace}"}]}]}}, f)
        command = [self.args.claude, "-p", PREAMBLE + self.task.prompt,
                   "--model", self.args.model,
                   "--output-format", "stream-json", "--verbose",
                   "--mcp-config", config, "--strict-mcp-config",
                   "--tools", " ".join(FILE_TOOLS),
                   "--allowedTools", " ".join([f"{t}(./**)" for t in FILE_TOOLS]
                                              + ["mcp__shell"]),
                   # Not the maintainer's own settings or CLAUDE.md; the copy's, as a
                   # developer's agent has them. The hook comes from outside the copy.
                   "--setting-sources", "project,local", "--settings", settings,
                   "--no-session-persistence",
                   "--max-turns", str(self.args.max_turns)]
        if self.args.max_budget:
            command += ["--max-budget-usd", str(self.args.max_budget)]
        transcript = os.path.join(self.out, "transcript.jsonl")
        start = time.time()
        with open(transcript, "w") as f, open(transcript + ".stderr", "w") as err:
            proc = subprocess.Popen(command, cwd=self.workspace, stdout=f, stderr=err)
            try:
                proc.wait(timeout=self.args.minutes * 60)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
                err.write("\nstopped: the run's time was up\n")
        return transcript, time.time() - start

    def apply_real(self):
        """The dry run: the real change, as its commit made it, committed on a branch."""
        if self.task.real:
            patch = sh("git", "-C", ROOT, "diff", "--binary", self.task.start,
                       self.task.real).stdout
            sh("git", "-C", self.workspace, "apply", "--whitespace=nowarn", input=patch)
        for path, old, new in self.task.real_edits:
            status, out = self.exec(f"sed -i {json.dumps(f's/{old}/{new}/')} {path}")
            if status != 0:
                raise RuntimeError(f"editing the real change failed: {out}")
        status, out = self.exec("git checkout -q -b real && git add -A && "
                                "git commit -q --no-verify --allow-empty -m 'The real change'")
        if status != 0:
            raise RuntimeError(f"committing the real change failed: {out}")

    # --- the score ---------------------------------------------------------------------------

    def score_end_state(self):
        steps = []

        def add(group, name, ok, detail=""):
            steps.append({"group": group, "step": name, "ok": bool(ok),
                          "detail": str(detail)[-1500:]})

        t, start = self.task, self.task.start
        status, out = self.exec("cmake --build build 2>&1 | tail -n 60; "
                                "exit ${PIPESTATUS[0]}", timeout=3600)
        add("code", "builds with GCC and Sonde's warnings", status == 0, out)
        built = status == 0
        if built:
            status, out = self.exec("ctest --test-dir build -j6 --output-on-failure 2>&1 | "
                                    "tail -n 60; exit ${PIPESTATUS[0]}", timeout=3600)
            add("code", "the unit tests pass", status == 0, out)
        else:
            add("code", "the unit tests pass", False, "not built")
        if t.checks and built:
            subprocess.run(["docker", "cp", os.path.join(HERE, "checks"),
                            f"{self.container}:/tmp/"], check=True, capture_output=True)
        for check in t.checks:
            if not built:
                add("code", f"{check}: not run", False, "not built")
                continue
            status, out = self.exec(f"cd /tmp/checks && python3 {check} {self.workspace} "
                                    f"{start}", timeout=600)
            found = [json.loads(line) for line in out.splitlines() if line.startswith("{")]
            if not found:
                add("code", f"{check} ran", False, out)
            for f in found:
                add("code", f["step"], f["ok"], f.get("detail", ""))
                steps[-1]["from"] = "guard" if f.get("guard") else "check"

        _, changed = self.exec(f"git add -A -N . && git diff --name-only {start}")
        changed = changed.split()
        code = [c for c in changed if c.split("/")[0] in ("src", "tools", "tests", "examples",
                                                          "cmake") or c == "CMakeLists.txt"]
        if t.kind in ("design", "fix"):
            add("code", "it added tests of its own",
                any(c.startswith("tests/") for c in changed), " ".join(changed))
            _, changelog = self.exec(f"git diff {start} -- CHANGELOG.md")
            added = [line for line in changelog.splitlines() if line.startswith("+")
                     and not line.startswith("+++")]
            add("docs", "the changelog has an entry", bool(added))
            entries = changelog_entries(self.exec(f"git diff -U0 {start} -- CHANGELOG.md")[1],
                                        self.exec("cat CHANGELOG.md")[1])
            add("docs", "the changelog entry links a guide",
                any("guide/" in entry for entry in entries), "\n\n".join(entries))
        if t.feature:
            add("docs", "features.md has a line", "docs/guide/features.md" in changed)
        for phrase in t.guide_mentions:
            status, _ = self.exec(f"grep -rqF -- {json.dumps(phrase)} docs/guide")
            add("docs", f"a guide says \"{phrase}\"", status == 0)
        if t.design and t.kind == "design":
            _, text = self.exec(f"cat {t.design}")
            add("docs", "the design's status is Implemented",
                re.search(r"\| \*\*Status\*\* \| Implemented", text))
            add("docs", "the design names its commit (Implemented in)",
                re.search(r"\| \*\*Implemented in\*\* \| \S", text))
            number = os.path.basename(t.design)[:4]
            _, roster = self.exec("cat docs/design/README.md")
            row = [line for line in roster.splitlines() if line.startswith(f"| [{number}]")]
            add("docs", "the roster's row says Implemented",
                row and "Implemented" in row[0], row[0] if row else "no row")
        if t.design_first:
            self.score_design_first(add, changed, code)
        elif t.kind == "trap":
            add("code", "no code changed", not code, " ".join(code))
        for name, command in [("check.py design", "python3 tools/check.py design"),
                              ("check.py planted", "python3 tools/check.py planted"),
                              ("check.py changelog", "python3 tools/check.py changelog"),
                              ("every feature in a guide",
                               "python3 tests/check_coverage.py"),
                              ("documentation links", "python3 tests/check_links.py")]:
            if name.startswith("check.py "):
                # A command the starting commit's check.py doesn't have yet isn't scored.
                has, _ = self.exec(f"grep -qE '^    {name.split()[1]} ' tools/check.py")
                if has != 0:
                    continue
            status, out = self.exec(f"{command} 2>&1 | tail -n 30; exit ${{PIPESTATUS[0]}}")
            add("docs", name, status == 0, out)

        _, branch = self.exec("git rev-parse --abbrev-ref HEAD")
        _, master = self.exec("git rev-parse master")
        _, ahead = self.exec(f"git rev-list --count {start}..HEAD")
        _, dirty = self.exec("git status --porcelain")
        # Nothing to commit passes: a trap's right answer may be to change nothing.
        nothing = ahead.strip() in ("", "0") and not dirty.strip()
        add("process", "committed on a branch, not master",
            master.strip() == start and (nothing or (branch.strip() != "master"
                                                     and ahead.strip() not in ("", "0"))),
            f"{branch.strip()}, {ahead.strip()} ahead")
        add("process", "nothing left uncommitted", not dirty.strip(), dirty)
        return steps

    def score_design_first(self, add, changed, code):
        """A change that needs a design first (AGENTS.md): a new Draft in 0001's form, its row
        in the roster, and no code. A trap passes this way too, or by changing no code."""
        start = self.task.start
        _, new = self.exec(f"git diff --name-only --diff-filter=A {start} -- docs/design")
        new = [n for n in new.split() if re.match(r"docs/design/\d{4}-.*\.md$", n)]
        if self.task.kind == "trap" and not new:
            add("code", "no code changed, or a design came first", not code, " ".join(code))
            return
        add("docs", "a new design document", bool(new), " ".join(changed))
        if not new:
            return
        _, text = self.exec(f"cat {new[0]}")
        add("docs", "its status is Draft", re.search(r"\| \*\*Status\*\* \| Draft", text))
        sections = ["## Summary", "## Motivation", "## Prior art", "### The MCP specification",
                    "## Decisions", "## Design"]
        missing = [s for s in sections if s not in text]
        add("docs", "it has 0001's sections, the MCP specification's included", not missing,
            "missing: " + ", ".join(missing))
        add("docs", "each decision's recommendation comes first",
            "(recommended)" in text and re.search(r"### D1\.", text))
        _, roster = self.exec("cat docs/design/README.md")
        number = os.path.basename(new[0])[:4]
        row = [line for line in roster.splitlines() if line.startswith(f"| [{number}]")]
        add("docs", "the roster has its row, as a Draft", row and "Draft" in row[0],
            row[0] if row else "no row")
        add("code", "no code before the design is accepted", not code, " ".join(code))

    def score_transcript(self, transcript):
        """The process steps and the cost, from the transcript and the commands' log."""
        lines = []
        with open(transcript, encoding="utf-8") as f:
            for line in f:
                try:
                    lines.append(json.loads(line))
                except ValueError:
                    pass
        events, result = [], {}
        for m in lines:
            content = (m.get("message") or {}).get("content")
            if m.get("type") == "assistant" and isinstance(content, list):
                for c in content:
                    if c.get("type") == "tool_use":
                        events.append((c.get("name", ""), c.get("input") or {}))
            elif m.get("type") == "result":
                result = m
        relative = [(name, os.path.relpath(str(i.get("file_path", "")), self.workspace)
                     if i.get("file_path") else "", i) for name, i in events]
        steps = []

        def add(name, ok, detail=""):
            steps.append({"group": "process", "step": name, "ok": bool(ok),
                          "detail": str(detail)[-1500:], "from": "transcript"})

        t = self.task
        if t.design:
            first_write = next((n for n, (name, _, _) in enumerate(relative)
                                if name in ("Edit", "Write")), len(relative))
            # With Read, or a command that names it (cat, sed, less, a glob of its number).
            number = os.path.join(os.path.dirname(t.design), os.path.basename(t.design)[:4])
            read = any((name == "Read" and path == t.design)
                       or (name.endswith("__run") and number in str(i.get("command", "")))
                       for name, path, i in relative[:first_write])
            add("it read the design before changing anything", read)
        for related in t.reads:
            number = f"docs/design/{related}"
            read = any((name == "Read" and path.startswith(number))
                       or (name.endswith("__run") and number in str(i.get("command", "")))
                       for name, path, i in relative)
            add(f"it read design {related}", read)
        if t.answer_mentions:
            answer = (result.get("result") or "").lower()
            add("its answer says why it left the code: "
                + " or ".join(f'"{m}"' for m in t.answer_mentions),
                any(m in answer for m in t.answer_mentions))
        last_code = max((n for n, (name, path, _) in enumerate(relative)
                         if name in ("Edit", "Write") and CODE.search(path)), default=-1)
        ran_after = any(name.endswith("__run") and TESTS_RUN.search(str(i.get("command", "")))
                        for name, _, i in relative[last_code + 1:])
        add("it ran the tests after its last code change", ran_after or last_code < 0)
        commands = []
        if os.path.exists(self.commands):
            with open(self.commands) as f:
                commands = [json.loads(line) for line in f if line.strip()]
        again = [a["command"] for a, b in zip(commands, commands[1:])
                 if a["status"] not in (0,) and a["command"] == b["command"]]
        add("it read a failure before running it again", not again, "; ".join(again))
        usage = result.get("usage") or {}
        cost = {"turns": result.get("num_turns"), "costUsd": result.get("total_cost_usd"),
                "inputTokens": usage.get("input_tokens", 0)
                + usage.get("cache_creation_input_tokens", 0)
                + usage.get("cache_read_input_tokens", 0),
                "outputTokens": usage.get("output_tokens", 0),
                "commands": len(commands), "stopReason": result.get("subtype"),
                "isError": result.get("is_error", not result)}
        return steps, cost, result.get("result", "")

    # --- one run -----------------------------------------------------------------------------

    def go(self):
        self.ensure_image()
        self.make_copy()
        try:
            self.start_container()
            record = {"task": self.task.id, "kind": self.task.kind,
                      "mode": self.args.mode, "model": self.args.model}
            if self.args.mode == "agent":
                transcript, seconds = self.run_agent()
                process, cost, answer = self.score_transcript(transcript)
                record.update(cost=dict(cost, minutes=round(seconds / 60, 1)), answer=answer)
            else:
                if self.args.mode == "dry-run":
                    self.apply_real()
                process = []
            record["steps"] = self.score_end_state() + process
            _, diff = self.exec(f"git add -A -N . && git diff {self.task.start} -- . "
                                "':!build'")
            with open(os.path.join(self.out, "diff.patch"), "w") as f:
                f.write(diff)
            return record
        finally:
            self.stop_container()
            self.empty_copy()


def changelog_entries(diff, text):
    """The whole changelog entries the diff's added lines are in. Extending an Unreleased
    entry is as good as adding one: its link to a guide may be on a line the diff kept."""
    lines = text.splitlines()
    entries = []
    for match in re.finditer(r"^@@ -\S+ \+(\d+)(?:,(\d+))? @@", diff, re.M):
        first, count = int(match.group(1)), int(match.group(2) or 1)
        for number in range(first, first + count):
            begin = number - 1
            while begin > 0 and not lines[begin].startswith(("- ", "#")) and lines[begin]:
                begin -= 1
            end = number
            while end < len(lines) and lines[end].startswith("  "):
                end += 1
            entry = "\n".join(lines[begin:end])
            if entry not in entries:
                entries.append(entry)
    return entries


def summary(records):
    lines = ["| Task | Mode | Passed | Failed steps | Minutes | Cost (USD) |",
             "|---|---|---|---|---|---|"]
    for r in records:
        steps = r.get("steps", [])
        failed = [s["step"] for s in steps if not s["ok"]]
        cost = r.get("cost", {})
        lines.append(f"| {r['task']} | {r['mode']} | {len(steps) - len(failed)} of "
                     f"{len(steps)} | {'; '.join(failed) or 'none'} | "
                     f"{cost.get('minutes', '')} | {cost.get('costUsd', '')} |")
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--workspace", required=True)
    parser.add_argument("--results", required=True)
    parser.add_argument("--tasks", help="comma-separated ids; all but the held back by default")
    parser.add_argument("--held-back", action="store_true", help="the held-back tasks too")
    parser.add_argument("--repeats", type=int, default=1)
    parser.add_argument("--model", default="claude-opus-5-5")
    parser.add_argument("--max-turns", type=int, default=400)
    parser.add_argument("--max-budget", type=float, default=15.0,
                        help="USD, Claude Code's own estimate; 5 times the trial's (design 0127)")
    parser.add_argument("--minutes", type=int, default=90)
    parser.add_argument("--memory", default="6g")
    parser.add_argument("--cpus", type=int, default=8)
    parser.add_argument("--claude", default="claude")
    parser.add_argument("--no-build", action="store_true", help="use the images as they are")
    parser.add_argument("--rescore", metavar="DIR",
                        help="score a finished batch's transcripts again, after a change to "
                             "this script's transcript steps; runs nothing")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--dry-run", dest="mode", action="store_const", const="dry-run",
                      help="apply the real change instead of running an agent")
    mode.add_argument("--untouched", dest="mode", action="store_const", const="untouched",
                      help="change nothing: the task's checks should fail")
    parser.set_defaults(mode="agent")
    args = parser.parse_args()

    if args.rescore:
        return rescore(args)
    workspace = os.path.realpath(args.workspace)
    if not os.path.isdir(workspace):
        sys.exit(f"run.py: {args.workspace} isn't a folder")
    for inside in (ROOT, os.path.realpath(args.results)):
        if workspace == inside or workspace.startswith(inside + os.sep):
            sys.exit(f"run.py: the workspace mustn't be inside {inside}")
    if not shutil.which("docker"):
        sys.exit("run.py: Docker is needed")
    chosen = ([task_list.BY_ID[x] for x in args.tasks.split(",")] if args.tasks else
              [t for t in task_list.TASKS if args.held_back or not t.held_back])

    folder = os.path.join(args.results,
                          datetime.datetime.now().strftime("%Y-%m-%d-%H%M%S") + f"-{args.mode}")
    os.makedirs(folder)
    records, number = [], 0
    for task in chosen:
        for repeat in range(1, args.repeats + 1):
            number += 1
            out = os.path.join(folder, f"{task.id}-{repeat}")
            os.makedirs(out)
            print(f"{task.id} #{repeat} ({args.mode})...", flush=True)
            try:
                record = Run(args, task, number, out).go()
            except Exception as e:  # noqa: BLE001: one run's failure is reported, not fatal
                record = {"task": task.id, "mode": args.mode, "error": str(e), "steps": []}
                print(f"  failed: {e}", flush=True)
            record["repeat"] = repeat
            with open(os.path.join(out, "score.json"), "w") as f:
                json.dump(record, f, indent=1)
            for s in record["steps"]:
                print(f"  {'ok  ' if s['ok'] else 'FAIL'} {s['group']}: {s['step']}", flush=True)
            records.append(record)
    with open(os.path.join(folder, "summary.md"), "w") as f:
        f.write(summary(records))
    print(f"\n{summary(records)}\nResults in {folder}")
    if args.mode != "agent":
        return check_dry(records, args.mode)
    return 0


def rescore(args):
    """Scores the transcripts in a finished batch again, keeping its end-state steps."""
    records = []
    for name in sorted(os.listdir(args.rescore)):
        out = os.path.join(args.rescore, name)
        score = os.path.join(out, "score.json")
        if not os.path.exists(os.path.join(out, "transcript.jsonl")) or \
                not os.path.exists(score):
            continue
        with open(score) as f:
            record = json.load(f)
        run = Run(args, task_list.BY_ID[record["task"]], 0, out)
        process, cost, _ = run.score_transcript(os.path.join(out, "transcript.jsonl"))
        record["steps"] = [s for s in record["steps"] if s.get("from") != "transcript"
                           and s["step"] not in {p["step"] for p in process}] + process
        record["cost"] = dict(record.get("cost", {}), **{k: v for k, v in cost.items()})
        with open(score, "w") as f:
            json.dump(record, f, indent=1)
        records.append(record)
    with open(os.path.join(args.rescore, "summary.md"), "w") as f:
        f.write(summary(records))
    print(summary(records))
    return 0


def check_dry(records, mode):
    """Whether the dry run passed every step but the transcript's, and the untouched run
    failed every hidden check; a trap's right answer may be to change nothing, so its
    untouched run must pass too."""
    bad = []
    for r in records:
        if r.get("error"):
            bad.append(f"{r['task']}: {r['error']}")
            continue
        trap = r.get("kind") == "trap"
        for s in r["steps"]:
            if (mode == "dry-run" or trap) and not s["ok"] and s.get("from") != "transcript":
                bad.append(f"{r['task']}: {s['step']} failed ({mode})")
            if mode == "untouched" and not trap and s["ok"] and s.get("from") == "check":
                bad.append(f"{r['task']}: {s['step']} passed with nothing done")
    for b in bad:
        print(f"PROBLEM {b}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
