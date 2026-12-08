# dc_ui

`dc_ui` is layer 4 of core: the DeckCast UI toolkit. All five products use it for their windows and controls. It uses only `dc_base` from core. Libraries in layers 1 to 3 never use it.

This is milestone U1, part 1: drawing, text, the widget tree, layout, input, focus and the first widgets. The look comes from the Widget set boards of the DeckCast brand canvas. The native window backends (Win32, Cocoa, X11, then Wayland) and the GPU surfaces come in the next parts. Until then, the toolkit renders with the CPU into memory.

## Libraries

| Library | Licence | Job |
| --- | --- | --- |
| ThorVG 1.1.4 | MIT | Draws shapes, paths, strokes and clips. The CPU engine now; the WebGPU engine later |
| FreeType | FreeType Licence | Reads the font and gives the glyph outlines |
| HarfBuzz | MIT | Shapes the text: picks the glyphs and their positions |
| stb_image, stb_image_write | Public domain or MIT | Reads and writes PNG files for the golden-image tests |
| Archivo | SIL OFL 1.1 | The built-in font, with a weight axis (100 to 900) and a width axis (62% to 125%) |

The build always compiles ThorVG from source (`cmake/ThorVG.cmake`). The vcpkg port does not let us choose the render engines, and the golden-image tests need the same ThorVG options on every platform. FreeType, HarfBuzz and stb come from vcpkg, or from `FetchContent` with `DC_FETCH_DEPS=ON`.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/ui/geometry.hpp` | `Point`, `Size`, `Rect` and `Insets`, in logical pixels |
| `deckcast/ui/color.hpp` | `Color`: sRGB with alpha |
| `deckcast/ui/theme.hpp` | `Theme`, `Palette`, `Metrics`, `Product` and `Mode`: the design tokens |
| `deckcast/ui/path.hpp` | `Path`: lines, cubic curves, rectangles, circles and arcs |
| `deckcast/ui/font.hpp` | `Font`, `TextStyle`, `TextRun`: fonts and shaped text |
| `deckcast/ui/painter.hpp` | `Painter`: the drawing interface of the widgets |
| `deckcast/ui/surface.hpp` | `SoftwareSurface`: renders with the CPU into memory |
| `deckcast/ui/image.hpp` | `Image`, `read_png`, `write_png`, `compare_images` |
| `deckcast/ui/event.hpp` | `PointerEvent`, `KeyEvent`, `Key`, `Modifiers` |
| `deckcast/ui/context.hpp` | `Context`: the theme, the font, the frame time and the repaint flags |
| `deckcast/ui/widget.hpp` | `Widget`: the base class, and `Role` for screen readers |
| `deckcast/ui/root.hpp` | `Root`: the top of a widget tree. It sends the events and owns the focus |
| `deckcast/ui/layout.hpp` | `Stack` (rows and columns), `Grid`, `Spacer` and `Card` |
| `deckcast/ui/label.hpp` | `Label` and the text roles |
| `deckcast/ui/icon.hpp` | `Icon` and `draw_icon` |
| `deckcast/ui/button.hpp` | `Button`, `ToggleButton`, `IconButton` and `Pad` |
| `deckcast/ui/choice.hpp` | `CheckBox`, `RadioGroup` and `SegmentedControl` |
| `deckcast/ui/value.hpp` | `Slider`, `Knob` and `Fader` (channel, tempo and crossfader) |
| `deckcast/ui/meter.hpp` | `LevelMeter` and `ProgressBar` |
| `deckcast/ui/ui.hpp` | All of the headers above |

## Use

A window backend owns one `Root`. It sends the events to the root, calls `tick` once per display frame, and paints when `needs_repaint()` is true:

```cpp
dc::ui::Root root(dc::ui::Theme::make(dc::ui::Product::floor, dc::ui::Mode::dark));
auto& row = root.set_content(std::make_unique<dc::ui::Stack>(dc::ui::Axis::horizontal, 10));
auto& play = row.emplace<dc::ui::IconButton>(dc::ui::Icon::play, true);
play.on_click([] { /* start the deck */ });
auto& meter = row.emplace<dc::ui::LevelMeter>(2);

root.layout({800, 600});
// The audio thread: meter.set_peak(0, peak_left); meter.set_peak(1, peak_right);
// The UI thread, once per frame:
if (root.tick(seconds_now)) {
    dc::ui::SoftwareSurface surface({800, 600}, 2.0f);
    root.paint(surface.begin());
    surface.end();
}
```

## Units and scale

All positions and sizes are in logical pixels. At 100% scale, one logical pixel is one physical pixel. At 200% scale, it is two. The surface applies the scale; widgets do not see it. Text and shapes are vectors, so they are sharp at all scales.

## Themes

`Theme::make(product, mode)` gives the tokens of a product in dark or light mode:

- Dark mode uses the brand neutrals (Night, Deck, Vinyl, Groove, Cream) and the bright product color.
- Light mode uses Cream for the page, white for cards and the ink product color, so that text on the accent stays readable.
- The level meter colors (mint, amber, red) are the same in both modes.

The values come from the Widget set boards. `tests/theme_test.cpp` checks them.

## Text

`Font::builtin()` gives Archivo. `Font::shape` shapes one line with HarfBuzz and caches the result. `TextStyle` sets the size, the weight (100 to 900), the width (62 to 125) and tabular digits. Use tabular digits for numbers that change, such as times and BPM, so that the text does not move.

The glyph outlines come from FreeType in font units, with the variable-font axes applied, and are cached. The painter scales them to the text size. A `Font` is not thread-safe: use it from the UI thread only.

Line breaking, text fields and input methods (IME) come in milestone U2.

## Widgets

| Widget | Mockup card | Input |
| --- | --- | --- |
| `Button` | Button | Click, Space, Enter |
| `ToggleButton` | Toggle button | Click, Space, Enter. Lit when on |
| `IconButton` | Icon button | Click, Space, Enter |
| `Pad` | Performance pads, Desk buttons | Click, Space, Enter |
| `CheckBox` | Checkbox and radio | Click, Space, Enter |
| `RadioGroup` | Checkbox and radio | Click, arrow keys |
| `SegmentedControl` | Segmented control | Click, Left and Right |
| `Slider` | Slider | Drag, arrow keys, Page Up, Page Down, Home, End |
| `Knob` | Knob | Vertical drag (200 px for the full range, 2000 px with Shift), wheel, keys, double click for the default |
| `Fader` | Channel fader, Tempo fader, Crossfader | Drag the cap, press the track to jump, wheel, keys, double click for the default |
| `LevelMeter` | Level meter | None |
| `ProgressBar` | Progress list | None |
| `Label` | All cards | None |
| `Card` | All cards | None |

Each widget gives a `Role`, a name and a value for screen readers. The AccessKit bridge that sends them to the operating system comes with the native backends.

## Input and focus

`Root::dispatch` sends a pointer event to the deepest visible widget under the pointer. If that widget does not use the event, its parent gets it, and so on. When the left button goes down, the widget gets the pointer capture until the button goes up, so a drag continues outside the widget.

A pointer press gives the focus to the nearest focusable widget. Tab and Shift+Tab move the focus in tree order and skip disabled and hidden widgets. The focus ring shows only after a keyboard focus change.

A disabled widget and its children get no input, and draw in the disabled colors.

## Real-time use

`LevelMeter::set_peak` is the only function that is safe on the audio thread. It uses one atomic value for each channel and does not lock or allocate. The UI thread reads the peaks in `Root::tick`, holds the highest value, and lets it fall at 24 dB per second. All other functions are for the UI thread only.

The meter has 20 segments: 14 green segments from -48 dBFS to -12 dBFS, 4 amber segments to -3 dBFS and 2 red segments to 0 dBFS.

## Golden-image tests

`tests/golden_test.cpp` renders each card of `tests/gallery.cpp` with the CPU renderer and compares it with a PNG file in `tests/golden`:

- Every card in dark Floor and in light Ripper.
- The Button and Knob cards at 200% scale.
- The Button card in the dark accent of the other products.

A pixel is different when one channel differs by more than 48. A test fails when more than 0.4% of the pixels are different. Small differences at anti-aliased edges are normal between compilers, CPUs and library versions.

When a test fails, the test writes the new image and a difference image (red pixels are different) to `golden-failures/` in the test folder. CI uploads this folder.

To make new golden images after an intended change:

```sh
DC_UI_UPDATE_GOLDEN=1 build/<preset>/libs/ui/dc_ui_tests --gtest_filter='Gallery/*'
```

Look at each new PNG file before you commit it.

## Benchmarks

`bench/ui_bench.cpp` measures:

| Benchmark | Measures |
| --- | --- |
| `BM_ShapeCached` | A shaped-text cache lookup |
| `BM_ShapeUncached` | Shaping a line with HarfBuzz |
| `BM_GlyphOutlines` | Loading 26 glyph outlines of a variable-font instance from FreeType |
| `BM_LayoutGallery` | Measuring and placing all gallery cards |
| `BM_PointerMove` | Hit testing and hover changes |
| `BM_MeterTick` | One frame of 16 stereo meters |
| `BM_PaintGallery` | Building the ThorVG scene of all gallery cards |
| `BM_RenderGallery1080p` | Rendering all gallery cards with the CPU at 1920 × 1080 |
| `BM_RenderCard/1`, `/2` | Rendering one card at 100% and 200% |
