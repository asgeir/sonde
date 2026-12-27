#!/usr/bin/env python3
"""What CI needs to run for this change (design 0097): the first job of ci.yml.

    python3 tools/ci_changes.py

Writes six outputs to $GITHUB_OUTPUT (or prints them, outside GitHub Actions):

    code   "true" if the build-and-test jobs run in full: test, packages, no-rtti, gcc,
           chaos, fuzz, docker, tsan
    build  "true" if the jobs with a compiler cache (test, packages, no-rtti) at least
           build, so that the cache on master, which pull requests start from, stays fresh
    lint   "true" if lint runs
    macos       "true" if test's macOS leg runs at all (design 0157)
    macos_code  "true" if it runs in full, as code says for the other legs
    legs   the test job's matrix, as JSON: LEGS, without the macOS leg unless macos

  - The hosted macOS leg runs on master, and on a pull request only from a fork or with the
    label "macos". The maintainer's other pull requests get the macos-local status from
    their pre-push hook instead, which ci-ok accepts. On master it runs in full unless the
    merged pull request's hosted macOS leg passed on master's tree.

  - A pull request runs everything, unless every file it changes is documentation:
    then only lint, which checks the links, the guide coverage, the skills and the site.
  - A push to master only builds, and runs lint, if master's tree is the tree of the pull
    request it merged, and that pull request's checks passed there; otherwise everything.
    GitHub lets a pull request read the caches master saved, not another pull request's.
  - Anything else (a manual run) runs everything.

Uses git, the GitHub API through GITHUB_TOKEN, and the event GitHub describes in
GITHUB_EVENT_PATH. Uses only the standard library.
"""

import json
import os
import subprocess
import sys
import urllib.request


# Markdown that a build or test reads, so it counts as code: the skills (templates/, plugins/,
# installed and checked by the package test), the examples' (the tour's TOUR.md, read by the
# smoke test), and the tool tables that tests/gui/test_catalogue.cpp checks.
READ_BY_TESTS = ("templates/", "plugins/", "examples/", "README.md", "docs/guide/tools.md")


def is_documentation(path):
    """Documentation: what can't change what a build or test does, but lint checks."""
    if path.startswith(READ_BY_TESTS):
        return False
    return (path.startswith(("docs/", "site/", ".github/ISSUE_TEMPLATE/")) or path.endswith(".md")
            or path == "LICENSE")


def git(*args):
    return subprocess.run(["git", *args], capture_output=True, text=True, check=True).stdout


def api(path):
    request = urllib.request.Request(f"https://api.github.com/repos/{os.environ['GITHUB_REPOSITORY']}/{path}",
                                     headers={"Authorization": f"Bearer {os.environ['GITHUB_TOKEN']}",
                                              "Accept": "application/vnd.github+json"})
    with urllib.request.urlopen(request, timeout=30) as response:
        return json.load(response)


def pull_request(event):
    """Everything, unless every changed file is documentation. The checkout is the merge of
    the pull request into its base, so its first parent is the base."""
    # --no-renames: a file moved into docs/ is a change to where it was, too.
    changed = git("diff", "--name-only", "--no-renames", "HEAD^1", "HEAD").splitlines()
    docs_only = bool(changed) and all(map(is_documentation, changed))
    print(f"{len(changed)} files changed; {'documentation only' if docs_only else 'code too'}")
    for path in changed:
        print(f"  {path}")
    pr = event.get("pull_request", {})
    fork = pr.get("head", {}).get("repo", {}).get("full_name") != event.get("repository", {}).get("full_name")
    label = any(l.get("name") == "macos" for l in pr.get("labels", []))
    macos = not docs_only and (fork or label)
    print(f"hosted macOS: {'yes' if macos else 'no'} ({'a fork' if fork else 'the label macos' if label else 'macos-local instead'})"
          if not docs_only else "hosted macOS: no (documentation only)")
    return {"code": not docs_only, "build": not docs_only, "lint": True, "macos": macos, "macos_code": macos}


# The test job's legs (ci.yml). second: another build of the libraries for the package test
# (design 0025). Linux checks a shared build on its own, with hidden visibility, so a library
# that uses another's unexported function fails to link there as on Windows; Windows installs
# a Release build beside the Debug one, which the Debug postfix allows. shared (Windows): a
# shared build on its own, the only one with the DLL exports and Sonde::Embedded, which
# Windows builds only as a DLL.
LEGS = [
    {"name": "Linux, Qt 6.8, GCC", "os": "ubuntu-24.04", "qt": "6.8.*",
     "second": "-DCMAKE_BUILD_TYPE=Debug -DBUILD_SHARED_LIBS=ON -DCMAKE_CXX_VISIBILITY_PRESET=hidden "
               "-DCMAKE_VISIBILITY_INLINES_HIDDEN=ON"},
    {"name": "macOS, Qt 6.12, Apple Clang", "os": "macos-15", "qt": "6.12.*"},
    {"name": "Windows, Qt 6.8, MSVC", "os": "windows-2025", "qt": "6.8.*"},
    # Windows' Release and shared builds, in a job beside its tests rather than after them
    # (design 0097): the Debug libraries, a Release build installed beside them, and a shared
    # build.
    {"name": "Windows, Qt 6.8, MSVC", "os": "windows-2025", "qt": "6.8.*", "packages": True,
     "second": "-DCMAKE_BUILD_TYPE=Release", "shared": "-DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=ON"},
]
MACOS_OS = "macos-15"
MACOS_LEG = "test (macOS"  # the start of the macOS leg's check run's name


def legs(macos):
    """LEGS, without the macOS leg unless macos."""
    return [leg for leg in LEGS if macos or leg["os"] != MACOS_OS]


def hosted_macos_passed(sha):
    """Whether the hosted macOS leg ran and passed on sha (not skipped for macos-local)."""
    runs = api(f"commits/{sha}/check-runs?per_page=100").get("check_runs", [])
    return any(run["name"].startswith(MACOS_LEG) and run["conclusion"] == "success" for run in runs)


def checks_passed(sha):
    """Whether every check run on sha passed or was skipped, ci-ok among them."""
    runs = api(f"commits/{sha}/check-runs?per_page=100").get("check_runs", [])
    bad = [f"{run['name']}: {run['status']} {run['conclusion']}" for run in runs
           if run["status"] != "completed" or run["conclusion"] not in ("success", "skipped", "neutral")]
    for line in bad:
        print(f"  not passed: {line}")
    # ci.yml's own gate must be among them: other workflows' checks alone say nothing.
    gated = any(run["name"] == "ci-ok" and run["conclusion"] == "success" for run in runs)
    if not gated:
        print("  no passed ci-ok")
    return gated and not bad


def master_push(event):
    """Only a build, if master's tree is a merged pull request's tested tree; else everything."""
    sha = event["after"]
    merged = [pr for pr in api(f"commits/{sha}/pulls") if pr.get("merged_at")]
    if not merged:
        print(f"{sha}: no merged pull request has it; running everything")
        return everything()
    pr = merged[0]
    head = pr["head"]["sha"]
    git("fetch", "--quiet", "--depth=1", "origin", head)
    ours, theirs = git("rev-parse", "HEAD^{tree}").strip(), git("rev-parse", f"{head}^{{tree}}").strip()
    if ours != theirs:
        print(f"master's tree isn't #{pr['number']}'s at {head[:12]} (master moved on); running everything")
        return everything()
    if not checks_passed(head):
        print(f"#{pr['number']}'s checks didn't all pass at {head[:12]}; running everything")
        return everything()
    print(f"master's tree is #{pr['number']}'s at {head[:12]}, whose checks passed: building only, to keep "
          f"the caches fresh")
    macos_code = not hosted_macos_passed(head)
    if macos_code:
        print(f"#{pr['number']} had macos-local, not the hosted macOS leg: running that leg in full")
    return {"code": False, "build": True, "lint": True, "macos": True, "macos_code": macos_code}


def everything():
    return {"code": True, "build": True, "lint": True, "macos": True, "macos_code": True}


def main():
    name = os.environ.get("GITHUB_EVENT_NAME", "")
    event = {}
    if os.environ.get("GITHUB_EVENT_PATH"):
        with open(os.environ["GITHUB_EVENT_PATH"]) as f:
            event = json.load(f)
    if name == "pull_request":
        decision = pull_request(event)
    elif name == "push" and os.environ.get("GITHUB_REF") == "refs/heads/master":
        try:
            decision = master_push(event)
        except Exception as e:  # anything unexpected: run everything, as before 0097
            print(f"couldn't tell ({e}); running everything")
            decision = everything()
    else:
        print(f"{name or 'not on GitHub Actions'}: running everything")
        decision = everything()
    lines = [f"{key}={'true' if value else 'false'}" for key, value in decision.items()]
    lines.append("legs=" + json.dumps(legs(decision["macos"]), separators=(",", ":")))
    out = os.environ.get("GITHUB_OUTPUT")
    if out:
        with open(out, "a") as f:
            f.write("\n".join(lines) + "\n")
    print("\n".join(lines))
    return 0


if __name__ == "__main__":
    sys.exit(main())
