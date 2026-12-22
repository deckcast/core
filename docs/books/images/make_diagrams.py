#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The DeckCast authors
"""Makes the SVG diagrams of the books.

  make_diagrams.py          writes all diagrams in the folder of this program
  make_diagrams.py --check  only reports the files that are not up to date

Change a diagram here, not in the SVG file. The program needs only Python.
"""

import sys
from pathlib import Path

from svg_shapes import FONT, MARGIN, SOFT, WIDTH, Diagram, Flow, Part, ShiftRegister, Stacks, Strip, Strips, draw_note


class DataFrame(Diagram):
    """The 12 rows of a DVD data frame."""

    def draw(self, canvas, top):
        """Draws the first row, the middle rows and the last row."""
        x, w, h = MARGIN + 70, WIDTH - 2 * MARGIN - 70, 44
        canvas.text(x + w / 2, top + 6, "172 bytes", 13, colour=SOFT)
        rows = [
            ("Row 0", h, [("ID\n4", 70, "sync"), ("IED\n2", 60, "parity"), ("CPR_MAI\n6", 90, "empty"), ("Main data 0 to 159", 0, "data")]),
            ("Rows 1 to 10", h * 2.2, [("Main data: 172 bytes in each row", 0, "data")]),
            ("Row 11", h, [("Main data 1880 to 2047", 0, "data"), ("EDC\n4", 70, "parity")]),
        ]
        y = top + 14
        for name, height, cells in rows:
            canvas.label(MARGIN, y, 64, height, name, 13)
            rest = w - sum(c[1] for c in cells)
            left = x
            for text, width, role in cells:
                canvas.box(left, y, width or rest, height, text, role)
                left += width or rest
            y += height
        return y


class ParityBlock(Diagram):
    """A Reed-Solomon product code: data, with parity at the right and below."""

    def __init__(self, name, title, data, right, below, corner, interleaved=()):
        """Each text describes one area. interleaved: the rows of the block at the right side, if there is one."""
        super().__init__(name, title)
        self.areas = (data, right, below, corner)
        self.interleaved = interleaved

    def draw(self, canvas, top):
        """Draws the block, and the interleaved rows with an arrow to them."""
        w = 330 if self.interleaved else WIDTH - 2 * MARGIN - 110
        data, right, below, corner = self.areas
        canvas.box(MARGIN, top, w, 220, data, "data")
        canvas.box(MARGIN + w, top, 110, 220, right, "parity")
        canvas.box(MARGIN, top + 220, w, 56, below, "parity")
        canvas.box(MARGIN + w, top + 220, 110, 56, corner, "parity")
        if self.interleaved:
            x = MARGIN + w + 110
            canvas.line((x + 8, top + 138), (x + 66, top + 138), arrow=True)
            y = top
            for text, height, role in self.interleaved:
                canvas.box(x + 74, y, WIDTH - MARGIN - x - 74, height, text, role)
                y += height
        return top + 276


class SyncFrames(Diagram):
    """The 13 rows of two sync frames in a physical sector of a DVD."""

    def draw(self, canvas, top):
        """Draws each row. The widths are not to scale."""
        x, h = MARGIN + 70, 24
        sync, data = 70, (WIDTH - 2 * MARGIN - 70) / 2 - 70
        for i, text in enumerate(("32 bits", "1456 channel bits: 91 bytes") * 2):
            left = x + (i // 2) * (sync + data) + (i % 2) * sync
            canvas.text(left + (data if i % 2 else sync) / 2, top + 6, text, 12, colour=SOFT)
        for row in range(13):
            y = top + 14 + row * h
            canvas.text(MARGIN, y + 17, f"Row {row}", 13, "start")
            first = 0 if row == 0 else (row - 1) % 4 + 1
            second = 5 + max(0, row - 1) // 4
            for half, code in enumerate((first, second)):
                left = x + half * (sync + data)
                canvas.box(left, y, sync, h, f"SY{code}", "sync", 13)
                canvas.box(left + sync, y, data, h, f"Bytes {half * 91} to {half * 91 + 90} of the row", "data", 12)
        return top + 14 + 13 * h


class TrackPaths(Diagram):
    """The two track paths of a dual-layer DVD."""

    PATHS = (
        ("Parallel track path (PTP)", (("Layer 1", "Lead-in", "Lead-out", True), ("Layer 0", "Lead-in", "Lead-out", True))),
        ("Opposite track path (OTP)", (("Layer 1", "Lead-out", "Middle", False), ("Layer 0", "Lead-in", "Middle", True))),
    )

    def draw(self, canvas, top):
        """Draws the two layers of each path, with an arrow in the direction of the laser."""
        x, w, h = MARGIN + 80, WIDTH - 2 * MARGIN - 80, 38
        y = top
        for name, layers in self.PATHS:
            canvas.text(MARGIN, y + 8, name, FONT, "start", bold=True)
            y += 20
            for layer, inner, outer, outwards in layers:
                canvas.label(MARGIN, y, 72, h, layer)
                canvas.box(x, y, 130, h, inner, "control")
                canvas.box(x + 130, y, w - 260, h, "Data", "data")
                canvas.box(x + w - 130, y, 130, h, outer, "empty" if outer == "Middle" else "control")
                ends = (x + 160, x + w / 2 - 50) if outwards else (x + w / 2 - 50, x + 160)
                canvas.line((ends[0], y + h / 2), (ends[1], y + h / 2), arrow=True)
                y += h + 8
            y += 18
        canvas.text(x, y, "Centre of the disc", 12, "start", SOFT)
        canvas.text(x + w, y, "Outer side", 12, "end", SOFT)
        return y


class Section(Diagram):
    """The control symbols of the 98 channel frames in a section of a CD."""

    def draw(self, canvas, top):
        """Draws the first frames and the last frame. A gap shows the frames between them."""
        x, h, cell = MARGIN + 90, 26, 34
        columns = 8 * cell
        for i, name in enumerate("PQRSTUVW"):
            canvas.text(x + i * cell + cell / 2, top + 6, name, 13, bold=True)
        canvas.text(x + columns + (WIDTH - MARGIN - x - columns) / 2, top + 6, "Audio or data", 13, bold=True)
        y = top + 14
        for frame in (0, 1, 2, 3, 4, None, 97):
            if frame is None:
                canvas.text(x + columns / 2, y + 16, "…", 16)
                canvas.text(MARGIN + 30, y + 16, "…", 16)
                y += h
                continue
            canvas.text(MARGIN, y + 18, f"Frame {frame}", 13, "start")
            if frame < 2:
                canvas.box(x, y, columns, h, f"Synchronisation pattern S{frame}", "sync", 13)
            else:
                for i in range(8):
                    role = "control" if i < 2 else "empty"
                    canvas.box(x + i * cell, y, cell, h, str(frame - 2), role, 12)
            canvas.box(x + columns, y, WIDTH - MARGIN - x - columns, h, "24 data bytes and 8 parity bytes", "data", 13)
            y += h
        note = "The numbers are the positions of the bits. One bit of each channel comes from each frame: 96 bits of P, 96 bits of Q and so on."
        return draw_note(canvas, y + 8, note)


class Resolutions(Diagram):
    """The sizes of the pictures in an Image Pac, to scale."""

    SIZES = (("16Base: 3072 × 2048", 3072), ("4Base: 1536 × 1024", 1536), ("Base: 768 × 512", 768), ("Base/4: 384 × 256", 384), ("Base/16: 192 × 128", 192))

    def draw(self, canvas, top):
        """Draws the pictures in each other, with their names at the right side."""
        scale = 560 / 3072
        for i, (name, width) in enumerate(self.SIZES):
            w = width * scale
            h = w * 2 / 3
            canvas.rect(MARGIN, top, w, h, ("empty", "clear", "sync", "control", "data")[i])
            y = top + (h if i > 2 else h - 14)
            canvas.line((MARGIN + w, y), (WIDTH - 330, y))
            canvas.text(WIDTH - 322, y + 5, name, FONT, "start")
        return top + 560 * 2 / 3


def subheader_sector(name, *tail):
    """Returns the strip of a mode 2 sector with a subheader."""
    return Strip(name, [Part("Sync\n12", 1, "sync"), Part("Header\n4", 1, "control"), Part("Subheader\n8", 1.35, "control"), *tail])


CD = [
    Strips(
        "cd-disc-areas", "The areas of a 120 mm CD, from the centre to the outer side",
        Strip("", [
            Part("Hole", 1.2, "clear", "0"), Part("", 0.8, "empty", "15 mm"), Part("Clamping area", 1.4, "empty", "26 mm"), Part("", 0.8, "empty", "33 mm"),
            Part("Lead-in", 1.2, "control", "46 mm"), Part("Program area", 5, "data", "50 mm"), Part("Lead-out", 1.2, "control", "116 mm"),
        ], end="120 mm"),
        note="The numbers are diameters. The areas are not to scale. The lead-out starts after the last track, so it can start before 116 mm.",
    ),
    Strips(
        "cd-channel-frame", "A channel frame: 588 channel bits",
        Strip("Before the channel code: 33 symbols of 8 bits", [
            Part("Control\n1", 1, "control"), Part("Data\n12", 3, "data"), Part("Q parity\n4", 1.4, "parity"), Part("Data\n12", 3, "data"), Part("P parity\n4", 1.4, "parity"),
        ]),
        Strip("On the disc", [
            Part("Sync\n24", 1.3, "sync"), Part("M\n3", 0.5, "empty"), Part("Control\n14", 1.3, "control"), Part("M\n3", 0.5, "empty"), Part("Symbol 1\n14", 1.4, "data"), Part("M\n3", 0.5, "empty"),
            Part("Symbol 2\n14", 1.4, "data"), Part("M\n3", 0.5, "empty"), Part("…", 1.6, "empty"), Part("Symbol 32\n14", 1.6, "parity"), Part("M\n3", 0.5, "empty"),
        ]),
        note="M = merging bits. The numbers in the lower strip are channel bits.",
    ),
    Section("cd-section", "A section: 98 channel frames with one control symbol each"),
    Flow(
        "cd-circ", "The CIRC encoder",
        {
            "in": (0, 0, "24 bytes of audio", "data"), "swap": (1, 0, "Delay the even samples by 2 frames", "control"),
            "c2": (2, 0, "C2 encoder\n(28, 24)", "parity"), "long": (3, 0, "Delay symbol n by 4 × n frames", "control"),
            "c1": (3, 1, "C1 encoder\n(32, 28)", "parity"), "short": (2, 1, "Delay each second symbol by 1 frame", "control"),
            "invert": (1, 1, "Invert the parity symbols", "control"), "out": (0, 1, "32 symbols to the channel code", "data"),
        },
        [("in", "swap", "24"), ("swap", "c2", "24"), ("c2", "long", "28"), ("long", "c1", "28"), ("c1", "short", "32"), ("short", "invert", "32"), ("invert", "out", "32")],
        note="A decoder does the steps in the opposite order. The number at an arrow is the number of symbols.",
    ),
    Strips(
        "cd-rom-sectors", "The sectors of a CD: 2352 bytes each",
        Strip("Audio", [Part("588 stereo samples: 2352 bytes", 1, "data")]),
        Strip("Mode 1", [
            Part("Sync\n12", 1, "sync"), Part("Header\n4", 1, "control"), Part("User data\n2048", 6.05, "data"), Part("EDC\n4", 0.8, "parity"), Part("Zero\n8", 0.8, "empty"),
            Part("P parity\n172", 1.2, "parity"), Part("Q parity\n104", 1.2, "parity"),
        ]),
        Strip("Mode 2", [Part("Sync\n12", 1, "sync"), Part("Header\n4", 1, "control"), Part("User data\n2336", 10.05, "data")]),
        subheader_sector("Mode 2, form 1", Part("User data\n2048", 5.5, "data"), Part("EDC\n4", 0.8, "parity"), Part("P parity\n172", 1.2, "parity"), Part("Q parity\n104", 1.2, "parity")),
        subheader_sector("Mode 2, form 2", Part("User data\n2324", 7.9, "data"), Part("EDC\n4", 0.8, "parity")),
        left=100, note="The numbers are bytes. The fields are not to scale.",
    ),
    ShiftRegister(
        "cd-rom-scrambler", "The scrambler of a CD-ROM", (1, 0), False, (0,),
        "The register starts with r0 = 1 and all other bits 0. The first scramble bit goes with the least significant bit of byte 12.",
    ),
    ParityBlock(
        "cd-rom-parity", "The parity of a CD-ROM sector, for one half of each word",
        "Header, user data, EDC and zero bytes\n24 rows × 43 columns", "Q parity\n2 columns × 26 diagonals", "P parity: 2 rows × 43 columns", "",
    ),
    Strips(
        "cd-i-track", "Track 1 of a CD-i disc",
        Strip("", [
            Part("Message sectors", 1.6, "empty", "−150"), Part("Disc label", 1, "control", "16"), Part("Message sectors, 2250 or more", 2, "empty"),
            Part("Path table, directories, files and empty sectors", 3.4, "data"), Part("Message sectors, 2250 or more", 2, "empty"),
        ]),
        note="The numbers are blocks. The last message sectors are necessary only if audio tracks follow.",
    ),
    Strips(
        "cd-r-areas", "The areas of a CD-R, from the centre to the outer side",
        Strip("", [
            Part("PCA\ntest area", 1.8, "empty", "SLI − 00:35:65"), Part("PCA\ncount area", 1.6, "empty", "SLI − 00:15:05"), Part("PMA", 1.4, "control", "SLI − 00:13:25"), Part("Lead-in", 1.2, "control", "SLI"),
            Part("Program area", 3.5, "data", "00:00:00"), Part("Lead-out", 1.2, "control", "SLO or before"),
        ]),
    ),
    Strips(
        "cd-r-packets", "Packets in a track",
        Strip("Track", [Part("Packet 1", 1, "data"), Part("Packet 2", 1, "data"), Part("Packet 3", 1, "data"), Part("…", 0.5, "empty")]),
        Strip("One packet", [
            Part("Link\n101", 1, "layer"), Part("Run-in 1\n100", 1.05, "control"), Part("Run-in 2\n011", 1.05, "control"), Part("Run-in 3\n010", 1.05, "control"), Part("Run-in 4\n001", 1.05, "control"),
            Part("User data blocks\n000", 3, "data"), Part("Run-out 1\n111", 1.15, "control"), Part("Run-out 2\n110", 1.15, "control"),
        ], (1, 1)),
        note="The three digits are bits 7 to 5 of the mode byte. All parts have one block, but the user data has more.",
    ),
    Strips(
        "cd-r-sessions", "A disc with three sessions",
        Strip("Disc", [
            Part("PCA and PMA", 1, "empty"), Part("Session 1", 3, "data"), Part("Session 2", 3, "data"), Part("Session 3", 3, "data"),
        ]),
        Strip("Session 2", [Part("Lead-in\nTOC of session 2 and mode 5 items", 1.5, "control"), Part("Program area\nTracks of session 2", 2.5, "data"), Part("Lead-out\n30 s", 1, "control")], (2, 2)),
        note="Item B0h in each lead-in gives the start of the next program area. The lead-out of session 1 is longer: 1 min 30 s.",
    ),
    Strips(
        "video-cd-tracks", "The tracks of a Video CD",
        Strip("Disc", [
            Part("Lead-in", 0.8, "control"), Part("Track 1\nFiles and segments", 2, "control"), Part("Track 2\nMPEG", 1.6, "data"), Part("Track 3\nMPEG", 1.6, "data"), Part("…", 0.5, "empty"),
            Part("Audio tracks\n(optional)", 1.3, "empty"), Part("Lead-out", 0.8, "control"),
        ]),
        Strip("One MPEG track", [Part("Pause\n150 sectors", 1.2, "empty"), Part("Front margin\n15 or more", 1.2, "empty"), Part("MPEG stream", 4, "data"), Part("Rear margin\n15 or more", 1.2, "empty")], (2, 2)),
    ),
    Strips(
        "enhanced-cd-sessions", "The two sessions of an enhanced CD",
        Strip("Disc", [
            Part("Lead-in", 0.8, "control"), Part("Audio track 1", 1.2, "data"), Part("Audio track 2", 1.2, "data"), Part("…", 0.4, "empty"), Part("Lead-out", 0.8, "control"),
            Part("Lead-in", 0.8, "control"), Part("Data track\n(CD-ROM XA)", 2, "sync"), Part("Lead-out", 0.8, "control"),
        ]),
        Strip("Data track", [
            Part("Empty", 1, "empty", "0"), Part("Primary volume descriptor", 1.5, "control", "16"), Part("…", 0.6, "empty", "17"), Part("INFO.CDP", 1.2, "control", "75"), Part("Other files", 3, "data", "76"),
        ], (6, 6)),
        note="The numbers are sectors from the start of the data track. An audio player plays only session 1.",
    ),
    Resolutions("photo-cd-resolutions", "The resolutions of an Image Pac, to scale"),
    Strips(
        "photo-cd-image-pac", "The sectors of an Image Pac",
        Strip("File", [
            Part("Attributes", 1.3, "control", "0"), Part("Base/16", 1.2, "data", "4"), Part("Base/4", 1.2, "data", "23"), Part("Base", 1.6, "data", "96"), Part("4Base", 1.8, "sync", "385"), Part("16Base", 2.4, "sync", "E + 1"),
        ]),
        Strip("16Base", [Part("Line pointers", 1.3, "control", "E + 1"), Part("Huffman tables", 1.3, "control", "E + 12"), Part("Differences", 3, "data", "E + 14")], (5, 5)),
        note="The numbers are sectors. E is the end sector of 4Base. The green pictures are complete. 4Base and 16Base hold only the differences from the next smaller picture. Sectors 3, 22, 95, 384 and E have a copy of the attributes for simple players.",
    ),
    Stacks(
        "sacd-disc-types", "The three types of Super Audio CD",
        ("Single layer", False, [("Label", "empty"), ("Substrate, 0.6 mm", "clear"), ("High-density layer", "layer"), ("Substrate, 0.6 mm", "clear")]),
        ("Dual layer", False, [("Label", "empty"), ("Substrate, 0.6 mm", "clear"), ("High-density layer 1", "layer"), ("Spacer", "parity"), ("High-density layer 0", "layer"), ("Substrate, 0.6 mm", "clear")]),
        ("Hybrid", False, [("Label", "empty"), ("CD layer", "layer"), ("Substrate, 0.6 mm", "clear"), ("High-density layer", "layer"), ("Substrate, 0.6 mm", "clear")]),
        note="On a hybrid disc, the 650 nm laser reads the high-density layer. The 780 nm laser of a CD player goes through it and reads the CD layer. Not to scale.",
    ),
    Strips(
        "sacd-layout", "The layout of a Super Audio CD",
        Strip("Disc", [
            Part("File system", 1.2, "empty", "0"), Part("Not in this book", 1.2, "empty", "400"), Part("Master TOC × 3", 1.3, "control", "510"), Part("", 0.4, "empty", "540"), Part("2-channel area", 2.6, "data", "544"), Part("Multichannel area", 2.6, "data"),
        ]),
        Strip("One area", [Part("Area TOC 1", 1, "control"), Part("Audio sectors", 4, "data"), Part("Area TOC 2\n(copy)", 1, "control")], (4, 4)),
        note="The numbers are logical sectors.",
    ),
]

DVD = [
    Stacks(
        "dvd-disc-types", "The four types of DVD",
        ("Type A: DVD-5", False, [("Dummy substrate", "clear"), ("Adhesive", "empty"), ("Layer", "layer"), ("Substrate", "clear")]),
        ("Type B: DVD-10", True, [("Substrate", "clear"), ("Layer", "layer"), ("Adhesive", "empty"), ("Layer", "layer"), ("Substrate", "clear")]),
        ("Type C: DVD-9", False, [("Dummy substrate", "clear"), ("Layer 1", "layer"), ("Spacer", "parity"), ("Layer 0", "layer"), ("Substrate", "clear")]),
        ("Type D: DVD-18", True, [("Substrate", "clear"), ("Layer 0", "layer"), ("Spacer", "parity"), ("Layer 1", "layer"), ("Adhesive", "empty"), ("Layer 1", "layer"), ("Spacer", "parity"), ("Layer 0", "layer"), ("Substrate", "clear")]),
        note="Not to scale. In type C, the spacer can also be the adhesive.",
    ),
    Flow(
        "dvd-data-chain", "From user data to channel bits",
        {
            "main": (0, 0, "Main data\n2048 bytes", "data"), "frame": (1, 0, "Data frame\n2064 bytes", "data"), "scrambled": (2, 0, "Scrambled frame\n2064 bytes", "data"), "ecc": (3, 0, "ECC block\n208 × 182 bytes", "parity"),
            "recording": (2, 1, "16 recording frames\n13 × 182 bytes", "parity"), "sector": (1, 1, "Physical sector\n38 688 channel bits", "sync"), "disc": (0, 1, "Pits on the disc", "layer"),
        },
        [("main", "frame", "+ 16"), ("frame", "scrambled", ""), ("scrambled", "ecc", "× 16"), ("ecc", "recording", ""), ("recording", "sector", ""), ("sector", "disc", "")],
    ),
    DataFrame("dvd-data-frame", "A data frame: 12 rows of 172 bytes"),
    ShiftRegister("dvd-scrambler", "The scrambler of a DVD", (14, 10), True, tuple(range(8)), "Bits r7 to r0 give one byte. The register then shifts 8 times for the next byte."),
    ParityBlock(
        "dvd-ecc-block", "An ECC block and its recording frames",
        "16 scrambled frames\n192 rows × 172 bytes", "PI\n10 bytes", "PO: 16 rows", "PI of PO",
        [
            ("Rows 0 to 11", 50, "data"), ("PO row 0", 26, "parity"), ("Rows 12 to 23", 50, "data"), ("PO row 1", 26, "parity"), ("…", 48, "empty"),
            ("Rows 180 to 191", 50, "data"), ("PO row 15", 26, "parity"),
        ],
    ),
    SyncFrames("dvd-physical-sector", "A physical sector: 13 rows of two sync frames"),
    Strips(
        "dvd-lead-in", "The areas of a single-layer DVD",
        Strip("Disc", [Part("Lead-in", 2, "control"), Part("Data area", 4, "data", "30000h"), Part("Lead-out", 1, "control")]),
        Strip("Lead-in", [
            Part("Zeros", 1, "empty"), Part("Reference code\n32", 1.5, "sync", "2F000h"), Part("Buffer 1\n480", 1.2, "empty", "2F020h"), Part("Control data\n3072", 2, "control", "2F200h"), Part("Buffer 2\n512", 1.2, "empty", "2FE00h"),
        ], (0, 0), end="30000h"),
        note="The numbers in the boxes are sectors.",
    ),
    TrackPaths("dvd-track-paths", "The two track paths of a dual-layer DVD"),
    Strips(
        "dvd-r-borders", "A DVD-R with two borders",
        Strip("Disc", [
            Part("PCA", 0.7, "empty"), Part("RMA", 0.7, "control"), Part("Lead-in", 1, "control"), Part("Data", 2.2, "data"), Part("Border-out", 1.2, "parity"), Part("Border-in", 1.2, "parity"),
            Part("Data", 2.2, "data"), Part("Border-out", 1.2, "parity"), Part("Lead-out", 1, "control"),
        ]),
        note="A border-out and the next border-in make a border zone. The first border zone is larger than the others.",
    ),
    Strips(
        "dvd-plus-r-sessions", "The sessions of a DVD+R",
        Strip("First", [Part("Lead-in", 1.2, "control"), Part("Data", 5, "data"), Part("Closure\n1024", 1.2, "parity")]),
        Strip("Middle", [Part("Intro\n1024", 1.2, "parity"), Part("Data", 5, "data"), Part("Closure\n1024", 1.2, "parity")]),
        Strip("Last", [Part("Intro\n1024", 1.2, "parity"), Part("Data", 5, "data"), Part("Lead-out", 1.2, "control")]),
        left=80, note="The sessions follow each other on the disc. The numbers are sectors.",
    ),
    Strips(
        "dvd-file-system-layout", "The layout of a UDF bridge disc",
        Strip("", [
            Part("Zeros", 0.8, "empty", "0"), Part("ISO 9660 descriptors", 1.4, "sync", "16"), Part("BEA01\nNSR02\nTEA01", 0.9, "control"), Part("Volume descriptors", 1.4, "control", "32"), Part("Copy", 0.8, "control"),
            Part("Anchor", 1, "layer", "256"), Part("UDF partition\nFolders and files", 3, "data", "257"), Part("Anchor", 1, "layer", "N"),
        ], height=60),
        note="The numbers are sectors. Both file systems use the same file data.",
    ),
    Flow(
        "dvd-file-system-path", "How a reader finds a file",
        {
            "anchor": (0, 0, "Anchor\nSector 256", "layer"), "sequence": (1, 0, "Volume descriptor sequence", "control"), "partition": (2, 0, "Partition descriptor\nStart of the partition", "control"),
            "logical": (2, 1, "Logical volume descriptor", "control"), "set": (3, 1, "File set", "control"),
            "root": (3, 2, "File entry of the root folder", "sync"), "names": (2, 2, "Root folder: a list of names", "data"), "entry": (1, 2, "File entry of the file", "sync"), "data": (0, 2, "Data of the file", "data"),
        },
        [("anchor", "sequence", ""), ("sequence", "partition", ""), ("sequence", "logical", ""), ("logical", "set", ""), ("set", "root", ""), ("root", "names", ""), ("names", "entry", ""), ("entry", "data", "")],
        note="Addresses in the partition count from its start. For a file in a folder, do the last steps again for each folder.",
    ),
    Strips(
        "dvd-video-structure", "From the disc to a pack",
        Strip("Files of VIDEO_TS", [Part("VMG\nThe disc", 1.2, "control"), Part("VTS 01", 2.4, "data"), Part("VTS 02", 2.4, "data"), Part("…", 0.6, "empty")]),
        Strip("One title set", [Part("IFO\nTables", 1, "control"), Part("Menu VOB\n(optional)", 1.3, "empty"), Part("Title VOB files", 4, "data"), Part("BUP\nCopy", 1, "control")], (1, 1)),
        Strip("Title stream", [Part("VOB 1", 2, "data"), Part("VOB 2", 3, "data"), Part("VOB 3", 2, "data")], (2, 2)),
        Strip("One VOB", [Part("Cell 1", 2, "data"), Part("Cell 2", 2, "data"), Part("Cell 3", 2, "data")], (1, 1)),
        Strip("One cell", [Part("VOBU", 1, "data"), Part("VOBU", 1, "data"), Part("VOBU", 1, "data"), Part("VOBU", 1, "data"), Part("…", 0.5, "empty")], (1, 1)),
        Strip("One VOBU", [Part("NAV", 1, "control"), Part("Video", 1, "data"), Part("Video", 1, "data"), Part("Audio", 1, "sync"), Part("Video", 1, "data"), Part("Sub-picture", 1.3, "parity"), Part("Video", 1, "data"), Part("…", 0.6, "empty")], (1, 1)),
        note="Each box of the lowest strip is one pack: one sector of 2048 bytes.",
    ),
    Flow(
        "dvd-video-pgc", "How a program chain plays",
        {
            "pre": (0, 0, "Pre commands", "control"), "cell": (1, 0, "Play a cell", "data"), "still": (2, 0, "Still time of the cell", "empty"), "command": (3, 0, "Cell command", "control"),
            "wait": (3, 1, "Still time of the PGC", "empty"), "post": (2, 1, "Post commands", "control"), "next": (1, 1, "Next PGC, or stop", "sync"),
        },
        [("pre", "cell", ""), ("cell", "still", ""), ("still", "command", ""), ("command", "wait", "After the last cell"), ("wait", "post", ""), ("post", "next", "")],
        note="The PGC does the three steps at the top right for each cell. A link or a jump command stops the sequence.",
    ),
    Strips(
        "dvd-video-nav-pack", "A navigation pack: 2048 bytes",
        Strip("", [
            Part("Pack header", 1, "sync", "000"), Part("System header", 1, "sync", "00E"), Part("Packet header", 1, "control", "026"), Part("PCI\nMenus and times", 2.6, "data", "02D"), Part("Packet header", 1, "control", "400"),
            Part("DSI\nSearch and angles", 2.6, "data", "407"),
        ], end="800"),
        note="The numbers are hexadecimal positions.",
    ),
    Strips(
        "dvd-video-angles", "An interleaved block with three angles",
        Strip("On the disc", [Part(f"Angle {a}\nunit {u}", 1, role) for u in (1, 2, 3) for a, role in ((1, "data"), (2, "sync"), (3, "parity"))]),
        Strip("What the player reads for angle 2", [Part("", 1, "empty") if a != 2 else Part(f"Angle 2\nunit {u}", 1, "sync") for u in (1, 2, 3) for a in (1, 2, 3)]),
    ),
    Strips(
        "dvd-audio-structure", "From the disc to a pack",
        Strip("Files of AUDIO_TS", [Part("SAMG\nTrack list", 1.2, "control"), Part("AMG\nTitles", 1.2, "control"), Part("Still pictures\n(optional)", 1.4, "empty"), Part("ATS 01", 2, "data"), Part("ATS 02", 2, "data"), Part("…", 0.5, "empty")]),
        Strip("One title set", [Part("IFO\nTables", 1, "control"), Part("AOB files", 5, "data"), Part("BUP\nCopy", 1, "control")], (3, 3)),
        Strip("Audio", [Part("Pack 1", 1, "data"), Part("Pack 2", 1, "data"), Part("Pack 3", 1, "data"), Part("…", 0.5, "empty")], (1, 1)),
        Strip("One pack", [Part("Pack header\n14", 1.2, "sync"), Part("Packet header", 1.2, "sync"), Part("Private header", 1.2, "control"), Part("Audio\nTo the end of the sector", 4, "data")], (1, 1)),
        note="The first pack also has a system header of 18 bytes after the pack header.",
    ),
]


def main():
    """Writes or checks all diagrams. Returns the exit code."""
    folder = Path(__file__).resolve().parent
    check = "--check" in sys.argv[1:]
    old = []
    for diagram in CD + DVD:
        path = folder / f"{diagram.name}.svg"
        text = diagram.svg()
        if not path.exists() or path.read_text(encoding="utf-8") != text:
            old.append(path.name)
            if not check:
                path.write_text(text, encoding="utf-8", newline="\n")
    print(f"{len(CD + DVD)} diagrams, {len(old)} {'not up to date' if check else 'written'}: {' '.join(old)}")
    return 1 if check and old else 0


if __name__ == "__main__":
    sys.exit(main())
