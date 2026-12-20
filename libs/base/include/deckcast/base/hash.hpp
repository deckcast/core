// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Checksums and digests of files, calculated in parts: Adler-32 (RFC 1950), CRC-16/ARC, CRC-16/XMODEM, CRC-32,
/// CRC-32C, CRC-64/XZ, MD4 (RFC 1320) and the ED2K hash, MD5 (RFC 1321), SHA-224, SHA-384, SHA-512 and SHA-512/256
/// (FIPS 180-4), SHA3-256 and SHA3-512 (FIPS 202), BLAKE2b-512 and BLAKE2s-256 (RFC 7693), BLAKE3 (the BLAKE3
/// specification, 256-bit output), and XXH3-64 and XXH3-128 (from the xxHash library). Each one except XXH3 is
/// written from its public specification. Programs use them to make and check checksum files of images and other
/// large files. SHA-256 and SHA-1 are in crypto.hpp.

#include <deckcast/base/crypto.hpp>
#include <deckcast/base/types.hpp>

#include <array>
#include <cstddef>
#include <span>
#include <string_view>

namespace dc {

/// Calculates a CRC-16/ARC in parts: polynomial 8005h, reflected, initial value 0, no final XOR. The check value of
/// "123456789" is BB3Dh.
class Crc16 {
public:
    /// Starts a checksum.
    Crc16() noexcept = default;

    /// Continues a checksum from the value of the bytes before, or starts from another value (FFFFh for the group
    /// descriptors of ext4).
    explicit Crc16(u16 previous) noexcept : state_(previous) {}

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
class Sha512 : public detail::BlockDigest<Sha512, 128, true> {
public:
    /// Starts a SHA-512 digest.
    Sha512() noexcept;

    /// Starts a digest with another initial value, for SHA-384 and SHA-512/256.
    explicit Sha512(const std::array<u64, 8>& initial) noexcept : state_(initial) {}

    /// Ends the digest and gives its 64 bytes. Call it one time, after the last update().
    [[nodiscard]] Sha512Digest finish() noexcept;

private:
    friend class detail::BlockDigest<Sha512, 128, true>;

    /// Processes one block of 128 bytes.
    void block(const u8* data) noexcept;

    std::array<u64, 8> state_{};
};

/// Calculates a SHA-3 digest of Bytes bytes (FIPS 202: Keccak-f[1600], rate 200 - 2 * Bytes bytes) in parts.
/// Bytes is 32 (SHA3-256) or 64 (SHA3-512).
template <usize Bytes>
class Sha3 {
public:
    /// The digest.
    using Digest = std::array<u8, Bytes>;

    /// Adds bytes to the digest.
    void update(std::span<const u8> data) noexcept;

    /// Adds the bytes of text to the digest.
    void update(std::string_view data) noexcept;

    /// Ends the digest and gives its bytes. Call it one time, after the last update().
    [[nodiscard]] Digest finish() noexcept;

private:
    /// Adds the full block in the buffer to the state and permutes the state.
    void absorb() noexcept;

    std::array<u64, 25> state_{};
    std::array<u8, 200 - 2 * Bytes> buffer_{};
    usize used_{0};
};

/// Calculates a SHA3-256 digest in parts.
using Sha3_256 = Sha3<32>;
/// A SHA3-256 digest: 32 bytes.
using Sha3_256Digest = Sha3_256::Digest;
/// Calculates a SHA3-512 digest in parts.
using Sha3_512 = Sha3<64>;
/// A SHA3-512 digest: 64 bytes.
using Sha3_512Digest = Sha3_512::Digest;

extern template class Sha3<32>;
extern template class Sha3<64>;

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

/// Calculates an Adler-32 checksum (RFC 1950) in parts. The check value of "123456789" is 091E01DEh.
class Adler32 {
public:
    /// Adds bytes to the checksum.
    void update(std::span<const u8> data) noexcept;

    /// Gives the checksum of the bytes so far.
    [[nodiscard]] u32 value() const noexcept { return (b_ << 16U) | a_; }

private:
    u32 a_{1};
    u32 b_{0};
};

/// Calculates a CRC-32C (Castagnoli) in parts: polynomial 1EDC6F41h, reflected, initial value and final XOR all ones,
/// as in iSCSI, ext4 and Btrfs. The check value of "123456789" is E3069283h.
class Crc32c {
public:
    /// Starts a checksum.
    Crc32c() noexcept = default;

    /// Continues from a raw state, without the first and the last XOR. ext4 chains its checksums this way: each one
    /// starts from a seed and stores the raw state.
    explicit Crc32c(u32 state) noexcept : state_(state) {}

    /// Adds bytes to the checksum.
    void update(std::span<const u8> data) noexcept;

    /// Gives the checksum of the bytes so far.
    [[nodiscard]] u32 value() const noexcept { return ~state_; }

    /// Gives the raw state, without the last XOR (the value that ext4 stores).
    [[nodiscard]] u32 state() const noexcept { return state_; }

private:
    u32 state_{~u32{0}};
};

/// Calculates a CRC-32 (ISO-HDLC: polynomial 04C11DB7h, reflected, the same as zlib and PKZIP) in parts. The check
/// value of "123456789" is CBF43926h.
class Crc32 {
public:
    /// Starts a checksum.
    Crc32() noexcept = default;

    /// Continues a checksum from the value of the bytes before (value() of an earlier Crc32), so that a checksum can
    /// be calculated in parts without one object for all parts.
    explicit Crc32(u32 previous) noexcept : state_(~previous) {}

    /// Adds bytes to the checksum.
    void update(std::span<const u8> data) noexcept;

    /// Gives the checksum of the bytes so far.
    [[nodiscard]] u32 value() const noexcept { return ~state_; }

private:
    u32 state_{~u32{0}};
};

/// Calculates the CRC-16 with polynomial 1021h, not reflected, no final XOR (XMODEM with start value 0, CCITT-FALSE
/// with start value FFFFh). Give the CRC of the bytes before as crc to continue it, or another start value. The CD Q
/// sub-channel, CD-TEXT, UDF tags and the MFM sectors of floppy disks use it.
[[nodiscard]] u16 crc16_ccitt(std::span<const u8> data, u16 crc = 0) noexcept;

/// A SHA-224 digest: 28 bytes.
using Sha224Digest = std::array<u8, 28>;

/// Calculates a SHA-224 digest (FIPS 180-4: SHA-256 with another initial value, cut to 28 bytes) in parts.
class Sha224 {
public:
    /// Starts the digest.
    Sha224() noexcept;

    /// Adds bytes to the digest.
    void update(std::span<const u8> data) noexcept { core_.update(data); }

    /// Ends the digest and gives its 28 bytes. Call it one time, after the last update().
    [[nodiscard]] Sha224Digest finish() noexcept;

private:
    Sha256 core_;
};

/// A SHA-384 digest: 48 bytes.
using Sha384Digest = std::array<u8, 48>;

/// Calculates a SHA-384 digest (FIPS 180-4: SHA-512 with another initial value, cut to 48 bytes) in parts.
class Sha384 {
public:
    /// Starts the digest.
    Sha384() noexcept;

    /// Adds bytes to the digest.
    void update(std::span<const u8> data) noexcept { core_.update(data); }

    /// Ends the digest and gives its 48 bytes. Call it one time, after the last update().
    [[nodiscard]] Sha384Digest finish() noexcept;

private:
    Sha512 core_;
};

/// A SHA-512/256 digest: 32 bytes.
using Sha512_256Digest = std::array<u8, 32>;

/// Calculates a SHA-512/256 digest (FIPS 180-4, section 5.3.6) in parts.
class Sha512_256 {
public:
    /// Starts the digest.
    Sha512_256() noexcept;

    /// Adds bytes to the digest.
    void update(std::span<const u8> data) noexcept { core_.update(data); }

    /// Ends the digest and gives its 32 bytes. Call it one time, after the last update().
    [[nodiscard]] Sha512_256Digest finish() noexcept;

private:
    Sha512 core_;
};

/// A BLAKE2s-256 digest: 32 bytes.
using Blake2sDigest = std::array<u8, 32>;

/// Calculates a BLAKE2s digest (RFC 7693) with 32 bytes of output and no key, in parts. It is the digest of
/// "b2sum -a blake2s".
class Blake2s {
public:
    /// Sets the parameters: 32 bytes of output, no key.
    Blake2s() noexcept;

    /// Adds bytes to the digest.
    void update(std::span<const u8> data) noexcept;

    /// Ends the digest and gives its 32 bytes. Call it one time, after the last update().
    [[nodiscard]] Blake2sDigest finish() noexcept;

private:
    /// Compresses the block in the buffer. last is true for the final block.
    void compress(bool last) noexcept;

    std::array<u32, 8> h_{};
    std::array<u8, 64> buffer_{};
    usize used_{0};
    u64 count_{0};
};

/// An MD4 digest: 16 bytes.
using Md4Digest = std::array<u8, 16>;

/// Calculates an MD4 digest (RFC 1320) in parts. MD4 is not secure; the ED2K hash uses it.
class Md4 : public detail::BlockDigest<Md4, 64, false> {
public:
    /// Ends the digest and gives its 16 bytes. Call it one time, after the last update().
    [[nodiscard]] Md4Digest finish() noexcept;

private:
    friend class detail::BlockDigest<Md4, 64, false>;

    /// Processes one block of 64 bytes.
    void block(const u8* data) noexcept;

    std::array<u32, 4> state_{0x67452301U, 0xefcdab89U, 0x98badcfeU, 0x10325476U};
};

/// An MD5 digest: 16 bytes.
using Md5Digest = std::array<u8, 16>;

/// Calculates an MD5 digest (RFC 1321) in parts. MD5 is not secure against attacks: use it only to find changed or
/// damaged files.
class Md5 : public detail::BlockDigest<Md5, 64, false> {
public:
    /// Ends the digest and gives its 16 bytes. Call it one time, after the last update().
    [[nodiscard]] Md5Digest finish() noexcept;

private:
    friend class detail::BlockDigest<Md5, 64, false>;

    /// Processes one block of 64 bytes.
    void block(const u8* data) noexcept;

    std::array<u32, 4> state_{0x67452301U, 0xEFCDAB89U, 0x98BADCFEU, 0x10325476U};
};

/// Calculates the ED2K hash (eDonkey and eMule) in parts: the MD4 of a file of at most 9,728,000 bytes, else the MD4
/// of the MD4 digests of its parts of 9,728,000 bytes. A file of a whole number of parts gets no extra digest of an
/// empty part (the newer form of the hash).
class Ed2k {
public:
    /// The bytes of one part.
    static constexpr u64 kPartBytes = 9'728'000;

    /// Adds bytes to the hash.
    void update(std::span<const u8> data) noexcept;

    /// Ends the hash and gives its 16 bytes. Call it one time, after the last update().
    [[nodiscard]] Md4Digest finish() noexcept;

private:
    Md4 part_;
    u64 part_used_{0};
    Md4 list_;
    u64 parts_{0};
    Md4Digest first_{};
};

/// A 128-bit XXH3 digest, high 64 bits first (the order of xxhsum).
using Xxh3_128Digest = std::array<u8, 16>;

/// Calculates XXH3 checksums (64 or 128 bits, seed 0) in parts, with the xxHash library. XXH3 is very fast and
/// finds damage, but it is not a cryptographic digest.
class Xxh3 {
public:
    /// Starts the checksum.
    Xxh3() noexcept;

    /// Adds bytes to the checksum.
    void update(std::span<const u8> data) noexcept;

    /// Gives the 64-bit checksum of the bytes so far (the value of "xxhsum -H3").
    [[nodiscard]] u64 value64() const noexcept;

    /// Gives the 128-bit checksum of the bytes so far (the value of "xxhsum -H2"), high 64 bits first.
    [[nodiscard]] Xxh3_128Digest value128() const noexcept;

private:
    alignas(64) std::array<std::byte, 640> state_{};  ///< The XXH3 state of the library.
};

}  // namespace dc
