// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Pointer and keyboard events. The platform backends make them; Root sends them to the widgets.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/geometry.hpp>

namespace dc::ui {

/// Modifier keys, as bit flags.
enum Modifiers : u8 {
    mod_none = 0,     ///< No modifier key.
    mod_shift = 1,    ///< Shift.
    mod_control = 2,  ///< Control (Command on macOS for shortcuts is mapped here by the backend).
    mod_alt = 4,      ///< Alt (Option on macOS).
    mod_super = 8,    ///< The Windows key, or Command on macOS.
};

/// The kind of a pointer event.
enum class PointerType {
    down,   ///< A button went down.
    up,     ///< A button went up.
    move,   ///< The pointer moved.
    wheel,  ///< The wheel or the touchpad scrolled.
    leave,  ///< The pointer left the window.
};

/// A pointer button.
enum class PointerButton {
    none,    ///< No button, for move, wheel and leave events.
    left,    ///< The primary button.
    right,   ///< The secondary button.
    middle,  ///< The wheel button.
};

/// A mouse, pen or touch event.
struct PointerEvent {
    PointerType type{PointerType::move};        ///< The kind of event.
    Point position;                             ///< Position in logical pixels from the top-left of the window.
    PointerButton button{PointerButton::none};  ///< The button for down and up events.
    u8 modifiers{mod_none};                     ///< The modifier keys that were held.
    Point wheel;                                ///< Scroll distance for wheel events, in lines. Positive y is down.
    int clicks{1};                              ///< 1 for a single click, 2 for a double click.
};

/// A key on the keyboard. Keys that the widgets do not use are `other`.
enum class Key {
    other,      ///< A key that has no name here. See KeyEvent::text.
    tab,        ///< Tab.
    enter,      ///< Enter or Return.
    space,      ///< Space bar.
    escape,     ///< Esc.
    left,       ///< Left arrow.
    right,      ///< Right arrow.
    up,         ///< Up arrow.
    down,       ///< Down arrow.
    home,       ///< Home.
    end,        ///< End.
    page_up,    ///< Page Up.
    page_down,  ///< Page Down.
    backspace,  ///< Backspace.
    del,        ///< Delete.
    f10,        ///< F10. With Shift, it opens the context menu.
    menu,       ///< The Menu key, which opens the context menu.
};

/// The kind of a key event.
enum class KeyType {
    down,  ///< The key went down, or the key repeats.
    up,    ///< The key went up.
};

/// A keyboard event.
struct KeyEvent {
    KeyType type{KeyType::down};  ///< The kind of event.
    Key key{Key::other};          ///< The key.
    u8 modifiers{mod_none};       ///< The modifier keys that were held.
    std::string text;             ///< The UTF-8 text that the key makes, if any.
    char character{0};            ///< For letter and digit keys: the lower-case ASCII character without modifiers, for
                                  ///< shortcuts such as Ctrl+C. 0 for other keys.
};

/// Text that an input method composes and that is not in the document yet: for example the reading of a Japanese
/// word before the user picks the kanji, or the accent of a dead key before the letter. The widget shows the text
/// at the caret with an underline. An event with empty text ends the composition. The final text comes after it as
/// a KeyEvent with text.
struct CompositionEvent {
    std::string text;  ///< The UTF-8 text that the input method composes. Empty ends the composition.
    usize caret{0};    ///< The caret in the composed text, as a byte offset.
};

/// The step of a drag of files from another program over a window.
enum class DropPhase {
    enter,  ///< The drag came into the window.
    move,   ///< The drag moved in the window.
    leave,  ///< The drag left the window, or the user cancelled it.
    drop,   ///< The user released the files. Only this step has the files.
};

/// A drag of files from another program, such as a file manager, over a window.
struct FileDropEvent {
    DropPhase phase{DropPhase::move};          ///< The step.
    Point position;                            ///< The pointer, in logical pixels from the top-left of the window.
    std::vector<std::filesystem::path> files;  ///< The dropped files and folders. Empty before the drop.
};

}  // namespace dc::ui
