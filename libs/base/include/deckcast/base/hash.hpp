// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Checksums and digests of files, calculated in parts: CRC-16/ARC, CRC-64/XZ, SHA-512 (FIPS 180-4), SHA3-256
/// (FIPS 202), BLAKE2b-512 (RFC 7693) and BLAKE3 (the BLAKE3 specification, 256-bit output). Each one is written from
/// its public specification. Programs use them to make and check checksum files of images and other large files.
/// SHA-256 and SHA-1 are in crypto.hpp, and CRC-32 and MD5 in deckcast/cd/crc.hpp.

#include <deckcast/base/types.hpp>

#include <array>
#include <span>
#include <string_view>

namespace dc {

/// Calculates a CRC-16/ARC in parts: polynomial 8005h, reflected, initial value 0, no final XOR. The check value of
/// "123456789" is BB3Dh.
class Crc16 {
public:
    /// Adds bytes to the checksum.
    void update(std::span<const u8> data) noexcept;

    /// Gives the checksum of the bytes so far.
    [[nodiscard]] u16 value() const noexcept { return state_; }

private:
    u16 state_{0};
};

/// Calculates a CRC-64/XZ in parts: polynomial 42F0E1EBA9EA3693h (ECMA-182), reflected, initial value and final XOR
/// all ones, as in the XZ file format and 7-Zip. The check value of "123456789" is 995DC9BBDF1939FAh.
class Crc64 {
public:
    /// Adds bytes to the checksum.
    void update(std::span<const u8> data) noexcept;

    /// Gives the checksum of the bytes so far.
    [[nodiscard]] u64 value() const noexcept { return ~state_; }

private:
    u64 state_{~u64{0}};
};

/// A SHA-512 digest: 64 bytes.
using Sha512Digest = std::array<u8, 64>;

/// Calculates a SHA-512 digest (FIPS 180-4) in parts.
class Sha512 {
public:
    /// Adds bytes to the digest.
    void update(std::span<const u8> data) noexcept;

    /// Adds the bytes of text to the digest.
    void update(std::string_view data) noexcept;

    /// Ends the digest and gives its 64 bytes. Call it one time, after the last update().
    [[nodiscard]] Sha512Digest finish() noexcept;

private:
    /// Processes one block of 128 bytes.
    void block(const u8* data) noexcept;

    std::array<u64, 8> state_{};
    std::array<u8, 128> buffer_{};
    u64 length_{0};
    bool started_{false};
};

/// A SHA3-256 digest: 32 bytes.
using Sha3_256Digest = std::array<u8, 32>;

/// Calculates a SHA3-256 digest (FIPS 202: Keccak-f[1600], rate 136 bytes) in parts.
class Sha3_256 {
public:
    /// Adds bytes to the digest.
    void update(std::span<const u8> data) noexcept;

    /// Adds the bytes of text to the digest.
    void update(std::string_view data) noexcept;

    /// Ends the digest and gives its 32 bytes. Call it one time, after the last update().
    [[nodiscard]] Sha3_256Digest finish() noexcept;

private:
    /// Adds the full block in the buffer to the state and permutes the state.
    void absorb() noexcept;

    std::array<u64, 25> state_{};
    std::array<u8, 136> buffer_{};
    usize used_{0};
};

/// A BLAKE2b-512 digest: 64 bytes.
using Blake2bDigest = std::array<u8, 64>;

/// Calculates a BLAKE2b digest (RFC 7693) with 64 bytes of output and no key, in parts. It is the digest of b2sum.
class Blake2b {
public:
    /// Sets the parameters: 64 bytes of output, no key.
    Blake2b() noexcept;

    /// Adds bytes to the digest.
    void update(std::span<const u8> data) noexcept;

    /// Adds the bytes of text to the digest.
    void update(std::string_view data) noexcept;

    /// Ends the digest and gives its 64 bytes. Call it one time, after the last update().
    [[nodiscard]] Blake2bDigest finish() noexcept;

private:
    /// Compresses the block in the buffer. last is true for the final block.
    void compress(bool last) noexcept;

    std::array<u64, 8> h_{};
    std::array<u8, 128> buffer_{};
    usize used_{0};
    u64 count_{0};
};

/// A BLAKE3 digest: 32 bytes.
using Blake3Digest = std::array<u8, 32>;

/// Calculates a BLAKE3 digest (hash mode, 32 bytes of output) in parts. It is the digest of b3sum.
class Blake3 {
public:
    /// Adds bytes to the digest.
    void update(std::span<const u8> data) noexcept;

    /// Adds the bytes of text to the digest.
    void update(std::string_view data) noexcept;

    /// Ends the digest and gives its 32 bytes. Call it one time, after the last update().
    [[nodiscard]] Blake3Digest finish() noexcept;

private:
    /// Ends the chunk in the buffer (which is full) and adds its chaining value to the tree.
    void end_chunk() noexcept;

    std::array<u32, 8> chunk_cv_{};               ///< The chaining value in the chunk.
    std::array<u8, 64> block_{};                  ///< The bytes of the block that is not compressed yet.
    usize block_used_{0};                         ///< The bytes in block_.
    u32 blocks_done_{0};                          ///< The blocks of the chunk that are compressed.
    u64 chunk_{0};                                ///< The index of the chunk.
    std::array<std::array<u32, 8>, 54> stack_{};  ///< The chaining values of the subtrees that are complete.
    usize stack_used_{0};                         ///< The entries in stack_.
    bool started_{false};                         ///< The chunk chaining value has the key words.
};

}  // namespace dc
