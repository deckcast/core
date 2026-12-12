// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "byte_io.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/base/types.hpp>

#include <cstdint>
#include <fstream>
#include <limits>
#include <system_error>

namespace dc::formats::detail {

/// Reads a whole file into memory.
Result<std::vector<std::byte>> read_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open " + path_to_utf8(file));
    }
    const std::streamoff size = in.tellg();
    if (size < 0) {
        return fail(ErrorCode::io, "Cannot get the size of " + path_to_utf8(file));
    }
    if (static_cast<std::uintmax_t>(size) > std::numeric_limits<usize>::max() ||
        static_cast<std::uintmax_t>(size) > static_cast<std::uintmax_t>(std::numeric_limits<std::streamsize>::max())) {
        return fail(ErrorCode::unsupported, "The file is too large to read into memory: " + path_to_utf8(file));
    }
    std::vector<std::byte> bytes(static_cast<usize>(size));
    in.seekg(0);
    if (!bytes.empty() && !in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size))) {
        return fail(ErrorCode::io, "Cannot read " + path_to_utf8(file));
    }
    return bytes;
}

/// Writes bytes to a file through a temporary file.
Result<void> write_file(const std::filesystem::path& file, std::span<const std::byte> bytes) {
    std::filesystem::path temp = file;
    temp += ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) {
            return fail(ErrorCode::io, "Cannot create " + path_to_utf8(temp));
        }
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!out) {
            return fail(ErrorCode::io, "Cannot write " + path_to_utf8(temp));
        }
    }
    std::error_code ec;
    std::filesystem::rename(temp, file, ec);
    if (ec) {
        std::filesystem::remove(temp, ec);
        return fail(ErrorCode::io, "Cannot replace " + path_to_utf8(file));
    }
    return {};
}

}  // namespace dc::formats::detail
