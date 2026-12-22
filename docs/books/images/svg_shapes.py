# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The DeckCast authors
"""The shapes of the book diagrams: a canvas, and one base class for each kind of diagram."""

from dataclasses import dataclass
from xml.sax.saxutils import escape

WIDTH = 960
MARGIN = 24
FONT = 14
LINE = 17
INK = "#1f2933"
SOFT = "#5b6875"

# The fill and the border of each role. All diagrams use the same colour for the same role.
COLOURS = {
    "data": ("#dcefe3", "#3d8b5f"),
    "sync": ("#dbe8f8", "#3a6ea8"),
    "parity": ("#fbe6cf", "#b8722a"),
    "control": ("#e9e0f5", "#7551a6"),
    "empty": ("#eef0f2", "#8a96a1"),
    "layer": ("#f6d5d5", "#b04848"),
    "clear": ("#eaf5fa", "#7fa9bd"),
}


def text_width(text, size=FONT):
    """Estimates the width of a text in a sans-serif font. The estimate is a little larger than the real width."""
    narrow = sum(c in "ijl.,:;|'!()[] ft1" for c in text)
    wide = sum(c.isupper() or c in "mw×→" for c in text)
    return size * (0.58 * (len(text) - narrow - wide) + 0.36 * narrow + 0.74 * wide)


def wrap(text, width, size=FONT):
    """Splits a text in lines that fit in the width. A newline in the text always starts a new line."""
    lines = []
    for part in text.split("\n"):
        line = ""
        for word in part.split(" "):
            longer = f"{line} {word}".strip()
            if line and text_width(longer, size) > width:
                lines.append(line)
                line = word
            else:
                line = longer
        lines.append(line)
    too_long = [line for line in lines if text_width(line, size) > width]
    if too_long:
        raise ValueError(f"The text {too_long[0]!r} does not fit in {width:.0f} units.")
    return lines


class Canvas:
    """Collects SVG elements."""

    def __init__(self):
        """Makes an empty canvas."""
        self.items = []

    def rect(self, x, y, w, h, role="data", dash=False):
        """Draws a box with the colours of a role."""
        fill, edge = COLOURS[role]
        extra = ' stroke-dasharray="5 4"' if dash else ""
        self.items.append(f'<rect x="{x:.1f}" y="{y:.1f}" width="{w:.1f}" height="{h:.1f}" fill="{fill}" stroke="{edge}"{extra}/>')

    def text(self, x, y, text, size=FONT, anchor="middle", colour=INK, bold=False):
        """Draws one line of text. y is the base line."""
        weight = ' font-weight="600"' if bold else ""
        self.items.append(f'<text x="{x:.1f}" y="{y:.1f}" font-size="{size}" text-anchor="{anchor}" fill="{colour}"{weight}>{escape(text)}</text>')

    def label(self, x, y, w, h, text, size=FONT, bold=False):
        """Draws a text in the middle of a box. Raises ValueError if the text is larger than the box."""
        lines = wrap(text, w - 6, size)
        step = size + 3
        if len(lines) * step > h:
            raise ValueError(f"The text {text!r} is higher than its box.")
        top = y + h / 2 - len(lines) * step / 2 + size - 0.5
        for i, line in enumerate(lines):
            self.text(x + w / 2, top + i * step, line, size, bold=bold)

    def box(self, x, y, w, h, text, role="data", size=FONT, dash=False):
        """Draws a box with a text."""
        self.rect(x, y, w, h, role, dash)
        self.label(x, y, w, h, text, size)

    def line(self, *points, arrow=False, dash=False, colour=SOFT):
        """Draws a line through the points, with an arrow at the end if necessary."""
        path = " ".join(f"{x:.1f},{y:.1f}" for x, y in points)
        extra = (' marker-end="url(#arrow)"' if arrow else "") + (' stroke-dasharray="5 4"' if dash else "")
        self.items.append(f'<polyline points="{path}" fill="none" stroke="{colour}" stroke-width="1.4"{extra}/>')

    def circle(self, x, y, r, text=""):
        """Draws a circle with a text, for example an exclusive-or."""
        self.items.append(f'<circle cx="{x:.1f}" cy="{y:.1f}" r="{r}" fill="#ffffff" stroke="{INK}"/>')
        if text:
            self.text(x, y + 5, text, 16)


class Diagram:
    """The base class of all diagrams. A subclass draws on the canvas and returns the height."""

    def __init__(self, name, title):
        """Keeps the file name, without the extension, and the title."""
        self.name = name
        self.title = title

    def draw(self, canvas, top):
        """Draws the contents below top and returns the lowest position."""
        raise NotImplementedError

    def svg(self):
        """Returns the SVG file. The background is always light, so that it is clear on a dark page."""
        canvas = Canvas()
        height = self.draw(canvas, 58) + MARGIN
        head = (
            f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {WIDTH} {height:.0f}" width="{WIDTH}" height="{height:.0f}" '
            f'role="img" aria-label="{escape(self.title)}" font-family="Segoe UI, Helvetica, Arial, sans-serif">\n'
            f'<defs><marker id="arrow" viewBox="0 0 10 10" refX="9" refY="5" markerWidth="8" markerHeight="8" orient="auto">'
            f'<path d="M0,0 L10,5 L0,10 z" fill="{SOFT}"/></marker></defs>\n'
            f'<rect x="0.5" y="0.5" width="{WIDTH - 1}" height="{height - 1:.0f}" rx="8" fill="#ffffff" stroke="#d5dbe1"/>\n'
        )
        title = Canvas()
        title.text(MARGIN, 32, self.title, 17, "start", bold=True)
        return head + "\n".join(title.items + canvas.items) + "\n</svg>\n"


@dataclass
class Part:
    """One part of a strip: its text, its width as a share of the strip, its role, and a mark at its start."""

    text: str
    share: float = 1
    role: str = "data"
    mark: str = ""


@dataclass
class Strip:
    """A row of parts. zoom = (first, last): the parts of the strip above that this strip shows in more detail."""

    name: str
    parts: list
    zoom: tuple = None
    end: str = ""
    height: float = 48


class Strips(Diagram):
    """One or more rows of parts, for example the areas of a disc or the fields of a sector."""

    def __init__(self, name, title, *strips, note="", left=0):
        """left is the width of the column for the names of the strips. 0 puts the name above the strip."""
        super().__init__(name, title)
        self.strips = strips
        self.note = note
        self.left = left

    def draw(self, canvas, top):
        """Draws each strip below the previous one."""
        x0 = MARGIN + self.left
        full = WIDTH - MARGIN - x0
        y = top
        above = None
        for strip in self.strips:
            if strip.zoom:
                for (x, y1), end in zip((above[strip.zoom[0]][0], above[strip.zoom[1]][1]), (x0, x0 + full)):
                    canvas.line((x, y1), (end, y + 22), dash=True)
                y += 28
            if strip.name and self.left:
                canvas.label(MARGIN, y, self.left - 10, strip.height, strip.name, bold=True)
            elif strip.name:
                canvas.text(MARGIN, y + 11, strip.name, FONT, "start", SOFT, True)
                y += 20
            total = sum(p.share for p in strip.parts)
            x = x0
            above = []
            marks = 20 if strip.end or any(p.mark for p in strip.parts) else 0
            for p in strip.parts:
                w = full * p.share / total
                canvas.box(x, y, w, strip.height, p.text, p.role)
                if p.mark:
                    canvas.text(x, y + strip.height + 15, p.mark, 12, "start" if x == x0 else "middle", SOFT)
                low = y + strip.height + marks
                above.append(((x, low), (x + w, low)))
                x += w
            if strip.end:
                canvas.text(x, y + strip.height + 15, strip.end, 12, "end", SOFT)
            y += strip.height + marks + (4 if marks else 14)
        return draw_note(canvas, y - 4, self.note)


def draw_note(canvas, y, note):
    """Draws a note below a diagram and returns the lowest position."""
    if not note:
        return y - 10
    for line in wrap(note, WIDTH - 2 * MARGIN, 13):
        y += LINE
        canvas.text(MARGIN, y, line, 13, "start", SOFT)
    return y


class Stacks(Diagram):
    """Cross-sections of discs, side by side. The laser comes from below, and also from above if two_sides is set."""

    HEIGHTS = {"clear": 58, "layer": 22, "empty": 26, "parity": 30}

    def __init__(self, name, title, *stacks, note=""):
        """A stack is (name, two_sides, [(text, role), ...]) from the top to the bottom."""
        super().__init__(name, title)
        self.stacks = stacks
        self.note = note

    def draw(self, canvas, top):
        """Draws the stacks with their bottoms on one line."""
        gap = 28
        w = (WIDTH - 2 * MARGIN - gap * (len(self.stacks) - 1)) / len(self.stacks)
        size = lambda layers: sum(self.HEIGHTS[role] for _, role in layers)
        bottom = top + 62 + max(size(layers) for _, _, layers in self.stacks)
        for i, (name, two_sides, layers) in enumerate(self.stacks):
            x = MARGIN + i * (w + gap)
            y = bottom - size(layers)
            canvas.text(x + w / 2, top + 10, name, FONT, bold=True)
            if two_sides:
                canvas.line((x + w / 2, y - 30), (x + w / 2, y - 3), arrow=True)
                canvas.text(x + w / 2 + 8, y - 14, "Laser", 12, "start", SOFT)
            for text, role in layers:
                canvas.box(x, y, w, self.HEIGHTS[role], text, role, 13)
                y += self.HEIGHTS[role]
            canvas.line((x + w / 2, y + 32), (x + w / 2, y + 3), arrow=True)
            canvas.text(x + w / 2 + 8, y + 24, "Laser", 12, "start", SOFT)
        return draw_note(canvas, bottom + 38, self.note)


class Flow(Diagram):
    """Boxes on a grid with arrows between them."""

    def __init__(self, name, title, boxes, arrows, columns=4, box=(190, 58), gap=44, note=""):
        """boxes: {key: (column, row, text, role)}. arrows: [(from, to, text)]."""
        super().__init__(name, title)
        self.boxes = boxes
        self.arrows = arrows
        self.columns = columns
        self.size = box
        self.gap = gap
        self.note = note

    def place(self, key, top):
        """Returns the left and the top position of a box."""
        w, h = self.size
        step = (WIDTH - 2 * MARGIN - w) / (self.columns - 1)
        column, row = self.boxes[key][:2]
        return MARGIN + column * step, top + row * (h + self.gap)

    def draw(self, canvas, top):
        """Draws the boxes, then the arrows between the nearest sides."""
        w, h = self.size
        for key, (_, _, text, role) in self.boxes.items():
            canvas.box(*self.place(key, top), w, h, text, role)
        for start, stop, text in self.arrows:
            (x1, y1), (x2, y2) = self.place(start, top), self.place(stop, top)
            if y1 == y2:
                right = x2 > x1
                a, b = (x1 + w * right, y1 + h / 2), (x2 + w * (not right), y2 + h / 2)
                canvas.line(a, b, arrow=True)
                if text:
                    canvas.text((a[0] + b[0]) / 2, a[1] - 7, text, 12, colour=SOFT)
            else:
                down = y2 > y1
                a, b = (x1 + w / 2, y1 + h * down), (x2 + w / 2, y2 + h * (not down))
                middle = (a[1] + b[1]) / 2
                canvas.line(a, (a[0], middle), (b[0], middle), b, arrow=True)
                if text:
                    canvas.text(b[0] + 8, middle + 14, text, 12, "start", SOFT)
        rows = max(b[1] for b in self.boxes.values()) + 1
        return draw_note(canvas, top + rows * (h + self.gap) - self.gap + 8, self.note)


class ShiftRegister(Diagram):
    """A feedback shift register with 15 bits, bit 14 at the left."""

    BITS = 15

    def __init__(self, name, title, taps, left, output, note):
        """taps: the two bits of the feedback. left: the bits move to the left. output: the bits of the result."""
        super().__init__(name, title)
        self.taps = taps
        self.left = left
        self.output = output
        self.note = note

    def draw(self, canvas, top):
        """Draws the cells, the feedback above them and the output below them."""
        cell = 48
        x0 = (WIDTH - self.BITS * cell) / 2
        y = top + 66
        centre = lambda bit: x0 + (self.BITS - 1 - bit) * cell + cell / 2
        for bit in range(self.BITS):
            role = "sync" if bit in self.taps else "data" if bit in self.output else "empty"
            canvas.box(centre(bit) - cell / 2, y, cell, 40, f"r{bit}", role)
        rail = top + 20
        xor = (centre(self.taps[0]) + centre(self.taps[1])) / 2
        for tap in self.taps:
            side = 11 if centre(tap) > xor else -11
            canvas.line((centre(tap), y), (centre(tap), rail + 24), (xor + side, rail + 24), arrow=True)
        canvas.circle(xor, rail + 24, 11, "⊕")
        end = x0 + self.BITS * cell if self.left else x0
        out = end + (26 if self.left else -26)
        canvas.line((xor, rail + 13), (xor, rail), (out, rail), (out, y + 20), (end, y + 20), arrow=True)
        canvas.text((xor + out) / 2, rail - 7, "Feedback", 12, colour=SOFT)
        first, last = centre(max(self.output)), centre(min(self.output))
        for bit in self.output:
            canvas.line((centre(bit), y + 40), (centre(bit), y + 66), arrow=True)
        canvas.text((first + last) / 2, y + 84, "Scramble byte" if len(self.output) > 1 else "Scramble bit", 13)
        shift = "Shift to the left" if self.left else "Shift to the right"
        ends = (x0 + 230, x0 + 150) if self.left else (x0 + 150, x0 + 230)
        canvas.line((ends[0], y + 60), (ends[1], y + 60), arrow=True)
        canvas.text(x0 + 140, y + 64, shift, 12, "end", SOFT)
        return draw_note(canvas, y + 96, self.note)
