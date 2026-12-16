# 0112: Resources from the command line

| | |
|---|---|
| **Status** | Implemented (released in 1.17.0) |
| **Created** | 2026-12-14 |
| **Updated** | 2026-12-14 |
| **Implemented in** | "List and read resources from the command line (0112)" (2026-12-14) |
| **Related** | [0111](0111-resource-templates.md) (the templates it can't check from the shell), [0036](0036-man-pages-and-completions.md) (the command catalogue, man pages and completion), [0067](0067-where-sonde-saves-images.md) (where `sonde` saves images, and options after the command), [0040](0040-what-the-model-sees.md) (how `sonde call` prints) |

## Summary

`sonde` reaches an application's tools only: `sonde tools`, `describe`, `call` and
`sonde TOOL`. An application's resources, Sonde's own `events://` ones and those it adds
with `addResource()` and `addResourceTemplate()`, can be listed and read only through an
MCP client. This adds two commands: `sonde resources`, which lists the resources and the
templates, and `sonde read URI`, which prints one resource, saving binary contents to a
file as `sonde call` saves images.

## Motivation

Checking design 0111 through Sonde, as every change should be, there was no way to list or
read a resource from the shell; the check went through the conformance suite instead
([rough edges](../rough-edges.md), 2026-12-14). A developer who adds a resource, or a
template, has the same gap: to see what an agent will read, they have to start one.

Goals:
- List what `resources/list` and `resources/templates/list` give, one line each, and as
  JSON.
- Read one URI with `resources/read`, a fixed resource's or one a template matches, and
  print what an agent would get: the text, or the file a binary content is saved to.
- Over HTTP and the local socket alike, with the options `sonde call` takes, anywhere on
  the line.

Non-goals:
- Subscriptions (`resources/subscribe`): `sonde` makes one call and exits. Following an
  event source is `event_wait`'s.
- Completing a template's variables (`completion/complete`): Sonde doesn't offer it (0111,
  D4).
- Prompts: Sonde has none.

## Prior art

### The MCP specification

- **Resources, 2025-11-25**
  ([server/resources](https://modelcontextprotocol.io/specification/2025-11-25/server/resources)):
  `resources/list` is paginated (`cursor`, `nextCursor`); `resources/templates/list` is a
  paginated request too in the schema (the 2025-11-25 SDK's
  `ListResourceTemplatesRequestSchema` has `cursor`), though the page's example has none.
  `resources/read` answers `contents`, an array of items, each with `uri`, `mimeType`,
  and `text` or a base64 `blob`; the page shows one item and doesn't forbid more.
  *Used:* the commands follow `nextCursor` on both lists, and print every item a read
  returns.
- **2026-07-28:** the same methods; a missing resource is `-32602` rather than `-32002`
  (SEP-2164), which `sonde` reports by its message either way. *Used,* nothing to add.
- **`resources/subscribe`, `notifications/resources/updated`:** a subscription needs a
  session that stays open. *Not suitable* for a command that exits (non-goals).
- **SEPs and extensions** (the survey in `docs/research/mcp-seps-2026-12.md`): SEP-2164
  (above); Skills (SEP-2640) and MCP Apps (SEP-1865) serve their files and `ui://` pages
  as resources, which `sonde read` would print like any other: *watched,* nothing to do
  now. The filesystems extension's `resources/directory/read` is for a tree of files,
  which Sonde doesn't serve: *not relevant.* None changes how a client lists or reads a
  resource.

### Other prior art

- **MCP Inspector's CLI mode**
  ([clients/cli](https://github.com/modelcontextprotocol/inspector/blob/main/clients/cli/README.md)):
  `--method resources/list`, `--method resources/templates/list`, and
  `--method resources/read --uri URI`. List methods walk every page themselves and take no
  cursor. Output is pretty text by default or JSON (`--format json`); binary content goes
  to a file only when asked (`--output PATH --output-format raw`). *Used:* walk the pages;
  text and JSON. *Not suitable:* method names as the command, which `sonde` doesn't use
  for tools either.
- **mcptools** ([f/mcptools](https://github.com/f/mcptools)): `mcp resources` and
  `mcp read-resource URI`, a table by default and JSON with `-f json`; no templates command,
  and nothing said of binary contents. *Used:* a plural noun to list and a verb to read.
- **`sonde call`** itself: images in a result are saved as files (`--image`,
  `--image-dir`, `.sonde/state/images/sonde-N.png`), each with a line saying where and
  when. *Used* for a resource's binary contents (D2).

## Decisions

### D1. The commands' names

- **A (recommended): `sonde resources` and `sonde read URI`.** A plural noun that lists, as
  `sonde tools` does, and a verb that reads, as `sonde call` calls. Neither has an
  underscore, so neither can be mistaken for a tool.
- B: one command, `sonde resources [URI]`: lists without a URI, reads with one. One name
  instead of two, but one command that does two things, and `sonde resources events://x`
  reads less plainly than `sonde read events://x`.
- C: `sonde resource list` and `sonde resource read URI`. Room for more verbs later, but
  `sonde`'s other commands have no subcommands, and the room isn't needed (subscriptions
  are a non-goal).

Each new name is one `sonde` no longer passes to a `sonde-NAME` program on `PATH`, as it
does an unknown command; a user's `sonde-read` would be shadowed. `read` is a common word,
so B shadows one name fewer. None are known; the changelog says so.

*Decided (2026-12-14):* A, as recommended.

### D2. How `sonde read` prints binary contents

- **A (recommended): saved to a file, as `sonde call` saves images.** A `blob` item is
  decoded and saved, to `--image PATH` for the first one if given, else to a new
  `sonde-N.EXT` in the images directory (`--image-dir`), with the extension from its
  `mimeType` (`.bin` if none is known); the line says where, when, and the type. Text
  items are printed as they are. One rule for every binary the application sends, and the
  terminal never gets raw bytes.
- B: decoded to standard output. Pipes well (`sonde read app://logo > logo.png`), but a
  terminal gets bytes, and a read with a text item and a blob mixes them.
- C: printed as the base64 the server sent. Nothing lost and nothing saved, but nobody
  can read it.

*Decided (2026-12-14):* A, as recommended.

### D3. What `sonde resources` lists

- **A (recommended): both, resources first, then templates, under a line each.** One line
  per entry: its URI or template, then its title or name, then its MIME type. With
  `--json`, one object, `{"resources": [...], "resourceTemplates": [...]}`, each as the
  server lists them. An agent's view of a server is both, and a template is how most of an
  application's resources will be offered.
- B: `sonde resources` lists resources, and `--templates` lists templates instead. Each
  list is pure, but the templates are easy to miss.
- C: a third command, `sonde templates`. A name for each list, but a third new name (D1),
  for a list that is usually short.

*Decided (2026-12-14):* A, as recommended.

### D4. Completing `sonde read`'s URI

- **A (recommended): the fixed resources' URIs.** As `sonde call` completes tools, from a
  hidden `sonde __complete resources`; templates aren't offered, since their variables
  can't be completed (non-goals). A shell offers `events://signals` and the like, which is
  most of what Sonde has.
- B: none. Simpler, but URIs are long and easy to mistype.

*Decided (2026-12-14):* A, as recommended.

## Design

- **`sonde resources [--json]`:** calls `resources/list` and `resources/templates/list`,
  each following `nextCursor` until it is absent, and prints:

  ```
  events://signals        Events from 'signals'       application/json
  events://log            Events from 'log'           application/json

  Templates:
  app://orders/{id}       Order                       application/json

  `sonde read URI` prints one; a template's URI with its variables filled in.
  ```

  A server that lists no templates leaves out that part; one that has no resources
  capability says so and exits 1. With `--json`: `{"resources": [...],
  "resourceTemplates": [...]}`, compact, as `sonde tools --json` prints.
- **`sonde read URI [--json] [--image PATH] [--image-dir DIR]`:** calls `resources/read`
  with `uri`. Each item of `contents`: a `text` item is printed as it is (with a line
  before each when there are several, naming its `uri` and `mimeType`); a `blob` item is
  decoded and saved (D2), and its line printed. An error (a missing resource, a template's
  reader refusing) prints the server's message and exits 1, as `sonde call` does. With
  `--json`: the result as the server sent it, blobs included.
- **Options:** both take `--local`, `--docker`, `--url` and the others `sonde call` takes,
  before or after the command (0067), through the same `Client`.
- **The catalogue** (0036): both commands in "Call tools from the command line", renamed
  to cover resources, with their options, so `--help`, the man page and the completion
  scripts have them; `sonde read` completes with `Completion::Resource` (D4).
- **Docs:** `docs/guide/reference.md` (the commands), `docs/guide/extending.md` (try a
  resource or template with them), `docs/guide/features.md`, the changelog.

## Implementation notes

All in "List and read resources from the command line (0112)" (2026-12-14).

- **The columns are as wide as the longest URI,** up to 48 characters, rather than fixed
  as `sonde tools`'s are: on the conformance fixture, `test://template/{id}/data` ran
  into its title.
- **Binary contents share the images' numbering:** `freeImagePath()` now counts a
  `sonde-N` file of any extension, so a `.bin` and a `.png` never take the same N.
- **Bash splits a URI at its colons** (`COMP_WORDBREAKS`), so `sonde read`'s completion
  reads the word from `COMP_LINE` and leaves out of each offer what comes before its last
  colon, as bash-completion's `__ltrim_colon_completions` does. `__complete resources`
  allows `/`, `:`, `%` and `~` besides the characters a tool's name may have; still
  nothing a shell would run.
- **A server without resources** answers `resources/list` with its own error, which
  `sonde resources` prints and exits 1 on; Sonde always has resources (its `events://`
  ones). One that lists none prints "The application lists no resources."
- **`--help`'s group** is now "Call tools and read resources from the command line".
- **Checked with Sonde:** `build/sonde` against the conformance fixture over HTTP listed
  its three resources and its template, printed the text resource, saved the binary one
  as `sonde-2.png` beside an earlier `sonde-1.png`, read `test://template/42/data`
  through the template, exited 1 on a missing URI, and completed the three URIs.

## References

- `tools/cli/main.cpp` (where commands are dispatched), `tools/cli/client.cpp`
  (`toolsCommand`, `printResult`, image saving), `tools/cli/commands.cpp` (the catalogue),
  `tools/cli/completion.cpp`
- `tests/cli/` (the command's tests), `src/core/dispatch.cpp` (`resources/*`)
- `docs/guide/reference.md`, `docs/guide/extending.md#resource-templates`
