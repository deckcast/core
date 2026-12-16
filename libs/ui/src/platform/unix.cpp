// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Selects the window system on Linux and the BSDs: Wayland or X11.

#include <cstdlib>
#include <string_view>

#include "platform.hpp"

namespace dc::ui::detail {

/// Uses Wayland when DC_UI_PLATFORM says so, or when WAYLAND_DISPLAY is set and DC_UI_PLATFORM does not say x11.
/// When the Wayland connection fails, X11 is next, for example through Xwayland.
Result<std::unique_ptr<Platform>> make_platform() {
    const char* forced_text = std::getenv("DC_UI_PLATFORM");
    [[maybe_unused]] const std::string_view forced = forced_text != nullptr ? forced_text : "";
#if defined(DC_UI_HAS_WAYLAND)
    const char* display = std::getenv("WAYLAND_DISPLAY");
    const bool wayland_session = display != nullptr && display[0] != '\0';
    if (forced == "wayland" || (forced != "x11" && wayland_session)) {
        auto wayland = make_wayland_platform();
        if (wayland.ok() || forced == "wayland") {
            return wayland;
        }
    }
#endif
#if defined(DC_UI_HAS_X11)
    return make_x11_platform();
#else
    (void)forced;
    return fail(ErrorCode::unsupported, "This build of dc_ui has no X11 backend, and Wayland is not available.");
#endif
}

}  // namespace dc::ui::detail
