#!/usr/bin/env python3
"""Writes the sonde skill's reference files from the guides (design 0123).

The skill (templates/skills/sonde/SKILL.md) is read whole whenever an agent loads it; the
reference files beside it, in references/, are read only when the skill says they are
needed. Each is a few sections of the user guides, copied as they are, so every fact has
one source: edit the guide, then run this script.

    python3 tools/skill_references.py            # write them, into both copies of the skill
    python3 tools/skill_references.py --check    # write nothing; fail if they are out of date

Links in a copied section are made to work from the reference file: to a section that is
in a reference file, within the references; to anything else, to the repository at the
skill's version (metadata.sonde-version), whose files match what the user built.
"""

import argparse
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
REPO = "https://github.com/asgeir/sonde"
#: The skill's copies: the template users copy, and the Claude Code plugin's.
SKILLS = [ROOT / "templates/skills/sonde", ROOT / "plugins/sonde/skills/sonde"]
SKILL = SKILLS[0] / "SKILL.md"
ASSETS = ["docs/images", "docs/examples/images", "docs/field-tests/images"]

#: The reference files: (file name, title, when to read it, [(guide, heading)]). A heading
#: is a section of the guide at any level, up to the next heading at its level or above.
#: SKILL.md lists the files with the same "when" lines, which the check compares.
REFERENCES = [
    ("driving.md", "Driving the application",
     "input that doesn't land, focus, menus and shortcuts, native dialogs, a window in the "
     "background, or a user using the application while you work",
     [("docs/guide/tools.md", "Driving the application"),
      ("docs/guide/tools.md", "Where did the input go?"),
      ("docs/guide/tools.md", "Where is focus?"),
      ("docs/guide/tools.md", "When the window isn't active"),
      ("docs/guide/tools.md", "Menus, toolbars and shortcuts"),
      ("docs/guide/tools.md", "Native dialogs"),
      ("docs/guide/tools.md", "Taking turns with the user")]),
    ("finding.md", "Finding what to look at",
     "an object spec that matches nothing or too much, rows and cells of views and models, "
     "Graphics View items, coordinates and screenshots",
     [("docs/guide/tools.md", "Object specs"),
      ("docs/guide/tools.md", "Tables, lists and trees"),
      ("docs/guide/tools.md", "Graphics View, and things that aren't QObjects"),
      ("docs/guide/tools.md", "Coordinates and screenshots")]),
    ("changes.md", "Checking changes over steps and time",
     "waiting for the application, what a step changed, whether a value changes smoothly, "
     "what a signal is connected to, whether it fired and what fired, and applications "
     "with worker threads",
     [("docs/guide/tools.md", "Waiting for the application"),
      ("docs/guide/tools.md", "What did that change?"),
      ("docs/guide/tools.md", "Does it change smoothly? `state_record`"),
      ("docs/guide/tools.md", "What is a signal connected to?"),
      ("docs/guide/tools.md", "Did the signal fire?"),
      ("docs/guide/tools.md", "What fired? `signal_trace_start`"),
      ("docs/guide/tools.md", "Applications with worker threads")]),
    ("layout.md", "Layout",
     "why something is the size it is, and what sticks out of its parent or the window",
     [("docs/guide/tools.md", "Why is it that size?"),
      ("docs/guide/tools.md", "What sticks out?")]),
    ("qml.md", "QML",
     "QML state and bindings, and windows of your own in QML: writing them, and saved "
     "templates",
     [("docs/guide/tools.md", "QML state: `qml_eval`"),
      ("docs/guide/tools.md", "Is it still bound? `qml_binding`"),
      ("docs/guide/qml-windows.md", "Windows the agent writes in QML"),
      ("docs/guide/qml-windows.md", "Saved windows: templates")]),
    ("events.md", "The log and other events",
     "reading the application's log and Sonde's other events, filtering them, and stalls",
     [("docs/guide/tools.md", "The application log and other events")]),
    ("connecting.md", "Connecting, restarts and several checkouts",
     "what happens to calls while the application restarts or isn't there yet, several "
     "checkouts or copies of the application, and a main thread that blocks",
     [("docs/guide/agent-loop.md", "3. Choose how the agent connects"),
      ("docs/guide/agent-loop.md", "Several checkouts"),
      ("docs/guide/agent-loop.md", "Things that go wrong"),
      ("docs/guide/reference.md", "If the main thread blocks: WorkerThread mode")]),
    ("troubleshooting.md", "Troubleshooting, limitations and environment variables",
     "a call that fails or isn't answered, something Sonde can't do, or what an environment "
     "variable does",
     [("docs/guide/reference.md", "Troubleshooting"),
      ("docs/guide/reference.md", "Limitations"),
      ("docs/guide/reference.md", "Environment variables")]),
    ("repro-scripts.md", "Repro scripts",
     "turning the steps that show a bug into a script the user can run again with "
     "`sonde run`, recording one, and stress-testing the UI",
     [("docs/guide/repro-scripts.md", ""),
      ("docs/guide/repro-scripts.md", "Recording a script: `sonde record`"),
      ("docs/guide/repro-scripts.md", "Stress-testing the UI"),
      ("docs/guide/repro-scripts.md", "Recordings from testers")]),
]

FENCE = re.compile(r"^(```|~~~)")
HEADING = re.compile(r"^(#{1,6}) (.*)$")
LINK = re.compile(r"(\]\()([^)\s]+)(\))")


def anchor(heading):
    """The anchor GitHub gives a heading."""
    text = re.sub(r"[^\w\- ]", "", heading.strip().lower())
    return text.replace(" ", "-")


def section(guide, heading):
    """The lines of @p guide's section @p heading, from its heading to the next at its level
    or above, outside code blocks; "" is the part before the first level-2 heading, without
    the level-1 title. Returns (level, lines)."""
    lines = (ROOT / guide).read_text(encoding="utf-8").split("\n")
    fenced, start, level = False, None, 0
    for n, line in enumerate(lines):
        if FENCE.match(line):
            fenced = not fenced
            continue
        found = None if fenced else HEADING.match(line)
        if not found:
            continue
        depth = len(found.group(1))
        if start is None:
            if heading == "" and depth == 1:
                start, level = n + 1, 1
            elif found.group(2).strip() == heading:
                start, level = n, depth
        elif depth <= max(level, 2 if heading == "" else level):
            return level, lines[start:n]
    if start is None:
        sys.exit(f"skill_references.py: {guide} has no section {heading!r}")
    return level, lines[start:]


def version():
    found = re.search(r'sonde-version:\s*"([^"]+)"', SKILL.read_text(encoding="utf-8"))
    if not found:
        sys.exit("skill_references.py: SKILL.md has no metadata.sonde-version")
    return found.group(1)


def copied():
    """{(guide, anchor): reference file name}, for every section the reference files take,
    and the headings within them."""
    where = {}
    for name, _, _, parts in REFERENCES:
        for guide, heading in parts:
            _, lines = section(guide, heading)
            fenced = False
            for line in lines:
                if FENCE.match(line):
                    fenced = not fenced
                found = None if fenced else HEADING.match(line)
                if found:
                    where[(guide, anchor(found.group(2)))] = name
    return where


def link(target, guide, name, where, ref):
    """Where a link in @p guide to @p target points from the reference file @p name."""
    if re.match(r"^[a-z]+:", target):
        return target
    path, _, fragment = target.partition("#")
    resolved = (ROOT / guide).parent.joinpath(path).resolve() if path else ROOT / guide
    try:
        repo_path = str(resolved.relative_to(ROOT))
    except ValueError:
        return target
    inside = where.get((repo_path, fragment)) if fragment else None
    if inside:
        return ("" if inside == name else inside) + "#" + fragment
    if any(repo_path == a or repo_path.startswith(a + "/") for a in ASSETS):
        return f"{REPO}/raw/{ref}/{repo_path}"
    kind = "tree" if resolved.is_dir() else "blob"
    return f"{REPO}/{kind}/{ref}/{repo_path}" + ("#" + fragment if fragment else "")


def reference(name, title, when, parts, where, ref):
    """The text of one reference file."""
    guides = list(dict.fromkeys(guide for guide, _ in parts))
    out = [f"<!-- Written by tools/skill_references.py from {', '.join(guides)}: edit those, "
           "then run it. -->", "", f"# {title}", "",
           f"Read this for {when}. Sections of Sonde's guides, as of Sonde {version()}.", ""]
    for guide, heading in parts:
        level, lines = section(guide, heading)
        shift = 2 - level if heading else 1
        fenced = False
        for line in lines:
            if FENCE.match(line):
                fenced = not fenced
            elif not fenced:
                found = HEADING.match(line)
                if found:
                    depth = min(6, max(2, len(found.group(1)) + shift))
                    line = "#" * depth + " " + found.group(2)
                line = LINK.sub(lambda m: m.group(1) + link(m.group(2), guide, name, where, ref)
                                + m.group(3), line)
            out.append(line)
        while out and not out[-1].strip():
            out.pop()
        out.append("")
    return "\n".join(out)


def expected():
    """{file name: text} for every reference file."""
    where = copied()
    ref = "v" + version()
    return {name: reference(name, title, when, parts, where, ref)
            for name, title, when, parts in REFERENCES}


def listed_in_skill():
    """Problems with SKILL.md's list of the reference files: each named once, with its
    "when" line."""
    text = " ".join(SKILL.read_text(encoding="utf-8").split())
    return [f"SKILL.md doesn't list references/{name} with \"{when}\""
            for name, _, when, _ in REFERENCES
            if f"`references/{name}`: {when}" not in text]


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--check", action="store_true",
                        help="write nothing; fail if a reference file is out of date")
    args = parser.parse_args()
    files = expected()
    problems = listed_in_skill()
    for skill in SKILLS:
        folder = skill / "references"
        have = {p.name for p in folder.glob("*.md")} if folder.is_dir() else set()
        for name, text in files.items():
            path = folder / name
            current = path.read_text(encoding="utf-8") if path.is_file() else None
            if current == text:
                continue
            if args.check:
                problems.append(f"{path.relative_to(ROOT)} is out of date: run "
                                "python3 tools/skill_references.py")
            else:
                folder.mkdir(exist_ok=True)
                path.write_text(text, encoding="utf-8")
        for stale in sorted(have - set(files)):
            if args.check:
                problems.append(f"{(folder / stale).relative_to(ROOT)} is in no list: remove it")
            else:
                (folder / stale).unlink()
    for problem in problems:
        print(problem, file=sys.stderr)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
