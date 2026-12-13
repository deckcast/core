// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/library/guest_drive.hpp>

#include <deckcast/base/path.hpp>
#include <deckcast/tags/tags.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <system_error>
#include <utility>

namespace dc::library {

namespace {

/// Tells if a folder of a drive is a hidden or system folder that holds no music of the guest.
bool skip_folder(const std::string& name) {
    return name.empty() || name.front() == '.' || name.front() == '$' || name == "System Volume Information" ||
           name == "RECYCLER" || name == "LOST.DIR" || name == "lost+found" || name == "__MACOSX";
}

/// Tells if a file is a macOS resource fork ("._Song.mp3") or another hidden file.
bool skip_file(const std::string& name) {
    return name.empty() || name.front() == '.';
}

/// Gives a path below the folder for a file name that is not in use: "Song.mp3", "Song (2).mp3", ...
std::filesystem::path free_name(const std::filesystem::path& folder, const std::filesystem::path& name) {
    std::error_code ec;
    auto candidate = folder / name;
    if (!std::filesystem::exists(candidate, ec)) {
        return candidate;
    }
    const std::string stem = path_to_utf8(name.stem());
    const std::string ext = path_to_utf8(name.extension());
    for (int n = 2;; ++n) {
        candidate = folder / path_from_utf8(stem + " (" + std::to_string(n) + ")" + ext);
        if (!std::filesystem::exists(candidate, ec)) {
            return candidate;
        }
    }
}

/// Writes bytes to a file. Gives false when the write fails.
bool write_bytes(const std::filesystem::path& file, const std::vector<u8>& bytes) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    out.close();
    return static_cast<bool>(out);
}

/// Fills the tags and the audio properties of a guest file.
void read_guest_tags(GuestFile& file) {
    auto read = tags::read_file(file.path);
    if (!read) {
        file.error = read.error().message;
        return;
    }
    const auto& t = read.value().tags;
    const auto& p = read.value().properties;
    if (!t.title.empty()) {
        file.title = t.title;
    }
    file.artist = t.artist;
    file.album = t.album;
    file.genre = t.genre;
    file.key = t.key;
    file.isrc = t.isrc;
    file.bpm = t.bpm;
    file.length_ms = p.length_ms;
    file.bitrate_kbps = p.bitrate_kbps;
    file.sample_rate = p.sample_rate;
    file.channels = p.channels;
    file.tags_read = true;
    if (p.sample_rate == 0 || p.length_ms == 0) {
        file.error = "The file has no audio that the tag reader can find.";
    }
}

}  // namespace

/// Finds the audio files below the root of a drive and reads their tags.
Result<GuestCatalog> catalog_guest_drive(const std::filesystem::path& root, const GuestScanOptions& options) {
    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec)) {
        return fail(ErrorCode::not_found, "The drive root does not exist: " + path_to_utf8(root));
    }
    const auto stopped = [&] { return options.cancel != nullptr && options.cancel->load(std::memory_order_relaxed); };

    GuestCatalog catalog;
    std::filesystem::recursive_directory_iterator it(root, std::filesystem::directory_options::skip_permission_denied,
                                                     ec);
    for (; !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (stopped()) {
            catalog.cancelled = true;
            break;
        }
        const std::string name = path_to_utf8(it->path().filename());
        std::error_code type_ec;
        if (it->is_directory(type_ec)) {
            if (skip_folder(name) || it->is_symlink(type_ec) || it.depth() >= options.max_depth) {
                it.disable_recursion_pending();
            }
            continue;
        }
        if (skip_file(name) || !it->is_regular_file(type_ec) || !tags::is_supported_extension(it->path())) {
            continue;
        }
        if (catalog.files.size() >= options.max_files) {
            catalog.truncated = true;
            break;
        }
        GuestFile file;
        file.path = it->path();
        file.rel_path = path_to_utf8(it->path().lexically_relative(root));
        std::replace(file.rel_path.begin(), file.rel_path.end(), '\\', '/');
        file.size = static_cast<s64>(it->file_size(type_ec));
        const auto time = it->last_write_time(type_ec);
        file.mtime = std::chrono::duration_cast<std::chrono::seconds>(time.time_since_epoch()).count();
        file.title = path_to_utf8(it->path().stem());
        catalog.files.push_back(std::move(file));
        if (options.progress) {
            options.progress(catalog.files.size(), 0);
        }
    }
    std::sort(catalog.files.begin(), catalog.files.end(),
              [](const GuestFile& a, const GuestFile& b) { return a.rel_path < b.rel_path; });
    if (!options.read_tags) {
        return catalog;
    }
    usize read = 0;
    for (auto& file : catalog.files) {
        if (stopped()) {
            catalog.cancelled = true;
            break;
        }
        read_guest_tags(file);
        if (options.fingerprint) {
            file.fingerprint = options.fingerprint(file.path);
        }
        ++read;
        if (options.progress) {
            options.progress(catalog.files.size(), read);
        }
    }
    return catalog;
}

/// Gives the folder for the guest files of this program session.
std::filesystem::path guest_session_folder(std::string_view session) {
    std::error_code ec;
    auto temp = std::filesystem::temp_directory_path(ec);
    if (ec) {
        temp = std::filesystem::current_path(ec);
    }
    return temp / "DeckCast" / "guest" / path_from_utf8(session.empty() ? std::string_view("session") : session);
}

/// Copies a file of a guest drive into a folder.
Result<TakenFile> take_guest_file(const GuestFile& file, const std::filesystem::path& folder,
                                  const TakeOptions& options) {
    ReadFileOptions read_options;
    read_options.cancel = options.cancel;
    read_options.progress = options.progress;
    auto bytes = read_file_bytes(file.path, read_options);
    if (!bytes) {
        return bytes.error();
    }
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    if (ec) {
        return fail(ErrorCode::io, "Cannot make the folder " + path_to_utf8(folder) + ": " + ec.message());
    }
    const auto target = free_name(folder, file.path.filename());
    auto part = target;
    part += ".part";
    const auto remove_part = [&] {
        std::error_code ignored;
        std::filesystem::remove(part, ignored);
    };
    if (!write_bytes(part, *bytes.value())) {
        remove_part();
        return fail(ErrorCode::io, "Cannot write " + path_to_utf8(part));
    }
    if (options.verify) {
        auto again = read_file_bytes(part);
        if (!again || *again.value() != *bytes.value()) {
            remove_part();
            return fail(ErrorCode::io, "The copy of " + path_to_utf8(file.path) + " is not the same as the source");
        }
    }
    std::filesystem::rename(part, target, ec);
    if (ec) {
        remove_part();
        return fail(ErrorCode::io, "Cannot rename " + path_to_utf8(part) + ": " + ec.message());
    }
    const auto time = std::filesystem::last_write_time(file.path, ec);
    if (!ec) {
        std::filesystem::last_write_time(target, time, ec);  // Keep the date of the file of the guest.
    }
    return TakenFile{target, std::move(bytes).value()};
}

/// Copies a guest file into a library folder and adds the copy to the library.
Result<ImportedFile> import_guest_file(Library& library, const GuestFile& file, const std::filesystem::path& folder,
                                       const TakeOptions& options) {
    auto taken = take_guest_file(file, folder, options);
    if (!taken) {
        return taken.error();
    }
    auto scanned = library.scan_file(taken.value().copy);
    if (!scanned) {
        return scanned.error();
    }
    return ImportedFile{std::move(taken).value(), scanned.value().id};
}

}  // namespace dc::library
