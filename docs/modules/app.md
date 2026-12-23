# dc_app

`dc_app` is layer 4 of core and part of the `gui` kit. It is the frame that each DeckCast program with a window needs. It uses only `dc_ui` and `dc_base`.

This version has the start of a program and the commands. The main window, the pages, the settings window and the movable panels come in the next versions.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/app/application.hpp` | `Application`: the base class of a program with a window. `ApplicationInfo`, `Arguments` and `draw_root` |
| `deckcast/app/command.hpp` | `Command`, `CommandTable`, `CommandMenu` and `CommandMenuBar` |
| `deckcast/app/hot_key.hpp` | `HotKey`, `parse_hot_key`, `to_string` and `hot_key_of` |

Use all of these on the UI thread. Only `Application::post` can be called from other threads.

## Start a program

1. Derive a class from `Application`.
2. Override `start`, and build the content of the window there.
3. Override other functions only when the program needs them.
4. In `main`, make the object and return the result of `run`.

```cpp
class LabelProgram final : public dc::app::Application {
public:
    LabelProgram() : Application(label_info()) {}

protected:
    dc::Result<void> start(dc::ui::Window& window) override {
        view_ = std::make_unique<MainView>(window.root());
        return {};
    }
    const dc::app::CommandTable* commands() const override { return &view_->commands(); }

private:
    std::unique_ptr<MainView> view_;
};

int main(int argc, char** argv) {
    return LabelProgram().run(argc, argv);
}
```

| Function | Override it to |
| --- | --- |
| `on_option`, `on_argument` | Read the options and the files of the program |
| `before_window` | Do work before the window opens, or end the program |
| `start` | Build the content of the window |
| `start_screenshot` | Build content with example data for `--screenshot` |
| `commands` | Give the commands for the hot keys |
| `can_close` | Ask the user about changes that are not saved |
| `on_mode_changed` | Update colors that the content keeps |
| `stop` | Stop the audio or other work after the event loop |

### Common options

| Option | Effect |
| --- | --- |
| `--version` | Write the version, the licence and the components, and stop |
| `--licenses` | Write the licence texts, and stop |
| `--screenshot FILE` | Draw the content of `start_screenshot` into a PNG file, and stop |
| `--dark`, `--light` | Use this mode for this run |

An unknown option gives a message, but it does not stop the program.

### Theme

`Application` loads the theme color files of the user (see [ui.md](ui.md), "Custom theme colors"). `set_mode` and `toggle_mode` change between dark and light. They save the choice in `frame.json` in the settings folder of the program, for example `label/frame.json`. The file is separate from the settings file of the program, so that the two do not overwrite each other. `--screenshot` does not use the colors or the mode of the user.

### Close

`close` calls `can_close` and then closes the program. Use it for **File > Exit**. The close button of the window does the same. `quit` closes the program and does not ask.

## Commands

A command is one row in a `CommandTable`. The menus, the tooltips and the hot keys read the same row. Thus a menu cannot show a hot key that does nothing.

```cpp
dc::app::CommandTable commands{
    {.id = "file.save", .label = "Save", .hot_key = "Ctrl+S", .action = [this] { save(); }},
    {.id = "queue.remove",
     .label = "Remove from the queue",
     .hot_key = "Delete",
     .action = [this] { remove_selected(); },
     .hot_key_if = [this] { return root.focused() == queue_table; }},
};
page.emplace<dc::app::CommandMenuBar>(
    commands, std::vector<dc::app::CommandMenu>{{"File", {"file.save", "-", "file.exit"}}});
```

- Keep the id of a command. Settings and controllers use it.
- `enabled` disables the menu item and the hot key. `hot_key_if` limits only the hot key.
- A hot key acts only with its own modifiers. Ctrl+Shift+O does not start the command of Ctrl+O.
- On macOS, Ctrl is the Command key.
- A widget with the focus gets each key first. For example, a text field uses Ctrl+Z.
- While a menu or a dialog is open, no hot key acts.
- `problems()` gives ids and hot keys that occur two times, and hot keys that are not valid. Check in a test of the program that it is empty.

## Benchmarks

`dc_app_bench` measures a hot key, a key that no command uses, and the update of a menu with 20 commands. The table has 500 commands.
