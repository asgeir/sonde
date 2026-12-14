# 0003: The object tree and object specs

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-11-29 (after the fact) |
| **Updated** | 2026-11-29 |
| **Implemented in** | "Add QtMcp: an embeddable MCP server for Qt 6.8+ applications" (2026-11-29); "Convert gadgets to and from JSON, and refuse unknown tool arguments" (2026-11-29), "Make the application's actions discoverable: list_actions and hidden-subtree notes" (2026-11-29), "Add model, wait, snapshot, QML eval and layout tools, and stall events" (2026-11-29) |
| **Updated by** | [0012](0012-discoverable-actions.md) (hidden-subtree notes, class searches), [0013](0013-models-state-and-layout.md) (inspect providers), [0108](0108-delegates-a-view-let-go.md) (delegates a view let go) |
| **Related** | [0004](0004-gui-integrations-and-input.md) |

## Summary

Clients name application objects with *object specs*: an id from an earlier
answer, an `objectName`, a class, a property value, or a path of those.
Sonde resolves a spec by walking a tree of the application's objects,
which integrations extend. It never turns a client-supplied value into a
pointer. The same tree feeds `object_tree`, `object_inspect` and every tool
that takes an `object` argument.

## Motivation

An agent has to say *which* button, item or model it means, in a way that
- is easy to write, from what it has seen ("the OK button");
- is stable within a session (an id from `object_tree`);
- can't crash the application. A client must never be able to make Sonde
  dereference an arbitrary address.

## Design

- **Ids:** `@0x` followed by the address, which is readable, unique while
  the object lives, and the same in every answer. An id is accepted only if
  that object is still reachable in the tree. It is looked up, never
  cast, so a stale or forged id gives an error, not a crash.
- **Specs:**
  - `name` matches an `objectName` or a class;
  - `#name` matches an `objectName` only;
  - `Class` matches any object that inherits it;
  - `Class#name` and `Class[prop=value]` combine them; mnemonic `&` is
    ignored when comparing text;
  - `a/b/c` searches each part below the previous match.

  Searches are breadth-first, so "the first match" is the one nearest the
  top.
- **The tree:** roots and children come from *providers*, keyed by name, so
  one can be replaced:
  - Core adds the application object and its children.
  - Gui adds the top-level windows, each as its widget when there is one.
  - Quick shows an item's *visual* children (`childItems()`), not its plain
    QObject children.
- **Conversions:** `variantToJson()` and `jsonToVariant()` handle numbers
  (range-checked), strings, lists, maps, enums and flags by name, geometry
  types and gadgets, and describe a QObject by its id. They are used by
  `object_inspect`, `object_set`, `object_invoke`, and later by
  signal watches and models.
- **`describe()`** is a one-line summary: id, class, `objectName`, its text
  or title, and whether it is hidden or disabled. **`describeBrief()`**
  ([0008](0008-input-delivery-reports.md)) leaves out what changes, so lines
  stay comparable over time.

## Alternatives considered

- **Raw pointers as ids,** cast back on use: one wrong or stale id would
  crash the application.
- **Ids from a counter, in a map:** they would need cleaning up as objects
  die, and the address form is just as unique while the object lives.
- **XPath or CSS selectors:** more to learn and to parse, for little gain on
  object trees.

## Implementation notes

- **"Convert gadgets to and from JSON, and refuse unknown tool arguments" (2026-11-29):** gadget properties (`Q_GADGET` types) convert in both
  directions.
- **"Fix code review findings: UB on client input, lifetimes, complexity" (2026-11-29):** number conversions became range-checked. Casting an
  out-of-range `double` to an integer is undefined behaviour, and it
  "worked" on Apple silicon.
- **"Make the application's actions discoverable: list_actions and hidden-subtree notes" (2026-11-29):** `object_tree` skipped hidden subtrees silently, so an agent
  never found the actions in closed menus. It now names what it skipped,
  and class searches look inside hidden subtrees
  ([0012](0012-discoverable-actions.md)).
- **"Add model, wait, snapshot, QML eval and layout tools, and stall events" (2026-11-29):** `ObjectTree::addInspectProvider()` lets an integration add
  lines to `object_inspect`. Qt Quick uses it to show an object's QML file
  and id ([0013](0013-models-state-and-layout.md)).
- **A limitation found later:** because Quick's tree follows only visual
  children, an `Action` declared inside an Item isn't in the tree.
  `action_list` walks plain QObject children as well
  ([0012](0012-discoverable-actions.md)).

## References

- `src/core/sonde/objecttree.h`, `objecttree.cpp`,
  `introspectiontools.cpp`
- [using.md, "Object specs"](../guide/tools.md#object-specs)
- `tests/core/test_objecttree.cpp`, `test_introspection.cpp`
