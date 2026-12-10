// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// SHA-256 and SHA-1 (FIPS 180-4), HMAC-SHA-256 (RFC 2104), hexadecimal and Base64 text. dc_object uses
/// them for the signatures and the checksums of the S3 API, and dc_db for the hashes of a database archive.
/// SHA-1 is not for security: dc_net uses it for the MusicBrainz disc ID, and dc_obs for the WebSocket
/// handshake.

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc {

/// A SHA-256 digest: 32 bytes.
using Sha256Digest = std::array<std::uint8_t, 32>;

/// Calculates a SHA-256 digest in parts.
class Sha256 {
public:
    /// Adds bytes to the digest.
    void update(std::span<const std::uint8_t> data) noexcept;

    /// Adds the bytes of text to the digest.
    void update(std::string_view data) noexcept;

    /// Ends the digest and gives its 32 bytes. Call it one time, after the last update().
    [[nodiscard]] Sha256Digest finish() noexcept;

private:
    /// Processes one block of 64 bytes.
    void block(const std::uint8_t* data) noexcept;

    std::array<std::uint32_t, 8> state_{0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
                                        0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U};
    std::array<std::uint8_t, 64> buffer_{};
    std::uint64_t length_{0};
};

/// Gives the SHA-256 digest of bytes.
[[nodiscard]] Sha256Digest sha256(std::string_view data) noexcept;

/// A SHA-1 digest: 20 bytes.
using Sha1Digest = std::array<std::uint8_t, 20>;

/// Gives the SHA-1 digest of bytes. Do not use SHA-1 for security.
[[nodiscard]] Sha1Digest sha1(std::string_view data) noexcept;

/// Gives the HMAC-SHA-256 of data with a key.
[[nodiscard]] Sha256Digest hmac_sha256(std::span<const std::uint8_t> key, std::string_view data) noexcept;

/// Gives the HMAC-SHA-256 of data with a key that is text.
[[nodiscard]] Sha256Digest hmac_sha256(std::string_view key, std::string_view data) noexcept;

/// Gives bytes as lower-case hexadecimal digits.
[[nodiscard]] std::string to_hex(std::span<const std::uint8_t> data);

/// Gives bytes as Base64 text with the standard alphabet and "=" padding (RFC 4648).
[[nodiscard]] std::string to_base64(std::span<const std::uint8_t> data);

/// Reads Base64 text with the standard alphabet and "=" padding (RFC 4648). Gives no value when the
/// text is not valid Base64.
[[nodiscard]] std::optional<std::vector<std::uint8_t>> from_base64(std::string_view text);

}  // namespace dc
