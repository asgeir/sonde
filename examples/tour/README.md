# The Sonde tour

A small Qt application with something in it for each of Sonde's tools, and
[TOUR.md](TOUR.md), which an agent follows to show you Sonde working in it, chapter by
chapter (design [0064](../../docs/design/0064-a-guided-tour.md)).

## Taking the tour

Build Sonde with its examples, from the repository's root:

```bash
cmake -S . -B build -G Ninja
cmake --build build
```

Build first: [.mcp.json](.mcp.json) starts `../../build/sonde`, so an agent started
before the build can't connect to Sonde ("failed to connect", or `ENOENT`). If that
happened, build, then reconnect (Claude Code: `/mcp`) or restart the agent.

Then start your agent in this folder (Claude Code: `cd examples/tour`, then `claude`)
and ask it for the tour: "give me the tour", or "show me what Sonde can do". It starts the
application, offers the chapters, and you choose. You can stop it at any point, or ask
about one thing only.

The folder has what the agent needs: [AGENTS.md](AGENTS.md) (and `CLAUDE.md`), which
point it at `TOUR.md` when you ask for the tour and not otherwise; [.mcp.json](.mcp.json),
which connects Sonde's tools through `sonde bridge`; and [.sonde/config.json](.sonde/config.json),
which says how to build and start the application.

## The application

One Qt Widgets window: a table of items with a filter, fields to add one, a details
panel, and a Qt Quick panel in a `QQuickWidget`. A worker thread processes items, and
"Process all" freezes the window for a moment on purpose. "Summary" in the Items menu opens a
dialog that the application closes by itself when an item is added or removed. The Tour menu's
"Freeze for 10 seconds" is for the user's turn in chapter 9, and its "Plant the bug"
turns on a bug for the last chapter; it is off when the application starts.

## Checked in CI

[tour.js](tour.js) is a repro script that makes every chapter's calls and checks what
each one tells the agent to point out. The smoke test runs it offscreen, with
`--pace 30 --freeze 1500`, so the worker takes an item every 30 ms instead of 300 and the Tour
menu's freeze lasts 1.5 s instead of 10, and a unit test checks that every tool is in a chapter of `TOUR.md`, or in its list of tools left out.
Run it yourself:

```bash
../../build/sonde run tour.js
```
