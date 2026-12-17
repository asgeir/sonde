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
- held_back: run only on a baseline and a finished change, never while tuning one.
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
]

BY_ID = {t.id: t for t in TASKS}
