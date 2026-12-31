# dc_ui

`dc_ui` is layer 4 of core: the DeckCast UI toolkit. All five products use it for their windows and controls. It uses only `dc_base` from core. Libraries in layers 1 to 3 never use it.

This is milestone U1: drawing, text, the widget tree, layout, input, focus, the first widgets, and native windows on Windows (Win32), macOS (Cocoa) and Linux (X11 and Wayland). The look comes from the Widget set boards of the DeckCast brand canvas. A window renders with the GPU through OpenGL 3.3 on Windows and Linux, and with the CPU renderer on macOS and on systems with no hardware OpenGL. Screen readers read the windows through AccessKit. The WebGPU surfaces (Metal on macOS) come in a next part.

## Libraries

| Library | Licence | Job |
| --- | --- | --- |
| ThorVG 1.1.4 | MIT | Draws shapes, paths, strokes and clips. The CPU and OpenGL engines now; the WebGPU engine later |
| FreeType | FreeType Licence | Reads the font and gives the glyph outlines |
| HarfBuzz | MIT | Shapes the text: picks the glyphs and their positions |
| stb_image, stb_image_write | Public domain or MIT | Reads and writes PNG files for the golden-image tests |
| Archivo | SIL OFL 1.1 | The built-in font, with a weight axis (100 to 900) and a width axis (62% to 125%) |
| Xlib (libX11) | MIT | The X11 window backend. It comes from the operating system, not from vcpkg |
| libwayland, wayland-protocols, xkbcommon | MIT | The Wayland window backend and its keyboard. They come from the operating system, not from vcpkg |
| libdbus | AFL 2.1 or GPL 2.0 or later | The FileChooser portal on Linux. `dc_ui` loads `libdbus-1.so.3` at run time, so the build does not need it and the program runs without it |
| AccessKit C 0.24.0 | MIT or Apache-2.0 | The screen reader adapters: UI Automation, NSAccessibility and AT-SPI. CMake downloads the prebuilt static libraries of the release and checks their SHA-256 hash, so the build needs no Rust toolchain |

The build always compiles ThorVG from source (`cmake/ThorVG.cmake`). The vcpkg port does not let us choose the render engines, and the golden-image tests need the same ThorVG options on every platform. FreeType, HarfBuzz and stb come from vcpkg, or from `FetchContent` with `DC_FETCH_DEPS=ON`.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/ui/geometry.hpp` | `Point`, `Size`, `Rect` and `Insets`, in logical pixels |
| `deckcast/ui/color.hpp` | `Color`: sRGB with alpha |
| `deckcast/ui/theme.hpp` | `Theme`, `Palette`, `Metrics`, `Product` and `Mode`: the design tokens. `ColorToken` and `ColorOverrides`: colors that replace theme colors |
| `deckcast/ui/theme_file.hpp` | Theme color files: read, write and load the colors that a user chose, for all apps or for one app |
| `deckcast/ui/path.hpp` | `Path`: lines, cubic curves, rectangles, circles and arcs |
| `deckcast/ui/font.hpp` | `Font`, `TextStyle`, `TextRun`: fonts and shaped text |
| `deckcast/ui/painter.hpp` | `Painter`: the drawing interface of the widgets |
| `deckcast/ui/surface.hpp` | `SoftwareSurface`: renders with the CPU into memory |
| `deckcast/ui/image.hpp` | `Image`, `decode_image`, `scale_image`, `read_png`, `write_png`, `compare_images` |
| `deckcast/ui/image_view.hpp` | `ImageView` and `ImageFit`: a picture, such as an album cover |
| `deckcast/ui/qr_view.hpp` | `QrView`: a QR code that a phone can read, for example the address of a page |
| `deckcast/ui/access.hpp` | `AccessNode`, `AccessUpdate`, `AccessTracker`, `AccessRequest`, `make_access_tree` |
| `deckcast/ui/event.hpp` | `PointerEvent`, `KeyEvent`, `CompositionEvent`, `FileDropEvent`, `Key`, `Modifiers` |
| `deckcast/ui/context.hpp` | `Context`: the theme, the font, the frame time and the repaint flags |
| `deckcast/ui/widget.hpp` | `Widget`: the base class, and `Role` for screen readers |
| `deckcast/ui/root.hpp` | `Root`: the top of a widget tree. It sends the events and owns the focus and the popups |
| `deckcast/ui/layout.hpp` | `Stack` (rows and columns), `Grid`, `Spacer` and `Card` |
| `deckcast/ui/label.hpp` | `Label` and the text roles |
| `deckcast/ui/icon.hpp` | `Icon` and `draw_icon` |
| `deckcast/ui/button.hpp` | `Button`, `ToggleButton`, `IconButton` and `Pad` |
| `deckcast/ui/choice.hpp` | `CheckBox`, `RadioGroup` and `SegmentedControl` |
| `deckcast/ui/value.hpp` | `Slider`, `Knob` and `Fader` (channel, tempo and crossfader) |
| `deckcast/ui/meter.hpp` | `LevelMeter` and `ProgressBar` |
| `deckcast/ui/deck.hpp` | `ScrollingWaveform`, `OverviewStrip`, `PositionBar`, `Platter`, `CrossfadeCurve`, `TransportButton`, and the track data |
| `deckcast/ui/text_wrap.hpp` | `wrap_text`, `TextLine` and `line_height` |
| `deckcast/ui/editable_text.hpp` | `EditableText`: the base class of the text fields (text, caret, selection, clipboard keys, input method, caret blink) |
| `deckcast/ui/text_area.hpp` | `TextArea`: several lines of text that the user can edit |
| `deckcast/ui/lyrics.hpp` | `LyricsView`, `LyricLine` and `LyricWord` |
| `deckcast/ui/question.hpp` | `QuestionView` and `paint_question`: a quiz question for the screens of a room |
| `deckcast/ui/text_field.hpp` | `TextField`: one line of text that the user can edit |
| `deckcast/ui/schedule.hpp` | `Date`, `ScheduleEvent`, `MonthCalendar`, `DatePicker`, `TimeGrid` and `AgendaList` |
| `deckcast/ui/scroll.hpp` | `ScrollView`: an area that scrolls its content |
| `deckcast/ui/list.hpp` | `RowList` and `Tree` |
| `deckcast/ui/table.hpp` | `Table`, `Column`, `TableModel` and `StringTableModel` |
| `deckcast/ui/containers.hpp` | `Toolbar`, `StatusBar`, `Panel`, `PanelGrip`, `GroupBox`, `Splitter` and `Notice` |
| `deckcast/ui/popup.hpp` | `Menu`, `MenuBar`, `Dropdown`, `Tooltip` and `Dialog` |
| `deckcast/ui/file_dialog.hpp` | `show_file_dialog`, `FileDialogOptions`, `FileFilter`, `FileDialog`, `FileBrowser`, `list_folder` and `file_places` |
| `deckcast/ui/window.hpp` | `App`, `Window` and `WindowOptions`: native windows and the event loop |
| `deckcast/ui/ui.hpp` | All of the headers above |

## Use

An `App` connects to the window system. Each `Window` owns a `Root`, sends it the events, runs the animations and paints it when it changes:

```cpp
auto app = dc::ui::App::create();
if (!app.ok()) {
    // No window system, for example on a server: app.error().message tells why.
}
auto window = app.value()->open_window({"Floor", {1280, 800}},
                                       dc::ui::Theme::make(dc::ui::Product::floor, dc::ui::Mode::dark));
auto& row = window.value()->root().set_content(std::make_unique<dc::ui::Stack>(dc::ui::Axis::horizontal, 10.0f));
row.emplace<dc::ui::IconButton>(dc::ui::Icon::play, true).on_click([] { /* start the deck */ });
return app.value()->run();
```

Without a window, for example in a test, use a `Root` and a `SoftwareSurface`. Send the events to the root, call `tick` once per frame, and paint when `needs_repaint()` is true:

```cpp
dc::ui::Root root(dc::ui::Theme::make(dc::ui::Product::floor, dc::ui::Mode::dark));
auto& row = root.set_content(std::make_unique<dc::ui::Stack>(dc::ui::Axis::horizontal, 10.0f));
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

## Windows and the event loop

The build selects the window backend with the CMake option `DC_UI_BACKEND`. The default, `auto`, selects `win32` on Windows and `cocoa` on macOS. On Linux and the BSDs, it builds X11 and Wayland when their development files are installed, and the app selects one when it starts:

- Wayland when `WAYLAND_DISPLAY` is set, and X11 when the Wayland connection fails (for example through Xwayland).
- `DC_UI_PLATFORM=x11` or `DC_UI_PLATFORM=wayland` selects one.

`x11` and `wayland` build only one of the two. With `none`, or with no development files, `App::create` fails with `ErrorCode::unsupported`.

| Backend | Shows a CPU frame with | GPU context | Scale from |
| --- | --- | --- | --- |
| `win32` | `SetDIBitsToDevice` | WGL | The DPI of the monitor (per-monitor DPI awareness on Windows 10 and later) |
| `cocoa` | A `CGImage` as the contents of the layer of the view | None yet | `backingScaleFactor` of the window |
| `x11` | `XPutImage` | GLX | The `Xft.dpi` resource, rounded to a quarter (96 dpi is 1) |
| Wayland | `wl_shm` buffers (XRGB8888) | None yet | The largest `wl_output` scale of the outputs that the window is on |

`App::run` runs the loop until all windows close. Each step:

1. Runs the functions from `App::post`.
2. Waits for events. When nothing animates, the wait has no limit, so an idle window uses no CPU. When a widget animates or a window is continuous, the wait stops at the next frame (60 frames per second).
3. Sends the events to the windows. A window that changes size paints at once, because Windows and macOS run their own loop while the user drags the window edge.
4. Calls the frame function of each window, runs `Root::tick`, and paints the windows that changed.

Rules for threads:

- Make the `App` and all windows on the main thread. On macOS, Cocoa requires this.
- `App::post` is safe on all threads. It adds a function to the queue and wakes the loop.
- `LevelMeter::set_peak` is safe on the audio thread, but it does not wake the loop. For live meters, call `Window::set_continuous(true)`.

Input:

- The window counts the clicks. Two presses of the same button within 0.5 seconds and 4 logical pixels give `clicks == 2`.
- Key events that no widget uses go to the function of `Window::set_on_key`, for application shortcuts.
- On macOS, Command sets `mod_control` and `mod_super`, so shortcuts such as Command+S and Control+S on other systems use the same test.

`examples/ui_demo` opens a window with all gallery cards and live meters. The cards scroll, and the search field shows only the cards whose name holds the text. When no widget uses the key, D changes between dark and light mode, 1 to 7 select the product accent, and Esc closes the window.

The Wayland backend uses xdg-shell for the windows, xkbcommon for the key map, dead keys and Compose sequences, and its own key repeat with the rate of the compositor. It asks for a title bar with xdg-decoration. A compositor without that protocol, such as GNOME Shell and Weston, shows the window with no title bar; client-side decorations come later. The clipboard is the `wl_data_device` selection, and text-input-v3 connects input methods.

The window tests (`tests/window_test.cpp`) use a fake window system for the loop, the resize, the close, the double click and `post`. One test opens a real window, and skips when the machine has no window system. CI runs the Linux tests on an Xvfb display, so that test opens a real X11 window there. The Wayland tests (`tests/wayland_test.cpp`) start a headless Weston with the Pixman renderer. They open a window, compare a screenshot of the compositor with the frame, and test the keyboard with the us and us-intl key maps.

## Renderers

Each window has a renderer. `WindowOptions::renderer` selects it, and `Window::renderer()` tells which one the window uses.

| Renderer | How it works | Where |
| --- | --- | --- |
| `gpu` | The ThorVG OpenGL engine draws into the back buffer of an OpenGL 3.3 core context, with 4x multisampling. | Windows (WGL) and Linux (GLX) |
| `cpu` | The ThorVG CPU engine draws into memory. The backend copies the frame to the window. | All systems |

With `automatic`, the default, a window uses the GPU when the driver has OpenGL 3.3 and renders with hardware. When the driver renders with the CPU (Mesa llvmpipe, GDI Generic, Microsoft Basic Render Driver), the window uses the CPU renderer of dc_ui, because it is faster: 19 ms against 60 ms for a full 1920 × 1080 frame of the gallery under Mesa llvmpipe. Set the environment variable `DC_UI_RENDERER` to `cpu` or `gpu` to override `automatic`, for example to find a driver problem.

The GL engine loads the GL library at run time (`libGL.so.1` on Linux, `opengl32.dll` on Windows). dc_ui does not link to it, so a system with no OpenGL still runs dc_ui with the CPU renderer. The CMake option `DC_UI_GL=OFF` builds dc_ui with no GL engine.

macOS deprecated OpenGL, so the Cocoa backend uses the CPU renderer until the WebGPU (Metal) part.

The test `Window.GpuFramesMatchTheCpuRenderer` renders each gallery card in a GPU window and compares the frame with the CPU renderer. Multisampled edges are a little different from the analytic edges of the CPU engine, so the limit is 3% of the pixels, against 0.4% for the golden images. Under Mesa llvmpipe, at most 1.5% of the pixels differ. The benchmark `BM_WindowFrame` measures full frames in a 1920 × 1080 window with each renderer.

## Units and scale

All positions and sizes are in logical pixels. At 100% scale, one logical pixel is one physical pixel. At 200% scale, it is two. The surface applies the scale; widgets do not see it. Text and shapes are vectors, so they are sharp at all scales.

`Window::set_mode` makes the window cover its display. `WindowMode::full_screen` removes the frame. `WindowMode::locked` also keeps the window in front and takes the system keys, as far as the system permits. `WindowMode::normal` gives the old place and size back. See [kiosk.md](../kiosk.md) for the limits of each system.

`Window::set_zoom` makes all content larger or smaller, for a user who wants larger text. The scale is then the scale of the system multiplied by the zoom. The native window keeps its size, so the content gets less space when the zoom is larger than 1.

## Themes

`Theme::make(product, mode)` gives the tokens of a product in dark or light mode:

- Dark mode uses the brand neutrals (Night, Deck, Vinyl, Groove, Cream) and the bright product color.
- Light mode uses Cream for the page, white for cards and the ink product color, so that text on the accent stays readable.
- The level meter colors (mint, amber, red) are the same in both modes.

The values come from the Widget set boards. `tests/theme_test.cpp` checks them.

### Mode of the system

`App::system_mode` gives the mode that the user chose in the system. `App::set_on_system_mode` sets a function that runs after each change. `Window::set_theme` changes the theme of a window and makes its title bar dark or light. `dc_app` does these steps for a program.

| System | Source of the mode | Title bar |
| --- | --- | --- |
| Windows | The app mode in **Settings > Personalization > Colors** | Dark from Windows 10 20H1 |
| macOS | The appearance in **System Settings > Appearance** | Dark or light |
| Linux | `org.freedesktop.appearance color-scheme` of the Settings portal, through libdbus | The window manager decides |

On a system that does not tell its mode, `system_mode` gives no value. This occurs on Linux with no desktop portal, and on Windows before 10.

### Custom theme colors

A user can change the colors of all DeckCast apps, or of one app. `ColorOverrides` holds the colors to change. `Theme::make(product, mode, overrides)` applies them.

The colors come in layers. A higher layer wins:

1. The built-in theme of the product.
2. The colors that the app code gives.
3. The system file `theme.ini`, for all users and all apps.
4. The user file `theme.ini`, for all apps of the user.
5. The user file `theme-<app>.ini`, for one app, for example `theme-label.ini`.

| Folder | Windows | macOS | Linux |
| --- | --- | --- | --- |
| System | `%ProgramData%\DeckCast` | `/Library/Application Support/DeckCast` | `/etc/deckcast` |
| User | `%APPDATA%\DeckCast` | `~/Library/Application Support/DeckCast` | `$XDG_CONFIG_HOME/deckcast` or `~/.config/deckcast` |

To load and use the colors:

```cpp
const dc::ui::ThemeColors colors = dc::ui::load_theme_colors(dc::ui::Product::label);
for (const auto& p : colors.problems) {
    std::fprintf(stderr, "%s:%d: %s\n", p.file.string().c_str(), p.line, p.message.c_str());
}
dc::ui::Root root(dc::ui::Theme::make(dc::ui::Product::label, dc::ui::Mode::dark, colors.colors));
```

The file format:

```ini
# Lines before a section are for both modes.
accent = #8844FF

[dark]
page = #050505
text = #EEE

[light]
page = #FAFAFA
```

- A line is `token = color`. The token names are the names of the `Palette` members, for example `text_muted`.
- A color is `#RGB`, `#RRGGBB` or `#RRGGBBAA`.
- Lines that start with `#` or `;` are comments.
- `[dark]` and `[light]` start the colors for one mode. `[all]` goes back to both modes. A color for one mode wins over the color for both modes in the same layer.
- In a higher layer, a color for both modes replaces the colors for both modes and for one mode below it.
- The reader ignores a bad line and adds it to `ThemeColors::problems`. A missing file is not a problem.

Two colors follow the accent. When a layer changes the accent and no layer changes `focus`, the focus ring takes the new accent. When no layer changes `on_accent`, the text on the accent becomes black or white, whichever has more contrast (WCAG 2).

`write_theme_colors` writes a file for a settings page. It writes a temporary file first and then renames it. `tests/theme_file_test.cpp` checks the format and the layers.

## Text

`Font::builtin()` gives Archivo. `Font::shape` shapes one line with HarfBuzz and caches the result. `TextStyle` sets the size, the weight (100 to 900), the width (62 to 125) and tabular digits. Use tabular digits for numbers that change, such as times and BPM, so that the text does not move.

The glyph outlines come from FreeType in font units, with the variable-font axes applied, and are cached. The painter scales them to the text size. A `Font` is not thread-safe: use it from the UI thread only.

The CPU renderer keeps finished text as bitmaps. A text run in one color, at one scale and at one of 4 × 4 subpixel positions becomes one bitmap, and later frames copy the bitmap in place of filling the glyph outlines again. A new run is put together from glyph masks, which the cache also keeps, so ThorVG fills a glyph outline only the first time the glyph shows at a size, a scale and a subpixel position. Each thread has one cache, which all its software surfaces share. The cache removes bitmaps that recent frames did not use when it holds more than 16 MB. The GPU renderer draws the outlines.

Line breaking is in [Several lines of text](#several-lines-of-text). Input methods and dead keys are in [Input methods and dead keys](#input-methods-and-dead-keys).

## Widgets

| Widget | Mockup card | Input |
| --- | --- | --- |
| `Button` | Button | Click, Space, Enter |
| `ToggleButton` | Toggle button | Click, Space, Enter. Lit when on |
| `IconButton` | Icon button | Click, Space, Enter |
| `Pad` | Performance pads, Desk buttons | Click, Space, Enter. `set_empty` gives the dashed look of an empty slot |
| `CheckBox` | Checkbox and radio | Click, Space, Enter |
| `RadioGroup` | Checkbox and radio | Click, arrow keys |
| `SegmentedControl` | Segmented control | Click, Left and Right |
| `Slider` | Slider | Drag, arrow keys, Page Up, Page Down, Home, End |
| `Knob` | Knob | Vertical drag (200 px for the full range, 2000 px with Shift), wheel, keys, double click for the default |
| `Fader` | Channel fader, Tempo fader, Crossfader | Drag the cap, press the track to jump, wheel, keys, double click for the default. `set_marks` adds a scale |
| `ScrollingWaveform` | Scrolling waveform | Drag to scrub, wheel to zoom, arrow keys (one beat), Page Up and Page Down (one bar), Home, End |
| `OverviewStrip` | Overview strip | Click or drag to jump, arrow keys, Home, End |
| `PositionBar` | Position bar | Click or drag to jump, arrow keys (5 seconds), Home, End |
| `Platter` | Platter | Drag around the center to scrub |
| `CrossfadeCurve` | Crossfade curve | None |
| `TransportButton` | Transport | Click, Space, Enter |
| `LevelMeter` | Level meter | None |
| `ProgressBar` | Progress list | None |
| `ImageView` | Images | None |
| `TextField` | Text field | Click, drag, double click (word), triple click (all), keys, clipboard |
| `ScrollView` | Scroll view | Wheel, scroll bar, Page Up, Page Down, Home, End, arrow keys |
| `Table` | Track table | Click, Shift+click, Ctrl+click, double click, keys, header click to sort, drag a header edge |
| `Tree` | Tree | Click, the arrow to expand, Left and Right, Up and Down |
| `Label` | All cards | None |
| `Card` | All cards | None |

Each widget gives a `Role`, a name and a value for screen readers. See [Accessibility](#accessibility).

## Accessibility

`make_access_tree` makes the accessibility tree of a root (`deckcast/ui/access.hpp`). The window is the root node, with the content and then the popups under it.

- Each widget has an `access_id` that stays the same for the life of the widget.
- `Widget::describe` fills the node: the role, the name, the value, the bounds, and the focusable, disabled and clickable states. A slider, knob or fader adds its number (0 to 1, with the key step). A check box or toggle button adds its toggle state. A modal dialog is a modal node.
- A widget with no role, no name and no focus, such as a layout stack, has no node. Its children go to the node of its parent.
- Hidden widgets are not in the tree.

`AccessTracker::update` gives the full tree first, and after that only the nodes that are new or changed, and the focus. `Root::perform` runs an `AccessRequest` from assistive technology: focus, click, increment, decrement, set value, or show the context menu. The default actions use the keys that the widget already handles (Space for click, Up and Down for the steps), so each widget works with no extra code. A modal popup blocks actions on the widgets below it, as it blocks input.

### Screen readers

Each window connects its tree to the screen readers of the system through AccessKit:

| System | Adapter | Screen readers |
| --- | --- | --- |
| Windows | UI Automation. The adapter subclasses the window before the window is shown. | Narrator, NVDA, JAWS |
| macOS | NSAccessibility. The adapter subclasses the content view. DeckCast windows use the class `DCWindow`, so that the focus forwarder of AccessKit changes only these windows. | VoiceOver |
| Linux and the BSDs (X11 and Wayland) | AT-SPI over D-Bus. X11 also gives the position of the window. Wayland does not tell it. | Orca |

The window does no tree work until a screen reader asks for the tree. Then:

1. AccessKit calls the activation handler, on its own thread on Linux. The handler marks the channel of the window active, wakes the event loop and gives a tree with only the window node.
2. On the next frame, the window sends the full tree. After each later frame that painted, it sends only the nodes that changed, and the focus.
3. A request from the screen reader, such as a click or a new slider value, goes into the channel and wakes the event loop. The window runs it with `Root::perform` on the UI thread before the next frame.
4. When the screen reader stops (Linux tells this), the window stops the updates.

The window node has the window title as its name, and the scale of the window as its transform, so the bounds of the other nodes stay in logical pixels. A label gives its text as the AccessKit value, which AccessKit reads as its name.

Set `DC_UI_ACCESSKIT=OFF` to build without the adapters. CMake also builds without them when the release has no library for the target, for example Linux on ARM. The tree, `AccessTracker` and `Root::perform` stay.

### File dialogs

`show_file_dialog` opens a file or folder dialog for a window, and `Window::show_file_dialog` does the same for a window from application code. It uses the dialog of the system when there is one, and a dialog made from `dc_ui` widgets when there is none:

| System | Dialog of the system | When there is none |
| --- | --- | --- |
| Windows | The common item dialog: `IFileOpenDialog` and `IFileSaveDialog` | COM cannot make the dialog |
| macOS | `NSOpenPanel` and `NSSavePanel`, as a sheet on the window | Never |
| Linux and the BSDs (X11 and Wayland) | The FileChooser portal of xdg-desktop-portal, over D-Bus | No libdbus, no session bus, or no portal service |

`FileDialogOptions` sets the mode (`open`, `save` or `folder`), the title, the text of the accept button, the start folder, the suggested file name, the filters and the choice of more than one file. Set `native` to false to always use the `dc_ui` dialog.

1. The window opens the dialog of the system in the next loop step, outside of event handling, because a modal dialog runs its own event loop. The portal request runs on a thread of its own.
2. The done function gets a `FileDialogResult` on the main thread: `chosen` with the paths, `cancelled`, or `failed` with a message. It does not run when the window closes first.
3. When the system reports `unavailable`, the `dc_ui` dialog opens in the window, with the same options.

The `dc_ui` dialog (`FileDialog` with a `FileBrowser` body) has a folder path field and an Up button, the places (home, the XDG user folders, the drives or volumes), the file list with sizes and times, the name field and the filter list. Folders come first, and names sort without case and with numbers by value ("Track 2" before "Track 10"). Enter or a double click opens a folder and accepts a file. In save mode it adds the extension of the filter to a name with no extension, and it asks before it replaces a file.

The macOS panels have no filter list: they allow the union of the extensions of all filters. The Wayland portal dialog has no parent window, because `dc_ui` does not export the surface with xdg-foreign yet.

## Text fields

`TextField` edits one line of UTF-8 text. The caret and the selection are byte offsets in the text. They stop only at the edges of HarfBuzz clusters, so a caret never splits a character or a combined mark.

- Left and Right move by one cluster. With Ctrl (Option on macOS), they move by one word. With Shift, they select.
- Home and End go to the start and the end of the text.
- Backspace and Delete remove the selection, or one cluster.
- Ctrl+A selects all. Ctrl+C, Ctrl+X and Ctrl+V use the clipboard (Command on macOS).
- Enter calls the `on_submit` function. With no function, the key goes to the parents, so that Enter clicks the accept button of a dialog. Each change of the text calls the `on_change` function.
- `set_masked(true)` makes a password field. The field shows one `*` for each character, and screen readers get the same stars. The caret stops at each character. A word move and a double click go to the whole text. Ctrl+C and Ctrl+X do not copy the text; paste and typing work.

When the text is wider than the field, the field scrolls the text so that the caret is visible. The caret blinks while the field has the focus. The field asks for a tick at the next blink with `Context::request_tick_at`, so the window does not draw frames between blinks.

Each window connects its widgets to the clipboard of the system: the CLIPBOARD selection on X11 (UTF8_STRING, with STRING as a fallback), CF_UNICODETEXT on Windows and the general pasteboard on macOS, and the `wl_data_device` selection on Wayland. With no window, or with `Context::set_clipboard` not set, the clipboard is a string in the process. On X11, a paste waits up to 500 ms for the program that owns the selection, and a selection that comes in INCR parts (more than about 256 KB) gives no text.

## Several lines of text

`wrap_text` breaks a text into lines that fit in a width. A line feed always starts a new line. Other lines break after a space or a hyphen, and a word that is too wide breaks between two glyph clusters. Spaces at the end of a line do not count in its width. `line_height` gives the distance between two baselines.

- `Label::set_wrap(true)` wraps a label in the width that its parent gives. Tooltips wrap at 280 logical pixels.
- `TextArea` is a field for several lines, such as the notes of an event. It has the keys of `TextField`, plus Up, Down, Page Up and Page Down. Enter adds a line break, and Ctrl+Enter calls the submit function. The field scrolls to keep the caret in view, and the wheel scrolls it. `set_rows` sets its height in lines. `set_read_only(true)` keeps the text: the field scrolls, selects and copies, and Enter goes to the parents.
- `TextField` and `TextArea` derive from `EditableText`. The base class keeps the text, the caret, the selection and the composed text, and gives the shared keys, the clipboard, the pointer actions and the caret blink. A derived field gives the caret stops (`offset_at_point`, `next_stop`, `previous_stop`) and changes the other rules with virtual functions: `editable`, `can_copy`, `paste_text`, `select_word_at`, `select_block`, `on_widget_key`, `on_enter`, `on_wheel`, `move_caret`, `text_replaced`, `text_edited` and `composition_changed`. Make a new text widget from `EditableText`, not from `Widget`.
- `LyricsView` shows the lyrics of Vox. Give it `LyricLine` values with timed words, and call `set_time` on each frame with the play position. The current line is large, and the sung words are in the product color. The next line is below it. Before a line that comes after a pause of 6 seconds or more, four dots count down the last 4 seconds.
- `QuestionView` shows a quiz question on a screen of a room: a count-down, then the question with two to four answers, then the right answer. Give it a `Question`, and call `set_time` on each frame. All sizes follow the size of the view. `paint_question` paints the same picture in a small preview.

## Input methods and dead keys

An input method (IME) composes text before it goes into the document. Examples are the reading of a Japanese word before the user picks the kanji, and the accent of a dead key before the letter. `TextField` and `TextArea` show the composed text at the caret with an underline in the accent color. The composed text is not part of `text()`, and it does not call `on_change`.

- A `CompositionEvent` gives the composed text and the caret in it, as a byte offset. An event with empty text ends the composition. The final text comes after it as a `KeyEvent` with text.
- The first composed text replaces the selection, as typed text does.
- A key without text, such as the keys that Windows sends to the input method, does nothing during a composition. A key that gets to the field ends the composition, and then acts as usual.
- A click in the field, or a focus change, drops the composed text and tells the input method to drop it too.

A widget that takes text gives `takes_text() = true` and its caret with `caret_rect`. The window turns the input method on only while such a widget has the focus, so the input method does not take the keys of shortcuts. After each frame, the window gives the caret to the input method, which shows its candidate window below the caret.

| System | Input methods | Dead keys |
| --- | --- | --- |
| Windows | IMM32: `WM_IME_COMPOSITION` gives the composed and the final text. dc_ui hides the composition window of Windows and places the candidate window. | `WM_DEADCHAR` shows the accent until the next `WM_CHAR`. |
| macOS | The view is an `NSTextInputClient`. `setMarkedText` gives the composed text and `insertText` the final text. | macOS sends the accent as marked text. |
| X11 | XIM with preedit callbacks, when the input method has them (IBus, Fcitx). Otherwise the input method shows its own window. | The local input method of Xlib keeps the dead key. The window shows the accent until the next key. |
| Wayland | text-input-v3: `preedit_string` gives the composed text and `commit_string` the final text. | The compose table of xkbcommon for the locale. The window shows the accent until the next key. |

To type a character by its Unicode code point:

- Linux (X11 and Wayland): press Ctrl+Shift+U, type the hexadecimal digits, and press Space or Enter. The field shows "u" and the digits as composed text. Backspace removes a digit and Esc stops. This is the same as in GTK and Qt. When IBus runs, IBus does this itself.
- Windows: hold Alt, press + on the number pad, type the hexadecimal digits, and release Alt. The field shows "U+" and the digits. Windows does not need the `EnableHexNumpad` registry value for this. The decimal Alt codes of Windows (Alt+0233 for "é") also work.
- macOS: use the Unicode Hex Input source of macOS. It sends the character through the input method.

The entry has at most six digits. Digits that are not a character, such as a surrogate or a value above U+10FFFF, give no text.

On X11, when the program keeps the C locale, dc_ui sets the character type to the locale of the user, because the input method loads the compose table of that locale. When the input method of `XMODIFIERS` is not running, dc_ui uses the local input method of Xlib.

## Scrolling

`ScrollView` shows one content widget in a smaller area and scrolls it vertically. Give the view a fixed height or a flex value. Otherwise it grows to the height of its content.

- The wheel scrolls smoothly: each frame closes most of the distance to the target position.
- The scroll bar shows only when the content is taller than the view. It gets wider when the pointer is on it. Drag the thumb, or press above or below it to move by one page.
- Page Up, Page Down, Home, End and the arrow keys scroll the view when the focused widget in it does not use them.
- When the keyboard moves the focus to a widget in the view, the view scrolls so that the widget is visible.

The view clips its content. Widgets outside the visible area are not painted, at any depth in the tree. When only the scroll position changes, the view moves its content without a new layout. Thus a frame costs the same for 100 rows and for 2000 rows.

## Lists and tables

`RowList` is the base of `Table` and `Tree`. It keeps the selection and the keyboard cursor, and scrolls its rows in a `ScrollView`. It paints only the rows in view, so a frame of a table with 100 000 rows costs the same as one with 20.

- A click selects one row. In a list with `SelectionMode::multiple`, Shift+click selects a range and Ctrl+click (Command on macOS) adds or removes one row.
- Up, Down, Page Up, Page Down, Home and End move the cursor. With Shift they select a range. Ctrl+A selects all rows.
- A double click or Enter calls the `on_activate` function, for example to load a track.

`Table` gets its rows from a `TableModel`. The table asks only for the cells in view, so the model can hold a whole library. `StringTableModel` holds rows of strings. It sorts numbers, percentages such as 42% and times such as 6:12 by value, and text without case. A click on a sortable header sorts by that column, and a second click reverses the order. Flex columns share the free width. Drag the right edge of a fixed column to change its width. A cell that is too wide ends with an ellipsis.

By default, a table has no grid lines. Call `set_grid_lines` to add them. `GridLines::horizontal` paints a line below each row. `GridLines::vertical` paints a line between each two columns, in the header and the rows. `GridLines::both` paints the two. The lines use the `line` color of the theme.

A cell can show a progress bar, for example the rip progress of each track in Dub. When `TableModel::cell_progress` gives a value from 0 to 1, the table paints a track and a fill in the cell, with the cell text, such as "64%", on the right. The fill uses the cell color from `cell_color` when there is one, for example green for a track that is done, and the product color when there is none. `StringTableModel::set_progress_column` shows a column of percentages as progress bars.

`Tree` shows `TreeNode` values, such as the crates of a library. Left collapses a node or goes to its parent. Right expands a node or goes to its first child.

## Dropping files

`Widget::on_drop_files` sets the function that gets the files that the user drags from a file manager or another program and drops on the widget or on a child. Root gives a drag to the nearest widget, from the widget under the pointer up, that has such a function and is enabled. While a drag is over that widget, `Widget::drop_hovered` is true and Root paints a ring of the product color around it. Set the function on the content widget to take files anywhere in the window. The function gets the paths of the files and folders. Check the types in the function: the drag does not tell the file names before the drop.

| Window system | Support |
| --- | --- |
| X11 | XDND version 5, with text/uri-list. The ring follows the pointer. The other program sees if a drop is possible. |
| Wayland | wl_data_device with text/uri-list and the copy action. The ring follows the pointer. |
| macOS | NSPasteboardTypeFileURL. The ring follows the pointer. |
| Windows | WM_DROPFILES. Windows sends no positions before the drop, so there is no ring, and Explorer shows that every place in the window takes files. |

## Opening files

`App::set_on_open_files` sets the function that gets the files that the system asks the running program to open. Only macOS sends them: after a double click in the Finder, after **Open with**, and after a drop on the Dock icon. The function also gets the files that came before you set it. Windows and Linux start the program with the files on the command line.

`Application::open_files` of `dc_app` gets the files of both ways. See [app.md](app.md#open-files).

## About box

`show_about` shows the About box of a program: the product mark, the word mark, the version, the core version and the credit line with the DeckCast symbol. Its **Open source libraries** button opens `show_libraries`: a list of the libraries and the licence text of each library. `Dialog::add_left_button` puts a button on the left of a dialog footer. See [about.md](../about.md).

## AcoustID logo

`acoustid_logo.hpp` draws the logo of AcoustID, the song identification service, with vectors: `draw_acoustid_logo(painter, box, mode)` and the widget `AcoustIdLogo(height)`. Programs show it where song names come from AcoustID and on the page that connects the AcoustID account. The shapes come from the AcoustID server source (MIT, in `third_party/acoustid-logo`). See [specs/removable-drives.md](../specs/removable-drives.md) section 4.3.

## Brand marks

`brand.hpp` draws the marks of the DeckCast brand with vectors, so they need no image files and are sharp at all sizes. The shapes and colors come from the DeckCast brand canvas.

- `draw_symbol` draws the DeckCast symbol: a record in the middle of an on-air sign.
- `draw_mark` draws a product mark: a record with a label in the product color and three shapes on its right that show what the product does. `Mark` has the symbol, Air, Floor, Dub, Label, Vox, Roll, Keep and core. Roll is a film can with a film strip, and Keep is a vault door. Dub has three flames with yellow cores.
- `draw_app_icon` draws a mark on a dark tile with round corners.
- `draw_flourish` draws only the three shapes of a mark, at any size and strength, for example as a faint background. `mark_center` gives the center of the record of a drawn mark.
- `mark_color` gives the color of a mark for a mode. On light grounds the record stays dark and the color is the darker ink color.
- `mark_for` gives the mark of a theme product. `mark_for_name` finds the mark in a program name such as "DeckCast Dub" or "deckcast-keep".
- The `BrandMark` widget shows one mark. The `WordMark` widget shows "DeckCast" in the text color and the product name in the product color.

![All brand marks and app icons, dark](../images/brand-marks-dark.png)

![All brand marks and app icons, light](../images/brand-marks-light.png)

## Popups

`Root` shows popups above the content: menus, drop-down lists, tooltips and dialogs. Use `Root::open_popup` with `PopupOptions`, or the helper of each widget. Root owns an open popup until it closes.

- A popup goes below, above or on the right of its anchor rectangle, or in the middle of the window. A popup that does not fit on its side goes to the other side, and it always stays in the window.
- A press outside all popups closes the popups that are not modal. The content does not get that press.
- Esc closes the top popup. When a popup closes, the focus goes back to the widget that had it before.
- A modal popup dims the page. The widgets below it get no pointer or key input, and Tab stays in the popup.
- A popup can close itself from its own event function. Root frees closed popups after the event.

`Menu::open` shows a list of `MenuItem` values: commands with a shortcut text, check items, separators and submenus. The pointer or the arrow keys move the highlight, and Right and Left go into and out of a submenu. A click, Enter or Space closes all menus and then calls the action. `MenuBar` holds the menu titles of a window. While a menu is open, the pointer and the arrow keys move to the other menus.

For a context menu, call `Widget::set_context_menu` and open a menu with `Menu::open_at`. A right press, the Menu key or Shift+F10 calls the function.

`Dropdown` shows the selected option of a list. A click, Space, Enter or Alt+Down opens the list. Up and Down select the next option without the list.

`Widget::set_tooltip` gives a widget a tooltip. It shows below the widget after the pointer rests on it for 0.6 seconds, and it closes when the pointer moves to another widget, on a press and on a key.

`MenuBar::set_item_enabled` and `MenuBar::set_item_checked` change an item of a menu. `MenuBar::on_before_open` sets a function that the bar calls just before a menu opens, so that the app can update the items from its state. For example, disable Edit > Undo when there is nothing to undo.

`Dialog::show` shows a `Dialog` in the middle of the window. A dialog has a title, a body widget and a row of buttons. Each button closes the dialog and then calls its action. Enter clicks the `DialogButton::accept` button and Esc clicks the `DialogButton::cancel` button. Enter does nothing while the accept button is not enabled.

## Images

`decode_image` decodes JPEG and PNG data in memory, such as the cover picture of a tag, into an `Image` of RGBA pixels. It finds the format from the first bytes of the data. It gives an `ErrorCode::unsupported` error for other formats, `ErrorCode::parse` for damaged data, and `ErrorCode::invalid_argument` for an image larger than its `DecodeLimits` (16384 pixels on a side and 40 million pixels). The function is safe on any thread: decode on a worker thread, and give the image to the UI thread.

`ImageView` shows an image in a box with round corners from the theme. `ImageFit::contain` shows all of the image and fills the rest of the box with bars of the control color. `ImageFit::cover` fills the box and cuts the parts of the image outside it. The box has a fixed size, a square size, or a square as wide as the layout space. With no image, the view shows a placeholder: an icon and a text, "No cover" by default. The role is `Role::image`. Set the name for screen readers with `set_accessible_name`. With no image and no name, the name is the placeholder text.

```cpp
// On a worker thread:
auto decoded = dc::ui::decode_image(picture.data, picture.mime_type);
// On the UI thread:
if (decoded.ok()) {
    cover.set_image(std::move(decoded).value());
    cover.set_accessible_name("Cover of " + album);
}
```

`Painter::draw_image` draws an image scaled to a rectangle, with an optional part of the image, round corners and smooth or nearest sampling. The painter keeps the image scaled to the physical size in a cache, so the next frames copy the pixels and do not scale again. The GPU renderer keeps one texture for each cached image while frames show it, so it does not upload the image again on each frame. A smooth scale to less than half the size of an opaque image first halves the image with fast integer means. Do not change the pixels of an image after a draw: make a new image.

## Containers

`containers.hpp` has the frames that hold the controls of a window:

- `Toolbar`: a row of tools with a line below it. `add_separator` adds a thin line between groups.
- `StatusBar`: a message on the left and a summary on the right, below a line.
- `Panel`: a box with a title bar and one body widget. `set_menu` adds a button with three dots that opens a menu. `add_grip` adds a `PanelGrip`: a handle at the left of the title to move the panel. `PanelView` of [dc_app](app.md) uses it.
- `GroupBox`: a frame with a legend in its top line.
- `Splitter`: two panes with a bar between them. Drag the bar, or focus it and use the arrows, Home and End. `set_min_pane` sets the smallest pane size.
- `Notice`: a message with a colored bar on the left. The kind sets the color. A notice of kind `error` has the alert role, so screen readers announce it at once.

`Widget::remove_child` takes a child out of its parent. Root forgets the focus, hover and capture in the child first.

## Scheduling

`schedule.hpp` has the widgets for calendars and plans:

- `Date`: a day of the Gregorian calendar, with day arithmetic, months, weekdays (Monday is 0) and ISO 8601 text.
- `ScheduleEvent`: an event with a title, a day, a start and an end in minutes after midnight, or all day. It has an optional color and notes.
- `paint_pill`: paints an event as a pill: a tint of the event color with a strong bar on the left. A tall pill shows the title and the time range.
- `MonthCalendar`: six weeks from Monday, with the pills of each day and "+N more" when they do not fit. A click or the arrows select a day, and the header buttons or Page Up and Page Down change the month. `on_move` tells the program to give the events of the new month. `set_compact` makes a small calendar with dots, for popups.
- `DatePicker`: a field that opens a compact calendar below it. Up and Down move one day.
- `TimeGrid`: a day or week view. Each timed event is a block from its start to its end, and events that overlap share the day. A red line shows the time now. A click on an empty slot gives the day and the half hour. `select_event` selects an event from the program.
- `AgendaList`: the events in time order, with a heading for each day ("Today", "Tomorrow" or the date).

A notes panel is a `Panel` with a `DatePicker` and a `TextArea`, as on the Event notes card.

## Deck

`deck.hpp` has the widgets of a deck. They show the track data and do not play audio. The application sets the play position on each frame, and gets the seeks of the user from `on_seek`.

- `WaveformData`: the peaks of a track, one value from 0 to 1 for each block. The widgets share one copy through a `shared_ptr`. Do not change the data after `set_waveform`: set new data.
- `BeatGrid`: the first downbeat, the tempo and the beats in a bar.
- `HotCue` and `hot_cue_color`: a numbered point with the standard color of its number.
- `format_time`: "1:42", "1:42.8" or "−2:11". The time is truncated, as on a clock.
- `ScrollingWaveform`: the play position is at the middle. The played part is dim and the part to come is in the accent. A line shows each beat and a stronger line each bar. A drag moves the track as a hand on a record does.
- `OverviewStrip`: the whole track in one row. It keeps the peaks of its bars until the data or the width changes.
- `PositionBar`: the played time on the left, a caption in the middle and the remaining time on the right.
- `Platter`: the marker turns with the play position at the speed of `set_rpm` (33⅓ by default). The ring shows the progress.
- `crossfade_gains` and `CrossfadeCurve`: the gains of the linear, fast cut and smooth (constant power) curves. The mixer and the plot use the same function.
- `TransportButton`: the Cue ring and the Play disc. `set_active` shows the pause mark, or fills the Cue ring.

The Transport card puts these with `ToggleButton` (Sync, Master) and two labels for the tempo. The Tempo fader card is a `Fader` with marks and three `ToggleButton`s.

## Input and focus

`Root::dispatch` sends a pointer event to the deepest visible widget under the pointer. If that widget does not use the event, its parent gets it, and so on. When the left button goes down, the widget gets the pointer capture until the button goes up, so a drag continues outside the widget.

Key events go to the focused widget first. If it does not use a key, its parents get the key, so a scroll view can use Page Down when a button in it has the focus.

A pointer press gives the focus to the nearest focusable widget. Tab and Shift+Tab move the focus in tree order and skip disabled and hidden widgets. Ctrl+Tab and Alt+Tab do not move the focus, so that a program can use them. The focus ring shows only after a keyboard focus change.

A disabled widget and its children get no input, and draw in the disabled colors.

## Real-time use

`LevelMeter::set_peak` is the only function that is safe on the audio thread. It uses one atomic value for each channel and does not lock or allocate. The UI thread reads the peaks in `Root::tick`, holds the highest value, and lets it fall at 24 dB per second. All other functions are for the UI thread only.

The meter has 20 segments: 14 green segments from -48 dBFS to -12 dBFS, 4 amber segments to -3 dBFS and 2 red segments to 0 dBFS.

## Golden-image tests

`tests/golden_test.cpp` renders each card of `tests/gallery.cpp` with the CPU renderer and compares it with a PNG file in `tests/golden`:

- Every card in dark Floor and in light Dub.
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
| `BM_TextFieldType` | Typing and deleting one character in a field of 120 characters, and painting the field |
| `BM_TableFrame` | One cursor move and one paint in a table of 100 000 rows |
| `BM_TableSort100k` | Sorting 100 000 rows by title |
| `BM_WrapText` | Wrapping 50 paragraphs of 200 characters at 400 logical pixels |
| `BM_TextAreaType` | Typing and deleting one character in a notes field of 50 paragraphs, and painting the field |
| `BM_CalendarFrame` | Painting a month calendar with 300 events |
| `BM_AccessUpdate` | Updating the accessibility tree of 800 widgets after one fader moves |
| `BM_WaveformFrame` | Painting a scrolling waveform 1600 pixels wide with beat lines and 8 cues, at a new position |
| `BM_OverviewFrame` | Painting the overview strip of a 6-minute track, 1600 pixels wide |
| `BM_TimeGridEvents` | Placing 300 events in a week grid and painting it |
| `BM_MenuFrame` | Opening a menu of 30 items over the gallery, one highlight move, one paint and the close |
| `BM_TextCacheMiss` | Putting a 32-character run together from cached glyph masks |
| `BM_ScrollFrame/100`, `/2000` | One smooth-scroll frame of a list with 100 and 2000 rows, with painting |
| `BM_DecodeJpeg1000`, `BM_DecodePng1000` | Decoding a 1000 × 1000 cover from JPEG and PNG data |
| `BM_DrawImageMiss` | Drawing a 1000 × 1000 cover in a 160-pixel box at 200% when the cache does not have it: scaling, round corners and rendering |
| `BM_DrawImageCached` | Drawing the same cover again from the cache |
