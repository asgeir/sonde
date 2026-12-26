#!/usr/bin/env python3
"""What CI needs to run for this change (design 0097): the first job of ci.yml.

    python3 tools/ci_changes.py

Writes three outputs to $GITHUB_OUTPUT (or prints them, outside GitHub Actions):

    code   "true" if the build-and-test jobs run in full: test, packages, no-rtti, gcc,
           chaos, fuzz, docker, tsan
    build  "true" if the jobs with a compiler cache (test, packages, no-rtti) at least
           build, so that the cache on master, which pull requests start from, stays fresh
    lint   "true" if lint runs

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
    return {"code": not docs_only, "build": not docs_only, "lint": True}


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
        return {"code": True, "build": True, "lint": True}
    pr = merged[0]
    head = pr["head"]["sha"]
    git("fetch", "--quiet", "--depth=1", "origin", head)
    ours, theirs = git("rev-parse", "HEAD^{tree}").strip(), git("rev-parse", f"{head}^{{tree}}").strip()
    if ours != theirs:
        print(f"master's tree isn't #{pr['number']}'s at {head[:12]} (master moved on); running everything")
        return {"code": True, "build": True, "lint": True}
    if not checks_passed(head):
        print(f"#{pr['number']}'s checks didn't all pass at {head[:12]}; running everything")
        return {"code": True, "build": True, "lint": True}
    print(f"master's tree is #{pr['number']}'s at {head[:12]}, whose checks passed: building only, to keep "
          f"the caches fresh")
    return {"code": False, "build": True, "lint": True}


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
            decision = {"code": True, "build": True, "lint": True}
    else:
        print(f"{name or 'not on GitHub Actions'}: running everything")
        decision = {"code": True, "build": True, "lint": True}
    lines = [f"{key}={'true' if value else 'false'}" for key, value in decision.items()]
    out = os.environ.get("GITHUB_OUTPUT")
    if out:
        with open(out, "a") as f:
            f.write("\n".join(lines) + "\n")
    print("\n".join(lines))
    return 0


if __name__ == "__main__":
    sys.exit(main())
