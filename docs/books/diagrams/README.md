# Book diagrams

The diagrams of the disc books are LaTeX files (TikZ). Each file here makes one SVG file in [`../images`](../images), because GitHub and web pages show SVG but not TikZ. Do not change an SVG file by hand.

## Change or add a diagram

1. Edit or add a `.tex` file.
2. Start `make -j` in this folder.
3. Look at the new SVG file in a browser.
4. Commit the `.tex` file and the SVG file together.

`make` stops if a text is larger than its box.

## Necessary programs

`latex`, `dvisvgm` and `make`. On Debian and Ubuntu:

```sh
sudo apt-get install --no-install-recommends make dvisvgm texlive-latex-extra texlive-pictures texlive-fonts-recommended
```

`pdflatex` also reads the files. Change `[dvisvgm]` to `[tikz]` in the first command to get a PDF file.

## Commands of `discbook.sty`

| Command | Use |
| --- | --- |
| `\strip[keys]{parts}` | A row of parts: areas of a disc or fields of a sector. `detail=2-2` shows part 2 of the strip above in more detail |
| `\part[share]{role}{text}[mark]` | One part of a strip. The share is its width. The mark is a position below its start |
| `\stack`, `\slab` | A cross-section of a disc and its layers |
| `\step{name}{column}{row}{role}{text}` | A box for a sequence. Connect the boxes with `\draw[flow]` |
| `\register`, `\feedback` | A shift register with 15 bits |
| `\cell{role}{x}{y}{width}{height}{text}` | One box at a position |
| `\remark{text}` | An explanation below the diagram |

A diagram is 960 units wide, and *y* points down. The role gives the colour:

| Role | Colour | Use |
| --- | --- | --- |
| `data` | Green | Data |
| `sync` | Blue | Synchronisation, or an index |
| `parity` | Orange | Error correction, or a border between parts |
| `control` | Violet | Control information |
| `empty` | Grey | Empty or not used |
| `layer` | Red | A recorded layer, or a fixed position |
| `clear` | Light blue | A transparent layer |

## Light and dark pages

Each SVG file has two sets of colours. The browser selects one: it uses the dark set when the page or the system is dark. A PDF file always has the light colours.

The lines `\role` and `\colour` in `discbook.sty` give the light value and then the dark value. Use only these colours in a diagram, because a different colour does not change on a dark page.
