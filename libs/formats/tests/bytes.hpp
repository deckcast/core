// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Helpers that build byte buffers for the dc_formats tests.

#include <deckcast/base/types.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace dc::formats::test {

/// Builds a byte buffer step by step.
class Bytes {
public:
    /// Appends text bytes, for example a four-character code.
    Bytes& text(std::string_view s) {
        for (const char c : s) {
            data_.push_back(static_cast<std::byte>(c));
        }
        return *this;
    }

    /// Appends a little-endian integer of n bytes.
    Bytes& le(u64 v, int n) {
        for (int i = 0; i < n; ++i) {
            data_.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFFU));
        }
        return *this;
    }

    /// Appends a big-endian integer of n bytes.
    Bytes& be(u64 v, int n) {
        for (int i = n - 1; i >= 0; --i) {
            data_.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFFU));
        }
        return *this;
    }

    /// Appends raw bytes.
    Bytes& raw(std::initializer_list<int> values) {
        for (const int v : values) {
            data_.push_back(static_cast<std::byte>(v));
        }
        return *this;
    }

    /// Gives the buffer.
    [[nodiscard]] const std::vector<std::byte>& get() const noexcept { return data_; }

private:
    std::vector<std::byte> data_;
};

/// Gives a path in the temporary folder that is unique to the test name.
inline std::filesystem::path temp_file(const std::string& name) {
    return std::filesystem::temp_directory_path() / ("dc_formats_test_" + name);
}

}  // namespace dc::formats::test
