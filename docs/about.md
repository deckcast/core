# The About box

Each DeckCast program has an About box. The About box shows:

- The name, the version and the source revision of the program.
- The URL of the source code repository.
- The full licence text of the program.
- The third-party components of the program: libraries, fonts and models. For each component, the About box shows the name, the version, the licence and the notice text.

![The components page of the About box](images/about-components-dark.png)

![The licence page of the About box](images/about-licence-light.png)

## Parts

| Part | Location | Function |
| --- | --- | --- |
| `dc::AboutInfo` | `libs/base/include/deckcast/base/about.hpp` | The data of the About box. |
| `dc::format_about`, `dc::format_notices` | `libs/base/include/deckcast/base/about.hpp` | The text for the `--version` and `--licenses` options of command line programs. |
| `dc::ui::show_about`, `dc::ui::AboutView` | `libs/ui/include/deckcast/ui/about.hpp` | The About dialog of the window programs. |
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

## The dialog

`dc::ui::show_about` shows a modal dialog with the title "About <product>". The dialog has:

- A header with the name, the version line, the description and the copyright.
- The source code URL and a "Copy link" button.
- Two pages:
  - "Components": a table of the components, and the notice of the selected component in a read-only text field.
  - "Licence": the full licence text of the program in a read-only text field.
- The buttons "Copy all notices" and "Close". "Copy all notices" puts the text of `dc::format_notices` on the clipboard. The dialog stays open.

The focus starts on "Close". Enter or Esc closes the dialog.

The text fields use `TextArea::set_read_only(true)`. A read-only field scrolls, selects and copies. It does not change the text. Enter and typed characters go to the dialog.
