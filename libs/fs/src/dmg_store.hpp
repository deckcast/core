// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The byte stores under the DMG reader of dc_fs: a file, a part of a store, stores one after the other (the
/// segments of a UDIF image), the decrypted data of an encrypted container (CEncryptedEncoding version 1 and 2), the
/// media of a sparse image (.sparseimage) and the media of a sparse bundle (.sparsebundle). The layouts come from
/// public format descriptions; see docs/modules/fs.md.

#pragma once

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs::dmg {

/// Bytes that can be read at an offset.
class ByteStore {
public:
    /// Closes the store.
    virtual ~ByteStore() = default;

    /// Gives the size in bytes.
    [[nodiscard]] virtual u64 size() const noexcept = 0;

    /// Reads bytes from an offset. A read past the end fails with invalid_argument.
    virtual Result<void> read(u64 offset, std::span<u8> out) = 0;
};

/// Opens a file as a store. It fails with not_found.
[[nodiscard]] Result<std::shared_ptr<ByteStore>> open_file_store(const std::filesystem::path& file);

/// Gives the bytes of a store as a store.
[[nodiscard]] std::shared_ptr<ByteStore> memory_store(std::vector<u8> bytes);

/// Gives a part of a store: size bytes from an offset.
[[nodiscard]] std::shared_ptr<ByteStore> slice_store(std::shared_ptr<ByteStore> store, u64 offset, u64 size);

/// Gives stores one after the other as one store.
[[nodiscard]] std::shared_ptr<ByteStore> concat_store(std::vector<std::shared_ptr<ByteStore>> parts);

/// The kind of encrypted container at the start or the end of a store.
enum class Encryption : u8 {
    none,  ///< Not encrypted.
    v1,    ///< Version 1: the "cdsaencr" footer at the end.
    v2,    ///< Version 2: the "encrcdsa" header at the start.
};

/// Tells if a store is an encrypted container, and which version.
[[nodiscard]] Encryption encryption_of(ByteStore& store);

/// Tells if this build can decrypt and encrypt containers (it has OpenSSL).
[[nodiscard]] bool encryption_available() noexcept;

/// Opens the decrypted data of an encrypted container with a password. It fails with invalid_argument for an empty
/// or a wrong password, with unsupported for a key protector or a cipher that Dub does not know or a build without
/// OpenSSL, and with parse for a damaged container.
[[nodiscard]] Result<std::shared_ptr<ByteStore>> open_encrypted(std::shared_ptr<ByteStore> store,
                                                                std::string_view password);

/// The options of encrypt_store().
struct EncryptOptions {
    std::string password;                ///< The password. It must not be empty.
    u32 key_bits{256};                   ///< 128 or 256: AES-128 or AES-256.
    u32 iterations{1000};                ///< The PBKDF2 iterations of the password key.
    Encryption version{Encryption::v2};  ///< v2 (header) or v1 (footer).
    u64 band_blocks{0};  ///< Not 0: the IV numbers start again at 0 after each band of this many blocks.
};

/// Writes the bytes of a store as an encrypted container to a file. The progress gives 0 to 1. It fails with
/// invalid_argument for an empty password or a key size that is not 128 or 256, with unsupported for a build
/// without OpenSSL, and with io.
[[nodiscard]] Result<void> encrypt_store(ByteStore& plain, const std::filesystem::path& file,
                                         const EncryptOptions& options);

/// Tells if a store starts with the "sprs" header of a sparse image.
[[nodiscard]] bool is_sparse_image(ByteStore& store);

/// Opens the media of a sparse image. Bands that the image does not hold are zeros. It fails with parse.
[[nodiscard]] Result<std::shared_ptr<ByteStore>> open_sparse_image(std::shared_ptr<ByteStore> store);

/// Tells if a folder is a sparse bundle: it holds Info.plist and a bands folder.
[[nodiscard]] bool is_sparse_bundle(const std::filesystem::path& folder);

/// Tells if a sparse bundle is encrypted: its token file holds an encrypted container.
[[nodiscard]] bool sparse_bundle_encrypted(const std::filesystem::path& folder);

/// Opens the media of a sparse bundle. A band file that is missing or short gives zeros. An encrypted bundle needs
/// the password. It fails with parse, with not_found, and with the errors of open_encrypted().
[[nodiscard]] Result<std::shared_ptr<ByteStore>> open_sparse_bundle(const std::filesystem::path& folder,
                                                                    std::string_view password);

/// Tells if a store is a Disk Copy 4.2 image: the magic word 0100h at byte 82, and a data size that fits.
[[nodiscard]] bool is_diskcopy42(ByteStore& store);

/// Gives the sectors of a Disk Copy 4.2 image: the data after the 84-byte header. The tags after the data are not
/// part of the sectors.
[[nodiscard]] Result<std::shared_ptr<ByteStore>> open_diskcopy42(std::shared_ptr<ByteStore> store);

/// Gives the "blkx" resources of a classic resource fork (the table of an older UDIF image): the data of each.
/// It fails with parse for a damaged resource fork.
[[nodiscard]] Result<std::vector<std::vector<u8>>> resource_fork_blkx(std::span<const u8> fork);

}  // namespace dc::fs::dmg
