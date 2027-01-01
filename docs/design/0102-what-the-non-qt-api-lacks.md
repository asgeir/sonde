# 0102: What the API for code that isn't Qt lacks

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Fill the gaps in the API for code that isn't Qt (0102) (#80)" (2026-12-13) |
| **Created** | 2026-12-13 |
| **Updated** | 2026-12-13 |
| **Updates** | [0062](0062-threads-without-an-event-loop.md) (thread ports), [0068](0068-sonde-in-code-that-isnt-qt.md) (Sonde in code that isn't Qt), [0101](0101-item-views-without-a-model.md) (rows providers) |
| **Updated by** | [0164](0164-arguments-by-name.md) (arguments by name), [0177](0177-a-port-methods-overloads.md) (overloads), [0192](0192-what-a-ports-values-and-methods-can-say.md) (what a port's values and methods can say) |
| **Related** | [0052](0052-objects-that-arent-qobjects.md) (stand-ins), [0005](0005-events.md) (events) |

## Summary

The API for code that isn't Qt (`<sonde/threadport.h>`, `<sonde/embedded.h>`,
`<sonde/marks.h>`) was designed for one case: a loop shows a few values of its own state.
It doesn't fit a long-running service, which has things that come and go (connections,
sessions), tables (statistics by endpoint), counters of type `std::uint64_t`, a log, and
operations an agent should be able to start. This design fills those gaps:

1. **Removing a port's object** (`ThreadPort::addObject()` returns an id;
   `removeObject(id)`), with ids in the tree that stay put.
2. **Rows on a port's object,** read by `model_read`, as 0101's rows providers are for
   views; `model_read`'s model and rows parts move to `Sonde::Core`, so an embedded server
   has it.
3. **`Sonde::Value` from every integer type and `std::string_view`;** today a `size()` or a
   `std::uint64_t` counter doesn't compile.
4. **Methods on a port's object,** for `object_invoke`.
5. **A log for code that isn't Qt:** `Sonde::log()`, read by `event_read` as Qt's logging is.
6. **`EmbeddedServer::setInstructions()`,** which a Qt `Server` has.
7. **Removing what a keyed provider registered,** across the Qt API too, 0101's
   `addRowsProvider()` included.

## Motivation

The maintainer noticed that `ThreadPort` can't remove an object, and asked what else the
API for code that isn't Qt should have had. Checked against the headers and the code, on
2026-12-13:

- **No removal, and ids by position.** `addObject()` is all there is, and a port's
  objects are stand-ins keyed by their place in a vector (`standIn(owner, i + 1, ...)` in
  `threadport.cpp`). Removing one would shift the ids of those after it, so an agent
  holding one would read another object. And since Sonde keeps an object's functions until
  the port ends, nothing that lives shorter than its thread (a connection, a session) can
  be shown safely: its functions capture what has gone.
- **No tables.** A service's statistics are mostly tables: requests by endpoint, one row
  per connection. `Values` is a flat map, so a table becomes one object per row, which
  needs removal, and names like `endpoint.3.p99`.
- **Common types don't compile.** `Sonde::Values{ { "queued", q.size() } }`,
  `{ "bytes", std::uint64_t{ n } }` and `{ "name", std::string_view{ s } }` are each a
  compile error (checked with Apple clang and libc++): `Value` has constructors for `int`,
  `long`, `long long` and `unsigned int`, so an `unsigned long` is ambiguous, and
  `std::string_view` has no conversion. The plain-server example writes
  `static_cast<std::int64_t>(m_clients.size())`.
- **Nothing to call.** 0062 says `object_invoke` works on a port's *QObjects*; its own
  objects have values and an optional write, but no method. "Drop this client" or "flush
  the cache" has no way in.
- **No log.** A Qt application's `qDebug()` and friends reach `event_read`. A service
  that isn't Qt has none: its log goes to its own file or stderr, where an agent connected
  through Sonde can't see it.
- **No instructions.** `Server::setInstructions()` tells the agent how an application is
  organised. `EmbeddedServer` has no way to set it.
- **No `model_read` in an embedded server at all.** `model_read` is in `Sonde::Gui`, and an
  `EmbeddedServer` installs `Sonde::Core`'s tools only.
- **No removal anywhere.** `addRootsProvider()`, `addChildrenProvider()`,
  `addInspectProvider()`, 0101's `addRowsProvider()`, `addTool()`, `addResource()` and
  `addEventSource()` have no counterpart. A keyed provider can be replaced, but an empty
  `std::function` in its place would be called and throw `std::bad_function_call`: neither
  `objecttree.cpp` nor 0101's `fromProvider()` checks. A plugin that is unloaded leaves a
  function into unloaded code.
- **An exception from a port's function escapes into the application.** `pump()` calls
  `read` and `write` with no `try`, so one that throws unwinds through `pump()` into the
  thread's own loop, which didn't ask for it.

Not omissions, but decided before:
- **Reading objects from Sonde's own thread, under the application's own lock:** 0062
  considered it and rejected it ("a mistake is a race Sonde can't see").
- **Rewriting the server without Qt, and a C API:** 0068's "Not in this design".

## The MCP specification

Checked the survey in [docs/research/mcp-seps-2026-12.md](../research/mcp-seps-2026-12.md)
and the current revision, [2026-07-28](https://modelcontextprotocol.io/specification/2026-07-28):

- **[Resources](https://modelcontextprotocol.io/specification/2026-07-28/server/resources)**
  could carry statistics, with templates and update notifications
  (`subscriptions/listen`). But the host application, not the model, decides which
  resources go into context, and Sonde's state is read on demand by the agent through
  tools. Verdict: not for this; tables go through `model_read`, as 0101's do.
- **[Tools](https://modelcontextprotocol.io/specification/2026-07-28/server/tools):**
  `structuredContent` with an `outputSchema`, which `model_read` has (0071). Verdict: use
  as is.
- **Logging** is deprecated by
  [SEP-2577](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2577)
  (Final). Verdict: `Sonde::log()` feeds Sonde's events, not MCP's log notifications.
- **Events,**
  [SEP-3415](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/3415)
  (`io.modelcontextprotocol/events`, Final, Beta), which the survey marks "Adopt": Sonde's
  event buffer is what it models. Verdict: log lines are ordinary Sonde events, so they
  reach agents through it once Sonde adopts it, with nothing more here.

## Design

Each decision has my recommendation first. The maintainer accepted all seven as
recommended on 2026-12-13, and suggested the generational ids in decision 1.

### 1. Removing a port's object

```cpp
Sonde::ThreadPort port("connections");
const Sonde::PortObjectId id = port.addObject({ "Connection", peer, [c] { return c->values(); } });
...
port.removeObject(id);   // on the port's thread; c's functions are never called again
```

- **`addObject()` returns a `PortObjectId`** (a small struct around a `std::uint64_t`,
  unique within the process). Today it returns `void`, so every call still compiles;
  what breaks is code that takes `&ThreadPort::addObject` as a member pointer of type
  `void (ThreadPort::*)(PortObject)`, which I expect nobody does. It is not `[[nodiscard]]`:
  with warnings as errors, that would break callers that ignore it.
- **`removeObject(id)`** is called on the port's thread, as `addObject()` is. Once it
  returns, Sonde never calls the object's functions again, and they have been destroyed:
  Sonde calls them only inside `pump()`, on that thread, so nothing can be running. An
  id that isn't the port's (removed already, or another port's) is ignored.
- **The tree's ids stay put:** an object's stand-in key is its `PortObjectId`, not its
  place. The others keep their ids; the removed one's id is no longer found, as a
  stand-in's is when its provider stops returning it.
- **What an id is, inside.** The public type is opaque: a `PortObjectId` holds a
  `std::uint64_t` and offers only comparison, so the table behind it can change without
  touching the API. The maintainer suggested a generational index: an id of a
  generation and a slot in an indirection table, whose entry holds the slot's
  generation and the object's place in the object table, so the object table can be
  reordered (compacted after a removal) by updating one entry, and a stale id is told
  apart by its generation. That gives what the counter below gives, with dense storage
  and no hashing. The catch is the generation's width. A slot is reused by every object
  that comes and goes: a service that opens and closes a thousand connections a second,
  over a few slots, wraps a 16-bit generation in about a minute, and then a stale id
  passes the check, so `removeObject()` with an id kept too
  long would remove a live object. With 32 bits of generation (in a 64-bit id) that is
  over four billion reuses of one slot. **Decided:** a generational index with 32 bits of
  generation and 32 of slot, held in the opaque 64-bit id; the order in the tree is
  the order of adding, kept by the object table, not by slots. The simpler alternative,
  a process-wide 64-bit counter that is never reused, with a hash from id to place, is
  as good at these rates (objects are added at connection rate and looked up at an
  agent's), and stays the fallback if the slot map is more code than it is worth.
- **The tree's key** for a stand-in is a `quintptr`, 32 bits on a 32-bit target. A key
  needs only to tell apart the live objects of one port, and not to come back while the
  stand-in of the object it belonged to may still be cached. On a 64-bit target the key
  is the whole id. On a 32-bit one it is the slot and the generation's low 16 bits, and
  the port waits one walk of the tree after a removal before reusing a slot, so a
  stand-in made for the old object is gone before a new one can take its key.
- **A request on its way** to an object that is removed before the thread pumps fails
  with "the object was removed".
- **`CompletionQueuePort`** gets the same two.

Alternatives:
- **`removeObject(name)`.** No new type, but names repeat (two connections from one peer),
  and removing "all of that name" is a surprise.
- **An RAII handle** that removes the object when it goes. Neat for a connection that owns
  its handle, but it must be destroyed on the port's thread, which a handle held by a
  connection object can't promise. A plain id can be wrapped by the application.
- **A new function, keeping `addObject()`'s `void`** (`addRemovableObject()`): strictly
  additive, but two ways to do one thing for good.

**Decided: as recommended** (2026-12-13).

### 2. Rows on a port's object, and `model_read` in `Sonde::Core`

```cpp
port.addObject({ "Endpoints", "endpoints", [this] { return totals(); }, { },
                 [this](int first, int count) {
                     Sonde::PortRows rows;
                     rows.total = static_cast<int>(m_endpoints.size());
                     rows.headers = { "Path", "Requests", "p99 ms" };
                     for (int i = first; i < rows.total && int(rows.rows.size()) < count; ++i) {
                         const Endpoint &e = m_endpoints[i];
                         rows.rows.push_back({ { e.path, std::to_string(e.requests), std::to_string(e.p99) } });
                     }
                     return rows;
                 } });
```

- **`PortObject` gets a `rows` member,**
  `std::function<std::optional<PortRows>(int first, int count)>`, after `write`. Its
  aggregate initialisation stays valid: a brace list with four members leaves it empty.
- **`PortRows`** is 0101's `Rows` in standard types: `int total`,
  `std::vector<std::string> headers`, and rows of `std::vector<std::string> cells`,
  `bool selected`, `bool current` and `Values data`. No rectangle: a port's object isn't on
  screen.
- **Called inside `pump()`,** on the thread, with the range `model_read` reads, so a table
  of a million rows makes only those. `find` reads pages, as 0101's does.
- **`model_read` on the port's object** reads them, with `"source": "port"`. Its values
  stay in `object_inspect`.
- **`model_read` moves to `Sonde::Core`,** with what reads a `QAbstractItemModel` (a QtCore
  class) and rows; `Sonde::Gui` hooks in what needs views (resolving a view to its model,
  cells' rectangles, accessibility) and keeps `model_locate`. A Qt application's tool list
  doesn't change. In an embedded server, `model_read` appears only once a port has an
  object with rows, as `mark_read` appears with the first mark (`tools/list_changed`), so a
  service without tables doesn't pay for it in its tool list.
- **Snapshots get no rows** here: `publish()` must not allocate, and a table of strings
  does.

Alternatives:
- **A new tool in Core** (`object_rows`). No move, but two tools that read rows, and a
  tool-list cost for every Qt application.
- **Rows inside `object_inspect`'s output.** No new tool, but no paging, `find` or
  columns, which `model_read` already has.
- **`std::string` cells only, no `data`.** Simpler, but a service's row often has a field
  worth reading that isn't a column (a connection's id to pass to a method).

**Decided: as recommended** (2026-12-13).

### 3. Values from every integer type, and from `std::string_view`

- **New constructors:** `unsigned long`, `unsigned long long` (so `std::size_t` and
  `std::uint64_t` on every platform) and `std::string_view`.
- **An unsigned value above `INT64_MAX`** is held as its decimal string, so it is shown
  exactly, as a string. Adding `std::uint64_t` to `Value::Variant` would break code that
  visits `variant()` with a visitor for each of today's five types.
- **Overload ambiguity** is checked by a test that makes a `Value` from every integer type,
  `char` and `bool` included, and from `std::string`, `std::string_view` and `const char *`.

**Decided: as recommended** (2026-12-13).

### 4. Methods on a port's object

```cpp
port.addObject({ "Connection", peer, [c] { return c->values(); }, { }, { },
                 { { "drop", { }, [c](const Sonde::Values &) { c->close(); return Sonde::Value(); } },
                   { "setLimit", { "kbps" }, [c](const Sonde::Values &a) { return c->limit(a.at("kbps")); } } } });
```

- **`PortObject` gets `methods`,** a `std::vector<PortMethod>`, each a name, its argument
  names, and a function from the arguments (`Values`, by name) to a result (`Value`).
- **`object_invoke`** calls it inside `pump()`, as `object_set` calls `write`, with
  arguments by name or in order. **`object_inspect`** lists the methods with their
  arguments, as it lists a QObject's invokable methods.
- **An error:** the function throws a `std::exception`, and its `what()` is the tool's
  error. A `std::function` can't return a value or an error without a type of Sonde's for
  it, and `Sonde::Expected` is Qt-typed. The alternative is a small `PortResult` with a
  value or an error string.
- **`pump()` catches** what `read`, `write`, `rows` and a method throw, and makes it the
  request's error. It doesn't today (see Motivation): this fixes that for the functions
  there are already, and is needed before methods are asked to throw.

Alternative: **custom tools for code that isn't Qt.** More general, but each needs a JSON
schema, so JSON types in the header, and a tool-list cost per tool. Methods reach the
same operations through one tool the agent already knows.

**Decided: as recommended** (2026-12-13).

### 5. A log for code that isn't Qt

```cpp
Sonde::log(Sonde::LogLevel::Warning, "orders.db", "pool exhausted, waiting");
```

- **`Sonde::log(level, category, message)`** in a new `<sonde/log.h>`, standard types
  only, safe from any thread. It goes into Sonde's `log` event source, as a `qWarning()`
  does in a Qt application, so `event_read`, `event_wait`, timelines and bug reports show
  it with no change.
- **It never waits for long:** a short lock and a copy into a bounded queue, which Sonde's
  thread drains. If the queue is full, the line is dropped and counted, and the next line
  that gets through says how many went. It allocates (the message is copied), so it isn't
  for a real-time thread; marks are.
- **Before Sonde starts** lines are kept, as marks are, up to the same bound.
- **Levels** are Qt's, without fatal: debug, info, warning and critical. Any logger can feed it: a spdlog sink or a
  `std::streambuf` is a few lines in the guide, not part of Sonde.
- **In a Qt application** it works too, and goes the same way as `qWarning()`.

Alternative: **capture stderr.** Needs no code, but it can't tell a level or a category,
it takes over a file descriptor the application may use, and lines are cut where the
pipe's buffer ends.

**Decided: as recommended** (2026-12-13).

### 6. `EmbeddedServer::setInstructions()`

Called before `start()`, as `setLocalName()` is; it passes the text to
`Server::setInstructions()`. Nothing else of `Server`'s setup is missing for a service:
profiles, tokens and limits come from the environment, as they do for a Qt application.

**Decided: as recommended** (2026-12-13).

### 7. Removing what a keyed provider registered

- **`removeRootsProvider(key)`, `removeChildrenProvider(key)`, `removeInspectProvider(key)`**
  and **`ItemViews::removeRowsProvider(key)`.** Main thread, as the adds are. Once it
  returns, the provider isn't called again.
- **An empty function** given to an `add...Provider()` is treated as removal, not stored,
  so it can't throw `std::bad_function_call`. Today's behaviour there is a crash, so this
  changes nothing that works.
- **0101's `addRowsProvider()`** isn't released yet; the remove goes in with it.
- **Tools, resources and event sources** are not in this design: they are added once at
  start-up, and removing a tool means telling clients (`tools/list_changed`), which
  belongs with a reason to need it.

**Decided: as recommended** (2026-12-13).

## Costs and limits

- **Tool list:** no new tool. A Qt application's list is unchanged; an embedded server's
  gains `model_read` only once a port has rows. `object_invoke`'s description may need a
  few words for port objects; the budget is checked by `test_catalogue.cpp`.
- **Binary compatibility:** `PortObject` grows two members, and `addObject()` returns a
  value. 1.x promises source compatibility, which this keeps; an application built against
  1.15 must be rebuilt, which the changelog says.
- **The move of `model_read`** is the largest piece of work, and touches 0101's code just
  written. Done first, on its own, with its tests unchanged, it shows it changes nothing.

## Testing

- Removal: ids of the other objects stay the same; a removed object's id is not found; a
  request queued before the removal fails with "the object was removed"; the functions'
  captures are destroyed by the time `removeObject()` returns (a counter in a capture).
- Rows: `model_read` on a port's object, paging, `find`, columns by header, on a worker
  thread that pumps; in an embedded server, `model_read` appears with the first object
  with rows, and the client hears `tools/list_changed`.
- Values: every integer type compiles and shows its value; `UINT64_MAX` is exact.
- Methods: `object_invoke` by name and in order, an exception's text as the error, and
  `object_inspect` listing them. A `read` that throws fails its request, and the thread
  goes on.
- Log: lines from many threads arrive in order per thread; a full queue says how many
  were dropped; lines before `start()` are kept.
- The plain-server example gets a table of clients with a `drop` method and logs through
  `Sonde::log()`, so the guide shows real output, and its `static_cast` goes.
- `tests/smoke/sweep.py` calls `model_read` and `object_invoke` on a port's object.

## Not in this design

- **A port pumped from any thread of a pool** (an `asio::io_context` run by several
  threads, or a strand). Today `pump()` is for the thread that made the port. A port whose
  pumps need only be serialised, not on one thread, would fit such services; it is a
  question about 0062's guarantees, for a design of its own.
- **Children of a port's object.** Rows cover lists; a deeper tree waits for a case.
- **Rows on a snapshot,** removing tools, resources and event sources: see above.
- **Custom tools for code that isn't Qt:** methods first; see 4.

## Implementation notes

Implemented on 2026-12-13, after "Read views without a model (0101)" (2026-12-13).

- **Ids** are as decided: 32 bits of generation and 32 of slot. The object table keeps
  the order of adding; a slot freed by a removal rests until the next walk of the tree
  if a walk had seen its object, so a stand-in key isn't reused while the tree still
  shows the old object. On a 32-bit build the stand-in key is 16 bits of each.
- **`model_read` in Core.** Core has the tool's definition, the reading of rows that
  aren't an item model's (0101's paging, `find`, `columns` and the result), and port
  objects' rows (`src/core/tablerows.cpp`). Reading a `QAbstractItemModel` stays in
  `Sonde::Gui`: only a Qt application has one, and moving it would move roles and cells
  with no one to use them. Gui's `model_read` asks Core first whether the object is a
  port's, so a Qt application's tool list doesn't change. Core adds its own `model_read`
  at the first port object with rows, on the server's thread, unless the server has
  Gui's by then.
- **`object_invoke` takes the arguments in order only,** not by name: its `args` is an
  array, and a second form would cost the tool list words for little.
- **Levels:** `Sonde::log()` takes all eight of MCP's levels, the existing `LogLevel`
  moved to `<sonde/log.h>`, not Qt's four: a service's logger has more than four, and
  the events already carry eight.
- **The log's queue** holds 1000 lines. A line wakes the reader once per batch: the
  first line after the reader took the last batch posts one queued call to the
  `LogEventSource`, from the thread that logged, under the queue's lock, so the source
  can't go while it posts. Lines before a source exists are read at its first turn of
  the loop. **An embedded server now has a `LogEventSource`,** which it didn't: so
  `Sonde::log()`'s lines, and Qt's own messages on Sonde's thread, are events there.
- **`setInstructions()`** appends the text after Sonde's own instructions
  (`Server::appendInstructions()`), rather than replacing them: the agent still needs
  Sonde's.
- **`-Wmissing-field-initializers`** (in `-Wextra`) warns on a brace list that leaves out
  a trailing member, unless that member has a default member initializer. So every
  optional member of `PortObject`, `PortRows`, `PortRow` and `PortMethod` has `= { }`,
  and `{ class, name, read }` stays clean. Checked with Apple clang and GCC 14.2.
- **`pump()` catches** what a request throws, so the four functions of a port object
  fail their request with the exception's text instead of unwinding the thread's loop. Sonde built without exceptions, as CI's no-rtti job builds it, can't catch, and
  only runs them; plain-server's `drop` returns whether it closed a client, rather than
  throw, so the example builds there too.
- The plain-server example has a table of its clients, a `drop(peer)` method, log lines
  and instructions; [without-qt.md](../guide/without-qt.md) shows them.
