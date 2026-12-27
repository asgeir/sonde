# 0157: A macOS result from the maintainer's Mac

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-27 |
| **Updated** | 2026-12-27 |
| **Implemented in** | "Take the macOS result from the maintainer's Mac (0157)" (2026-12-27) |
| **Updates** | [0024](0024-continuous-integration.md) (what runs where), [0097](0097-faster-checks.md) (what the pre-push hook records) |

## Summary

Pull requests wait for GitHub's macOS runners, which are scarce: a job can queue for an
hour, or fail because no runner took it. The maintainer works on a Mac, and the pre-push
hook already builds Sonde and runs its unit and smoke tests there before every push. This
design lets that run stand in for the hosted macOS job on the maintainer's own pull
requests: the hook posts a commit status, `macos-local`, for the pushed commit, and
`ci-ok` accepts it in place of the macOS job. The hosted job still runs on `master`, on
release tags, on pull requests from forks, and on a pull request that asks for it.

## Motivation

On 2026-12-27 the macOS job of PR #199 failed with "The job was not acquired by Runner of
type hosted even after multiple attempts", beside GitHub's notice that "jobs targeting
macOS arm64 runners may experience longer queue times". The tests never ran; the pull
request waited for a new run. AGENTS.md already asks agents to push in batches because
macOS runners are scarce. Meanwhile `python3 tools/check.py pre-push` had built and tested
the same commit on a Mac minutes before.

`ci-ok` is the only required check (the "Default" ruleset), and it needs the whole `test`
matrix, the macOS leg included.

## Prior art

### The MCP specification

Not applicable: this is about the project's own CI, not about MCP.

### GitHub

- [Commit statuses](https://docs.github.com/en/rest/commits/statuses): "Users with push
  access in a repository can create commit statuses for a given SHA", with a `state` of
  `error`, `failure`, `pending` or `success`, a `context`, a `description` and a
  `target_url`; at most 1000 statuses per commit and context. The page doesn't say what
  happens for a commit the repository doesn't have yet, so a status is posted only once
  GitHub has the commit. *Used.*
- [Protected branches](https://docs.github.com/en/repositories/configuring-branches-and-merges-in-your-repository/managing-protected-branches/about-protected-branches):
  "Required status checks can be checks or commit statuses." *Used*, though `ci-ok`
  reads the status itself (D3), so the ruleset needn't change.
- [Self-hosted runners](https://docs.github.com/en/actions/hosting-your-own-runners/managing-self-hosted-runners/about-self-hosted-runners):
  GitHub's runner on the Mac. *Not suitable* for a public repository without more
  isolation than it's worth (D1 B).

## Decisions

### D1. What stands in for the hosted macOS job

- **A (recommended): a commit status from the maintainer's pre-push run.** No runner, no
  code from a pull request runs on the Mac, and nothing is added to a push's time: the
  tests run anyway. It vouches for one machine's environment, not a clean one (its
  Homebrew Qt, its tools), which is why the hosted job keeps running on `master` (D2).
- B: a self-hosted runner on the Mac. The repository is public, so a pull request from a
  fork could run its code there unless the job is limited to the repository's own
  branches and approved runs; it would need its own user or a fresh macOS VM per job, and
  it waits while the Mac sleeps.
- C: keep the hosted job, and run it only when files that matter to macOS change. It
  saves some runs, but every change to the library matters to macOS.

*Decided (2026-12-27):* A, as recommended.

### D2. When the hosted macOS job still runs

- **A (recommended): on pushes to `master`, on release tags, on pull requests from forks,
  and on a pull request with the label `macos`.** `master` and releases keep a clean
  macOS build; a fork's author has no way to post the status; the label is the way to ask
  for a clean run before merging something macOS-specific.
- B: on every pull request too, but no longer required there. It still takes the scarce
  runners.
- C: never on pull requests, not even when asked.

*Decided (2026-12-27):* A, as recommended.

### D3. How the status is posted, and what it vouches for

- **A (recommended): the pre-push hook posts it after the push, for a tree it tested.**
  When the hook has run the build, the unit tests and both smoke tests on macOS, and the
  tree it tested is the pushed commit's (0097's record, with nothing unstaged), it starts
  a detached process. That process waits until GitHub has the commit, at most two
  minutes, then posts `success` with the context `macos-local` and a description naming
  the macOS, Qt and compiler versions. With `gh`'s token: the maintainer has push access.
  A push with `--no-verify`, or from Linux, posts nothing.
- B: a command the maintainer runs after pushing, `tools/check.py attest`. Simple, but
  one more step to forget.
- C: post from the hook before the push. GitHub doesn't have the commit then, and its
  documentation doesn't say that works.

*Decided (2026-12-27):* A, as recommended.

### D4. What `ci-ok` does on a pull request

- **A (recommended): `ci-ok` accepts the hosted macOS job or a `success` status with the
  context `macos-local` on the head commit, and says which it took.** It reads the
  status with the workflow's token. When neither is there, it fails and says how to get
  one: push from a Mac with the hooks, or add the `macos` label. A status posted after
  `ci-ok` ran needs `ci-ok` run again; with code changes, `ci-ok` waits for the other jobs,
  minutes after the status.
- B: make `macos-local` a required check of its own in the ruleset, beside `ci-ok`. It
  would be required on `master` and on forks' pull requests too, where it never comes.

*Decided (2026-12-27):* A, as recommended.

## Design

Assuming the recommendations.

- `.github/workflows/ci.yml`: the macOS leg of `test` runs only when D2 says; on other
  pull requests it is skipped. `ci-ok` gets `statuses: read`, and on a pull request whose
  macOS leg was skipped, requires the head commit's `macos-local` status to be `success`.
- `tools/check.py`: after the pre-push checks pass on macOS for the pushed tree, start
  the detached poster, which logs to the build directory.
- `docs/guide/developing.md` says what the status is, what it vouches for, and the label.

### Tests

- `tools/check.py`'s poster: a test that it posts only for a tested, unchanged tree, and
  only on macOS, with `gh` replaced by a stub.
- CI: the pull request that implements this is its own first test, with the status, and
  then with the label.

## Alternatives considered

D1 B and C, D2 B and C, D3 B and C and D4 B, above.

## Implementation notes

In "Take the macOS result from the maintainer's Mac (0157)" (2026-12-27):

- **The legs moved into `tools/ci_changes.py`.** GitHub applies a matrix's `exclude`
  before its `include`, and the test job's matrix is all `include`, so an `exclude` can't
  take the macOS leg out. `changes` now gives the legs as JSON (`LEGS`, its `legs`
  output), without the macOS leg unless its `macos` output says so; the matrix is
  `fromJSON` of that.
- **Two outputs, not one:** `macos` (the leg runs) and `macos_code` (it runs in full). On
  `master`, where a merged pull request's tested tree otherwise only builds (0097), the
  macOS leg runs in full when that pull request had no passed hosted macOS leg. Each leg
  reads its own as `FULL` in the job's environment.
- **Release tags:** ci.yml doesn't run on tags. A release is a pull request merged to
  `master`, whose push runs the macOS leg in full as above, so every release has had it.
- **Labels:** the pull request workflow runs on `labeled` too, so adding `macos` starts a
  run with the hosted leg. Any other label starts one as well, which cancels the run in
  progress.
- **What the hook knows:** `.githooks/pre-push` passes the pushed commits to `check.py` as
  `SONDE_PUSHED`. The status is posted only for the one that is `HEAD`, when `git diff
  HEAD` is empty and no C++ file is untracked: the build saw what is pushed.
- **Tests:** `tests/tools/test_macos_local.py` (ctest's `Tools.MacosLocal`) covers which
  commits get the status, the post with `gh` stubbed, the description, the legs and a pull
  request's decision. The workflow itself is tested by this pull request's own runs.

## Open questions

- Whether a status should be withdrawn (set to `failure`) when the same tree later fails
  on the Mac. A status vouches for one run; a flaky failure would be a bug to fix in the
  test either way.

## References

- `.github/workflows/ci.yml`: the `test` matrix and `ci-ok`.
- `tools/check.py`: `pre-push` and the tested-tree record (`tested_trees_file()`).
