// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "packed_internal.hpp"
#include "vdisk_internal.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/packed_image.hpp>
#include <deckcast/fs/virtual_disk.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <fstream>
#include <random>

namespace dc::fs {

namespace detail {

/// Each run from its place: a file, zeros, the parent or the reader of the format.
Result<void> DiskSource::read_at(u64 offset, std::span<u8> out) {
    usize done = 0;
    while (done < out.size()) {
        const u64 at = offset + done;
        auto run = locate(at);
        if (!run.ok()) {
            return run.error();
        }
        const DiskRun& r = run.value();
        const usize n = static_cast<usize>(std::min<u64>(out.size() - done, std::max<u64>(r.length, 1)));
        const std::span<u8> part = out.subspan(done, n);
        switch (r.kind) {
            case RunKind::data:
                if (auto rd = files_[r.file]->read_padded(r.offset, part); !rd.ok()) {
                    return rd;
                }
                break;
            case RunKind::zero: std::fill(part.begin(), part.end(), u8{0}); break;
            case RunKind::parent:
                if (parent_) {
                    if (auto rd = parent_->read_image(at, part); !rd.ok()) {
                        return rd;
                    }
                } else {
                    std::fill(part.begin(), part.end(), u8{0});
                }
                break;
            case RunKind::special:
                if (auto rd = read_special(at, part); !rd.ok()) {
                    return rd;
                }
                break;
        }
        done += n;
    }
    return {};
}

/// No format has special runs unless it says so.
Result<void> DiskSource::read_special(u64 offset, std::span<u8> out) {
    (void)offset;
    (void)out;
    return fail(ErrorCode::internal, "The virtual disk reader has no special runs");
}

/// Reads through the file.
Result<void> DiskSource::read_file(usize file, u64 offset, std::span<u8> out) {
    return files_[file]->read(offset, out);
}

/// Opens with the reader of the detected format.
Result<std::unique_ptr<DiskSource>> open_disk(const std::filesystem::path& file, int depth) {
    if (depth > kMaxParents) {
        return fail(ErrorCode::parse, name_of(file) + " has more than " + std::to_string(kMaxParents) + " parents");
    }
    const VirtualDiskFormat format = detect_virtual_disk(file);
    auto opened = RandomFile::open(file);
    if (!opened.ok()) {
        return opened.error();
    }
    auto f = std::move(opened).value();
    switch (format) {
        case VirtualDiskFormat::vhd: return open_vhd(std::move(f), depth);
        case VirtualDiskFormat::vhdx: return open_vhdx(std::move(f), depth);
        case VirtualDiskFormat::vmdk: return open_vmdk(std::move(f), depth);
        case VirtualDiskFormat::vdi: return open_vdi(std::move(f), depth);
        case VirtualDiskFormat::qcow:
        case VirtualDiskFormat::qcow2: return open_qcow(std::move(f), depth);
        case VirtualDiskFormat::unknown: break;
    }
    return fail(ErrorCode::parse, name_of(file) + " is not a virtual disk");
}

/// The first candidate that exists.
Result<std::unique_ptr<DiskSource>> open_parent(const std::vector<std::filesystem::path>& candidates,
                                                const std::filesystem::path& child, int depth) {
    for (const auto& c : candidates) {
        std::error_code error;
        if (!c.empty() && std::filesystem::is_regular_file(c, error) && !std::filesystem::equivalent(c, child, error)) {
            return open_disk(c, depth + 1);
        }
    }
    return fail(ErrorCode::not_found, "Cannot find the parent disk of " + name_of(child) +
                                          (candidates.empty() ? std::string() : ": " + name_of(candidates.front())));
}

/// Changes the separators and takes away the Windows long-path prefix.
std::filesystem::path foreign_path(std::string text, const std::filesystem::path& child) {
    if (text.rfind("\\\\?\\", 0) == 0) {
        text = text.substr(4);
    }
    if (text.rfind("file://", 0) == 0) {
        text = text.substr(7);
    }
#if !defined(_WIN32)
    std::replace(text.begin(), text.end(), '\\', '/');
#endif
    std::filesystem::path p = path_from_utf8(text);
    if (p.is_relative()) {
        p = child.parent_path() / p;
    }
    return p.lexically_normal();
}

/// UTF-16 to UTF-8 with surrogate pairs.
std::string utf16_to_utf8(std::span<const u8> bytes, bool big) {
    std::string out;
    for (usize i = 0; i + 1 < bytes.size(); i += 2) {
        u32 c = big ? (u32{bytes[i]} << 8U) | bytes[i + 1] : (u32{bytes[i + 1]} << 8U) | bytes[i];
        if (c == 0) {
            break;
        }
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < bytes.size()) {
            const u32 low = big ? (u32{bytes[i + 2]} << 8U) | bytes[i + 3] : (u32{bytes[i + 3]} << 8U) | bytes[i + 2];
            if (low >= 0xDC00 && low < 0xE000) {
                c = 0x10000 + ((c - 0xD800) << 10U) + (low - 0xDC00);
                i += 2;
            }
        }
        if (c < 0x80) {
            out += static_cast<char>(c);
        } else if (c < 0x800) {
            out += static_cast<char>(0xC0 | (c >> 6U));
            out += static_cast<char>(0x80 | (c & 0x3FU));
        } else if (c < 0x10000) {
            out += static_cast<char>(0xE0 | (c >> 12U));
            out += static_cast<char>(0x80 | ((c >> 6U) & 0x3FU));
            out += static_cast<char>(0x80 | (c & 0x3FU));
        } else {
            out += static_cast<char>(0xF0 | (c >> 18U));
            out += static_cast<char>(0x80 | ((c >> 12U) & 0x3FU));
            out += static_cast<char>(0x80 | ((c >> 6U) & 0x3FU));
            out += static_cast<char>(0x80 | (c & 0x3FU));
        }
    }
    return out;
}

/// UTF-8 to UTF-16 little-endian, with surrogate pairs.
std::vector<u8> utf8_to_utf16le(const std::string& text) {
    std::vector<u8> out;
    const auto put = [&](u32 unit) {
        out.push_back(static_cast<u8>(unit));
        out.push_back(static_cast<u8>(unit >> 8U));
    };
    for (usize i = 0; i < text.size();) {
        const auto b = static_cast<u8>(text[i]);
        u32 c = b;
        usize n = 1;
        if (b >= 0xF0 && i + 3 < text.size()) {
            c = ((b & 0x07U) << 18U) | ((static_cast<u8>(text[i + 1]) & 0x3FU) << 12U) |
                ((static_cast<u8>(text[i + 2]) & 0x3FU) << 6U) | (static_cast<u8>(text[i + 3]) & 0x3FU);
            n = 4;
        } else if (b >= 0xE0 && i + 2 < text.size()) {
            c = ((b & 0x0FU) << 12U) | ((static_cast<u8>(text[i + 1]) & 0x3FU) << 6U) |
                (static_cast<u8>(text[i + 2]) & 0x3FU);
            n = 3;
        } else if (b >= 0xC0 && i + 1 < text.size()) {
            c = ((b & 0x1FU) << 6U) | (static_cast<u8>(text[i + 1]) & 0x3FU);
            n = 2;
        }
        i += n;
        if (c >= 0x10000) {
            c -= 0x10000;
            put(0xD800 + (c >> 10U));
            put(0xDC00 + (c & 0x3FFU));
        } else {
            put(c);
        }
    }
    return out;
}

/// Random bytes from a generator seeded with the time and the random device.
std::array<u8, 16> random_uuid() {
    static std::mt19937_64 random(std::random_device{}() ^
                                  static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::array<u8, 16> id{};
    const u64 a = random();
    const u64 b = random();
    std::memcpy(id.data(), &a, 8);
    std::memcpy(id.data() + 8, &b, 8);
    id[6] = static_cast<u8>((id[6] & 0x0FU) | 0x40U);
    id[8] = static_cast<u8>((id[8] & 0x3FU) | 0x80U);
    return id;
}

/// Reads up to the end of the source and fills the rest with zeros.
Result<bool> read_source_block(const DiskWrite& w, u64 offset, std::span<u8> out) {
    const u64 have_bytes = source_bytes(w.source);
    const u64 have = offset >= have_bytes ? 0 : std::min<u64>(out.size(), have_bytes - offset);
    std::fill(out.begin() + static_cast<std::ptrdiff_t>(have), out.end(), u8{0});
    if (have > 0) {
        if (auto r = w.source.read_bytes(offset, out.first(static_cast<usize>(have))); !r.ok()) {
            return r.error();
        }
    }
    return !all_zero(out);
}

}  // namespace detail

using namespace detail;

/// The names of the formats.
const char* to_string(VirtualDiskFormat format) noexcept {
    switch (format) {
        case VirtualDiskFormat::vhd: return "VHD";
        case VirtualDiskFormat::vhdx: return "VHDX";
        case VirtualDiskFormat::vmdk: return "VMDK";
        case VirtualDiskFormat::vdi: return "VDI";
        case VirtualDiskFormat::qcow: return "QCOW";
        case VirtualDiskFormat::qcow2: return "QCOW2";
        case VirtualDiskFormat::unknown: break;
    }
    return "Unknown";
}

/// The signatures: "vhdxfile", "KDMV", the VDI signature at 64, "QFI\xfb", a VMDK descriptor, "conectix" at byte 0
/// (dynamic VHD) or in the last 512 bytes (fixed VHD).
VirtualDiskFormat detect_virtual_disk(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::array<char, 512> head{};
    in.read(head.data(), static_cast<std::streamsize>(head.size()));
    const auto got = static_cast<usize>(in.gcount());
    if (got < 8) {
        return VirtualDiskFormat::unknown;
    }
    if (std::memcmp(head.data(), "vhdxfile", 8) == 0) {
        return VirtualDiskFormat::vhdx;
    }
    if (std::memcmp(head.data(), "KDMV", 4) == 0) {
        return VirtualDiskFormat::vmdk;
    }
    if (std::memcmp(head.data(), "QFI\xFB", 4) == 0) {
        const u64 version = get_be(reinterpret_cast<const u8*>(head.data()) + 4, 4);
        return version == 1 ? VirtualDiskFormat::qcow : VirtualDiskFormat::qcow2;
    }
    if (std::memcmp(head.data(), "conectix", 8) == 0) {
        return VirtualDiskFormat::vhd;
    }
    if (got >= 72 && get_le(reinterpret_cast<const u8*>(head.data()) + 64, 4) == 0xBEDA107FU) {
        return VirtualDiskFormat::vdi;
    }
    const std::string_view text(head.data(), got);
    if (text.find("# Disk DescriptorFile") != std::string_view::npos ||
        text.find("createType") != std::string_view::npos) {
        return VirtualDiskFormat::vmdk;
    }
    in.clear();
    in.seekg(-512, std::ios::end);
    std::array<char, 8> cookie{};
    in.read(cookie.data(), 8);
    if (in && std::memcmp(cookie.data(), "conectix", 8) == 0) {
        return VirtualDiskFormat::vhd;
    }
    in.clear();
    // A fixed VHD of an old program: the footer in the last 511 bytes.
    in.seekg(-511, std::ios::end);
    in.read(cookie.data(), 8);
    if (in && std::memcmp(cookie.data(), "conectix", 8) == 0) {
        return VirtualDiskFormat::vhd;
    }
    return VirtualDiskFormat::unknown;
}

/// Opens the disk and its parents.
Result<std::unique_ptr<BlockSource>> open_virtual_disk(const std::filesystem::path& file) {
    auto disk = open_disk(file, 0);
    if (!disk.ok()) {
        return disk.error();
    }
    return std::unique_ptr<BlockSource>(std::move(disk).value());
}

/// A dynamic cast to the disk source.
const VirtualDiskInfo* virtual_disk_info(const BlockSource& source) noexcept {
    const auto* d = dynamic_cast<const DiskSource*>(&source);
    return d == nullptr ? nullptr : &d->info();
}

/// The disk as one track of 2048-byte sectors.
Result<std::unique_ptr<DiscImage>> open_virtual_disk_image(const std::filesystem::path& file) {
    auto disk = open_disk(file, 0);
    if (!disk.ok()) {
        return disk.error();
    }
    std::shared_ptr<BlockSource> source(std::move(disk).value());
    return disc_image_of_source(std::move(source), file);
}

/// Each format to its writer.
Result<void> write_virtual_disk(const std::filesystem::path& file, BlockSource& source,
                                const VirtualDiskOptions& options, const std::function<void(f64)>& progress,
                                const std::atomic<bool>* cancel) {
    const u64 size = (source_bytes(source) + 511) / 512 * 512;
    if (size == 0) {
        return fail(ErrorCode::invalid_argument, "The disk is empty");
    }
    const DiskWrite w{file, source, size, options, progress, cancel};
    Result<void> r;
    switch (options.format) {
        case VirtualDiskFormat::vhd: r = write_vhd(w); break;
        case VirtualDiskFormat::vhdx: r = write_vhdx(w); break;
        case VirtualDiskFormat::vmdk: r = write_vmdk(w); break;
        case VirtualDiskFormat::vdi: r = write_vdi(w); break;
        case VirtualDiskFormat::qcow2: r = write_qcow2(w); break;
        default:
            return fail(ErrorCode::invalid_argument,
                        std::string("Dub cannot write ") + to_string(options.format) + " disks");
    }
    if (r.ok()) {
        report(progress, 1, 1);
    }
    return r;
}

/// The first data track through its 2048-byte user data.
Result<void> write_virtual_disk(const std::filesystem::path& file, DiscImage& image, const VirtualDiskOptions& options,
                                const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    const auto& tracks = image.layout().tracks;
    for (usize i = 0; i < tracks.size(); ++i) {
        if (tracks[i].mode != TrackMode::audio) {
            auto source = image.track_source(i);
            if (!source.ok()) {
                return source.error();
            }
            return write_virtual_disk(file, *source.value(), options, progress, cancel);
        }
    }
    return fail(ErrorCode::invalid_argument, "The image has no data track for a virtual disk");
}

}  // namespace dc::fs
