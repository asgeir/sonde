#!/usr/bin/env python3
"""Tests of the macos-local status (design 0157): which commits tools/macos_status.py posts
for, and how, with `gh` replaced by a stub; and the legs tools/ci_changes.py gives the test
job. No git, no network."""

import os
import stat
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

import ci_changes  # noqa: E402
import macos_status  # noqa: E402

HEAD = "1" * 40
OTHER = "2" * 40


class CommitsToPost(unittest.TestCase):
    def test_the_pushed_head_on_macos_with_a_clean_tree(self):
        self.assertEqual(macos_status.commits_to_post("Darwin", True, HEAD, [OTHER, HEAD]), [HEAD])

    def test_nothing_elsewhere_than_macos(self):
        self.assertEqual(macos_status.commits_to_post("Linux", True, HEAD, [HEAD]), [])
        self.assertEqual(macos_status.commits_to_post("Windows", True, HEAD, [HEAD]), [])

    def test_nothing_when_the_tree_tested_isnt_heads(self):
        self.assertEqual(macos_status.commits_to_post("Darwin", False, HEAD, [HEAD]), [])

    def test_nothing_when_another_commit_is_pushed(self):
        self.assertEqual(macos_status.commits_to_post("Darwin", True, HEAD, [OTHER]), [])
        self.assertEqual(macos_status.commits_to_post("Darwin", True, HEAD, []), [])


class Post(unittest.TestCase):
    def stub(self, directory, commit_found_after):
        """A gh that logs its arguments, and finds the commit from its commit_found_after'th
        look on."""
        log = Path(directory) / "calls"
        count = Path(directory) / "count"
        gh = Path(directory) / "gh"
        gh.write_text(f"""#!{sys.executable}
import sys
from pathlib import Path
with open({str(log)!r}, "a") as f:
    f.write(" ".join(sys.argv[1:]) + "\\n")
if "/commits/" in sys.argv[2]:
    count = Path({str(count)!r})
    n = int(count.read_text()) + 1 if count.exists() else 1
    count.write_text(str(n))
    sys.exit(0 if n >= {commit_found_after} else 1)
""")
        gh.chmod(gh.stat().st_mode | stat.S_IXUSR)
        return str(gh), log

    def test_waits_for_the_commit_then_posts_success(self):
        with tempfile.TemporaryDirectory() as directory:
            gh, log = self.stub(directory, commit_found_after=3)
            waits = []
            self.assertTrue(macos_status.post(HEAD, "pre-push passed: macOS 26", gh=gh, wait=60, poll=1,
                                              sleep=waits.append))
            calls = log.read_text().splitlines()
            self.assertEqual(len(waits), 2)
            self.assertEqual(calls[:3], [f"api repos/{{owner}}/{{repo}}/commits/{HEAD} --silent"] * 3)
            self.assertEqual(calls[3], f"api --method POST repos/{{owner}}/{{repo}}/statuses/{HEAD} -f state=success "
                                       f"-f context=macos-local -f description=pre-push passed: macOS 26 --silent")

    def test_posts_nothing_for_a_commit_github_never_gets(self):
        with tempfile.TemporaryDirectory() as directory:
            gh, log = self.stub(directory, commit_found_after=10**6)
            self.assertFalse(macos_status.post(HEAD, "x", gh=gh, wait=0, poll=1, sleep=lambda _: None))
            self.assertNotIn("statuses", log.read_text())


class Description(unittest.TestCase):
    def test_names_macos_qt_and_the_compiler(self):
        with tempfile.TemporaryDirectory() as directory:
            build = Path(directory) / "build"
            qt = Path(directory) / "qt" / "Qt6Core"
            compiler = build / "CMakeFiles" / "4.2.0"
            qt.mkdir(parents=True)
            compiler.mkdir(parents=True)
            (build / "CMakeCache.txt").write_text(f"Qt6Core_DIR:PATH={qt}\n")
            (qt / "Qt6CoreConfigVersionImpl.cmake").write_text('set(PACKAGE_VERSION "6.12.0")\n')
            (compiler / "CMakeCXXCompiler.cmake").write_text(
                'set(CMAKE_CXX_COMPILER_ID "AppleClang")\nset(CMAKE_CXX_COMPILER_VERSION "21.0.0")\n')
            text = macos_status.description(build, system_version="26.6", machine="arm64")
            self.assertEqual(text, "pre-push passed: macOS 26.6 arm64, Qt 6.12.0, AppleClang 21.0.0")

    def test_fits_githubs_limit(self):
        with tempfile.TemporaryDirectory() as directory:
            self.assertLessEqual(len(macos_status.description(directory, "1" * 200, "x")), 140)


class Legs(unittest.TestCase):
    def test_the_macos_leg_only_when_asked(self):
        self.assertIn(ci_changes.MACOS_OS, [leg["os"] for leg in ci_changes.legs(True)])
        without = ci_changes.legs(False)
        self.assertNotIn(ci_changes.MACOS_OS, [leg["os"] for leg in without])
        self.assertEqual(len(without), len(ci_changes.LEGS) - 1)

    def test_the_macos_legs_check_run_starts_as_ci_changes_looks_for_it(self):
        macos = next(leg for leg in ci_changes.LEGS if leg["os"] == ci_changes.MACOS_OS)
        self.assertTrue(f"test ({macos['name']})".startswith(ci_changes.MACOS_LEG))

    def test_a_pull_requests_hosted_macos_leg(self):
        def decide(head_repo, labels=()):
            event = {"repository": {"full_name": "owner/sonde"},
                     "pull_request": {"head": {"repo": {"full_name": head_repo}},
                                      "labels": [{"name": name} for name in labels]}}
            original = ci_changes.git
            ci_changes.git = lambda *args: "src/core/server.cpp\n"
            try:
                return ci_changes.pull_request(event)
            finally:
                ci_changes.git = original
        self.assertFalse(decide("owner/sonde")["macos"])
        self.assertTrue(decide("someone/sonde")["macos"])
        self.assertTrue(decide("owner/sonde", ["macos"])["macos"])
        self.assertTrue(decide("owner/sonde")["code"])


if __name__ == "__main__":
    unittest.main(verbosity=1)
