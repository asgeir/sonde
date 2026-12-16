#!/usr/bin/env python3
"""Writes the design documents' index into a roster, docs/design/README.md (design 0124).

A fixture of the tool-list test's version I: the index was measured and not kept, so it is
written only into the test's copy of the repository, never into this one.

Two parts, both made from the documents themselves:
- each roster row's last column, "In one sentence": the first sentence of the document's
  Summary, and its sentence that starts "This document" or "This design", if it has one;
- a "By file" table after the roster: each file or directory of the repository that
  documents name in their References, with the documents that name it, newest first.

    python3 tests/tool-list/design_index.py --root DIR          # write it into a copy
    python3 tests/tool-list/design_index.py --root DIR --check  # fail if it is out of date
"""

import argparse
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROSTER = "docs/design/README.md"
COLUMN = "In one sentence"
BEGIN = "<!-- design_index.py writes what follows, to the end of the file; don't edit it -->"
DOC = re.compile(r"^(\d{4})-[a-z0-9-]+\.md$")
#: Abbreviations a sentence doesn't end at.
NOT_AN_END = ("e.g.", "i.e.", "etc.", "vs.", "cf.")


def section(text, heading):
    """The body of the `## heading` section of @p text, or ""."""
    match = re.search(rf"^## {re.escape(heading)}\s*$(.*?)(?=^## |\Z)", text, re.M | re.S)
    return match.group(1) if match else ""


def first_sentence(text):
    """The first sentence of the first paragraph of @p text, on one line, its links reduced
    to their text. A sentence that ends in a colon before a list takes the list's first
    item; a summary that is a list gives its first item."""
    paragraph = text.strip().split("\n\n")[0]
    bullet = r"\n\s*[-*]\s+"
    if paragraph.startswith(("- ", "* ")):
        lead = re.split(bullet, paragraph[2:])[0]
        lead = re.sub(r"^\*\*([^*]+?):?\*\*:?\s*", r"\1: ", lead)
    elif re.search(":" + bullet, paragraph):
        lead, items = re.split(":" + bullet, paragraph, maxsplit=1)
        first = re.split(r"[;.](?=\s)|" + bullet, items)[0]
        lead = lead + ": " + re.sub(r"\*\*(.+?)\*\*", r"\1", first).rstrip(";.") + "."
    else:
        lead = paragraph
    flat = " ".join(lead.split())
    flat = re.sub(r"\[([^\]]+)\]\([^)]*\)", r"\1", flat)
    for match in re.finditer(r"[.!?](?=\s|$)", flat):
        end = match.end()
        if any(flat[:end].endswith(a) for a in NOT_AN_END):
            continue
        return flat[:end]
    return flat.rstrip(":;,") + ("" if flat.endswith((".", "!", "?")) else ".")


def decision_sentence(text):
    """The sentence of @p text that starts "This document" or "This design", which says what
    it decided, where the first sentence often says only the problem; or ""."""
    flat = re.sub(r"\[([^\]]+)\]\([^)]*\)", r"\1", " ".join(text.split()))
    match = re.search(r"(?:^|(?<=[.!?] ))(This (?:document|design)\b.*?[.!?])(?=\s|$)", flat)
    return match.group(1) if match else ""


def tracked(root):
    """The repository's files and directories, relative to @p root: git's list when it is a
    checkout, else a walk (a copy made by git archive has no .git)."""
    try:
        files = subprocess.run(["git", "-C", root, "ls-files"], capture_output=True, text=True,
                               check=True).stdout.split()
    except (OSError, subprocess.CalledProcessError):
        files = []
    if not files:
        for top, dirs, names in os.walk(root):
            dirs[:] = [d for d in dirs if not d.startswith(".") and d != "build"]
            files += [os.path.relpath(os.path.join(top, n), root).replace(os.sep, "/")
                      for n in names]
    dirs = {"/".join(f.split("/")[:i]) for f in files for i in range(1, f.count("/") + 1)}
    return set(files), dirs


def named_paths(references, files, dirs):
    """The repository paths @p references names in backticks: a path as written, or a bare
    file name that one file in the repository has, after a path in the same directory."""
    by_name = {}
    for f in files:
        by_name.setdefault(f.rsplit("/", 1)[-1], []).append(f)
    found, last_dir = [], None
    for token in re.findall(r"`([^`\s]+)`", references):
        token = token.strip().rstrip("/").split("(")[0].split("::")[0]
        if token.startswith("./"):
            token = token[2:]
        path = None
        if token in files or token in dirs:
            path = token
        elif "/" not in token and last_dir and f"{last_dir}/{token}" in files:
            path = f"{last_dir}/{token}"
        elif "/" not in token and len(by_name.get(token, [])) == 1:
            path = by_name[token][0]
        if path and not path.startswith("docs/"):
            found.append(path)
            last_dir = path.rsplit("/", 1)[0] if path in files and "/" in path else path
    return list(dict.fromkeys(found))


def documents(root):
    """[(number, file name, sentence, [paths])], in order of number."""
    directory = os.path.join(root, "docs", "design")
    files, dirs = tracked(root)
    docs = []
    for name in sorted(os.listdir(directory)):
        match = DOC.match(name)
        if not match:
            continue
        with open(os.path.join(directory, name), encoding="utf-8") as f:
            text = f.read()
        summary = section(text, "Summary")
        if not summary.strip():
            # Documents with no Summary (0015): their first section.
            first = re.search(r"^## .*?$(.*?)(?=^## |\Z)", text, re.M | re.S)
            summary = first.group(1) if first else ""
        sentence = first_sentence(summary) if summary.strip() else ""
        decision = decision_sentence(summary)
        if decision and decision not in sentence:
            sentence += " " + decision
        docs.append((int(match.group(1)), name, sentence,
                     named_paths(section(text, "References"), files, dirs)))
    return docs


def cell(text):
    return text.replace("|", "\\|")


def index(roster, docs):
    """@p roster with its rows' last column and its "By file" table written from @p docs."""
    sentences = {name: sentence for _, name, sentence, _ in docs}
    head = roster.split(BEGIN)[0].rstrip("\n")
    out = []
    for line in head.splitlines():
        cells = [c.strip() for c in line.strip().strip("|").split("|")] \
            if line.startswith("|") else None
        if cells and cells[0] == "No.":
            cells = cells[:4] + [COLUMN]
        elif cells and set(cells[0]) <= set("-: "):
            cells = cells[:4] + ["---"]
        elif cells:
            name = next((n for n in sentences if f"({n})" in cells[0]), None)
            cells = cells[:4] + [cell(sentences.get(name, ""))]
        out.append("| " + " | ".join(cells) + " |" if cells else line)
    by_path = {}
    for number, name, _, paths in docs:
        for path in paths:
            by_path.setdefault(path, []).append((number, name))
    out += ["", BEGIN, "", "## By file", "",
            "Each file or directory that design documents name in their References, with "
            "those documents, newest first.", "", "| File | Documents |", "|---|---|"]
    for path in sorted(by_path):
        named = sorted(by_path[path], reverse=True)
        out.append(f"| `{path}` | " + ", ".join(f"[{n:04}]({name})" for n, name in named)
                   + " |")
    return "\n".join(out) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--check", action="store_true", help="fail if the roster is stale")
    parser.add_argument("--root", required=True, help="the copy of the repository")
    args = parser.parse_args()
    path = os.path.join(args.root, ROSTER)
    with open(path, encoding="utf-8") as f:
        roster = f.read()
    new = index(roster, documents(args.root))
    if args.check:
        if new != roster:
            print(f"{ROSTER} is out of date: run design_index.py", file=sys.stderr)
            return 1
        return 0
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(new)
    return 0


if __name__ == "__main__":
    sys.exit(main())
