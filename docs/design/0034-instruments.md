# 0034: Instruments that come with Sonde

| | |
|---|---|
| **Status** | Implemented (released in 1.1.0) |
| **Implemented in** | "Add Sonde's instruments, as design 0034 decided" (2026-12-02) |
| **Created** | 2026-12-02 |
| **Updated** | 2026-12-13 |
| **Updates** | [0023](0023-qml-template-library.md) (libraries compiled in, and settings for templates) |
| **Related** | [0011](0011-qml-windows.md) (`ui_open`), [0027](0027-tool-names-and-token-cost.md) (what the tool list costs), [0031](0031-public-api-for-1-0.md) (what 1.x promises) |

## Summary

`ui_open` lets an agent write a window of its own, in QML, bound to the
application's objects, and [0023](0023-qml-template-library.md) lets it keep
such windows in a library. But every project starts with an empty library,
and agents write the same few windows again and again: a chart of a value
over time, a log of events, a table of values that change. This document
proposes a small set of such windows, *instruments*, that come with Sonde:
tested, the same in every project, and opened with one call.

It also proposes what they need that templates lack today: settings
(`params`, such as which properties to plot), and a way to reach the objects
a window was given by name. And it opens the same mechanism to the
application, which can compile in a library of its own, and to value
visualisers, which draw a value of a given type, such as a colour or a
team's own waypoint type, wherever an instrument shows one.

## Motivation

- **Agents rewrite the same windows.** The packet-lag walkthrough's chart of
  packet ages, a filtered log, a live view of a model: each is written from
  nothing, in several rounds, at a cost in output tokens, and comes out
  slightly different each time. 0023 keeps them per project or per user,
  but a new project has none.
- **A tested window is worth more than a written one.** A chart that an
  agent wrote may scale its axis wrongly or drop points, and the agent then
  reasons from a wrong picture. One that Sonde ships and CI tests doesn't.
- **A starting point.** An agent that needs something more specific can read
  an instrument's source (`ui_template_list`), copy it into the project
  library under another name, and change it.

A spike (2026-12-02) drew a live property of the widgets demo as a strip
chart in about 60 lines of QML, with a `Canvas` and a `Timer`: no Qt Charts,
and nothing beyond what `ui_open` windows already have.

Goals:
- four instruments that cover what agents write most;
- each opened with one `ui_open {"template": ...}` call, configured by
  arguments, not by editing QML;
- available wherever `ui_open` is, with nothing to install or trust;
- tested in CI on every platform.

Non-goals:
- a charting library, or a dashboard framework;
- instruments that need modules beyond Qt Quick and Qt Quick Controls (Qt
  Charts, Qt Graphs);
- replacing the tools: an instrument is for watching something live, which a
  tool call can't do; a tool call stays the way to *check* a value.

## Design

### The instruments

| Name | Shows | Objects | Settings |
|------|-------|---------|----------|
| `strip-chart` | Values over time, as lines on a scrolling chart, with the current values above it | Any, named by the settings | `series`: `["target.value"]` (`object.path` each, such as `target.geometry.width`); `seconds`: 10; `intervalMs`: 100 |
| `timeline` | Sonde's events on one lane per source (and per category for the log), starting with the recent past; the message of the one under the pointer | None | `sources`: all; `minLevel`: `"debug"`; `seconds`: 30 |
| `inspector` | Every property of one object, grouped by the class that declares it, or the properties `properties` names; a change flashes the row, with a count and the time of the last change; values drawn by type | `target`, and any `properties` names | `properties`: all of `target`'s; `intervalMs`: 100 |
| `model-table` | A model as a live table: rows, columns, and chosen roles, values drawn by type | `model`: a model, or a view whose model it is | `roles`: `["display"]`; `maxRows`: 1000 |

The `timeline` follows events through the `sonde` object every window
already has, and starts by filling itself with the last `seconds` from the
event buffer (`sonde.recentEvents()`, below), so it is useful opened after
the fact. Signals reach it once an agent watches them (`signal_watch`), and
stalls (with their stack samples, [0016](0016-main-thread-stack-samples.md))
show as bars as long as the stall.

`strip-chart` and `inspector` poll, rather than connect to notify signals,
so that properties without one work too, and a property that changes a
thousand times a second costs one read per interval.

They draw with Qt Quick's `Canvas` and use Qt Quick Controls' Fusion style,
which looks the same on every platform. They follow the application's
palette, so they are readable in dark and light themes.

### Drawing a value by its type

The `inspector` and the `model-table` draw each value with a **value
visualiser**: a component named after the value's type, in a `values/`
folder of a library's components, such as `components/values/QColor.qml`.
For each type, the libraries are searched in their usual order (project,
user, the application's, `sonde`), and a value with no visualiser is shown
as text, formatted as `object_inspect` formats it.

- **Sonde's own,** in the `sonde` library: a swatch for `QColor`, a small
  drawn box for `QRect`, `QRectF` and `QSizeF`, a tick for `bool`, and a
  small image with its size for `QImage`.
- **An application's types,** such as a waypoint or a flight level, get
  theirs in the application's compiled-in library, so every inspector in
  every application that registers it uses them. A project can override one
  in `.sonde/qml/components/values/`, under trust like any file there.
- **The contract,** which 1.x keeps: the component gets
  `required property var value`, `required property string typeName`, and
  `property var previous` (the value before the last change), and is given
  its row's size. A value that is a `Q_GADGET` arrives with its properties
  readable (`value.altitude`); any other type arrives as its text.

### What `sonde` gives a window

Each window's own `sonde` object (see below) has:

| Member | What |
|--------|------|
| `event(e)` (signal) | Each event as it is emitted, as today |
| `recentEvents(seconds)` | The events of the last `seconds` from the buffer, oldest first |
| `params` | The window's settings |
| `objects` | The window's objects, by name |
| `describe(object)` | Its class chain, and each property's name, type, declaring class and whether it can change |
| `read(object, names)` | The values of those properties, and each as text, formatted as `object_inspect` does |

`describe` and `read` are C++, since QML can't list an object's properties
by class or by type, and one call per interval is cheaper than reading each
property from JavaScript.

### Where they live: Sonde's own library

The instruments are compiled into `Sonde::Quick` as Qt resources, and form a
library of their own, **`sonde`**, beside the project and user libraries:

- `ui_template_list` lists them, marked as Sonde's, with their settings, and
  with `name` returns their source, like any template.
- `ui_open {"template": "strip-chart"}` opens one.
- **They need no trust.** Trust (0023) protects against QML that arrived
  with a clone or a pull, or that an agent saved in another project. These
  are part of the library the application links, no more and no less
  trusted than the rest of Sonde's code.
- **They can't be changed in place,** being resources. `ui_template_save` and
  `ui_template_delete` refuse their names in the `sonde` library; an agent
  saves a changed copy in the project or user library under another name.
- **A project or user template of the same name hides one,** as a project
  template hides a user template today. The list says so.

### The application's own libraries

The same mechanism is open to the application: it can compile its own
templates in and register them as a library.

```cpp
// The files are added to the target with qt_add_resources(), under /orion/instruments.
Sonde::addTemplateLibrary(QStringLiteral("orion"), QStringLiteral(":/orion/instruments"));
```

This is for instruments a team keeps stable and shares between its
applications, such as a track display for a flight simulator. It isn't the
project library under another name:

| | The project library (`.sonde/qml/`) | A compiled-in library |
|---|---|---|
| For | Windows that change with the work; agents save them | Curated instruments, kept stable, shared by several applications |
| Trust | Checked by content (0023): files arrive with a pull | None: built into the application, like its code |
| Found | Where the application finds its checkout | Everywhere the debug build runs: an installed package, a container |
| Changed by | `ui_template_save` | Rebuilding |

- **Only resource paths.** A directory on disk would skip trust, so a path
  that isn't a resource is refused with `qCritical()`, as is a name that is
  taken or reserved (`project`, `user`, `sonde`) or not a template name.
- **Read-only,** like `sonde`; `ui_template_list` names each template's
  library.
- **Precedence:** the project library, the user library, the application's
  libraries in the order they were added, then `sonde`. The nearer library
  wins, and the list shows what it hides.
- **Components:** `import "components"` in a registered library finds its
  own `components/`.
- **Trust** is the C++ argument: QML compiled into the application gets the
  scrutiny its code gets, no more and no less. A team that compiles QML from
  a pull trusted it when it built it, as it trusted the pull's C++.

The `sonde` library is the first library registered this way, by Sonde
itself.

### Settings: `params`

Templates get settings, declared in their header next to their objects:

```qml
// sonde-template
// description: Properties over time, as a scrolling line chart.
// param: series = ["target.value"]  object.property for each line
// param: seconds = 10               how much history to show
// param: intervalMs = 100           how often to read the properties
```

- **`param: <name> = <JSON> <description>`** declares a setting, its default
  and what it is for. The end of the JSON value is found by scanning it
  (strings and brackets), so the description needs no separator, and a
  string holding `//` or `#` can't confuse it. The setting's type is the
  default's JSON type.
- **`ui_open`** gets an argument, `params`: a JSON object whose keys replace
  the defaults. A key the header doesn't declare, or a value of another type,
  is an error that lists the settings there are. A window opened from `qml`
  text, which has no header, gets `params` as given, unchecked.
- **`ui_template_list`** shows each template's settings, with their defaults
  and descriptions.

Any template can declare settings, not only the instruments: a project
template can now be configured too.

### In QML: `sonde.params` and `sonde.objects`

`series: ["temperature.value", "pressure.value"]` names objects that the
call passes (`objects: {"temperature": "...", "pressure": "..."}`). A
template can't look up a context property by a name it only learns at run
time, so a window needs a map of its objects too.

Both go on the `sonde` object every window already has, rather than on new
context properties: `params` or `objects` as context properties would
reserve two names that a template may already use for an object, which 1.x
mustn't break, and `sonde` is reserved already.

- **`sonde.params`:** the defaults, with the call's values applied.
- **`sonde.objects`:** a map from each name the window was given to its
  object (`null` for an optional one not found). The named context
  properties stay.
- **Each window gets its own `sonde` object,** where today one is shared by
  all: its events are the same, its settings and objects its own.

`ui_open`'s schema grows by about 100 bytes, within the tool list's budget
([0027](0027-tool-names-and-token-cost.md)); the implementation measures it.

### What 1.x promises

From the release that adds them, the parts that code and calls depend on
are promised like the tools ([Stability](../guide/reference.md#stability)):
renamed or removed only in 2.0, while new ones may be added.

- **The instruments' names,** their objects, and their settings' names and
  types: what agents' calls and saved scripts use.
- **The value visualiser contract:** the `values/<Type>.qml` naming, and
  `value`, `typeName` and `previous`. Teams write these for their own types.
- **What `sonde` gives a window:** `event`, `recentEvents`, `params`,
  `objects`, `describe` and `read`, which every template written against
  them depends on.
- **The header syntax** (`param:`), and `addTemplateLibrary()`, which the
  C++ promise covers anyway.

Not promised:
- **How they look:** layout, colours, the flash, fonts.
- **Defaults,** such as 10 seconds of history; the changelog says when one
  changes, and a call that depends on a value passes it.
- **The text `read()` gives** for a value, which follows `object_inspect`,
  whose wording isn't promised either.

If a name turns out wrong, the 1.x way applies: add the better one, and
deprecate the old one until 2.0.

### Tests

A test opens each instrument against a fixture with known values, changes
the values, and checks the result through the window's own objects: the
`strip-chart`'s points, the `inspector`'s change counts, the `timeline`'s lanes,
the `model-table`'s row count. A screenshot of each is compared only for
being non-empty, since rendering differs by platform. CI runs them on every
platform.

## Alternatives considered

- **Registering a directory on disk** as an application library: simpler
  for development, but it would skip trust. `SONDE_QML_LIBRARY` already
  points the project library somewhere else, with trust.
- **Copying them into the user library** with a command (`sonde
  instruments install`), trusted as they are copied. It needs a step in
  every setup, and every Sonde upgrade would leave old copies behind,
  diverging silently.
- **A picker in each window,** instead of settings: a combo box of the
  target's properties. Good for a person, but an agent configures by
  arguments, and a picker costs it several clicks. An instrument may still
  offer one for its user.
- **Qt Charts or Qt Graphs.** Better charts, but another module to install,
  under a different licence in some Qt versions, for a few lines on a
  canvas.
- **Marking them "preview" for one release,** and promising them only from
  the next: room to fix mistakes after real use, but a new kind of promise
  in the Stability section, for a small surface where the usual 1.x way
  (add the better name, deprecate the old) works.
- **More instruments:** a frame-time graph for Qt Quick windows (Quick
  only, and it measures something nothing else in Sonde does: a design of
  its own when someone needs it), a signal monitor (the `timeline` covers it
  once signals are watched), a scene or object-tree view (the tools do it
  better, by text). Each costs tests and a stability promise. Start with
  four, and add what agents keep writing.
- **A `watch` table of chosen properties beside an `inspector`:** the
  `inspector` with `properties` is that table, so one instrument does both.

## Implementation notes

On the branch `design-0034`:

- **More members on `sonde`** than the design's table: `describeValue(value)`
  (what `read()` gives for one value, for a model's cells), `model(object)`
  (a view's model, through `Gui::modelFor()`) and `visualiser(typeName)`
  (the lookup, so a template can draw values the same way). They fall under
  the same 1.x promise.
- **`model-table` has no `maxRows`:** `TableView` only creates the cells it
  shows, so a large model costs nothing more.
- **Saving a value visualiser:** `ui_template_save` takes a component named
  `values/<Type>`, so an agent can write one for an application type, and it
  is trusted on saving like any component. The type part may start with a
  lower-case letter (`values/bool`).
- **Finding a visualiser asks the trust store without recording:** an
  untrusted file is passed over for the next library's, rather than
  refusing the window that asked.
- **Each window's `sonde`** is a `QmlWindowApi`, a child of the window's
  context, which forwards the shared bridge's events.
- **Packaging:** in a static build, `qt_add_resources()` makes the
  resources targets of their own, which the package installs with the
  libraries (`SONDE_RESOURCE_TARGETS`).
- **Token budget:** `ui_open` grew by `params`, and its description was
  tightened to stay within 1,700 bytes; the list stays within 29,000.
- **Found by the tests:** `ListModel.get()` returns a live object, so the
  `inspector` reads a row's count before changing it; and a `Canvas`
  function named `x` hides the item's own `x`.

## Decisions

Discussed with the maintainer on 2026-12-02, one at a time:

1. **Where they live:** compiled into `Sonde::Quick` as the `sonde` library,
   needing no trust, read-only; and an API for the application to register
   compiled-in libraries of its own, for a team's curated instruments.
2. **Settings and objects:** settings declared in the header, `params` on
   `ui_open`, and both on each window's own `sonde` object
   (`sonde.params`, `sonde.objects`), not as new context properties.
3. **Which instruments:** `strip-chart`; `timeline`, starting with the
   recent past; `inspector`, every property of one object flashing on
   change, in place of a `watch` table of chosen properties; `model-table`.
   The `inspector` and `model-table` draw values with visualisers found by
   type name, so a team can add them for its own types.
4. **What 1.x promises:** names, objects, settings, the visualiser contract
   and the `sonde` members, from the release that adds them; not their
   look, their defaults, or `read()`'s text.

## References

- [0011](0011-qml-windows.md): `ui_open`, and the `sonde` object in each
  window.
- [0023](0023-qml-template-library.md): the template libraries, headers and
  trust.
- [0016](0016-main-thread-stack-samples.md): the stack samples a `timeline`
  can show with each stall.
