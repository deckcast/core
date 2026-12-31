// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// What the Windows back ends share: text conversion and an owner of a handle. It includes windows.h.

#include <deckcast/base/types.hpp>

#include <string>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace dc::control::detail {

/// Gives a UTF-8 string from a UTF-16 string of the API.
inline std::string utf8(const wchar_t* text) {
    const int size = ::WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (size <= 1) {
        return {};
    }
    std::string out(static_cast<usize>(size - 1), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), size, nullptr, nullptr);
    return out;
}

/// Gives a UTF-16 string for the API from a UTF-8 string.
inline std::wstring wide(const std::string& text) {
    const int size = ::MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (size <= 1) {
        return {};
    }
    std::wstring out(static_cast<usize>(size - 1), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, out.data(), size);
    return out;
}

/// Closes a handle when it goes out of scope.
class Handle {
public:
    /// Takes a handle. INVALID_HANDLE_VALUE and null are empty.
    explicit Handle(HANDLE h = INVALID_HANDLE_VALUE) noexcept : h_(h) {}

    /// Closes the handle.
    ~Handle() { reset(); }

    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;

    /// Closes the handle and takes another.
    void reset(HANDLE h = INVALID_HANDLE_VALUE) noexcept {
        if (valid()) {
            ::CloseHandle(h_);
        }
        h_ = h;
    }

    /// Tells if the handle is open.
    [[nodiscard]] bool valid() const noexcept { return h_ != INVALID_HANDLE_VALUE && h_ != nullptr; }

    /// Gives the handle.
    [[nodiscard]] HANDLE get() const noexcept { return h_; }

private:
    HANDLE h_;
};

}  // namespace dc::control::detail
