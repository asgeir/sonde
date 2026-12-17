#!/usr/bin/env python3
"""Hidden check of fix-repeated-notes (design 0127): `sonde layout_explain` prints each note
once. The widgets demo's swatchStrip is held at a fixed height, so it has two notes; each must
appear once in what `sonde` prints, and `--json` must still give them, since only the printing
repeated them.

    python3 repeated_notes.py REPOSITORY START
"""

import json
import sys

from common import App, step

NOTE = "held at its maximum height"


def main():
    root = sys.argv[1]
    with App(root, "widgets/sonde-widgets-demo", "changes-check-notes") as app:
        status, out = app.call("layout_explain", json.dumps({"object": "swatchStrip"}))
        step("layout_explain prints each note once", status == 0 and out.count(NOTE) == 1,
             f"exit {status}, the note {out.count(NOTE)} times: {out}")
        status, out = app.call("layout_explain", json.dumps({"object": "swatchStrip"}),
                               "--json")
        try:
            notes = json.loads(out).get("notes", [])
        except ValueError:
            notes = []
        step("--json still has the notes", status == 0 and any(NOTE in n for n in notes),
             f"exit {status}: {out}", guard=True)


if __name__ == "__main__":
    main()
