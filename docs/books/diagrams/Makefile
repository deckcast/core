# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The DeckCast authors
#
# Makes the SVG files of the books from the LaTeX files in this folder. README.md describes how to use it.
#   make         makes the SVG files that are older than their LaTeX files. "make -j" is faster
#   make clean   deletes the files between LaTeX and SVG

BUILD  := build
SOURCE := $(wildcard *.tex)
SVG    := $(SOURCE:%.tex=../images/%.svg)

all: $(SVG)

# LaTeX stops at an error. A text that is wider than its box is also an error. The text becomes outlines, so that
# the picture is the same without the fonts.
../images/%.svg: %.tex discbook.sty | $(BUILD)
	@latex -interaction=nonstopmode -halt-on-error -output-directory=$(BUILD) $< > $(BUILD)/$*.out || { tail -n 20 $(BUILD)/$*.out; exit 1; }
	@! grep -A 3 "^Overfull" $(BUILD)/$*.log
	@dvisvgm --verbosity=3 --no-fonts --exact-bbox --bbox=papersize --precision=2 --output=$@ $(BUILD)/$*.dvi
	@echo "$@"

$(BUILD):
	@mkdir -p $@

clean:
	rm -rf $(BUILD)

.PHONY: all clean
