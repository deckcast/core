# File types

A DeckCast program can tell the system which files it opens. Then a double click on a project file opens the program, and the program is in the **Open with** list of the other files.

Each program has one JSON file with its types. All systems use this file. Do not write the types in a second place.

## Add the types to a program

1. Write the JSON file:

```json
{
  "types": [
    {
      "id": "cd-project",
      "name": "Dub audio CD project",
      "extensions": ["dubcd"],
      "mime": ["application/vnd.deckcast.dub.cd-project+json"],
      "declare": true,
      "parent": "application/json",
      "role": "owner"
    },
    {
      "id": "iso-image",
      "name": "ISO disc image",
      "extensions": ["iso"],
      "mime": ["application/vnd.efi.iso", "application/x-cd-image"],
      "role": "alternate"
    }
  ]
}
```

2. Call `dc_add_file_types` after `dc_add_app_icon`. Use the same `PRODUCT`, `DISPLAY_NAME`, `COMMENT`, `CATEGORIES` and `COMPONENT`:

```cmake
dc_add_file_types(deckcast-dub FILE file_types.json FUNCTION dc::dub::file_types PRODUCT dub COMPONENT dub)
```

3. Declare the function in a header: `dc::FileTypeSet file_types();`.
4. Set `ApplicationInfo::file_types` to the function. Override `Application::open_files`.

| Member | Meaning |
| --- | --- |
| `id` | The short name, in lower-case letters, digits and hyphens. Do not change it after a release, because Windows and macOS keep it |
| `name` | The name that the file manager shows |
| `extensions` | The extensions in lower case, with no dot |
| `mime` | The MIME types on Linux. When it is empty, Linux does not connect the type |
| `declare` | `true` when Linux does not know the MIME type. The package then declares it. The type must have one MIME type |
| `parent` | The more general MIME type of a declared type. It is optional |
| `role` | The claim of the program. See the next table |

| Role | Use it for | Double click |
| --- | --- | --- |
| `owner` | Files that only this program makes, such as its projects | Opens the program |
| `preferred` | Special files that few programs open | Opens the program when no other program has the type |
| `alternate` | Files that other programs also open | Does not change. The program is in the **Open with** list |

A program does not take a type from another program. The user makes that choice in the system.

`MULTIPLE` is for a program that opens all selected files in one window. `CONSOLE` is for command-line programs. They get only the C++ function.

## How each system gets the types

| System | From the package | From the running program |
| --- | --- | --- |
| Windows | Nothing. The packages are zip files | `install_file_types` writes the registry of the user |
| macOS | `Info.plist` of the app bundle. macOS reads it when the user copies or opens the app | `install_file_types` tells Launch Services about the bundle |
| Linux and the BSDs | The `.desktop` file and `share/mime/packages/<name>.xml`, when a package manager installs them | `install_file_types` writes the same files into `~/.local/share` |

The user can turn the types on and off on the page **File types** of the settings window. No administrator rights are necessary. On macOS the page shows only the types, because they belong to the app bundle.

When the user moves the program to another folder, the page shows that the types are off. The user then turns them on again.

### Windows

All keys are below `HKEY_CURRENT_USER`:

| Key | Contents |
| --- | --- |
| `Software\Classes\DeckCast.<Product>.<id with no hyphens>` | The class of the type: the name, the icon and the open command |
| `Software\Classes\<extension>\OpenWithProgids` | The class, for the **Open with** list |
| `Software\Classes\<extension>` | The class as the default value: for `owner`, and for `preferred` when the extension has no class |
| `Software\Classes\Applications\<program>.exe` | The name and the open command of the program |
| `Software\DeckCast\<program>\Capabilities` and `Software\RegisteredApplications` | The entry in **Settings > Apps > Default apps** |

A choice of the user in Windows is stronger than these keys. `remove_file_types` deletes only the keys and values of the program.

### Linux and the BSDs

`install_file_types` runs `update-mime-database` and `update-desktop-database` when they are there. The files are correct without them, but the file manager can show the change later.

The system does not know the `preferred` role. The desktop selects the default program when more than one program has a type.

## Limits

- Explorer starts one program for each selected file, also with `MULTIPLE`.
- Two types cannot have the same extension. CMake stops with an error.

## Tests

The `FileTypes` tests of `dc_base_tests` use a small JSON file. They check the function, the registry data and the Linux files, and install and remove the types in a temporary folder. On Windows they write test types to the registry of the user, and remove them.
