// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/assets/hash.hpp>
#include <deckcast/base/path.hpp>

#include <blake3.h>

#include <algorithm>
#include <fstream>
#include <system_error>
#include <vector>

namespace dc::assets {

/// The state of the BLAKE3 library.
struct Blake3::State {
    blake3_hasher hasher{};  ///< The hasher of the C library.
};

/// Makes the state and starts the hash.
Blake3::Blake3() : state_(std::make_unique<State>()) {
    blake3_hasher_init(&state_->hasher);
}

/// The state goes with the pointer.
Blake3::~Blake3() = default;

/// Takes the state of the other object. The other object then ignores data until reset().
Blake3::Blake3(Blake3&& other) noexcept = default;

/// Takes the state of the other object. The other object then ignores data until reset().
Blake3& Blake3::operator=(Blake3&& other) noexcept = default;

/// Adds the bytes to the hasher. A moved-from object ignores the data.
void Blake3::update(std::span<const std::byte> data) noexcept {
    if (state_ && !data.empty()) {
        blake3_hasher_update(&state_->hasher, data.data(), data.size());
    }
}

/// Adds the bytes of the text.
void Blake3::update(std::string_view text) noexcept {
    update(std::as_bytes(std::span<const char>(text.data(), text.size())));
}

/// Gives the 32-byte result of the data so far.
std::array<std::uint8_t, 32> Blake3::digest() const noexcept {
    std::array<std::uint8_t, 32> out{};
    if (state_) {
        blake3_hasher_finalize(&state_->hasher, out.data(), out.size());
    }
    return out;
}

/// Writes the prefix and the hex digits of the result.
std::string Blake3::text() const {
    static constexpr char digits[] = "0123456789abcdef";
    const auto bytes = digest();
    std::string out(blake3_prefix);
    out.reserve(blake3_text_size);
    for (const std::uint8_t b : bytes) {
        out += digits[b >> 4U];
        out += digits[b & 0x0FU];
    }
    return out;
}

/// Starts the hasher again. A moved-from object gets a new state.
void Blake3::reset() noexcept {
    if (!state_) {
        state_ = std::make_unique<State>();
    }
    blake3_hasher_init(&state_->hasher);
}

/// Reads the file in parts of the buffer size, and adds each part to the hash.
Result<std::string> hash_file(const std::filesystem::path& file, const HashOptions& options) {
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) {
        return Error{ErrorCode::not_found, "The file \"" + path_to_utf8(file) + "\" does not exist."};
    }
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return Error{ErrorCode::io, "Cannot open the file \"" + path_to_utf8(file) + "\"."};
    }
    std::vector<char> buffer(std::max<std::size_t>(options.buffer_bytes, 4096));
    Blake3 hash;
    while (in) {
        if (options.cancel != nullptr && options.cancel->load(std::memory_order_relaxed)) {
            return Error{ErrorCode::conflict, "The hash was cancelled."};
        }
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto got = static_cast<std::size_t>(in.gcount());
        hash.update(std::as_bytes(std::span<const char>(buffer.data(), got)));
    }
    if (in.bad()) {
        return Error{ErrorCode::io, "Cannot read the file \"" + path_to_utf8(file) + "\"."};
    }
    return hash.text();
}

/// Checks the prefix, the length and that each digit is lower-case hex.
bool is_blake3_text(std::string_view text) noexcept {
    if (text.size() != blake3_text_size || !text.starts_with(blake3_prefix)) {
        return false;
    }
    return std::all_of(text.begin() + static_cast<std::ptrdiff_t>(blake3_prefix.size()), text.end(),
                       [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

}  // namespace dc::assets
