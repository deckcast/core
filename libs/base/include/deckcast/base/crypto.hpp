// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// SHA-256 and SHA-1 (FIPS 180-4), HMAC-SHA-256 (RFC 2104), hexadecimal and Base64 text. dc_object uses
/// them for the signatures and the checksums of the S3 API, and dc_db for the hashes of a database archive.
/// SHA-1 is not for security: dc_net uses it for the MusicBrainz disc ID, and dc_obs for the WebSocket
/// handshake.

#include <deckcast/base/block_digest.hpp>
#include <deckcast/base/types.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc {

/// A SHA-256 digest: 32 bytes.
using Sha256Digest = std::array<u8, 32>;

/// Calculates a SHA-256 digest in parts.
class Sha256 : public detail::BlockDigest<Sha256, 64, true> {
public:
    /// Starts a SHA-256 digest.
    Sha256() noexcept = default;

    /// Starts a digest with another initial value, for SHA-224.
    explicit Sha256(const std::array<u32, 8>& initial) noexcept : state_(initial) {}

    /// Ends the digest and gives its 32 bytes. Call it one time, after the last update().
    [[nodiscard]] Sha256Digest finish() noexcept;

private:
    friend class detail::BlockDigest<Sha256, 64, true>;

    /// Processes one block of 64 bytes.
    void block(const u8* data) noexcept;

    std::array<u32, 8> state_{0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
                              0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U};
};

/// Gives the SHA-256 digest of bytes.
[[nodiscard]] Sha256Digest sha256(std::string_view data) noexcept;

/// A SHA-1 digest: 20 bytes.
using Sha1Digest = std::array<u8, 20>;

/// Calculates a SHA-1 digest in parts, for example of a large file. Do not use SHA-1 for security.
class Sha1 : public detail::BlockDigest<Sha1, 64, true> {
public:
    /// Ends the digest and gives its 20 bytes. Call it one time, after the last update().
    [[nodiscard]] Sha1Digest finish() noexcept;

private:
    friend class detail::BlockDigest<Sha1, 64, true>;

    /// Processes one block of 64 bytes.
    void block(const u8* data) noexcept;

    std::array<u32, 5> state_{0x67452301U, 0xEFCDAB89U, 0x98BADCFEU, 0x10325476U, 0xC3D2E1F0U};
};

/// Gives the SHA-1 digest of bytes. Do not use SHA-1 for security.
[[nodiscard]] Sha1Digest sha1(std::string_view data) noexcept;

/// Gives the HMAC-SHA-256 of data with a key.
[[nodiscard]] Sha256Digest hmac_sha256(std::span<const u8> key, std::string_view data) noexcept;

/// Gives the HMAC-SHA-256 of data with a key that is text.
[[nodiscard]] Sha256Digest hmac_sha256(std::string_view key, std::string_view data) noexcept;

/// Derives a key from a password with PBKDF2-HMAC-SHA-256 (RFC 8018), and gives its first 32 bytes. More iterations
/// make it slower to guess the password. iterations is 1 or more.
[[nodiscard]] Sha256Digest pbkdf2_sha256(std::string_view password, std::string_view salt, u32 iterations);

/// Gives bytes as Base64 text with the standard alphabet and "=" padding (RFC 4648).
[[nodiscard]] std::string to_base64(std::span<const u8> data);

/// Reads Base64 text with the standard alphabet and "=" padding (RFC 4648). Gives no value when the
/// text is not valid Base64.
[[nodiscard]] std::optional<std::vector<u8>> from_base64(std::string_view text);

}  // namespace dc
