// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The encryption of backup archives with AES-256-GCM (asset storage spec, section 17.3, item 6).
/// The file is cut into chunks, and each chunk has its own authentication tag, so that a large
/// archive is encrypted and checked as a stream. See docs/modules/backup.md for the format.

#include <deckcast/base/result.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace dc::backup {

/// The size of a key in bytes (AES-256).
inline constexpr std::size_t key_bytes = 32;

/// The file name extension that encryption adds.
inline constexpr std::string_view encrypted_extension = ".enc";

/// A key for the encryption of backups. The destructor clears the bytes.
class BackupKey {
public:
    /// Takes the 32 bytes of a key.
    explicit BackupKey(const std::array<std::uint8_t, key_bytes>& bytes) noexcept : bytes_(bytes) {}

    /// Clears the bytes.
    ~BackupKey();

    /// Copies a key.
    BackupKey(const BackupKey&) = default;

    /// Copies a key.
    BackupKey& operator=(const BackupKey&) = default;

    /// Gives the bytes.
    [[nodiscard]] const std::array<std::uint8_t, key_bytes>& bytes() const noexcept { return bytes_; }

    /// Gives the key ID: the first 8 bytes of SHA-256 of the key, as 16 hexadecimal digits. An
    /// encrypted file holds it, so that a wrong key gives a clear error. The ID does not help to
    /// find the key.
    [[nodiscard]] std::string id() const;

private:
    std::array<std::uint8_t, key_bytes> bytes_;
};

/// Makes a key file with 32 random bytes from the random generator of the operating system
/// (through OpenSSL). On POSIX systems, only the owner can read the file. A file that exists gives
/// ErrorCode::conflict, so that a key is never replaced.
[[nodiscard]] Result<BackupKey> make_key_file(const std::filesystem::path& file);

/// Reads a key file. A file that is not 32 bytes gives ErrorCode::parse. On POSIX systems, a file
/// that the group or other users can read or write gives ErrorCode::invalid_argument.
[[nodiscard]] Result<BackupKey> read_key_file(const std::filesystem::path& file);

/// The settings of an encryption.
struct EncryptOptions {
    /// The size of a chunk as a power of 2: 10 (1 KiB) to 24 (16 MiB). The default is 1 MiB.
    int chunk_log2{20};
};

/// Encrypts a file. The output is first written to "<to>.part", and then renamed.
[[nodiscard]] Result<void> encrypt_file(const std::filesystem::path& from, const std::filesystem::path& to,
                                        const BackupKey& key, const EncryptOptions& options = {});

/// Decrypts a file, and checks each chunk. The output is first written to "<to>.part", and renamed
/// only when all of the file is correct.
///
/// A file that is not an encrypted backup gives ErrorCode::parse. A different key gives
/// ErrorCode::invalid_argument. A changed, reordered or short file gives ErrorCode::parse.
[[nodiscard]] Result<void> decrypt_file(const std::filesystem::path& from, const std::filesystem::path& to,
                                        const BackupKey& key);

/// Reads the key ID of an encrypted file.
[[nodiscard]] Result<std::string> encrypted_key_id(const std::filesystem::path& file);

}  // namespace dc::backup
