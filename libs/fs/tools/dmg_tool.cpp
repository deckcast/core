// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// dc_dmg: reads and writes Apple disk images with the DMG reader and writer of dc_fs. CI on macOS makes images with
// hdiutil, reads them with this tool and compares the sectors. It also writes images with this tool and gives them
// to hdiutil, so macOS itself checks them.
//
// Usage:
//   dc_dmg raw IMAGE OUT [PASSWORD]
//     Writes the 512-byte sectors of IMAGE (a DMG file, sparse image, sparse bundle or Disk Copy 4.2 image) to OUT.
//   dc_dmg write RAW OUT FORMAT [PASSWORD [BITS]]
//     Writes the sectors of the file RAW as OUT. FORMAT is raw, zlib, bzip2, lzfse, lzma or dc42. With a password,
//     the image is encrypted with AES of BITS bits (128 or 256, default 256).

#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/dmg.hpp>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

/// Writes all sectors of an image to a file.
int write_raw(const char* image, const char* out, const char* password) {
    using namespace dc;
    auto source = fs::open_dmg_source(image, {password != nullptr ? password : ""});
    if (!source.ok()) {
        std::fprintf(stderr, "%s\n", source.error().message.c_str());
        return 1;
    }
    auto& s = *source.value();
    std::ofstream file(out, std::ios::binary | std::ios::trunc);
    std::vector<u8> buffer(usize{2048} * 512);
    for (u64 b = 0; b < s.block_count(); b += 2048) {
        const auto n = static_cast<u32>(std::min<u64>(2048, s.block_count() - b));
        if (auto r = s.read(b, n, buffer); !r.ok()) {
            std::fprintf(stderr, "%s\n", r.error().message.c_str());
            return 1;
        }
        file.write(reinterpret_cast<const char*>(buffer.data()), static_cast<std::streamsize>(usize{n} * 512));
    }
    std::printf("%llu sectors\n", static_cast<unsigned long long>(s.block_count()));
    return file ? 0 : 1;
}

/// Writes a raw file as a DMG file or a Disk Copy 4.2 image.
int write_image(int argc, char** argv) {
    using namespace dc;
    std::ifstream in(argv[2], std::ios::binary);
    std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (bytes.empty() || bytes.size() % 512 != 0) {
        std::fprintf(stderr, "%s is empty or not whole 512-byte sectors\n", argv[2]);
        return 1;
    }
    fs::MemorySource source(std::move(bytes), 512);
    const std::string format = argv[4];
    Result<void> r{};
    if (format == "dc42") {
        r = fs::write_diskcopy42(argv[3], source, "DeckCast");
    } else {
        fs::DmgOptions options;
        options.compression = format == "raw"     ? fs::DmgCompression::raw
                              : format == "bzip2" ? fs::DmgCompression::bzip2
                              : format == "lzfse" ? fs::DmgCompression::lzfse
                              : format == "lzma"  ? fs::DmgCompression::lzma
                                                  : fs::DmgCompression::zlib;
        if (argc > 5) {
            options.password = argv[5];
        }
        if (argc > 6) {
            options.key_bits = static_cast<u32>(std::strtoul(argv[6], nullptr, 10));
        }
        r = fs::write_dmg(argv[3], source, options);
    }
    if (!r.ok()) {
        std::fprintf(stderr, "%s\n", r.error().message.c_str());
        return 1;
    }
    return 0;
}

}  // namespace

/// Runs the command of the first argument.
int main(int argc, char** argv) {
    if (argc >= 4 && std::string(argv[1]) == "raw") {
        return write_raw(argv[2], argv[3], argc > 4 ? argv[4] : nullptr);
    }
    if (argc >= 5 && std::string(argv[1]) == "write") {
        return write_image(argc, argv);
    }
    std::fprintf(stderr,
                 "Usage: dc_dmg raw IMAGE OUT [PASSWORD]\n       dc_dmg write RAW OUT FORMAT [PASSWORD [BITS]]\n");
    return 2;
}
