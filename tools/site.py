#!/usr/bin/env python3
"""Lays out the documentation website's pages for Astro Starlight (design 0056).

    python3 tools/site.py [<site-dir>] [--ref <git-ref>] [--baseurl /sonde]

Writes the repository's Markdown into <site-dir>/src/content/docs/ (default: site/), with
front matter and links rewritten to the site's paths, and into <site-dir>/public/:
llms.txt and llms-full.txt for agents (design 0054), and a redirect for each page's old
address on the Jekyll site (`docs/guide/tools.html`). The pages written for the site alone,
the home page and the demos, are in site/ already and are left alone.
.github/workflows/docs.yml then builds the site with `npm run build` and puts the Doxygen
reference under api/. Source files stay on GitHub: a link to anything not on the site goes to
GitHub at --ref. Uses only the standard library.
"""

import argparse
import pathlib
import re
import shutil
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
REPO = "https://github.com/asgeir/sonde"
SITE_HOST = "https://asgeir.github.io"
SITE = SITE_HOST + "/sonde"

# Source file -> its file in the site's content (src/content/docs/).
PAGES = {
    "docs/README.md": "docs/index.md",
    "CHANGELOG.md": "changelog.md",
    "docs/design/README.md": "docs/design/index.md",
    **{str(p.relative_to(ROOT)): str(p.relative_to(ROOT))
       for p in sorted((ROOT / "docs/design").glob("[0-9]*.md"))},
    **{str(p.relative_to(ROOT)): str(p.relative_to(ROOT))
       for p in sorted([*(ROOT / "docs/guide").glob("*.md"), *(ROOT / "docs/examples").glob("*.md"),
                        *(ROOT / "docs/field-tests").glob("*.md")])},
}
# Directories copied beside the pages (their images).
ASSETS = ["docs/images", "docs/examples/images", "docs/field-tests/images"]
# Links to these go to the Doxygen reference instead.
API = {"docs/api-reference.md": "api/"}
# Each page's address on the Jekyll site, before 1.8, for its redirect: source -> old path.
OLD = {"CHANGELOG.md": "CHANGELOG.html", "docs/README.md": "docs/index.html",
       "docs/design/README.md": "docs/design/index.html"}

LINK = re.compile(r"(\]\()([^)\s]+)(\))")
FENCE = re.compile(r"^(```|~~~)")
GENERATED = ".generated-by-site-py"


def slug(content_file):
    """A content file's address below the site's root: "docs/guide/tools/", "docs/"."""
    path = pathlib.PurePosixPath(content_file).with_suffix("")
    if path.name == "index":
        path = path.parent
    text = str(path).lower()
    return "" if text == "." else text + "/"


def title_of(text, fallback):
    """The page's first level-1 heading, outside code blocks."""
    fenced = False
    for line in text.split("\n"):
        if FENCE.match(line):
            fenced = not fenced
        elif not fenced and line.startswith("# "):
            return line[2:].strip()
    return fallback


def repo_path_of(target, source):
    """target, a link in source, as a path from the repository's root, or None outside it."""
    path = target.partition("#")[0]
    resolved = (ROOT / source).parent.joinpath(path).resolve()
    try:
        return str(resolved.relative_to(ROOT)), resolved
    except ValueError:
        return None, resolved


def rewrite(target, source, ref, base):
    """Where a link in source (a path relative to the repository) to target points on the site."""
    if re.match(r"^[a-z]+:", target) or target.startswith("#"):
        return target  # a URL, or a heading on the same page
    _, hash_, fragment = target.partition("#")
    repo_path, resolved = repo_path_of(target, source)
    if repo_path is None:
        return target
    if repo_path in PAGES:
        return f"{base}/{slug(PAGES[repo_path])}" + hash_ + fragment
    if repo_path in API:
        return f"{base}/{API[repo_path]}"
    if any(repo_path == a or repo_path.startswith(a + "/") for a in ASSETS):
        return target  # copied beside the pages, so the relative path holds
    kind = "tree" if resolved.is_dir() else "blob"
    return f"{REPO}/{kind}/{ref}/{repo_path}" + hash_ + fragment


def quote(text):
    """text as a YAML double-quoted string."""
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"') + '"'


def convert(source, ref, base):
    """The content page for the Markdown file source: front matter with its title, the
    first heading left out (Starlight shows the title), links rewritten."""
    text = (ROOT / source).read_text(encoding="utf-8")
    title = title_of(text, pathlib.PurePosixPath(source).stem)
    out, fenced, dropped = [], False, False
    for line in text.split("\n"):
        if FENCE.match(line):
            fenced = not fenced
        if not fenced and not dropped and line.startswith("# "):
            dropped = True
            continue
        if not fenced:
            line = LINK.sub(lambda m: m.group(1) + rewrite(m.group(2), source, ref, base) + m.group(3), line)
        out.append(line)
    body = "\n".join(out).lstrip("\n")
    return f"---\ntitle: {quote(title)}\n---\n\n{body}"


def redirect(target):
    """A page that sends a browser on to target (an absolute path), with the #fragment it was
    opened with."""
    return f"""<!DOCTYPE html>
<meta charset="utf-8">
<title>Moved</title>
<link rel="canonical" href="{target}">
<script>location.replace("{target}" + location.hash);</script>
<meta http-equiv="refresh" content="0; url={target}">
<p>This page has moved to <a href="{target}">{target}</a>.</p>
"""


def redirects(base):
    """Old address -> new address, for every page: the Jekyll site's .html pages, and the
    notes/ pages from before 1.2."""
    out = {}
    for source, content in PAGES.items():
        new = f"{base}/{slug(content)}"
        old = OLD.get(source, str(pathlib.PurePosixPath(source).with_suffix(".html")))
        if old != slug(content) + "index.html":  # docs/index.html is still docs/: no redirect
            out[old] = new
        if source.startswith("docs/") and not source.startswith(("docs/design/", "docs/field-tests/")):
            out["notes/" + old[len("docs/"):]] = new
    return out


# llms.txt: the pages an agent should read, as plain Markdown, in order of need:
# (section, [(path, title, what it is for)]).
LLMS = [
    ("For coding agents", [
        ("docs/guide/for-agents.md", "Adding Sonde to an application",
         "the whole job, one page in order"),
        ("templates/agent-instructions.md", "Agent instructions",
         "what to paste into the application's CLAUDE.md or AGENTS.md"),
        ("templates/skills/sonde/SKILL.md", "The sonde skill",
         "how to check work in the running application, loaded when needed"),
        ("AGENTS.md", "Working on Sonde", "for an agent changing Sonde itself"),
    ]),
    ("Guides", [
        ("docs/guide/using.md", "Using Sonde in your application",
         "adding it to the build and the code, switching it on, connecting a client"),
        ("docs/guide/tools.md", "The built-in tools",
         "which tool answers which question, object specs, waiting, events, stack samples"),
        ("docs/guide/qml-windows.md", "QML windows and instruments",
         "windows an agent writes in QML, saved templates and trust, Sonde's instruments"),
        ("docs/guide/repro-scripts.md", "Repro scripts", "sonde run: a bug report as a script that checks itself"),
        ("docs/guide/extending.md", "Extending Sonde", "tools, resources and event sources of your own"),
        ("docs/guide/reference.md", "Reference",
         "environment variables, stability, security, troubleshooting, limitations"),
        ("docs/guide/agent-loop.md", "The agent loop",
         "letting an agent build, restart and check the application; IDE templates"),
        ("docs/guide/containers.md", "Containers", "applications in Docker containers"),
        ("docs/guide/without-qt.md", "Code that isn't Qt, and timing marks",
         "Sonde::Embedded; Sonde::mark and sonde marks across processes"),
        ("docs/guide/release.md", "Release builds", "an MCP interface for users, done safely"),
    ]),
    ("Optional", [
        ("docs/examples/invisible-overlay.md", "The button that stopped working",
         "a walkthrough of the tools on a real bug"),
        ("docs/examples/commit-that-broke.md", "The commit that broke Place order",
         "a repro script, and git bisect run"),
        ("CHANGELOG.md", "Changelog", "what changed in each release"),
        ("docs/guide/feedback.md", "Feedback on Sonde",
         "only when your user asks you for feedback on Sonde"),
    ]),
]


def llms(ref):
    """The site's llms.txt (llmstxt.org): what Sonde is, and links to the Markdown of the pages
    an agent needs, at ref."""
    out = ["# Sonde", "",
           "> An embeddable Model Context Protocol server for Qt 6.8+ applications: linked into a "
           "debug build, it lets an AI agent look inside the running application and drive it "
           "(object trees, properties, input, screenshots, the Qt log, QML windows of its own).",
           ""]
    out += ["## Everything in one file", "",
            f"- [The user guides in one file]({SITE}/llms-full.txt): for an agent that reads one "
            "page, most needed first", ""]
    for section, pages in LLMS:
        out += [f"## {section}", ""]
        for path, title, what in pages:
            if not (ROOT / path).is_file():
                sys.exit(f"site.py: llms.txt names {path}, which doesn't exist")
            out.append(f"- [{title}](https://raw.githubusercontent.com/asgeir/sonde/{ref}/{path}): {what}")
        out.append("")
    return "\n".join(out)


# llms-full.txt (design 0054): the user guides in one file, in order of what an agent most
# often needs, so a copy cut short still has what matters. (path, title); reference.md is
# taken in two parts, troubleshooting and limitations first.
FULL = [
    ("docs/guide/for-agents.md", "Adding Sonde to an application"),
    ("templates/agent-instructions.md", "Agent instructions"),
    ("templates/skills/sonde/SKILL.md", "The sonde skill"),
    ("docs/guide/tools.md", "The built-in tools"),
    ("docs/guide/features.md", "Features"),
    ("docs/guide/reference.md#troubleshooting", "Troubleshooting and limitations"),
    ("docs/guide/reference.md", "Reference"),
    ("docs/guide/using.md", "Using Sonde in your application"),
    ("docs/guide/qml-windows.md", "QML windows and instruments"),
    ("docs/guide/repro-scripts.md", "Repro scripts"),
    ("docs/guide/extending.md", "Extending Sonde"),
    ("docs/guide/agent-loop.md", "The agent loop"),
    ("docs/guide/containers.md", "Containers"),
    ("docs/guide/without-qt.md", "Code that isn't Qt, and timing marks"),
    ("docs/guide/release.md", "Release builds"),
    ("docs/guide/feedback.md", "Feedback on Sonde"),
]
# The sections of reference.md that come first.
FIRST_SECTIONS = ("Troubleshooting", "Limitations")


def sections(text):
    """text split at its level-2 headings, outside code blocks: [(heading or None, lines)]."""
    out, fenced = [(None, [])], False
    for line in text.split("\n"):
        if FENCE.match(line):
            fenced = not fenced
        if not fenced and line.startswith("## "):
            out.append((line[3:].strip(), []))
        out[-1][1].append(line)
    return out


def full_link(target, source, ref):
    """Where a link in source points from llms-full.txt: within the file for a page in it,
    else an absolute URL."""
    if re.match(r"^[a-z]+:", target) or target.startswith("#"):
        return target
    _, hash_, fragment = target.partition("#")
    repo_path, resolved = repo_path_of(target, source)
    if repo_path is None:
        return target
    if any(p.partition("#")[0] == repo_path for p, _ in FULL):
        return "#" + (fragment or pathlib.PurePosixPath(repo_path).stem)
    if repo_path in PAGES:
        return f"{SITE}/{slug(PAGES[repo_path])}" + hash_ + fragment
    if repo_path in API:
        return f"{SITE}/{API[repo_path]}"
    if any(repo_path == a or repo_path.startswith(a + "/") for a in ASSETS):
        return f"{REPO}/raw/{ref}/{repo_path}"
    kind = "tree" if resolved.is_dir() else "blob"
    return f"{REPO}/{kind}/{ref}/{repo_path}" + hash_ + fragment


def llms_full(ref):
    """The site's llms-full.txt: what Sonde is, a contents list with each part's own URL,
    then the parts, links made to work from the one file."""
    raw = f"https://raw.githubusercontent.com/asgeir/sonde/{ref}"
    out = ["# Sonde: the documentation in one file", "",
           "> An embeddable Model Context Protocol server for Qt 6.8+ applications: linked into a "
           "debug build, it lets an AI agent look inside the running application and drive it.",
           "",
           "The user guides, most needed first. If your copy stops before the end, fetch what "
           "is missing from its own URL below. Not included: the walkthroughs "
           f"({SITE}/docs/examples/invisible-overlay/), the changelog ({SITE}/changelog/) "
           f"and the design documents ({SITE}/docs/design/).",
           "", "## Contents", ""]
    for n, (path, title) in enumerate(FULL, 1):
        page = path.partition("#")[0]
        if not (ROOT / page).is_file():
            sys.exit(f"site.py: llms-full.txt names {page}, which doesn't exist")
        out.append(f"{n}. {title}: {raw}/{page}")
    out.append("")
    for path, title in FULL:
        page, _, part = path.partition("#")
        text = (ROOT / page).read_text(encoding="utf-8")
        split = sections(text)
        if page == "docs/guide/reference.md":
            first = [s for s in split if s[0] in FIRST_SECTIONS]
            if part:
                if len(first) != len(FIRST_SECTIONS):
                    sys.exit(f"site.py: reference.md has no {' or '.join(FIRST_SECTIONS)} section")
                split = first
            else:
                split = [s for s in split if s[0] not in FIRST_SECTIONS]
        out += ["", "---", "", f"<!-- {title}: {raw}/{page} -->", ""]
        if part:
            out += [f"# {title}", ""]
        fenced = False
        for _, lines in split:
            for line in lines:
                if FENCE.match(line):
                    fenced = not fenced
                if not fenced:
                    line = LINK.sub(lambda m: m.group(1) + full_link(m.group(2), page, ref) + m.group(3), line)
                out.append(line)
    return "\n".join(out).rstrip() + "\n"


def clear(directory):
    """Removes what an earlier run wrote into directory, as its list of written files says,
    so the site's own pages beside them stay."""
    listing = directory / GENERATED
    if not listing.is_file():
        return
    for name in listing.read_text(encoding="utf-8").split("\n"):
        target = directory / name
        if name and target.is_file():
            target.unlink()
    listing.unlink()


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("site", nargs="?", type=pathlib.Path, default=ROOT / "site")
    parser.add_argument("--ref", default="master", help="the git ref links to GitHub point at")
    parser.add_argument("--baseurl", default="/sonde", help="the site's path on its host")
    args = parser.parse_args()
    base = args.baseurl.rstrip("/")

    content = args.site / "src" / "content" / "docs"
    public = args.site / "public"
    written = {content: [], public: []}
    for directory in written:
        directory.mkdir(parents=True, exist_ok=True)
        clear(directory)

    def write(directory, name, text):
        target = directory / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(text, encoding="utf-8")
        written[directory].append(name)

    for source, dest in PAGES.items():
        write(content, dest, convert(source, args.ref, base))
    for asset in ASSETS:
        for f in sorted((ROOT / asset).rglob("*")):
            if f.is_file():
                name = str(f.relative_to(ROOT))
                (content / name).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(f, content / name)
                written[content].append(name)
    for old, new in redirects(base).items():
        write(public, old, redirect(new))
    write(public, "llms.txt", llms(args.ref))
    write(public, "llms-full.txt", llms_full(args.ref))
    for directory, names in written.items():
        (directory / GENERATED).write_text("\n".join(sorted(names)) + "\n", encoding="utf-8")
    print(f"site.py: {len(PAGES)} pages in {content}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
