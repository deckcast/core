// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// AES-128-CBC without padding, for the readers of encrypted game discs. It is a thin layer on the crypto library of
/// OpenSSL.

#include <deckcast/base/types.hpp>
#include <deckcast/fs/disc_keys.hpp>

#include <memory>
#include <span>

namespace dc::fs::detail {

/// An initialization vector.
using AesIv = std::array<u8, 16>;

/// One key in one direction. The key schedule stays ready, so that a disc with many small blocks is fast.
class AesCbc {
public:
    /// The direction.
    enum class Mode : u8 { decrypt, encrypt };

    /// Makes the key ready.
    AesCbc(const DiscKey& key, Mode mode);
    /// Releases the key.
    ~AesCbc();
    /// Moves the key.
    AesCbc(AesCbc&&) noexcept;
    AesCbc& operator=(AesCbc&&) noexcept;

    /// Processes whole blocks of 16 bytes. in and out have the same size and can be the same bytes. It gives false when
    /// the size is not a multiple of 16 or the build has no OpenSSL.
    [[nodiscard]] bool run(const AesIv& iv, std::span<const u8> in, std::span<u8> out);

private:
    struct Context;
    std::unique_ptr<Context> context_;
};

/// Gives the title key of a Wii or Wii U ticket: the encrypted key at byte 1BFh, decrypted with a common key. The IV is
/// the title ID at byte 1DCh and then zeros.
/// @param ticket The first 1E4h bytes or more of a ticket.
/// @param common The common key.
[[nodiscard]] DiscKey ticket_key(std::span<const u8> ticket, const DiscKey& common);
/// The bytes of a ticket that ticket_key() needs.
inline constexpr usize kTicketBytes = 0x1E4;

}  // namespace dc::fs::detail
