// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// dc_image_pack: writes and reads compressed images and virtual disks, so that CI can check them with other programs
// (qemu-img, 7-Zip, gzip, bzip2, unzip, maxcso).
//
//   dc_image_pack pack FORMAT INPUT OUTPUT [--block N] [--cso2] [--fixed] [--compressed]
//       FORMAT: cso, zso, dax, gz, bz2, zip, vhd, vhdx, vmdk, vdi or qcow2. INPUT is a raw image.
//   dc_image_pack unpack INPUT OUTPUT
//       Writes the bytes of a compressed image or the sectors of a virtual disk as a raw file.
//   dc_image_pack info INPUT
//       Shows the format, the size and the kind.

#include <deckcast/base/path.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/packed_image.hpp>
#include <deckcast/fs/virtual_disk.hpp>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace dc;
using namespace dc::fs;

/// Shows the usage and gives the exit code 2.
int usage() {
    std::fputs(
        "usage: dc_image_pack pack FORMAT INPUT OUTPUT [--block N] [--cso2] [--fixed] [--compressed]\n"
        "       dc_image_pack unpack INPUT OUTPUT\n"
        "       dc_image_pack info INPUT\n",
        stderr);
    return 2;
}

/// Shows an error and gives the exit code 1.
int failed(const Error& e) {
    std::fprintf(stderr, "dc_image_pack: %s\n", e.message.c_str());
    return 1;
}

/// Opens a compressed image or a virtual disk, whichever the file is. Gives the source and its byte size.
Result<std::pair<std::unique_ptr<BlockSource>, u64>> open_any(const std::filesystem::path& file) {
    if (detect_packed_format(file) != PackedFormat::unknown) {
        auto s = open_packed_source(file);
        if (!s.ok()) {
            return s.error();
        }
        const u64 size = packed_info(*s.value())->size;
        return std::pair<std::unique_ptr<BlockSource>, u64>{std::move(s).value(), size};
    }
    auto s = open_virtual_disk(file);
    if (!s.ok()) {
        return s.error();
    }
    const u64 size = virtual_disk_info(*s.value())->size;
    return std::pair<std::unique_ptr<BlockSource>, u64>{std::move(s).value(), size};
}

/// Writes the bytes of a source to a raw file.
int unpack(const std::filesystem::path& in, const std::filesystem::path& out) {
    auto opened = open_any(in);
    if (!opened.ok()) {
        return failed(opened.error());
    }
    auto& [source, size] = opened.value();
    std::ofstream file(out, std::ios::binary | std::ios::trunc);
    std::vector<u8> buffer(usize{1} << 20U);
    for (u64 at = 0; at < size; at += buffer.size()) {
        const auto n = static_cast<usize>(std::min<u64>(buffer.size(), size - at));
        if (auto r = source->read_bytes(at, std::span<u8>(buffer).first(n)); !r.ok()) {
            return failed(r.error());
        }
        file.write(reinterpret_cast<const char*>(buffer.data()), static_cast<std::streamsize>(n));
    }
    return file ? 0 : 1;
}

/// Shows the facts of a file.
int info(const std::filesystem::path& in) {
    auto opened = open_any(in);
    if (!opened.ok()) {
        return failed(opened.error());
    }
    const auto& source = *opened.value().first;
    if (const auto* p = packed_info(source)) {
        std::printf("%s %llu bytes, block %u, %s\n", to_string(p->format), static_cast<unsigned long long>(p->size),
                    p->block_bytes, path_to_utf8(p->inner_name).c_str());
    } else if (const auto* v = virtual_disk_info(source)) {
        std::printf("%s %llu bytes, %s, block %u%s%s\n", to_string(v->format), static_cast<unsigned long long>(v->size),
                    v->kind.c_str(), v->block_bytes, v->parent ? ", parent " : "",
                    v->parent ? path_to_utf8(*v->parent).c_str() : "");
    }
    return 0;
}

/// Writes a raw file in a format.
int pack(int argc, char** argv) {
    if (argc < 5) {
        return usage();
    }
    const std::string_view format = argv[2];
    const std::filesystem::path in = path_from_utf8(argv[3]);
    const std::filesystem::path out = path_from_utf8(argv[4]);
    u32 block = 0;
    bool cso2 = false;
    bool fixed = false;
    bool compressed = false;
    for (int i = 5; i < argc; ++i) {
        const std::string_view a = argv[i];
        if (a == "--block" && i + 1 < argc) {
            block = static_cast<u32>(std::strtoul(argv[++i], nullptr, 10));
        } else if (a == "--cso2") {
            cso2 = true;
        } else if (a == "--fixed") {
            fixed = true;
        } else if (a == "--compressed") {
            compressed = true;
        } else {
            return usage();
        }
    }
    auto source = FileSource::open(in, 512);
    if (!source.ok()) {
        return failed(source.error());
    }
    const struct {
        std::string_view key;
        PackedFormat format;
    } packed[] = {{"cso", PackedFormat::cso}, {"zso", PackedFormat::zso},   {"dax", PackedFormat::dax},
                  {"gz", PackedFormat::gzip}, {"bz2", PackedFormat::bzip2}, {"zip", PackedFormat::zip}};
    for (const auto& p : packed) {
        if (p.key == format) {
            PackOptions o;
            o.format = p.format;
            o.cso_version = cso2 ? 2 : 1;
            if (block != 0) {
                o.block_bytes = block;
            }
            o.inner_name = in.filename();
            auto r = write_packed_image(out, *source.value(), o);
            return r.ok() ? 0 : failed(r.error());
        }
    }
    const struct {
        std::string_view key;
        VirtualDiskFormat format;
    } disks[] = {{"vhd", VirtualDiskFormat::vhd},
                 {"vhdx", VirtualDiskFormat::vhdx},
                 {"vmdk", VirtualDiskFormat::vmdk},
                 {"vdi", VirtualDiskFormat::vdi},
                 {"qcow2", VirtualDiskFormat::qcow2}};
    for (const auto& d : disks) {
        if (d.key == format) {
            VirtualDiskOptions o;
            o.format = d.format;
            o.fixed = fixed;
            o.compressed = compressed;
            o.block_bytes = block;
            auto r = write_virtual_disk(out, *source.value(), o);
            return r.ok() ? 0 : failed(r.error());
        }
    }
    return usage();
}

}  // namespace

/// Runs the command of the first argument.
int main(int argc, char** argv) {
    if (argc < 3) {
        return usage();
    }
    const std::string_view command = argv[1];
    if (command == "pack") {
        return pack(argc, argv);
    }
    if (command == "unpack" && argc == 4) {
        return unpack(path_from_utf8(argv[2]), path_from_utf8(argv[3]));
    }
    if (command == "info") {
        return info(path_from_utf8(argv[2]));
    }
    return usage();
}
