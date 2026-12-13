# Contributing

Thanks for your interest in Sonde. Bug reports, ideas and pull requests are
welcome. Everyone taking part follows the [code of conduct](CODE_OF_CONDUCT.md).

## Reporting a bug or asking for something

A question, or an idea you'd like to talk over first, goes in
[Discussions](https://github.com/asgeir/sonde/discussions). For a bug or a
concrete request, open an issue, and fill in the form: it asks for what helps most, such as
Sonde's and Qt's versions, the platform, and the MCP client. A security
problem goes through [SECURITY.md](SECURITY.md) instead, not a public issue.

## Changing the code

[developing.md](docs/guide/developing.md) says how to build Sonde, run the
tests, and work with the git hooks; [architecture.md](docs/guide/architecture.md)
says how it fits together. The rules are in [AGENTS.md](AGENTS.md#rules),
each with how it is enforced; they apply to people as much as to agents.
The ones that matter most:

- **A design document comes first** for a change to the architecture, the
  public API, the tools or the `sonde` command, agreed before the code
  ([0001](docs/design/0001-design-documents.md)).
- **Check the MCP specification first,** and say what you checked under
  ["Prior art"](docs/design/0001-design-documents.md#prior-art).
- **1.x stays source compatible** ([Stability](docs/guide/reference.md#stability)):
  add and deprecate; don't rename or remove.
- **A flaky test is a timing bug** to fix, not to retry or loosen.
- **Say what changed** in the [changelog](CHANGELOG.md)'s "Unreleased"
  section, the guides, and the [roadmap](docs/roadmap.md).
- **Run the checks** before asking for review: `mise run check` (or
  `python3 tools/check.py pre-push`), which the pre-push hook runs too, and
  the [sanitizers](docs/guide/developing.md#sanitizers) if you touched
  parsing, number conversion or object lifetimes.

[reviewing.md](docs/guide/reviewing.md) is what a reviewer checks; reading
it first saves a round.

## Changing the documentation

The documentation is in [docs/](docs/README.md), and the website is built from it
([design 0056](docs/design/0056-a-website-for-people-and-agents.md)).

- When you change behaviour that a guide describes, update the guide in the
  same change. Reviewers check for this (see [reviewing.md](docs/guide/reviewing.md)).
- When you add a document under `docs/`, add it to the table in
  [docs/README.md](docs/README.md), the tree below, and the website's sidebar
  (`site/astro.config.mjs`).
- **Design changes get a design document** in `design/`, numbered and never
  deleted. Implementing one updates its status and its "Implementation
  notes" (what changed along the way), not its design. See
  [design/0001](docs/design/0001-design-documents.md).
- Walkthroughs in `examples/` show real output. Re-run them when the tools'
  output changes, and keep their example applications in `examples/` working.
- Write for a junior developer. Explain project-specific terms the first time
  you use them, and prefer concrete examples and exact commands over general
  statements.
- Document classes and functions in the source code with Doxygen comments; the
  `docs` build target fails if anything is undocumented. The guides here
  explain *how to use* and *why*, not every parameter.

### What is where

```
docs/
├── README.md              the index of the guides
├── api-reference.md       map of the public API; front page of the Doxygen reference
├── guide/
│   ├── using.md           adding Sonde to an application and connecting a client
│   ├── for-agents.md      the same, condensed for a coding agent
│   ├── tools.md           the built-in tools: which answers which question, object specs, events
│   ├── qml-windows.md     windows an agent writes in QML, templates, Sonde's instruments
│   ├── repro-scripts.md   sonde run: bug reports as scripts that check themselves
│   ├── extending.md       tools, resources and event sources of your own
│   ├── reference.md       environment variables, stability, security, troubleshooting, limitations
│   ├── architecture.md    how the library is put together
│   ├── developing.md      building, testing, adding a tool, making a release
│   ├── reviewing.md       how to review changes
│   ├── how-sonde-is-made.md  how Sonde is built with coding agents, and why
│   ├── agent-loop.md      letting an agent build, run and restart the application; IDE templates
│   ├── containers.md      applications in Docker containers, launched from an IDE
│   ├── ticket-triage.md   an agent that triages bug tickets, in a disposable container
│   ├── release.md         an MCP interface in a release build: what to do and not do
│   ├── feedback.md        questions an agent answers when its user asks for feedback on Sonde
│   └── images/            screenshots used by the guides
├── roadmap.md             what is being done now, next and later, and what is waiting
├── rough-edges.md         where Sonde was awkward or wrong in our own use, open and fixed
├── field-tests/
│   ├── running.md         how to run a field test so that its results count
│   ├── wireshark.md       a field test: agents fixing bugs in Wireshark, with and without Sonde
│   ├── kde.md             a field test: real, recently fixed bugs in KDE applications
│   ├── stream-player.md   a field test: an application whose work runs on worker threads
│   ├── tool-list.md       a field test: how well agents find and use the tools
│   └── tour-runs.md       a field test: the tour with an agent as the user
├── design/                numbered design documents (RFC style): why things are the way they are
│   ├── README.md          the roster, with status
│   ├── 0001-design-documents.md   how design documents work
│   └── 0002-...md onwards         one per design
└── examples/
    ├── invisible-overlay.md   walkthrough: diagnosing a button that stopped working
    ├── packet-lag.md          walkthrough: a network timing bug, found with an agent-made QML window
    ├── widgets-to-qml.md      walkthrough: a widgets window ported to QML while it runs, and saved as a template
    ├── commit-that-broke.md   walkthrough: a repro script, and git bisect run finding the commit that broke it
    └── images/                screenshots used by the walkthroughs
```

## Licence

Sonde is under the [MIT licence](LICENSE). By contributing, you agree that
your contribution is under it too.
