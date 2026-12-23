// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Checksum files of output files: CRC-16, CRC-32, CRC-32C, CRC-64, Adler-32, XXH3-64, XXH3-128, MD5, ED2K, SHA-1,
/// SHA-224, SHA-256, SHA-384, SHA-512, SHA-512/256, SHA3-256, SHA3-512, BLAKE2s, BLAKE2b and BLAKE3, with the
/// algorithms of core. One read of a file gives all the selected digests.

#include <deckcast/base/job.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <array>
#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs_jobs {

/// The kinds of checksum.
enum class ChecksumKind : u8 {
    crc16,       ///< CRC-16/ARC, 4 hexadecimal digits, in a .crc16 file.
    crc32,       ///< CRC-32 (as zlib and PKZIP), in an SFV file (.sfv).
    crc64,       ///< CRC-64/XZ (as XZ and 7-Zip), 16 hexadecimal digits, in a .crc64 file.
    md5,         ///< MD5, in a .md5 file (md5sum).
    sha1,        ///< SHA-1, in a .sha1 file (sha1sum).
    sha256,      ///< SHA-256, in a .sha256 file (sha256sum).
    sha512,      ///< SHA-512, in a .sha512 file (sha512sum).
    sha3_256,    ///< SHA3-256, in a .sha3-256 file.
    blake2b,     ///< BLAKE2b-512, in a .b2 file (b2sum).
    blake3,      ///< BLAKE3 with 32 bytes, in a .b3 file (b3sum).
    adler32,     ///< Adler-32 (as zlib), 8 hexadecimal digits, in a .adler32 file.
    crc32c,      ///< CRC-32C (Castagnoli), 8 hexadecimal digits, in a .crc32c file.
    xxh3_64,     ///< XXH3 with 64 bits, as "XXH3_" and 16 digits, in a .xxh3 file (xxhsum -H3).
    xxh3_128,    ///< XXH3 with 128 bits, in a .xxh128 file (xxhsum -H2).
    ed2k,        ///< The ED2K hash (eDonkey and eMule), in a .ed2k file.
    sha224,      ///< SHA-224, in a .sha224 file (sha224sum).
    sha384,      ///< SHA-384, in a .sha384 file (sha384sum).
    sha512_256,  ///< SHA-512/256, in a .sha512-256 file (shasum -a 512256).
    sha3_512,    ///< SHA3-512, in a .sha3-512 file.
    blake2s,     ///< BLAKE2s-256, in a .b2s file.
};

/// The kinds, in the order of the boxes of the window and of the checksum files: the CRCs and fast checksums, then
/// the digests from the oldest to the newest. The values of the enum stay the same, for the saved settings.
inline constexpr std::array<ChecksumKind, 20> kChecksumKinds{
    ChecksumKind::crc16,    ChecksumKind::crc32,   ChecksumKind::crc32c,     ChecksumKind::crc64,
    ChecksumKind::adler32,  ChecksumKind::xxh3_64, ChecksumKind::xxh3_128,   ChecksumKind::md5,
    ChecksumKind::ed2k,     ChecksumKind::sha1,    ChecksumKind::sha224,     ChecksumKind::sha256,
    ChecksumKind::sha384,   ChecksumKind::sha512,  ChecksumKind::sha512_256, ChecksumKind::sha3_256,
    ChecksumKind::sha3_512, ChecksumKind::blake2s, ChecksumKind::blake2b,    ChecksumKind::blake3};

/// Gives the name of a kind for the command line: "crc16", "crc32", "crc32c", "crc64", "adler32", "xxh3", "xxh128",
/// "md5", "ed2k", "sha1", "sha224", "sha256", "sha384", "sha512", "sha512-256", "sha3-256", "sha3-512", "blake2s",
/// "blake2b" or "blake3".
[[nodiscard]] const char* checksum_key(ChecksumKind kind) noexcept;

/// Gives the name of a kind for the window, for example "SHA3-256".
[[nodiscard]] const char* checksum_name(ChecksumKind kind) noexcept;

/// Gives the extension of the checksum file of a kind, with the dot, for example ".sfv" or ".b3".
[[nodiscard]] const char* checksum_extension(ChecksumKind kind) noexcept;

/// Reads a name of checksum_key(). It fails with invalid_argument for another name.
[[nodiscard]] Result<ChecksumKind> parse_checksum(std::string_view key);

/// A set of checksum kinds.
struct ChecksumKinds {
    u32 mask{0};  ///< Bit n is the kind with the value n.

    /// Gives the set of all kinds.
    [[nodiscard]] static ChecksumKinds all() noexcept { return {(1U << kChecksumKinds.size()) - 1U}; }
    /// Tells if the set has a kind.
    [[nodiscard]] bool has(ChecksumKind kind) const noexcept { return (mask & (1U << static_cast<u32>(kind))) != 0; }
    /// Adds or removes a kind.
    void set(ChecksumKind kind, bool on = true) noexcept {
        mask = on ? (mask | (1U << static_cast<u32>(kind))) : (mask & ~(1U << static_cast<u32>(kind)));
    }
    /// Tells if the set has a kind.
    [[nodiscard]] bool any() const noexcept { return mask != 0; }
    /// Gives the set with one more kind.
    [[nodiscard]] ChecksumKinds with(ChecksumKind kind) const noexcept {
        ChecksumKinds k = *this;
        k.set(kind);
        return k;
    }
};

/// Reads a list of names of checksum_key() with commas, or "all". It fails with invalid_argument for another name.
[[nodiscard]] Result<ChecksumKinds> parse_checksum_list(std::string_view list);

/// The digests of one file.
struct FileDigests {
    std::filesystem::path file;                          ///< The file.
    std::array<std::string, kChecksumKinds.size()> hex;  ///< The digest of each kind in hexadecimal, or empty.
    std::string name;  ///< The name in a checksum file, with "/" between folders. Empty: the file name of file.

    /// Gives the digest of a kind, or an empty text.
    [[nodiscard]] const std::string& of(ChecksumKind kind) const noexcept { return hex[static_cast<usize>(kind)]; }
};

/// Calculates the selected digests of bytes that come in parts, for example the sectors of a track.
class ChecksumSet {
public:
    /// Starts the digests of a set of kinds.
    explicit ChecksumSet(const ChecksumKinds& kinds);
    /// Ends the digests.
    ~ChecksumSet();
    /// Takes the digests of another set.
    ChecksumSet(ChecksumSet&&) noexcept;
    /// Takes the digests of another set.
    ChecksumSet& operator=(ChecksumSet&&) noexcept;

    /// Adds bytes to each digest.
    void update(std::span<const u8> part);

    /// Ends each digest and gives its hexadecimal digits at the index of its kind; the other kinds are empty. Call
    /// it one time, after the last update().
    [[nodiscard]] std::array<std::string, kChecksumKinds.size()> finish();

private:
    struct State;
    std::unique_ptr<State> state_;
};

/// Calculates the selected digests of a file in one read, in parts. The progress gives the bytes that are done. It
/// fails with not_found or io for a file that cannot be read, and with conflict when cancel becomes true.
[[nodiscard]] Result<FileDigests> digest_file(const std::filesystem::path& file, const ChecksumKinds& kinds,
                                              const std::function<void(u64)>& progress = {},
                                              const std::atomic<bool>* cancel = nullptr);

/// Calculates the selected digests of a file as a part of a job. The control gets the fraction of the file.
[[nodiscard]] Result<FileDigests> digest_file(const std::filesystem::path& file, const ChecksumKinds& kinds,
                                              const JobControl& control);

/// The program name in the comment of an SFV file, when the caller gives no name.
inline constexpr std::string_view kChecksumGenerator = "DeckCast";

/// Gives the text of a checksum file. An SFV file has a comment line with the name of the program (generator), then
/// "name CRC" with 8 upper-case digits for each file. The other files have "digest  name" for each file, as md5sum,
/// sha256sum, b2sum and b3sum write them; an XXH3-64 digest starts with "XXH3_", as xxhsum writes it. A name with a
/// backslash or a line break gets the escapes of md5sum: the line starts with a backslash, a backslash in the name
/// becomes two, and a line feed or a carriage return becomes a backslash and "n" or "r".
[[nodiscard]] std::string checksum_file_text(ChecksumKind kind, const std::vector<FileDigests>& digests,
                                             std::string_view generator = kChecksumGenerator);

/// Writes a checksum file for each selected kind next to a main file: "MAIN.md5", "MAIN.sfv" and so on. It
/// replaces files that exist. Gives the files that it wrote. A failure leaves no partial file.
[[nodiscard]] Result<std::vector<std::filesystem::path>> write_checksum_files(
    const std::filesystem::path& main, const ChecksumKinds& kinds, const std::vector<FileDigests>& digests,
    std::string_view generator = kChecksumGenerator);

}  // namespace dc::fs_jobs
