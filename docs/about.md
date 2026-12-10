# The About box

Each DeckCast program has an About box. The About box shows:

- The product mark and the word mark, from the DeckCast brand.
- The name of the program.
- The version and the source revision of the program.
- The version and the source revision of DeckCast core.
- The credit line, for example "Built by the DeckCast authors, 2026–2028". The second year is the current year. In 2026, the line has one year.
- The URL of the source code repository.

The **Open source libraries** button on the left opens a second dialog. The second dialog has a list of the libraries on the left and the licence text of the selected library on the right. The first item of the list is always the program itself, and the second item is always DeckCast core, each with its full licence text. The other items are the third-party components: libraries, fonts and models.

![The About box of DeckCast Label, dark](images/about-box-dark.png)

![The About box of DeckCast Ripper, light](images/about-box-light.png)

![The open source libraries dialog](images/about-libraries-dark.png)

![The open source libraries dialog with DeckCast core selected](images/about-libraries-light.png)

## Parts

| Part | Location | Function |
| --- | --- | --- |
| `dc::AboutInfo` | `libs/base/include/deckcast/base/about.hpp` | The data of the About box. |
| `dc::format_about`, `dc::format_notices` | `libs/base/include/deckcast/base/about.hpp` | The text for the `--version` and `--licenses` options of command line programs. |
| `dc::ui::show_about`, `dc::ui::show_libraries` | `libs/ui/include/deckcast/ui/about.hpp` | The About box and the open source libraries dialog of the window programs. |
| `dc_add_about` | `cmake/About.cmake` | Makes the data at build time. |
| `dc_about_add_component` | `cmake/About.cmake` | Adds a component that vcpkg does not install. |
| Notice texts | `notices/` | The notices of components that have no licence file in their download. |

## How the build makes the data

1. vcpkg installs the packages of the program when CMake configures. vcpkg writes two files for each package: `share/<port>/vcpkg.spdx.json` and `share/<port>/copyright`.
2. `dc_add_about` reads the version, the SPDX licence and the web page of each package from `vcpkg.spdx.json`. It removes the port version, for example `#2` in `1.3#2`.
3. `dc_add_about` removes the test libraries and the build tools from the list: `gtest`, `benchmark`, `pkgconf`, `gperf` and all `vcpkg-*` ports. Use `EXCLUDE` to remove more ports.
4. `dc_add_about` adds the components of `dc_about_add_component`. Core adds these components:
   - ThorVG and AccessKit, which CMake downloads.
   - The Archivo font of `dc_ui`.
   - ONNX Runtime and the stem separation models, when `dc_stems` is built: HT-Demucs by Meta and UVR-MDX-NET-Inst_HQ_3 by the Ultimate Vocal Remover developers. Their notices in `notices/` give the credit and the licence status of the weights.
5. At build time, `cmake/AboutGenerate.cmake` writes a C++ file. The file has the licence text of the program and the notice of each component as byte arrays. MSVC does not accept string literals that are longer than 64 KiB. Thus, the file does not use string literals for the texts.

The build makes the C++ file again when a licence file, a notice file or the list of packages changes.

Without vcpkg (`DC_FETCH_DEPS=ON`, or system packages), the list has only the components of `dc_about_add_component`. Use a vcpkg build for a release.

## Add the About box to a program

### Step 1: Make the data

In the CMake file of the program, after `add_subdirectory(external/core)`:

```cmake
dc_add_about(deckcast-label
  FUNCTION label::app::about_info
  PRODUCT "DeckCast Label"
  VERSION ${PROJECT_VERSION}
  DESCRIPTION "Tag editor for audio files"
  REPOSITORY https://github.com/deckcast/label
  LICENSE GPL-3.0-or-later
  LICENSE_FILE ${PROJECT_SOURCE_DIR}/LICENSE)
```

`FUNCTION` is the name of the function that the generated file defines. Declare the function in a header of the program:

```cpp
namespace label::app {
/// Gives the About data of Label, made at build time.
dc::AboutInfo about_info();
}
```

Add the data to one target only, for example the executable. Give the data to the library code as a value.

A commercial build gives the commercial licence file in `LICENSE_FILE` and the licence name in `LICENSE`.

`AUTHORS` (default: "the DeckCast authors") and `FIRST_YEAR` (default: 2026) set the credit line. `CORE_LICENSE` (default: `GPL-3.0-or-later`) and `CORE_LICENSE_FILE` (default: the `LICENSE` file of core) set the licence of core. A commercial build gives the commercial licence of core here. `dc_add_about` reads the version of core from the `project()` call of core, and the source revisions with `git describe`.

### Step 2: Show the data

A window program adds "About <product>" to its Help menu:

```cpp
{"Help", {{"About DeckCast Label", [this] { dc::ui::show_about(root_.context(), about_); }}}}
```

A command line program adds two options:

- `--version` writes `dc::format_about(info)`.
- `--licenses` writes `dc::format_notices(info)`.

### Step 3: Add a component that vcpkg does not install

Call `dc_about_add_component` before `dc_add_about`:

```cmake
dc_about_add_component(NAME my-model KIND model VERSION 2 LICENSE CC-BY-4.0
                       HOMEPAGE https://example.org LICENSE_FILE ${PROJECT_SOURCE_DIR}/notices/my-model.txt)
```

`KIND` is `library`, `font`, `data` or `model`. `LICENSE_FILE` can have more than one file. A component with the same name as a vcpkg port replaces the port.

## The dialogs

`dc::ui::show_about(ctx, info, logo)` shows the About box: a modal dialog with the title "About <product>".

- The body is a centered column: the product mark, the word mark, the description, the version line, the core version line, the DeckCast symbol with the credit line, and the repository URL.
- Without a logo image, `AboutLogo` draws the brand mark of the product. `mark_for_name` finds the mark from the product name, for example "DeckCast Label" gives the Label mark. Give an image in `logo` to use a different logo.
- Behind the column, `AboutView` draws the three shapes from the right side of the product mark, large and faint, as a background flourish. The shapes start at the record of the logo and go past the right edge of the body. A logo image gets no flourish.
- The word mark shows "DeckCast" in heavy, wide letters and the product name in the product color. See "Brand marks" in [modules/ui.md](modules/ui.md#brand-marks).
- The footer has **Open source libraries** on the left and **Close** on the right. **Open source libraries** opens the second dialog above the About box. The About box stays open.
- The focus starts on **Close**. Enter or Esc closes the dialog.

`dc::ui::show_libraries(ctx, info)` shows the open source libraries dialog:

- The left side is a list with a scroll bar. The list has the name and the version of each library. The first row is the program. The second row is DeckCast core.
- The right side is a read-only text field with the name, the version, the licence, the web page and the licence text of the selected library.
- **Copy all** on the left puts the text of `dc::format_notices` on the clipboard. **Close** on the right closes the dialog and goes back to the About box.

`Dialog::add_left_button` puts a button on the left of the footer. A left button does not close the dialog.

The text field uses `TextArea::set_read_only(true)`. A read-only field scrolls, selects and copies. It does not change the text. Enter and typed characters go to the dialog.
