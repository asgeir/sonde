# 0145: The action that is on screen

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Find the action on screen when a spec matches several (0145)" (2026-12-21) |
| **Created** | 2026-12-21 |
| **Updated** | 2026-12-21 |
| **Related** | [0037](0037-reading-big-applications.md) (a spec prefers a visible object), [0100](0100-reading-values.md) (actions owned outside the tree), [0108](0108-delegates-a-view-let-go.md) (why an object isn't shown), [0144](0144-a-drag-into-a-popup.md) (a drag into a popup it opens) |

## Summary

When an object spec matches several objects, Sonde uses the first visible one (0037).
For a `QAction`, "visible" is its `visible` property, which says whether it may appear
in menus and tool bars, not whether it does now. An application that keeps the actions
of a menu it has deleted leaves several alike, all "visible", and Sonde picks the
oldest, which no menu shows.

This design proposes that when several visible objects match, one that is an action on
screen now, in an open menu, a menu bar or as a button, comes before one that isn't.

## Motivation

**Dolphin** (2026-12-21, checking design 0144 in the KDE container on X11): a drag held
over the location bar's arrow until its folder menu opened, then ended on
`QAction[text=target2]`. The first drag worked. The second, with the same arguments, was
cancelled:

```text
Cancelled: the end wasn't found within 500 ms of reaching it: @0x406abd40 QAction text="t&arget2" isn't shown as a button. …
Note: 'QAction[text=target2]' matched 2 objects; used @0x406abd40, the first visible one. Others: @0x4090b0b0. Give an id or a longer spec to pick another.
```

Dolphin makes the menu's actions as children of the location bar's button, and they
outlive the menu. The menu open during the second drag had an action of its own, second
in the tree.

The note's advice doesn't help here. The new action's id doesn't exist until the menu
opens, during the call, and a longer spec can't tell the two apart: they have the same
parent, class and text.

`choose()` in `src/core/objecttree.cpp` makes the choice for every tool that takes a
spec, so this isn't only about drags. It has been seen only with `input_drag`.

### Goals

- A spec for a menu entry finds the entry on screen, however many old ones are left.
- What the choice prefers is what the input tools can reach.
- A spec that matches one object, or no action on screen, means what it means today.

### Non-goals

- Hiding actions that no open menu shows. `object_tree` and `action_list` list them, and
  `object_invoke` triggers them, with every menu closed; that stays.
- Telling a leftover action from one in a closed menu, when neither is on screen.
- Qt Quick Controls' `Action`, which isn't a `QAction`: a Quick menu's entries are items,
  whose `visible` does say whether they are shown.

## Prior art

### The MCP specification

- [Tools, 2026-07-28](https://modelcontextprotocol.io/specification/2026-07-28/server/tools)
  and its [changelog](https://modelcontextprotocol.io/specification/2026-07-28/changelog)
  say how to report an invalid argument (`isError`), and nothing on an argument that
  names several things.

*Nothing to use.* This is how one argument is read.

### Elsewhere

- **[Playwright's locators](https://playwright.dev/docs/locators)** are strict: an action
  whose locator matches several elements fails. A filter keeps only visible ones. *Not
  suitable* as the rule: 0037 chose to use one and say so, and 1.x keeps that. *The same
  idea* in the filter: what is on screen is what was meant.
- **[`QAction`](https://doc.qt.io/qt-6/qaction.html)**: `visible` is whether the action
  "can be seen (e.g. in menus and toolbars)", and `associatedObjects()` lists the objects
  it was added to. *Used*, through the code Sonde has for it.

## Design

### 1. The choice

`choose()` takes, among the matches in breadth-first order:
1. the first visible one that is an action on screen now;
2. else the first visible one, as today;
3. else the first, as today.

It asks about the screen only when more than one visible object matches, so a spec that
matches one costs nothing more.

If the matches are of several kinds, as for `[text=Save]`, which a button and an action
may both match, step 1 applies only when the first visible match is itself an action. A
spec that finds a button today still finds it.

### 2. On screen

Sonde::Core doesn't know actions, so Sonde::Gui registers the test through a private
hook, beside `ShownActions` (0100). It is the lookup `input_click` does: the action has a
place in a visible menu or menu bar (`Gui::objectGeometry()`), or a visible button shows
it (`shownAs()` in `src/gui/inputtools.cpp`). An action added only to a window, for its
shortcut, isn't on screen.

No public API changes.

### 3. The note

The note says which rule chose:

```text
Note: 'QAction[text=target2]' matched 2 objects; used @0x4090b0b0, the first one on screen. Others: @0x406abd40. Give an id or a longer spec to pick another.
```

### 4. Guides

`tools.md`, "Object specs": a sentence after "A visible object comes before a hidden
one". The changelog's "Fixed", and the rough edge.

### Tests

- Two actions with the same text and parent, the first in no menu, the second in an open
  menu: the spec finds the second, and the note says so. With the menu closed: the first,
  as today.
- The same with the second in a tool bar.
- An action added only to the window doesn't count as on screen.
- A button and an action on screen with the same text: the one found today.
- `input_drag` into a menu that is made again each time it opens, twice (0144's case).
- Dolphin again: the second drag drops.

## Decisions

### D1. Where the rule goes

- **A (recommended): in the choice among several matches, for every tool.** One rule for
  all specs, as 0037 has, and nothing else changes.
- B: a hidden provider (0108) that calls an action off screen hidden. Little code, but
  `object_tree` would leave out the actions of every closed menu, and describe them as
  hidden, which is most of an application's actions most of the time.
- C: only in the input tools, which need the action on screen. `object_invoke` and
  `object_inspect` would then mean another object by the same spec.

*Decided (2026-12-21):* A, as recommended.

### D2. What counts as on screen

- **A (recommended): what `input_click` can reach:** an entry of a visible menu or menu
  bar, or a visible button. The choice and the click can't disagree.
- B: any visible widget in `associatedObjects()`. Simpler, but a window's actions, added
  for their shortcuts, would all count.
- C: A, and after it an action that is in some menu, even a closed one, before one that is
  in none. It would also skip leftovers with every menu closed, so `object_invoke` would
  trigger the live one. Nobody has hit that, and it is a second rule to explain.

*Decided (2026-12-21):* A, as recommended.

### D3. What the reply says

- **A (recommended): the note says "the first one on screen"** when this rule chose, and
  "the first visible one" otherwise. The agent can tell why an older id wasn't used.
- B: leave the note as it is. It would say "the first visible one" of an object that isn't
  the first.

*Decided (2026-12-21):* A, as recommended.

## Alternatives considered

- **Trying each match until one can be clicked,** in `input_drag` only. It fixes the case
  seen, and leaves `input_click` with the same fault.
- **Refusing an ambiguous spec,** as Playwright does. It would break specs that work in
  1.x, and the agent can't write a better one here.

## Implementation notes

"Find the action on screen when a spec matches several (0145)" (2026-12-21):

- **The hook** is `ShownActions::setOnScreenTest()` and `onScreen()`, which answers
  nothing for an object that isn't an action. `installInputTools()` sets the test, for
  every profile.
- **The note says "the first one on screen" only when the rule changed the choice.** If
  the first visible match is on screen itself, the note says "the first visible one", as
  it did.
- **A tool bar too narrow to show a button** doesn't have its action on screen: Qt hides
  the button, and `input_click` can't reach it either.
- **`input_drag` gave a note too many.** 0144 looks for each point when the call starts
  and again when the drag reaches it, and each lookup gave its note, so the third drag in
  Dolphin also said an old action was used. A lookup's notes are now kept until it
  counts: the point was found, or is given up.
- **Checked in Dolphin** (KDE container, X11): the drag that was cancelled the second
  time, three times in a row. Each dropped on the open folder menu, the second and third
  with the note "the first one on screen".

## Open questions

- None.

## References

- `choose()`, `severalMatchesNote()` and `matchShownAction()` in `src/core/objecttree.cpp`;
  `menuEntry()` in `src/widgets/widgetsintegration.cpp`; `shownAs()` in
  `src/gui/inputtools.cpp`.
- [docs/rough-edges.md](../rough-edges.md): "a spec that matches an action of a deleted
  menu picks it over the one in the open menu" (2026-12-21).
