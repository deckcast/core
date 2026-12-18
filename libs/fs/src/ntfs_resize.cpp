// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The resize of an NTFS volume (volume_resize.hpp), from the public descriptions of the NTFS on-disk format (the
/// Linux-NTFS project documentation): the boot sector, the MFT records, the run lists, $Bitmap and $BadClus.

#include "le_bytes.hpp"
#include "ntfs_blocks.hpp"
#include "volume_resize_internal.hpp"

#include <algorithm>
#include <cstring>

namespace dc::fs::detail {
namespace {

/// The records of the system files that the resize changes.
constexpr u64 kRecordMft = 0;
constexpr u64 kRecordMirror = 1;
constexpr u64 kRecordLog = 2;
constexpr u64 kRecordVolume = 3;
constexpr u64 kRecordBitmap = 6;
constexpr u64 kRecordBadClus = 8;
/// The attribute types that the resize reads.
constexpr u32 kAttributeList = 0x20;
constexpr u32 kVolumeInformation = 0x70;
constexpr u32 kData = 0x80;
constexpr u32 kEnd = 0xFFFFFFFF;
/// The flag of a record in use, and the dirty flag of $Volume.
constexpr u16 kInUse = 0x0001;
constexpr u16 kDirty = 0x0001;
/// The largest $MFT that the resize keeps in memory.
constexpr u64 kMaxMft = u64{1} << 30U;
/// The most clusters of a volume that Windows mounts.
constexpr u64 kMaxClusters = 0xFFFFFFFFULL;

/// Gives the bytes of a record or an index block from the signed size byte of the boot sector.
u64 size_of_field(u8 raw, u64 cluster_bytes) noexcept {
    const auto v = static_cast<s8>(raw);
    if (v > 0) {
        return static_cast<u64>(v) * cluster_bytes;
    }
    const int shift = -static_cast<int>(v);
    return shift >= 9 && shift <= 16 ? u64{1} << static_cast<unsigned>(shift) : 0;
}

/// Tells if two run lists are the same.
bool same_runs(const std::vector<NtfsRun>& a, const std::vector<NtfsRun>& b) noexcept {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const NtfsRun& x, const NtfsRun& y) {
        return x.vcn == y.vcn && x.length == y.length && x.sparse == y.sparse && (x.sparse || x.lcn == y.lcn);
    });
}

/// One non-resident attribute in a record.
struct Placed {
    u64 record{0};              ///< The record number.
    u32 type{0};                ///< The attribute type.
    std::u16string name;        ///< The attribute name.
    std::vector<NtfsRun> runs;  ///< The runs of this part of the attribute.
};

/// The resize of one NTFS volume.
class NtfsResizer final : public ClusterResizer {
public:
    /// Keeps the boot sector.
    NtfsResizer(RawDrive& drive, u64 offset, u64 bytes, std::span<const u8> boot)
        : ClusterResizer(drive, offset, bytes), boot_(boot.begin(), boot.end()) {}

    /// Checks the name, the signature and the fields of the boot sector.
    [[nodiscard]] bool accepts(u32 drive_sector) {
        const u8* b = boot_.data();
        if (std::memcmp(b + 3, "NTFS    ", 8) != 0 || b[510] != 0x55 || b[511] != 0xAA) {
            return false;
        }
        bps_ = le16(b + 11);
        const u8 spc = b[13];
        spc_ = spc <= 0x80 ? spc : (u32{1} << static_cast<unsigned>(256 - spc));
        if (bps_ != drive_sector || spc_ == 0 || (spc_ & (spc_ - 1)) != 0) {
            return false;
        }
        cluster_bytes_ = u64{spc_} * bps_;
        total_ = le64(b + 0x28);
        clusters_ = total_ / spc_;
        record_bytes_ = size_of_field(b[0x40], cluster_bytes_);
        return clusters_ != 0 && total_ * bps_ <= bytes_ && record_bytes_ >= kNtfsStride && record_bytes_ <= 65536 &&
               le64(b + 0x30) < clusters_;
    }

    /// Reads $MFT, each record, the attributes with runs, $Bitmap and the flags of $Volume.
    Result<void> load() override {
        std::vector<u8> first(static_cast<usize>(record_bytes_));
        if (auto r = read_at(le64(boot_.data() + 0x30) * cluster_bytes_, first); !r.ok()) {
            return r.error();
        }
        if (auto r = apply_ntfs_fixups(first, "FILE"); !r.ok()) {
            return r.error();
        }
        if (find(first, kAttributeList, {}) != 0) {
            return fail(ErrorCode::unsupported, "The $MFT of this NTFS volume has an attribute list");
        }
        const usize data = find(first, kData, {});
        if (data == 0 || first[data + 8] == 0) {
            return fail(ErrorCode::parse, "The $MFT record has no non-resident data");
        }
        auto mft_runs = runs_of(first, data);
        if (!mft_runs.ok()) {
            return mft_runs.error();
        }
        mft_runs_ = std::move(mft_runs.value());
        const u64 mft_bytes = le64(first.data() + data + 0x30);
        if (mft_bytes > kMaxMft || mft_bytes < 16 * record_bytes_) {
            return fail(ErrorCode::unsupported, "The $MFT of this NTFS volume is too large or too small");
        }
        records_.resize(static_cast<usize>(mft_bytes / record_bytes_));
        mft_.assign(static_cast<usize>(records_.size() * record_bytes_), 0);
        if (auto r = stream_io(mft_runs_, 0, mft_, false); !r.ok()) {
            return r.error();
        }
        for (u64 n = 0; n < records_.size(); ++n) {
            auto rec = record(n);
            if (std::memcmp(rec.data(), "FILE", 4) != 0 || (le16(rec.data() + 0x16) & kInUse) == 0) {
                continue;
            }
            if (auto r = apply_ntfs_fixups(rec, "FILE"); !r.ok()) {
                return fail(ErrorCode::parse, "MFT record " + std::to_string(n) + ": " + r.error().message);
            }
            records_[static_cast<usize>(n)] = true;
            if (auto r = add_attributes(n); !r.ok()) {
                return r.error();
            }
        }
        if (auto r = check_volume(); !r.ok()) {
            return r.error();
        }
        return load_bitmap();
    }

    /// The used clusters and the 32-bit cluster count of Windows give the sizes. The last sector keeps the backup
    /// of the boot sector.
    ResizeLimits limits() const override {
        ResizeLimits l;
        l.file_system = "NTFS";
        l.bytes = std::min(bytes_, (total_ + 1) * bps_);
        l.cluster_bytes = static_cast<u32>(cluster_bytes_);
        const u64 used = used_.count_before(used_.size());
        l.used_bytes = used * cluster_bytes_;
        // The bitmap can need more clusters: one cluster of bitmap for each cluster_bytes * 8 clusters, and some
        // room for the runs that the move splits.
        const u64 need = used + 16 + (used / (cluster_bytes_ * 8));
        l.min_bytes = std::min(l.bytes, need * cluster_bytes_ + bps_);
        l.max_bytes = std::max(l.bytes, kMaxClusters * cluster_bytes_ + bps_);
        return l;
    }

protected:
    /// Moves the clusters after the new end, changes the runs, sizes $Bitmap and $Bad, writes the records, the
    /// bitmap, the mirror, the log and both boot sectors.
    Result<void> apply(u64 new_bytes) override {
        const u64 total = new_bytes / bps_ - 1;
        const u64 clusters = total / spc_;
        if (clusters < clusters_) {
            auto remap = plan_moves(clusters);
            if (!remap.ok()) {
                return remap.error();
            }
            if (auto r = copy_moves(remap.value(), 0.0, 0.8); !r.ok()) {
                return r.error();
            }
            for (auto& p : placed_) {
                auto moved = remapped(p.runs, remap.value());
                if (!same_runs(moved, p.runs)) {
                    p.runs = std::move(moved);
                    if (auto r = put_runs(p); !r.ok()) {
                        return r.error();
                    }
                }
            }
        }
        used_.resize(clusters);
        clusters_ = clusters;
        total_ = total;
        if (auto r = size_bitmap(); !r.ok()) {
            return r.error();
        }
        if (auto r = size_bad(); !r.ok()) {
            return r.error();
        }
        // The new places of $MFT and $MFTMirr come from their runs.
        const Placed* mft = find_placed(kRecordMft, kData, {});
        const Placed* mirror = find_placed(kRecordMirror, kData, {});
        if (mft == nullptr || mirror == nullptr || mft->runs.empty() || mirror->runs.empty() || mft->runs[0].sparse ||
            mirror->runs[0].sparse) {
            return fail(ErrorCode::parse, "The NTFS volume has no runs for $MFT or $MFTMirr");
        }
        mft_runs_ = mft->runs;
        report(0.85);
        if (auto r = write_records(mirror->runs); !r.ok()) {
            return r.error();
        }
        if (auto r = write_bitmap(); !r.ok()) {
            return r.error();
        }
        if (auto r = reset_log(); !r.ok()) {
            return r.error();
        }
        report(0.95);
        return write_boot(mft_runs_[0].lcn, mirror->runs[0].lcn, new_bytes);
    }

    /// The clusters after apply().
    u64 cluster_count() const noexcept override { return clusters_; }

    /// Cluster 0 is at the start of the volume.
    u64 cluster_offset(u64 index) const noexcept override { return index * cluster_bytes_; }

private:
    /// Gives the bytes of record n in the MFT buffer.
    [[nodiscard]] std::span<u8> record(u64 n) {
        return std::span<u8>(mft_).subspan(static_cast<usize>(n * record_bytes_), static_cast<usize>(record_bytes_));
    }

    /// Gives the offset of the first attribute of a type and name in a record (after the fixups), or 0.
    [[nodiscard]] static usize find(std::span<const u8> r, u32 type, std::u16string_view name) {
        usize at = le16(r.data() + 0x14);
        const usize used = std::min<usize>(le32(r.data() + 0x18), r.size());
        while (at + 16 <= used) {
            const u32 t = le32(r.data() + at);
            const u32 length = le32(r.data() + at + 4);
            if (t == kEnd || length < 16 || at + length > used) {
                break;
            }
            if (t == type && name_of(r, at) == name) {
                return at;
            }
            at += length;
        }
        return 0;
    }

    /// Gives the name of the attribute at an offset.
    [[nodiscard]] static std::u16string name_of(std::span<const u8> r, usize at) {
        const usize count = r[at + 9];
        const usize offset = le16(r.data() + at + 10);
        std::u16string out;
        for (usize i = 0; i < count && at + offset + 2 * i + 1 < r.size(); ++i) {
            out.push_back(static_cast<char16_t>(le16(r.data() + at + offset + 2 * i)));
        }
        return out;
    }

    /// Reads the runs of the non-resident attribute at an offset.
    [[nodiscard]] Result<std::vector<NtfsRun>> runs_of(std::span<const u8> r, usize at) const {
        const u32 length = le32(r.data() + at + 4);
        const usize runs = le16(r.data() + at + 0x20);
        if (runs >= length) {
            return fail(ErrorCode::parse, "An NTFS attribute has its runs outside it");
        }
        return decode_ntfs_runs(r.subspan(at + runs, length - runs), le64(r.data() + at + 0x10), clusters_,
                                static_cast<u32>(cluster_bytes_));
    }

    /// Adds each non-resident attribute of a record to the list.
    Result<void> add_attributes(u64 n) {
        auto r = record(n);
        usize at = le16(r.data() + 0x14);
        const usize used = std::min<usize>(le32(r.data() + 0x18), r.size());
        while (at + 16 <= used) {
            const u32 type = le32(r.data() + at);
            const u32 length = le32(r.data() + at + 4);
            if (type == kEnd || length < 16 || at + length > used) {
                break;
            }
            if (r[at + 8] != 0) {
                auto runs = runs_of(r, at);
                if (!runs.ok()) {
                    return fail(ErrorCode::parse, "MFT record " + std::to_string(n) + ": " + runs.error().message);
                }
                placed_.push_back({n, type, name_of(r, at), std::move(runs.value())});
            }
            at += length;
        }
        return {};
    }

    /// Gives the part of an attribute in a record, or nothing.
    [[nodiscard]] Placed* find_placed(u64 n, u32 type, std::u16string_view name) {
        for (auto& p : placed_) {
            if (p.record == n && p.type == type && p.name == name) {
                return &p;
            }
        }
        return nullptr;
    }

    /// Refuses a dirty volume and a $Bad stream with bad clusters.
    Result<void> check_volume() {
        if (!records_[kRecordVolume]) {
            return fail(ErrorCode::parse, "The NTFS volume has no $Volume record");
        }
        auto v = record(kRecordVolume);
        const usize at = find(v, kVolumeInformation, {});
        if (at != 0 && v[at + 8] == 0) {
            const usize value = le16(v.data() + at + 0x14);
            if ((le16(v.data() + at + value + 0x0A) & kDirty) != 0) {
                return fail(ErrorCode::unsupported, "The NTFS volume is dirty: check it with chkdsk first");
            }
        }
        const Placed* bad = find_placed(kRecordBadClus, kData, u"$Bad");
        if (bad != nullptr &&
            std::any_of(bad->runs.begin(), bad->runs.end(), [](const NtfsRun& r) { return !r.sparse; })) {
            return fail(ErrorCode::unsupported, "The NTFS volume has bad clusters");
        }
        return {};
    }

    /// Reads $Bitmap into the map of the used clusters.
    Result<void> load_bitmap() {
        const Placed* p = find_placed(kRecordBitmap, kData, {});
        if (p == nullptr) {
            return fail(ErrorCode::parse, "The NTFS volume has no non-resident $Bitmap");
        }
        std::vector<u8> bits(static_cast<usize>(((clusters_ + 7) / 8 + bps_ - 1) / bps_ * bps_));
        if (auto r = stream_io(p->runs, 0, bits, false); !r.ok()) {
            return r.error();
        }
        used_ = ClusterMap(clusters_);
        for (u64 c = 0; c < clusters_; ++c) {
            if (((bits[static_cast<usize>(c / 8)] >> (c % 8)) & 1U) != 0) {
                used_.set(c, true);
            }
        }
        return {};
    }

    /// Reads or writes bytes of a stream at a byte offset through its runs. The bytes must be inside the runs.
    Result<void> stream_io(const std::vector<NtfsRun>& runs, u64 at, std::span<u8> data, bool write) {
        usize done = 0;
        for (const auto& run : runs) {
            const u64 start = run.vcn * cluster_bytes_;
            const u64 end = start + run.length * cluster_bytes_;
            const u64 pos = at + done;
            if (done == data.size()) {
                break;
            }
            if (pos >= end || pos < start) {
                continue;
            }
            const u64 n = std::min<u64>(end - pos, data.size() - done);
            auto part = data.subspan(done, static_cast<usize>(n));
            if (run.sparse) {
                if (write) {
                    return fail(ErrorCode::parse, "An NTFS system stream has a sparse run");
                }
                std::fill(part.begin(), part.end(), u8{0});
            } else {
                const u64 disk = run.lcn * cluster_bytes_ + (pos - start);
                auto r = write ? write_at(disk, part) : read_at(disk, part);
                if (!r.ok()) {
                    return r.error();
                }
            }
            done += static_cast<usize>(n);
        }
        if (done != data.size()) {
            return fail(ErrorCode::parse, "An NTFS stream is shorter than its size");
        }
        return {};
    }

    /// Gives the runs of an attribute after a move: each run splits where its clusters went to other places, and
    /// pieces that follow each other on the volume join.
    [[nodiscard]] static std::vector<NtfsRun> remapped(const std::vector<NtfsRun>& runs, const ClusterRemap& remap) {
        std::vector<NtfsRun> out;
        for (const auto& run : runs) {
            if (run.sparse) {
                out.push_back(run);
                continue;
            }
            u64 vcn = run.vcn;
            for (const auto& piece : remap.pieces(run.lcn, run.length)) {
                if (!out.empty() && !out.back().sparse && out.back().vcn + out.back().length == vcn &&
                    out.back().lcn + out.back().length == piece.to) {
                    out.back().length += piece.count;
                } else {
                    out.push_back({vcn, piece.to, piece.count, false});
                }
                vcn += piece.count;
            }
        }
        return out;
    }

    /// Writes new runs into the attribute of a record: the attribute becomes longer or shorter, and the attributes
    /// after it move. It fails with invalid_argument when the record has no room.
    Result<void> put_runs(const Placed& p) {
        auto r = record(p.record);
        const usize at = find(r, p.type, p.name);
        if (at == 0 || r[at + 8] == 0) {
            return fail(ErrorCode::parse, "An NTFS attribute is not in its record");
        }
        std::vector<NtfsRunSpec> spec;
        spec.reserve(p.runs.size());
        for (const auto& run : p.runs) {
            spec.push_back({run.sparse ? std::nullopt : std::optional<u64>(run.lcn), run.length});
        }
        const auto list = encode_ntfs_runs(spec);
        const usize runs_at = le16(r.data() + at + 0x20);
        const usize old_length = le32(r.data() + at + 4);
        const usize new_length = (runs_at + list.size() + 7) / 8 * 8;
        const usize used = le32(r.data() + 0x18);
        const usize room = std::min<usize>(le32(r.data() + 0x1C), r.size());
        if (used - old_length + new_length > room) {
            return fail(ErrorCode::invalid_argument,
                        "MFT record " + std::to_string(p.record) + " has no room for the runs after the move");
        }
        std::vector<u8> tail(r.begin() + static_cast<std::ptrdiff_t>(at + old_length),
                             r.begin() + static_cast<std::ptrdiff_t>(used));
        std::fill(r.begin() + static_cast<std::ptrdiff_t>(at + runs_at), r.begin() + static_cast<std::ptrdiff_t>(used),
                  u8{0});
        std::copy(list.begin(), list.end(), r.begin() + static_cast<std::ptrdiff_t>(at + runs_at));
        std::copy(tail.begin(), tail.end(), r.begin() + static_cast<std::ptrdiff_t>(at + new_length));
        put_le32(r.data() + at + 4, static_cast<u32>(new_length));
        put_le32(r.data() + 0x18, static_cast<u32>(used - old_length + new_length));
        dirty_.push_back(p.record);
        return {};
    }

    /// Sets the sizes of a non-resident attribute: the last VCN, the allocated, data and initialized bytes.
    void put_sizes(const Placed& p, u64 allocated, u64 size) {
        auto r = record(p.record);
        const usize at = find(r, p.type, p.name);
        u64 last = 0;
        for (const auto& run : p.runs) {
            last = run.vcn + run.length;
        }
        put_le64(r.data() + at + 0x18, last == 0 ? 0 : last - 1);
        put_le64(r.data() + at + 0x28, allocated);
        put_le64(r.data() + at + 0x30, size);
        put_le64(r.data() + at + 0x38, size);
        dirty_.push_back(p.record);
    }

    /// Gives $Bitmap the clusters and the size of the new cluster count: more clusters at the end of its runs when it
    /// needs them.
    Result<void> size_bitmap() {
        Placed* p = find_placed(kRecordBitmap, kData, {});
        const u64 bytes = (clusters_ + 63) / 64 * 8;
        const u64 need = (bytes + cluster_bytes_ - 1) / cluster_bytes_;
        u64 have = 0;
        for (const auto& run : p->runs) {
            have += run.length;
        }
        while (have < need) {
            auto c = take_cluster(0, clusters_);
            if (!c.ok()) {
                return c.error();
            }
            NtfsRun& last = p->runs.back();
            if (!last.sparse && last.lcn + last.length == c.value()) {
                ++last.length;
            } else {
                p->runs.push_back({last.vcn + last.length, c.value(), 1, false});
            }
            ++have;
        }
        if (auto r = put_runs(*p); !r.ok()) {
            return r.error();
        }
        put_sizes(*p, have * cluster_bytes_, bytes);
        return {};
    }

    /// Gives the $Bad stream of $BadClus one sparse run of the new cluster count.
    Result<void> size_bad() {
        Placed* p = find_placed(kRecordBadClus, kData, u"$Bad");
        if (p == nullptr) {
            return {};
        }
        p->runs = {NtfsRun{0, 0, clusters_, true}};
        if (auto r = put_runs(*p); !r.ok()) {
            return r.error();
        }
        put_sizes(*p, clusters_ * cluster_bytes_, clusters_ * cluster_bytes_);
        return {};
    }

    /// Writes each changed record with a new update sequence number to $MFT, and the first records to $MFTMirr.
    Result<void> write_records(const std::vector<NtfsRun>& mirror) {
        std::sort(dirty_.begin(), dirty_.end());
        dirty_.erase(std::unique(dirty_.begin(), dirty_.end()), dirty_.end());
        std::vector<u8> out(static_cast<usize>(record_bytes_));
        for (const u64 n : dirty_) {
            auto r = record(n);
            std::copy(r.begin(), r.end(), out.begin());
            const usize usa = le16(out.data() + 4);
            u16 usn = static_cast<u16>(le16(out.data() + usa) + 1);
            usn = usn == 0 || usn == 0xFFFF ? 1 : usn;
            protect_ntfs_block(out, usa, usn);
            put_le16(r.data() + usa, usn);
            if (auto w = stream_io(mft_runs_, n * record_bytes_, out, true); !w.ok()) {
                return w.error();
            }
        }
        // $MFTMirr holds the first records as they are in $MFT.
        u64 mirror_clusters = 0;
        for (const auto& run : mirror) {
            mirror_clusters += run.length;
        }
        const u64 count = std::min<u64>(mirror_clusters * cluster_bytes_ / record_bytes_, records_.size());
        std::vector<u8> copy(static_cast<usize>(count * record_bytes_));
        if (auto r = stream_io(mft_runs_, 0, copy, false); !r.ok()) {
            return r.error();
        }
        return stream_io(mirror, 0, copy, true);
    }

    /// Writes the bits of the map to $Bitmap, and zeros after its size.
    Result<void> write_bitmap() {
        const Placed* p = find_placed(kRecordBitmap, kData, {});
        u64 have = 0;
        for (const auto& run : p->runs) {
            have += run.length;
        }
        std::vector<u8> bits(static_cast<usize>(have * cluster_bytes_), 0);
        for (u64 c = 0; c < clusters_; ++c) {
            if (used_.used(c)) {
                bits[static_cast<usize>(c / 8)] |= static_cast<u8>(1U << (c % 8));
            }
        }
        // The bits after the last cluster, up to the size of $Bitmap, are set, as mkntfs and Windows set them.
        for (u64 c = clusters_; c < (clusters_ + 63) / 64 * 64; ++c) {
            bits[static_cast<usize>(c / 8)] |= static_cast<u8>(1U << (c % 8));
        }
        return stream_io(p->runs, 0, bits, true);
    }

    /// Fills $LogFile with FFh, as ntfsresize and ntfsfix do: Windows makes a new log at the next mount.
    Result<void> reset_log() {
        const Placed* p = find_placed(kRecordLog, kData, {});
        if (p == nullptr) {
            return {};
        }
        std::vector<u8> ff(static_cast<usize>(std::min<u64>(u64{1} << 20U, 256 * cluster_bytes_)), 0xFF);
        for (const auto& run : p->runs) {
            if (run.sparse) {
                continue;
            }
            const u64 bytes = run.length * cluster_bytes_;
            for (u64 at = 0; at < bytes; at += ff.size()) {
                const u64 n = std::min<u64>(ff.size(), bytes - at);
                if (auto w =
                        write_at(run.lcn * cluster_bytes_ + at, std::span<const u8>(ff).first(static_cast<usize>(n)));
                    !w.ok()) {
                    return w.error();
                }
            }
        }
        return {};
    }

    /// Writes the sectors and the places of $MFT and $MFTMirr to the boot sector, and the backup to the last sector.
    Result<void> write_boot(u64 mft_lcn, u64 mirror_lcn, u64 new_bytes) {
        std::vector<u8> sector(bps_, 0);
        if (auto r = read_at(0, sector); !r.ok()) {
            return r.error();
        }
        put_le64(sector.data() + 0x28, total_);
        put_le64(sector.data() + 0x30, mft_lcn);
        put_le64(sector.data() + 0x38, mirror_lcn);
        if (auto w = write_at(new_bytes - bps_, sector); !w.ok()) {
            return w.error();
        }
        return write_at(0, sector);
    }

    std::vector<u8> boot_;
    u32 bps_{0};
    u32 spc_{0};
    u64 total_{0};
    u64 clusters_{0};
    u64 record_bytes_{0};
    std::vector<NtfsRun> mft_runs_;
    std::vector<u8> mft_;
    std::vector<bool> records_;
    std::vector<Placed> placed_;
    std::vector<u64> dirty_;
};

}  // namespace

/// Makes the resizer when the boot sector is an NTFS boot sector with sane fields.
std::unique_ptr<ClusterResizer> make_ntfs_resizer(RawDrive& drive, u64 offset, u64 bytes, std::span<const u8> boot) {
    auto r = std::make_unique<NtfsResizer>(drive, offset, bytes, boot);
    if (!r->accepts(drive.sector_size())) {
        return nullptr;
    }
    return r;
}

}  // namespace dc::fs::detail
