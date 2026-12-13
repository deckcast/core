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

}  // namespace dc
