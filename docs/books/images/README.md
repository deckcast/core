# Book diagrams

The program `make_diagrams.py` makes all the SVG files in this folder. Do not change an SVG file by hand: the program writes it again.

To change or add a diagram:

1. Edit `make_diagrams.py`. Each diagram has one entry in the list `CD` or `DVD`.
2. Start `python3 make_diagrams.py`.
3. Look at the new file in a browser.
4. Commit the program and the SVG file together.

`python3 make_diagrams.py --check` tells you which files are not up to date.

The program needs only Python. It stops with an error if a text is larger than its box.

| Class in `svg_shapes.py` | Use |
| --- | --- |
| `Strips` | Areas of a disc, fields of a sector, and a part in more detail |
| `Flow` | Steps with arrows between them |
| `Stacks` | Cross-sections of discs |
| `ShiftRegister` | Scramblers |
| `Diagram` | The base class. Use it for a diagram that has its own shape |

Each colour has one meaning in all diagrams: green = data, blue = synchronisation or an index, orange = parity or a border, violet = control information, grey = empty or not used, red = a recorded layer or a fixed mark.
