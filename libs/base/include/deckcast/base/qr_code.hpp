// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Makes QR codes, for example for the address of a web page that guests open with a phone. Written from the public
/// standard ISO/IEC 18004.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <string_view>
#include <utility>
#include <vector>

namespace dc {

/// A QR code: a square of dark and light modules. It has the error correction level M, so a phone can read it when
/// about 15 percent of it is damaged. Draw it dark on light, with a light border of quiet_zone modules.
class QrCode {
public:
    /// The longest text, in bytes. An address of a page is much shorter.
    static constexpr usize max_text = 213;

    /// The light border that a reader needs, in modules.
    static constexpr usize quiet_zone = 4;

    /// Makes the smallest code for a text. An empty text or a text longer than max_text gives invalid_argument.
    [[nodiscard]] static Result<QrCode> make(std::string_view text);

    /// Gives the number of modules on one side, without the border: 21 to 57.
    [[nodiscard]] usize size() const noexcept { return size_; }

    /// Tells if a module is dark. A position outside the code is light.
    [[nodiscard]] bool dark(usize x, usize y) const noexcept {
        return x < size_ && y < size_ && modules_[y * size_ + x] != 0;
    }

private:
    /// Keeps the modules.
    QrCode(usize size, std::vector<u8> modules) noexcept : size_(size), modules_(std::move(modules)) {}

    usize size_;
    std::vector<u8> modules_;  ///< 1 for dark, row by row from the top.
};

}  // namespace dc
