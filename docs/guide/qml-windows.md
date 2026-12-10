# QML windows and instruments

An agent can open windows of its own inside the application, written in QML
and bound to live objects: a chart, a probe, a draft of a new screen. This
page covers writing them, saving them as templates, trusting saved ones, and
the instruments that come with Sonde. They need `Sonde::Quick`.

## Windows the agent writes in QML

`ui_open` lets the agent open a window of its own inside your
application, to show what is going on: a live counter, a log of signals as
they fire, a plot of a value over time, next to the real UI. The agent writes
the QML and passes in your objects by spec:

```json
{
  "qml": "import QtQuick\nWindow { width: 260; height: 80\n  Text { text: 'Queue: ' + queue.pending + ' pending' } }",
  "objects": { "queue": "JobQueue#main" },
  "title": "Queue"
}
```

- Each name in `objects` becomes a context property, so the QML can bind to
  the object's properties, react to its signals with `Connections`, or show
  its model in a `ListView`.
- **Bindings only update for properties with a NOTIFY signal.** Many widget
  properties have none (`QLabel::text`, `QAbstractButton::text`), so a
  binding to them shows the first value and stops there; QML prints
  "depends on non-bindable properties". Read such properties from a `Timer`
  instead: `Timer { interval: 200; running: true; repeat: true; onTriggered: t.text = label.text }`.
  Your own classes' `Q_PROPERTY`s with `NOTIFY` work directly.
- Every window also gets an object named `sonde` (see the table below):
  `Connections { target: sonde; function onEvent(e) {...} }`
  receives every Sonde event as it happens, as `{source, level, category,
  message, data}`. That includes the Qt log and [signal watches](tools.md#did-the-signal-fire).
  Event sources added after the window opened are picked up within a second.
- The window is an ordinary top-level window: `window_screenshot`, `object_tree`
  and the input tools work on it, and `window_list` marks it with
  `"createdBy": "ui_open"`. It is never the default target of the other
  tools.
- It doesn't take focus (pass `acceptFocus: true` for interactive controls),
  and it has your application's window as its transient parent, so it stays
  above it and never keeps the application running on its own.
- When the user closes it, Sonde forgets it, unless its QML refused the close
  (`onClosing: (close) => close.accepted = false`).
- QML errors come back with line and column, and warnings while creating it
  are reported too. `replace` with a window id swaps in new QML, keeping the
  old window if the new QML doesn't compile.
- The QML runs in an engine of Sonde's own, not your application's, so it
  doesn't see your engine's context properties. Your QML modules can still
  be imported. At most 16 windows are open at once.
- An object that is destroyed turns into `null` in the QML, so write
  `label ? label.text : ''` where that can happen.

**What each window's `sonde` object gives**, for any window, an instrument
or your own:

| Member | What |
|--------|------|
| `onEvent(e)` | Each event as it happens |
| `recentEvents(seconds)` | The events of the last `seconds` in the buffer, oldest first |
| `params` | The window's settings |
| `objects` | The objects it was given, by name (null for an optional one not found) |
| `describe(object)` | Its class chain, the most derived first, and each class's own properties: name, type, whether writable and whether it notifies |
| `read(object, names)` | Those properties' values, each as `{value, text, typeName}` |
| `describeValue(value)` | One value as `{value, text, typeName}` |
| `model(object)` | The model of a view, or the object if it is a model |
| `visualiser(typeName)` | The value visualiser for a type, or an empty URL |

[The packet-lag walkthrough](../examples/packet-lag.md) shows it in use:
the agent plots the age of every network packet as the application handles
it, which shows a timing bug at a glance. In [the widgets-to-QML
walkthrough](../examples/widgets-to-qml.md) the agent writes a Qt Quick
version of a widgets window, bound to the same objects, and saves it as a
template.

## Saved windows: templates

A window worth keeping can be saved under a name and opened again later, in
another session, with `ui_open {"template": "frame-times"}`. Ask the agent
for "a reusable window that shows ..." and it saves one with
`ui_template_save`; `ui_template_list` lists what there is.

| Library | Where | For |
|---------|-------|-----|
| Project | `.sonde/qml/` in your checkout. Commit it. | Windows bound to your application's object names |
| User | `~/.config/sonde/qml/` (`%LOCALAPPDATA%\sonde\qml` on Windows; `$XDG_CONFIG_HOME/sonde/qml` on any platform when that is set) | Windows that suit any application: an event log, a signal monitor |

The application finds the project library by looking for `.sonde/qml/` above
its executable, then above its working directory; failing that, it uses
`.sonde/qml/` in the first directory above them with `.sonde` or `.git`. `SONDE_QML_LIBRARY` names it directly, for a
build outside the checkout or an application in a container. `app_info`'s
`qmlLibraries` and `ui_template_list` say what was found. A project template
hides a user template of the same name.

A template is a `.qml` file with a comment header:

```qml
// sonde-template
// description: Frame times of a window, as a scrolling graph with a 16 ms line.
// object: window = QQuickWindow
// object: player? = objectName:player
// written-for: viewer
import QtQuick
import "components"

Window { ... }
```

- `description` is required: it is what `ui_template_list` shows.
- `object: <name> = <spec>` gives the default for an object the template
  needs. `ui_open`'s `objects` replaces it by name. With `?` it is
  optional: null, and named in the reply, when the spec finds nothing. A
  required object that isn't found is an error that says the default may be
  out of date.
- `param: <name> = <JSON default> <description>` declares a setting.
  `ui_open`'s `params` replaces the defaults by name, and the QML reads
  `sonde.params.<name>`. A name the header doesn't declare, or a value of
  another type than the default's, is an error that lists the settings.
- `written-for` names the application it was written for. Opened in another,
  the reply says so.

**Components** are plain QML files in the library's `components/`
directory, named after their type (`components/Plot.qml`), with no header.
Templates in the same library use them after `import "components"`, so a
`Dashboard` or a `Plot` can be written once and reused by many windows. Save
one with `ui_template_save {"component": true, "name": "Plot", ...}`.

Several windows at once, a "debugging suite", are several `ui_open`
calls, one per template.

### Trusting templates

A template is QML that stays on disk and runs later, maybe in another
session or another project. So a template opens only if you trust the
content of each file of the libraries it loads: the template and its
components. What it imports from outside the libraries isn't checked
([below](#imports-from-outside-the-libraries)).

- **What an agent saves** with `ui_template_save` is trusted in this
  checkout only, so it can open it straight away. The save compiles the QML
  first, to check it, and with trust on: compiling runs no QML, but resolving
  an import can load a C++ plugin that a `qmldir` names. So a component it
  imports that isn't trusted yet refuses the save, with the same reply as
  opening would give (design
  [0092](../design/0092-tools-that-do-what-they-say.md)).
- **Anything else** (a file that arrived with a `git pull` or a clone, a file
  changed since you trusted it, a file an agent wrote without the tool, a
  user template saved while working in another project) is refused, and the
  reply names each file and the command to run:

  ```bash
  build/sonde trust frame-times components/Plot.qml
  ```

  Read the files first. Trust follows the content: change one byte and the
  file needs trust again. Content you trusted is trusted in every checkout.
  `sonde trust --list` shows what is trusted and whether the files still
  match, `--revoke NAME` removes it, `--all` trusts the whole project
  library (for a repository you have reviewed), and `--user` works on the
  user library.

A link in a library, to a file or to a directory such as `components`, is
part of the library: what it leads to needs trust like any other file there,
wherever it is. `--all` leaves links out, so trust a linked file by its name
once you have read it.

#### Imports from outside the libraries

A template can import a directory by its path, such as
`import "../../shared"`. Trust covers the files of the libraries only: what
such an import loads runs as it is when the template opens, trusted or not.
So the trust refusal lists those directories and files ("They import from
outside the libraries, which trust doesn't check"), and `sonde trust` names
each one under the file that imports it:

```text
trusted /tmp/app/.sonde/qml/outside.qml (project library, sha256 e802df9713b6)
  it imports /tmp/app/shared, outside the libraries: trust doesn't check what is there
```

(The checkout's directory is shortened to `/tmp/app`.)

Read what is there too before you trust the template. Imports of modules by
name (`import QtQuick`) and URLs (`qrc:`) aren't listed.

The trust file is `~/.config/sonde/trust.json`, or `SONDE_TRUST_FILE`. For an
application in a container, bind-mount your trust file into it and point
`SONDE_TRUST_FILE` at it, so what you trust on the host is what the
application sees.

**Asking inside the application.** Instead of the command, your application
can ask its user when a template isn't trusted. `installQmlTools()` and
`installQmlWindowTools()` (`<sonde/qmlwindowtools.h>`) return a
`QmlTemplateTrust` (`<sonde/qmltemplatetrust.h>`); give it a handler with
`setTrustApproval()`, show the files (`TrustRequest::files()` has each
one's path, reason and source), and answer with `grant()` or `deny()`.
`ui_open` waits up to two minutes for the answer.

```cpp
auto *trust = Sonde::installQmlTools(mcp);
trust->setTrustApproval([&window](const Sonde::TrustRequest &request) {
    QStringList lines;
    for (const Sonde::TrustFile &f : request.files())
        lines << f.path + " (" + f.reason + ")";
    const auto answer = QMessageBox::question(&window, "Trust this QML?", lines.join('\n'));
    answer == QMessageBox::Yes ? request.grant() : request.deny();
});
```

**What trust protects against, and what not.** It keeps QML that nobody
chose to run from running by habit: a template that changed in a pull, or one
saved while an agent was working on something else. Sonde reads a file to
check it, and the engine reads it again to load it; a program changing the
file in between could get past the check, but that program could as well
change what the application runs. It is not a boundary
against the agent itself, which could run `sonde trust`, click "Trust" in
your dialog, or pass any QML to `ui_open` as text. If you don't trust
the agent, run it somewhere isolated, such as a devcontainer. Like the rest
of the QML window tools, templates are for debug builds only.

## Instruments: windows that come with Sonde

Sonde comes with four windows of its own, compiled into `Sonde::Quick`, so
every project has them, and they need no trust (design
[0034](../design/0034-instruments.md)). Open one with `ui_open`, giving
objects in `objects` and settings in `params`:

| Instrument | Shows | Objects | Settings (defaults) |
|------------|-------|---------|---------------------|
| `strip-chart` | Values over time, as lines on a scrolling chart, with the current values | Any, named in `series` | `series` (`["target.value"]`): `object.path` for each line, such as `target.geometry.width`; `seconds` (10); `intervalMs` (100) |
| `timeline` | Sonde's events on one lane per source (per category for the log), stalls as bars as long as the stall, starting with the recent past; point at one to read it | None | `sources` (all); `minLevel` (`"debug"`); `seconds` (30) |
| `inspector` | Every property of `target`, grouped by the class that declares it, or the properties named; a change flashes its row, with a count and the time | `target` | `properties` (all of `target`'s): `name` or `object.name`; `intervalMs` (100) |
| `model-table` | A model as a live table, with the chosen roles in each cell | `model`: a model, or a view that has one | `roles` (`["display"]`) |

```bash
sonde ui_open '{"template": "strip-chart", "objects": {"pump": "Pump#p2"},
                "params": {"series": ["pump.pressure", "pump.flow"], "seconds": 30}}'
sonde ui_open '{"template": "inspector", "objects": {"target": "exportDialog"}}'
```

`strip-chart` and `inspector` read the values every `intervalMs`, so
properties without a NOTIFY signal work too. Each window also keeps what it
has read in properties of its own (`latest`, `changeCounts`, `eventCount`,
`rows`), which `object_inspect` on the window shows.

**Value visualisers.** The `inspector` and `model-table` draw each value
with a component named after its type, `components/values/<Type>.qml`, if a
library has one: Sonde's own draw `QColor` as a swatch, `bool` as a tick,
`QRect`, `QRectF`, `QSize` and `QSizeF` as a box to scale, and `QImage` as a
small copy. Anything else is text, as `object_inspect` gives it. Write one
for your own types: it gets `required property var value`,
`required property string typeName` and `property var previous` (the value
before the last change). Save it with `ui_template_save {"component": true,
"name": "values/Waypoint", ...}`. A `Q_GADGET` value has its properties
readable in QML (`value.altitude`); other types arrive as their text.

**Copy and change.** `ui_template_list {"name": "strip-chart"}` gives an
instrument's source. Sonde's library is read-only: save a changed copy in the
project or user library, under another name, or under the same name to hide
Sonde's.

**Your application's own library.** Instruments your team keeps stable,
such as a track display for a simulator, can be compiled into the
application and registered as a library of their own. They then work
wherever the debug build runs, without a checkout, and need no trust:

```cmake
qt_add_resources(myapp myapp_instruments PREFIX /myapp/instruments BASE instruments
    FILES instruments/track-display.qml instruments/components/values/Waypoint.qml)
```

```cpp
Sonde::addTemplateLibrary(QStringLiteral("myapp"), QStringLiteral(":/myapp/instruments"));
```

Libraries are searched in order: the project's, the user's, the
application's (in the order they were added), then Sonde's. A template hides
one of the same name further down, and `ui_template_list` says so. Only a
resource directory can be registered: a directory on disk would skip trust,
and is what the project and user libraries are for.
