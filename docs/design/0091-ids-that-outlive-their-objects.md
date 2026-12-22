# 0091: Ids that outlive their objects

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-10 |
| **Updated** | 2026-12-22 |
| **Implemented in** | "Refuse ids of objects that have gone (0091)" (2026-12-10) |
| **Related** | [0042](0042-a-focused-set-of-tool-changes.md) (ids through properties), [0050](0050-the-nearest-ancestor-in-a-spec.md) (paths from an id), [0052](0052-objects-that-arent-qobjects.md) (stand-ins) |

## Summary

An object's id is its address, `@0x7f8e4c00a0`. When the object is deleted, another
object can later be made at the same address, and the id then names that one.
`object_set`, `object_invoke`, a click by `object` and every other tool that takes an id
act on it without an error. This document keeps the address in ids, and has Sonde
remember each id it hands out together with a `QPointer` to its object. An id whose object
has gone is refused. An object made later at a used address gets the same address with a
suffix, `@0x7f8e4c00a0~2`, so the two ids never match.

## Motivation

[tools.md](../guide/tools.md) promises: "An id is only accepted while that object still
exists." Today Sonde checks something weaker: that *some* object at that address is in
the tree. That is enough to never dereference a dangling pointer, the reason for the
check, as [reference.md](../guide/reference.md#security) says. It doesn't tell a new
object from the old one.

Found on 2026-12-09: `ViewerTest.AnObjectThatGoesIsReported` failed now and then under
load. After the window's object was deleted, `sonde view` kept reading a new object at
the same address. The viewer now checks class and name on each read, in "Don't take
another object at a lost one's address for it in sonde view" (2026-12-10). That mends
the viewer, but not the agents. An agent typically:
- lists objects (`object_tree`, `object_find`);
- does something that deletes some of them: closes a dialog, or clears a model, whose
  delegates go;
- then uses an id it kept.

Allocators reuse a freed block of the same size soon, so the new object at that address
is often of the same class: the next dialog, the next delegate. The agent then acts on it
and reports success.

## The MCP specification

Not applicable. Object ids are values Sonde puts in its tools' results and accepts in
their arguments; MCP treats tool arguments as opaque JSON. No MCP feature or SEP defines
handles to objects inside a server. Resources (`resources/read` by URI) are the nearest
idea, but Sonde's objects are reached through tools, and making each a resource is
beyond this.

## Design

### A registry of the ids handed out

`ObjectTree::idFor()` records each object it names in a registry. The registry is keyed
by address, and each entry holds a `QPointer` to the object and the address's
generation, starting at 1. It is guarded by a mutex: ids are handed out on other threads
too, for example when `signal_watch` names an object passed as a signal's argument.

- **Naming an object** (`idFor`):
  - an address not seen before gets generation 1;
  - if the entry's `QPointer` still points at this object, the same id is given again,
    so an object's id never changes;
  - if the entry's object is gone, another object now has the address: the generation
    goes up by one.
- **The id's text:** generation 1 is `@0x<address>`, exactly as today. Generation *n*
  is `@0x<address>~<n>`. `~` appears in no other part of a spec, and an id followed by
  a path (`@0x…~2/^[coordinate]`, 0050) parses as before.
- **Resolving an id** (`find`):
  - the registry must have the address, with that generation, and the `QPointer` must
    still be set;
  - the object must still be reachable from the roots, as today (0042), which keeps
    the promise in reference.md;
  - otherwise it fails with "the object with id … has been destroyed" when the
    registry knows it went. An address never handed out gets "No live object with
    id …".

### What it costs

An entry is about 40 bytes: the address, a `QPointer`, and a generation. It stays
after its object goes, because forgetting it would let a later object at that address
get the old id again. So the registry grows with the number of distinct objects Sonde
has ever named in the process. That is the number an agent has listed or touched, not
the number the application made. A long session that lists 100 000 objects holds
about 4 MB. No cap is proposed. If one is ever needed, it can forget the oldest dead
entries, which reopens the hole only for those, and only after the cap is reached.

Naming an object takes the mutex and a hash lookup: microseconds, on paths that already
format text.

### What stays the same

- The address is still in the id, so it still matches a debugger's or heap profiler's.
- An id an agent already holds keeps working while its object lives: it is generation 1.
- `ObjectTree::idFor()` and `ObjectTree::find()` keep their signatures. idFor's
  documentation says the suffix can appear, and find's says ids of destroyed objects
  are refused.
- The viewer's class-and-name check stays. It costs nothing, and it also covers an id
  that a `ui_open` window was given before this change.

### Tests

The viewer's test showed the way: build another object in the deleted one's memory
(placement new), so the reuse is certain, not hoped for.

- an id of an object that went, with another object now at its address, is refused, by
  `object_inspect` and by `object_set`;
- the new object's id has `~2`, and works;
- `idFor` of the same live object twice gives the same id;
- an id with a path after it, `@0x…~2/^[QWidget]`, resolves;
- an id with a made-up generation is refused;
- in a test that names an object on another thread while the main thread names others,
  ThreadSanitizer reports nothing.

## Alternatives considered

- **The registry without the suffix.** A stale id is refused until something names
  the new object, for example a `object_tree` listing. After that, both objects' ids are
  the same text, and the stale one works again. It narrows the hole; it doesn't close it.
- **A serial number for every id** (`@17`). It closes the hole with no registry of
  addresses, but every id changes form, and the walkthroughs, the guides and agents'
  habits show addresses. It also loses the match with a debugger.
- **The class in the id** (`@0x…:QPushButton`). It doesn't help when the new object is of
  the same class, the common case for delegates and dialogs.
- **Check class and name in Sonde, as the viewer now does.** It is the same weakness, and
  it would refuse an object the application renamed.

## Decisions

All accepted on 2026-12-10, as proposed:

1. **A registry of ids handed out,** each with a `QPointer`, and ids of objects that
   went refused.
2. **A generation suffix, `~n`, only for an address used before;** ids keep their form
   otherwise.
3. **No cap on the registry.**
4. **The viewer's class-and-name check stays.**

## Implementation notes

Implemented in `src/core/objecttree.cpp`; the tests are in
`tests/core/test_objecttree.cpp`. Two things differ from the design above.

- **An address Sonde never named is still found,** not refused with "No live object".
  No id was handed out for it, so the object there now is the only one Sonde can know
  of; refusing it would only break addresses taken from a debugger, which the design
  means to keep. It is remembered from then on, as if idFor() had named it.
- **An object named while it is being destroyed** is remembered as gone. `signal_watch`
  names `destroyed()`'s argument, the object itself, after `~QObject()` has started. A
  `QPointer` made then would never go null, and a debug build of Qt asserts. idFor()
  reads `QObjectData::wasDeleted`, through a pointer to the protected `d_ptr` member
  (no private header), and records the address without a pointer. The next object
  there gets `~2`.

The two places that match ids with a regular expression learnt the suffix: the
viewer's `replaceId()`, so that `@0xabc` doesn't match the start of `@0xabc~2`, and the
chaos test's harvester.

## References

- `src/core/objecttree.cpp` (`idFor`, `findById`, `findThroughProperties`),
  `src/core/sonde/objecttree.h`
- `tools/viewer/mirrors.cpp` (`sameObject`), `tests/gui/test_viewer.cpp`
  (`AnObjectMadeWhereTheLostOneWasIsNotTakenForIt`)
- [rough-edges.md](../rough-edges.md)
