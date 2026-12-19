# 0133: The getters an input reads

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-19 |
| **Updated** | 2026-12-19 |
| **Implemented in** | "Read only Qt's and QML's properties around an input (0133)" (2026-12-19) |
| **Updates** | [0130](0130-what-an-input-changed.md) (what an input changed) |
| **Related** | [0013](0013-models-state-and-layout.md) (`state_snapshot` and `state_diff`), [0117](0117-sonde-in-an-application-that-doesnt-embed-it.md) (`libsonde-inject`), [0059](0059-objects-on-worker-threads.md) (objects on worker threads) |

## Summary

Since 0130, every input tool, `object_invoke` and `object_set` read every readable
property of every object in the target window, before and after the input, to say what
changed. Reading a property runs its getter, and an application's getter can crash: in
Konsole, `KCodecAction::currentCodecName()` dereferences a null current action, so with
Sonde 1.20.0 the first click, keystroke or action kills Konsole. This design has that
automatic walk read only getters Qt wrote, and properties declared in QML, and leaves
the application's own C++ getters to the tools an agent calls to read them.

## Motivation

Found in a field test's dry run on 2026-12-19: Konsole at its master of 2026-09, with
Sonde 1.20.0 injected (0117), on Fedora 44 (Qt 6.11.3, KDE Frameworks 6.33). Every
`input_text`, `input_click` and `object_invoke` ended with "The application closed the
connection before answering", the unmodified build included, and the application's log
said nothing. The agent gave up on Sonde's input tools and drove Konsole with xdotool.
gdb, stopping on SIGSEGV:

```
#0  QAction::text() const                                   libQt6Gui
#1  KCodecAction::currentCodecName() const                  libKF6ConfigWidgets
#4  QMetaProperty::read(QObject const*) const               libQt6Core
#5  Sonde::propertyValues (o=...)                           src/core/statetools.cpp:294
#6  Sonde::takeSnapshot (start=..., maxObjects=2000)        src/core/statetools.cpp:336
#7  Sonde::Detail::InputChanges::record (roots=..., where=...)
#8  Sonde::Input::changesBefore (call=..., w=...)           src/gui/inputtools.cpp:1257
#9  Sonde::mouseClick (call=...)                            src/gui/inputtools.cpp:894
```

`KCodecAction` declares `Q_PROPERTY(QString codecName READ currentCodecName WRITE
setCurrentCodec)`, and its getter assumes an action is current. That is KDE's bug, and
worth reporting. But nothing in Konsole ever reads that property, so the bug was harmless
until something read every property of every object. An explicit `state_snapshot`
crashes Konsole the same way (0013), but only an agent that asks for one; since 0130,
every input asks. In the same set-up, inputs to Kate and Dolphin went through.

The general point: a getter is the application's code, run on the application's main
thread, at a moment the application didn't choose. Qt's own getters are written to be
read at any time, by Designer, QML bindings and the accessibility layer. An
application's C++ getters are only called the ways the application calls them.

**Goals:** an input never runs a getter of the application's own C++ classes, or of a
library other than Qt, that nobody asked to read; the changes 0130 shows for Qt's
widgets and Qt Quick's items stay as they are.

**Non-goals:** making `state_snapshot` or `object_inspect` safe against any getter (D2);
recovering from a crash in a getter (D3).

## Prior art

### The MCP specification

Checked on 2026-12-19 against
[2026-07-28/server/tools](https://modelcontextprotocol.io/specification/2026-07-28/server/tools)
and [2025-11-25/server/tools](https://modelcontextprotocol.io/specification/2025-11-25/server/tools):

- **Side effects and extra state:** neither revision says anything about a server doing
  or reading more than a call asks for, or about what a tool result may report beyond
  it; 0130 found the same. *Nothing to use.*
- **Errors:** a tool execution error (`isError: true`) or a JSON-RPC error; nothing on a
  server whose program crashes during a call. *Not relevant:* the fix is to not crash.
- **Security considerations:** "Servers MUST: Validate all tool inputs", access control,
  rate limits, sanitised outputs. *Not relevant* to what a server reads in its own
  process.
- **SEPs:** the survey in `docs/research/mcp-seps-2026-12.md` lists none on this.

### Other prior art

- **Playwright MCP** (read for 0130, 2026-12-18): the snapshot it diffs after each action
  is the page's accessibility tree, which the browser computes. It never runs the page's
  own JavaScript getters to build it. *Used:* the principle that the automatic part reads
  what the platform computes, not what the application does.
- **Qt's property system** (the `Q_PROPERTY` documentation, Qt 6.11): `READ` names the
  function that `QMetaProperty::read()` calls. The flags (`DESIGNABLE`, `SCRIPTABLE`,
  `STORED`, `USER`, `NOTIFY`) are declarations, all on by default except `USER` and
  `NOTIFY`, so none of them marks a getter as safe to call. `NOTIFY` is rare outside Qt
  Quick: 140 of the 587 `Q_PROPERTY` lines in KDE Frameworks 6.33's headers have one, and
  `QLabel::text` has none. *Not suitable* as the filter (D1, option D).
- **Qt accessibility** (`QAccessibleInterface`): Qt's widgets and Qt Quick's controls
  describe their text, value and state to screen readers. *Not used* here, see
  "Alternatives considered".

## Decisions

### D1. Which properties the walk around an input reads

- **A (recommended): Qt's own and QML's.** Properties declared by a class of Qt's own
  modules (whose `QMetaObject` is in a Qt library), and properties declared in QML,
  which the QML engine stores and reads itself. Every change in the guides and tests of
  0130 comes from these (`QLabel::text`, `QListWidget::count`, `QScrollBar::pageStep`,
  `checked` of Qt Quick's controls). What is lost: a change to a C++ property of the
  application's own classes, or of a library such as KDE Frameworks, is no longer listed
  after an input. A label or a control that shows it still changes, and `state_snapshot`
  with `state_diff` still list it when asked.
- B: visual objects only: widgets, windows and Qt Quick items, all their properties.
  Konsole's case is a `QAction`, so it goes, and a custom widget's own properties stay.
  But a widget's getter can crash just as an action's did, so the bug stays possible
  for every input.
- C: no change, and a word in the guides. Konsole can't take one input through Sonde,
  and nor can any application with one such getter in its window.
- D: properties with a `NOTIFY` signal. Loses `QLabel::text`, 0130's main example.

*Decided (2026-12-19):* A, as recommended.

### D2. Whether `state_snapshot` reads the same properties

- **A (recommended): no; it reads every property, as now.** An agent that calls it asks
  for the application's state, custom properties included, and 0013's diffs are for
  them. Its description says what it reads already ("every object ... and its readable
  properties"). A crash there is rarer (an agent
  asks for it), and the input tools no longer lead an agent into it.
- B: the same rule as D1, with a new argument to read everything. Safer, but it changes
  what an existing tool returns by default (1.x keeps behaviour), and an argument costs
  the tool list's budget.

*Decided (2026-12-19):* A, as recommended.

### D3. Whether Sonde names a getter that crashed

- **A (recommended): not in this design.** After D1, only an agent's own request reads
  an application's getter, and the agent knows what it asked for. If explicit reads
  turn out to crash too, a design can add a journal: the server writes the property it
  is about to read the first time, and after a restart names it and skips it.
- B: the journal now, for every read. General, but it writes a file during a walk, and
  the first crash still happens.

*Decided (2026-12-19):* A, as recommended.

### D4. When it ships

- **A (recommended): in 1.20.1,** with the fix for `libsonde-inject` on Linux aarch64
  ("Build the inject parts' resource objects position-independent", 2026-12-19). 1.20.0
  makes Sonde unusable for input in an application like Konsole, which is a regression
  from 1.19, where an input read only the scroll positions `input_scroll` reports (0099).
- B: in 1.21.0, with whatever else is ready.

*Decided (2026-12-19):* A, as recommended.

## Design

Assuming the recommendations:

1. **The walk** that 0130's input tools take before and after an input (`InputChanges`)
   reads, for each object, only the properties whose declaring class is one of Qt's own,
   and the properties declared in QML. The other properties of the object are not read,
   and the object is still in the walk, so objects created and destroyed are reported as
   before.
2. **Qt's own** is decided by where the property's declaring `QMetaObject` lives: in a
   shared library whose name starts with `libQt6` (or `Qt6` on Windows, `Qt*.framework`
   on macOS). Where Qt is linked statically, so that the address doesn't tell, a class
   counts as Qt's if its name starts with `Q` and is followed by a capital letter, and
   isn't declared inside a namespace other than Qt's private ones. The implementation
   checks the rule on the examples' widgets and Qt Quick items, and on the KDE
   applications of the field test.
3. **Declared in QML** means the property belongs to a metaobject the QML engine built
   for a QML type (a `property` in a `.qml` file, or an alias).
4. **`state_snapshot`, `state_diff` and `object_inspect`** are unchanged (D2).
5. **The tools' descriptions** and the guides say that the change lines after an input
   cover Qt's and QML's properties, and that `state_snapshot` reads all of them.

## Alternatives considered

- **Diffing the accessibility tree instead of properties,** as Playwright does: no
  application getter runs, and the lines would read as a screen reader reads the window.
  But custom widgets often have no accessibility interface, the text of a view's items
  comes through models, and it would replace 0130's diff rather than fix it.
- **Catching the crash:** a signal handler and `siglongjmp` around each read would leave
  the application in whatever state the getter left it, with locks held. Not safe.
- **A list of known bad getters:** `KCodecAction::codecName` today, the next one after
  the next crash. It never ends.

## Open questions

- Whether a C++ property marked `USER` should be read too: it is the value an editor of
  the class shows, the most telling change of a custom control, and its getter is more
  likely to be safe. The implementation can count how many such properties the field
  test's applications have, and how many changes they would add.

## Implementation notes

"Read only Qt's and QML's properties around an input (0133)" (2026-12-19):

- **A snapshot records which properties it read,** and the walk after the input reads
  the same, so `state_diff {"from": "input"}` compares like with like: a property the
  first walk skipped would otherwise show as changed.
- **Where Qt is linked statically,** a class counts as Qt's if its name is `Q` and a
  capital with no `::` in it. Design point 2 allowed Qt's private namespaces too; no class
  whose properties the examples' changes show needed it.
- **"Declared in QML" is read from the metaobject's class name:** the QML engine names
  the types it builds for a QML file `Name_QMLTYPE_N`, and for an object with its own
  properties `Base_QML_N`. Their metaobjects are built at run time, so no library holds
  them. The test checks that a `property int` of a QML window is still compared.
- **Checked in Konsole** (the field test's image, rebuilt with this change): clicks, keys,
  text and `object_invoke` went through, and the replies listed changes to Qt's
  properties of Konsole's widgets (`Konsole::DetachableTabBar`'s `sizeHint`, which
  `QWidget` declares). With 1.20.0 each of them crashed it.
- **The open question** (a C++ `USER` property) stays open: nothing in the examples
  needed it.

## References

- `src/core/statetools.cpp` (`propertyValues()`, `takeSnapshot()`),
  `src/gui/inputtools.cpp` (`Input::changesBefore()`)
- KDE Frameworks: `KConfigWidgets/kcodecaction.h` (`codecName`)
- Qt: [The Property System](https://doc.qt.io/qt-6/properties.html)
