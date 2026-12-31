# 0182: A screenshot of a region

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Take a screenshot of a region (0182)" (2026-12-31) |
| **Created** | 2026-12-31 |
| **Updated** | 2026-12-31 |
| **Related** | [0045](0045-smaller-screenshots-by-default.md) (smaller screenshots by default), [0066](0066-clipped-objects-and-points-outside.md) (clipped objects), [0158](0158-input-for-an-application-without-qt-gui.md) (surfaces, spaces and places), [0027](0027-tool-names-and-token-cost.md) (what the tool list costs) |

## Summary

`window_screenshot` takes a whole window or surface, or, in a Qt application, one object.
To look closely at a few cells of a game, an agent took the whole surface, then cropped
and enlarged it by hand, four times. `window_screenshot` gains a rectangle, `x`, `y`,
`width` and `height`, in the window's logical pixels or, on a surface, in one of its
spaces; an `object` (a Qt object, or a surface's place) to take it around, with a
`margin`; and takes a region at the frame's own pixels, so a small region shows its
detail.

## Motivation

From Mote's list (2026-12-31): checking an arrow drawn a few cells beside the player in
a 1280 × 768 window, each screenshot was cropped and enlarged by hand, four times. The
surface's `window_screenshot` takes only `window` and `maxSize`; Qt's takes `object` too,
but nothing around it, and neither takes a rectangle.

A whole window costs a model its tokens for every pixel it doesn't need, and, scaled to
`maxSize`, loses the detail it was asked for. A surface's frame often has more pixels
than its logical ones: Mote's draws 8 device pixels to a logical one. The screenshot
scales the frame to logical pixels, so that detail is lost even before `maxSize`.

## Prior art

### The MCP specification

- The [current specification's tool results](https://modelcontextprotocol.io/specification/2026-07-28/server/tools)
  carry images as `image` content, base64 with a MIME type. *Used, as now.* Nothing in the
  specification says what part of a screen a tool captures: that is the tool's.
- [The SEP survey](../research/mcp-seps-2026-12.md) lists nothing on screenshots or
  regions. *Nothing to use.*

### Elsewhere

From memory, not fetched for this design:

- **Playwright's `page.screenshot({ clip: { x, y, width, height } })`** and
  `locator.screenshot()`: a rectangle of the page, or an element. *Used as the model:* a
  rectangle and an element, as here a rectangle and an object.
- **The Chrome DevTools Protocol's `Page.captureScreenshot`** takes `clip`, with a
  `scale`. *Considered* for the scale (D2): Sonde's `maxSize` already bounds the image.

## Decisions

### D1. What a region is given by

- **A (recommended): `x`, `y`, `width`, `height` at the top level, in the window's
  logical pixels, as the input tools take `x` and `y`; on a surface, in `space` if
  given; or `object` (a Qt object, or a surface's place) with `margin`, logical pixels
  around it.** The same words an agent already aims input with: a point it clicked, a
  place it aimed at, a space's cells. `object` with `margin` is Mote's case, "a few cells
  around the player", without working out a rectangle. A region past the window's edge
  is cut to it, and the reply says so; one wholly outside is refused, as a click is.
- B: a `region` object, `{"x", "y", "width", "height"}`. Groups the four, but the input
  tools take `x` and `y` at the top level, and an agent copies between them.
- C: only `object` with `margin`. Fewer arguments, but a region that isn't one object's,
  such as the space between two, needs a rectangle.

*Decided (2026-12-31):* A, as recommended.

### D2. How many pixels a region's image has

- **A (recommended): the frame's own pixels in the region, device pixels, scaled down
  only to `maxSize`.** A small region shows all the detail the application drew: Mote's
  20 cells at 8 device pixels each are a 160-pixel image, with nothing enlarged by
  guessing. The reply says how image pixels map to the window's, as it does now when it
  scales. A whole window and an object without `margin` keep their logical pixels, as
  now, so no existing call changes.
- B: logical pixels, as now. A region is smaller, but no more detailed: on Mote's
  surface, 20 cells are 20 pixels.
- C: enlarged to fill `maxSize`. Large, but the enlarging adds pixels the application
  didn't draw, and costs tokens for them.

*Decided (2026-12-31):* A, as recommended.

### D3. Which window_screenshot

- **A (recommended): both, the Qt application's and the surfaces'.** An agent that works
  on both kinds expects the same arguments. Qt's has `object` already, and gains the
  rectangle and `margin`; the surfaces' gains all of them. A server has one
  `window_screenshot`, so the tool list grows by the new arguments once, about 40 tokens.
- B: only the surfaces', where Mote hit it. Smaller, but Qt's would lack a rectangle that
  a surface's has.

*Decided (2026-12-31):* A, as recommended.

## Design

Assuming the recommendations:

- `window_screenshot` takes, besides `window`, `maxSize` (and `format`, `quality` in a Qt
  application):
  - `x`, `y`, `width`, `height`: a rectangle, all four or none, in the window's logical
    pixels, or, on a surface, in `space`'s units, which the space's function maps to the
    surface's logical pixels (its two corners);
  - `object`: a Qt object, as now, or a surface's place, by name;
  - `margin`: logical pixels around `object`, or around the rectangle; with neither, it is
    refused.
- A region is taken at the frame's own pixels: a Qt window's grab at its device pixel
  ratio, a surface's frame as it drew it. Scaled down only to `maxSize`.
- Cut to the window or surface, saying how much was cut; wholly outside, refused, with
  the window's size.
- The reply says what it is and how to map back, as now: "Surface 'world', region (52,
  300) 24 × 24 logical pixels, 192x192 px. Surface pixel = (52 + px / 8, 300 + py / 8)
  for image pixel (px, py)."
- `tools.md`'s "Coordinates and screenshots", and `without-qt.md`'s surface section, show
  it, with real output; `features.md` and the changelog say it.

### Tests

A rectangle, an object with a margin, a surface's place with a margin and a rectangle in a
space: each image's size and the reply's mapping. A rectangle cut by the edge, one
outside, three of four coordinates, and `margin` alone: what the reply says. A surface
with a device pixel ratio of 8: a region's image has 8 pixels a logical one.

## Alternatives considered

- **A separate tool, `window_zoom`:** another tool to learn and pay for in the tool list,
  for what is a screenshot.
- **Enlarging with nearest-neighbour for pixel art:** D2's A gives the pixels the
  application drew; enlarging adds none.

## Implementation notes

"Take a screenshot of a region (0182)" (2026-12-31):

- **The tool list grew by 167 bytes,** about 42 tokens, as D3 expected; its budget is
  24,400 bytes, from 24,200. The rectangle's four arguments have no descriptions of their
  own: the tool's description names them, "a region (x, y, width, height)".
- **A place alone is a region on a surface,** with no margin: a surface has no objects to
  take at logical pixels, so `object` without `margin` is the place at the frame's pixels.
  A Qt object alone keeps its logical pixels, as before.
- **The headline names what is shown,** cut to the edge, and a line after says what was
  asked: "Cut to the window's edge: the region asked was (10, 10) 5000 × 30."
- **A rectangle and an object together are refused,** rather than read as a rectangle from
  the object's corner as the input tools read `x` and `y` with `object`: a margin covers
  what is around an object.
- **Checked by hand** on the widgets demo, on a screen with 2 device pixels to a logical
  one; there is no example with a surface, so the tests' surface stands in for one, with
  8.

## Open questions

## References

- Mote's [rough edges](https://github.com/asgeir/mote/blob/main/docs/rough-edges.md),
  2026-12-31: "a screenshot is always of the whole window".
- [docs/rough-edges.md](../rough-edges.md), the same entry, brought here.
