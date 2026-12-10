// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// Files on a storage that are not assets: for example the database archives and the settings files
/// of a backup (asset storage spec, section 17). The functions write, read, list and remove files by
/// their relative path on a storage of each kind. For a disk storage they use the root of the
/// mount of the host, after a check of its marker. For an object storage they use the object access
/// of the host.

#include <deckcast/assets/copy.hpp>
#include <deckcast/assets/store.hpp>
#include <deckcast/assets/types.hpp>
#include <deckcast/base/result.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::assets {

class ObjectAccess;

/// One file of a storage, from list_storage_files().
struct StorageFile {
    std::string rel_path;         ///< The relative path on the storage.
    std::int64_t size{0};         ///< The size in bytes.
    std::int64_t modified_ms{0};  ///< The time of the last change, in milliseconds since 1970 (UTC).
};

/// Writes a local file to a relative path of a storage. On a disk storage, the copy goes to a part
/// file and is then renamed. On an object storage, it is one PUT or a multipart upload, with the
/// BLAKE3 hash in the metadata. A file that exists is replaced. Gives the bytes that were written.
/// It fails with invalid_argument for a bad relative path, a read-only storage, or an object storage
/// with no object access; with not_found when the host has no mount of the storage; with io when
/// the mount is offline or a write fails; and with conflict when the cancel flag stops it.
[[nodiscard]] Result<std::int64_t> put_storage_file(AssetStore& store, HostId host, StorageId storage,
                                                    std::string_view rel_path, const std::filesystem::path& source,
                                                    ObjectAccess* object = nullptr, const CopyOptions& options = {});

/// Reads a file of a storage to a local file, through a part file. On an object storage, the hash
/// of the object (when its metadata has one) must be the hash of the data. Gives the bytes. It fails
/// as put_storage_file(), with not_found for a file that does not exist, and with parse for a hash
/// that is different.
[[nodiscard]] Result<std::int64_t> get_storage_file(AssetStore& store, HostId host, StorageId storage,
                                                    std::string_view rel_path, const std::filesystem::path& destination,
                                                    ObjectAccess* object = nullptr, const CopyOptions& options = {});

/// Lists the files below a folder of a storage (a relative path, or empty for all), in the order of
/// the relative paths. The marker, the other files of DeckCast and the part files are not given.
[[nodiscard]] Result<std::vector<StorageFile>> list_storage_files(AssetStore& store, HostId host, StorageId storage,
                                                                  std::string_view folder,
                                                                  ObjectAccess* object = nullptr);

/// Removes a file of a storage. A file that does not exist is not an error.
[[nodiscard]] Result<void> remove_storage_file(AssetStore& store, HostId host, StorageId storage,
                                               std::string_view rel_path, ObjectAccess* object = nullptr);

/// Gives the size and the time of a file of a storage, or no value when the file does not exist.
[[nodiscard]] Result<std::optional<StorageFile>> stat_storage_file(AssetStore& store, HostId host, StorageId storage,
                                                                   std::string_view rel_path,
                                                                   ObjectAccess* object = nullptr);

/// Reads at most `length` bytes of a file of a storage, from `offset`. At the end of the file it
/// gives fewer bytes; after the end, none. On an object storage it is one ranged GET. A file that
/// does not exist gives not_found. Keep uses it to send a range of a file (spec section 11, task 2).
[[nodiscard]] Result<std::string> read_storage_range(AssetStore& store, HostId host, StorageId storage,
                                                     std::string_view rel_path, std::int64_t offset,
                                                     std::int64_t length, ObjectAccess* object = nullptr);

namespace detail {

#if defined(DC_ASSETS_WITH_OBJECT)
/// The object storage part of put_storage_file().
Result<std::int64_t> put_object_file(AssetStore& store, ObjectAccess& access, StorageId storage,
                                     const std::string& rel_path, const std::filesystem::path& source,
                                     const CopyOptions& options);
/// The object storage part of get_storage_file().
Result<std::int64_t> get_object_file(AssetStore& store, ObjectAccess& access, StorageId storage,
                                     const std::string& rel_path, const std::filesystem::path& destination,
                                     const CopyOptions& options);
/// The object storage part of list_storage_files().
Result<std::vector<StorageFile>> list_object_files(AssetStore& store, ObjectAccess& access, StorageId storage,
                                                   const std::string& folder);
/// The object storage part of remove_storage_file().
Result<void> remove_object_file(AssetStore& store, ObjectAccess& access, StorageId storage,
                                const std::string& rel_path);
/// The object storage part of stat_storage_file().
Result<std::optional<StorageFile>> stat_object_file(AssetStore& store, ObjectAccess& access, StorageId storage,
                                                    const std::string& rel_path);
/// The object storage part of read_storage_range().
Result<std::string> read_object_range(AssetStore& store, ObjectAccess& access, StorageId storage,
                                      const std::string& rel_path, std::int64_t offset, std::int64_t length);
#endif

}  // namespace detail

}  // namespace dc::assets
