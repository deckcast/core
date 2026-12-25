# App icons

Each DeckCast program has its app icon in its program file and in its package, on all systems:

| System | Where the icon is | What shows it |
| --- | --- | --- |
| Windows | Icon resource 1 in the `.exe` file | Explorer, shortcuts, the taskbar and the title bar |
| macOS | `Contents/Resources/<name>.icns` in the `.app` bundle, named in `Info.plist` | Finder, the Dock and the app switcher |
| Linux and the BSDs | `share/applications/<name>.desktop` and `share/icons/hicolor/<size>/apps/<name>.png` | The menu, the task list and the window |

`<name>` is `deckcast-<product>`, for example `deckcast-air`. It is also the name of the program file.

## Parts

| Part | Location | Function |
| --- | --- | --- |
| `draw_app_icon` | `libs/ui/include/deckcast/ui/brand.hpp` | Draws the app icon: the product mark on a dark tile with round corners. |
| `render_app_icon`, `IconSet`, `IconFile`, `IcoFile`, `IcnsFile`, `HicolorPng` | `libs/ui/include/deckcast/ui/app_icon.hpp` | Draw the icon at each size and write the `.ico`, `.icns` and PNG files. |
| `dc_make_app_icons` | `tools/make_app_icons/` | Writes the files of all products into `resources/app-icons`. |
| Icon files | `resources/app-icons/<name>/` | The committed files that the programs use. |
| `dc_add_app_icon` | `cmake/AppIcon.cmake` | Puts the icon into a program and its package. |

## Add the icon to a program

Call `dc_add_app_icon` after `add_executable`:

```cmake
add_executable(deckcast-air WIN32 main.cpp)
dc_add_app_icon(deckcast-air PRODUCT air VERSION ${PROJECT_VERSION} COMMENT "Radio automation and live broadcast")
```

The function does these steps:

- Windows: it adds a resource file with the `.ico` file as icon 1. `dc_ui` loads icon 1 for the windows of the program.
- macOS: it makes the target an app bundle and puts the `.icns` file into `Contents/Resources`. An `install(TARGETS ...)` rule must then have a `BUNDLE DESTINATION`.
- Linux and the BSDs: it writes `<name>.desktop` and installs it with the hicolor PNG files. `dc_ui` sets the Wayland app id and the X11 `WM_CLASS` to the file name of the program. The desktop uses this name to find the `.desktop` file and the icon of the window.

Use `CONSOLE` for a command line program. A command line program gets the Windows icon only.

The program file and the `.desktop` file must have the same name, else Linux desktops cannot find the icon of the window.

To connect the program to the files that it opens, see [file-types.md](file-types.md).

## Change the icons

The icon files come from the brand marks in `libs/ui/src/brand.cpp`. When you change a mark, write the files again and commit them:

```sh
cmake --build build/dev --target dc_update_app_icons
```

The test `AppIcon.CommittedFilesMatchTheMarks` of `dc_ui_tests` compares the committed files with the marks. It fails when a file is old.

## File contents

| File | Sizes in pixels | Data |
| --- | --- | --- |
| `.ico` | 16, 20, 24, 32, 40, 48, 64 and 256 | 32-bit BGRA images with alpha. The 256 image is PNG data. |
| `.icns` | 16 to 1024, with the `@2x` types | PNG data. The tile is 824 of 1024 pixels in the middle, as the macOS icon grid tells. |
| hicolor PNG | 16, 22, 24, 32, 48, 64, 128, 256 and 512 | One PNG file for each size. The tile fills the image. |
