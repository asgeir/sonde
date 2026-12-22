"""The workflow's built-in checks: links, design documents, the changelog and the branch.

This file is the same in every project that uses the workflow; a fix to it is made in the
project-workflow plugin and copied out. VERSION is the plugin's version it came from:
`python3 tools/workflow_checks.py` prints it, to compare with the plugin's. It knows nothing of a project's configuration:
each check takes the repository's root and its settings as arguments, and returns what it
found as (problems, note). No problems means it passed; the note, possibly empty, says
something worth knowing either way, such as why nothing was checked. The caller prints
them, and decides when each check runs.

Needs Python 3.8 or later, and git.
"""

import re
import subprocess

VERSION = "0.3.0"

STATUSES = {"Draft", "Accepted", "Implemented", "Superseded", "Withdrawn", "Active"}
DATE = re.compile(r"^\d{4}-\d{2}-\d{2}")
NO_CHANGELOG = re.compile(r"(?im)^Changelog:\s*none\s*$")


def git(root, *args, check=True):
    """Runs git in @p root with the caller's environment: in a hook during a partial
    commit, GIT_INDEX_FILE names a temporary index, and the staged files are only in it."""
    return subprocess.run(["git", *args], cwd=root, capture_output=True, text=True,
                          check=check).stdout


def current_branch(root):
    """The branch checked out, also before its first commit; empty when HEAD is detached."""
    return git(root, "symbolic-ref", "--short", "-q", "HEAD", check=False).strip()


def in_paths(path, paths):
    """Whether @p path is one of @p paths, or under one of them ("src/" or "src")."""
    return any(path == p.rstrip("/") or path.startswith(p.rstrip("/") + "/") for p in paths)


# --- links ---------------------------------------------------------------------------

def anchors(text):
    """The heading anchors of a Markdown document, by GitHub's rules."""
    out, seen = set(), {}
    for line in re.sub(r"```.*?```", "", text, flags=re.S).split("\n"):
        m = re.match(r"^#+\s+(.*)$", line)
        if m:
            title = re.sub(r"[`*]", "", m.group(1).strip().lower())
            slug = re.sub(r"[^\w\- ]", "", title).replace(" ", "-")
            n = seen.get(slug, 0)
            seen[slug] = n + 1
            out.add(slug if n == 0 else f"{slug}-{n}")
    return out


def check_links(root):
    """The relative links in the tracked Markdown files resolve, and so do their #headings."""
    problems = []
    for name in git(root, "ls-files", "*.md").splitlines():
        f = root / name
        if not f.exists():
            continue
        text = re.sub(r"```.*?```", "", f.read_text(encoding="utf-8"), flags=re.S)
        text = re.sub(r"`[^`\n]*`", "", text)
        for m in re.finditer(r"\]\(([^)\s]+)\)", text):
            target = m.group(1)
            if re.match(r"^[a-z][a-z0-9+.-]*:", target):
                continue  # http:, https:, mailto:
            path, _, fragment = target.partition("#")
            dest = (f.parent / path).resolve() if path else f
            if not dest.exists():
                problems.append(f"{name}: no such file: {target}")
            elif fragment and dest.suffix == ".md" and \
                    fragment not in anchors(dest.read_text(encoding="utf-8")):
                problems.append(f"{name}: no such heading: {target}")
    return problems, ""


# --- design documents ----------------------------------------------------------------

def design_header(text):
    """The rows of a design document's header table, before its first section."""
    rows = {}
    for line in text.split("\n## ", 1)[0].splitlines():
        m = re.match(r"^\|\s*\*\*(.+?)\*\*\s*\|\s*(.*?)\s*\|\s*$", line)
        if m:
            rows[m.group(1).strip()] = m.group(2).strip()
    return rows


def status_word(cell):
    """The status a header cell or roster cell starts with: "Accepted; phase 1 implemented"
    and "Implemented (steps 1, 2a)" give Accepted and Implemented."""
    return re.match(r"\W*([A-Za-z]*)", cell or "").group(1)


def numbers(cell):
    """The design numbers a cell links to, as in [0012](0012-short-name.md)."""
    return {int(n) for n in re.findall(r"\((\d{4})-[^)]*\.md\)", cell or "")}


def design_documents(root, design_dir):
    """The files of the design documents in @p design_dir, in the order of their numbers."""
    return sorted(f for f in (root / design_dir).glob("*.md")
                  if re.match(r"^\d{4}-[^/]*\.md$", f.name))


def roster_row(name, text):
    """The row of README.md's roster for the design document @p name, whose content is
    @p text: its number, its title without the number, its status in full, and, once
    Implemented, the date of its main commit: the first its "Implemented in" row names."""
    rows = design_header(text)
    title = re.sub(r"^#\s+(\d{4}:\s*)?", "", text.split("\n", 1)[0]).strip()
    status = rows.get("Status", "")
    date = ""
    if status_word(status) == "Implemented":
        implemented = rows.get("Implemented in", "")
        # A subject in quotes followed by its date, or else the row's first date.
        found = re.search(r'" \((\d{4}-\d{2}-\d{2})\)', implemented) \
            or re.search(r"(\d{4}-\d{2}-\d{2})", implemented)
        date = found.group(1) if found else ""
    return f"| [{name[:4]}]({name}) | {title} | {status} |" + (f" {date} |" if date else " |")


def write_roster(root, design_dir="docs/design"):
    """Writes README.md's roster from the documents: each one's row as roster_row() has it,
    a missing row after the one before it in number. Text around the rows, and a row whose
    document is gone, stay as they are. The numbers of the documents whose row changed."""
    roster = root / design_dir / "README.md"
    lines = roster.read_text(encoding="utf-8").splitlines()
    changed, last = [], None
    for f in design_documents(root, design_dir):
        want = roster_row(f.name, f.read_text(encoding="utf-8"))
        at = next((i for i, line in enumerate(lines)
                   if line.startswith("|") and f"]({f.name})" in line), None)
        if at is None:
            if last is None:  # the table's first row goes under its header
                last = next((i for i, line in enumerate(lines)
                             if re.match(r"^\|[-:| ]+\|\s*$", line)), len(lines) - 1)
            at = last + 1
            lines.insert(at, want)
            changed.append(f.name[:4])
        elif lines[at] != want:
            lines[at] = want
            changed.append(f.name[:4])
        last = at
    roster.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return changed


def check_roadmap(root, design_dir="docs/design", roadmap="docs/roadmap.md"):
    """Each Accepted design document is linked from @p roadmap. No program can tell whether
    a design is finished, but this makes someone say what is left of it, or notice that
    nothing is."""
    path = root / roadmap
    text = path.read_text(encoding="utf-8") if path.exists() else ""
    problems = []
    for f in design_documents(root, design_dir):
        status = design_header(f.read_text(encoding="utf-8")).get("Status")
        if status_word(status) == "Accepted" and f"/{f.name}" not in text:
            problems.append(f"{f.name} is Accepted, but {roadmap} has no link to it: add what "
                            "is left of it there, or, if nothing is left, set its status to "
                            "Implemented")
    return problems, ""


def check_design(root, design_dir="docs/design"):
    """The design documents in @p design_dir are named NNNN-short-name.md with no number
    taken twice, have a known status and their dates, an "Implemented in" row when
    Implemented and a "Superseded by" row when Superseded, link each other both ways, and
    each has a row in the directory's README.md, as write_roster() writes it. Gaps in the
    numbers are allowed: a document drafted on one branch takes its number while another
    branch holds the one before it."""
    directory = root / design_dir
    if not directory.is_dir():
        return [], f"no {design_dir}/: nothing to check"
    problems, docs = [], {}
    for f in sorted(directory.glob("*.md")):
        if f.name == "README.md":
            continue
        m = re.match(r"^(\d{4})-[a-z0-9]+(-[a-z0-9]+)*\.md$", f.name)
        if not m:
            problems.append(f"{f.name}: the name isn't NNNN-short-name.md (lower case)")
            continue
        number = int(m.group(1))
        if number in docs:
            problems.append(f"{f.name}: number {number:04} is taken by {docs[number][0]}")
            continue
        docs[number] = (f.name, design_header(f.read_text(encoding="utf-8")))
    for number, (name, rows) in docs.items():
        status = status_word(rows.get("Status"))
        if status not in STATUSES:
            problems.append(f"{name}: Status {rows.get('Status')!r} isn't one of "
                            f"{', '.join(sorted(STATUSES))}")
        for row in ("Created", "Updated"):
            if not DATE.match(rows.get(row, "")):
                problems.append(f"{name}: no {row} date (YYYY-MM-DD)")
        if status == "Implemented" and not rows.get("Implemented in"):
            problems.append(f"{name}: Implemented, but no 'Implemented in' row")
        if status == "Superseded" and not rows.get("Superseded by"):
            problems.append(f"{name}: Superseded, but no 'Superseded by' row")
        for row, reverse in (("Updates", "Updated by"), ("Supersedes", "Superseded by"),
                             ("Updated by", "Updates"), ("Superseded by", "Supersedes")):
            for other in numbers(rows.get(row)):
                if other not in docs:
                    problems.append(f"{name}: '{row}' names {other:04}, which doesn't exist")
                elif number not in numbers(docs[other][1].get(reverse)):
                    problems.append(f"{name}: '{row}' names {docs[other][0]}, whose "
                                    f"'{reverse}' row doesn't name {number:04}")
    roster = directory / "README.md"
    lines = roster.read_text(encoding="utf-8").splitlines() if roster.exists() else []
    for number, (name, rows) in docs.items():
        row = next((line for line in lines if f"({name})" in line and line.startswith("|")), None)
        if row is None:
            problems.append(f"README.md: no row for {name}")
            continue
        want = roster_row(name, (directory / name).read_text(encoding="utf-8"))
        if row != want:
            problems.append(f"README.md: the row for {name} isn't what the document says: "
                            f"{want}")
    if any(p.startswith("README.md: ") for p in problems):
        problems.append("write the roster's rows from the documents with: "
                        "python3 tools/check.py roster --fix")
    return problems, ""


# --- the changelog -------------------------------------------------------------------

def check_changelog(root, default_branch, code_paths, changelog="CHANGELOG.md",
                    strict=False):
    """A branch whose changes since @p default_branch touch @p code_paths changes
    @p changelog too, unless each commit that touches them has the trailer
    "Changelog: none" in its message. It
    compares with origin/<default_branch>, or else the local branch. With @p strict (as in
    CI, where a shallow checkout has neither), having neither is a problem rather than a
    reason to skip the check."""
    if current_branch(root) == default_branch:
        return [], f"on {default_branch}: nothing to compare with"
    base = git(root, "merge-base", "HEAD", f"origin/{default_branch}", check=False).strip() \
        or git(root, "merge-base", "HEAD", default_branch, check=False).strip()
    if not base:
        missing = f"no {default_branch} or origin/{default_branch} to compare with"
        if strict:
            return [f"{missing}: fetch it (in CI, with the checkout's history)"], ""
        return [], f"{missing}: not checked"
    changed = git(root, "diff", "--name-only", base, "HEAD").splitlines()
    if not any(in_paths(f, code_paths) for f in changed) or changelog in changed:
        return [], ""
    # The trailer excuses the commit that carries it, not the branch: a documentation
    # commit's "Changelog: none" says nothing about a later commit's code.
    unexcused, excused = [], 0
    for commit in git(root, "rev-list", "--no-merges", f"{base}..HEAD").split():
        if not any(in_paths(f, code_paths) for f in git(
                root, "diff-tree", "--no-commit-id", "--name-only", "-r", commit).splitlines()):
            continue
        if NO_CHANGELOG.search(git(root, "log", "-1", "--format=%B", commit)):
            excused += 1
        else:
            unexcused.append(git(root, "log", "-1", "--format=%h %s", commit).strip())
    if not unexcused:
        return [], f"{excused} commit(s) say \"Changelog: none\"" if excused else ""
    return [f"this branch changes code but not {changelog}. Add an entry under "
            "\"Unreleased\", or, for a change users can't see, add the trailer "
            "\"Changelog: none\" to the message of each commit that changes code:"] + \
        [f"  {line}" for line in unexcused], ""


# --- the branch ----------------------------------------------------------------------

def check_branch(root, default_branch):
    """Refuses a commit on @p default_branch: work goes on a branch and is merged through
    a pull request."""
    if current_branch(root) == default_branch:
        return [f"this is {default_branch}: commit on a branch, and merge it through a "
                "pull request"], ""
    return [], ""


if __name__ == "__main__":
    print(f"workflow_checks {VERSION}")
