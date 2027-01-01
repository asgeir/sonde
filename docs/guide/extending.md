# Extending Sonde

Tools, resources and event sources of your own, next to the built-in ones: for
what only your application knows. The [built-in tools](tools.md) follow the
same patterns.

## Adding your own tools

A tool needs a `ToolDefinition` (name, description, argument schema) and a
handler. The description matters: it is what the AI reads to decide when and
how to use your tool, so say what the tool does, what it returns, and
anything surprising.

### A synchronous tool

The handler gets the arguments and returns a `ToolResult`:

```cpp
Sonde::ToolDefinition def;
def.name = QStringLiteral("document_stats");
def.title = QStringLiteral("Document statistics");
def.description = QStringLiteral("Word and page count of the open document.");
def.inputSchema = Sonde::Schema::object({   // #include <sonde/schema.h>
    {"includeHidden", Sonde::Schema::property(Sonde::JsonType::Boolean, "Count hidden text too (default false).")},
});
def.annotations = QJsonObject{{"readOnlyHint", true}};

mcp.addTool(def, [&doc](const QJsonObject &args) {
    if (!doc.isOpen())
        return Sonde::ToolResult::error(QStringLiteral("No document is open."));
    const bool hidden = args.value(QStringLiteral("includeHidden")).toBool(false);
    return Sonde::ToolResult::structured({{"words", doc.wordCount(hidden)},
                                          {"pages", doc.pageCount()}});
});
```

Things to know:

- **Profiles.** `readOnlyHint: true` puts the tool in the `observe`
  [profile](tools.md#profiles-an-endpoint-that-only-watches), so a listener
  that only lets clients watch lists it; a tool without it is `full`. Set
  `ToolDefinition::profile` to choose: `monitor` for a tool that reads
  without changing what it reads.

- **Schemas.** `inputSchema` is a JSON Schema object. The helpers in
  `<sonde/schema.h>` build the common shapes: `Schema::object(properties,
  required)`, `Schema::property(type, description)`,
  `Schema::enumProperty(values, description)`,
  `Schema::arrayProperty(items, description)` and `Schema::anyProperty(description)`.
  A plain `QJsonObject` works just as well.

- **Argument checking.** Before your handler runs, Sonde checks the arguments
  against the schema: an argument `properties` doesn't list is refused, then
  the `required` list and each property's `type` and `enum` are checked. To
  accept arguments you don't list, set `additionalProperties` to `true` (or to
  a schema); a schema with no `properties` accepts anything.
  If they don't match, the client gets an error result and your handler is not
  called. Deeper rules (ranges, string formats) are your handler's job.
- **Where it is listed.** Sonde lists an application's own tools first, in
  the order you add them, before its own. But Claude Code sorts a server's
  tools by name before the model sees them, so there the name decides: give
  the tool a name and a first sentence that say plainly what it does, so an
  agent picks `document_stats` before it reads the object tree to count
  words.
- **Errors.** Return `ToolResult::error("...")` for problems the AI should see
  and react to ("No document is open"). Don't throw exceptions: nothing in the
  Qt event loop catches them.
- **Result types.** `ToolResult::text()`, `::error()`, `::image()` (raw PNG
  or JPEG bytes) and `::structured()` (a JSON object, also sent as text).
  The builder methods (`addText`, `addImage`, `setStructuredContent`,
  `setMessage`, `setError`) let you combine them.
- **Data and a message.** Some clients, Claude Code among them, show the model
  a result's structured content and not its text. So a result with
  structured content has one source: Sonde writes its text block from it, as
  JSON. Put what the tool has to say beyond the data (a hint, a note, a
  summary) in `setMessage()`, which becomes the `$message` field:
  `ToolResult::structured({{"pages", 3}}).setMessage("2 pages are empty.")`.
  Text added beside structured content, as in
  `ToolResult::text("...").setStructuredContent(...)`, is deprecated: Sonde
  moves it into `$message`, so nothing is lost (design
  [0040](../design/0040-what-the-model-sees.md)). A declared `outputSchema`
  gets `$message` added to its properties. To test a tool, read a result
  as it will be sent: `content()`, `structuredContent()` (with `$message`)
  and `isError()`.
- **Threads.** Handlers run on the thread that owns the `Server`, normally the
  GUI thread. That makes it safe to touch widgets, but a slow handler freezes
  your UI. Use an asynchronous tool for slow work.
- **Re-registering** a name replaces the old tool. `removeTool()` removes one.
  Connected clients are told the tool list changed.

### An asynchronous tool

Use `addAsyncTool` when the answer is not available straight away, for example
after a timer, a network reply or a background job. The handler receives a
`ToolCall` handle. Keep a copy and call `finish()` when you have the result:

```cpp
mcp.addAsyncTool(renderDef, [&renderer](const Sonde::ToolCall &call) {
    // call.context() is a QObject that lives until the call finishes, so this
    // connection is removed automatically afterwards.
    QObject::connect(&renderer, &Renderer::finished, call.context(), [call](const QImage &image) {
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        image.save(&buffer, "PNG");
        call.finish(Sonde::ToolResult::image(png, QStringLiteral("image/png")));
    });
    call.onCancelled([&renderer] { renderer.abort(); });
    call.reportProgress(0, 100);   // only sent if the client asked for progress
    renderer.start(call.arguments());
});
```

Rules for `ToolCall`:

- Call `finish()` (or `fail()`) exactly once. Later calls are ignored.
- If every copy of the handle is destroyed without `finish()`, the client gets
  an error result. A forgotten call never leaves the client waiting forever.
- `finish()`, `fail()`, `reportProgress()` and `onCancelled()` may be called
  from any thread, so a worker thread can finish the call itself. The reply
  is sent from the server's thread, and `onCancelled` callbacks run there.
  `context()` lives on the server's thread: use it as a parent or a
  connection context only there.
- Progress reaches the client before the call's answer, on every transport;
  progress reported after `finish()` is dropped.
- If the client cancels or disconnects, the `onCancelled` callbacks run, and
  any later `finish()` is dropped.

## Adding resources

Resources are read-only data addressed by URI. The reader function runs each
time a client reads the resource:

```cpp
mcp.addResource({QStringLiteral("app://settings"), QStringLiteral("settings"), {},
                 QStringLiteral("Current application settings"), QStringLiteral("application/json")},
                [](const QString &) {
                    return Sonde::ResourceContents::fromText(settingsAsJson(), QStringLiteral("application/json"));
                });

// When the data changes, tell subscribed clients:
mcp.notifyResourceUpdated(QStringLiteral("app://settings"));
```

The five fields of `ResourceDefinition` are, in order: `uri`, `name`,
`title`, `description` and `mimeType`. Use `ResourceContents::fromBlob()` for
binary data.

### Resource templates

A template stands for many resources, one per value of its variables: a client
reads `app://orders/1042` from the template `app://orders/{id}`. Use one when
your data is keyed, rather than registering a resource per key
(design [0111](../design/0111-resource-templates.md)):

```cpp
mcp.addResourceTemplate({QStringLiteral("app://orders/{id}"), QStringLiteral("order"), {},
                         QStringLiteral("One order, by id; order_list names them"),
                         QStringLiteral("application/json")},
                        [](const QString &, const QHash<QString, QString> &values)
                                -> Sonde::Expected<Sonde::ResourceContents> {
                            const Order *order = findOrder(values.value(QStringLiteral("id")));
                            if (!order)
                                return Sonde::failure(QStringLiteral("no order with that id"));
                            return Sonde::ResourceContents::fromText(order->toJson(),
                                                                     QStringLiteral("application/json"));
                        });
```

Clients find templates with `resources/templates/list`. The reader gets the
URI that was read and its variables' values, percent-decoded. Return an error
for a resource that doesn't exist: the client gets "Resource not found" with
your message, so say why. Decoded, a value can hold any character, even a
`{name}` one: `app://files/..%2F..%2Fetc` gives `../../etc`. Check a value
before you build a file path or a query from it.

Only two forms of RFC 6570 work:

- `{name}` matches one or more characters up to the next `/`, `?` or `#`:
  `app://orders/{id}` matches `app://orders/1042`, not `app://orders/10/items`.
- `{+name}` matches one or more of any character, slashes included:
  `app://files/{+path}` matches `app://files/docs/intro.md`.

A template needs at least one variable, at most one `{+name}`, literal text
between two variables, and each name once. `addResourceTemplate()` refuses any
other template, returns `false` and logs why.

A resource added with `addResource()` answers its own URI first. Then the
templates are tried in the order they were first added, and the first that
matches answers, even when its reader says there is no such resource. Adding a
template with the same `uriTemplate` again replaces it in its place;
`removeResourceTemplate()` removes it. Readers run on the server's thread, as
resource readers do.

The values are not checked for `..` or absolute paths. If a reader turns one
into a file path, check that the path stays where it should.

`notifyResourceUpdated()` works for a URI read through a template, as for any
other: clients that subscribed to that URI are told.

To see what a client will get, list your resources and templates with
`sonde resources`, and read one with `sonde read app://orders/1042`
([trying it by hand](using.md#trying-it-by-hand)).

Many AI clients use tools much more than resources. If you want an agent to
read some data, a read-only tool is often the more reliable choice.

## Adding your own event sources

An `EventSource` is a named stream of events. Use one for anything you want an
agent to be able to read or wait for, such as network requests, database
queries or state changes:

```cpp
auto *net = new Sonde::EventSource(QStringLiteral("network"),
                                   QStringLiteral("HTTP requests made by the app"));
mcp.addEventSource(net);   // the server takes ownership

// Anywhere, from any thread:
net->emitEvent(Sonde::LogLevel::Warning, QStringLiteral("Request timed out"),
               QStringLiteral("api"), {{"url", url.toString()}, {"ms", 30000}});
```

`emitEvent()` records the event on the calling thread, so it is buffered at
once, even while the main thread is blocked. If you connect to
`eventOccurred` yourself, connect with a context object to receive it on that
object's thread: it is emitted on the thread that called `emitEvent()`. Don't
destroy a source while another thread may still emit on it.

The agent can then call `event_wait` with `sources: ["network"]` and
`minLevel: "warning"`. Set the description before calling `addEventSource`,
because it is copied into the tool descriptions at that point.

## Showing things that aren't QObjects

The tools see QObjects. To show something that isn't one, such as the
parts an item paints, an entity in a system of your own, or a message
decoded from your protocol, give it a **stand-in**: a QObject that Sonde
keeps for it, with its class, name, properties and place on screen (design
[0052](../design/0052-objects-that-arent-qobjects.md)). Every tool then
works on it: `object_tree`, specs, `object_inspect`, `object_set`,
`object_at`, the input tools and screenshots.

Return stand-ins from a children provider, below the object they belong
to:

```cpp
#include <sonde/objecttree.h>
#include <sonde/standin.h>

Sonde::ObjectTree::addChildrenProvider("myapp.label-fields", [](QObject *o) -> std::optional<QObjectList> {
    Label *label = labelFor(o);          // your own lookup; std::nullopt if o isn't a label
    if (!label)
        return std::nullopt;
    QObjectList fields;
    for (const Field &f : label->fields()) {
        Sonde::StandInFacts facts;
        facts.className = "LabelField";
        facts.objectName = f.name;
        facts.properties = [label, id = f.id] { return QVariantMap{{"text", label->text(id)}}; };
        facts.setProperty = [label, id = f.id](const QString &name, const QVariant &v) {
            return name == "text" && label->setText(id, v.toString());
        };
        facts.rect = [label, id = f.id] { return label->rectOf(id); }; // in the label's coordinates
        fields << Sonde::ObjectTree::standIn(o, f.id, facts);
    }
    return fields;
});
```

- `standIn(parent, key, facts)` gives the same stand-in each time while
  the thing lives, so its id stays the same. When your provider stops
  returning it, it goes, and its id is no longer found.
- `properties` is read each time the tree is walked; `setProperty` is
  what `object_set` calls; `rect` places it within its parent, so the
  input tools can click it and `object_at` find it.
- **Only its own properties show** (design
  [0165](../design/0165-a-stand-ins-own-values.md)): `object_inspect` lists
  them as `name = value`, and gives a value's type in JSON's words (`text:
  string, 5 characters`); `state_snapshot` and `state_diff` compare them.
  QObject's, such as `objectName`, aren't shown or written, and the signal
  tools refuse a stand-in: what it stands for has no signals, so wait for a
  value with `state_wait`.
- A stand-in's children are what every provider gives for it, together:
  you can add your own below Sonde's stand-ins for Graphics View items.
- Nothing in it needs RTTI or exceptions.
- **Before what a provider reads goes,** remove it:
  `removeChildrenProvider("myapp.label-fields")`, and likewise
  `removeRootsProvider()` and `removeInspectProvider()`. Giving an `add…`
  function an empty `std::function` removes the provider too (design
  [0102](../design/0102-what-the-non-qt-api-lacks.md)).

**Graphics View items** get stand-ins from Sonde. To name an item class of
yours (without RTTI, Sonde can't know it), register its `type()`:

```cpp
Sonde::nameGraphicsItemType(FlightLabel::Type, "FlightLabel");
```

[examples/graphics-scene](../../examples/graphics-scene/) does both.


## Rows of a view without a model

A view that paints its items from data of its own, with no
`QAbstractItemModel`, can give its rows to `model_read` with a rows provider
(design [0101](../design/0101-item-views-without-a-model.md)). Without one,
`model_read` reads what the view tells screen readers, if anything; a
provider comes first, and can give what accessibility can't, such as several
columns and data that isn't shown. From the widgets example's colour swatches
([examples/widgets/main.cpp](../../examples/widgets/main.cpp)):

```cpp
#include <sonde/itemviews.h>

Sonde::ItemViews::addRowsProvider("swatches", [](QObject *view, int first, int count)
        -> std::optional<Sonde::ItemViews::Rows> {
    if (view->objectName() != QLatin1StringView("swatchStrip"))
        return std::nullopt;                      // not a view this provider knows
    const auto *strip = static_cast<const SwatchStrip *>(view);
    Sonde::ItemViews::Rows rows;
    rows.total = int(strip->swatches().size());
    rows.headers = {"Name", "Colour"};
    for (int i = first; i < rows.total && rows.rows.size() < count; ++i) {
        const auto &s = strip->swatches().at(i);
        rows.rows << Sonde::ItemViews::Row{{s.name, s.colour.name()},
                                           strip->swatchRect(i),   // in the view's coordinates
                                           i == strip->selected(), false, {}};
    }
    return rows;
});
```

- The provider is called on the main thread, with the range `model_read`
  reads, so a view with a million rows makes only those.
- `rect` is in the view's coordinates; Sonde gives it in the window's. Leave
  it empty for a row that isn't shown.
- `data` is a JSON object of anything else worth reading; its fields are
  added to the row.
- A second provider with the same key replaces the first.

## Objects on worker threads

Sonde finds the objects that hang off the main thread's tree: the
application object, the windows, and their children. An object that lives
on a worker thread usually has no parent there, so Sonde doesn't reach it.
Hand such objects to Sonde with a roots provider (design
[0059](../design/0059-objects-on-worker-threads.md)):

```cpp
#include <sonde/objecttree.h>

Sonde::ObjectTree::addRootsProvider("myapp.pipeline", [pipeline] {
    return pipeline->stages(); // a QObjectList, from your own main-thread bookkeeping
});
```

- **It runs on the main thread,** each time the tree is walked, so return
  what exists now. Replace it with an empty provider before what it reads
  goes away.
- **Its name is read on its own thread.** Qt doesn't let another thread
  read an `objectName`, so Sonde asks the object's thread for it the first
  time it sees the object, and follows `objectNameChanged` from then on
  (design [0119](../design/0119-names-of-other-threads-objects.md)). A
  thread that runs no event loop and pumps no port can't answer, so its
  objects are found by class or id, not by name.
- **Sonde reads, writes and calls such an object on its own thread,**
  through that thread's event loop. For a thread with no event loop, see
  the next section.
- **An object may move back to the main thread.** Before it uses an object
  a provider returns, Sonde waits for any move of it that has finished
  (design [0077](../design/0077-objects-that-move-to-the-main-thread.md)),
  so it doesn't read the object while another thread is still handing it
  over.

The [stream-player example](../../examples/stream-player/README.md) hands
Sonde its network sessions and its pipelines' stages this way.

## Threads without an event loop

Some threads never run an event loop: a `QThread` whose `run()` loops on
work of its own, or a plain `std::thread`. Sonde can't post a request to
them, so `<sonde/threadport.h>` offers two ways in (design
[0062](../design/0062-threads-without-an-event-loop.md)). The header has
no Qt types, so code that doesn't use Qt can call it; link `Sonde::Core`.

**A thread that can stop for a moment between pieces of work** makes a
`Sonde::ThreadPort` and calls `pump()` where its state is whole. Sonde's
requests run there, on that thread:

```cpp
#include <sonde/threadport.h>

void DecoderLoop::run()
{
    Sonde::ThreadPort port("s1-video-decode");     // made on this thread; goes with it
    port.setWake([this] { m_queue.poke(); });      // so a waiting thread pumps soon
    port.addObject({ "DecoderLoop", "s1-video-decode.loop",
                     [this] { return Sonde::Values{ { "decoded", m_decoded } }; },
                     [this](const std::string &name, const Sonde::Value &v) {
                         return setFromSonde(name, v); // optional: object_set
                     } });
    for (;;) {
        port.pump();                                 // between packets: the state is whole
        bool poked = false;
        const auto packet = m_queue.take(&poked);    // waits; returns early when poked
        if (poked)
            continue;                                // to pump
        if (!packet)
            break;                                   // stopped
        decode(*packet);
    }
}
```

- **`pump()`** runs what has come in since the last one, then returns. With
  nothing waiting, it is one atomic load.
- **`setWake()`:** a thread that waits for work doesn't pump while it waits.
  Sonde calls the function you give, from another thread, after queuing a
  request; make the thread wake, pump, and wait again.
- **Its objects** appear in the tree under a `Sonde::Thread` named after the
  port, with their values as their properties and nothing of Qt's, such as
  `objectName`. `object_inspect`, `object_set`, `state_snapshot` and
  `state_diff` read and write them inside `pump()`; between pumps the tree
  shows the values of the last one. A snapshot of a thread that doesn't pump
  in time keeps its values as last read, and says so.
- **The write function** returns whether it set the value. To say why not,
  throw a `std::exception`: `object_set` fails with its `what()`, "sight
  couldn't set 'range': it takes a number from 0 to 20". When it returns
  false, `object_set` fails saying only that the port refused it.
- **`settable`** names the values the write function may set, such as
  `{ "darkvision", "range" }`; the rest are read-only (design 0187).
  `object_inspect` marks them "(read-only)", with `writable: false` in its
  data, and `object_set` refuses them without calling the write function,
  naming those that can be set. Left empty, the write function may set any
  value; an object without one has every value read-only.
- **A QObject that lives on that thread** is reached through the port too:
  `object_inspect`, `object_set`, `object_invoke` and `signal_watch` queue
  their work to it.
- **If the thread doesn't pump** within `guiResponseTimeout` (5 s), the call
  fails and says so, and its request is dropped: a later `pump()` doesn't run
  it, so a retried `object_set` or method call happens once. If the thread
  was still running an earlier request, such as a slow method, the call
  names it. If the thread ends first, the call fails with "The thread has
  ended".
- **A request that has started may take its time,** as a slow method may:
  the call waits for it, with a progress notification every 5 s for a
  client that asked for progress. After `blockedCallTimeout` (30 s), Sonde
  answers the call: an error saying the request is still running and goes
  on, so not to repeat it. Its result is then dropped; what it does still
  happens (design
  [0174](../design/0174-a-port-request-that-takes-its-time.md)).

**A thread that must never wait,** such as an audio callback, publishes a
`Sonde::Snapshot` instead:

```cpp
Sonde::Snapshot state("s1-audio-device", "AudioDevice");
// in its loop:
state.publish({ { "tickMs", tickMs }, { "underruns", underruns } });
```

`publish()` never waits: if Sonde is reading the last values at that
moment, these are dropped, and the next ones get through. Sonde shows the
values, read-only, with `updatedMsAgo`; one that keeps growing means the
thread stopped publishing. In a real-time thread, publish numbers: a
string allocates.

A `Sonde::Value` holds nothing, a `bool`, an integer, a `double` or a
string. It is made from any integer type, `size_t` and `uint64_t` among
them; an unsigned value above the largest `int64_t` becomes its decimal
text. It may also hold a list, made from a `std::vector<Sonde::Value>`, or a record,
made from `Sonde::Values`, which the tools show as a JSON array or object
(design [0192](../design/0192-what-a-ports-values-and-methods-can-say.md)):

```cpp
return Sonde::Values{ { "ambient", Sonde::Values{ { "r", 0.2 }, { "g", 0.2 }, { "b", 0.3 } } },
                      { "pads", std::vector<Sonde::Value>{ "pad 1", "pad 2" } } };
```

`variant()` holds nothing for those, so code that visits each of its alternatives still
builds; `isList()` and `list()`, `isRecord()` and `record()` read them. `object_set`
passes one to `write()` only for a value that was one when last read, so a colour is set
whole, in one write, and an application that uses none never sees one. The stream-player example's decoders pump a port, and its audio
device publishes a snapshot with its real tick period.

### Removing, tables and methods

A port's objects can come and go, have a table of rows, and have methods
(design [0102](../design/0102-what-the-non-qt-api-lacks.md)):

```cpp
Sonde::PortObject table{ "ClientTable", "clients",
                         [this] { return Sonde::Values{ { "count", m_clients.size() } }; } };
table.rows = [this](int first, int count) -> std::optional<Sonde::PortRows> {
    Sonde::PortRows rows{ int(m_clients.size()), { "Peer", "Commands" }, { } };
    for (int i = first; i < rows.total && i < first + count; ++i)
        rows.rows.push_back({ { m_clients[i].peer, std::to_string(m_clients[i].commands) } });
    return rows;
};
table.methods = { { "drop", { "peer" }, [this](const Sonde::Values &args) {
    return drop(args.at("peer"));   // throw a std::exception to fail the call
} } };
const Sonde::PortObjectId id = port.addObject(std::move(table));
// ...
port.removeObject(id);   // once it returns, Sonde calls none of its functions
```

- **`removeObject(id)`**, on the port's thread as `addObject()` is, removes
  it: its stand-in goes at the next walk of the tree, and a request already
  queued for it fails, saying it was removed. An id names one object only: a later one never
  reuses it.
- **`rows`** is what `model_read` reads, on the thread, at its next pump,
  with the paging, `find` and `columns` it gives a view. Each `PortRow` has
  its cells, whether it is `selected` or `current`, and `data`: values
  added to the row, such as an id. In a process with no Qt user interface
  `model_read` appears once a port object has rows. A row gives as many cells as there are
  headers: `model_read` says when one gives more or fewer, such as "1 of the 2 rows read has
  3 cell(s) for 2 headers.", because the extra column has an empty header.
- **`methods`** are what `object_invoke` calls, with the arguments in
  order or by the names in `arguments`, on the thread; `object_inspect` lists them, one
  a line, with their arguments' names. A method returns a
  `Value`, or an empty one for nothing. One that gives more than one value, such as a
  point's x and y, or a result and a reason, sets `callForValues` instead of `call`, and
  returns `Values`, which
  `object_invoke` shows as it shows a Qt method's `QVariantMap` (design 0160). Throw for a
  call that couldn't run; return values for an answer, such as "not dropped, because":

  ```cpp
  Sonde::PortMethod drop{ "drop", { "peer" } };
  drop.callForValues = [this](const Sonde::Values &args) -> Sonde::Values {
      if (!close(args.at("peer")))
          return { { "dropped", false }, { "why", "no client is connected from there" } };
      return { { "dropped", true } };
  };
  ```
- **Methods of one name are overloads,** chosen as a Qt method's are: the one whose
  argument names are exactly those given, or, in order, the one with as many. An argument
  that may be left out is an overload without it, as moc makes one for each default
  argument of a Qt method (design 0177):

  ```cpp
  { "clear", { }, clearAll },                          // object_invoke clear
  { "clear", { "chunks_x", "chunks_y" }, clearSized },  // ... with both
  ```

  Two of one name with the same arguments can't be told apart: `addObject()` warns, and
  `object_invoke` refuses them. Two with the same count and other names are called by
  name only.
- **`kinds`** say what a method's arguments take, by name: `PortKind::whole()`,
  `number()`, `text()`, `flag()`, `oneOf({...})`, `list()` or `record()`, each with an
  optional description. `object_inspect` shows them in the signature, and Sonde checks
  them before the call: a call that doesn't fit is refused, naming the argument, without
  calling the method. A whole number given as `3.0` arrives as 3, and a number as a
  `double`. An argument without a kind takes a bool, a number, a string or nothing, as
  before; only one of kind `list` or `record` is given one (design 0192):

  ```cpp
  spawn.kinds = { { "x", Sonde::PortKind::number() },
                  { "radius", Sonde::PortKind::whole("in cells") },
                  { "material", Sonde::PortKind::oneOf({ "sand", "water" }) } };
  ```

  ```text
  spawn_circle(x: number, radius: whole, material: "sand" | "water") (radius: in cells)
  ```
- **`callForRows`,** instead of `call`, answers with rows, which `object_invoke` shows as
  `model_read` shows a table, up to 50 of them: the files of the folder it is given, or
  the busiest clients, with no state on the object for another caller to change.
- **`readOnly`** says a method changes nothing: `object_inspect` adds "(reads only)" after
  its signature. It is the application's word, as MCP's `readOnlyHint` is a server's:
  Sonde doesn't check it.
- **`description`,** on a `PortObject` and on a `PortMethod`, is one line saying what it is
  for: what an object's values hold, what a method does and returns. `object_inspect` shows
  an object's after its header, and a method's after its signature, so an agent knows what
  to read before it writes a probe of its own (design
  [0181](../design/0181-what-an-object-is-for.md)). The plain-server example's:

  ```cpp
  clients.description = "The connected clients, a row each: read with model_read.";
  dropMethod.description = "Closes the client from peer, its Peer column; says why not if "
                           "it couldn't.";
  ```

  ```text
  @0xaa4d68460 ClientTable#clients
  inherits: ClientTable
  stands below: @0xaa4d681c0 Sonde::Thread#server-loop
  children: 0
  description: The connected clients, a row each: read with model_read.
  methods (object_invoke):
    drop(peer: text): Closes the client from peer, its Peer column; says why not if it couldn't.
    busiest(count: whole) (reads only): The count clients that sent the most commands, busiest first.
  rows: a table, read with model_read

  properties:
    count = 1 (read-only)
    peers = ["127.0.0.1:58556"] (read-only)
  ```

  As data, `object_inspect` gives the object's as `description`.
- **What the functions throw** fails that one request, and says what:
  `read`, `write`, `rows` and the methods alike. It doesn't reach the
  thread's loop. Sonde built without exceptions (`-fno-exceptions`) can't
  catch: there, a function must not throw.
- **Optional members** have default initializers, so `{ class, name, read }`
  leaves the rest out, without `-Wmissing-field-initializers`.

### Designing what a port shows

The sections above say how a port works. This one says how to choose what it shows, so
that an agent finds the right object on its first try. Each rule comes from a real
interface, a game engine's, designed by an agent reading this guide
([the case study](../research/mote-port-interface-2027-01.md)). The same rules hold for a
QObject's properties and `Q_INVOKABLE` methods shown to an agent.

- **An object is a thing the agent would name:** the camera, the bodies, the saves. A
  thing's verbs go on its object. Verbs on one of its items go on the object whose rows
  list them, and take the item's id, as `drop(peer)` is on `clients` above. In the game,
  one object, `world_debug`, grew 18 methods, among them `push_body(id, ...)`, while
  `pixel_bodies`, which lists the bodies, had none. Its agents needed a table in a skill
  to find them.
- **Use the application's own names,** as its API or scripts use them. Leave out words
  that say where the code came from, such as `_debug` or `_stats`: the game's scripts
  called `world.move_body` what Sonde showed as `world_debug.move_body`.
- **Give each fact once.** A value in two objects, or a list of what Sonde already lists,
  drifts. The game's `renderer.passes` named its screenshot surfaces by hand, which
  `window_list` already lists, and left out the newest.
- **A method that makes something answers its id,** the id its rows show, so the next call
  can use it: `spawn_box(...)` answers `42`, and `pixel_bodies` has a row with id `42`. A
  method with nothing to say answers nothing (an empty `Value`), not `true`.
- **Several values are a record:** a value that is a record, such as a colour, or a method
  that returns one with `callForValues`, a point's `x` and `y` as much as a result and a
  reason. Don't pack them into a string for the agent to parse, or split a colour into
  `_r`, `_g` and `_b`, which are set one at a time:

  ```cpp
  // Not: return Sonde::Value(std::to_string(vx) + " " + std::to_string(vy));
  wind.callForValues = [&](const Sonde::Values &a) -> Sonde::Values {
      const auto [vx, vy] = world.windAt(number(a, "x"), number(a, "y"));
      return { { "vx", vx }, { "vy", vy } };
  };
  ```
- **A short list is a list; a list of things to act on is rows, and a second list is a
  second object.** A value may be a list, such as the pads plugged in. Items an agent
  reads one by one, or acts on by id, are rows. An object has one table: the game's sound
  buses became values named `music.gain` and `sfx.peak`, beside the rows of the sounds
  playing; an object of their own, `sound_buses`, would have given them rows. Rows that
  depend on an argument, such as the files of one folder, come from a method with
  `callForRows`, not from a value the agent sets first.
- **Give arguments kinds, and a refusal names the argument and what it takes.** `kinds`
  let Sonde refuse `radius: 2.5` or `material: "snad"` before the call, and show the agent
  what each takes. What a kind can't say, the method checks: `"ticks" must be from 1 to
  216000`.
- **Mark the methods that only read** with `readOnly`, so that an agent that means only to
  look can tell `material_at` from `spawn_circle` without reading every description.
- **Say which values can be set with `settable`, not in the description,** and throw the
  reason a write is refused, as a method does. Sonde checks the list on every write, so it
  stays true; nothing checks a description. The game's `sight` said "all but following can
  be set", while its write function took four of its nine values, and refused the rest
  with a bare `false`:

  ```cpp
  sight.settable = { "darkvision", "range", "wall_clarity", "outside" };
  sight.write = [&](const std::string &name, const Sonde::Value &v) {
      if (name == "range" && !inRange(v, 0, 20))
          throw std::invalid_argument("it takes a number from 0 to 20");
      return setSight(name, v);
  };
  ```
- **Keep a method within `blockedCallTimeout`** (30 s). Bound the work an argument can ask
  for, in the slowest build an agent uses. If the method's effect lands later, such as at
  the end of the frame, its description says so.
- **In a loop with a clock, let the agent hold time:** a value that pauses the loop, and a
  method that runs a number of steps and answers where it got to. The agent can then reach
  the same state twice, and take a screenshot at a known step:

  ```cpp
  sim.methods.push_back({ .name = "step",
                          .arguments = { "ticks" },
                          .call = [&](const Sonde::Values &a) {
                              const int ticks = wholeNumber(a, "ticks", 1, 3600);
                              loop.paused = true;
                              for (int i = 0; i < ticks; ++i)
                                  loop.tick();
                              return Sonde::Value(loop.tickCount());
                          },
                          .description = "pauses, and runs that many ticks; gives the tick" });
  ```

## Using Sonde's helpers, and toolkits of your own

Your own tools can use what the built-in ones use: finding objects by spec,
converting values, and locating and grabbing what is on screen. And a UI
toolkit Sonde doesn't know, such as a canvas that draws its own items, can
tell the built-in tools about itself.

### Results that are a value or an error

Functions that can fail return a `Sonde::Expected<T>` (`<sonde/expected.h>`),
which holds either a value or a `Sonde::Error`, like C++23's
`std::expected` (design [0031](../design/0031-public-api-for-1-0.md)).
It needs neither exceptions nor RTTI. Check it, then use the value; its
error's `message` is a sentence you can pass on to the agent:

```cpp
#include <sonde/objecttree.h>

mcp.addTool(def, [](const QJsonObject &args) {
    const Sonde::Expected<QObject *> target =
            Sonde::ObjectTree::find(args.value(QStringLiteral("object")).toString());
    if (!target)
        return Sonde::ToolResult::error(target.error().message);
    return Sonde::ToolResult::text(Sonde::ObjectTree::describe(*target));
});
```

Return `Sonde::failure("...")` from a function of your own to give an error,
and `value_or()` for a fallback. Asking `value()` of an error stops the
program: it is a bug in the caller, not a condition to handle.

### Helpers for your own tools

- **`<sonde/objecttree.h>`:** `ObjectTree::find(spec)` takes the same specs
  the agent uses (an id, a name, a class, `[prop=value]`, paths), and never
  returns a stale pointer. `describe()` and `describeBrief()` give the
  one-line descriptions the tools use, and `idFor()` an object's id.
  `variantToJson()` and `jsonToVariant()` convert values as `object_inspect`
  and `object_set` do.
- **`<sonde/guiintegration.h>`** (Sonde::Gui): `Gui::findWindow(spec)`,
  `Gui::visibleWindows()`, `Gui::grabWindow()` (the application renders
  the window itself), `Gui::objectGeometry()` (which window shows an object,
  and where), `Gui::objectAt()`, `Gui::modelFor()`, `Gui::cellGeometry()` and
  `Gui::focusChain()`. They ask every registered toolkit integration, so they
  work on widgets, Qt Quick items and stand-ins alike.
- **`<sonde/types.h>`** has the value types the API shares: `ToolDefinition`,
  `ToolResult`, `ToolCall`, `ResourceDefinition` and `Event`.

Call them on the GUI thread, as Sonde calls your tool handlers. Called from
another thread, a helper says so with `qCritical()`, naming the function,
and asserts in a debug build: the caller would race with the GUI. The same
goes for the server: add tools, resources and event sources on the thread
it lives in.

### Teaching the tools a toolkit of your own

The built-in tools learn about Qt Widgets and Qt Quick through a
`GuiIntegration` each, registered by `installWidgetsIntegration()` and
`installQuickIntegration()`. A toolkit of your own registers one too. Every
hook has a default that returns `notHandled()`, so you implement only what
you know about:

```cpp
#include <sonde/guiintegration.h>

class CanvasIntegration : public Sonde::GuiIntegration
{
public:
    QString name() const override { return QStringLiteral("myapp.canvas"); }

    // Where a canvas item is: its canvas's window, and its rectangle there.
    Sonde::Expected<Sonde::ScreenRect> objectGeometry(QObject *object) override
    {
        auto *item = qobject_cast<CanvasItem *>(object);
        if (!item)
            return Sonde::notHandled();       // not ours: ask the next integration
        if (!item->isShown())
            return Sonde::failure(QStringLiteral("The item is not shown."));
        return Sonde::ScreenRect{ item->canvas()->window(), item->rectInWindow() };
    }
};

Sonde::Gui::registerIntegration(std::make_unique<CanvasIntegration>());
```

Integrations are asked in the order they were registered, until one
answers. A hook returns `notHandled()` for an object that isn't its own, so
the next one is asked, and `failure()` for one that is but can't be answered
for, which ends the search with that message. The hooks:

| Hook | What it tells the tools |
|------|-------------------------|
| `grabWindow`, `objectForWindow` | how to render a window; which object stands for it in the tree |
| `children` | an object's visual children, where they differ from `QObject::children()` |
| `objectGeometry`, `objectAt`, `objectsAt` | where an object is; what is at a point (`object_at`, the input tools) |
| `model`, `cellGeometry`, `isExpanded`, `headerGeometry` | the item model a view shows, and where its cells and header sections are (`model_read`, `model_locate`) |
| `layoutInfo`, `overflowFacts`, `openPopups` | `layout_explain` and `layout_overflow` |
| `movingViews` | views still scrolling, which the input tools wait for |
| `focusBelow`, `hoverAt` | where focus really is below an object; what reacts to hover at a point ([where is focus?](tools.md#where-is-focus)) |
| `hoverBlocker` | what stops hover reaching a point, such as an item or widget that has grabbed the mouse ([where is focus?](tools.md#where-is-focus)) |
| `embeddedWindow` | a window whose scene an object draws, such as a `QQuickWidget`'s, and where: hit-testing goes on inside it |
| `createHandoverPanel` | the panel for taking turns with the user ([app_handover](tools.md#taking-turns-with-the-user)) |
| `appInfo` | fields of your own in `app_info`'s reply |

When something of your toolkit isn't shown though its `visible` property
says it is, say why with a hidden provider, and `object_tree` treats it as
hidden, naming the reason in its note, as Sonde::Quick does for the
delegates a view let go
([rows a view let go](tools.md#rows-a-view-let-go)):

```cpp
Sonde::ObjectTree::addHiddenProvider("myapp.canvas", [](const QObject *o) {
    const auto *item = qobject_cast<const CanvasItem *>(o);
    return item && item->isCollapsed() ? QStringLiteral("collapsed") : QString();
});
```

`ObjectTree::hiddenReason()` gives the reason the tools see: "hidden" for a
false `visible`, else the first provider's.

New hooks are added in minor releases, with a default, so an integration
written for an older 1.x builds with a newer one
([Stability](reference.md#stability)). For things your toolkit draws that
aren't QObjects at all, give them [stand-ins](#showing-things-that-arent-qobjects)
as well.
