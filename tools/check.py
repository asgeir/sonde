#!/usr/bin/env python3
"""Sonde's code-hygiene checks, shared by the git hooks and the mise tasks.

    python3 tools/check.py <command>

Commands:
    format        format every tracked C++ file in place (Qt style, .clang-format),
                  and list the untracked ones that aren't formatted, leaving them alone
    format --untracked  format the untracked C++ files too
    format-check  fail if any tracked C++ file isn't formatted; list the untracked
                  ones that aren't, without failing
    test          build, then the unit tests and the end-to-end smoke test, with and
                  without SONDE_THREADED=1, side by side
    unit          the unit tests alone (after a build)
    smoke         the smoke test alone (after a build)
    smoke-threaded  the smoke test with SONDE_THREADED=1 (after a build)
    lint          clang-tidy, Doxygen, the documentation link check and the guide coverage check
    design        the design documents are well formed, link each other both ways, and the
                  roster has each one's row as the document says; each Accepted one is
                  on the roadmap (not checked at a commit); none still says "unreleased"
                  once a release has it (designs 0104 and 0148)
    roster --fix  write the roster's rows from the documents: title, status and date
    planted       the files that keep a planted bug and no test reproduces it are as recorded
                  in tools/planted.json (design 0104)
    planted --update  record their digests again, after a change meant to keep the bug
    changelog     a branch that changes what ships changes CHANGELOG.md too, unless one of
                  its commits has the trailer "Changelog: none" (design 0104)
    branch        fail on master (design 0104)
    secrets       gitleaks over the whole history, with .gitleaks.toml (design 0104)
    pre-commit    what the pre-commit hook runs (see below)
    smoke-both    the smoke test with and without SONDE_THREADED=1, side by side
    pre-push      what the pre-push hook runs (see below)
    hooks         install the git hooks (git config core.hooksPath .githooks)

pre-commit checks what is being committed:
    - it isn't on master
    - what is staged has no secrets (gitleaks)
    - staged C++ files are formatted (their staged content, not the working copy).
      A file that isn't is formatted and staged again, unless it has unstaged
      changes too; then the commit stops
    - staged Python files compile
    - if Markdown is staged, the documentation links resolve
    - if a design document is staged, the design documents are consistent
    - if a file in tools/planted.json, or the file itself, is staged, it is as recorded
    - if Markdown, code or build files are staged, every feature is in a guide, the
      skills meet the Agent Skills format (tests/check_skill.py), the skill's reference
      files match the guides they are copied from (tools/skill_references.py),
      and the website's agent files and design pages are whole (tests/check_coverage.py,
      tests/check_site.py)
    - if code or build files are staged: build and unit tests. If they pass and
      nothing is left unstaged, the tree is recorded as tested (design 0097)

pre-push checks what is being pushed: design, planted, changelog, secrets, format-check, build, the unit tests (unless
HEAD's tree was recorded at a commit and nothing has changed since), both smoke
tests side by side, and lint

Environment:
    SONDE_BUILD_DIR   the build directory to use (default: build); configured
                      as a Debug build with Ninja if it doesn't exist
    GITHUB_ACTIONS    when "true" (as GitHub sets it), a failing step's output is also
                      printed as an error annotation, readable without signing in
    SONDE_REQUIRE_TOOLS  if set, lint fails when clang-tidy or Doxygen wasn't found
                      when configuring, and secrets when gitleaks isn't installed,
                      instead of skipping that check (as CI does)
    SONDE_SMOKE_TIMEOUT  seconds the smoke test may take (default 300), for slow builds
    CI                when "true" (as GitHub sets it), the changelog check fails if there is
                      no master or origin/master to compare with, rather than skipping
    SONDE_PUSHED      the commits being pushed, as the pre-push hook sets it: on macOS,
                      once the checks pass, the one that is HEAD, with nothing changed
                      since, gets the macos-local status (tools/macos_status.py, design 0157)
    CLANG_FORMAT      the clang-format to use (default: the one on PATH, as
                      pinned by mise.toml, or Homebrew's LLVM)

The build and tests run on the working tree, so unstaged changes are part of
what is tested; the hook says so when there are any. Skip the hooks once with
`git commit --no-verify` (or `git push --no-verify`).
"""

import os
import pathlib
import re
import shutil
import signal
import subprocess
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor

import workflow_checks  # beside this file: the project-workflow plugin's checks, copied unchanged (0104)

ROOT = pathlib.Path(__file__).resolve().parent.parent
CPP = (".cpp", ".h")
# Changes under these paths need a build and the tests; docs-only commits don't. README.md and
# tools.md hold the tool tables that tests/gui/test_catalogue.cpp checks.
CODE_PATHS = ("src/", "tests/", "tools/", "examples/", "cmake/", "CMakeLists.txt", ".clang-tidy", "Doxyfile",
              "README.md", "docs/guide/tools.md")
# What ships: a branch that changes these needs a changelog entry (design 0104).
SHIPPED_PATHS = ("src/", "tools/cli/", "tools/bridge/", "cmake/", "CMakeLists.txt", "templates/", "plugins/")
DESIGN_DIR = "docs/design"
ROADMAP = "docs/roadmap.md"
# The files that keep a planted bug no test reproduces, with their digests (design 0104).
PLANTED_FILE = "tools/planted.json"


# What `git rev-parse --local-env-vars` lists: git sets some of them (GIT_DIR, GIT_INDEX_FILE)
# for the hooks it runs. Inherited, they point every git command at this repository, wherever
# it runs: the smoke test's `git init` in a temporary directory then reinitialised this one,
# and set core.bare=true in its configuration, which every worktree of it shares.
GIT_REPOSITORY_VARIABLES = (
    "GIT_ALTERNATE_OBJECT_DIRECTORIES", "GIT_CONFIG", "GIT_CONFIG_PARAMETERS", "GIT_CONFIG_COUNT",
    "GIT_OBJECT_DIRECTORY", "GIT_DIR", "GIT_WORK_TREE", "GIT_IMPLICIT_WORK_TREE", "GIT_GRAFT_FILE",
    "GIT_INDEX_FILE", "GIT_NO_REPLACE_OBJECTS", "GIT_REPLACE_REF_BASE", "GIT_PREFIX",
    "GIT_SHALLOW_FILE", "GIT_COMMON_DIR")


def program_env(**extra):
    """The environment for the build and the tests: this one, without git's variables for this
    repository, so that nothing they run (CMake fetching GoogleTest, the smoke test's own
    repositories, sonde migrate's git mv) acts on it. git() keeps them: a commit of some
    paths only has its own index."""
    env = {k: v for k, v in os.environ.items() if k not in GIT_REPOSITORY_VARIABLES
           and not k.startswith("GIT_CONFIG_KEY_") and not k.startswith("GIT_CONFIG_VALUE_")}
    env.update(extra)
    return env


def git(*args, input=None):
    """Output of a git command in the repository (bytes if input is bytes)."""
    text = not isinstance(input, bytes)
    return subprocess.run(["git", *args], cwd=ROOT, input=input, capture_output=True, text=text, check=True).stdout


CURRENT_STEP = ""


def step(name):
    global CURRENT_STEP
    CURRENT_STEP = name
    print(f"--- {name}", flush=True)
    return time.monotonic()


def show_failure(lines):
    """Prints the end of a failed command's output; on GitHub Actions, also as an error annotation,
    which the run's summary page shows without signing in (its logs need a sign-in)."""
    print("\n".join("    " + line for line in lines))
    if os.environ.get("GITHUB_ACTIONS") == "true":
        text = "\n".join(lines).replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")
        title = CURRENT_STEP.replace("%", "%25").replace(",", "%2C").replace(":", "%3A")
        print(f"::error title={title}::{text}", flush=True)


def done(start, ok=True, note=""):
    print(f"    {'ok' if ok else 'FAILED'} ({time.monotonic() - start:.1f} s){' ' + note if note else ''}", flush=True)
    return ok


def run(command, tail=40):
    """Runs command in the repository; prints the end of its output if it fails. Returns success."""
    result = subprocess.run(command, cwd=ROOT, env=program_env(), capture_output=True, text=True)
    if result.returncode != 0:
        show_failure((result.stdout + result.stderr).splitlines()[-tail:])
    return result.returncode == 0


# --- clang-format ------------------------------------------------------------------

def pinned_clang_format():
    """The clang-format version mise.toml pins, e.g. "23.1.5", or None."""
    m = re.search(r'"pipx:clang-format"\s*=\s*"([^"]+)"', (ROOT / "mise.toml").read_text(encoding="utf-8"))
    return m.group(1) if m else None


def clang_format():
    """Path of the clang-format to use; warns if its version isn't the pinned one."""
    exe = os.environ.get("CLANG_FORMAT") or shutil.which("clang-format")
    if not exe and pathlib.Path("/opt/homebrew/opt/llvm/bin/clang-format").exists():
        exe = "/opt/homebrew/opt/llvm/bin/clang-format"
    if not exe:
        sys.exit("check.py: clang-format not found; run `mise install`, or set CLANG_FORMAT")
    version = subprocess.run([exe, "--version"], capture_output=True, text=True).stdout
    pinned = pinned_clang_format()
    if pinned and pinned not in version:
        print(f"    warning: {exe} is not clang-format {pinned} (mise.toml); other versions format some code "
              f"differently. Run `mise install` and commit from a mise environment.")
    return exe


def tracked_cpp():
    return [f for f in git("ls-files").splitlines() if f.endswith(CPP)]


def untracked_cpp():
    """C++ files git doesn't track and doesn't ignore: new files not yet added."""
    return [f for f in git("ls-files", "--others", "--exclude-standard").splitlines() if f.endswith(CPP)]


def warn_untracked(exe):
    """Lists the untracked C++ files that aren't formatted. They are left alone: an
    untracked file may be work its author isn't ready to have changed."""
    bad = unformatted(exe, untracked_cpp())
    if not bad:
        return
    print(f"    warning: {len(bad)} untracked C++ file(s) not formatted, and left alone:")
    for f in bad:
        print(f"      {f}")
    print("    Stage them (git add) and format again, or format them with "
          "`python3 tools/check.py format --untracked`. To keep other untracked files "
          "as they are, stash them first (git stash push --include-untracked -- FILES).")


def unformatted(exe, files):
    """The files whose working-tree content clang-format would change, checked a core's
    worth at a time (design 0097)."""
    def needs_formatting(f):
        content = (ROOT / f).read_bytes()
        formatted = subprocess.run([exe, f"--assume-filename={f}"], cwd=ROOT, input=content,
                                   capture_output=True, check=True).stdout
        return formatted != content
    with ThreadPoolExecutor(os.cpu_count() or 4) as pool:
        return [f for f, bad in zip(files, pool.map(needs_formatting, files)) if bad]


def format_staged(files):
    """Formats the staged C++ files that need it, and stages the result.

    Only a file whose working copy is the same as its staged content is
    rewritten: in a partly staged file, the unstaged changes would end up in
    the commit. Such a file fails the check, as before.
    """
    start = step("clang-format: formatting staged C++ files")
    exe = clang_format()
    fixed, partial = [], []
    for f in files:
        content = git("show", f":{f}", input=b"")
        formatted = subprocess.run([exe, f"--assume-filename={f}"], cwd=ROOT, input=content,
                                   capture_output=True, check=True).stdout
        if formatted == content:
            continue
        path = ROOT / f
        if not path.is_file() or path.read_bytes() != content:
            partial.append(f)
            continue
        path.write_bytes(formatted)
        git("add", "--", f)
        fixed.append(f)
    for f in fixed:
        print(f"    formatted and staged: {f}")
    for f in partial:
        print(f"    not formatted, and partly staged: {f}")
    if partial:
        print("    Format it (`mise run format`), check the result, and stage it again.")
    return done(start, not partial)


def format_all(untracked=False):
    start = step("clang-format: formatting every C++ file")
    exe = clang_format()
    files = tracked_cpp() + (untracked_cpp() if untracked else [])
    subprocess.run([exe, "-i", *files], cwd=ROOT, check=True)
    if not untracked:
        warn_untracked(exe)
    return done(start, note=f"{len(files)} files")


def format_check():
    start = step("clang-format: checking every C++ file")
    exe = clang_format()
    bad = unformatted(exe, tracked_cpp())
    for f in bad:
        print(f"    not formatted: {f}")
    if bad:
        print("    Fix with `mise run format` (or `python3 tools/check.py format`), then stage the result.")
    warn_untracked(exe)
    return done(start, not bad)


# --- build and tests ------------------------------------------------------------------

def build_dir():
    return ROOT / os.environ.get("SONDE_BUILD_DIR", "build")


def build():
    start = step(f"build ({build_dir().relative_to(ROOT)})")
    if not (build_dir() / "CMakeCache.txt").exists():
        if not run(["cmake", "-S", str(ROOT), "-B", str(build_dir()), "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Debug"]):
            return done(start, False)
    return done(start, run(["cmake", "--build", str(build_dir())]))


def failed_test_output(ctest_output, lines=300):
    """The output of each failed test in a ctest --output-on-failure run: the result line and
    the block printed under it, which ctest keeps together even in a parallel run."""
    result_line = re.compile(r"^\s*\d+/\d+ Test\s+#\d+:")
    blocks, current = [], None
    for line in ctest_output.splitlines():
        if result_line.match(line) or re.match(r"^\s*Start\s+\d+:", line) \
                or re.match(r"^\d+% tests passed", line):
            if current:
                blocks.append(current)
            current = [line] if result_line.match(line) and "Passed" not in line \
                and "Not Run" not in line and "Skipped" not in line else None
        elif current is not None:
            current.append(line)
    if current:
        blocks.append(current)
    # Every failed test gets a share, its start (the first failed check) and its end: the last
    # lines alone may be one test's, without what failed in it.
    share = max(20, lines // max(1, len(blocks)))
    return [line for block in blocks for line in
            (block if len(block) <= share else
             [*block[:share // 2], f"    ... {len(block) - share} lines ...", *block[-(share - share // 2):]])]


def unit_tests():
    start = step("unit tests (ctest)")
    jobs = str(os.cpu_count() or 4)
    command = ["ctest", "--test-dir", str(build_dir()), "--output-on-failure"]
    result = subprocess.run([*command, "-j", jobs], cwd=ROOT, env=program_env(), capture_output=True, text=True)
    if result.returncode == 0:
        return done(start)
    # A failure fails the step, even if the test passes when run again: a test that fails
    # under the parallel run's load and passes alone almost always has a timing assumption
    # (a fixed wait, a shared port or file, a callback on another thread) that is worth
    # finding. Running the failed tests again on their own only says which kind it is.
    failed = [line.strip() for line in result.stdout.splitlines() if line.strip().endswith("(Failed)")]
    rerun = subprocess.run([*command, "--rerun-failed"], cwd=ROOT, env=program_env(), capture_output=True,
                           text=True)
    hint = ("They failed again when run on their own." if rerun.returncode != 0 else
            "They passed when run again on their own: look for a timing assumption, such as a "
            "fixed wait, a port or file shared with a test running at the same time, or a "
            "callback that runs on another thread.")
    show_failure(["Failed:", *failed, hint, "", *failed_test_output(result.stdout)])
    return done(start, False)


# Seconds; it takes about 15. SONDE_SMOKE_TIMEOUT raises it for slow builds (design 0032).
SMOKE_TIMEOUT = int(os.environ.get("SONDE_SMOKE_TIMEOUT", "300"))


def kill_tree(process):
    """Ends process and everything it started: on Windows its tree, elsewhere its session's
    process group (run_watched starts it in a session of its own)."""
    if os.name == "nt":
        subprocess.run(["taskkill", "/PID", str(process.pid), "/T", "/F"], capture_output=True)
    else:
        try:
            os.killpg(process.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass  # all of it has ended


def run_watched(command, env=None, timeout=SMOKE_TIMEOUT, live=None):
    """Runs command with a time limit; returns (success, its output lines).

    On GitHub Actions each line is printed as it comes, so a log shows how far a hung run
    got. A run that outlives timeout is ended with everything it started. If a process it
    started still holds its output after it exits, that is reported instead of waited on.
    """
    if live is None:
        live = os.environ.get("GITHUB_ACTIONS") == "true"
    env = dict(env or program_env(), PYTHONUNBUFFERED="1")  # lines as they come, not at exit
    # A session of its own, so that kill_tree() reaches the applications it starts too.
    process = subprocess.Popen(command, cwd=ROOT, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True, errors="replace",
                               start_new_session=os.name != "nt")
    lines = []

    def read():
        for line in process.stdout:
            lines.append(line.rstrip("\n"))
            if live:
                print("    " + lines[-1], flush=True)
    reader = threading.Thread(target=read, daemon=True)
    reader.start()
    try:
        status = process.wait(timeout)
    except subprocess.TimeoutExpired:
        kill_tree(process)
        process.wait()
        reader.join(5)
        return False, lines + [f"timed out after {timeout} s, and was ended"]
    except KeyboardInterrupt:
        kill_tree(process)  # in its own session, Ctrl-C at the terminal doesn't reach it
        raise
    reader.join(10)
    if reader.is_alive():
        kill_tree(process)
        return False, lines + ["exited, but a process it started still held its output open; it was ended"]
    return status == 0, lines


def smoke_test(threaded=False):
    """The end-to-end test; with threaded, with the server's transports on a worker thread."""
    start = step("smoke test" + (" (SONDE_THREADED=1)" if threaded else ""))
    env = program_env(SONDE_THREADED="1") if threaded else None
    ok, lines = run_watched([sys.executable, "tests/smoke_test.py", str(build_dir())], env=env)
    if not ok:
        show_failure(smoke_failures(lines))
    return done(start, ok)


SMOKE_BOTH = "smoke tests, with and without SONDE_THREADED=1, side by side"


def start_smoke_tests():
    """Starts the smoke test with and without SONDE_THREADED=1, side by side: each waits on
    its applications more than it computes (design 0097). They print nothing until
    finish_smoke_tests(), so other steps can run and print meanwhile (design 0162)."""
    # Each in its own half of the smoke test's port blocks, so the two never meet.
    runs = {"smoke test": program_env(SONDE_SMOKE_PORT_HALF="0"),
            "smoke test (SONDE_THREADED=1)": program_env(SONDE_THREADED="1", SONDE_SMOKE_PORT_HALF="1")}
    command = [sys.executable, "tests/smoke_test.py", str(build_dir())]
    # SONDE_SMOKE_SERIAL=1: one after the other. Windows CI sets it: on its slower 4-core
    # runners the two starved each other's main threads, and calls took seconds (0097).
    pool = ThreadPoolExecutor(1 if os.environ.get("SONDE_SMOKE_SERIAL") == "1" else len(runs))
    futures = {name: pool.submit(run_watched, command, env=env, live=False) for name, env in runs.items()}
    return time.monotonic(), pool, futures


def finish_smoke_tests(started, note=""):
    """Waits for the smoke tests start_smoke_tests() started, and reports them, each one's
    failures under its own name."""
    start, pool, futures = started
    results = {name: future.result() for name, future in futures.items()}
    pool.shutdown()
    step(SMOKE_BOTH)
    ok = True
    for name, (passed, lines) in results.items():
        if not passed:
            ok = False
            show_failure([f"{name} failed:", *smoke_failures(lines)])
        else:
            # Where the time went, for the slow sections (design 0097).
            for line in lines:
                if line.startswith(("slowest sections", "slowest steps", "slowest stalls")):
                    print(f"    {name}: {line}", flush=True)
    return done(start, ok, note)


def smoke_tests_together():
    return finish_smoke_tests(start_smoke_tests())


def smoke_beside_lint():
    """The smoke tests and the lint at once: the smoke tests mostly wait, clang-tidy computes
    (design 0162). The lint's steps print as they end; the smoke tests' after them."""
    started = start_smoke_tests()
    linted = lint()
    return finish_smoke_tests(started, "(beside the lint)") and linted


def smoke_failures(lines, tail=40, most=40):
    """What to show of a failed smoke test: each check that failed ("  FAIL ..."), which can
    be far above the end, with the lines its message goes on over (a stall's stack), then
    the last lines, for a crash or a timeout."""
    last = lines[-tail:]
    failed, taking = [], 0
    for line in lines[:-tail]:
        if line.startswith("  FAIL "):
            failed.append(line)
            taking = most
        elif taking and line and not line.startswith(("  ok ", "  skip ")) and line[0].isspace():
            failed.append(line)
            taking -= 1
        else:
            taking = 0
    return failed + (["  ..."] if failed else []) + last


def test():
    return build() and unit_tests() and smoke_tests_together()


# --- lint ----------------------------------------------------------------------------

def findings(output, context=12, most=400):
    """What to show of a failed lint target: every diagnostic ("file:line:col: error: ...")
    with the lines after it, up to the next one, since the tools' progress lines would
    push them out of a plain tail; or the last 40 lines if there is none (a crash)."""
    lines = output.splitlines()
    starts = [i for i, line in enumerate(lines) if re.search(r":\d+(:\d+)?: (error|warning):", line)]
    if not starts:
        return lines[-40:]
    shown = []
    for n, i in enumerate(starts):
        end = min(i + context, starts[n + 1] if n + 1 < len(starts) else len(lines))
        shown.extend(lines[i:end])
    return shown[:most] + (["(more findings cut)"] if len(shown) > most else [])


def cmake_target(name, label):
    """Builds target name."""
    start = step(label)
    result = subprocess.run(["cmake", "--build", str(build_dir()), "--target", name], cwd=ROOT,
                            env=program_env(), capture_output=True, text=True)
    output = result.stdout + result.stderr
    if result.returncode == 0:
        return done(start, True)
    if "unknown target" in output:
        if os.environ.get("SONDE_REQUIRE_TOOLS"):
            return done(start, False, f"no '{name}' target: its tool wasn't found when configuring")
        return done(start, True, f"skipped: no '{name}' target (its tool wasn't found when configuring)")
    show_failure(findings(output))
    return done(start, False)


def links():
    start = step("documentation links")
    return done(start, run([sys.executable, "tests/check_links.py"]))


def coverage():
    start = step("every feature in a guide")
    ok = run([sys.executable, "tests/check_coverage.py"])
    ok = run([sys.executable, "tests/check_skill.py"]) and ok  # design 0088
    ok = run([sys.executable, "tools/skill_references.py", "--check"]) and ok  # design 0123
    return done(start, run([sys.executable, "tests/check_site.py"]) and ok)


def workflow_check(name, found):
    """Reports what one of workflow_checks' checks found: its (problems, note)."""
    problems, note = found
    start = step(name)
    if problems:
        show_failure(problems)
    return done(start, not problems, note)


def released_but_unreleased():
    """Design documents whose Status still says "unreleased" though a release has the
    commits their "Implemented in" row names: a v* tag has them all, or this is a release
    commit (the changelog has no "Unreleased" section) and the branch has them. A document
    whose commits aren't all found, by subject, is left alone."""
    by_subject = {}
    try:
        log = git("log", "--format=%H%x09%s", "HEAD")
    except subprocess.CalledProcessError:
        return []
    for line in log.splitlines():
        sha, _, subject = line.partition("\t")
        by_subject.setdefault(subject, sha)
        by_subject.setdefault(re.sub(r" \(#\d+\)$", "", subject), sha)  # a squash merge's
    tags = git("tag", "--list", "v*", "--sort=v:refname").split()
    changelog_text = (ROOT / "CHANGELOG.md").read_text(encoding="utf-8")
    releasing = not re.search(r"^## Unreleased\s*$", changelog_text, re.M)
    problems = []
    for doc in sorted((ROOT / DESIGN_DIR).glob("[0-9][0-9][0-9][0-9]-*.md")):
        text = doc.read_text(encoding="utf-8")
        status = re.search(r"^\| \*\*Status\*\* \| (.*) \|$", text, re.M)
        if not status or "unreleased" not in status.group(1).lower():
            continue
        row = re.search(r"^\| \*\*Implemented in\*\* \| (.*) \|$", text, re.M)
        subjects = re.findall(r'"(.+?)" \(\d{4}-\d{2}-\d{2}\)', row.group(1)) if row else []
        shas = [by_subject.get(subject) for subject in subjects]
        if not shas or None in shas:
            continue
        name = f"{DESIGN_DIR}/{doc.name}"
        released = next((tag for tag in tags if all(
            subprocess.run(["git", "merge-base", "--is-ancestor", sha, tag], cwd=ROOT,
                           env=program_env()).returncode == 0 for sha in shas)), None)
        if released:
            version = released.removeprefix("v")
            problems.append(f'{name}: its Status says "unreleased", but {released} has its commits: '
                            f'say "Implemented (released in {version})"')
        elif releasing:
            problems.append(f'{name}: its Status says "unreleased", but this release commit has its '
                            'commits (the changelog has no "Unreleased" section): say '
                            '"Implemented (released in X.Y.Z)"')
    return problems


def roster():
    """Writes the design roster's rows from the documents (design 0148)."""
    changed = workflow_checks.write_roster(ROOT, DESIGN_DIR)
    print(f"wrote {len(changed)} row(s) of {DESIGN_DIR}/README.md: {', '.join(changed)}" if changed
          else "the roster is as the documents say")
    return True


def design(accepted=True):
    """The design documents' check. With @p accepted, also that each Accepted one is on the
    roadmap; not at a commit, since a design is accepted, and committed, before its code
    (design 0148)."""
    problems, note = workflow_checks.check_design(ROOT, DESIGN_DIR)
    problems = problems + released_but_unreleased()
    if accepted:
        problems += workflow_checks.check_roadmap(ROOT, DESIGN_DIR, ROADMAP)[0]
    return workflow_check("design documents", (problems, note))


def planted_digest(path, staged=False):
    """The SHA-256 of a file, its staged content or its working copy, with Windows' line
    endings made Unix's; None if it doesn't exist."""
    import hashlib
    try:
        data = git("show", f":{path}", input=b"") if staged else (ROOT / path).read_bytes()
    except (subprocess.CalledProcessError, FileNotFoundError):
        return None
    if isinstance(data, str):
        data = data.encode("utf-8")
    return hashlib.sha256(data.replace(b"\r\n", b"\n")).hexdigest()


def planted(staged=False, update=False):
    """The files that keep a planted bug no test reproduces are as tools/planted.json records
    them (design 0104): a change to one has to say so, by recording its digest again."""
    import json
    start = step("planted bugs, staged" if staged else "planted bugs")
    path = ROOT / PLANTED_FILE
    recorded = json.loads(path.read_text(encoding="utf-8"))
    if update:
        for name, entry in recorded["files"].items():
            entry["sha256"] = planted_digest(name)
        path.write_text(json.dumps(recorded, indent=2) + "\n", encoding="utf-8")
        return done(start, True, f"recorded {len(recorded['files'])} digests in {PLANTED_FILE}")
    problems = []
    for name, entry in recorded["files"].items():
        digest = planted_digest(name, staged)
        if digest is None:
            problems.append(f"{name}: gone, but it keeps {entry['keeps']}")
        elif digest != entry["sha256"]:
            problems.append(f"{name}: changed, and it keeps {entry['keeps']}")
    if problems:
        problems.append("Don't fix a planted bug (AGENTS.md). If the change keeps it, record the "
                        "file again with `python3 tools/check.py planted --update`, in the same commit.")
        show_failure(problems)
    return done(start, not problems)


def changelog():
    return workflow_check("changelog", workflow_checks.check_changelog(
        ROOT, "master", SHIPPED_PATHS, "CHANGELOG.md", strict=os.environ.get("CI") == "true"))


def branch():
    return workflow_check("branch", workflow_checks.check_branch(ROOT, "master"))


def secrets(staged=False):
    """gitleaks, with the repository's .gitleaks.toml: on what is staged, or on the whole
    history. git's hook variables stay in its environment: during `git commit -a` or
    `git commit FILE` the staged files are only in the index GIT_INDEX_FILE names."""
    start = step("secrets, staged" if staged else "secrets, whole history")
    exe = shutil.which("gitleaks")
    if exe is None:
        if os.environ.get("SONDE_REQUIRE_TOOLS"):
            return done(start, False, "gitleaks isn't installed (mise install)")
        return done(start, True, "skipped: gitleaks isn't installed (mise install)")
    command = [exe, "git", "--redact", "--no-banner", "--no-color"]
    if staged:
        command += ["--pre-commit", "--staged"]
    result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True)
    if result.returncode != 0:
        show_failure((result.stdout + result.stderr).splitlines()[-40:] + [
            "A secret: take it out, and rotate it if it was ever pushed. Not a secret: allow it",
            "in .gitleaks.toml, saying why."])
    return done(start, result.returncode == 0)


def lint():
    return (cmake_target("clang-tidy", "clang-tidy") and cmake_target("docs", "Doxygen (warnings are errors)")
            and links() and coverage())


# --- hooks ---------------------------------------------------------------------------

def tested_trees_file():
    return build_dir() / ".tested-trees"


def configuration():
    """A hash of the build's CMakeCache.txt: a reconfigure (another Qt, another option) makes
    the trees tested before it stale."""
    import hashlib
    cache = build_dir() / "CMakeCache.txt"
    return hashlib.sha256(cache.read_bytes()).hexdigest()[:16] if cache.exists() else "none"


def record_tested_tree():
    """Records the index's tree as built and unit-tested, if the working tree is the same:
    otherwise what was tested isn't what is committed (design 0097)."""
    if git("diff", "--name-only").strip():
        return
    entry = f"{git('write-tree').strip()} {configuration()}"
    path = tested_trees_file()
    lines = path.read_text().splitlines() if path.exists() else []
    if entry not in lines:
        path.write_text("\n".join((lines + [entry])[-200:]) + "\n")


def head_tree_tested():
    """Whether HEAD's tree, or one that differs from it only outside CODE_PATHS (as a
    documentation commit after a tested one), was recorded as tested with this
    configuration; and the working tree and index are HEAD's, so that the build is of what
    is pushed."""
    path = tested_trees_file()
    if not path.exists() or git("diff", "HEAD", "--name-only").strip():
        return False
    config = configuration()
    trees = [line.split()[0] for line in path.read_text().splitlines()
             if len(line.split()) == 2 and line.split()[1] == config]
    for tree in reversed(trees[-20:]):
        try:
            changed = git("diff", "--name-only", "--no-renames", tree, "HEAD^{tree}").splitlines()
        except subprocess.CalledProcessError:
            continue  # a tree git no longer has
        if not any(f.startswith(CODE_PATHS) for f in changed):
            return True
    return False


def staged_files():
    return [f for f in git("diff", "--cached", "--name-only", "--diff-filter=ACMR").splitlines()]


def python_compiles(files):
    start = step("Python files compile")
    ok = True
    for f in files:
        try:
            compile(git("show", f":{f}"), f, "exec")
        except SyntaxError as e:
            print(f"    {f}:{e.lineno}: {e.msg}")
            ok = False
    return done(start, ok)


def planted_files():
    import json
    return json.loads((ROOT / PLANTED_FILE).read_text(encoding="utf-8"))["files"]


def pre_commit():
    staged = staged_files()
    if not staged:
        return True
    ok = branch()
    ok = secrets(staged=True) and ok
    cpp = [f for f in staged if f.endswith(CPP)]
    if cpp:
        ok = format_staged(cpp) and ok
    python = [f for f in staged if f.endswith(".py")]
    if python:
        ok = python_compiles(python) and ok
    if any(f.endswith(".md") for f in staged):
        ok = links() and ok
    if any(f.startswith(DESIGN_DIR + "/") for f in staged):
        ok = design(accepted=False) and ok
    if PLANTED_FILE in staged or any(f in planted_files() for f in staged):
        ok = planted(staged=True) and ok
    if any(f.endswith(".md") or f.startswith(CODE_PATHS) for f in staged):
        ok = coverage() and ok
    if ok and any(f.startswith(CODE_PATHS) for f in staged):
        if git("diff", "--name-only").strip():
            print("    note: there are unstaged changes; the build and tests include them")
        ok = build() and unit_tests()
        if ok:
            record_tested_tree()
    if not ok:
        print("\nCommit stopped. Fix the problems above, or commit with --no-verify to skip the checks.")
    return ok


def pre_push():
    tested = head_tree_tested()
    ok = design() and planted() and changelog() and secrets()  # quick; their fixes change the tree
    ok = ok and format_check() and build()
    if ok and tested:
        print("    HEAD's tree passed the unit tests at a commit (design 0097): not running them again")
    ok = ok and (tested or unit_tests()) and smoke_beside_lint()
    if not ok:
        print("\nPush stopped. Fix the problems above, or push with --no-verify to skip the checks.")
        return ok
    post_macos_status()
    return ok


def post_macos_status():
    """On macOS, after the checks passed: the macos-local status for the pushed commit, if it
    is HEAD and the working tree is HEAD's (design 0157)."""
    import platform
    import macos_status
    clean = not git("diff", "HEAD", "--name-only").strip() and not untracked_cpp()
    head = git("rev-parse", "HEAD").strip()
    pushed = os.environ.get("SONDE_PUSHED", "").split()
    commits = macos_status.commits_to_post(platform.system(), clean, head, pushed)
    if commits:
        macos_status.start_posting(commits, macos_status.description(build_dir()),
                                   build_dir() / "macos-local-status.log")
    elif platform.system() == "Darwin" and pushed:
        print("    no macos-local status: what is pushed isn't the tree tested here (design 0157)")


def install_hooks():
    git("config", "core.hooksPath", ".githooks")
    print("git hooks installed: .githooks/pre-commit and .githooks/pre-push (core.hooksPath = .githooks)")
    return True


def main():
    commands = {"format": format_all, "format-check": format_check, "test": test, "lint": lint,
                "design": design, "planted": planted, "changelog": changelog, "branch": branch, "secrets": secrets,
                "unit": unit_tests, "smoke": smoke_test,
                "smoke-threaded": lambda: smoke_test(threaded=True), "smoke-both": smoke_tests_together,
                "pre-commit": pre_commit, "pre-push": pre_push, "hooks": install_hooks}
    if sys.argv[1:] == ["format", "--untracked"]:
        return 0 if format_all(untracked=True) else 1
    if sys.argv[1:] in (["roster", "--fix"], ["roster-dates", "--fix"]):  # its name before 0148
        return 0 if roster() else 1
    if sys.argv[1:] == ["planted", "--update"]:
        return 0 if planted(update=True) else 1
    if len(sys.argv) != 2 or sys.argv[1] not in commands:
        print(__doc__)
        return 2
    return 0 if commands[sys.argv[1]]() else 1


if __name__ == "__main__":
    sys.exit(main())
