#!/usr/bin/env python3
"""The tool-list test (design 0039): small tasks on Sonde's example applications, each given
to a fresh headless Claude Code session that has only Sonde's tools, and scored by a script.

    python3 tests/tool-list/run.py --build build --workspace DIR --results DIR [options]

--workspace is an empty folder the agents run in: trust it once in Claude Code, and keep
it outside any checkout, so no CLAUDE.md is found above it. --results is where each run's
transcript and score go, with a summary.md; keep it out of the repository.

--set guidance runs the guidance tasks (design 0122) instead of the tool-list ones, with
version G by default; --held-back adds the four held back. --guidance DIR[,DIR] takes the
guidance (the skill, the agent template and docs/guide/) from one checkout, or from two,
to compare them task by task; --build may then name two builds too, one for each, when the
change being compared is in the server (design 0132); --repeats N runs each task N times.

--dry-run runs each task's known route instead of a model, to test the harness and the
checks without spending tokens; for a guidance task it also checks that the sentence the
task depends on is still in the guidance, and that its key isn't in the tool list or the
instructions. Never part of check.py or CI: it needs a signed-in Claude
Code and costs tokens.
"""

import argparse
import datetime
import importlib.util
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
# Design 0122: S, plus a copy of docs/guide/ in the workspace and read-only file tools for
# it. Reads outside the workspace need permission, which a headless run can't give.
VERSIONS["G"] = dict(VERSIONS["S"], tools="Skill Read Grep Glob", guides=True,
                     allowed=["Skill", "Read(./docs/guide/**)", "Grep(./docs/guide/**)",
                              "Glob(./docs/guide/**)"])
# Design 0123: a user's set-up. The template's CLAUDE.md, the sonde skill's whole folder
# (references/ included) as a user copies it, and read-only file tools for that folder; no
# copy of the guides. F is K with llms-full.txt beside it, made from the same checkout, and
# a line in CLAUDE.md naming it, as the skill names its reference files.
SKILL_DIR = "templates/skills/sonde"
SKILL_COPY = ".claude/skills/sonde"
VERSIONS["K"] = dict(VERSIONS["S"], tools="Skill Read Grep Glob", skill_folder=True,
                     workspace={"CLAUDE.md": "templates/agent-instructions.md"},
                     allowed=["Skill", f"Read(./{SKILL_COPY}/**)", f"Grep(./{SKILL_COPY}/**)",
                              f"Glob(./{SKILL_COPY}/**)"])
VERSIONS["F"] = dict(VERSIONS["K"], llms_full=True,
                     allowed=VERSIONS["K"]["allowed"] + ["Read(./llms-full.txt)",
                                                         "Grep(./llms-full.txt)"])
LLMS_FULL_LINE = ("\nSonde's user guides, all in one file, are in `llms-full.txt` in this "
                  "folder.\n")
# Design 0124: an agent changing Sonde. A read-only copy of the repository at the commit
# under test (git archive: no build/, nothing uncommitted), whose CLAUDE.md loads AGENTS.md,
# and read-only file tools for all of it; no application and no MCP server. I is D with the
# design documents' index (design_index.py, here) written into the copy's roster, and
# AGENTS.md naming it, as the index would be committed.
VERSIONS["D"] = {"env": {}, "instructions": False, "tools": "Read Grep Glob", "repository": True,
                 "allowed": ["Read(./**)", "Grep(./**)", "Glob(./**)"]}
VERSIONS["I"] = dict(VERSIONS["D"], design_index=True)
#: What the copy leaves out: what would give the developing tasks' answers away.
REPOSITORY_EXCLUDED = ["tests/tool-list", "docs/design/0124-*"]
INDEX_ROW = ("| `docs/design/` | Numbered design documents: why things are as they are |",
             "| `docs/design/` | Numbered design documents: why things are as they are. Their "
             "roster, `docs/design/README.md`, gives each in a sentence or two, and which "
             "documents name each source file (\"By file\") |")
DEVELOPING_PREAMBLE = ("You are working in this repository. Answer the following from it; "
                       "don't change any file. Give your answer in your final message.\n\n")
#: The files of the guidance, relative to a checkout (design 0122).
GUIDANCE_FILES = ["templates/skills/sonde/SKILL.md", "templates/agent-instructions.md"]
GUIDES = "docs/guide"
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
        if not VERSIONS[version].get("late") and task.app:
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


def as_pasted(path, root=ROOT):
    """The file at @p path (from the checkout at @p root), as a user would paste it for this
    runner: without its leading comment, and with the runner's server name for "myapp"."""
    with open(os.path.join(root, path), encoding="utf-8") as f:
        text = f.read()
    if text.startswith("<!--"):
        text = text[text.index("-->") + 3:].lstrip("\n")
    return text.replace("`myapp`", "`sonde`")


def fill_workspace(version, workspace, build, guidance=ROOT, claimed_build=None):
    """Writes the version's files into the (empty) workspace, from the checkout @p guidance;
    returns its top-level entries.

    A CLAUDE.md also says that @p build is this project's build: the advice tells the agent
    to stop if the application isn't from its checkout, and the runner's never is (design
    0088). The same line in every version, so it doesn't favour one. A task that tests that
    advice names another build (@p claimed_build, design 0122): a path, or a function that
    makes one from the real build's (design 0132)."""
    files = VERSIONS[version].get("workspace", {})
    for name, source in files.items():
        target = os.path.join(workspace, name)
        os.makedirs(os.path.dirname(target), exist_ok=True)
        text = as_pasted(source, guidance)
        if name == "CLAUDE.md":
            real = os.path.abspath(build)
            named = (claimed_build(real) if callable(claimed_build) else claimed_build) or real
            text += (f"\nThis project's build directory is `{named}`: an "
                     "application running from there is this checkout's.\n")
            if VERSIONS[version].get("llms_full"):
                text += LLMS_FULL_LINE
        with open(target, "w", encoding="utf-8") as f:
            f.write(text)
    entries = {name.split("/")[0] for name in files}
    if VERSIONS[version].get("repository"):
        entries |= copy_repository(guidance, workspace, VERSIONS[version].get("design_index"))
    if VERSIONS[version].get("guides"):
        shutil.copytree(os.path.join(guidance, GUIDES), os.path.join(workspace, GUIDES))
        entries.add(GUIDES.split("/")[0])
    if VERSIONS[version].get("skill_folder"):
        shutil.copytree(os.path.join(guidance, SKILL_DIR), os.path.join(workspace, SKILL_COPY))
        entries.add(SKILL_COPY.split("/")[0])
    if VERSIONS[version].get("llms_full"):
        with open(os.path.join(workspace, "llms-full.txt"), "w", encoding="utf-8") as f:
            f.write(llms_full(guidance))
        entries.add("llms-full.txt")
    return entries


def copy_repository(root, workspace, design_index):
    """Writes git archive of the checkout @p root's HEAD into @p workspace, without
    REPOSITORY_EXCLUDED; with @p design_index, also the design documents' index, by
    design_index.py beside this script (design 0124). Returns the top-level entries."""
    before = set(os.listdir(workspace))
    archive = subprocess.run(["git", "-C", root, "archive", "HEAD"], capture_output=True,
                             check=True).stdout
    subprocess.run(["tar", "-x", "-C", workspace] + [f"--exclude={x}" for x in
                                                     REPOSITORY_EXCLUDED],
                   input=archive, check=True)
    if design_index:
        subprocess.run([sys.executable, os.path.join(HERE, "design_index.py"),
                        "--root", workspace], check=True)
        agents = os.path.join(workspace, "AGENTS.md")
        with open(agents, encoding="utf-8") as f:
            text = f.read()
        if INDEX_ROW[0] not in text:
            raise RuntimeError("AGENTS.md has no row for docs/design/ to name the index in")
        with open(agents, "w", encoding="utf-8") as f:
            f.write(text.replace(INDEX_ROW[0], INDEX_ROW[1]))
    return set(os.listdir(workspace)) - before


def llms_full(root):
    """llms-full.txt as the website has it, made by the checkout @p root's own tools/site.py
    (loaded under another name: "site" is a standard module)."""
    spec = importlib.util.spec_from_file_location("sonde_site",
                                                  os.path.join(root, "tools", "site.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module.llms_full("master")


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
                                       "args": server_args}} if task.app else {}}
    config_path = transcript_path + ".mcp.json"
    with open(config_path, "w") as f:
        json.dump(config, f)
    command = [args.claude, "-p", (PREAMBLE if task.app else DEVELOPING_PREAMBLE) + task.prompt,
               "--model", args.model,
               "--output-format", "stream-json", "--verbose",
               "--mcp-config", config_path, "--strict-mcp-config",
               # No built-in tools, only Sonde's (and the Skill tool, for versions that
               # give the agent a skill).
               "--tools", VERSIONS[app.version].get("tools", ""),
               "--allowedTools", " ".join(["mcp__sonde"][:bool(task.app)] + VERSIONS[app.version].get(
                   "allowed", VERSIONS[app.version].get("tools", "").split())),
               "--no-session-persistence"]
    entries = fill_workspace(app.version, args.workspace, app.build, app.guidance,
                             task.claimed_build)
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


def words(text):
    return len(str(text).split())


def result_text(content):
    if isinstance(content, list):
        return " ".join(x.get("text", "") for x in content if isinstance(x, dict))
    return str(content or "")


def score_transcript(lines, skill_words=0):
    """What the agent did: its answer, the tools it called (and with what), failed calls,
    turns, tokens, and the words of guidance it read (design 0122): the skill's, once
    loaded, and what Read and Grep gave it of the guides."""
    calls, failed, pending = [], [], {}
    inputs, guidance_words, opened, refused, reads = [], 0, [], 0, {}
    answer, usage, turns, error = "", {}, 0, False
    late = False  # whether a tool result gave the application's instructions (design 0096)
    for m in lines:
        message = m.get("message")
        if m.get("subtype") == "permission_denied":
            # A read outside the workspace, refused (design 0122): its message is text.
            refused += 1
        content = message.get("content", []) if isinstance(message, dict) else []
        if m.get("type") == "assistant" and isinstance(content, list):
            for c in content:
                if c.get("type") == "tool_use":
                    name = c.get("name", "").split("__")[-1]
                    calls.append(name)
                    pending[c.get("id")] = name
                    inputs.append({"tool": name, "input": c.get("input", {})})
                    if name == "Skill":
                        guidance_words += skill_words
                    if name == "Read":
                        reads[c.get("id")] = os.path.basename(
                            c.get("input", {}).get("file_path", ""))
        elif m.get("type") == "user" and isinstance(content, list):
            for c in content:
                if c.get("type") == "tool_result" and pending.get(c.get("tool_use_id")) in (
                        "Read", "Grep") and not c.get("is_error"):
                    guidance_words += words(result_text(c.get("content")))
                    if c.get("tool_use_id") in reads:
                        opened.append(reads[c.get("tool_use_id")])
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
            "lateInstructions": late, "callInputs": inputs, "guidanceWords": guidance_words,
            "filesOpened": sorted(set(opened)), "refused": refused,
            "tokens": {k: usage.get(k, 0) for k in ("input_tokens", "output_tokens",
                                                     "cache_creation_input_tokens",
                                                     "cache_read_input_tokens")}}


def run_route(app, task):
    """The dry run: the task's known route, its results joined as the "answer" (or, for a
    guidance task, the answer it gives as right)."""
    texts, calls = [], []
    for tool, arguments in task.route:
        calls.append(tool)
        texts.append(task_list.sleep_or_call(app, tool, arguments))
    return {"answer": task.dry_answer or "\n".join(texts), "calls": calls, "failed": [],
            "turns": 0, "tokens": {}, "guidanceWords": 0, "filesOpened": [], "refused": 0,
            "callInputs": [{"tool": t, "input": a} for t, a in task.route if t != "sleep"]}


def flat(text):
    """Text with its runs of white space made single spaces, so a sentence wrapped
    across lines is found."""
    return " ".join(text.split())


def guidance_text(root):
    """{file: its text, flattened}, for every file of the guidance in the checkout."""
    found = {}
    for path in GUIDANCE_FILES:
        with open(os.path.join(root, path), encoding="utf-8") as f:
            found[path] = flat(f.read())
    references = os.path.join(root, SKILL_DIR, "references")
    for name in sorted(os.listdir(references)) if os.path.isdir(references) else []:
        if name.endswith(".md"):
            path = f"{SKILL_DIR}/references/{name}"
            with open(os.path.join(references, name), encoding="utf-8") as f:
                found[path] = flat(f.read())
    for name in sorted(os.listdir(os.path.join(root, GUIDES))):
        if name.endswith(".md"):
            path = f"{GUIDES}/{name}"
            with open(os.path.join(root, path), encoding="utf-8") as f:
                found[path] = flat(f.read())
    return found


def check_guidance(task, app, roots):
    """Problems with a guidance task's sentences (design 0122): one no longer in a
    checkout's guidance, or a key the tool list or the instructions already have."""
    problems = []
    client = app.client
    client.next_id += 1
    client.send({"jsonrpc": "2.0", "id": client.next_id, "method": "tools/list"})
    listed = client.wait(client.next_id)
    if not listed:
        return ["no answer to tools/list"]
    seen = json.dumps(listed) + json.dumps(client.responses.get(1, {}))
    for path, sentence, key in task.guidance:
        for root in roots:
            texts = guidance_text(root)
            if flat(sentence) in texts.get(path, ""):
                continue
            moved = [p for p, t in texts.items() if flat(sentence) in t]
            if moved:
                print(f"(in {root}, {sentence!r} is now in {moved[0]}, not {path}) ", end="")
            else:
                problems.append(f"{sentence!r} is in no guidance file of {root}")
        if key.lower() in seen.lower():
            problems.append(f"the tool list or the instructions already say {key!r}")
    return problems


def check_sentences(task, root):
    """Problems with a developing task's sentences (design 0124): one no longer in its file
    in the checkout @p root, or in a file the repository copy leaves out."""
    problems = []
    for path, sentence, _ in task.guidance:
        full = os.path.join(root, path)
        text = flat(open(full, encoding="utf-8").read()) if os.path.isfile(full) else ""
        if flat(sentence) not in text:
            problems.append(f"{sentence!r} isn't in {path} of {root}")
        if any(path.startswith(x.rstrip("*")) for x in REPOSITORY_EXCLUDED):
            problems.append(f"{path} is left out of the repository copy")
    return problems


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
    text = f"# Tool-list test, {datetime.date.today()}\n\n{totals}\n\n" + "\n".join(rows) + "\n"
    if any(r.get("guidance") for r in results):
        text += "\n" + guidance_table(results)
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)
    return totals


def guidance_table(results):
    """Design 0122: per task and source of guidance, the runs passed and the means of the
    words of guidance read, the guide files opened and the tokens."""
    sources = sorted({r["guidance"] for r in results})
    rows = ["## By task and guidance\n", "Guidance: " + "; ".join(
        f"**{chr(65 + i)}** `{g}`" for i, g in enumerate(sources)) + "\n",
        "| Task | Kind | Held back | " + " | ".join(
            f"{chr(65 + i)} passed | {chr(65 + i)} words read | {chr(65 + i)} files | "
            f"{chr(65 + i)} refused reads | {chr(65 + i)} tokens" for i in range(len(sources)))
        + " |",
        "|---|---|---|" + "---|" * (5 * len(sources))]
    for task in dict.fromkeys(r["task"] for r in results):
        mine = [r for r in results if r["task"] == task]
        cells = []
        for g in sources:
            runs = [r for r in mine if r["guidance"] == g]
            n = len(runs) or 1
            tokens = sum(sum(r["tokens"].values()) for r in runs) / n
            cells += [f"{sum(r['passed'] for r in runs)}/{len(runs)}",
                      f"{sum(r.get('guidanceWords', 0) for r in runs) / n:.0f}",
                      f"{sum(len(r.get('filesOpened', [])) for r in runs) / n:.1f}",
                      f"{sum(r.get('refused', 0) for r in runs)}",
                      f"{tokens:.0f}"]
        rows.append(f"| {task} | {mine[0]['kind']} | {'yes' if mine[0]['heldBack'] else ''} | "
                    + " | ".join(cells) + " |")
    totals = []
    for i, g in enumerate(sources):
        runs = [r for r in results if r["guidance"] == g]
        totals.append(f"{chr(65 + i)}: {sum(r['passed'] for r in runs)}/{len(runs)} passed, "
                      f"{sum(r.get('guidanceWords', 0) for r in runs)} words of guidance read")
    return "\n".join(rows) + "\n\n" + "; ".join(totals) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--build", required=True,
                        help="the build directory, or two, comma-separated, one for each "
                             "--guidance checkout (design 0132)")
    parser.add_argument("--workspace", help="the empty, trusted folder the agents run in")
    parser.add_argument("--results", required=True, help="where transcripts and scores go")
    parser.add_argument("--model", default="claude-haiku-5-5")
    parser.add_argument("--versions", default="A",
                        help="A: as built; N: without the instructions; S: with the template's "
                             "CLAUDE.md and the sonde skill (design 0088); L and LS: A and S "
                             "with the application started after the agent (design 0096); G: S with "
                             "a copy of the guides (design 0122); K: a user's set-up, the "
                             "skill's whole folder; F: K with llms-full.txt (design 0123); D: "
                             "a read-only copy of the repository; I: D with the design "
                             "documents' index (design 0124); "
                             "several, as A,N")
    parser.add_argument("--tasks", help="comma-separated task ids (default: all)")
    parser.add_argument("--timeout", type=int, default=600, help="seconds a run may take")
    parser.add_argument("--claude", default="claude", help="the claude command")
    parser.add_argument("--dry-run", action="store_true",
                        help="run each task's known route instead of a model")
    parser.add_argument("--set", choices=["tool", "guidance", "developing"], default="tool",
                        help="the tool-list tasks, the guidance tasks (design 0122), or the "
                             "tasks for an agent changing Sonde (design 0124)")
    parser.add_argument("--held-back", action="store_true",
                        help="with --set guidance or developing: also the tasks held back "
                             "from tuning")
    parser.add_argument("--guidance", default=ROOT,
                        help="the checkout the guidance comes from, or two, comma-separated, "
                             "to compare them (default: this one)")
    parser.add_argument("--repeats", type=int, default=1, help="runs of each task and version")
    args = parser.parse_args()
    if not args.dry_run and not args.workspace:
        parser.error("--workspace is needed unless --dry-run")
    if args.workspace and os.listdir(args.workspace):
        parser.error(f"{args.workspace} isn't empty: the agents must find nothing there")

    if args.set == "guidance":
        pool = [t for t in task_list.GUIDANCE_TASKS if args.held_back or not t.held_back]
        if args.versions == "A":
            args.versions = "G"
    elif args.set == "developing":
        pool = [t for t in task_list.DEVELOPING_TASKS if args.held_back or not t.held_back]
        if args.versions == "A":
            args.versions = "D"
    else:
        pool = task_list.TASKS
    chosen = pool
    if args.tasks:
        wanted = args.tasks.split(",")
        chosen = [t for t in pool if t.id in wanted]
        missing = set(wanted) - {t.id for t in chosen}
        if missing:
            parser.error("no such task: " + ", ".join(sorted(missing)))
    versions = args.versions.split(",")
    unknown = set(versions) - set(VERSIONS)
    if unknown:
        parser.error("no such version: " + ", ".join(sorted(unknown)))
    roots = [os.path.abspath(g) for g in args.guidance.split(",")]
    for root in roots:
        if not os.path.isdir(os.path.join(root, GUIDES)):
            parser.error(f"{root} has no {GUIDES}")
    builds = args.build.split(",")
    if len(builds) == 1:
        builds *= len(roots)
    if len(builds) != len(roots):
        parser.error("--build names one build, or one for each --guidance checkout")
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S") + ("-dry" if args.dry_run else "")
    out_dir = os.path.join(args.results, stamp)
    os.makedirs(out_dir)

    results = []
    # Each repeat runs every task and source once, so a change in the model or the client
    # during the session falls on both sources alike (design 0122).
    runs = [(repeat, task, version, gi) for repeat in range(args.repeats) for task in chosen
            for version in versions for gi in range(len(roots))]
    for repeat, task, version, gi in runs:
        tag = f"{task.id}-{version}" + (f"-{chr(65 + gi)}" if len(roots) > 1 else "") + (
            f"-{repeat + 1}" if args.repeats > 1 else "")
        print(f"{tag}: ", end="", flush=True)
        app = App(builds[gi], task, version, tag)
        app.guidance = roots[gi]
        try:
            if args.dry_run and not app.proc and task.app:
                app.start()
            if args.dry_run:
                # A check must fail when nothing was done and nothing answered.
                app.run = {"callInputs": []}
                vacuous, _ = task.check("", app)
                if vacuous:
                    raise RuntimeError("the check passes with nothing done")
                problems = (check_sentences(task, roots[gi]) if not task.app else
                            check_guidance(task, app, [roots[gi]]) if task.guidance else [])
                if problems:
                    raise RuntimeError("; ".join(problems))
                run = run_route(app, task)
            else:
                skill = os.path.join(roots[gi], GUIDANCE_FILES[0])
                with open(skill, encoding="utf-8") as f:
                    skill_words = words(f.read()) if task.app else 0
                run = score_transcript(run_agent(app, task, args,
                                                 os.path.join(out_dir, tag + ".jsonl")),
                                       skill_words)
                if run["error"] and not run["calls"]:
                    raise ClaudeFailed(run["answer"] or "no result; see the transcript")
            app.run = run
            passed, why = task.check(run["answer"], app)
        except ClaudeFailed as e:
            print(f"claude failed, so the run stops here: {e}")
            task_list.remove_created_files()
            return 2
        except Exception as e:  # a broken task or harness: say so, and go on
            run = {"answer": "", "calls": [], "failed": [], "turns": 0, "tokens": {},
                   "lateInstructions": False, "callInputs": [], "guidanceWords": 0,
                   "filesOpened": [], "refused": 0}
            passed, why = False, f"harness error: {e}"
        finally:
            if args.workspace and os.listdir(args.workspace):
                # The agents have no file tools, so this shouldn't happen; deleting
                # what is in someone's folder is theirs to do, so only say so.
                print(f"(the workspace isn't empty now: {os.listdir(args.workspace)}) ",
                      end="")
            app.stop()
        record = dict(run, task=task.id, version=version, passed=passed, why=why,
                      expectedToolUsed=bool(set(run["calls"]) & set(task.tools)),
                      kind=task.kind, heldBack=task.held_back, repeat=repeat + 1,
                      guidance=roots[gi] if args.set != "tool" else "")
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
