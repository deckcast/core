// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The resize of an NTFS volume (volume_resize.hpp), from the public descriptions of the NTFS on-disk format (the
/// Linux-NTFS project documentation): the boot sector, the MFT records, the run lists, $Bitmap and $BadClus.

#include "le_bytes.hpp"
#include "ntfs_blocks.hpp"
#include "ntfs_records.hpp"
#include "volume_resize_internal.hpp"

#include <algorithm>
#include <cstring>
#include <optional>

namespace dc::fs::detail {
namespace {

/// The dirty flag of $Volume.
constexpr u16 kDirty = 0x0001;
/// The largest $MFT that the resize keeps in memory.
constexpr u64 kMaxMft = u64{1} << 30U;
/// The most clusters of a volume that Windows mounts.
constexpr u64 kMaxClusters = 0xFFFFFFFFULL;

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
        NtfsGeometry g;
        if (!read_ntfs_boot(boot_, drive_sector, bytes_, g)) {
            return false;
        }
        bps_ = g.bps;
        spc_ = g.spc;
        cluster_bytes_ = g.cluster_bytes;
        total_ = g.total;
        clusters_ = g.clusters;
        mft_.emplace(drive_, offset_, g);
        return true;
    }

    /// Reads $MFT, each record, the attributes with runs, $Bitmap and the flags of $Volume.
    Result<void> load() override {
        if (auto r = mft_->load(kMaxMft); !r.ok()) {
            return r.error();
        }
        for (u64 n = 0; n < mft_->count(); ++n) {
            if (!mft_->in_use(n)) {
                continue;
            }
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
        const Placed* mft = find_placed(NtfsMft::kRecordMft, NtfsMft::kData, {});
        const Placed* mirror = find_placed(NtfsMft::kRecordMirror, NtfsMft::kData, {});
        if (mft == nullptr || mirror == nullptr || mft->runs.empty() || mirror->runs.empty() || mft->runs[0].sparse ||
            mirror->runs[0].sparse) {
            return fail(ErrorCode::parse, "The NTFS volume has no runs for $MFT or $MFTMirr");
        }
        mft_->set_runs(mft->runs);
        report(0.85);
        if (auto r = mft_->write_records(mirror->runs, true); !r.ok()) {
            return r.error();
        }
        if (auto r = write_bitmap(); !r.ok()) {
            return r.error();
        }
        if (auto r = mft_->reset_log(); !r.ok()) {
            return r.error();
        }
        report(0.95);
        return write_boot(mft_->runs()[0].lcn, mirror->runs[0].lcn, new_bytes);
    }

    /// The clusters after apply().
    u64 cluster_count() const noexcept override { return clusters_; }

    /// Cluster 0 is at the start of the volume.
    u64 cluster_offset(u64 index) const noexcept override { return index * cluster_bytes_; }

private:
    /// Gives the bytes of record n in the MFT buffer.
    [[nodiscard]] std::span<u8> record(u64 n) { return mft_->record(n); }

    /// Adds each non-resident attribute of a record to the list.
    Result<void> add_attributes(u64 n) {
        auto r = record(n);
        usize at = le16(r.data() + 0x14);
        const usize used = std::min<usize>(le32(r.data() + 0x18), r.size());
        while (at + 16 <= used) {
            const u32 type = le32(r.data() + at);
            const u32 length = le32(r.data() + at + 4);
            if (type == NtfsMft::kEnd || length < 16 || at + length > used) {
                break;
            }
            if (r[at + 8] != 0) {
                auto runs = mft_->runs_of(r, at);
                if (!runs.ok()) {
                    return fail(ErrorCode::parse, "MFT record " + std::to_string(n) + ": " + runs.error().message);
                }
                placed_.push_back({n, type, NtfsMft::name_of(r, at), std::move(runs.value())});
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
        if (!mft_->in_use(NtfsMft::kRecordVolume)) {
            return fail(ErrorCode::parse, "The NTFS volume has no $Volume record");
        }
        auto v = record(NtfsMft::kRecordVolume);
        const usize at = NtfsMft::find(v, NtfsMft::kVolumeInformation, {});
        if (at != 0 && v[at + 8] == 0) {
            const usize value = le16(v.data() + at + 0x14);
            if ((le16(v.data() + at + value + 0x0A) & kDirty) != 0) {
                return fail(ErrorCode::unsupported, "The NTFS volume is dirty: check it with chkdsk first");
            }
        }
        const Placed* bad = find_placed(NtfsMft::kRecordBadClus, NtfsMft::kData, u"$Bad");
        if (bad != nullptr &&
            std::any_of(bad->runs.begin(), bad->runs.end(), [](const NtfsRun& r) { return !r.sparse; })) {
            return fail(ErrorCode::unsupported, "The NTFS volume has bad clusters");
        }
        return {};
    }

    /// Reads $Bitmap into the map of the used clusters.
    Result<void> load_bitmap() {
        const Placed* p = find_placed(NtfsMft::kRecordBitmap, NtfsMft::kData, {});
        if (p == nullptr) {
            return fail(ErrorCode::parse, "The NTFS volume has no non-resident $Bitmap");
        }
        std::vector<u8> bits(static_cast<usize>(((clusters_ + 7) / 8 + bps_ - 1) / bps_ * bps_));
        if (auto r = mft_->stream_io(p->runs, 0, bits, false); !r.ok()) {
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

    /// Writes the runs of a part of an attribute into its record.
    Result<void> put_runs(const Placed& p) { return mft_->put_runs(p.record, p.type, p.name, p.runs); }

    /// Sets the sizes of a part of a non-resident attribute.
    void put_sizes(const Placed& p, u64 allocated, u64 size) {
        mft_->put_sizes(p.record, p.type, p.name, p.runs, allocated, size);
    }

    /// Gives $Bitmap the clusters and the size of the new cluster count: more clusters at the end of its runs when it
    /// needs them.
    Result<void> size_bitmap() {
        Placed* p = find_placed(NtfsMft::kRecordBitmap, NtfsMft::kData, {});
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
        Placed* p = find_placed(NtfsMft::kRecordBadClus, NtfsMft::kData, u"$Bad");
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

    /// Writes the bits of the map to $Bitmap, and zeros after its size.
    Result<void> write_bitmap() {
        const Placed* p = find_placed(NtfsMft::kRecordBitmap, NtfsMft::kData, {});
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
        return mft_->stream_io(p->runs, 0, bits, true);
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
    std::optional<NtfsMft> mft_;
    std::vector<Placed> placed_;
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
