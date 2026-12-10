// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/assets/storage_files.hpp"

#include <deckcast/assets/paths.hpp>
#include <deckcast/base/path.hpp>

#include <algorithm>
#include <fstream>
#include <system_error>

#include "util.hpp"

namespace dc::assets {

namespace {

/// The suffix of a part file (as the copies of spec 7.2 use it).
constexpr std::string_view kPartSuffix = ".deckcast-part";

/// Gives the normal form of a relative path, or invalid_argument.
Result<std::string> checked_path(std::string_view rel_path) {
    auto normal = normalize_rel_path(rel_path);
    if (!normal) {
        return Error{ErrorCode::invalid_argument, "The relative path \"" + std::string(rel_path) + "\" is not valid."};
    }
    return normal;
}

/// Gives the storage, or not_found.
Result<Storage> storage_of(AssetStore& store, StorageId storage) {
    auto found = store.find_storage(storage);
    if (!found) {
        return found.error();
    }
    if (!found.value()) {
        return Error{ErrorCode::not_found, "The storage does not exist."};
    }
    return *found.value();
}

/// Copies a local file to a destination through a part file. Gives the bytes.
Result<std::int64_t> copy_local(const std::filesystem::path& source, const std::filesystem::path& destination,
                                const CopyOptions& options) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(source, ec)) {
        return Error{ErrorCode::not_found, "The file \"" + path_to_utf8(source) + "\" does not exist."};
    }
    const auto total = static_cast<std::int64_t>(std::filesystem::file_size(source, ec));
    std::filesystem::create_directories(destination.parent_path(), ec);
    auto part = destination;
    part += path_from_utf8(kPartSuffix);
    std::int64_t done = 0;
    {
        std::ifstream in(source, std::ios::binary);
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        if (!in || !out) {
            std::filesystem::remove(part, ec);
            return Error{ErrorCode::io,
                         "Cannot copy \"" + path_to_utf8(source) + "\" to \"" + path_to_utf8(destination) + "\"."};
        }
        std::vector<char> buffer(std::max<std::size_t>(options.buffer_bytes, 4096));
        while (in) {
            in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
            const auto n = in.gcount();
            if (n <= 0) {
                break;
            }
            out.write(buffer.data(), n);
            done += n;
            const bool stop = (options.cancel != nullptr && options.cancel->load()) ||
                              (options.progress && !options.progress(done, total));
            if (!out || stop) {
                out.close();
                std::filesystem::remove(part, ec);
                return stop ? Error{ErrorCode::conflict, "The copy was stopped."}
                            : Error{ErrorCode::io, "Cannot write \"" + path_to_utf8(destination) + "\"."};
            }
        }
        out.flush();
        if (!out || in.bad()) {
            out.close();
            std::filesystem::remove(part, ec);
            return Error{ErrorCode::io, "Cannot copy \"" + path_to_utf8(source) + "\"."};
        }
    }
    std::filesystem::rename(part, destination, ec);
    if (ec) {
        std::filesystem::remove(part, ec);
        return Error{ErrorCode::io, "Cannot rename the part file of \"" + path_to_utf8(destination) + "\"."};
    }
    return done;
}

/// Tells if a name is one that the listing leaves out: the marker, the files of DeckCast and part files.
bool hidden_name(const std::string& name) {
    return name.starts_with(".deckcast") || name.ends_with(kPartSuffix);
}

}  // namespace

/// Checks the path and the storage, then copies to the mount or uploads the object.
Result<std::int64_t> put_storage_file(AssetStore& store, HostId host, StorageId storage, std::string_view rel_path,
                                      const std::filesystem::path& source, ObjectAccess* object,
                                      const CopyOptions& options) {
    auto path = checked_path(rel_path);
    if (!path) {
        return path.error();
    }
    auto found = storage_of(store, storage);
    if (!found) {
        return found.error();
    }
    if (found.value().read_only) {
        return Error{ErrorCode::invalid_argument, "The storage \"" + found.value().name + "\" is read-only."};
    }
    if (found.value().kind == StorageKind::object) {
#if defined(DC_ASSETS_WITH_OBJECT)
        if (object == nullptr) {
            return Error{ErrorCode::invalid_argument, "An object storage needs the object access of the host."};
        }
        return detail::put_object_file(store, *object, storage, path.value(), source, options);
#else
        (void)object;
        return Error{ErrorCode::unsupported, "This build has no object storage."};
#endif
    }
    auto root = detail::online_root(store, storage, host);
    if (!root) {
        return root.error();
    }
    return copy_local(source, join_root(root.value(), path.value()), options);
}

/// Checks the path and the storage, then copies from the mount or downloads the object.
Result<std::int64_t> get_storage_file(AssetStore& store, HostId host, StorageId storage, std::string_view rel_path,
                                      const std::filesystem::path& destination, ObjectAccess* object,
                                      const CopyOptions& options) {
    auto path = checked_path(rel_path);
    if (!path) {
        return path.error();
    }
    auto found = storage_of(store, storage);
    if (!found) {
        return found.error();
    }
    if (found.value().kind == StorageKind::object) {
#if defined(DC_ASSETS_WITH_OBJECT)
        if (object == nullptr) {
            return Error{ErrorCode::invalid_argument, "An object storage needs the object access of the host."};
        }
        return detail::get_object_file(store, *object, storage, path.value(), destination, options);
#else
        (void)object;
        return Error{ErrorCode::unsupported, "This build has no object storage."};
#endif
    }
    auto root = detail::online_root(store, storage, host);
    if (!root) {
        return root.error();
    }
    return copy_local(join_root(root.value(), path.value()), destination, options);
}

/// Walks the folder below the root of the mount, or lists the keys of the object storage.
Result<std::vector<StorageFile>> list_storage_files(AssetStore& store, HostId host, StorageId storage,
                                                    std::string_view folder, ObjectAccess* object) {
    std::string base;
    if (!folder.empty()) {
        auto path = checked_path(folder);
        if (!path) {
            return path.error();
        }
        base = path.value();
    }
    auto found = storage_of(store, storage);
    if (!found) {
        return found.error();
    }
    if (found.value().kind == StorageKind::object) {
#if defined(DC_ASSETS_WITH_OBJECT)
        if (object == nullptr) {
            return Error{ErrorCode::invalid_argument, "An object storage needs the object access of the host."};
        }
        return detail::list_object_files(store, *object, storage, base);
#else
        (void)object;
        return Error{ErrorCode::unsupported, "This build has no object storage."};
#endif
    }
    auto root = detail::online_root(store, storage, host);
    if (!root) {
        return root.error();
    }
    const auto root_path = path_from_utf8(root.value());
    const auto start = base.empty() ? root_path : join_root(root.value(), base);
    std::vector<StorageFile> out;
    std::error_code ec;
    if (!std::filesystem::is_directory(start, ec)) {
        return out;
    }
    for (auto it = std::filesystem::recursive_directory_iterator(start, ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec) || hidden_name(path_to_utf8(it->path().filename()))) {
            continue;
        }
        auto rel = relative_to_root(root_path, it->path());
        const auto stat = detail::stat_file(it->path());
        if (!rel || !stat) {
            continue;
        }
        out.push_back({rel.value(), stat->first, stat->second * 1000});
    }
    if (ec) {
        return Error{ErrorCode::io, "Cannot list \"" + path_to_utf8(start) + "\": " + ec.message()};
    }
    std::sort(out.begin(), out.end(),
              [](const StorageFile& a, const StorageFile& b) { return a.rel_path < b.rel_path; });
    return out;
}

/// Removes the file below the root of the mount, or the object.
Result<void> remove_storage_file(AssetStore& store, HostId host, StorageId storage, std::string_view rel_path,
                                 ObjectAccess* object) {
    auto path = checked_path(rel_path);
    if (!path) {
        return path.error();
    }
    auto found = storage_of(store, storage);
    if (!found) {
        return found.error();
    }
    if (found.value().read_only) {
        return Error{ErrorCode::invalid_argument, "The storage \"" + found.value().name + "\" is read-only."};
    }
    if (found.value().kind == StorageKind::object) {
#if defined(DC_ASSETS_WITH_OBJECT)
        if (object == nullptr) {
            return Error{ErrorCode::invalid_argument, "An object storage needs the object access of the host."};
        }
        return detail::remove_object_file(store, *object, storage, path.value());
#else
        (void)object;
        return Error{ErrorCode::unsupported, "This build has no object storage."};
#endif
    }
    auto root = detail::online_root(store, storage, host);
    if (!root) {
        return root.error();
    }
    std::error_code ec;
    std::filesystem::remove(join_root(root.value(), path.value()), ec);
    if (ec) {
        return Error{ErrorCode::io, "Cannot remove \"" + path.value() + "\": " + ec.message()};
    }
    return {};
}

/// Reads the size and time of the file below the root of the mount, or the head of the object.
Result<std::optional<StorageFile>> stat_storage_file(AssetStore& store, HostId host, StorageId storage,
                                                     std::string_view rel_path, ObjectAccess* object) {
    auto path = checked_path(rel_path);
    if (!path) {
        return path.error();
    }
    auto found = storage_of(store, storage);
    if (!found) {
        return found.error();
    }
    if (found.value().kind == StorageKind::object) {
#if defined(DC_ASSETS_WITH_OBJECT)
        if (object == nullptr) {
            return Error{ErrorCode::invalid_argument, "An object storage needs the object access of the host."};
        }
        return detail::stat_object_file(store, *object, storage, path.value());
#else
        (void)object;
        return Error{ErrorCode::unsupported, "This build has no object storage."};
#endif
    }
    auto root = detail::online_root(store, storage, host);
    if (!root) {
        return root.error();
    }
    const auto stat = detail::stat_file(join_root(root.value(), path.value()));
    if (!stat) {
        return std::optional<StorageFile>{};
    }
    return std::optional<StorageFile>{StorageFile{path.value(), stat->first, stat->second * 1000}};
}

/// Reads the range from the file below the root of the mount, or with a ranged GET of the object.
Result<std::string> read_storage_range(AssetStore& store, HostId host, StorageId storage, std::string_view rel_path,
                                       std::int64_t offset, std::int64_t length, ObjectAccess* object) {
    if (offset < 0 || length < 0) {
        return Error{ErrorCode::invalid_argument, "The offset and the length must not be negative."};
    }
    auto path = checked_path(rel_path);
    if (!path) {
        return path.error();
    }
    auto found = storage_of(store, storage);
    if (!found) {
        return found.error();
    }
    if (length == 0) {
        return std::string{};
    }
    if (found.value().kind == StorageKind::object) {
#if defined(DC_ASSETS_WITH_OBJECT)
        if (object == nullptr) {
            return Error{ErrorCode::invalid_argument, "An object storage needs the object access of the host."};
        }
        return detail::read_object_range(store, *object, storage, path.value(), offset, length);
#else
        (void)object;
        return Error{ErrorCode::unsupported, "This build has no object storage."};
#endif
    }
    auto root = detail::online_root(store, storage, host);
    if (!root) {
        return root.error();
    }
    const auto file = join_root(root.value(), path.value());
    const auto stat = detail::stat_file(file);
    if (!stat) {
        return Error{ErrorCode::not_found, "The file \"" + path.value() + "\" does not exist."};
    }
    if (offset >= stat->first) {
        return std::string{};
    }
    const std::int64_t count = std::min(length, stat->first - offset);
    std::ifstream in(file, std::ios::binary);
    std::string out(static_cast<std::size_t>(count), '\0');
    in.seekg(offset);
    in.read(out.data(), static_cast<std::streamsize>(count));
    if (!in || in.gcount() != count) {
        return Error{ErrorCode::io, "Cannot read \"" + path.value() + "\"."};
    }
    return out;
}

}  // namespace dc::assets
