// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// VMDK, from the public notes of the VMware Virtual Disk Format 1.1: a text descriptor (in its own file or in a
// sparse extent) lists the extents of the disk. A sparse extent ("KDMV") has a 512-byte header, a grain directory
// and grain tables of 32-bit sector numbers, and grains of data. A stream-optimized extent has compressed grains
// with a 12-byte header (the sector and the size), markers, and its grain directory at the end (in a footer). All
// values are little-endian.

#include "codecs.hpp"
#include "vdisk_internal.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace dc::fs::detail {

namespace {

constexpr u64 kSector = 512;
constexpr u64 kGdAtEnd = ~u64{0};
constexpr u32 kFlagNewline = 0x00000001U;
constexpr u32 kFlagRedundant = 0x00000002U;
constexpr u32 kFlagZeroGrain = 0x00000004U;
constexpr u32 kFlagCompressed = 0x00010000U;
constexpr u32 kFlagMarkers = 0x00020000U;

/// The values of a sparse extent header that the reader needs.
struct SparseHeader {
    u32 version{0};          ///< The version (1 to 3).
    u32 flags{0};            ///< The flags.
    u64 capacity{0};         ///< The sectors of the extent.
    u64 grain{0};            ///< The sectors of a grain.
    u64 descriptor{0};       ///< The sector of the embedded descriptor, or 0.
    u64 descriptor_size{0};  ///< The sectors of the embedded descriptor.
    u32 gtes{512};           ///< The entries of a grain table.
    u64 rgd{0};              ///< The sector of the redundant grain directory.
    u64 gd{0};               ///< The sector of the grain directory.
    u16 compression{0};      ///< 0: none, 1: deflate.
};

/// Reads a sparse extent header from 512 bytes.
SparseHeader parse_header(std::span<const u8> h) {
    SparseHeader s;
    s.version = static_cast<u32>(get_le(&h[4], 4));
    s.flags = static_cast<u32>(get_le(&h[8], 4));
    s.capacity = get_le(&h[12], 8);
    s.grain = get_le(&h[20], 8);
    s.descriptor = get_le(&h[28], 8);
    s.descriptor_size = get_le(&h[36], 8);
    s.gtes = static_cast<u32>(get_le(&h[44], 4));
    s.rgd = get_le(&h[48], 8);
    s.gd = get_le(&h[56], 8);
    s.compression = static_cast<u16>(get_le(&h[77], 2));
    return s;
}

/// The kinds of extents.
enum class ExtentKind : u8 { flat, zero, sparse };

/// One extent of the disk, in order.
struct Extent {
    u64 start{0};                       ///< The first sector of the disk in the extent.
    u64 sectors{0};                     ///< The sectors of the extent.
    ExtentKind kind{ExtentKind::zero};  ///< The kind.
    usize file{0};                      ///< The file of a flat or sparse extent.
    u64 offset{0};                      ///< The byte offset of a flat extent in its file.
    u64 grain{0};                       ///< The sectors of a grain.
    u32 gtes{512};                      ///< The entries of a grain table.
    std::vector<u32> gd;                ///< The grain directory: the sector of each grain table.
    bool compressed{false};             ///< The grains have a header and deflate data.
    bool zero_grain{false};             ///< A grain table entry of 1 means zeros.
};

/// The values of a descriptor: the keys and the extent lines.
struct Descriptor {
    std::map<std::string, std::string> keys;  ///< The lines "key = value", the value without quotes.
    struct Line {
        u64 sectors{0};    ///< The sectors.
        std::string type;  ///< FLAT, SPARSE, ZERO, VMFS, ...
        std::string file;  ///< The file name.
        u64 offset{0};     ///< The sector offset of a flat extent.
    };
    std::vector<Line> extents;  ///< The extent lines.
};

/// Takes away spaces at the start and the end.
std::string trim(const std::string& s) {
    const auto a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) {
        return {};
    }
    const auto b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

/// Reads the lines of a descriptor.
Descriptor parse_descriptor(const std::string& text) {
    Descriptor d;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#') {
            continue;
        }
        const std::string upper = [&] {
            std::string u = line.substr(0, 8);
            for (char& c : u) {
                c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            }
            return u;
        }();
        if (upper.rfind("RW ", 0) == 0 || upper.rfind("RDONLY ", 0) == 0 || upper.rfind("NOACCESS", 0) == 0) {
            std::istringstream fields(line);
            std::string access;
            Descriptor::Line e;
            fields >> access >> e.sectors >> e.type;
            for (char& c : e.type) {
                c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            }
            const auto q1 = line.find('"');
            const auto q2 = q1 == std::string::npos ? std::string::npos : line.find('"', q1 + 1);
            if (q2 != std::string::npos) {
                e.file = line.substr(q1 + 1, q2 - q1 - 1);
                std::istringstream rest(line.substr(q2 + 1));
                rest >> e.offset;
            }
            d.extents.push_back(e);
            continue;
        }
        const auto eq = line.find('=');
        if (eq != std::string::npos) {
            std::string value = trim(line.substr(eq + 1));
            if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
                value = value.substr(1, value.size() - 2);
            }
            d.keys[trim(line.substr(0, eq))] = value;
        }
    }
    return d;
}

/// A VMDK disk: its extents, a cache of grain tables, and the last compressed grain.
class VmdkSource final : public DiskSource {
public:
    /// Keeps the extents.
    VmdkSource(VirtualDiskInfo info, std::vector<std::unique_ptr<RandomFile>> files, std::vector<Extent> extents,
               bool has_parent)
        : DiskSource(std::move(info), std::move(files)), extents_(std::move(extents)), has_parent_(has_parent) {}

protected:
    /// The extent of the offset, then its grain table entry for a sparse extent.
    Result<DiskRun> locate(u64 offset) override {
        const u64 sector = offset / kSector;
        const auto it = std::upper_bound(extents_.begin(), extents_.end(), sector,
                                         [](u64 s, const Extent& e) { return s < e.start; });
        if (it == extents_.begin()) {
            return DiskRun{RunKind::zero, info_.size - offset, 0, 0};
        }
        const usize index = static_cast<usize>(it - extents_.begin()) - 1;
        const Extent& e = extents_[index];
        const u64 extent_end = std::min<u64>((e.start + e.sectors) * kSector, info_.size);
        if (offset >= extent_end) {
            return DiskRun{RunKind::zero, (it == extents_.end() ? info_.size : it->start * kSector) - offset, 0, 0};
        }
        const u64 in_extent = offset - e.start * kSector;
        const RunKind absent = has_parent_ ? RunKind::parent : RunKind::zero;
        switch (e.kind) {
            case ExtentKind::flat: return DiskRun{RunKind::data, extent_end - offset, e.file, e.offset + in_extent};
            case ExtentKind::zero: return DiskRun{RunKind::zero, extent_end - offset, 0, 0};
            case ExtentKind::sparse: break;
        }
        const u64 grain_bytes = e.grain * kSector;
        const u64 grain = in_extent / grain_bytes;
        const u64 in_grain = in_extent % grain_bytes;
        const u64 left = std::min<u64>(grain_bytes - in_grain, extent_end - offset);
        const u64 gdi = grain / e.gtes;
        if (gdi >= e.gd.size() || e.gd[static_cast<usize>(gdi)] == 0) {
            return DiskRun{absent, left, 0, 0};
        }
        auto table = grain_table(index, gdi);
        if (!table.ok()) {
            return table.error();
        }
        const u32 entry = (*table.value())[static_cast<usize>(grain % e.gtes)];
        if (entry == 0) {
            return DiskRun{absent, left, 0, 0};
        }
        if (entry == 1 && e.zero_grain) {
            return DiskRun{RunKind::zero, left, 0, 0};
        }
        if (e.compressed) {
            special_extent_ = index;
            special_sector_ = entry;
            special_grain_start_ = offset - in_grain;
            return DiskRun{RunKind::special, left, 0, 0};
        }
        return DiskRun{RunKind::data, left, e.file, u64{entry} * kSector + in_grain};
    }

    /// Expands the compressed grain that locate() found, and copies from it.
    Result<void> read_special(u64 offset, std::span<u8> out) override {
        const Extent& e = extents_[special_extent_];
        const u64 key = (u64{special_extent_} << 40U) | special_sector_;
        if (grain_key_ != key) {
            std::array<u8, 12> head{};
            RandomFile& f = file(e.file);
            if (auto r = f.read(u64{special_sector_} * kSector, head); !r.ok()) {
                return r;
            }
            const u64 size = get_le(&head[8], 4);
            if (size == 0 || size > e.grain * kSector * 2 + 1024) {
                return fail(ErrorCode::parse, name_of(f.path()) + " has a damaged compressed grain");
            }
            std::vector<u8> packed(static_cast<usize>(size));
            if (auto r = f.read(u64{special_sector_} * kSector + 12, packed); !r.ok()) {
                return r;
            }
            grain_.assign(static_cast<usize>(e.grain * kSector), 0);
            auto n = inflate_block(packed, grain_, DeflateWrap::any);
            if (!n.ok()) {
                grain_key_ = ~u64{0};
                return n.error();
            }
            grain_key_ = key;
        }
        std::memcpy(out.data(), grain_.data() + (offset - special_grain_start_), out.size());
        return {};
    }

private:
    /// Gives a grain table from the cache, or reads it.
    Result<const std::vector<u32>*> grain_table(usize extent, u64 gdi) {
        const u64 key = (u64{extent} << 40U) | gdi;
        if (const auto it = tables_.find(key); it != tables_.end()) {
            return &it->second;
        }
        const Extent& e = extents_[extent];
        std::vector<u8> raw(usize{e.gtes} * 4);
        if (auto r = file(e.file).read_padded(u64{e.gd[static_cast<usize>(gdi)]} * kSector, raw); !r.ok()) {
            return r.error();
        }
        std::vector<u32> table(e.gtes);
        for (usize i = 0; i < table.size(); ++i) {
            table[i] = static_cast<u32>(get_le(&raw[i * 4], 4));
        }
        if (tables_.size() > 4096) {
            tables_.clear();
        }
        return &tables_.emplace(key, std::move(table)).first->second;
    }

    std::vector<Extent> extents_;
    bool has_parent_;
    std::map<u64, std::vector<u32>> tables_;
    usize special_extent_{0};
    u32 special_sector_{0};
    u64 special_grain_start_{0};
    u64 grain_key_{~u64{0}};
    std::vector<u8> grain_;
};

/// Reads the header of a sparse extent file and its grain directory (from the footer of a stream-optimized file).
Result<Extent> open_sparse(RandomFile& f, usize index, SparseHeader* out_header) {
    std::array<u8, kSector> raw{};
    if (auto r = f.read(0, raw); !r.ok()) {
        return r.error();
    }
    if (std::memcmp(raw.data(), "KDMV", 4) != 0) {
        return fail(ErrorCode::parse, name_of(f.path()) + " is not a VMDK sparse extent");
    }
    SparseHeader h = parse_header(raw);
    if (h.gd == kGdAtEnd && f.size() >= 3 * kSector) {
        // The footer: a copy of the header with the place of the grain directory.
        std::array<u8, kSector> footer{};
        if (auto r = f.read(f.size() - 2 * kSector, footer); !r.ok() || std::memcmp(footer.data(), "KDMV", 4) != 0) {
            return fail(ErrorCode::parse, name_of(f.path()) + " has no VMDK footer");
        }
        const SparseHeader tail = parse_header(footer);
        h.gd = tail.gd;
        h.rgd = tail.rgd;
    }
    if ((h.flags & kFlagRedundant) != 0 && h.rgd != 0 && (h.gd == 0 || h.gd == kGdAtEnd)) {
        h.gd = h.rgd;
    }
    if (h.version == 0 || h.version > 3 || h.grain < 1 || h.grain > 65536 || (h.grain & (h.grain - 1)) != 0 ||
        h.gtes == 0 || h.gtes > 65536 || h.gd == 0 || h.gd == kGdAtEnd || h.capacity == 0) {
        return fail(ErrorCode::parse, name_of(f.path()) + " has a damaged VMDK header");
    }
    if (h.compression > 1) {
        return fail(ErrorCode::unsupported, name_of(f.path()) + " has a VMDK compression that Dub does not know");
    }
    Extent e;
    e.kind = ExtentKind::sparse;
    e.sectors = h.capacity;
    e.file = index;
    e.grain = h.grain;
    e.gtes = h.gtes;
    e.compressed = (h.flags & kFlagCompressed) != 0 || h.compression == 1;
    e.zero_grain = (h.flags & kFlagZeroGrain) != 0;
    const u64 tables = (h.capacity + h.grain * h.gtes - 1) / (h.grain * h.gtes);
    if (tables > (u64{1} << 26U) || h.gd * kSector + tables * 4 > f.size()) {
        return fail(ErrorCode::parse, name_of(f.path()) + " has a grain directory outside the file");
    }
    std::vector<u8> gd(static_cast<usize>(tables * 4));
    if (auto r = f.read(h.gd * kSector, gd); !r.ok()) {
        return r.error();
    }
    e.gd.resize(static_cast<usize>(tables));
    for (usize i = 0; i < e.gd.size(); ++i) {
        e.gd[i] = static_cast<u32>(get_le(&gd[i * 4], 4));
    }
    if (out_header != nullptr) {
        *out_header = h;
    }
    return e;
}

/// Gives the text of a sparse extent's embedded descriptor.
std::string embedded_descriptor(RandomFile& f, const SparseHeader& h) {
    if (h.descriptor == 0 || h.descriptor_size == 0 || h.descriptor_size > 2048) {
        return {};
    }
    std::vector<u8> text(static_cast<usize>(h.descriptor_size * kSector));
    if (!f.read_padded(h.descriptor * kSector, text).ok()) {
        return {};
    }
    return std::string(text.begin(), std::find(text.begin(), text.end(), u8{0}));
}

/// Gives a random content ID of 8 hex digits.
std::string content_id() {
    const auto id = random_uuid();
    static constexpr char kHex[] = "0123456789abcdef";
    std::string s;
    for (usize i = 0; i < 4; ++i) {
        s += kHex[id[i] >> 4U];
        s += kHex[id[i] & 15U];
    }
    return s;
}

/// Gives the text of a descriptor with one extent line.
std::string make_descriptor(const std::string& create_type, const std::string& extent, u64 sectors) {
    const u64 cylinders = std::min<u64>(sectors / (16 * 63), 16383);
    std::string d = "# Disk DescriptorFile\nversion=1\nCID=" + content_id() + "\nparentCID=ffffffff\ncreateType=\"" +
                    create_type + "\"\n\n# Extent description\n" + extent +
                    "\n\n# The Disk Data Base\n#DDB\n\nddb.virtualHWVersion = \"4\"\nddb.geometry.cylinders = \"" +
                    std::to_string(cylinders) +
                    "\"\nddb.geometry.heads = \"16\"\nddb.geometry.sectors = \"63\"\nddb.adapterType = \"ide\"\n";
    return d;
}

/// Makes a sparse extent header.
std::array<u8, kSector> make_header(u32 version, u32 flags, u64 capacity, u64 grain, u64 descriptor,
                                    u64 descriptor_size, u64 rgd, u64 gd, u64 overhead, u16 compression) {
    std::array<u8, kSector> h{};
    std::memcpy(h.data(), "KDMV", 4);
    put_le(&h[4], version, 4);
    put_le(&h[8], flags, 4);
    put_le(&h[12], capacity, 8);
    put_le(&h[20], grain, 8);
    put_le(&h[28], descriptor, 8);
    put_le(&h[36], descriptor_size, 8);
    put_le(&h[44], 512, 4);
    put_le(&h[48], rgd, 8);
    put_le(&h[56], gd, 8);
    put_le(&h[64], overhead, 8);
    h[73] = '\n';
    h[74] = ' ';
    h[75] = '\r';
    h[76] = '\n';
    put_le(&h[77], compression, 2);
    return h;
}

/// Pads a buffer with zeros to a multiple of 512.
void pad_sector(std::vector<u8>& bytes) {
    bytes.resize((bytes.size() + kSector - 1) / kSector * kSector, 0);
}

/// Writes a monolithic flat disk: the descriptor, and the data in "<name>-flat.vmdk".
Result<void> write_flat(const DiskWrite& w) {
    auto flat_path = w.file;
    flat_path.replace_filename(w.file.stem().string() + "-flat.vmdk");
    auto flat = OutputFile::create(flat_path);
    if (!flat.ok()) {
        return flat.error();
    }
    std::vector<u8> data(usize{1} << 20U);
    const u64 parts = (w.size + data.size() - 1) / data.size();
    for (u64 p = 0; p < parts; ++p) {
        if (is_cancelled(w.cancel)) {
            return cancelled();
        }
        const u64 n = std::min<u64>(data.size(), w.size - p * data.size());
        auto got = read_source_block(w, p * data.size(), std::span<u8>(data).first(static_cast<usize>(n)));
        if (!got.ok()) {
            return got.error();
        }
        if (auto r = flat.value()->append(std::span<const u8>(data).first(static_cast<usize>(n))); !r.ok()) {
            return r;
        }
        report(w.progress, p + 1, parts);
    }
    const u64 sectors = w.size / kSector;
    const std::string text =
        make_descriptor("monolithicFlat",
                        "RW " + std::to_string(sectors) + " FLAT \"" + flat_path.filename().string() + "\" 0", sectors);
    auto desc = OutputFile::create(w.file);
    if (!desc.ok()) {
        return desc.error();
    }
    if (auto r = desc.value()->append(std::span<const u8>(reinterpret_cast<const u8*>(text.data()), text.size()));
        !r.ok()) {
        return r;
    }
    if (auto r = flat.value()->commit(); !r.ok()) {
        return r;
    }
    return desc.value()->commit();
}

}  // namespace

/// A sparse extent with its embedded descriptor, or a descriptor file with its extents.
Result<std::unique_ptr<DiskSource>> open_vmdk(std::unique_ptr<RandomFile> f, int depth) {
    const std::string name = name_of(f->path());
    const std::filesystem::path path = f->path();
    std::vector<std::unique_ptr<RandomFile>> files;
    std::vector<Extent> extents;
    Descriptor d;
    std::array<u8, 4> magic{};
    if (auto r = f->read(0, magic); !r.ok()) {
        return r.error();
    }
    if (std::memcmp(magic.data(), "KDMV", 4) == 0) {
        SparseHeader h;
        auto e = open_sparse(*f, 0, &h);
        if (!e.ok()) {
            return e.error();
        }
        d = parse_descriptor(embedded_descriptor(*f, h));
        extents.push_back(std::move(e).value());
        files.push_back(std::move(f));
    } else {
        if (f->size() > 1024 * 1024) {
            return fail(ErrorCode::parse, name + " is not a VMDK descriptor");
        }
        std::string text(static_cast<usize>(f->size()), '\0');
        if (auto r = f->read(0, std::span<u8>(reinterpret_cast<u8*>(text.data()), text.size())); !r.ok()) {
            return r.error();
        }
        d = parse_descriptor(text);
        if (d.extents.empty()) {
            return fail(ErrorCode::parse, name + " has no VMDK extents");
        }
        files.push_back(std::move(f));  // File 0: the descriptor, which no extent reads.
        u64 start = 0;
        for (const auto& line : d.extents) {
            Extent e;
            if (line.type == "ZERO") {
                e.kind = ExtentKind::zero;
            } else if (line.type == "FLAT" || line.type == "VMFS" || line.type == "SPARSE") {
                auto opened = RandomFile::open(foreign_path(line.file, path));
                if (!opened.ok()) {
                    return fail(ErrorCode::not_found, "Cannot open the VMDK extent " + line.file + " of " + name);
                }
                files.push_back(std::move(opened).value());
                if (line.type == "SPARSE") {
                    auto sparse = open_sparse(*files.back(), files.size() - 1, nullptr);
                    if (!sparse.ok()) {
                        return sparse.error();
                    }
                    e = std::move(sparse).value();
                } else {
                    e.kind = ExtentKind::flat;
                    e.file = files.size() - 1;
                    e.offset = line.offset * kSector;
                }
            } else {
                return fail(ErrorCode::unsupported,
                            name + " has a VMDK extent of type " + line.type + ", which Dub does not read");
            }
            e.start = start;
            e.sectors = line.sectors;
            start += line.sectors;
            extents.push_back(std::move(e));
        }
    }
    u64 sectors = 0;
    for (const Extent& e : extents) {
        sectors = std::max(sectors, e.start + e.sectors);
    }
    VirtualDiskInfo info;
    info.format = VirtualDiskFormat::vmdk;
    info.size = sectors * kSector;
    const auto type = d.keys.find("createType");
    info.kind = type == d.keys.end() ? "monolithicSparse" : type->second;
    for (const Extent& e : extents) {
        if (e.kind == ExtentKind::sparse) {
            info.block_bytes = static_cast<u32>(e.grain * kSector);
        }
    }
    const auto parent_hint = d.keys.find("parentFileNameHint");
    const bool has_parent = parent_hint != d.keys.end() && !parent_hint->second.empty();
    auto source = std::make_unique<VmdkSource>(std::move(info), std::move(files), std::move(extents), has_parent);
    if (has_parent) {
        const auto hint = foreign_path(parent_hint->second, path);
        auto parent = open_parent({hint, path.parent_path() / hint.filename()}, path, depth);
        if (!parent.ok()) {
            return parent.error();
        }
        source->set_parent(std::move(parent).value());
    }
    return std::unique_ptr<DiskSource>(std::move(source));
}

/// A flat disk (fixed), a stream-optimized extent (compressed) or a monolithic sparse extent.
Result<void> write_vmdk(const DiskWrite& w) {
    const u64 grain = w.options.block_bytes == 0 ? 128 : w.options.block_bytes / kSector;
    if (grain < 8 || grain > 2048 || (grain & (grain - 1)) != 0 ||
        grain * kSector != (w.options.block_bytes == 0 ? 65536 : w.options.block_bytes)) {
        return fail(ErrorCode::invalid_argument, "The VMDK grain size must be a power of 2 from 4 KiB to 1 MiB");
    }
    if (w.options.fixed) {
        return write_flat(w);
    }
    const u64 capacity = w.size / kSector;
    const u64 grains = (capacity + grain - 1) / grain;
    const u64 tables = (grains + 511) / 512;
    const u64 gd_sectors = (tables * 4 + kSector - 1) / kSector;
    auto created = OutputFile::create(w.file);
    if (!created.ok()) {
        return created.error();
    }
    auto& out = *created.value();
    std::vector<u8> data(static_cast<usize>(grain * kSector));
    std::vector<u32> gt(static_cast<usize>(tables * 512), 0);
    if (w.options.compressed) {
        if (!have_zlib()) {
            return fail(ErrorCode::unsupported, "This build has no zlib for a stream-optimized VMDK");
        }
        // The header (the grain directory at the end), the embedded descriptor, then the grains with markers.
        std::string text = make_descriptor(
            "streamOptimized", "RW " + std::to_string(capacity) + " SPARSE \"" + w.file.filename().string() + "\"",
            capacity);
        std::vector<u8> desc(text.begin(), text.end());
        pad_sector(desc);
        const u64 desc_sectors = desc.size() / kSector;
        const u64 overhead = (1 + desc_sectors + grain - 1) / grain * grain;
        const u32 flags = kFlagNewline | kFlagCompressed | kFlagMarkers;
        const auto head = make_header(3, flags, capacity, grain, 1, desc_sectors, 0, kGdAtEnd, overhead, 1);
        if (auto r = out.append(head); !r.ok()) {
            return r;
        }
        if (auto r = out.append(desc); !r.ok()) {
            return r;
        }
        if (auto r = out.extend(overhead * kSector); !r.ok()) {
            return r;
        }
        for (u64 g = 0; g < grains; ++g) {
            if (is_cancelled(w.cancel)) {
                return cancelled();
            }
            auto got = read_source_block(w, g * grain * kSector, data);
            if (!got.ok()) {
                return got.error();
            }
            if (got.value()) {
                auto packed = deflate_block(data, DeflateWrap::zlib, 6);
                if (!packed.ok()) {
                    return packed.error();
                }
                std::vector<u8> marker(12);
                put_le(&marker[0], g * grain, 8);
                put_le(&marker[8], packed.value().size(), 4);
                marker.insert(marker.end(), packed.value().begin(), packed.value().end());
                pad_sector(marker);
                gt[static_cast<usize>(g)] = static_cast<u32>(out.size() / kSector);
                if (auto r = out.append(marker); !r.ok()) {
                    return r;
                }
            }
            report(w.progress, g + 1, grains);
        }
        const auto metadata_marker = [&](u64 value, u32 type) {
            std::vector<u8> m(kSector, 0);
            put_le(&m[0], value, 8);
            put_le(&m[12], type, 4);
            return out.append(m);
        };
        std::vector<u32> gd(static_cast<usize>(tables), 0);
        for (u64 t = 0; t < tables; ++t) {
            const auto first = gt.begin() + static_cast<std::ptrdiff_t>(t * 512);
            if (std::all_of(first, first + 512, [](u32 v) { return v == 0; })) {
                continue;
            }
            if (auto r = metadata_marker(4, 1); !r.ok()) {
                return r;
            }
            gd[static_cast<usize>(t)] = static_cast<u32>(out.size() / kSector);
            std::vector<u8> table(2048);
            for (usize i = 0; i < 512; ++i) {
                put_le(&table[i * 4], *(first + static_cast<std::ptrdiff_t>(i)), 4);
            }
            if (auto r = out.append(table); !r.ok()) {
                return r;
            }
        }
        if (auto r = metadata_marker(gd_sectors, 2); !r.ok()) {
            return r;
        }
        const u64 gd_at = out.size() / kSector;
        std::vector<u8> gd_bytes(static_cast<usize>(gd_sectors * kSector), 0);
        for (usize i = 0; i < gd.size(); ++i) {
            put_le(&gd_bytes[i * 4], gd[i], 4);
        }
        if (auto r = out.append(gd_bytes); !r.ok()) {
            return r;
        }
        if (auto r = metadata_marker(1, 3); !r.ok()) {
            return r;
        }
        const auto footer = make_header(3, flags, capacity, grain, 1, desc_sectors, 0, gd_at, overhead, 1);
        if (auto r = out.append(footer); !r.ok()) {
            return r;
        }
        if (auto r = metadata_marker(0, 0); !r.ok()) {
            return r;
        }
        return out.commit();
    }
    // A monolithic sparse extent: the header, the descriptor, the redundant grain directory and tables, the grain
    // directory and tables, then the grains.
    std::string text =
        make_descriptor("monolithicSparse",
                        "RW " + std::to_string(capacity) + " SPARSE \"" + w.file.filename().string() + "\"", capacity);
    std::vector<u8> desc(text.begin(), text.end());
    desc.resize(std::max<usize>(desc.size(), 20 * kSector));
    pad_sector(desc);
    const u64 desc_sectors = desc.size() / kSector;
    const u64 rgd = 1 + desc_sectors;
    const u64 rgt = rgd + gd_sectors;
    const u64 gd_at = rgt + tables * 4;
    const u64 gt_at = gd_at + gd_sectors;
    const u64 overhead = (gt_at + tables * 4 + grain - 1) / grain * grain;
    const u32 flags = kFlagNewline | kFlagRedundant;
    const auto head = make_header(1, flags, capacity, grain, 1, desc_sectors, rgd, gd_at, overhead, 0);
    if (auto r = out.append(head); !r.ok()) {
        return r;
    }
    if (auto r = out.append(desc); !r.ok()) {
        return r;
    }
    if (auto r = out.extend(overhead * kSector); !r.ok()) {
        return r;
    }
    for (u64 g = 0; g < grains; ++g) {
        if (is_cancelled(w.cancel)) {
            return cancelled();
        }
        auto got = read_source_block(w, g * grain * kSector, data);
        if (!got.ok()) {
            return got.error();
        }
        if (got.value()) {
            gt[static_cast<usize>(g)] = static_cast<u32>(out.size() / kSector);
            if (auto r = out.append(data); !r.ok()) {
                return r;
            }
        }
        report(w.progress, g + 1, grains);
    }
    for (const auto& [dir, tab] : {std::pair<u64, u64>{rgd, rgt}, std::pair<u64, u64>{gd_at, gt_at}}) {
        std::vector<u8> gd_bytes(static_cast<usize>(gd_sectors * kSector), 0);
        for (u64 t = 0; t < tables; ++t) {
            put_le(&gd_bytes[static_cast<usize>(t * 4)], tab + t * 4, 4);
        }
        if (auto r = out.write_at(dir * kSector, gd_bytes); !r.ok()) {
            return r;
        }
        std::vector<u8> tables_bytes(static_cast<usize>(tables * 2048), 0);
        for (usize i = 0; i < gt.size(); ++i) {
            put_le(&tables_bytes[i * 4], gt[i], 4);
        }
        if (auto r = out.write_at(tab * kSector, tables_bytes); !r.ok()) {
            return r;
        }
    }
    return out.commit();
}

}  // namespace dc::fs::detail
