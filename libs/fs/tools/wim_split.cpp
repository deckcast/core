// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// dc_wim_split: splits a WIM image into .swm parts with split_wim(). CI on Windows makes an image with DISM, splits
// it with this tool, and applies the parts with DISM, so Windows itself checks the parts.
//
// Usage: dc_wim_split WIM FOLDER BASE [MAX_MIB]
//   Writes FOLDER/BASE.swm, FOLDER/BASE2.swm, ... Each part is at most MAX_MIB MiB (default 3800).

#include <deckcast/fs/wim_split.hpp>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

/// Splits the image and writes the parts.
int main(int argc, char** argv) {
    using namespace dc;
    using namespace dc::fs;
    if (argc < 4) {
        std::fprintf(stderr, "Usage: dc_wim_split WIM FOLDER BASE [MAX_MIB]\n");
        return 2;
    }
    const std::filesystem::path wim = argv[1];
    std::ifstream in(wim, std::ios::binary);
    if (!in) {
        std::fprintf(stderr, "Cannot open %s\n", argv[1]);
        return 1;
    }
    const u64 size = std::filesystem::file_size(wim);
    const FatReader read = [&in](u64 offset, std::span<u8> out) -> Result<void> {
        in.clear();
        in.seekg(static_cast<std::streamoff>(offset));
        in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
        if (!in) {
            return fail(ErrorCode::io, "The WIM image cannot be read");
        }
        return {};
    };
    WimSplitOptions options;
    if (argc > 4) {
        options.max_part_bytes = std::strtoull(argv[4], nullptr, 10) << 20;
    }
    auto parts = split_wim(size, read, argv[3], options);
    if (!parts.ok()) {
        std::fprintf(stderr, "split_wim: %s\n", parts.error().message.c_str());
        return 1;
    }
    const std::filesystem::path folder = argv[2];
    std::filesystem::create_directories(folder);
    std::vector<u8> buffer(u64{4} << 20);
    for (const auto& part : parts.value()) {
        std::ofstream out(folder / part.name, std::ios::binary | std::ios::trunc);
        for (u64 at = 0; at < part.size; at += buffer.size()) {
            const u64 n = std::min<u64>(buffer.size(), part.size - at);
            const auto span = std::span<u8>(buffer).first(static_cast<usize>(n));
            if (auto r = part.read(at, span); !r.ok()) {
                std::fprintf(stderr, "%s: %s\n", part.name.c_str(), r.error().message.c_str());
                return 1;
            }
            out.write(reinterpret_cast<const char*>(span.data()), static_cast<std::streamsize>(n));
        }
        std::printf("%s: %llu bytes\n", part.name.c_str(), static_cast<unsigned long long>(part.size));
    }
    return 0;
}
