// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// QCOW2 (version 2 and 3), from the QCOW2 image format specification of QEMU: a header in the first cluster, a
// two-level table (L1 and L2) of host cluster offsets, compressed cluster descriptors, extended L2 entries with
// subclusters, refcount tables and blocks, and a backing file. QCOW version 1 has a smaller header and no refcounts.
// All values are big-endian.

#include "codecs.hpp"
#include "vdisk_internal.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace dc::fs::detail {

namespace {

constexpr u64 kOffsetMask = 0x00FFFFFFFFFFFE00ULL;  // Bits 9 to 55.
constexpr u64 kCompressed = u64{1} << 62U;
constexpr u64 kCopied = u64{1} << 63U;
constexpr u64 kIncompatibleExtendedL2 = 16;
constexpr u64 kIncompatibleCompressionType = 8;
constexpr u64 kIncompatibleExternalData = 4;
constexpr u64 kIncompatibleKnown =
    1 | 2 | kIncompatibleExternalData | kIncompatibleCompressionType | kIncompatibleExtendedL2;

/// A QCOW or QCOW2 disk: the L1 table, a cache of L2 tables, and the last compressed cluster.
class QcowSource final : public DiskSource {
public:
    /// The layout of the tables.
    struct Layout {
        u32 version{2};           ///< 1, 2 or 3.
        u32 cluster_bits{16};     ///< The bits of the cluster size.
        u32 l2_bits{13};          ///< The bits of the entries of an L2 table.
        bool extended{false};     ///< Extended L2 entries (128 bits, 32 subclusters).
        u8 compression{0};        ///< 0: deflate, 1: zstd.
        std::vector<u64> l1;      ///< The L1 table.
        bool has_backing{false};  ///< A backing file gives the clusters that are not allocated.
    };

    /// Keeps the layout.
    QcowSource(VirtualDiskInfo info, std::vector<std::unique_ptr<RandomFile>> files, Layout layout)
        : DiskSource(std::move(info), std::move(files)), l_(std::move(layout)) {}

protected:
    /// The L1 entry, then the L2 entry of the cluster of the offset.
    Result<DiskRun> locate(u64 offset) override {
        const u64 cluster = u64{1} << l_.cluster_bits;
        const u64 index = offset >> l_.cluster_bits;
        const u64 in_cluster = offset & (cluster - 1);
        const u64 left = std::min<u64>(cluster - in_cluster, info_.size - offset);
        const RunKind absent = l_.has_backing ? RunKind::parent : RunKind::zero;
        const u64 l1_index = index >> l_.l2_bits;
        const u64 l2_index = index & ((u64{1} << l_.l2_bits) - 1);
        if (l1_index >= l_.l1.size()) {
            return DiskRun{absent, left, 0, 0};
        }
        const u64 l2_at =
            l_.version == 1 ? l_.l1[static_cast<usize>(l1_index)] : l_.l1[static_cast<usize>(l1_index)] & kOffsetMask;
        if (l2_at == 0) {
            return DiskRun{absent, left, 0, 0};
        }
        auto table = l2_table(l2_at);
        if (!table.ok()) {
            return table.error();
        }
        const usize width = l_.extended ? 2 : 1;
        const u64 entry = (*table.value())[static_cast<usize>(l2_index) * width];
        if (l_.version == 1) {
            if ((entry & (u64{1} << 63U)) != 0) {
                return fail(ErrorCode::unsupported, name_of(path()) + " has compressed QCOW 1 clusters");
            }
            return entry == 0 ? DiskRun{absent, left, 0, 0} : DiskRun{RunKind::data, left, 0, entry + in_cluster};
        }
        if ((entry & kCompressed) != 0) {
            special_entry_ = entry;
            special_start_ = offset - in_cluster;
            return DiskRun{RunKind::special, left, 0, 0};
        }
        const u64 host = entry & kOffsetMask;
        if (l_.extended) {
            // The subcluster of the offset: allocated, zeros, or not allocated; a run ends with the subcluster.
            const u64 bitmap = (*table.value())[static_cast<usize>(l2_index) * 2 + 1];
            const u64 sub = cluster / 32;
            const u64 s = in_cluster / sub;
            const u64 sub_left = std::min<u64>(sub - in_cluster % sub, left);
            if ((bitmap >> (32 + s)) & 1U) {
                return DiskRun{RunKind::zero, sub_left, 0, 0};
            }
            if ((bitmap >> s) & 1U) {
                return DiskRun{RunKind::data, sub_left, 0, host + in_cluster};
            }
            return DiskRun{absent, sub_left, 0, 0};
        }
        if (l_.version >= 3 && (entry & 1U) != 0) {
            return DiskRun{RunKind::zero, left, 0, 0};
        }
        if (host == 0) {
            return DiskRun{absent, left, 0, 0};
        }
        return DiskRun{RunKind::data, left, 0, host + in_cluster};
    }

    /// Expands the compressed cluster that locate() found.
    Result<void> read_special(u64 offset, std::span<u8> out) override {
        const u64 cluster = u64{1} << l_.cluster_bits;
        if (cached_entry_ != special_entry_) {
            if (l_.compression != 0) {
                return fail(ErrorCode::unsupported, name_of(path()) + " has zstd clusters, which Dub does not read");
            }
            const u32 x = 62 - (l_.cluster_bits - 8);
            const u64 host = special_entry_ & ((u64{1} << x) - 1);
            const u64 extra = (special_entry_ >> x) & ((u64{1} << (l_.cluster_bits - 8)) - 1);
            const u64 length = (extra + 1) * 512 - (host & 511);
            packed_.resize(static_cast<usize>(length));
            if (auto r = file(0).read_padded(host, packed_); !r.ok()) {
                return r;
            }
            cluster_.assign(static_cast<usize>(cluster), 0);
            auto n = inflate_block(packed_, cluster_, DeflateWrap::raw);
            if (!n.ok()) {
                cached_entry_ = 0;
                return n.error();
            }
            cached_entry_ = special_entry_;
        }
        std::memcpy(out.data(), cluster_.data() + (offset - special_start_), out.size());
        return {};
    }

private:
    /// Gives an L2 table from the cache, or reads it.
    Result<const std::vector<u64>*> l2_table(u64 at) {
        if (const auto it = tables_.find(at); it != tables_.end()) {
            return &it->second;
        }
        const usize entries = (usize{1} << l_.l2_bits) * (l_.extended ? 2 : 1);
        std::vector<u8> raw(entries * 8);
        if (auto r = file(0).read_padded(at, raw); !r.ok()) {
            return r.error();
        }
        std::vector<u64> table(entries);
        for (usize i = 0; i < entries; ++i) {
            table[i] = get_be(&raw[i * 8], 8);
        }
        if (tables_.size() > 1024) {
            tables_.clear();
        }
        return &tables_.emplace(at, std::move(table)).first->second;
    }

    Layout l_;
    std::map<u64, std::vector<u64>> tables_;
    u64 special_entry_{0};
    u64 special_start_{0};
    u64 cached_entry_{0};
    std::vector<u8> packed_;
    std::vector<u8> cluster_;
};

/// A raw file as the backing file of a QCOW2 disk.
class RawDiskSource final : public DiskSource {
public:
    using DiskSource::DiskSource;

protected:
    /// All bytes from the file.
    Result<DiskRun> locate(u64 offset) override { return DiskRun{RunKind::data, info_.size - offset, 0, offset}; }
};

}  // namespace

/// The header, the header extensions (the backing format), the L1 table and the backing file.
Result<std::unique_ptr<DiskSource>> open_qcow(std::unique_ptr<RandomFile> f, int depth) {
    const std::string name = name_of(f->path());
    std::array<u8, 112> h{};
    if (auto r = f->read_padded(0, h); !r.ok()) {
        return r.error();
    }
    QcowSource::Layout l;
    l.version = static_cast<u32>(get_be(&h[4], 4));
    VirtualDiskInfo info;
    info.format = l.version == 1 ? VirtualDiskFormat::qcow : VirtualDiskFormat::qcow2;
    u64 backing_at = 0;
    u64 backing_size = 0;
    u64 l1_at = 0;
    u64 l1_size = 0;
    u64 crypt = 0;
    u64 header_length = 72;
    if (l.version == 1) {
        backing_at = get_be(&h[8], 8);
        backing_size = get_be(&h[16], 4);
        info.size = get_be(&h[24], 8);
        l.cluster_bits = h[32];
        l.l2_bits = h[33];
        crypt = get_be(&h[36], 4);
        l1_at = get_be(&h[40], 8);
        const u64 shift = u64{l.cluster_bits} + l.l2_bits;
        l1_size = shift >= 64 ? 1 : (info.size + (u64{1} << shift) - 1) >> shift;
    } else if (l.version == 2 || l.version == 3) {
        backing_at = get_be(&h[8], 8);
        backing_size = get_be(&h[16], 4);
        l.cluster_bits = static_cast<u32>(get_be(&h[20], 4));
        info.size = get_be(&h[24], 8);
        crypt = get_be(&h[32], 4);
        l1_size = get_be(&h[36], 4);
        l1_at = get_be(&h[40], 8);
        if (l.version == 3) {
            const u64 incompatible = get_be(&h[72], 8);
            header_length = get_be(&h[100], 4);
            if ((incompatible & ~kIncompatibleKnown) != 0) {
                return fail(ErrorCode::unsupported, name + " has QCOW2 features that Dub does not know");
            }
            if ((incompatible & kIncompatibleExternalData) != 0) {
                return fail(ErrorCode::unsupported, name + " keeps its data in an external file");
            }
            l.extended = (incompatible & kIncompatibleExtendedL2) != 0;
            if (header_length > 104) {
                l.compression = h[104];
            }
        }
        l.l2_bits = l.cluster_bits - (l.extended ? 4 : 3);
    } else {
        return fail(ErrorCode::unsupported, name + " has a QCOW version that Dub does not know");
    }
    if (crypt != 0) {
        return fail(ErrorCode::unsupported, name + " is an encrypted QCOW disk");
    }
    if (l.cluster_bits < 9 || l.cluster_bits > 21 || l.l2_bits < 1 || l.l2_bits > 24 || l1_size > (u64{1} << 26U) ||
        l1_at + l1_size * 8 > f->size() || info.size > (u64{1} << 56U)) {
        return fail(ErrorCode::parse, name + " has a damaged QCOW header");
    }
    std::vector<u8> raw(static_cast<usize>(l1_size * 8));
    if (auto r = f->read(l1_at, raw); !r.ok()) {
        return r.error();
    }
    l.l1.resize(static_cast<usize>(l1_size));
    for (usize i = 0; i < l.l1.size(); ++i) {
        l.l1[i] = get_be(&raw[i * 8], 8);
    }
    // The header extensions: the format of the backing file.
    std::string backing_format;
    if (l.version >= 2) {
        u64 at = header_length;
        const u64 cluster = u64{1} << l.cluster_bits;
        while (at + 8 <= cluster && at + 8 <= f->size()) {
            std::array<u8, 8> e{};
            if (!f->read(at, e).ok()) {
                break;
            }
            const u64 type = get_be(&e[0], 4);
            const u64 length = get_be(&e[4], 4);
            if (type == 0 || length > cluster) {
                break;
            }
            if (type == 0xE2792ACAU && length < 64) {
                std::string text(static_cast<usize>(length), '\0');
                if (f->read(at + 8, std::span<u8>(reinterpret_cast<u8*>(text.data()), text.size())).ok()) {
                    backing_format = text;
                }
            }
            at += 8 + (length + 7) / 8 * 8;
        }
    }
    info.block_bytes = u32{1} << l.cluster_bits;
    info.kind = l.version == 1 ? "qcow" : (l.version == 2 ? "version 2" : "version 3");
    std::filesystem::path backing;
    if (backing_at != 0 && backing_size > 0 && backing_size < 4096) {
        std::string text(static_cast<usize>(backing_size), '\0');
        if (auto r = f->read(backing_at, std::span<u8>(reinterpret_cast<u8*>(text.data()), text.size())); !r.ok()) {
            return r.error();
        }
        backing = foreign_path(text, f->path());
        l.has_backing = true;
        info.kind += ", with a backing file";
    }
    const std::filesystem::path path = f->path();
    std::vector<std::unique_ptr<RandomFile>> files;
    files.push_back(std::move(f));
    auto source = std::make_unique<QcowSource>(std::move(info), std::move(files), std::move(l));
    if (!backing.empty()) {
        Result<std::unique_ptr<DiskSource>> parent = fail(ErrorCode::not_found, "");
        if (backing_format == "raw" ||
            (backing_format.empty() && detect_virtual_disk(backing) == VirtualDiskFormat::unknown)) {
            auto raw_file = RandomFile::open(backing);
            if (!raw_file.ok()) {
                return fail(ErrorCode::not_found, "Cannot open the backing file of " + name);
            }
            VirtualDiskInfo raw_info;
            raw_info.size = raw_file.value()->size();
            raw_info.kind = "raw";
            std::vector<std::unique_ptr<RandomFile>> raw_files;
            raw_files.push_back(std::move(raw_file).value());
            parent = std::unique_ptr<DiskSource>(std::make_unique<RawDiskSource>(raw_info, std::move(raw_files)));
        } else {
            parent = open_parent({backing}, path, depth);
        }
        if (!parent.ok()) {
            return parent.error();
        }
        source->set_parent(std::move(parent).value());
    }
    return std::unique_ptr<DiskSource>(std::move(source));
}

/// Version 3 with 16-bit refcounts. The clusters go in this order: the header, then for each cluster of data that is
/// not zeros, its L2 table (the first time) and its data; then the L1 table and the refcount structures. A compressed
/// disk packs the deflate data of the clusters one after the other, and gives a refcount to each host cluster for
/// each compressed cluster in it.
Result<void> write_qcow2(const DiskWrite& w) {
    const u32 cluster_bits = [&]() -> u32 {
        const u32 b = w.options.block_bytes == 0 ? 65536 : w.options.block_bytes;
        u32 bits = 0;
        while ((u32{1} << bits) < b) {
            ++bits;
        }
        return (u32{1} << bits) == b ? bits : 0;
    }();
    if (cluster_bits < 12 || cluster_bits > 21) {
        return fail(ErrorCode::invalid_argument, "The QCOW2 cluster size must be a power of 2 from 4 KiB to 2 MiB");
    }
    if (w.options.compressed && !have_zlib()) {
        return fail(ErrorCode::unsupported, "This build has no zlib for compressed QCOW2 clusters");
    }
    const u64 cluster = u64{1} << cluster_bits;
    const u64 l2_entries = cluster / 8;
    const u64 clusters = (w.size + cluster - 1) / cluster;
    const u64 l1_size = (clusters + l2_entries - 1) / l2_entries;
    auto created = OutputFile::create(w.file);
    if (!created.ok()) {
        return created.error();
    }
    auto& out = *created.value();
    if (auto r = out.extend(cluster); !r.ok()) {  // The header cluster.
        return r;
    }
    std::vector<u16> refcounts{1};  // The refcount of each host cluster.
    const auto add_ref = [&](u64 host_cluster) {
        if (refcounts.size() <= host_cluster) {
            refcounts.resize(static_cast<usize>(host_cluster + 1), 0);
        }
        ++refcounts[static_cast<usize>(host_cluster)];
    };
    const auto align = [&]() -> Result<void> { return out.extend((out.size() + cluster - 1) / cluster * cluster); };
    std::vector<u64> l1(static_cast<usize>(l1_size), 0);
    std::map<u64, std::vector<u64>> l2;  // L1 index to its L2 table.
    std::vector<u8> data(static_cast<usize>(cluster));
    const u32 x = 62 - (cluster_bits - 8);
    for (u64 c = 0; c < clusters; ++c) {
        if (is_cancelled(w.cancel)) {
            return cancelled();
        }
        auto got = read_source_block(w, c * cluster, data);
        if (!got.ok()) {
            return got.error();
        }
        if (got.value()) {
            const u64 li = c / l2_entries;
            if (l1[static_cast<usize>(li)] == 0) {
                if (auto r = align(); !r.ok()) {
                    return r;
                }
                const u64 at = out.size();
                if (auto r = out.extend(at + cluster); !r.ok()) {
                    return r;
                }
                add_ref(at / cluster);
                l1[static_cast<usize>(li)] = at | kCopied;
                l2[li].assign(static_cast<usize>(l2_entries), 0);
            }
            u64 entry = 0;
            std::vector<u8> packed;
            if (w.options.compressed) {
                auto p = deflate_block(data, DeflateWrap::raw, 6);
                if (!p.ok()) {
                    return p.error();
                }
                packed = std::move(p).value();
            }
            if (w.options.compressed && packed.size() < cluster - 512) {
                const u64 host = out.size();
                if (auto r = out.append(packed); !r.ok()) {
                    return r;
                }
                const u64 last = host + packed.size() - 1;
                const u64 extra = (last >> 9U) - (host >> 9U);
                entry = kCompressed | (extra << x) | host;
                for (u64 hc = host / cluster; hc <= last / cluster; ++hc) {
                    add_ref(hc);
                }
            } else {
                if (auto r = align(); !r.ok()) {
                    return r;
                }
                const u64 host = out.size();
                if (auto r = out.append(data); !r.ok()) {
                    return r;
                }
                add_ref(host / cluster);
                entry = host | kCopied;
            }
            l2[li][static_cast<usize>(c % l2_entries)] = entry;
        }
        report(w.progress, c + 1, clusters);
    }
    // The L2 tables at their clusters.
    for (const auto& [li, table] : l2) {
        std::vector<u8> raw(static_cast<usize>(cluster), 0);
        for (usize i = 0; i < table.size(); ++i) {
            put_be(&raw[i * 8], table[i], 8);
        }
        if (auto r = out.write_at(l1[static_cast<usize>(li)] & kOffsetMask, raw); !r.ok()) {
            return r;
        }
    }
    // The L1 table.
    if (auto r = align(); !r.ok()) {
        return r;
    }
    const u64 l1_at = out.size();
    const u64 l1_clusters = std::max<u64>(1, (l1_size * 8 + cluster - 1) / cluster);
    std::vector<u8> l1_raw(static_cast<usize>(l1_clusters * cluster), 0);
    for (usize i = 0; i < l1.size(); ++i) {
        put_be(&l1_raw[i * 8], l1[i], 8);
    }
    if (auto r = out.append(l1_raw); !r.ok()) {
        return r;
    }
    for (u64 i = 0; i < l1_clusters; ++i) {
        add_ref(l1_at / cluster + i);
    }
    // The refcount blocks and the refcount table, which also count their own clusters.
    const u64 per_block = cluster / 2;
    const u64 first_new = out.size() / cluster;
    u64 blocks = 1;
    u64 table_clusters = 1;
    while (true) {
        const u64 total = first_new + blocks + table_clusters;
        const u64 need_blocks = (total + per_block - 1) / per_block;
        const u64 need_table = std::max<u64>(1, (need_blocks * 8 + cluster - 1) / cluster);
        if (need_blocks <= blocks && need_table <= table_clusters) {
            break;
        }
        blocks = std::max(blocks, need_blocks);
        table_clusters = std::max(table_clusters, need_table);
    }
    const u64 table_at = first_new * cluster;
    const u64 blocks_at = table_at + table_clusters * cluster;
    for (u64 i = 0; i < table_clusters + blocks; ++i) {
        add_ref(first_new + i);
    }
    std::vector<u8> table(static_cast<usize>(table_clusters * cluster), 0);
    for (u64 b = 0; b < blocks; ++b) {
        put_be(&table[static_cast<usize>(b * 8)], blocks_at + b * cluster, 8);
    }
    std::vector<u8> refs(static_cast<usize>(blocks * cluster), 0);
    for (usize i = 0; i < refcounts.size(); ++i) {
        put_be(&refs[i * 2], refcounts[i], 2);
    }
    if (auto r = out.append(table); !r.ok()) {
        return r;
    }
    if (auto r = out.append(refs); !r.ok()) {
        return r;
    }
    // The header (104 bytes) and the end of the header extensions.
    std::vector<u8> h(112, 0);
    std::memcpy(h.data(), "QFI\xFB", 4);
    put_be(&h[4], 3, 4);
    put_be(&h[20], cluster_bits, 4);
    put_be(&h[24], w.size, 8);
    put_be(&h[36], l1_size, 4);
    put_be(&h[40], l1_at, 8);
    put_be(&h[48], table_at, 8);
    put_be(&h[56], table_clusters, 4);
    put_be(&h[96], 4, 4);
    put_be(&h[100], 104, 4);
    if (auto r = out.write_at(0, h); !r.ok()) {
        return r;
    }
    return out.commit();
}

}  // namespace dc::fs::detail
