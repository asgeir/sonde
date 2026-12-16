# 0111: Resource templates

| | |
|---|---|
| **Status** | Implemented (released in 1.17.0) |
| **Created** | 2026-12-14 |
| **Updated** | 2026-12-16 |
| **Implemented in** | "Offer resource templates (0111)" (2026-12-14) |
| **Related** | [0089](0089-the-conformance-suite.md) (the "API gap" it marks), [0073](0073-mcp-without-a-handshake.md) (2026-07-28's error codes and caching hints), [0015](0015-threaded-transport.md) (where readers run) |

## Summary

`Server` offers only resources with fixed URIs. An application that wants one resource
per object, such as one per window or per order, has to register each, and register
and remove them again as the objects come and go. MCP has resource templates for this:
the server lists `app://orders/{id}`, and a client reads `app://orders/1042`. This
design adds them to `Server`: `ResourceTemplateDefinition` and
`Server::addResourceTemplate()`, with a reader that gets the URI's values.

## Motivation

The rough edge "`Server` can't register a resource template" (2026-12-09), found by
[0089](0089-the-conformance-suite.md): the conformance suite reads
`test://template/123/data` from the template `test://template/{id}/data`, and Sonde
can't offer it. Both conformance runs mark the scenario `resources-templates-read` as an
expected failure, "API gap".

The gap is the application's, not only the suite's. `resources/templates/list` always
answers an empty list (`src/core/dispatch.cpp`), and `resources/read` finds a reader by
exact URI only (`ServerPrivate::handleResourcesRead()`). An application whose data is
keyed, such as orders, documents or devices, can only offer it as a tool, or as one
fixed resource holding everything.

## Prior art

### The MCP specification

- **Resource templates,** in
  [2025-11-25](https://modelcontextprotocol.io/specification/2025-11-25/server/resources)
  and [2026-07-28](https://modelcontextprotocol.io/specification/2026-07-28/server/resources).
  `resources/templates/list` returns entries with `uriTemplate`, `name`, and optionally
  `title`, `description`, `mimeType`, `icons` and (2026-07-28) `annotations`. "Resource
  templates allow servers to expose parameterized resources using URI templates", with
  a link to [RFC 6570](https://datatracker.ietf.org/doc/html/rfc6570). Neither revision
  names an RFC 6570 level or says how a server matches a URI against a template.
  `mimeType` is to be given "only if all resources that match the template have the
  same type". **Verdict: used;** this design is their server side.
- **Reading a resource that doesn't exist.** 2025-11-25: `-32002`, "Resource not found".
  2026-07-28 ([SEP-2164](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2164)):
  servers "MUST return" `-32602`, and clients should accept `-32002` too. Sonde already
  sends each era its own code (0073, decision 7). **Verdict: used,** for a URI that
  matches a template whose reader says there is no such resource.
- **`notifications/resources/list_changed`.** Both revisions describe it for the list of
  resources; neither says whether it covers templates. It is the only notification
  there is for a change to what a server offers to read. **Verdict: used** for template
  changes too.
- **Subscriptions.** `resources/subscribe` (2025-11-25) and `subscriptions/listen`'s
  `resourceSubscriptions` (2026-07-28) take a URI; neither says whether one from a
  template may be subscribed. Sonde's code stores any URI, so `notifyResourceUpdated()`
  already works for a URI read from a template. **Verdict: used,** with no change.
- **Completion** ([2026-07-28](https://modelcontextprotocol.io/specification/2026-07-28/server/utilities/completion)).
  `completion/complete` with a `ref/resource` reference (a template's URI) and an
  argument name and partial value returns up to 100 suggested values. It needs the
  `completions` capability. **Verdict: not now;** see D4.
- **Pagination and caching** (2026-07-28). `resources/templates/list` takes a cursor and
  carries `ttlMs` and `cacheScope`. Sonde doesn't paginate its lists, which is allowed,
  and `src/core/modern.cpp` already adds the caching hints to this method. **Verdict:
  used** as it is.
- The SEP survey (`docs/research/mcp-seps-2026-12.md`) has no SEP on templates in
  progress.

### Other prior art

- **The Python SDK** ([its guide to URI templates](https://github.com/modelcontextprotocol/python-sdk/blob/main/docs/servers/uri-templates.md)).
  It matches a subset of RFC 6570 "chosen for matching incoming `resources/read`
  URIs": `{name}` (one segment: "stops at the first `/`"), `{+name}` (keeps the
  slashes), `{.ext}`, `{/segment}`, `{/path*}` and `{?a,b}` (lenient: any order, extras
  ignored). It rejects, when the template is registered, two variables with nothing
  between them and more than one multi-segment variable. Values are percent-decoded.
  Fixed resources are tried first, then templates; the first template that matches
  answers, and a handler that can't find the thing raises an error the client sees as
  `-32602` with the handler's message. By default it also rejects values with `..`,
  absolute paths or NUL bytes, as a guard for handlers that read files. **Verdict:
  used** for the syntax subset (D1), the order (D3) and the not-found answer (D2); the
  path checks are not suitable for Sonde, whose values name objects, not files (see
  "Non-goals").
- **The TypeScript SDK** (`packages/core-internal/src/shared/uriTemplate.ts` on `main`).
  Its `match()` builds one regular expression: `{name}` is `([^/,]+)`, `{+name}` and
  `{#name}` are `(.+)`, with patterns for `{.x}`, `{/x}` and `{?x}`. It doesn't decode
  values. **Verdict: used** to confirm the segment rule; Sonde decodes, as Python does,
  because a reader shouldn't need to know URI escaping.
- **Qt** has no URI template class. `QUrl` and `QUrl::fromPercentEncoding()` cover the
  decoding. **Verdict: used** for decoding only.

## Decisions

### D1. Which template syntax Sonde matches

- **A (recommended): `{name}` and `{+name}`.** `{name}` matches one or more characters up
  to the next `/`, `?` or `#`; `{+name}` matches one or more of any character, slashes
  included. A template may hold at most one `{+name}`, and needs literal text between
  two variables. Anything else (another operator, an explode modifier `*`, a prefix
  `:3`, two adjacent variables, a variable used twice, an unclosed brace) is refused
  when it is registered. These two cover keyed data (`app://orders/{id}`) and
  hierarchical names (`app://files/{+path}`), and are the forms both SDKs' examples
  lead with. Refusing the rest keeps every accepted template unambiguous, and they can
  be added later without breaking one that works now.
- B: the Python SDK's subset: A plus `{.ext}`, `{/seg}`, `{/path*}` and lenient
  `{?a,b}` queries. It covers more URIs, but list values (`{/path*}`) need a reader
  argument richer than strings, and lenient queries need defaults: more API for uses
  Sonde hasn't met.
- C: all of RFC 6570 level 4. Expansion is defined for every operator, but matching
  isn't: several levels are ambiguous in reverse. Not worth it.

*Decided (2026-12-14):* A, as recommended.

### D2. What the reader gets, and how it says there is no such resource

- **A (recommended): the URI and its values, and it returns `Expected<ResourceContents>`.**

  ```cpp
  using ResourceTemplateReader = std::function<Expected<ResourceContents>(
          const QString &uri, const QHash<QString, QString> &values)>;
  ```

  `values` maps each variable's name to its percent-decoded value. An error means "no
  such resource": the client gets "Resource not found" (`-32002` before 2026-07-28,
  `-32602` from it, as for any unknown URI), with the error's message in the error's
  `data`, so an agent hears why ("no order 1042; the newest is 1041"). `Expected` is
  Sonde's own result type (0031), so this adds no new pattern.
- B: return `std::optional<ResourceContents>`, `nullopt` for "no such resource". Simpler,
  but the client can't hear why, which is what an agent needs next.
- C: return `ResourceContents` as `ResourceReader` does, with a separate "exists"
  callback. Two callbacks to keep in step, and a race between them.

*Decided (2026-12-14):* A, as recommended.

### D3. Which reader answers a URI

- **A (recommended): a fixed resource first, then the templates in the order they were
  added; the first template that matches answers, and its "no such resource" is
  final.** This is the Python SDK's order. It is predictable: what answers depends only
  on the URI and the order of registration, not on what a reader found. Adding a
  template with the same `uriTemplate` replaces the earlier one, as `addResource()`
  replaces a resource with the same URI.
- B: the most specific template first (most literal characters). Spares the application
  ordering its calls, but the rule is harder to state, and two templates of the same
  length still need a tie-break.
- C: try the next template when one says "no such resource". Lets two templates share a
  shape, but one reader's answer then depends on another's, and a read costs every
  matching reader in the worst case.

*Decided (2026-12-14):* A, as recommended.

### D4. Completion of a template's values

- **A (recommended): not now.** Sonde declares no `completions` capability. A template's
  `description` says where its values come from (a tool that lists them, say). No MCP
  client Sonde is tested with asks for completions of resource arguments; when one
  does, a completer can be added to `ResourceTemplateDefinition` without breaking
  anything.
- B: an optional completer on each template, and the `completions` capability. It is
  what the specification offers, but it is a new method on both transports, and an
  untested one.

*Decided (2026-12-14):* A, as recommended.

## Design

Assuming the recommendations.

**API** (`src/core/sonde/types.h` and `server.h`; additions only):

```cpp
/// Describes a resource template as advertised in resources/templates/list.
struct SONDE_CORE_EXPORT ResourceTemplateDefinition
{
    QString uriTemplate; ///< e.g. "app://orders/{id}": {name} and {+name} only (D1).
    QString name;        ///< Short name; defaults to the template.
    QString title;
    QString description; ///< Say where the values come from.
    QString mimeType;    ///< Only if every matching resource has it.
    QJsonObject toJson() const;
};

using ResourceTemplateReader = std::function<Expected<ResourceContents>(
        const QString &uri, const QHash<QString, QString> &values)>;

// Server:
/// Registers (or replaces) a template. @return Whether the template was valid.
bool addResourceTemplate(const ResourceTemplateDefinition &definition,
                         ResourceTemplateReader reader);
bool removeResourceTemplate(const QString &uriTemplate);
```

`addResourceTemplate()` returns `false`, and logs why with `qWarning`, for a template
D1 refuses; nothing is registered then. A `bool` rather than an `Expected<void>`,
because `addResource()` returns nothing and most callers will ignore it; the warning
is what a developer sees.

**Matching.** A small private class, `UriTemplate` in `src/core/uritemplate_p.h`, parses
a template once into literal parts and variables, and matches a URI by walking them:
a literal must match exactly, `{name}` takes characters up to the next `/`, `?` or
`#` (at least one), and `{+name}` takes as much as lets the rest match. With at most one
`{+name}` and a literal after every variable, a single pass decides it, with no
backtracking. Values are percent-decoded with `QUrl::fromPercentEncoding()` after
matching, so `%2F` in a `{name}` value is a `/` in the value, not a separator.

**Reading.** `handleResourcesRead()` looks up the fixed resources first, then walks the
templates (D3). The reader runs where `ResourceReader`s do: on the server's thread,
with the same timeout and early answer when the transports are on a worker thread
(0015, 0058). The reply's content entry carries the URI that was read, not the
template, and the content's MIME type falls back to the template's, as a resource's
falls back to its definition's.

**Listing.** `publishCatalog()` builds `resourceTemplatesList` beside `resourcesList`,
and `resources/templates/list` answers it. Adding or removing a template sends
`notifications/resources/list_changed`, scheduled as a resource change is.

**What doesn't change.** The bridge still answers an empty template list before the
application connects, and its `list_changed` when it connects is enough for a
client to ask again. Subscriptions take any URI already. The 2026-07-28 caching hints
are already added to this method.

**Tests and the conformance fixture.** Unit tests in `tests/core/test_server.cpp`: the
listing; a read that matches, with decoding; the order of D3; a reader's error as
"Resource not found" with its message in both eras; the templates D1 refuses; removal.
`tests/conformance/fixture.cpp` registers `test://template/{id}/data`, and
`resources-templates-read` leaves both files of expected failures.

**Documentation.** `docs/guide/extending.md` gets "Resource templates" after "Adding
resources", with an example and the rules of D1; `features.md` gets a line; the
changelog's entry links to the guide; the rough edge moves to "Fixed".

## Non-goals

- **Sonde's own templates,** such as a screenshot per window. Possible once this
  exists, but each is a question of its own (what an agent gains over the tool).
- **Path checks on values.** The Python SDK rejects `..` and absolute paths by default,
  because its handlers often read files. Sonde's readers name objects; a reader that
  maps a value to a file must check it itself, and the guide says so.
- **`sonde` commands for resources.** The `sonde` command has none today; templates
  don't change that.

## Open questions

- Whether a client re-reads `resources/templates/list` on `notifications/resources/list_changed`.
  The specification doesn't say; the conformance suite and a real client (Claude Code)
  will show it during implementation.

## Implementation notes

"Offer resource templates (0111)" (2026-12-14):

- **A regular expression, not a hand-written walk.** The design said `UriTemplate`
  would match by walking the parts. It builds one anchored `QRegularExpression`
  instead, `{name}` as `([^/?#]+)` and `{+name}` as `(.+)`: with D1's rules (a literal
  after every variable, at most one `{+name}`) it is as unambiguous, and shorter.
- **The reader's reason is in the error's message, not its `data`.** D2 put it in
  `data`. Clients show an error's `message` and few show its `data`, so the message is
  "Resource not found: " and the reason; `data` keeps the URI, as for any missing
  resource.
- **A template with no variable is refused** as well as the forms D1 lists: it is a
  fixed URI, and `addResource()` is for that.
- **Checked against the conformance suite** with both revisions: `resources-templates-read`
  passes, and is off both files of expected failures.

"Fix what the 1.17.0 review found" (2026-12-16):

- A template's reader, and a resource's, ran from its entry in the list, which a reader
  that adds or replaces templates (or a nested event loop) destroyed under it. Each is
  copied out before it runs.
- A decoded `{name}` value can hold a `/` (`%2F`), as RFC 6570 has it; the reader's
  documentation and extending.md now say to check values before building a path from
  them.

## References

- [RFC 6570](https://datatracker.ietf.org/doc/html/rfc6570), URI Template.
- The rough edge "`Server` can't register a resource template" (2026-12-09) in
  [rough-edges.md](../rough-edges.md#open).
