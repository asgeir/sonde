#!/usr/bin/env python3
"""A report on a tour run (design 0076, phase 2), from the records run.py left.

    python3 tests/tour-run/report.py build-tour-run/<run>...

Writes report.md in each run's folder and prints it: which chapters were given and which of
the calls TOUR.md lists each one made, tool errors, the application's starts, the hand-overs,
the planted bug, the largest replies, tokens and time, and both agents' feedback.

The checks are objective: they say what the transcripts and Sonde's trace hold. Whether the
tour was any good is for a person to read, in the feedback and in conversation.md. Which
chapter a call belongs to is worked out from TOUR.md's lists and the guide's own "Chapter N",
so a call between two chapters may be counted with either.
"""

import argparse
import collections
import json
import os
import re
import sys

SERVER = "mcp__sonde-tour__"
# The arguments that say what a call is about; the others vary from run to run.
TELLING = ("object", "root", "template", "method", "keys", "to")
LARGE_REPLIES = 5
# What run.py records when the application's own start took the keyboard.
STARTED = "after the guide started the application"
SWITCH_COST = 1.9  # what moving to another chapter costs, in matching calls
# What a call that settles its chapter is worth: more than going there and back costs.
SETTLES = 2 * SWITCH_COST + 1
SAID_BONUS = 0.5  # what the guide's "Chapter N" is worth, in matching calls


def read_text(path):
    """The file's text, or None if there is none."""
    try:
        with open(path, encoding="utf-8") as f:
            return f.read()
    except OSError:
        return None


def json_lines(path):
    """The JSON objects in a file, one a line; none if the file is missing."""
    for line in (read_text(path) or "").splitlines():
        try:
            value = json.loads(line)
        except json.JSONDecodeError:
            continue  # a line cut off when the run was stopped
        if isinstance(value, dict):
            yield value


class Expected:
    """A call TOUR.md lists: the tool, and the arguments that say what it is about."""

    def __init__(self, tool, arguments, text):
        self.tool = tool
        self.arguments = {k: v for k, v in arguments.items() if k in TELLING}
        self.given = arguments  # all that aren't placeholders
        self.text = text

    def matches(self, call):
        return (call.tool == self.tool
                and all(call.arguments.get(k) == v for k, v in self.arguments.items()))

    def matches_exactly(self, call):
        return (call.tool == self.tool
                and all(call.arguments.get(k) == v for k, v in self.given.items()))


def literal_arguments(code):
    """A listed call's arguments, without its placeholders, such as `"row": R`."""
    filled = re.sub(r"(: ?)[A-Z]\w*(?: [+-] \d+)?(?=[,}])", r"\1null", code[code.index("{"):])
    try:
        return {k: v for k, v in json.loads(filled).items() if v is not None}
    except json.JSONDecodeError:
        return dict(re.findall(r'"(\w+)": "([^"]*)"', code))


class Chapter:
    def __init__(self, number, title):
        self.number = number
        self.title = title
        self.expected = []
        # The calls of its user's turn, which is an offer, and those a listed "If ..." asks
        # for: none of them is missing.
        self.optional = []

    def lists(self, call):
        return any(e.matches(call) for e in self.expected + self.optional)


def settles(call, chapters):
    """The chapter that @p call alone places it in, or None: the only one that lists a
    hand-over with this message, or the only one that lists the call, if it lists no other."""
    if call.arguments.get("message"):
        same = [c for c in chapters if any(
            e.tool == call.tool and e.given.get("message") == call.arguments["message"]
            for e in c.expected + c.optional)]
    else:
        same = [c for c in chapters if c.lists(call)]
        same = same if all(len(c.expected) == 1 for c in same) else []
    return same[0].number if len(same) == 1 else None


def listed_calls(text):
    """The calls in @p text's code: a tool with its arguments, or one of sonde's commands."""
    found = []
    for code in re.findall(r"`([^`]+)`", text):
        code = " ".join(code.split())
        tool = re.match(r"([a-z]+(?:_[a-z]+)+) ?\{", code)
        if tool:
            found.append(Expected(tool[1], literal_arguments(code), code))
        elif re.match(r"\S*build/sonde (run|symbolize)\b", code):
            found.append(Expected("sonde " + code.split()[1], {}, code))
    return found


def chapters_of(tour):
    """TOUR.md's chapters, each with the calls its **Calls:** part lists, and the optional
    ones, those of its user's turn and of items that begin with "If": a tool with its
    arguments, as a tool's bare name only mentions it. A placeholder, such as `"row": R`,
    isn't one of the telling arguments, so it needs no value here."""
    chapters = []
    for section in re.split(r"^### ", tour, flags=re.M)[1:]:
        heading = re.match(r"(\d+)\. (.*)", section)
        if not heading:
            continue
        chapter = Chapter(int(heading[1]), heading[2].strip())
        chapters.append(chapter)
        turn = re.search(r"^\*\*(?:The u|U)ser's turn:\*\*(.*?)(?=^\*\*|\Z)", section,
                         flags=re.M | re.S)
        chapter.optional = listed_calls(turn[1]) if turn else []
        calls = re.search(r"^\*\*Calls:\*\*(.*?)(?=^\*\*|\Z)", section, flags=re.M | re.S)
        if not calls:
            continue
        # An aside in brackets right after "Calls:" says what to do if a chapter was skipped.
        listed = re.sub(r"\A\s*\(if .*?\)\n(?=- )", "\n", calls[1], flags=re.S)
        listed = re.sub(r"^```.*?^```$", "", listed, flags=re.M | re.S)  # a script, not a call
        for item in re.split(r"^(?=- )", listed, flags=re.M):
            kind = chapter.optional if item.startswith("- If ") else chapter.expected
            kind += listed_calls(item)
    return chapters


class Call:
    """A tool call the guide made, and its answer."""

    def __init__(self, name, arguments, said):
        self.name = name
        self.tool = name.removeprefix(SERVER)
        self.arguments = arguments
        self.said = said  # the chapter the guide said it was giving, in the same turn
        self.chapter = None
        self.error = None  # the answer's text, if it was an error
        self.size = 0  # the answer's text, in characters; pictures left out
        if name == "Bash":
            # sonde's own commands, and a tool called through it. Of several in one line,
            # the last is what the line was for.
            command = arguments.get("command", "")
            sonde = re.findall(r"build/sonde (\w+)(?: '(\{.*?\})')?", command)
            if sonde:
                word, given = sonde[-1]
                self.tool = word if "_" in word else "sonde " + word
                if given:
                    try:
                        self.arguments = json.loads(given)
                    except json.JSONDecodeError:
                        pass

    def __str__(self):
        shown = (self.arguments.get("command", "") if self.name == "Bash"
                 else self.arguments.get("file_path") or json.dumps(self.arguments))
        shown = " ".join(shown.split())
        name = "" if self.name == "Bash" else self.tool + " "
        return f"{name}{shown[:99] + '…' if len(shown) > 100 else shown}"


def answer_text(content):
    """A tool result's text, without its pictures."""
    if isinstance(content, str):
        return content
    return "\n".join(c.get("text", "") for c in content or [] if isinstance(c, dict))


class Transcript:
    """The guide's transcript: its calls in order, its text, and what it was refused."""

    def __init__(self, path):
        self.calls = []
        self.texts = []  # (how many calls came before, the text)
        self.refused = []
        pending, said = {}, None
        for m in json_lines(path):
            message = m.get("message")
            content = message.get("content") if isinstance(message, dict) else None
            if m.get("type") == "system" and m.get("subtype") == "permission_denied":
                self.refused.append(f"{m.get('tool_name')}: {message}")
            if m.get("type") == "result":
                said = None
            if not isinstance(content, list):
                continue
            for c in content:
                if m["type"] == "assistant" and c.get("type") == "text":
                    self.texts.append((len(self.calls), c.get("text", "")))
                    named = re.match(r"\W*Chapter (\d+)\b(?! is (?:done|finished|over))",
                                     c.get("text", ""))
                    said = int(named[1]) if named else said
                elif m["type"] == "assistant" and c.get("type") == "tool_use":
                    call = Call(c.get("name", ""), c.get("input") or {}, said)
                    pending[c.get("id")] = call
                    self.calls.append(call)
                elif m["type"] == "user" and c.get("type") == "tool_result":
                    call = pending.pop(c.get("tool_use_id"), None)
                    if call:
                        text = answer_text(c.get("content"))
                        call.size = len(text)
                        call.error = text if c.get("is_error") else None


def plants_bug(call):
    """Whether @p call plants the last chapter's bug, or takes it out again."""
    return (call.tool == "object_invoke" and call.error is None
            and "plantBugAction" in str(call.arguments.get("object")))


def hands_over(call):
    """Whether @p call hands the window over, or waits for the user to hand it back."""
    return call.tool == "app_handover" or call.arguments.get("sources") == ["handover"]


def assign_chapters(calls, chapters):
    """Gives each call its chapter: the path through the chapters that matches the most
    listed calls, where moving to another chapter has a cost, and what the guide said last
    counts (a Viterbi search). Calls before the first chapter's keep None."""
    if not calls or not chapters:
        return
    numbers = range(len(chapters))

    def worth(call, at):
        listed = [c.number for c in chapters if c.lists(call)]
        matches = chapters[at].number in listed
        # One that only this chapter lists says twice as much, unless it only follows a turn:
        # the guide may hand over on its own in a chapter without one, and check the same.
        telling = len(listed) == 1 and (hands_over(call) or any(
            e.matches(call) for e in chapters[at].expected))
        return (SETTLES * (settles(call, chapters) == chapters[at].number)
                + matches * (2 if telling else 1)
                + SAID_BONUS * (call.said == chapters[at].number))

    best = [worth(calls[0], at) for at in numbers]
    came_from = []
    for call in calls[1:]:
        top = max(numbers, key=lambda at: best[at])
        previous = [at if best[at] >= best[top] - SWITCH_COST else top for at in numbers]
        best = [max(best[at], best[top] - SWITCH_COST) + worth(call, at) for at in numbers]
        came_from.append(previous)
    at = max(numbers, key=lambda n: best[n])
    path = [at]
    for previous in reversed(came_from):
        at = previous[at]
        path.append(at)
    for call, at in zip(calls, reversed(path)):
        call.chapter = chapters[at].number
    for i in range(1, len(calls) - 1):
        # One call back in a chapter already given is an aside in the present one.
        before, own, after = (c.chapter for c in calls[i - 1:i + 2])
        if settles(calls[i], chapters) is None and own not in (before, after) and own in {c.chapter for c in calls[:i]}:
            calls[i].chapter = before
    planted = next((i for i, c in enumerate(calls) if plants_bug(c)), len(calls))
    for call in calls[planted:]:
        # Looking for the bug takes calls of the other chapters: they are the bug's chapter's,
        # unless the call alone says its chapter, or the guide says it went on to another.
        call.chapter = settles(call, chapters) or call.said or next(
            (c.number for c in chapters if any(e.matches(calls[planted]) for e in c.expected)),
            call.chapter)
    for call in calls:  # reading TOUR.md and starting the application
        if call.said is not None or any(
                e.matches(call) for c in chapters for e in c.expected):
            break
        call.chapter = None


def missing_calls(chapter, calls):
    """The listed calls that @p calls doesn't have: each call counts for one of them."""
    left, missing = list(calls), list(chapter.expected)
    # Exact ones first, then the most particular, so that a call which would do for two
    # listed ones doesn't take the wrong one's place.
    for test in (Expected.matches_exactly, Expected.matches):
        for e in sorted(missing, key=lambda e: -len(e.given)):
            found = next((c for c in left if test(e, c)), None)
            if found:
                left.remove(found)
                missing.remove(e)
    return missing


def chapter_lines(chapters, calls):
    lines = ["| Chapter | Listed calls made | Calls in all | Not made |", "|---|---|---|---|"]
    for chapter in chapters:
        own = [c for c in calls if c.chapter == chapter.number]
        missing = missing_calls(chapter, own)
        made = len(chapter.expected) - len(missing)
        name = f"{chapter.number}. {chapter.title}"
        if chapter.expected and made == 0:
            lines.append(f"| {name} | **not given** | {len(own)} | |")
            continue
        left_out = ", ".join(f"`{e.text}`" for e in missing).replace("|", "\\|")
        lines.append(f"| {name} | {made} of {len(chapter.expected)} | {len(own)} | {left_out} |")
    return lines


def one_line(text, most=200):
    text = " ".join(text.split())
    return text if len(text) <= most else text[:most - 1] + "…"


def error_lines(transcript):
    lines = []
    for call in transcript.calls:
        if call.error is not None:
            while_users = (" (**refused: the user had control**)"
                           if call.error.startswith("The user has control") else "")
            lines.append(f"- Chapter {call.chapter or '–'}: `{call}`{while_users}: "
                         f"{one_line(call.error)}")
    lines += [f"- Refused by Claude Code's permissions: {one_line(r)}" for r in transcript.refused]
    return lines or ["None."]


def application_lines(calls, trace_path):
    """Whether the application started once, and was stopped at the end. The trace has a line
    for each process, also one that a script's start() replaced."""
    if not os.path.exists(trace_path):
        return ["- **There is no trace,** so the starts can't be counted."]
    starts = sum(1 for m in json_lines(trace_path) if m.get("kind") == "start")
    lines = [f"- Started once: {'yes' if starts == 1 else f'**no, {starts} times**'}."]
    stopped = next((i for i in reversed(range(len(calls))) if calls[i].tool == "sonde stop"),
                   None)
    if stopped is None:
        lines.append("- Stopped by the guide at the end: **no**.")
    else:
        after = len(calls) - stopped - 1
        lines.append("- Stopped by the guide at the end: "
                     + ("yes." if after == 0 else f"**no, {after} call(s) came after**."))
    return lines


def handover_lines(calls, summary):
    given = [c for c in calls if c.tool == "app_handover" and c.error is None
             and c.arguments.get("to") in ("user", "question", "show")]
    lines = [f"- Handed the window to the user: {len(given)} time(s)"
             + (", in chapter(s) " + ", ".join(str(c.chapter or "–") for c in given)
                if given else "") + "."]
    closed = any(c.tool == "app_handover" and c.arguments.get("to") == "close"
                 and c.error is None for c in calls)
    if given:
        lines.append(f"- Closed the panel afterwards: {'yes' if closed else '**no**'}.")
    lost = summary.get("terminalNotActive")
    # A window manager gives a new window the keyboard, as on a desktop: the application's
    # start, which run.py names, is expected (run 5), and not a tool taking it.
    started = [one for one in lost or [] if one["when"] == STARTED]
    lost = None if lost is None else [one for one in lost if one["when"] != STARTED]
    if lost is None:
        lines.append("- The keyboard stayed with the terminal: not recorded.")
    elif not lost:
        lines.append("- The keyboard stayed with the terminal: yes"
                     + (", but for the application's start, which the window manager"
                        " gives it" if started else "") + ".")
    else:
        lines.append("- The keyboard stayed with the terminal: **no**: "
                     + "; ".join(f"{one['active']!r} was active {one['when']}, "
                                 f"at {one['minutes']} min" for one in lost)
                     + ".")
    return lines


def names_cause(sentence):
    """How well @p sentence names the bug's cause, that the table's row numbers are taken for
    the model's while a filter is typed: what it says of it, counted. 0 if too little."""
    said = [re.search(pattern, sentence, re.I) is not None for pattern in (
        r"\bmap(s|ped|ping|ToSource)?\b",
        r"\b(rows?|index\w*|numbers?)\b",
        r"\b(source|model\w*|unfiltered)\b",
        r"\b(filter\w*|table\w*|view|proxy)\b",
        r"\b(skips?|skipped|without|instead|wrong\w*|as if|as though|not|never|straight)\b|n't\b")]
    # It has to say what goes wrong: with the mapping, or with whose row it is.
    return sum(said) if said[4] and sum(said) >= 3 and (said[0] or said[1]) else 0


def bug_lines(transcript):
    """Chapter 11: whether the bug was planted, the cause named, the bug taken out, and its
    absence checked. Of the guide's sentences after it was planted, the one that names the
    cause best is quoted, for a person to judge."""
    calls = transcript.calls
    toggles = [i for i, c in enumerate(calls) if plants_bug(c)]
    if not toggles:
        return ["The bug was never planted."]
    planted = toggles[0]
    out = toggles[1] if len(toggles) > 1 else None
    lines = [f"- Planted: yes. Taken out again: {'yes' if out is not None else '**no**'}."]
    sentences = [sentence for before, text in transcript.texts if before > planted
                 for sentence in re.split(r"(?<=[.!?])\s+|\n+", text)]
    cause = max(sentences, key=names_cause, default="")
    cause = cause if names_cause(cause) else None
    lines.append(f"- The guide named the cause: “{one_line(cause)}”" if cause
                 else "- The guide named the cause: **not found in its text**.")
    looked = calls[planted + 1:out]
    counts = collections.Counter(c.tool for c in looked)
    lines.append("- Calls while it was planted: "
                 + (", ".join(f"{tool} ×{n}" if n > 1 else tool for tool, n in counts.items())
                    or "none") + ".")
    if out is not None:
        again = any(c.tool == "input_click" and "removeButton" in str(c.arguments.get("object"))
                    for c in calls[out + 1:])
        lines.append(f"- Checked afterwards that Remove works: {'yes' if again else '**no**'}.")
    return lines


def reply_lines(calls):
    total = sum(c.size for c in calls)
    lines = [f"{total:,} characters of text in {len(calls)} answers, pictures left out. "
             "The largest:", ""]
    for call in sorted(calls, key=lambda c: -c.size)[:LARGE_REPLIES]:
        lines.append(f"- {call.size:,}: `{call}` (chapter {call.chapter or '–'})")
    return lines if calls else ["No calls."]


def cost_lines(summary):
    lines = ["| Agent | Model | Turns | Input | From cache | Output | Cost |",
             "|---|---|---|---|---|---|---|"]
    for who in ("guide", "user"):
        u = summary.get("usage", {}).get(who, {})
        lines.append(f"| {who.capitalize()} | {summary.get(who + 'Model', '–')} "
                     f"| {u.get('turns', 0)} | {u.get('input', 0):,} | {u.get('cacheRead', 0):,} "
                     f"| {u.get('output', 0):,} | ${u.get('costUsd', 0):.2f} |")
    return lines


def nested(markdown):
    """An agent's Markdown under the report's own headings: its headings become bold."""
    return re.sub(r"^#+ +(.*?)\s*$", lambda m: f"**{m[1].strip('*')}**", markdown.strip(),
                  flags=re.M)


def report(folder):
    """The report on the run in @p folder, as Markdown."""
    summary = json.loads(read_text(os.path.join(folder, "run.json")) or "{}")
    # The tour as it was in the run, not as it is now.
    tour = read_text(os.path.join(folder, "workspace", "TOUR.md"))
    if tour is None:
        raise FileNotFoundError(f"{folder} has no workspace/TOUR.md: is it a tour run?")
    transcript = Transcript(os.path.join(folder, "guide.jsonl"))
    chapters = chapters_of(tour)
    assign_chapters(transcript.calls, chapters)
    calls = transcript.calls
    out = [f"# Tour run {os.path.basename(os.path.abspath(folder))}", "",
           f"Ended by: {summary.get('ended', 'unknown')}, after "
           f"{summary.get('exchanges', '?')} exchanges and {summary.get('minutes', '?')} "
           f"minutes. The user's part: {summary.get('user', 'unknown')}."]
    for heading, lines in (
            ("Chapters", chapter_lines(chapters, calls)),
            ("Tool errors", error_lines(transcript)),
            ("The application",
             application_lines(calls, os.path.join(folder, "trace", "trace.jsonl"))),
            ("Hand-overs", handover_lines(calls, summary)),
            ("The planted bug", bug_lines(transcript)),
            ("Replies", reply_lines(calls)),
            ("Tokens and cost", cost_lines(summary))):
        out += ["", f"## {heading}", "", *lines]
    for who in ("guide", "user"):
        said = read_text(os.path.join(folder, f"feedback-{who}.md"))
        out += ["", f"## The {who}'s feedback", "", nested(said or "") or "(none)"]
    return "\n".join(out) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("run", nargs="+", help="a run's folder, as run.py names it")
    status = 0
    for folder in parser.parse_args().run:
        try:
            text = report(folder)
        except (FileNotFoundError, json.JSONDecodeError) as e:
            print(f"report.py: {e}", file=sys.stderr)
            status = 1
            continue
        with open(os.path.join(folder, "report.md"), "w", encoding="utf-8") as f:
            f.write(text)
        print(text)
    return status


if __name__ == "__main__":
    sys.exit(main())
