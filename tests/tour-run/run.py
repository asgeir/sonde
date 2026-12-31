#!/usr/bin/env python3
"""The tour with an agent as the user (design 0076): two headless Claude Code sessions take
the guided tour with no person. The guide follows examples/tour/TOUR.md; the user sees the
screen only in screenshots and acts only through X, in a container with a window manager.

    python3 tests/tour-run/run.py [--guide-model M] [--user-model M] [--out DIR]

Builds the sonde-dev image and this folder's image, starts the container (no network, no
capabilities, --rm), copies the tour into a fresh folder outside the checkout whose
../../build/sonde runs the real sonde in the container, and relays the two agents' messages
until the guide stops the application, the user says [stop], or a limit is reached. Then it
asks each for feedback. Everything goes to build-tour-run/<time>/: both transcripts, the
conversation, Sonde's trace, the application's log, the screenshots and the feedback.

Never part of check.py or CI: it needs Docker and a signed-in Claude Code, and costs tokens.
"""

import argparse
import datetime
import json
import os
import queue
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import traceback

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
HERE = os.path.join(ROOT, "tests", "tour-run")
IMAGE = "sonde-tour-run"
TOUR_IN_CONTAINER = "/home/app/sonde/examples/tour"
SONDE_IN_CONTAINER = "/home/app/build/sonde"
# Without the maintainer's own settings and CLAUDE.md: each agent starts as a new user's does.
CLEAN = ["--setting-sources", "project,local"]
TURN_TIMEOUT = 20 * 60  # a guide's turn may wait ten minutes on a hand-over

USERS = {
    "newcomer": (
        "You are playing a person in a test of a guided tour; play them faithfully.\n\n"
        "Who you are: a Qt developer. You have just built Sonde, a library that lets an AI "
        "agent look inside a running Qt application and drive it, and you are in a terminal "
        "with your AI agent, which you are about to ask for a tour of what Sonde can do. You "
        "have set aside an hour for it and want to see the whole tour, unless it gets stuck. "
        "You don't know Sonde's tools or how the tour goes.\n\n"
        "What you can do: the messages you get are what your agent writes in the terminal; "
        "what you answer is what you type back. Write it as your message: type_text is for "
        "typing in the application, and your agent never sees what it types in the terminal. "
        "As in a terminal, the agent's messages include a line for "
        "each tool call the agent made (marked with \u23fa), in order with its text; the "
        "calls' answers aren't shown. You see your screen only with the screenshot tool, and act on it only "
        "with the mouse and keyboard tools, as a person would. Typing your answer happens in "
        "the terminal window, so after you answer, that window is the active one.\n\n"
        "How to behave: curious. Choose what interests you when "
        "offered a choice. When the agent offers you a turn at the application, take it "
        "most of the time, and do it on screen. Look at the screen when the agent says "
        "something should have changed. Before you say what is or isn't on your screen, take "
        "a screenshot: the last one you saw may be from before the agent acted. Ask when "
        "something is unclear; say so when "
        "something doesn't match what you see. Keep your answers short, as typed in a "
        "terminal. Never claim to have seen what you haven't. If you have had enough, or "
        "the tour seems stuck, say so and end your message with [stop]. That ends the test "
        "at once: while you still want the agent to do something, leave it out."),
}

FIRST_USER_PROMPT = ("The test starts now. Write your first message to your agent: ask it for "
                     "the tour.")
HANDOVER_NOTE = ("\n\n[Your agent has handed you control of the application and is waiting "
                 "until you hand it back with the button on the panel in its window. It "
                 "can't read what you type until then. Do what it asked on screen, then "
                 "press the button. Your message now is what you type meanwhile, if "
                 "anything.]")
GUIDE_FEEDBACK = (
    "The tour is over. It was a test run: another agent played the user, through the screen. "
    "For Sonde's maintainers, give your feedback on the tour and on Sonde, in this form:\n"
    "1. What hindered you, most costly first: confusing instructions, tools that didn't do "
    "what you expected, steps that failed.\n"
    "2. Tool errors, and replies that were too large or unclear, with the tool's name.\n"
    "3. What helped.\nBe concrete, and say which chapter.")
USER_FEEDBACK = (
    "The tour is over; thank you for playing the user. Still as that user, give your "
    "feedback for the people who wrote the tour:\n"
    "1. What was clear.\n2. What wasn't, and where you lost track.\n"
    "3. What you saw on screen that the agent didn't mention, or that didn't match what it "
    "said.\n4. What you would change.\nBe concrete, and say which part of the tour.")


class Agent:
    """A headless Claude Code session kept open with streaming JSON in and out."""

    def __init__(self, name, command, cwd, transcript):
        self.name = name
        self.events = queue.Queue()
        self.transcript = open(transcript, "w", encoding="utf-8")
        self.stderr = open(transcript + ".stderr", "w", encoding="utf-8")
        self.proc = subprocess.Popen(command, cwd=cwd, stdin=subprocess.PIPE,
                                     stdout=subprocess.PIPE, stderr=self.stderr, text=True,
                                     encoding="utf-8", bufsize=1)
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self):
        for line in self.proc.stdout:
            self.transcript.write(line)
            self.transcript.flush()
            try:
                self.events.put(json.loads(line))
            except json.JSONDecodeError:
                pass
        self.events.put(None)

    def send(self, text):
        message = {"type": "user", "message": {"role": "user", "content": text}}
        self.proc.stdin.write(json.dumps(message) + "\n")
        self.proc.stdin.flush()

    def next_event(self, deadline):
        try:
            event = self.events.get(timeout=max(0.0, deadline - time.time()))
        except queue.Empty:
            raise TimeoutError(f"{self.name}'s turn took too long") from None
        if event is None:
            raise RuntimeError(f"{self.name}'s session ended; see its .stderr")
        return event

    def close(self):
        try:
            self.proc.stdin.close()
            self.proc.wait(30)
        except (OSError, subprocess.TimeoutExpired):
            self.proc.kill()
        self.transcript.close()
        self.stderr.close()


def call_line(name, arguments):
    """A tool call as one line, as Claude Code's terminal shows it."""
    if name == "Bash":
        shown = arguments.get("command", "")
    elif name.startswith("mcp__"):
        _, server, tool = name.split("__", 2)
        name = f"{server} - {tool}"
        shown = json.dumps(arguments, ensure_ascii=False)
    else:
        shown = arguments.get("file_path") or arguments.get("pattern") or ""
    shown = " ".join(shown.split())
    if len(shown) > 100:
        shown = shown[:99] + "\u2026"
    return f"\u23fa {name}({shown})"


class Turn:
    """What an agent did in one turn: its text and tool calls in order, and the result."""

    def __init__(self):
        self.parts = []  # what the terminal shows: text, and a line for each call
        self.calls = []  # (name, input)
        self.result = {}

    @property
    def text(self):
        return "\n\n".join(p for p in self.parts if p.strip())


def take_turn(agent, prompt, on_tool_result=None):
    """Sends a prompt and reads until the turn's result. on_tool_result(turn, name, input,
    is_error) is called as each tool's result arrives, while the turn goes on."""
    agent.send(prompt)
    turn, pending = Turn(), {}
    deadline = time.time() + TURN_TIMEOUT
    while True:
        event = agent.next_event(deadline)
        kind = event.get("type")
        message = event.get("message")  # some events carry it as text
        content = message.get("content", []) if isinstance(message, dict) else []
        if kind == "assistant" and isinstance(content, list):
            for c in content:
                if c.get("type") == "text":
                    turn.parts.append(c.get("text", ""))
                elif c.get("type") == "tool_use":
                    call = (c.get("name", ""), c.get("input") or {})
                    turn.calls.append(call)
                    turn.parts.append(call_line(*call))
                    pending[c.get("id")] = call
        elif kind == "user" and isinstance(content, list) and on_tool_result:
            for c in content:
                if c.get("type") == "tool_result" and c.get("tool_use_id") in pending:
                    name, arguments = pending.pop(c.get("tool_use_id"))
                    on_tool_result(turn, name, arguments, bool(c.get("is_error")))
        elif kind == "system" and event.get("subtype") == "permission_denied":
            # A person would have been asked; here it is refused. Keep it in the record.
            turn.parts.append(f"(refused: {event.get('tool_name')}: {message})")
        elif kind == "result":
            turn.result = event
            if event.get("is_error"):
                # Such as a login that has expired: passing it to the other agent as a
                # message would run every exchange on nothing.
                raise RuntimeError(f"a turn failed: {(event.get('result') or '')[:200]}")
            return turn


class Run:
    def __init__(self, args):
        self.args = args
        stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
        self.out = os.path.abspath(args.out or os.path.join(ROOT, "build-tour-run", stamp))
        os.makedirs(os.path.join(self.out, "trace"), exist_ok=True)
        os.chmod(os.path.join(self.out, "trace"), 0o777)
        self.container = f"sonde-tour-run-{os.getpid()}"
        # Outside any checkout, so the guide finds the tour's CLAUDE.md and no other.
        self.work = os.path.realpath(tempfile.mkdtemp(prefix="sonde-tour-run-"))
        self.tour = os.path.join(self.work, "examples", "tour")
        self.conversation = open(os.path.join(self.out, "conversation.md"), "w",
                                 encoding="utf-8")
        self.started = time.time()
        self.held = []  # what the user typed while it had control
        self.stolen = []  # when the guide's tools took the keyboard from the terminal

    # The pieces

    def build_images(self):
        # sonde-dev builds only the bridge and two demos by default (design 0162); the tour
        # needs the sonde command and the rest, so all of it, without the unit tests.
        for dockerfile, tag, args in (
                ("examples/docker/Dockerfile", "sonde-dev", ["--build-arg", "TARGETS=all"]),
                ("tests/tour-run/Dockerfile", IMAGE, [])):
            print(f"building {tag}...", flush=True)
            done = subprocess.run(["docker", "build", "-f", os.path.join(ROOT, dockerfile),
                                   *args, "-t", tag, ROOT], capture_output=True, text=True)
            if done.returncode != 0:
                raise RuntimeError((done.stdout + done.stderr)[-4000:])

    def make_workspace(self):
        files = subprocess.run(["git", "ls-files", "examples/tour"], cwd=ROOT, check=True,
                               capture_output=True, text=True).stdout.split()
        for path in files:
            target = os.path.join(self.work, path)
            os.makedirs(os.path.dirname(target), exist_ok=True)
            shutil.copy2(os.path.join(ROOT, path), target)
        # ../../build/sonde: the real sonde, in the container, in the same folder there.
        os.makedirs(os.path.join(self.work, "build"))
        wrapper = os.path.join(self.work, "build", "sonde")
        with open(wrapper, "w") as f:
            f.write(f"""#!/bin/sh
# The tour run's sonde (design 0076): runs the real one in the container, in the same folder.
here=$(pwd -P)
case "$here" in
    {self.tour}*) folder="{TOUR_IN_CONTAINER}${{here#{self.tour}}}" ;;
    *) folder="{TOUR_IN_CONTAINER}" ;;
esac
exec docker exec -i -w "$folder" {self.container} {SONDE_IN_CONTAINER} "$@"
""")
        os.chmod(wrapper, 0o755)
        os.makedirs(os.path.join(self.work, "user"))

    def start_container(self):
        subprocess.run([
            "docker", "run", "-d", "--rm", "--name", self.container, "--init",
            "--network", "none", "--cap-drop", "ALL", "--security-opt", "no-new-privileges",
            "--memory", "4g", "--cpus", "4", "--pids-limit", "1024",
            "-v", f"{self.tour}:{TOUR_IN_CONTAINER}",
            "-v", f"{os.path.join(self.out, 'trace')}:/out",
            "-e", "SONDE_TRACE=/out/trace.jsonl",
            IMAGE], check=True, capture_output=True)
        deadline = time.time() + 30
        # Ready when Openbox has made the terminal the active window.
        while self.exec("xdotool", "getactivewindow").returncode != 0:
            if time.time() > deadline:
                # What the desktop said, which goes with the container once it ends (--rm).
                state = subprocess.run(["docker", "inspect", "-f", "{{.State.Status}}",
                                        self.container], capture_output=True, text=True)
                log = subprocess.run(["docker", "logs", "--tail", "20", self.container],
                                     capture_output=True, text=True)
                raise RuntimeError("the container's desktop didn't start; the container is "
                                   f"{(state.stdout or state.stderr).strip()!r}, and its "
                                   f"log ends:\n{(log.stdout + log.stderr)[-2000:]}")
            time.sleep(0.2)

    def exec(self, *command):
        return subprocess.run(["docker", "exec", self.container, *command],
                              capture_output=True, text=True)

    def check_terminal_active(self, when):
        """Design 0078: the guide's tools must not take the keyboard from the terminal."""
        active = self.exec("xdotool", "getactivewindow", "getwindowname").stdout.strip()
        if active != "terminal":
            self.stolen.append({"when": when, "active": active,
                                "minutes": round((time.time() - self.started) / 60, 1)})
            print(f"  the active window is {active!r}, not the terminal ({when})", flush=True)

    def activate_terminal(self):
        """The user has typed an answer: the terminal is the active window again."""
        self.exec("xdotool", "search", "--name", "^terminal$", "windowactivate", "--sync")

    def typed_in_terminal(self):
        """What the user typed into the terminal's window since its last turn, which a person's
        agent would get. The marker comes after it, so when terminal.sh has seen the marker,
        everything typed before it is in the file."""
        sent = "/home/app/typed.txt.sent"
        self.exec("xdotool", "key", "Return")  # ends a line left unfinished
        self.exec("xdotool", "type", "--delay", "10", "--", "[sent]\n")
        deadline = time.time() + 30
        while self.exec("test", "-e", sent).returncode != 0:
            if time.time() > deadline:
                raise RuntimeError("the terminal didn't take what was typed")
            time.sleep(0.1)
        text = self.exec("cat", sent).stdout
        self.exec("rm", sent)
        return text.strip()

    def start_agents(self):
        a = self.args
        guide_config = os.path.join(self.tour, ".mcp.json")
        self.guide = Agent("guide", [
            a.claude, "-p", "--input-format", "stream-json", "--output-format", "stream-json",
            "--verbose", "--model", a.guide_model, *CLEAN,
            "--mcp-config", guide_config, "--strict-mcp-config",
            "--tools", "Read,Write,Edit,Glob,Grep,Bash",
            "--allowedTools", "Read", "Write", "Edit", "Glob", "Grep",
            # A person would approve these; Claude Code keeps rm to the working folders.
            "Bash(../../build/sonde:*)", "Bash(ls:*)", "Bash(rm:*)", "Bash(echo:*)",
            "mcp__sonde-tour",
            # ../../build, which TOUR.md has it check, is outside the tour folder.
            "--add-dir", self.work,
            "--no-session-persistence"], self.tour, os.path.join(self.out, "guide.jsonl"))
        user_config = os.path.join(self.out, "tour-user.mcp.json")
        with open(user_config, "w") as f:
            json.dump({"mcpServers": {"tour-user": {
                "type": "stdio", "command": sys.executable,
                "args": [os.path.join(HERE, "tour_user.py"), "--container", self.container,
                         "--shots", os.path.join(self.out, "screenshots")]}}}, f)
        self.user = Agent("user", [
            a.claude, "-p", "--input-format", "stream-json", "--output-format", "stream-json",
            "--verbose", "--model", a.user_model, *CLEAN,
            "--mcp-config", user_config, "--strict-mcp-config",
            "--tools", "", "--allowedTools", "mcp__tour-user",
            "--system-prompt", USERS[a.user],
            "--no-session-persistence"], os.path.join(self.work, "user"),
            os.path.join(self.out, "user.jsonl"))

    # The conversation

    def say(self, who, text):
        minutes = (time.time() - self.started) / 60
        self.conversation.write(f"## {who} ({minutes:.1f} min)\n\n{text.strip() or '(nothing)'}\n\n")
        self.conversation.flush()
        print(f"[{minutes:5.1f}] {who}: {text.strip()[:100]!r}", flush=True)

    def user_turn(self, prompt):
        turn = take_turn(self.user, prompt)
        self.activate_terminal()
        # Typed first: what follows is often only "I've sent the agent my note".
        reply = "\n\n".join(p for p in (self.typed_in_terminal(),
                                        turn.result.get("result") or "") if p)
        self.say("user", "\n\n".join([p for p in turn.parts if p.startswith("\u23fa")]
                                      + [reply]))
        return reply

    def on_guide_tool(self, turn, name, arguments, is_error):
        """At a hand-over, the user gets its turn while the guide waits on the event."""
        if (name.endswith("app_handover") and not is_error
                and arguments.get("to") in ("user", "question", "show")):
            so_far = turn.text
            self.check_terminal_active("at a hand-over")
            self.say("guide (before the hand-over)", so_far)
            turn.parts.clear()
            typed = self.user_turn(so_far + HANDOVER_NOTE)
            if typed.strip():
                self.held.append(typed)

    def guide_turn(self, prompt):
        turn = take_turn(self.guide, prompt, self.on_guide_tool)
        # A window manager gives a new window the keyboard, as on a desktop: that is the
        # application starting, not a tool taking it.
        started = any(name == "Bash" and "sonde start" in arguments.get("command", "")
                      for name, arguments in turn.calls)
        self.check_terminal_active("after the guide started the application" if started
                                   else "after a guide turn")
        self.say("guide", turn.text)
        return turn

    def converse(self):
        ended, exchanges = "the limit of exchanges", 0
        self.started = time.time()  # the conversation's time, without building the images
        reply = self.user_turn(FIRST_USER_PROMPT)
        while exchanges < self.args.exchanges:
            if time.time() - self.started > self.args.minutes * 60:
                ended = "the time limit"
                break
            exchanges += 1
            held, self.held = self.held, []
            turn = self.guide_turn("\n\n".join(held + [reply]))
            if any(name == "Bash" and "sonde stop" in arguments.get("command", "")
                   for name, arguments in turn.calls):
                ended = "the guide stopped the application"
                break
            if "[stop]" in reply:
                ended = "the user said stop"
                break
            reply = self.user_turn(turn.text)
        return ended, exchanges

    def feedback(self):
        for agent, prompt, name in ((self.guide, GUIDE_FEEDBACK, "guide"),
                                    (self.user, USER_FEEDBACK, "user")):
            try:
                turn = take_turn(agent, prompt)
                text = turn.result.get("result") or ""
            except (TimeoutError, RuntimeError) as e:
                text = f"(no feedback: {e})"
            with open(os.path.join(self.out, f"feedback-{name}.md"), "w",
                      encoding="utf-8") as f:
                f.write(text + "\n")

    def finish(self, ended, exchanges):
        for agent in (getattr(self, "guide", None), getattr(self, "user", None)):
            if agent:
                agent.close()
        subprocess.run(["docker", "stop", "-t", "5", self.container], capture_output=True)
        shutil.copytree(self.tour, os.path.join(self.out, "workspace"), dirs_exist_ok=True,
                        ignore_dangling_symlinks=True)
        shutil.rmtree(self.work, ignore_errors=True)
        usage = {}
        for name in ("guide", "user"):
            usage[name] = usage_of(os.path.join(self.out, f"{name}.jsonl"))
        summary = {"ended": ended, "exchanges": exchanges,
                   "minutes": round((time.time() - self.started) / 60, 1),
                   "guideModel": self.args.guide_model, "userModel": self.args.user_model,
                   "user": self.args.user, "terminalNotActive": self.stolen,
                   "usage": usage}
        with open(os.path.join(self.out, "run.json"), "w") as f:
            json.dump(summary, f, indent=1)
        self.conversation.close()
        return summary


def usage_of(transcript):
    """Turns and tokens summed over a transcript's results, and the cost: each result gives
    the session's total so far."""
    total = {"turns": 0, "costUsd": 0.0, "input": 0, "output": 0, "cacheRead": 0}
    try:
        with open(transcript, encoding="utf-8") as f:
            for line in f:
                try:
                    m = json.loads(line)
                except json.JSONDecodeError:
                    continue
                if m.get("type") != "result":
                    continue
                u = m.get("usage") or {}
                total["turns"] += m.get("num_turns") or 0
                total["costUsd"] = m.get("total_cost_usd") or total["costUsd"]
                total["input"] += (u.get("input_tokens", 0)
                                   + u.get("cache_creation_input_tokens", 0))
                total["output"] += u.get("output_tokens", 0)
                total["cacheRead"] += u.get("cache_read_input_tokens", 0)
    except OSError:
        pass
    total["costUsd"] = round(total["costUsd"], 2)
    return total


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--guide-model", default="claude-sonnet-5-5")
    parser.add_argument("--user-model", default="claude-haiku-5-5")
    parser.add_argument("--user", choices=sorted(USERS), default="newcomer",
                        help="the part the user agent plays")
    parser.add_argument("--exchanges", type=int, default=120,
                        help="the most messages from the user to the guide")
    parser.add_argument("--minutes", type=int, default=90, help="the most minutes a run takes")
    parser.add_argument("--out", help="where the run's records go "
                                      "(default: build-tour-run/<time>)")
    parser.add_argument("--claude", default="claude", help="the claude command")
    parser.add_argument("--no-build", action="store_true",
                        help="use the images as they are")
    args = parser.parse_args()
    if not shutil.which("docker"):
        print("run.py: Docker is needed: the application runs only in its container "
              "(design 0076)")
        return 1

    run = Run(args)
    print(f"records in {run.out}", flush=True)
    ended, exchanges = "an error", 0
    try:
        if not args.no_build:
            run.build_images()
        run.make_workspace()
        run.start_container()
        run.start_agents()
        ended, exchanges = run.converse()
        run.feedback()
    except Exception as e:  # keep what the run recorded, whatever went wrong
        traceback.print_exc()
        ended = f"an error: {e}"
        print(f"run.py: {e}", flush=True)
    except KeyboardInterrupt:
        ended = "interrupted"
    finally:
        summary = run.finish(ended, exchanges)
    print(f"ended by {summary['ended']} after {summary['exchanges']} exchanges, "
          f"{summary['minutes']} min; records in {run.out}\n"
          f"report: python3 tests/tour-run/report.py {run.out}")
    return 0 if not ended.startswith(("an error", "interrupted")) else 1


if __name__ == "__main__":
    sys.exit(main())
