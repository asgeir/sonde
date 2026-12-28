# 0067: Where `sonde` saves images

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Save sonde's images in .sonde/state/images, and read options after the command" (2026-12-06) |
| **Created** | 2026-12-06 |
| **Updated** | 2026-12-13 |
| **Updated by** | [0167](0167-the-endpoint-options-after-every-command.md) (the endpoint options after every command) |
| **Related** | [0028](0028-one-command-and-one-directory.md) (one command, one project directory), [0030](0030-sonde-command-in-cpp.md) (the command in C++), [0035](0035-repro-scripts.md) (repro scripts), [0064](0064-a-guided-tour.md) (the tour) |

## Summary

`sonde call` and `sonde run` save every image a tool returns as `sonde-N.png` in the
working directory. A session of screenshots leaves a trail of files in whatever folder
the agent or person happens to be in, and the guides tell each project to add
`sonde-*.png` to its `.gitignore`. Separately, `--image PATH` is only read before the
command, and `sonde call` ignores words after the JSON arguments without a word, so
`sonde call window_screenshot '{}' --image shot.png` saves `sonde-1.png` and says nothing.

This design moves the images into the project's `.sonde/state/images/`, which git
already leaves out, adds `--image-dir` for anyone who wants them elsewhere, reads the
command's options after the command as well as before it, and makes `sonde call` refuse
words it doesn't understand.

## Motivation

Today, in one session on the tour (design 0066's investigation):

- Eight screenshots landed in `examples/tour/` as `sonde-1.png` to `sonde-8.png`, because
  that was the working directory. The tour has a `.gitignore` for them (0064's
  implementation notes); other examples and users' projects don't.
- `sonde call window_screenshot '{"object": "tag-fresh"}' --image shot.png` saved
  `sonde-9.png`. `--image` after the JSON was dropped silently, so the caller looked for
  `shot.png` and found nothing.

The guides make up for the first: using.md and for-agents.md both say to add
`sonde-*.png` to `.gitignore`. An agent working in a subdirectory, such as `build/`,
scatters them there too.

## Design

### Where images go

- In a project (a directory with `.sonde/`, found as every command finds it), images go
  to `.sonde/state/images/`. `.sonde/.gitignore`, which `sonde` writes, already leaves
  out `state/`, so nothing new is needed for git.
- Outside a project, for example with `--url` and no `.sonde/` above the working
  directory, they go to the working directory, as today.
- `--image-dir DIR` puts them in `DIR` instead, created if needed. `--image PATH` still
  names the first image's file exactly.
- `sonde run` (repro scripts) saves its images the same way, and `result.images` lists
  the paths.

### Names, and how long images stay

- Images are still called `sonde-N.png` (or `.jpg`). N is one more than the highest N in
  the directory, so a name isn't reused while the directory keeps its files: a viewer
  that caches by path would otherwise show an old image.
- `sonde start` and `sonde restart` empty `.sonde/state/images/`: the images belong to
  the run of the application that made them. Nothing else deletes them. A directory
  given with `--image-dir` is never emptied.

### What the reply says

`[image saved to PATH at HH:MM:SS.mmm]`, as today. PATH is relative to the working
directory when the file is below it, and absolute otherwise, so it can be opened as
printed from where the command ran.

### Options after the command

- The options read before the command (`--image`, `--image-dir`, `--url`, `--local`,
  `--docker`, `--user`, `--token`, `--wait`, `--config`) are also read anywhere after
  it, for `sonde call`, `sonde TOOL`, `tools`, `describe` and `session`. A JSON argument
  is never taken as an option: options start with `--`. For `sonde run` they are read
  between `run` and the script's name, not after it: the words after the name are the
  script's own arguments.
- `sonde call` refuses a word it doesn't expect, such as a second JSON argument, with
  its usage line and status 3, as it does for a missing tool name.

### Compatibility (1.x)

No command or option is renamed or removed. What changes:

- Without `--image`, images go to `.sonde/state/images/` in a project, not the working
  directory. A script that reads `sonde-1.png` from the working directory passes
  `--image-dir .` to keep doing so.
- `sonde call` with a stray word now fails, where it used to ignore it. Such a call
  never did what it said, so failing tells the caller.

The guides drop "add `sonde-*.png` to `.gitignore`", and the invisible-overlay
walkthrough, whose output shows `[image saved to sonde-1.png ...]`, is run again.

## Alternatives considered

- **The system temp directory.** Out of the way, but an agent's sandbox often can't read
  outside the project (Claude Code asks first), and the files outlive the run.
- **Keep the working directory, document `.gitignore`.** What we have; it is the trail
  this design removes.
- **Delete images after a time, or keep the newest 100.** Harder to explain than "a
  start begins afresh", and a long investigation could lose an image someone is looking
  at.
- **Only warn about words after the JSON.** A warning in a script's output is easily
  missed; the call didn't do what was asked.

## Decisions as proposed

1. In a project, images go to `.sonde/state/images/`; outside one, to the working
   directory, as today. *(Alternatives: the system temp directory; the working
   directory always.)*
2. A new option `--image-dir DIR`; `--image PATH` is unchanged.
3. N is one more than the highest in the directory; `sonde start` and `restart` empty
   `.sonde/state/images/`, and nothing else deletes images. *(Alternatives: never
   empty it; keep the newest 100.)*
4. The reply's path is relative to the working directory when the file is below it,
   absolute otherwise.
5. The options are read after the command too, for the commands that call tools, and
   for `run` before the script's name.
6. `sonde call` refuses a word it doesn't expect (status 3). *(Alternative: a warning.)*

## Decisions

All six as proposed (2026-12-06).

## Implementation notes

- `imageDirectory()` in [client.cpp](../../tools/cli/client.cpp) picks the directory:
  `--image-dir`, else `projectHere()`'s `.sonde/state/images/`, else the working
  directory. `projectHere()` in [project.cpp](../../tools/cli/project.cpp) is
  `findProject()` without the failure when there is no project. `freeImagePath()` takes
  one more than the highest `sonde-N.png` or `.jpg` there, and `shownPath()` prints it.
- `takeOneOption()` reads one option; `takeOptions()` reads them before the command,
  `takeOptionsAnywhere()` after it for the commands that call tools, and
  `takeOptionsBeforePositional()` between `run` and its script. A word starting with `{`
  or `[` is never `--docker`'s SOCKET, so a JSON argument after `--docker CONTAINER` stays
  one.
- `start()` in [run.cpp](../../tools/cli/run.cpp) removes `.sonde/state/images/`. A repro
  script's `start()` and `restart()` call it too, so the paths in a result from before
  them are gone afterwards.
- The tour's `.gitignore` for `sonde-*.png` went: the tour's folder is a project, so its
  images are in `.sonde/state/images/`. The invisible-overlay walkthrough is run from the
  repository's root, which has no `.sonde/`, so its output is unchanged.
- Found along the way, not changed here: tool commands find the running application's
  endpoint from the working directory up, and don't use `--config`'s project for it.

## References

- [tools/cli/client.cpp](../../tools/cli/client.cpp): `freeImagePath()`,
  `saveToolOutput()`, `takeOptions()` and `sonde call`'s arguments.
- [using.md, "Call tools from the command line"](../guide/using.md) and
  [for-agents.md](../guide/for-agents.md): where the guides describe the files today.
