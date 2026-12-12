# 0014: Code style, git hooks and the development environment

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-11-29 (after the fact) |
| **Updated** | 2026-11-30 |
| **Implemented in** | "Format the code base in the Qt project's style" (2026-11-29), "Add git hooks and a mise development environment" (2026-11-29) |
| **Updated by** | [0024](0024-continuous-integration.md), [0097](0097-faster-checks.md) (faster hooks) |
| **Related** | [0010](0010-agent-loop.md) |

## Summary

- **Style:** the code follows the Qt project's C++ style. `.clang-format`
  holds the settings of Qt's own `_clang-format`.
- **Hooks:** git hooks in `.githooks/` check formatting and run the tests
  before each commit, and run every check before each push. Both use
  `tools/check.py`.
- **Environment:** `mise.toml` pins the development tools, and offers the
  same checks as tasks.

## Motivation

- **A consistent style** that contributors don't have to argue about,
  matching the project Sonde is written for.
- **Catching problems before they reach a commit:** formatting, broken
  tests, a missing doc comment, a broken documentation link.
- **The same tools for everyone,** above all the same clang-format, because
  versions format some code differently.

## Design

- **`.clang-format`:**
  - Qt's settings, which are WebKit-based: 100 columns, Qt's brace and
    line-break rules, and spaces inside braced lists.
  - Formatted with clang-format 23.1.5.
- **pre-commit**, about 20 s:
  - the *staged* C++ files are formatted (the staged content, not the
    working copy). A file that isn't is formatted and staged again, unless
    it also has unstaged changes (see the implementation notes);
  - staged Python files compile;
  - documentation links resolve, if Markdown is staged;
  - build, unit tests and smoke test, if code is staged.

  Documentation-only commits take seconds.
- **pre-push**, about a minute: formatting of every file, build, unit
  tests, smoke test, clang-tidy, Doxygen and links.
- **`tools/check.py`** holds the checks, for the hooks and for running them
  by hand.
- **`mise.toml`** pins CMake, Ninja, Python, uv and clang-format, with
  tasks: `setup`, `build`, `test`, `format`, `format-check`, `lint`,
  `check`, `fuzz` and `docker-test`. It doesn't provide Qt or LLVM.
- **Skipping:** `--no-verify` skips the hooks once. The slower checks
  (coverage, sanitizers, fuzzers, Docker) are run by hand when they apply.

## Alternatives considered

- **The pre-commit framework** (pre-commit.com): another tool to install,
  and it doesn't help with building and testing a C++ project.
- **A CMake `format` target:** possible, but the hooks and the mise tasks
  would still need a script. One script, `check.py`, serves all of them.
- **Stashing unstaged changes** so the tests see exactly what is committed:
  a failed stash or unstash can lose work. The hook tests the working tree
  instead, and says when unstaged changes are included.

## Implementation notes

- **Qt's `_clang-format`** isn't in qtbase. It's in the qt5 super-repository.
- **The reformat wrapped some single-statement `if` bodies** onto two lines.
  The clang-tidy configuration, like Qt's coding style, then needs braces.
  They were added with clang-tidy's own mechanical fix.
- **Trailing `// NOLINT(...)` comments** were moved by clang-format onto
  continuation lines, where they no longer suppressed anything. They are now
  `NOLINTNEXTLINE` comments, and developing.md says to write them that way.
- **Doxygen 1.18 on macOS sometimes crashes** without printing anything.
  The Doxygen step retries, up to twice, when it fails without a warning; a
  real warning fails at once.
- **clang-format 23.1.5 from PyPI,** as mise installs it, formats exactly
  like Homebrew's LLVM 23.1.5. That was checked on the whole code base.
- **The pre-commit hook formats staged files itself** since "Format staged
  C++ files in the pre-commit hook" (2026-11-30). It used to stop the
  commit and ask for `mise run format`, which skips files git doesn't track
  yet, so a new file meant formatting it by hand or adding it first. Now a
  file whose working copy matches its staged content is formatted and staged
  again. A partly staged file still stops the commit: formatting it would
  put the unstaged changes into the commit. Only staged files are touched,
  so scratch files that are never added are never formatted or checked.

## References

- `.clang-format`, `.githooks/`, `tools/check.py`, `mise.toml`, `tests/check_links.py`
- [developing.md, "Code style and git hooks"](../guide/developing.md#code-style-and-git-hooks)
