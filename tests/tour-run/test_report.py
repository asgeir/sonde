#!/usr/bin/env python3
"""Tests of report.py, on a run's records made up here: no agents, no Docker."""

import json
import os
import tempfile
import unittest

import report

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

TOUR = """# The tour

### 1. Looking

**Calls:**
- `window_list {}`, and `app_info` only by name
- `object_inspect {"object": "addButton"}`

**Point out:** `object_tree {"root": "notACall"}`

**User's turn:** they can look themselves. `app_handover {"to": "show", "message":
"Look."}`, then `event_wait {"sources": ["handover"]}`.

### 2. Adding

**Calls:** (if chapter 1 was skipped, `window_list {}`)
- `input_click {"object": "addButton"}`
- `event_read {"limit": 0}`
- `event_read {"sources": ["log"], "sinceSequence": N}`
- If it has no names: `../../build/sonde symbolize --last`

### 3. A script

**Calls:** write one:

```js
check(true, `of the script`);
```

and run it: `../../build/sonde run add.js`.

### 4. A bug to find

**Calls:** `object_invoke {"object": "plantBugAction", "method": "trigger"}` plants it.
"""

ANOTHER_TURN = """
### 5. Freezing

**Calls:** `app_freeze {"ms": 4000}` and `app_status {"threads": true}`

**User's turn:** `app_handover {"to": "show", "message": "Freeze it."}`, then `event_wait
{"sources": ["handover"]}` and `object_inspect {"object": "selectedName"}`.
"""


class Records:
    """Writes a run's folder: the guide's turns, call by call."""

    def __init__(self, folder):
        self.folder = folder
        self.lines = []
        self.calls = 0
        os.makedirs(os.path.join(folder, "trace"))
        os.makedirs(os.path.join(folder, "workspace"))
        self.write("workspace/TOUR.md", TOUR)
        self.starts(1)
        self.write("run.json", json.dumps({
            "ended": "the guide stopped the application", "exchanges": 4, "minutes": 5.0,
            "guideModel": "a-guide", "userModel": "a-user", "user": "newcomer",
            "terminalNotActive": [], "usage": {"guide": {"turns": 9, "costUsd": 1.234}}}))
        self.write("feedback-guide.md", "# What hindered me\nNothing.\n")

    def write(self, name, text):
        with open(os.path.join(self.folder, name), "w", encoding="utf-8") as f:
            f.write(text)

    def starts(self, times):
        self.write("trace/trace.jsonl", '{"kind": "start", "message": {"pid": 1}}\n' * times)

    def message(self, who, content):
        self.lines.append({"type": who, "message": {"role": who, "content": [content]}})

    def say(self, text):
        self.message("assistant", {"type": "text", "text": text})

    def call(self, tool, arguments=None, answer="ok", error=False):
        self.calls += 1
        name = tool if tool == "Bash" else report.SERVER + tool
        self.message("assistant", {"type": "tool_use", "id": f"t{self.calls}", "name": name,
                                   "input": arguments or {}})
        self.message("user", {"type": "tool_result", "tool_use_id": f"t{self.calls}",
                              "is_error": error, "content": [{"type": "text", "text": answer}]})

    def end_turn(self):
        self.lines.append({"type": "result"})

    def report(self):
        self.write("guide.jsonl", "".join(json.dumps(line) + "\n" for line in self.lines))
        return report.report(self.folder)


class ReportTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.run_ = Records(os.path.join(folder.name, "run"))

    def whole_tour(self):
        run = self.run_
        run.call("Bash", {"command": "../../build/sonde start"})
        run.end_turn()
        run.say("Chapter 1 shows the window.")
        run.call("window_list")
        run.call("object_inspect", {"object": "addButton"})
        run.say("Chapter 1 is done.")
        run.end_turn()
        run.call("event_read", {"limit": 0})
        run.call("window_list")  # an aside, not chapter 1 again
        run.call("input_click", {"object": "addButton"})
        run.call("event_read", {"sources": ["log"], "sinceSequence": 7}, "x" * 5000)
        run.end_turn()
        run.call("Bash", {"command": "../../build/sonde run add.js; echo $?"})
        run.end_turn()
        run.call("object_invoke", {"object": "plantBugAction", "method": "trigger"})
        run.call("app_handover", {"to": "user"})
        run.call("app_handover", {"to": "close"})
        run.call("input_click", {"object": "addButton"})

    def test_a_whole_tour(self):
        self.whole_tour()
        self.run_.say("It works without one. With a filter typed, the row isn't mapped to the "
                      "model's.")
        self.run_.call("object_invoke", {"object": "plantBugAction", "method": "trigger"})
        self.run_.call("input_click", {"object": "removeButton"})
        self.run_.call("Bash", {"command": "../../build/sonde stop"})
        text = self.run_.report()
        for line in ("| 1. Looking | 2 of 2 | 2 |  |", "| 2. Adding | 3 of 3 | 4 |  |",
                     "| 3. A script | 1 of 1 | 1 |  |", "| 4. A bug to find | 1 of 1 | 7 |  |",
                     "- Started once: yes.", "- Stopped by the guide at the end: yes.",
                     "- Handed the window to the user: 1 time(s), in chapter(s) 4.",
                     "- Closed the panel afterwards: yes.",
                     "- The keyboard stayed with the terminal: yes.",
                     "- Planted: yes. Taken out again: yes.",
                     "- The guide named the cause: “With a filter typed, the row isn't mapped to "
                     "the model's.”",
                     "- Checked afterwards that Remove works: yes.",
                     "- 5,000: `event_read {\"sources\": [\"log\"], \"sinceSequence\": 7}` "
                     "(chapter 2)",
                     "| Guide | a-guide | 9 | 0 | 0 | 0 | $1.23 |", "**What hindered me**"):
            self.assertIn(line + "\n", text)
        self.assertIn("## Tool errors\n\nNone.\n", text)

    def test_a_hand_over_is_its_own_chapters(self):
        """The call before it is one that only the next chapter lists, as in tour run 6."""
        run = self.run_
        run.call("window_list")
        run.call("object_inspect", {"object": "addButton"})
        run.call("event_read", {"limit": 0})
        run.call("app_handover", {"to": "show", "message": "Try it."})
        run.call("event_wait", {"sources": ["handover"]})
        run.call("app_handover", {"to": "close"})
        run.call("input_click", {"object": "addButton"})
        run.call("event_read", {"sources": ["log"], "sinceSequence": 7})
        text = run.report()
        self.assertIn("- Handed the window to the user: 1 time(s), in chapter(s) 1.\n", text)
        self.assertIn("| 1. Looking | 2 of 2 |", text)

    def test_a_hand_overs_message_says_its_chapter(self):
        """Though calls of the next chapter came before it, as in tour run 8."""
        run = self.run_
        run.call("window_list")
        run.call("object_inspect", {"object": "addButton"})
        for _ in range(3):
            run.call("event_read", {"limit": 0})
        run.call("app_handover", {"to": "show", "message": "Look."})
        run.call("event_wait", {"sources": ["handover"]})
        run.call("app_handover", {"to": "close"})
        run.call("event_read", {"sources": ["log"], "sinceSequence": 7})
        self.assertIn("- Handed the window to the user: 1 time(s), in chapter(s) 1.\n",
                      run.report())

    def test_a_hand_over_of_the_guides_own_stays_in_its_chapter(self):
        """Though a call after it is one that only another chapter's turn has, as in tour
        run 11."""
        run = self.run_
        run.write("workspace/TOUR.md", TOUR + ANOTHER_TURN)
        run.call("input_click", {"object": "addButton"})
        run.call("app_handover", {"to": "show", "message": "Click Add yourself."})
        run.call("event_wait", {"sources": ["handover"]})
        run.call("app_handover", {"to": "close"})
        run.call("event_read", {"sources": ["log"], "sinceSequence": 7})
        run.call("object_inspect", {"object": "selectedName"})
        run.call("Bash", {"command": "../../build/sonde run add.js; echo $?"})
        self.assertIn("- Handed the window to the user: 1 time(s), in chapter(s) 2.\n",
                      run.report())

    def test_a_chapter_with_one_call_is_seen(self):
        """Between chapters whose calls are given again after it, as in tour run 9."""
        run = self.run_
        for _ in range(2):
            run.call("event_read", {"limit": 0})
            run.call("Bash", {"command": "ls"})
        run.call("Bash", {"command": "../../build/sonde run add.js; echo $?"})
        run.call("Bash", {"command": "rm add.js"})
        run.call("event_read", {"limit": 0})
        run.call("event_read", {"limit": 0})
        self.assertIn("| 3. A script | 1 of 1 |", run.report())

    def test_a_chapter_given_after_the_bug_is_seen(self):
        """Not counted as looking for the bug, as in tour run 11."""
        run = self.run_
        run.call("window_list")
        for _ in range(2):
            run.call("object_invoke", {"object": "plantBugAction", "method": "trigger"})
            run.call("input_click", {"object": "addButton"})
        run.call("Bash", {"command": "../../build/sonde run add.js; echo $?"})
        run.call("Bash", {"command": "../../build/sonde stop"})
        text = run.report()
        self.assertIn("| 3. A script | 1 of 1 | 1 |  |\n", text)
        self.assertIn("| 4. A bug to find | 1 of 1 | 5 |  |\n", text)

    def test_the_cause_is_the_sentence_that_says_it(self):
        """Not the first about the filter or its numbers, as in tour run 7."""
        self.whole_tour()
        cause = "The Remove handler used the table's row number as if it were the model's."
        self.run_.say("**`object_inspect`:** It showed the filter was set, which is what makes "
                      f"the two row numbers differ. {cause} With no bug, it maps the row.")
        self.assertIn(f"- The guide named the cause: “{cause}”\n", self.run_.report())

    def test_the_symptom_is_not_the_cause(self):
        self.whole_tour()
        self.run_.say("With the filter on, you removed Apricot and Apple went instead.")
        self.assertIn("- The guide named the cause: **not found in its text**.\n",
                      self.run_.report())

    def test_what_went_wrong_is_said(self):
        run = self.run_
        run.starts(2)
        run.call("window_list")
        run.call("app_info", None, "The application is busy.", error=True)
        run.call("input_text", {"text": "x"},
                 "The user has control: you handed it to them.", error=True)
        run.lines.append({"type": "system", "subtype": "permission_denied",
                          "tool_name": "Bash", "message": "not allowed"})
        text = run.report()
        self.assertIn("- Started once: **no, 2 times**.\n", text)
        self.assertIn("- Stopped by the guide at the end: **no**.\n", text)
        self.assertIn('| 1. Looking | 1 of 2 | 3 | `object_inspect {"object": "addButton"}` |',
                      text)
        self.assertIn("| 3. A script | **not given** | 0 | |\n", text)
        self.assertIn("(**refused: the user had control**)", text)
        self.assertIn("- Refused by Claude Code's permissions: Bash: not allowed\n", text)
        self.assertIn("The bug was never planted.\n", text)

    def test_a_bug_left_planted(self):
        self.whole_tour()
        text = self.run_.report()
        self.assertIn("- Planted: yes. Taken out again: **no**.\n", text)
        self.assertIn("- The guide named the cause: **not found in its text**.\n", text)

    def test_the_applications_start_keeps_the_keyboard_with_the_terminal(self):
        """A window manager gives a new window the keyboard (run 17's report said **no**)."""
        def lost(*whens):
            with open(os.path.join(self.run_.folder, "run.json"), encoding="utf-8") as f:
                summary = json.load(f)
            summary["terminalNotActive"] = [{"when": w, "active": "Sonde tour", "minutes": 0.3}
                                            for w in whens]
            self.run_.write("run.json", json.dumps(summary))
        self.whole_tour()
        lost(report.STARTED)
        self.assertIn("- The keyboard stayed with the terminal: yes, but for the application's "
                      "start, which the window manager gives it.\n", self.run_.report())
        lost(report.STARTED, "after a guide turn")
        self.assertIn("- The keyboard stayed with the terminal: **no**: 'Sonde tour' was "
                      "active after a guide turn, at 0.3 min.\n", self.run_.report())

    def test_a_run_cut_short(self):
        os.remove(os.path.join(self.run_.folder, "trace", "trace.jsonl"))
        text = self.run_.report()
        self.assertIn("**There is no trace,**", text)
        self.assertIn("No calls.\n", text)

    def test_a_folder_that_is_no_run(self):
        with tempfile.TemporaryDirectory() as folder:
            self.assertRaises(FileNotFoundError, report.report, folder)

    def test_the_tours_own_calls_are_found(self):
        """TOUR.md as it is now: a chapter written another way would count as never given."""
        with open(os.path.join(ROOT, "examples", "tour", "TOUR.md"), encoding="utf-8") as f:
            chapters = report.chapters_of(f.read())
        self.assertEqual([c.number for c in chapters], list(range(1, 12)))
        for chapter in chapters:
            self.assertTrue(chapter.expected, f"chapter {chapter.number} has no calls")
        self.assertIn("plantBugAction", chapters[-1].expected[0].text)
        self.assertEqual([c.number for c in chapters if c.optional], [2, 7, 9, 11])


if __name__ == "__main__":
    unittest.main()
