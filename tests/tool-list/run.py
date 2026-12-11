#!/usr/bin/env python3
"""The tool-list test (design 0039): small tasks on Sonde's example applications, each given
to a fresh headless Claude Code session that has only Sonde's tools, and scored by a script.

    python3 tests/tool-list/run.py --build build --workspace DIR --results DIR [options]

--workspace is an empty folder the agents run in: trust it once in Claude Code, and keep
it outside any checkout, so no CLAUDE.md is found above it. --results is where each run's
transcript and score go, with a summary.md; keep it out of the repository.

--dry-run runs each task's known route instead of a model, to test the harness and the
checks without spending tokens. Never part of check.py or CI: it needs a signed-in Claude
Code and costs tokens.
"""

import argparse
import datetime
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))  # tests/, for mcptest

from mcptest import StdioClient, initialize, local_listening, text_of  # noqa: E402

import tasks as task_list  # noqa: E402

EXE = ".exe" if os.name == "nt" else ""
ROOT = os.path.dirname(os.path.dirname(HERE))
#: Versions of what the agent sees: "env" for the application, and whether the server's
#: instructions reach the agent. Version B (short descriptions) became Sonde's own list after
#: the first runs (design 0039). N is A without the instructions, as a client that ignores
#: them gives it (design 0072): no_instructions.py takes them out between bridge and client.
VERSIONS = {"A": {"env": {}, "instructions": True},
            "N": {"env": {}, "instructions": False},
            # Design 0088: the project's CLAUDE.md as the template says, and the sonde skill
            # (S). It may load skills, and has no other built-in tool.
            "S": {"env": {}, "instructions": True, "tools": "Skill",
                  "workspace": {"CLAUDE.md": "templates/agent-instructions.md",
                                ".claude/skills/sonde/SKILL.md":
                                    "templates/skills/sonde/SKILL.md"}}}
# Design 0096: the agent's session starts before the application, as in an agent loop. Its
# bridge answers initialize itself, the application starts once Claude Code has set up, and
# the application's instructions come in the first tool result. L is A started so, LS is S.
VERSIONS["L"] = dict(VERSIONS["A"], late=True)
VERSIONS["LS"] = dict(VERSIONS["S"], late=True)
PREAMBLE = ("A Qt application is running, and your tools reach into it. Use them to do the "
            "following. When you are done, give your answer in your final message.\n\n")


class ClaudeFailed(Exception):
    """Claude Code itself failed (signed out, say): every later run would fail too."""


class App:
    """An example application started for one run, and a client of the runner's own."""

    def __init__(self, build, task, version, tag):
        self.build = build
        self.task = task
        self.local = f"tool-list-{os.getpid()}-{tag}"
        self.version = version
        self.proc = None
        self.client = None
        if not VERSIONS[version].get("late"):
            self.start()

    def start(self):
        """Starts the application and the runner's own client, and makes the set-up calls."""
        task = self.task
        env = dict(os.environ)
        for name in ("SONDE_HTTP", "SONDE_URL", "SONDE_TOKEN"):
            env.pop(name, None)
        env.update({"QT_QPA_PLATFORM": "offscreen", "SONDE_LOCAL": self.local})
        env.update(VERSIONS[self.version]["env"])
        env.update(task.env)
        command = [self.program(task.app)] + task_list.expand_args(task.args)
        self.proc = subprocess.Popen(command, env=env, cwd=tempfile.gettempdir(),
                                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        deadline = time.time() + 20
        while not local_listening(self.local):
            if self.proc.poll() is not None or time.time() > deadline:
                raise RuntimeError(f"{task.app} didn't start listening on {self.local}")
            time.sleep(0.1)
        self.client = StdioClient([self.bridge(), self.local], stderr=subprocess.DEVNULL)
        self.client.send(initialize("tool-list-runner"))
        if not self.client.wait(1):
            raise RuntimeError("the runner's own client got no answer to initialize")
        self.client.send({"jsonrpc": "2.0", "method": "notifications/initialized"})
        for tool, arguments in task.setup:
            task_list.sleep_or_call(self, tool, arguments)

    def program(self, path):
        full = os.path.abspath(os.path.join(self.build, path)) + EXE
        if not os.path.isfile(full):
            raise RuntimeError(f"{full} isn't built")
        return full

    def bridge(self):
        return self.program("tools/bridge/sonde-bridge")

    def call(self, tool, arguments=None):
        """The text of a tool's result; raises if it failed."""
        result = self.client.call(tool, arguments or {})
        if result is None:
            raise RuntimeError(f"{tool} didn't answer")
        if result.get("isError"):
            raise RuntimeError(f"{tool} failed: {text_of(result)}")
        return text_of(result)

    def stop(self):
        if self.client:
            self.client.close(5)
        if not self.proc:
            return
        self.proc.terminate()
        try:
            self.proc.wait(5)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait()


def as_pasted(path):
    """The file at @p path (from the checkout), as a user would paste it for this runner:
    without its leading comment, and with the runner's server name for "myapp"."""
    with open(os.path.join(ROOT, path), encoding="utf-8") as f:
        text = f.read()
    if text.startswith("<!--"):
        text = text[text.index("-->") + 3:].lstrip("\n")
    return text.replace("`myapp`", "`sonde`")


def fill_workspace(version, workspace, build):
    """Writes the version's files into the (empty) workspace; returns its top-level entries.

    A CLAUDE.md also says that @p build is this project's build: the advice tells the agent
    to stop if the application isn't from its checkout, and the runner's never is (design
    0088). The same line in every version, so it doesn't favour one."""
    files = VERSIONS[version].get("workspace", {})
    for name, source in files.items():
        target = os.path.join(workspace, name)
        os.makedirs(os.path.dirname(target), exist_ok=True)
        text = as_pasted(source)
        if name == "CLAUDE.md":
            text += (f"\nThis project's build directory is `{os.path.abspath(build)}`: an "
                     "application running from there is this checkout's.\n")
        with open(target, "w", encoding="utf-8") as f:
            f.write(text)
    return {name.split("/")[0] for name in files}


def empty_workspace(workspace, entries):
    for entry in entries:
        path = os.path.join(workspace, entry)
        if os.path.isdir(path):
            shutil.rmtree(path)
        elif os.path.exists(path):
            os.remove(path)


def run_late(app, command, args):
    """Runs Claude Code, and starts the application once Claude Code has set up (its first
    stream-json line), so the bridge has answered for it; returns stdout and stderr."""
    proc = subprocess.Popen(command, cwd=args.workspace, stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE, text=True, encoding="utf-8")
    first = proc.stdout.readline()
    try:
        app.start()
    except Exception:
        proc.kill()
        proc.communicate()
        raise
    try:
        out, err = proc.communicate(timeout=args.timeout)
    except subprocess.TimeoutExpired:
        proc.kill()
        out, _ = proc.communicate()
        err = "timed out"
    return first + out, err


def run_agent(app, task, args, transcript_path):
    """Runs a fresh Claude Code session on the task; returns its stream-json lines."""
    late = VERSIONS[app.version].get("late")
    command, server_args = app.bridge(), (["--reconnect", "--answer-after", "0"] if late
                                          else []) + [app.local]
    if not VERSIONS[app.version]["instructions"]:
        command, server_args = sys.executable, [os.path.join(HERE, "no_instructions.py"),
                                                app.bridge(), app.local]
    config = {"mcpServers": {"sonde": {"type": "stdio", "command": command,
                                       "args": server_args}}}
    config_path = transcript_path + ".mcp.json"
    with open(config_path, "w") as f:
        json.dump(config, f)
    command = [args.claude, "-p", PREAMBLE + task.prompt,
               "--model", args.model,
               "--output-format", "stream-json", "--verbose",
               "--mcp-config", config_path, "--strict-mcp-config",
               # No built-in tools, only Sonde's (and the Skill tool, for versions that
               # give the agent a skill).
               "--tools", VERSIONS[app.version].get("tools", ""),
               "--allowedTools", " ".join(["mcp__sonde"] + VERSIONS[app.version].get(
                   "tools", "").split()),
               "--no-session-persistence"]
    entries = fill_workspace(app.version, args.workspace, args.build)
    try:
        if late:
            out, err = run_late(app, command, args)
        else:
            done = subprocess.run(command, cwd=args.workspace, capture_output=True, text=True,
                                  encoding="utf-8", timeout=args.timeout)
            out, err = done.stdout, done.stderr
    except subprocess.TimeoutExpired as e:
        out = e.stdout.decode() if isinstance(e.stdout, bytes) else (e.stdout or "")
        err = "timed out"
    finally:
        empty_workspace(args.workspace, entries)
    with open(transcript_path, "w", encoding="utf-8") as f:
        f.write(out)
    if err.strip():
        with open(transcript_path + ".stderr", "w", encoding="utf-8") as f:
            f.write(err)
    lines = []
    for line in out.splitlines():
        try:
            lines.append(json.loads(line))
        except json.JSONDecodeError:
            pass
    return lines


def score_transcript(lines):
    """What the agent did: its answer, the Sonde tools it called, failed calls, turns, tokens."""
    calls, failed, pending = [], [], {}
    answer, usage, turns, error = "", {}, 0, False
    late = False  # whether a tool result gave the application's instructions (design 0096)
    for m in lines:
        content = m.get("message", {}).get("content", [])
        if m.get("type") == "assistant" and isinstance(content, list):
            for c in content:
                if c.get("type") == "tool_use":
                    name = c.get("name", "").split("__")[-1]
                    calls.append(name)
                    pending[c.get("id")] = name
        elif m.get("type") == "user" and isinstance(content, list):
            for c in content:
                if c.get("type") == "tool_result" and "Sonde's instructions for this" in str(
                        c.get("content")):
                    late = True
                if c.get("type") == "tool_result" and c.get("is_error"):
                    text = c.get("content")
                    if isinstance(text, list):
                        text = " ".join(x.get("text", "") for x in text if isinstance(x, dict))
                    failed.append({"tool": pending.get(c.get("tool_use_id"), "?"),
                                   "error": str(text)[:300]})
        elif m.get("type") == "result":
            answer = m.get("result") or ""
            usage = m.get("usage") or {}
            turns = m.get("num_turns") or 0
            error = bool(m.get("is_error"))
    if not lines or not any(m.get("type") == "result" for m in lines):
        error = True
    return {"answer": answer, "error": error, "calls": calls, "failed": failed, "turns": turns,
            "lateInstructions": late,
            "tokens": {k: usage.get(k, 0) for k in ("input_tokens", "output_tokens",
                                                     "cache_creation_input_tokens",
                                                     "cache_read_input_tokens")}}


def run_route(app, task):
    """The dry run: the task's known route, its results joined as the "answer"."""
    texts, calls = [], []
    for tool, arguments in task.route:
        calls.append(tool)
        texts.append(task_list.sleep_or_call(app, tool, arguments))
    return {"answer": "\n".join(texts), "calls": calls, "failed": [], "turns": 0, "tokens": {}}


def summarise(results, path):
    rows = ["| Task | Version | Passed | Expected tool used | Calls | Failed calls | Turns | "
            "Tokens in (cache read) / out | Late instructions | Skill loaded |",
            "|---|---|---|---|---|---|---|---|---|---|"]
    for r in results:
        t = r["tokens"]
        rows.append("| {task} | {version} | {ok} | {expected} | {calls} | {failed} | {turns} | "
                    "{inp} ({cached}) / {out} | {late} | {skill} |".format(
                        task=r["task"], version=r["version"], ok="yes" if r["passed"] else "**no**",
                        expected="yes" if r["expectedToolUsed"] else "**no**",
                        calls=len(r["calls"]), failed=len(r["failed"]), turns=r["turns"],
                        inp=t.get("input_tokens", 0) + t.get("cache_creation_input_tokens", 0),
                        cached=t.get("cache_read_input_tokens", 0), out=t.get("output_tokens", 0),
                        late="yes" if r.get("lateInstructions") else "no",
                        skill="yes" if "Skill" in r["calls"] else "no"))
    by_version = {}
    for r in results:
        by_version.setdefault(r["version"], []).append(r["passed"])
    totals = ", ".join(f"{v}: {sum(p)}/{len(p)} passed" for v, p in sorted(by_version.items()))
    with open(path, "w", encoding="utf-8") as f:
        f.write(f"# Tool-list test, {datetime.date.today()}\n\n{totals}\n\n" + "\n".join(rows) + "\n")
    return totals


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--build", required=True, help="the build directory")
    parser.add_argument("--workspace", help="the empty, trusted folder the agents run in")
    parser.add_argument("--results", required=True, help="where transcripts and scores go")
    parser.add_argument("--model", default="claude-haiku-5-5")
    parser.add_argument("--versions", default="A",
                        help="A: as built; N: without the instructions; S: with the template's "
                             "CLAUDE.md and the sonde skill (design 0088); L and LS: A and S "
                             "with the application started after the agent (design 0096); "
                             "several, as A,N")
    parser.add_argument("--tasks", help="comma-separated task ids (default: all)")
    parser.add_argument("--timeout", type=int, default=600, help="seconds a run may take")
    parser.add_argument("--claude", default="claude", help="the claude command")
    parser.add_argument("--dry-run", action="store_true",
                        help="run each task's known route instead of a model")
    args = parser.parse_args()
    if not args.dry_run and not args.workspace:
        parser.error("--workspace is needed unless --dry-run")
    if args.workspace and os.listdir(args.workspace):
        parser.error(f"{args.workspace} isn't empty: the agents must find nothing there")

    chosen = task_list.TASKS
    if args.tasks:
        wanted = args.tasks.split(",")
        chosen = [t for t in task_list.TASKS if t.id in wanted]
        missing = set(wanted) - {t.id for t in chosen}
        if missing:
            parser.error("no such task: " + ", ".join(sorted(missing)))
    versions = args.versions.split(",")
    unknown = set(versions) - set(VERSIONS)
    if unknown:
        parser.error("no such version: " + ", ".join(sorted(unknown)))
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S") + ("-dry" if args.dry_run else "")
    out_dir = os.path.join(args.results, stamp)
    os.makedirs(out_dir)

    results = []
    for task in chosen:
        for version in versions:
            tag = f"{task.id}-{version}"
            print(f"{tag}: ", end="", flush=True)
            app = App(args.build, task, version, tag)
            try:
                if args.dry_run and not app.proc:
                    app.start()
                if args.dry_run:
                    # A check must fail when nothing was done and nothing answered.
                    vacuous, _ = task.check("", app)
                    if vacuous:
                        raise RuntimeError("the check passes with nothing done")
                    run = run_route(app, task)
                else:
                    run = score_transcript(run_agent(app, task, args,
                                                     os.path.join(out_dir, tag + ".jsonl")))
                    if run["error"] and not run["calls"]:
                        raise ClaudeFailed(run["answer"] or "no result; see the transcript")
                passed, why = task.check(run["answer"], app)
            except ClaudeFailed as e:
                print(f"claude failed, so the run stops here: {e}")
                task_list.remove_created_files()
                return 2
            except Exception as e:  # a broken task or harness: say so, and go on
                run = {"answer": "", "calls": [], "failed": [], "turns": 0, "tokens": {},
                       "lateInstructions": False}
                passed, why = False, f"harness error: {e}"
            finally:
                if args.workspace and os.listdir(args.workspace):
                    # The agents have no file tools, so this shouldn't happen; deleting
                    # what is in someone's folder is theirs to do, so only say so.
                    print(f"(the workspace isn't empty now: {os.listdir(args.workspace)}) ",
                          end="")
                app.stop()
            record = dict(run, task=task.id, version=version, passed=passed, why=why,
                          expectedToolUsed=bool(set(run["calls"]) & set(task.tools)))
            results.append(record)
            with open(os.path.join(out_dir, tag + ".json"), "w", encoding="utf-8") as f:
                json.dump(record, f, indent=1)
            print(("passed" if passed else "FAILED: " + why), flush=True)

    task_list.remove_created_files()
    totals = summarise(results, os.path.join(out_dir, "summary.md"))
    print(f"{totals}. Results in {out_dir}")
    return 0 if all(r["passed"] for r in results) or not args.dry_run else 1


if __name__ == "__main__":
    sys.exit(main())
