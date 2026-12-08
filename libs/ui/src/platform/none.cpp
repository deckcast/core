// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The backend for builds with no window system, for example servers. App::create fails with it.

#include "platform.hpp"

namespace dc::ui::detail {

/// Fails, because this build has no window backend.
Result<std::unique_ptr<Platform>> make_platform() {
    return fail(ErrorCode::unsupported, "This build of dc_ui has no window backend.");
}

}  // namespace dc::ui::detail
