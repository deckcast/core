// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The QrView widget, which shows a QR code for a phone.

#include <deckcast/base/qr_code.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/ui/widget.hpp>

#include <optional>
#include <string>
#include <string_view>

namespace dc::ui {

/// Shows a text as a QR code, for example the address of a page. The code is always black on white with a white
/// border, also in a dark theme, because many phones do not read a light code. An empty text shows an empty box.
class QrView : public Widget {
public:
    /// Makes a square view with a side in logical pixels.
    explicit QrView(f32 side = 160);

    /// Shows a text. Gives false and an empty box when the text is empty or too long.
    bool set_text(std::string_view text);
    /// Gives the text of the code, or an empty text.
    [[nodiscard]] const std::string& text() const noexcept { return text_; }

    /// Gives Role::image.
    [[nodiscard]] Role role() const noexcept override { return Role::image; }

protected:
    /// Gives the fixed size.
    Size measure_content(Context& ctx, Size available) override;
    /// Paints the code.
    void paint(Painter& painter, Context& ctx) const override;

private:
    f32 side_;
    std::string text_;
    std::optional<QrCode> code_;
};

}  // namespace dc::ui
