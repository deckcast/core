// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/path.hpp>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <system_error>

namespace dc {

/// Reads all the bytes of a file, one chunk at a time.
Result<SharedBytes> read_file_bytes(const std::filesystem::path& file, const ReadFileOptions& options) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    if (ec) {
        const bool missing = ec == std::errc::no_such_file_or_directory || !std::filesystem::exists(file);
        return fail(missing ? ErrorCode::not_found : ErrorCode::io,
                    "Cannot read the size of " + path_to_utf8(file) + ": " + ec.message());
    }
    if (size > options.max_bytes) {
        return fail(ErrorCode::unsupported, "The file is too large to keep in memory: " + path_to_utf8(file));
    }
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::io, "Cannot open " + path_to_utf8(file));
    }
    auto bytes = std::make_shared<std::vector<u8>>(static_cast<usize>(size));
    const usize chunk = std::max<usize>(options.chunk_bytes, 4096);
    usize done = 0;
    while (done < bytes->size()) {
        if (options.cancel != nullptr && options.cancel->load(std::memory_order_relaxed)) {
            return fail(ErrorCode::conflict, "The read was stopped: " + path_to_utf8(file));
        }
        const usize want = std::min(chunk, bytes->size() - done);
        in.read(reinterpret_cast<char*>(bytes->data() + done), static_cast<std::streamsize>(want));
        const auto got = static_cast<usize>(in.gcount());
        if (got != want) {
            return fail(ErrorCode::io, "The read of " + path_to_utf8(file) + " stopped at byte " +
                                           std::to_string(done + got) + " of " + std::to_string(bytes->size()));
        }
        done += got;
        if (options.progress) {
            options.progress(done, bytes->size());
        }
    }
    // A file that became longer during the read is not complete in memory.
    if (in.peek() != std::char_traits<char>::eof()) {
        return fail(ErrorCode::io, "The file changed during the read: " + path_to_utf8(file));
    }
    return SharedBytes(std::move(bytes));
}

namespace {

/// Reads all the bytes of a file into a container of bytes or characters: it gets the size, then reads one time.
template <class Bytes>
Result<Bytes> read_whole(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    if (!in) {
        std::error_code ec;
        const bool missing = !std::filesystem::exists(file, ec);
        return fail(missing ? ErrorCode::not_found : ErrorCode::io, "Cannot open " + path_to_utf8(file));
    }
    const std::streamoff size = in.tellg();
    if (size < 0) {
        return fail(ErrorCode::io, "Cannot get the size of " + path_to_utf8(file));
    }
    Bytes bytes(static_cast<usize>(size), typename Bytes::value_type{});
    in.seekg(0);
    if (!bytes.empty() && !in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size))) {
        return fail(ErrorCode::io, "Cannot read " + path_to_utf8(file));
    }
    return bytes;
}

}  // namespace

/// Reads the bytes with read_whole().
Result<std::vector<u8>> read_whole_file(const std::filesystem::path& file) {
    return read_whole<std::vector<u8>>(file);
}

/// Reads the text with read_whole().
Result<std::string> read_text_file(const std::filesystem::path& file) {
    return read_whole<std::string>(file);
}

/// Writes the temporary file, closes it, and renames it over the file.
Result<void> write_file_atomic(const std::filesystem::path& file, std::span<const u8> bytes, bool create_folders) {
    std::error_code ec;
    if (create_folders && file.has_parent_path()) {
        std::filesystem::create_directories(file.parent_path(), ec);
        if (ec) {
            return fail(ErrorCode::io,
                        "Cannot make the folder " + path_to_utf8(file.parent_path()) + ": " + ec.message());
        }
    }
    std::filesystem::path temp = file;
    temp += ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (out) {
            out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            out.close();
        }
        if (!out) {
            std::filesystem::remove(temp, ec);
            return fail(ErrorCode::io, "Cannot write " + path_to_utf8(temp));
        }
    }
    std::filesystem::rename(temp, file, ec);
    if (ec) {
        std::filesystem::remove(temp, ec);
        return fail(ErrorCode::io, "Cannot replace " + path_to_utf8(file));
    }
    return {};
}

/// Writes the bytes of the text with the form for bytes.
Result<void> write_file_atomic(const std::filesystem::path& file, std::string_view text, bool create_folders) {
    return write_file_atomic(file, std::span<const u8>(reinterpret_cast<const u8*>(text.data()), text.size()),
                             create_folders);
}

}  // namespace dc
