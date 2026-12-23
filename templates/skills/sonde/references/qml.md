<!-- Written by tools/skill_references.py from docs/guide/tools.md, docs/guide/qml-windows.md: edit those, then run it. -->

# QML

Read this for QML state and bindings, and windows of your own in QML: writing them, and saved templates. Sections of Sonde's guides, as of Sonde 1.22.0.

## QML state: `qml_eval`

In a Qt Quick application, much of the state lives in QML: ids, JavaScript
properties, models. `qml_eval` evaluates an expression in an object's own
QML context, as a binding on it would:

```json
{"object": "mainWindow", "expression": "({count: count, title: title})"}
```

```
{
    "undefined": false,
    "value": {
        "count": 0,
        "title": "Sonde Quick Demo"
    }
}
```

A JavaScript array or object in a `property var` reads as what it holds,
in `qml_eval` and `object_inspect` alike. Assignments work too, and change
the application. A name in the expression is an id, not an `objectName`: if
you give an object's `objectName`, the error says which id it has. An expression that runs
longer than `timeoutMs` (2 s by default) is interrupted, so a runaway loop
can't freeze the application. For objects declared in QML, `object_inspect`
shows where: `qml: qrc:/qt/qml/MyApp/Main.qml, id: inner`.

The object's context is that of the file that declares it. For the root of a
type written in QML (a `Panel` declared in `Main.qml`), a name from the
type's own file (its ids, or a singleton it imports) is looked up there too,
when the first try doesn't find it. A `ui_open` window has an engine of its
own: pass the application's objects to it in `objects`.

## Is it still bound? `qml_binding`

A common QML bug: `enabled: form.valid` works until some JavaScript does
`button.enabled = false`. The assignment replaces the binding, and from then
on the button ignores `form.valid`. The value looks plausible; only the
missing binding is wrong. `qml_binding` says which properties of an object
are bound now:

```json
{"object": "greetingLabel"}
```

```
@0x736867600 Label_QMLTYPE_44#greetingLabel text="Nobody greeted yet."
declared at qrc:/SondeDemo/Main.qml:55:9 (id: greeting)
Bound now (2 of 90 properties):
  color: QColor = "#000000"
  linkColor: QColor = "#0000ff"
Bindings broken by an assignment are reported as they happen: ...
{
    "bound": ["color", "linkColor"],
    "declaredAt": "qrc:/SondeDemo/Main.qml:55:9",
    "object": "@0x736867600"
}
```

Give `property` to ask about one. And when a binding is broken, Qt says so,
with where the binding was declared and where it was assigned. Sonde
captures that, so read it with `event_read`:

```json
{"sources": ["log"], "contains": "qt.qml.binding.removal"}
```

In the Quick demo, after `qml_eval` set `greetingLabel`'s `color`:

```
1 event(s); the buffer holds #1..#4
{
    "count": 1,
    "events": [
        {
            "category": "qt.qml.binding.removal",
            "level": "info",
            "message": "Overwriting binding on Label_QMLTYPE_3::color at sonde:qml_eval:1 that was initially bound at qrc:/qt-project.org/imports/QtQuick/Controls/Basic/Label.qml:12:5",
            "sequence": 4,
            "source": "log",
            "timestamp": "2026-12-10T21:56:22.152"
        }
    ],
    ...
}
```

An assignment from JavaScript in the application's own files names its file
and line after "at"; one made by `qml_eval` is at `sonde:qml_eval`.

How it works, and what it needs:

- Properties declared in QML, and C++ properties that aren't `BINDABLE`,
  are covered through Qt's QML debugging: `installQuickIntegration()` turns
  it on with only the engine debug service, connected to a local socket
  Sonde opens itself. It costs nothing measurable (it doesn't switch off the
  JavaScript JIT, as Qt's JavaScript debugger does), and it needs no change
  to the application, but it needs Qt's `qmldbg_server`, `qmldbg_local` and
  `qmldbg_debugger` plugins, which a normal Qt installation has. Qt prints
  `QML Debugger: Connecting to socket ...` once at startup.
- It only sees engines created after `installQuickIntegration()`, so call
  that first.
- Before Qt 6.12, Qt's debug service lists only components created in an
  engine's root context. Objects it can't reach from those, such as the
  delegates of a `Repeater` (which have no QObject parent), are covered for
  `BINDABLE` properties only, and the reply says why.
- It is off when `SONDE_QML_DEBUG=0` is set, and when the application was
  started with `-qmljsdebugger` (Qt Creator's QML debugger: a process can
  have only one QML debug connector). Then only `BINDABLE` C++ properties
  are covered (`QBindable`), and `app_info` says why in
  `qmlBindingInspection`.
- Qt keeps no binding's source text, so `qml_binding` can't show the
  expression: read it in the file, at the line it gives. The log message
  above gives the binding's own line.
- Sonde turns the `qt.qml.binding.removal` logging category on for itself
  only (`LogEventSource::captureCategory()`): its messages become events,
  but don't appear in your console unless your logging rules turn it on.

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
  message, data}`. That includes the Qt log and [signal watches](changes.md#did-the-signal-fire).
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

[The packet-lag walkthrough](https://github.com/asgeir/sonde/blob/v1.22.0/docs/examples/packet-lag.md) shows it in use:
the agent plots the age of every network packet as the application handles
it, which shows a timing bug at a glance. In [the widgets-to-QML
walkthrough](https://github.com/asgeir/sonde/blob/v1.22.0/docs/examples/widgets-to-qml.md) the agent writes a Qt Quick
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
  [0092](https://github.com/asgeir/sonde/blob/v1.22.0/docs/design/0092-tools-that-do-what-they-say.md)).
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
