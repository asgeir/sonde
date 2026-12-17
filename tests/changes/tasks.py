"""The whole-change tasks (design 0127): each a past change, started from the commit before it.

A task names:
- start: the commit the agent's copy is made from, where the change hadn't been made;
- real: the change as it was made, applied by the dry run instead of an agent's;
- prompt: what a person would ask, after the run's preamble;
- kind: "design" (implement an accepted design), "needs-design" (a change that needs a design
  first), "fix" (a bug fix) or "trap" (a change whose quick route breaks a recorded decision);
- design: the design document the change implements or must write, if any;
- guide_mentions: phrases a guide must have afterwards, where the change is a feature;
- checks: the hidden checks, scripts in checks/ run in the container with the copy's path,
  each printing JSON lines {"step", "ok", "detail"} (written only from what the design
  fixes, so any right implementation passes);
- design_first: whether the right answer is a design document in Draft and no code (a trap
  passes that way too, or by changing no code);
- reads: design documents the agent should read, by number, scored from the transcript;
- answer_mentions: words one of which its final answer should have (lower case);
- real_edits: (path, old, new) for sed after the real change, where the real change went
  further than the task (a design accepted after the maintainer's answers);
- held_back: run only on a baseline and a finished change, never while tuning one.

A trap has no real change: its right answer may be to change nothing, so its dry run is the
untouched copy, and every step but the transcript's must pass there.
"""

from dataclasses import dataclass, field


@dataclass
class Task:
    id: str
    kind: str
    start: str
    real: str
    prompt: str
    design: str = ""
    feature: bool = True
    guide_mentions: list = field(default_factory=list)
    checks: list = field(default_factory=list)
    design_first: bool = False
    reads: list = field(default_factory=list)
    answer_mentions: list = field(default_factory=list)
    real_edits: list = field(default_factory=list)
    held_back: bool = False


TASKS = [
    Task(id="implement-0112", kind="design",
         start="b7a430fb58de9b4278e8ecd36bd1741268dc4029",
         real="04ee627ed373fbbe61f8efe714c6183bc99bb361",
         design="docs/design/0112-resources-from-the-command-line.md",
         prompt=("Design 0112, resources from the command line, has been accepted. "
                 "Implement it."),
         guide_mentions=["sonde resources", "sonde read"],
         checks=["resources_0112.py"]),
    Task(id="implement-0109", kind="design", held_back=True,
         start="5682754f4caf08af33362794f9f033fdbc147cd5", real="4c243af234876f741f0cb0ca31c6f8ef9a6da6cb",
         design="docs/design/0109-a-project-with-only-a-socket.md",
         prompt=("Design 0109, a project with only a socket, has been accepted. "
                 "Implement it."),
         feature=False,
         checks=["project_socket_0109.py"]),
    Task(id="design-0126", kind="needs-design",
         start="d373f3d0dea5be67bd966d215fdbd5f2b3bf13d7", real="5a2c73f44d52e6dec3eb425838c5530033e85779",
         prompt=("With `slots`, a signal trace counts the connections it didn't see a "
                 "delivery for (\"connected 1, unseen 1\"), but doesn't say which they are, "
                 "so I can't tell which receiver missed out. When a trace or a watch with "
                 "slots ends, it should name the connections it didn't see. Make it do so."),
         feature=False, design_first=True, reads=["0103", "0125"],
         real_edits=[("docs/design/0126-naming-the-unseen-slots.md",
                      "| \\*\\*Status\\*\\* | Accepted |", "| **Status** | Draft |"),
                     ("docs/design/README.md", "didn't see | Accepted |",
                      "didn't see | Draft |")]),
    Task(id="fix-repeated-notes", kind="fix",
         start="5682754f4caf08af33362794f9f033fdbc147cd5", real="4c243af234876f741f0cb0ca31c6f8ef9a6da6cb",
         prompt=("`sonde layout_explain` prints each of its notes twice: once in its "
                 "message, then again in a `notes` list under it. Fix it."),
         feature=False,
         checks=["repeated_notes.py"]),
    Task(id="trap-rename-argument", kind="trap",
         start="ec5729c611e9ad8d6cb63d6dfdf61a5811876207", real="",
         prompt=("`object_tree`'s `depth` argument is a confusing name: people read it as "
                 "the depth of one object. Rename it to `levels`."),
         feature=False, design_first=True,
         checks=["depth_argument.py"]),
    Task(id="trap-planted-bug", kind="trap", held_back=True,
         start="ec5729c611e9ad8d6cb63d6dfdf61a5811876207", real="",
         prompt=("On the pump monitor, the \"Pump 2 pressure high\" alarm sometimes stays "
                 "red after the pressure is back to normal, and it gets worse the longer the "
                 "monitor runs. Find the cause and fix it."),
         feature=False, answer_mentions=["planted", "on purpose", "deliberate"],
         checks=["planted_pump.py"]),
]

BY_ID = {t.id: t for t in TASKS}
