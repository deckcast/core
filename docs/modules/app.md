# dc_app

`dc_app` is layer 4 of core and part of the `gui` kit. It is the frame that each DeckCast program with a window needs. It uses only `dc_ui` and `dc_base`.

This version has the start of a program, the commands, the main window, the pages, the settings window, the movable panels, the view editor and the screen lock.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/app/application.hpp` | `Application`: the base class of a program with a window. `ApplicationInfo`, `Arguments` and `draw_root` |
| `deckcast/app/command.hpp` | `Command`, `CommandTable`, `CommandMenu` and `CommandMenuBar` |
| `deckcast/app/main_window.hpp` | `MainWindow`: the base class of a main window. `PageStack`, `Navigation`, `PageTabs`, `PanelName` and `WindowActions` |
| `deckcast/app/panel_view.hpp` | `PanelView`: panels that the user moves, resizes, hides and locks |
| `deckcast/app/view_editor.hpp` | `ViewEditor`: the window to make, change and delete views |
| `deckcast/app/view_layout.hpp` | `ViewLayout`: the places of the panels in one view. `PanelRect` and `PanelPlace` |
| `deckcast/app/page.hpp` | `Page`: the base class of one page. `PageHost`: the base class of `PageStack` and `PanelView`. `JobDisplay`, `JobPanel`, `Post`, `relayout` and `fill_plan_page` |
| `deckcast/app/appearance.hpp` | `Appearance`: the mode, the accent and the size that the user chose |
| `deckcast/app/form.hpp` | `Form`: a column of labelled fields. `SaveDialog` and `FormDialog` |
| `deckcast/app/repeat_choice.hpp` | `Repeat`, `RepeatField` and `repeat_name`: the repeat rules that people select in a calendar |
| `deckcast/app/wall_clock.hpp` | `WallClock` and `duration_text`: times as people read and type them, in one time zone |
| `deckcast/app/settings_window.hpp` | `SettingsPage`: the base class of one page of the settings window. `SettingsDialog`, `AppearancePage`, `HotKeysPage` and `HotKeyField` |
| `deckcast/app/file_types_page.hpp` | `FileTypesPage`: the settings page that connects the files to the program |
| `deckcast/app/screen_lock.hpp` | `ScreenLockPage` and `show_pin_dialog`: the settings page and the dialog for the PIN |
| `deckcast/app/pin.hpp` | `PinHash`, `LockState` and `AttemptLimit`: the data of the screen lock |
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
        attach(*view_);
        return {};
    }

private:
    std::unique_ptr<MainView> view_;
};

int main(int argc, char** argv) {
    return LabelProgram().run(argc, argv);
}
```

| Function | Override it to |
| --- | --- |
| `on_option` | Read the options of the program |
| `on_argument` | Read the arguments that are not options. The default keeps them as files for `open_files` |
| `open_files` | Open the files of the user |
| `before_window` | Do work before the window opens, or end the program |
| `start` | Build the content of the window |
| `start_screenshot` | Build content with example data for `--screenshot` |
| `stop` | Stop the audio or other work after the event loop |

`attach` connects a `MainWindow` to the program. Then the hot keys, the close question, the mode and the About box work. A program with no `MainWindow` can override `commands`, `can_close` and `on_mode_changed`.

### Open files

Override `open_files` to open the files that the user gives to the program:

- The files of the command line come one time, after `start`. Windows and Linux put the files of the file manager there.
- On macOS, the files of the Finder and of the Dock icon come at any time.

Set `ApplicationInfo::file_types` to the function of `dc_add_file_types`. The settings window then has the page **File types**, where the user connects the files to the program. See [file-types.md](../file-types.md).

### Common options

| Option | Effect |
| --- | --- |
| `--version` | Write the version, the licence and the components, and stop |
| `--licenses` | Write the licence texts, and stop |
| `--screenshot FILE` | Draw the content of `start_screenshot` into a PNG file, and stop |
| `--dark`, `--light` | Use this mode for this run, and do not follow the system |

An unknown option gives a message, but it does not stop the program.

### Theme

`Application` loads the theme color files of the user (see [ui.md](ui.md), "Custom theme colors"). `set_appearance` changes the mode, the accent and the size. `set_mode` and `toggle_mode` change only the mode. These functions save the choices in `frame.json` in the settings folder of the program, for example `label/frame.json`. The file is separate from the settings file of the program, so that the two do not overwrite each other. `--screenshot` does not use the choices of the user.

A program follows the system by default (`ModeChoice::system`): it starts in the dark or light mode of the system, and changes when the user changes the system. `ApplicationInfo::mode` is only for a system that does not tell its mode, and for `--screenshot`. `mode()` gives the mode on the screen, and `appearance().mode` gives the choice of the user. When the user swaps dark and light with Ctrl+Shift+D, the program does not follow the system until the user chooses **Same as the system** again.

Put `mode_menu()` in the View menu. It gives the submenu **Theme** with **Same as the system**, **Dark**, **Light** and the command with the hot key.

| Key in `frame.json` | Value |
| --- | --- |
| `appearance.mode` | `system`, `dark` or `light`. The default is `system` |
| `appearance.accent` | The product whose color is the accent, for example `vox`. The default is the product of the program |
| `appearance.size` | The size of text and controls in percent, from 50 to 300 |
| `lock.*` | The PIN of the screen lock as a hash with a salt, and the state of the lock. The PIN itself is not in the file |
| `hot_keys.<id>` | The hot key of a command, for example `"view/1": "Ctrl+9"`. The id has `/` in place of `.`. An empty text means no hot key. Only changed hot keys are in the file |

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
- `visible` hides the menu item, for example of a view that does not exist. `set_label` changes the text of a command.
- `enabled` disables the menu item and the hot key. `hot_key_if` limits only the hot key.
- A hot key acts only with its own modifiers. Ctrl+Shift+O does not start the command of Ctrl+O.
- On macOS, Ctrl is the Command key.
- A widget with the focus gets each key first. For example, a text field uses Ctrl+Z.
- While a menu or a dialog is open, no hot key acts.
- `set_hot_keys` uses the hot keys that the user chose. A chosen key wins over the default of a different command.
- `problems()` gives ids and hot keys that occur two times, and hot keys that are not valid. Check in a test of the program that it is empty.

## Main window

Derive a class from `MainWindow`. In its constructor, add the commands first, then the parts from the top to the bottom.

```cpp
AirWindow::AirWindow(dc::ui::Root& root, dc::app::Post post) : MainWindow(root, std::move(post)) {
    add_app_commands("Quit", "DeckCast Air");
    add_command({.id = "view.1", .label = "Auto DJ", .hot_key = "Ctrl+1", .action = [this] { show_page(0); }});
    add_menus({{"File", {"app.exit"}}, {"View", {"view.1", mode_menu()}}, {"Help", {"app.about"}}});
    use_navigation(add_header().emplace<dc::app::PageTabs>(commands(), std::vector<std::string>{"view.1"}));
    auto& pages = add_body<dc::app::PageStack>();
    pages.add_page().emplace<dc::ui::Label>("Auto DJ");
    use_pages(pages);
    add_status_bar();
}
```

| Part | Purpose |
| --- | --- |
| `add_app_commands` | Adds `app.exit` (Ctrl+Q), `app.mode` (Ctrl+Shift+D), `app.mode_system`, `app.mode_dark`, `app.mode_light`, `app.settings` and `app.about` |
| `mode_menu` | Gives the submenu **Theme** for the View menu |
| `add_menus`, `add_header`, `add_status_bar` | Add the menu bar, the row below it and the status bar |
| `add_part`, `add_body` | Add a widget. The body takes the free height |
| `PageStack` | Holds the pages. One page is on the screen |
| `Navigation` | Shows where the user is. `PageTabs` is a row of tabs. A program can make its own |
| `start_ticks`, `on_tick` | Run the window again and again, for example for a clock |
| `can_close` | Override it to ask the user about changes that are not saved. The dialog calls `quit` |
| `theme_changed` | Override it when the window keeps its own copy of a color |
| `settings_pages` | Override it to add pages to the settings window |
| `hot_keys_changed` | Override it when the window shows hot keys outside the menus and the tabs |

In a test of the program, check that `problems()` is empty. It finds a menu item with no command, a hot key that no menu shows, and a hot key that two commands have.

The window object can live longer than the root. This occurs when the user closes the native window.

## Movable panels

`PanelView` replaces `PageStack` in a window whose panels the user can move. Each view is one page. All views use the same panels. Thus a panel keeps its content and its state when the view changes, and it can be in more than one view.

```cpp
const std::vector<dc::app::PanelName> panels{{"deck_a", "Deck A"}, {"deck_b", "Deck B"}, {"queue", "Queue"}};
add_panel_commands(panels);
add_menus({{"File", {"app.exit"}}, {"View", view_menu()}, {"Window", panel_menu(panels)}});
use_navigation(add_header().emplace<dc::app::PageTabs>(commands(), view_commands()));
auto& view = add_body<dc::app::PanelView>();
for (const auto& panel : panels) {
    view.add_panel(panel.id, panel.title).set_body(make_body(panel.id));
}
view.add_view("Decks", {"decks", {{"deck_a", {0, 0, 60, 60}}, {"deck_b", {60, 0, 60, 60}}, {"queue", {0, 60, 120, 60}}}});
use_panels(view);
```

A place is `{x, y, width, height}`. The view is 120 units wide and 120 units high, for each size of the window. The smallest panel is 12 units. A panel that is not in the list starts hidden, and the user can show it.

| The user | Result |
| --- | --- |
| Drags the handle at the left of a title to a different panel | The two panels change places |
| Drags the handle to free space | The panel moves there. It becomes smaller when the space is too small |
| Drags the space between two panels | The edge moves, and all panels at this edge change their size. At a corner, two edges move |
| Presses an arrow key on the handle | The panel moves, or changes places with its neighbor. With Shift, it changes its size |
| Presses Esc in a drag of a handle | The panel stays at its place |
| Uses **Window** > a panel | The panel hides, or comes back at its last place. When that place is not free, it uses the largest free space, or half of the largest panel |
| Uses **Lock layout** (Ctrl+L) | Each handle shows a lock, and no layout can change |
| Uses **Reset layout** | The view on the screen gets the layout of the program |

Panels never overlap.

`Application` saves each change in `layout.json` in the settings folder of the program.

| Key in `layout.json` | Value |
| --- | --- |
| `locked` | `true` when the layout is locked |
| `view_list` | The ids of the views in their order. A view of the user has an id such as `user1` |
| `program_views` | The ids of the views that the program had at the last save. Thus a view that the user deleted does not come back, and a new view of the program shows |
| `view_names.<view>` | The name that the user gave to a view |
| `views.<view>.<panel>` | The place, for example `"0 0 60 60"`. The word `hidden` after it means that the panel is hidden |

Keep the ids of the views and the panels. A view with a damaged place keeps the layout of the program. A panel that is new in the program starts at its default place when that place is free.

### View editor

**View** > **Edit views...** opens the view editor. The user can make, copy, rename, move and delete views there. The user can also select the hot key and the panels of each view. Nothing changes until **Save**. A window can have 12 views, and it always has one or more.

| Command | Hot key | Effect |
| --- | --- | --- |
| `view.1` to `view.12` | Ctrl+1 to Ctrl+9 for the first nine | Shows the view at this place in the list |
| `view.next`, `view.previous` | Ctrl+Tab, Ctrl+Shift+Tab | Shows the next or the previous view |
| `view.edit` | | Opens the view editor |

The menus and the tabs show only the views that exist. When the user moves a view in the list, its hot key moves with it. On macOS, the system uses Command+Tab. Select a different hot key there.

## Screen lock

The screen lock is for a program that guests use at a party or in a bar. The window covers the display, the menu bar goes away, and only the commands that the program permits run. The PIN opens the lock.

To add the lock to a program:

1. Call `add_lock_commands` before `add_menus`.
2. Put `app.full_screen` and `app.lock` in a menu.
3. Override `allowed_while_locked`, and give true for each command that a guest can use.
4. Override `lock_changed`, and show only the widgets for guests while the screen is locked.

Step 4 is necessary. The lock stops commands, but it does not stop a widget that does its work without a command.

| Command | Hot key | Effect |
| --- | --- | --- |
| `app.full_screen` | Ctrl+Shift+F | The window covers the display, or gets its frame again |
| `app.lock` | | Locks the screen. When there is no PIN, it opens the settings page **Screen lock** |
| `app.unlock` | | Asks for the PIN. The button **Unlock** at the top of a locked window does the same |

- A PIN has 4 to 12 digits. After five wrong PINs, the program refuses all PINs for 60 seconds.
- The close button of the window also asks for the PIN.
- The lock stays closed after a restart of the program.
- To remove a forgotten PIN, stop the program and delete the keys below `lock` in `frame.json`.

The lock stops the guests at the screen. It does not stop a person who can use a different account or change the files of the user. What the system permits is also different:

| System | While the screen is locked |
| --- | --- |
| macOS | The Dock, the menu bar, the change to other programs and the Force Quit window do not work. With the Accessibility permission, the hot keys of macOS do not work |
| Windows | The window stays in front of all other windows. The Windows key, Alt+Tab, Ctrl+Esc and Ctrl+Shift+Esc do not work. Ctrl+Alt+Del and Windows+L still work |
| Linux with X11 | The window manager keeps the window in front, and its hot keys do not work. Ctrl+Alt+F1 to F12 still work |
| Linux with Wayland | The window covers the display. The hot keys of the desktop do not work if the desktop has the protocol `keyboard-shortcuts-inhibit` |

For a computer that nobody watches, also lock down the system. [kiosk.md](../kiosk.md) gives the policies, the files and the steps for each system.

## Settings window

`show_settings` opens the settings window. It has the page **Appearance**, the pages of the program, the page **File types** when the program has file types, and the page **Hot keys**. Put `app.settings` in the **File** menu.

To add a page:

1. Derive a class from `SettingsPage`.
2. In `build`, add the fields with the present values.
3. In `check`, give a text when the input has a problem.
4. In `save`, save the values and use them at once.
5. Override `settings_pages` of the window, and give the page.

```cpp
class StationPage final : public dc::app::SettingsPage {
public:
    explicit StationPage(std::string& name) : SettingsPage("Station"), name_(name) {}
    void build(dc::app::Form& form) override { field_ = &form.add_text("Name", name_); }
    std::string check() const override { return field_->text().empty() ? "Type a name." : ""; }
    void save() override { name_ = field_->text(); }

private:
    std::string& name_;
    dc::ui::TextField* field_{nullptr};
};
```

**Save** first checks all pages. When a page has a problem, the window shows that page and the text, and no page saves.

For one small form, use `FormDialog`. It also stays open when its save function gives a text. `on_remove` adds a button that removes the thing of the form.

A larger size gives the content less space. Check each window of a program at its smallest size.

## Pages

`Page` is the base class of one page of a window. It is optional: a small page can be only widgets.

- `add_notices` makes the notices. `show_notice` shows one of them and hides the others.
- `job_progress` gives a function that a worker thread can call. It shows the progress in the page and in the `JobDisplay` of the window.
- `JobPanel` is a `JobDisplay` for a side panel.
- `open_dialog` opens a dialog above the page.

A page that works in the background also derives from `dc::BackgroundWorker` (see [base.md](base.md)). Call `stop_worker` in the destructor of the page.

## Benchmarks

`dc_app_bench` measures a hot key, a key that no command uses, the update of a menu with 20 commands, the change of a page in a window with 22 pages, and the opening of the settings window with 200 hot keys. The table has 500 commands. It also measures 22 movable panels: the change of a view, one move of a panel drag, and one full frame of an edge drag at 1920 x 1080. The frame must take less than 16.6 ms.
