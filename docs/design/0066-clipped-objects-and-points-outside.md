# 0066: Clipped objects, and points outside the window

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Show a clipped object's visible part; refuse a point outside the window" (2026-12-06) |
| **Created** | 2026-12-06 |
| **Updated** | 2026-12-13 |
| **Related** | [0064](0064-a-guided-tour.md) (the tour, whose check found this), [0045](0045-smaller-screenshots-by-default.md) (smaller screenshots by default, and the hint) |

## Summary

`object_at` at a point outside the window answered the window itself, as if the point
were on it. `window_screenshot` of an object that is partly clipped cropped to its whole
rectangle, so the reply's coordinates could point at pixels where the object isn't drawn,
and when the rectangle passed the window's edge, the image was stretched. Now `object_at`
refuses a point outside the window, as `input_click` does, and a screenshot of an object
shows the part of it that can be seen, says so, and refuses an object none of which can
be seen.

## Motivation

The tour's chapter 5 narrows the window until the tags in a row placed by hand are cut
off, and checked `object_at` at the middle of the second tag, taken from its screenshot's
reply. On Windows CI it failed, and the answer looked like a hit:

```text
@0x796dd3f7f0 TourWindow#tourWindow windowTitle="Sonde tour"
  geometry in window: 0,0 640x560
```

On macOS, at a window width of 575 px, the same happens. The row is 76 px wide and the
tag, 64 px wide at x = 70 in it, is 9% visible. Its screenshot said `64x24 px. Window
coordinate = (549 + px / 1, 143 + py / 1)`, so its middle is (581, 155): past the
window's right edge. `object_at` there answered the window; `input_click` on the tag said
"Point (581, 155) is outside TourWindow "Sonde tour" (size 575x560)". On Windows the
left column is wider, so the same happens at 640 px.

Two tools hid the mistake. A script, or an agent, that aims at an object's middle should
hear that the point is outside, and that the object is mostly cut off.

## Design

**`object_at`:** a point outside the window's rectangle is an error, with `input_click`'s
wording: "Point (x, y) is outside *window* (size WxH)".

**`window_screenshot` with `object`:** the crop is the object's rectangle cut by every
ancestor that clips it, in the same window, and by the window. Which ancestors clip
comes from the integrations' `overflowFacts()`, as for `layout_overflow`: a widget always
clips its children; a Qt Quick item does when `clip` is set.

- When the crop is smaller than the object, the reply says how much is visible, what cuts
  it off, and where the whole object is:

  ```text
  Only 9% of it is visible, clipped by QWidget#tagsRow: the image shows that part.
  The whole object is 64x24 at (549, 143).
  ```

  The coordinate line describes the image, so its pixels are always where the object is
  drawn.
- When nothing of it is visible, the call fails: "QLabel#tag-on-sale is entirely clipped
  by QWidget#tagsRow", or "... is outside the window".
- A screenshot of a whole window, or of an object that is wholly visible, is as before.

The crop no longer passes the window's edge, so the image is never stretched.

## Alternatives considered

- **`object_at` answers "nothing there" as text.** An outside point is a caller's
  mistake, as for `input_click`; an error says so in the same words.
- **Crop to the whole rectangle, cut only at the window's edge, with the note.** The
  image would still show whatever is drawn where the object is cut off, and its middle
  could still be a point where the object isn't.
- **An image of an entirely clipped object's place.** It shows other objects, under the
  name of one that isn't there.

## Decisions as proposed

1. `object_at` at a point outside the window is an error, in `input_click`'s words.
2. A screenshot of a partly clipped object shows its visible part, with a note saying how
   much is visible, what clips it, and the whole rectangle.
3. A screenshot of an object none of which is visible is an error naming what clips it.

## Decisions

All three as proposed (2026-12-06).

## Implementation notes

- `visiblePart()` in [windowtools.cpp](../../src/gui/windowtools.cpp) walks up from the
  object through its QObject parents and stand-in owners, intersecting the rectangle with
  each clipping ancestor shown in the same window, then with the window. `captureFor()`
  crops to it and keeps the whole rectangle and the clipper's name for the note.
- The tour checks `object_at` at the middle of the first tag, which is wholly visible on
  every platform ("Find the first tag with object_at in the tour", 2026-12-06), so it is
  unchanged.

## References

- [windowtools.cpp](../../src/gui/windowtools.cpp): `object_at` and `window_screenshot`.
- [overflowtools.cpp](../../src/gui/overflowtools.cpp): the clipping ancestors
  `layout_overflow` uses.
