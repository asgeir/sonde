# 0194: An object's event filters

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "List an object's event filters (0194)" (2027-01-01) |
| **Created** | 2027-01-01 |
| **Updated** | 2027-01-01 |
| **Related** | [0059](0059-objects-on-worker-threads.md) (objects on worker threads), [0103](0103-slots-in-signal-traces.md) (Qt's private layout, mirrored and checked), [0156](0156-app-info-without-a-gui.md) (app_info), [rough edges](../rough-edges.md#open) (2026-12-31) |

## Summary

An event filter sees an object's events before the object does, and can eat them. When a
key or a click doesn't do what it should, a filter is a common cause, and nothing in Sonde
says which filters an object has. This document has `object_inspect` list an object's
event filters, in the order they run, and `app_info` the application's, read from Qt's
private data as design 0103 reads a queued call.

## Motivation

**The rough edge of 2026-12-31** ([rough edges](../rough-edges.md#open)): two agents in
0179's measuring runs suspected an event filter on a view, and read the application's
source to find one, on a wrong guess. Nothing in Sonde says which filters an object has,
or the application has.

**What Sonde says now.** An input's reply says which objects received each event, in the
order Qt offered it (design 0092), but a filter that eats an event shows only as an event
that reached nothing: the reply can't say a filter took it. `object_inspect` lists an
object's properties, signals, slots and methods, not its filters.

**Where Qt keeps them.** `QObject::installEventFilter()` puts the filter at the front of
`QObjectPrivate::extraData->eventFilters`, a `QList<QPointer<QObject>>`, and
`QCoreApplication::notify()` runs them from the front: the last installed runs first. A
filter on the application object sees every event of every object in its thread. Qt has no
public function that lists them.

## Prior art

### The MCP specification

Checked on 2027-01-01, the 2026-07-28 revision: nothing in
[server/tools](https://modelcontextprotocol.io/specification/2026-07-28/server/tools) or
the SEP survey (`docs/research/mcp-seps-2026-12.md`) is about what a tool's result says of
an application's objects. *Nothing to use.*

### Elsewhere

- **Qt's `QObject::dumpObjectInfo()` and `dumpObjectTree()`** (qtbase `dev`,
  `src/corelib/kernel/qobject.cpp`): they print an object's class, name and connections,
  not its filters. *Nothing to take.*
- **Qt's private `QObjectPrivate::ExtraData`** (`qobject_p.h`, the same in v6.8.0 and
  `dev`): `propertyNames`, `propertyValues`, `runningTimers`, `eventFilters`, `objectName`,
  `parent`, in that order; `extraData` is the first member of `QObjectPrivate` after its
  `QObjectData` base, and null until an object has one of them. *Used,* as D1 says.
- **Design 0103's mirrored layouts** (`src/core/signalspy_p.h`): `MetaCallEventLayout`
  maps where a `QMetaCallEvent`'s fields are, a test built against `Qt6::CorePrivate`
  checks the map where the private headers are installed, and the fields are read only
  after a check at run time. *Used* as the pattern.
- **GammaRay's object inspector** (KDAB): its panes, registered in
  `core/tools/objectinspector/objectinspector.cpp`, are class info, methods, enums,
  properties, connections, application attributes, bindings and the stack trace where the
  object was made; none lists event filters, as far as its source shows. *Nothing to
  take;* whether another of its tools shows them wasn't established.

## Decisions

### D1. How Sonde reads them

- **A (recommended): a mirrored layout, as design 0103 reads a queued call.** Sonde maps
  where `extraData` and `eventFilters` are, reads the list through the map on the object's
  own thread, and checks the map in two ways: a unit test built against `Qt6::CorePrivate`,
  where the private headers are installed, and a probe at the first use (D4). Sonde keeps
  building against Qt's public headers alone, and a Qt whose layout moved gets no wrong
  answer, only "Sonde can't read event filters in Qt 6.x".
- B: link `Qt6::CorePrivate` and read `QObjectPrivate` directly. Simpler code, but Sonde
  would need Qt's private headers to build, which distributions package apart, and a Sonde
  built for one Qt minor version could read the wrong bytes in the next.
- C: list none, and say in the guide how to find a filter with a debugger. No risk, but
  leaves the agents of 0179's runs where they were.

*Decided (2027-01-01):* A, as recommended.

### D2. Where they are shown

- **A (recommended): `object_inspect` for any object, and `app_info` for the
  application's.** `object_inspect` adds a line when an object has filters:
  `event filters (run first to last): @0x… KeyCatcher#shortcuts, @0x… QShortcutMap…`, and
  an object of another thread is read on its thread, as its properties are (design 0059).
  `app_info` adds `eventFilters`, the application object's, as a list of ids and classes:
  a filter there sees every event, and `app_info` is the first call an agent makes.
- B: `object_inspect` only. The application's filters are there too, on the application
  object, but an agent has to know to look there.
- C: also each input's reply, naming the filters of the objects that received nothing. It
  answers "why did my click do nothing" at once, but in every reply, and a filter that
  sees an event without eating it would look guilty.

*Decided (2027-01-01):* A, as recommended.

### D3. Sonde's own filters

Sonde installs about ten filters of its own on the application object: the focus and
window event sources, the still-wait, the recorder, the input tools' watches and others.

- **A (recommended): left out, and counted.** `app_info`'s `eventFilters` and
  `object_inspect`'s line list the application's filters, and add "and 6 of Sonde's" when
  there are any. An agent looking for the application's filter isn't sent after Sonde's,
  and still knows they are there. Sonde's are told apart by their class, which is in the
  `Sonde` namespace.
- B: listed, marked "(Sonde's)". Complete, but most of `app_info`'s list would be Sonde's.
- C: listed like the others.

*Decided (2027-01-01):* A, as recommended.

### D4. When the layout is checked at run time

- **A (recommended): once, at the first read.** Sonde installs a filter on an object of its
  own, reads the list through the map, and expects exactly that filter; then removes it. If
  the read finds anything else, or `extraData` is null, the map is wrong for this Qt, and
  every later read says "Sonde can't read event filters in Qt 6.x" instead of a list.
- B: no check at run time; trust the unit test. A Qt newer than any Sonde was tested with
  could then give a wrong list, or crash.

*Decided (2027-01-01):* A, as recommended.

## Design

Assuming the recommendations.

- **`src/core/eventfilters_p.h`:** `Detail::eventFiltersOf(const QObject *)` returns the
  filters in the order they run, or std::nullopt where the layout's check failed. The map:
  `extraData` at `sizeof(QObjectData)` in the object's `d_ptr`, and `eventFilters` after
  three `QList`s in `ExtraData`. Read on the object's thread only.
- **`object_inspect`** (`inspectLines()` in `src/core/introspectiontools.cpp`): a line
  after `children`, when the object has filters other than Sonde's.
- **`app_info`** (`appInfo()` in `src/core/statetools.cpp`, Core, since it needs no GUI):
  `eventFilters`, a list of `{"object": "@0x…", "class": "KeyCatcher"}`, and
  `sondeEventFilters`, a count, when the application object has any.
- **`app_info`'s description** names event filters, within the tool list's budget.

### Tests

- In `tests/core/`, built against `Qt6::CorePrivate` where it is found: the map's offsets
  equal `offsetof` of the private structures.
- In `tests/core/`: an object with no filters has none; with two installed, both, the
  later first; a deleted filter drops out; one of Sonde's is counted, not listed;
  `object_inspect` of an object on another thread reads its filters there; `app_info`
  lists the application's.
- The probe's failure path, with a map made wrong on purpose: the note, and no list.

### Documentation

- [tools.md](../guide/tools.md): `object_inspect`'s line and `app_info`'s fields, and a
  line in "where did the input go?" saying a filter may have eaten an event that reached
  nothing.
- The changelog, under Added, and [features.md](../guide/features.md).
- The rough edge moves to Fixed.

## Implementation notes

In "List an object's event filters (0194)" (2027-01-01):

- **Sonde's own filters are told apart by a registry, not their class** (D3). Most of
  them have no `Q_OBJECT`, so their meta-object says `QObject`, and Sonde doesn't rely on
  RTTI. Each is installed with `Detail::installSondesEventFilter()`, which records it until
  it is destroyed; the eleven places that installed one now call it.
- **The map is two offsets,** `kExtraDataOffset` (`sizeof(QObjectData)`) and
  `kEventFiltersOffset` (three `QList`s), beside design 0125's, and the list is read as the
  `QList<QPointer<QObject>>` Qt made there. Its test sits with 0125's in
  `tests/core/test_connectionslayout.cpp`.
- **The probe also checks that a new object has no extra data,** so a wrong offset is
  caught before it is read through.
- **An object with only Sonde's filters** gets "event filters: only Sonde's own (3)", so the
  application object's line doesn't vanish; `app_info` then has only `sondeEventFilters`.
- **`object_inspect` of another thread's object** reads the list there, and describes the
  filters with `briefOnAnyThread()`, as its parent.
- **`app_info`'s description** had to fit the budget: "Name/version, pid, Qt version,
  endpoints, event filters; GUI: platform, screens, focus, a modal window." The
  repro-scripts example's `sonde.d.ts` is written again.
- **Checked through Sonde** on the widgets demo: the history list's viewport has Qt's
  `QAbstractScrollAreaFilter`, the combo box's popup view its container, and the main
  window filters from its size grip and menu bar; `app_info` counted 3 of Sonde's.

## Alternatives considered

- **Record each `installEventFilter()` as it happens.** Sonde would need to hook a
  function that isn't virtual, and would miss filters installed before Sonde started.
- **Which objects a filter watches.** The reverse needs every object's list, read on each
  object's thread; `object_tree` could do it later, with a `filteredBy` option, if agents
  ask for it.
- **Native event filters** (`QAbstractNativeEventFilter`). They see the platform's events
  before Qt does, and are kept elsewhere; not asked for yet.
