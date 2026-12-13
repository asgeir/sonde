# Running a field test

A field test gives agents real bugs to fix, with and without Sonde, and compares what
they did: [Wireshark](wireshark.md), [KDE applications](kde.md) and the others in this
folder. Its results count only if the agents had nothing but the application and its
source to go on. This page is the rules for that, learnt from the runs so far
([design 0104](../design/0104-adopting-the-project-workflow.md) moved them here).

## The rules

- **Deny every tool that can reach the web,** not only the agent's own web search and
  fetch. A coding agent's app can offer more: Claude's desktop app has a built-in
  browser, a browser extension and computer use, and each of those reaches the web
  outside the agent's sandbox. Check the run's actual tool list, and deny each one in the
  run's settings. A fixer that can read the bug tracker or the upstream fix has the
  answer, and the run says nothing about Sonde.
- **Audit every transcript before scoring it.** Search each run's transcript for those
  tools' names. A run that used one is left out, and the write-up says which and why. In
  the KDE reruns one run used the app's browser, which the settings hadn't denied, to read
  the fixed file upstream; it is excluded, and the other runs' transcripts were checked
  for it ([KDE, "Afterwards"](kde.md#afterwards-the-reruns-of-design-0096)).
- **Check isolation by reading, not by trying to break out.** Confirm the container's or
  sandbox's configuration (network, mounts, the tools allowed) before the runs, and the
  transcripts after them. Don't have an agent probe the sandbox to see whether it holds.
- **Keep the transcripts private,** and publish the results: the pages here give each
  run's outcome, and say where the transcripts are kept.
- **Plan every arm from the start, and interleave them,** so that a change to the
  harness or the model between runs doesn't decide the comparison
  ([KDE, "Next time"](kde.md#next-time)).
