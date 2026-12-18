// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The grow of an XFS volume, as xfs_growfs does it on a mounted volume: the last allocation group (AG) becomes
/// full size, and new AGs follow it. XFS cannot become smaller. The layout of the new AG headers follows
/// xfs_ag_init_headers() of libxfs.

#include "le_bytes.hpp"
#include "volume_resize_internal.hpp"

#include <deckcast/base/hash.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>

namespace dc::fs::detail {
namespace {

using detail::be16;
using detail::be32;
using detail::be64;
using detail::put_be16;
using detail::put_be32;
using detail::put_be64;
using detail::put_le32;

/// The offsets of the fields of the superblock (struct xfs_dsb, big-endian).
namespace sb {
constexpr usize magic = 0;
constexpr usize blocksize = 4;
constexpr usize dblocks = 8;
constexpr usize uuid = 32;
constexpr usize logstart = 48;
constexpr usize agblocks = 84;
constexpr usize agcount = 88;
constexpr usize logblocks = 96;
constexpr usize versionnum = 100;
constexpr usize sectsize = 102;
constexpr usize agblklog = 124;
constexpr usize inprogress = 126;
constexpr usize fdblocks = 144;
constexpr usize ro_compat = 212;
constexpr usize incompat = 216;
constexpr usize log_incompat = 220;
constexpr usize crc = 224;
constexpr usize meta_uuid = 248;
}  // namespace sb

/// The offsets of the fields of the AG free space header (struct xfs_agf).
namespace agf {
constexpr usize length = 12;
constexpr usize bno_root = 16;
constexpr usize cnt_root = 20;
constexpr usize rmap_root = 24;
constexpr usize bno_level = 28;
constexpr usize cnt_level = 32;
constexpr usize rmap_level = 36;
constexpr usize flfirst = 40;
constexpr usize freeblks = 52;
constexpr usize longest = 56;
constexpr usize uuid = 64;
constexpr usize rmap_blocks = 80;
constexpr usize refcount_blocks = 84;
constexpr usize refcount_root = 88;
constexpr usize refcount_level = 92;
constexpr usize crc = 216;
}  // namespace agf

/// The offsets of the fields of the AG inode header (struct xfs_agi).
namespace agi {
constexpr usize length = 12;
constexpr usize root = 20;
constexpr usize level = 24;
constexpr usize newino = 32;
constexpr usize dirino = 36;
constexpr usize unlinked = 40;
constexpr usize uuid = 296;
constexpr usize crc = 312;
constexpr usize free_root = 328;
constexpr usize free_level = 332;
constexpr usize iblocks = 336;
constexpr usize fblocks = 340;
}  // namespace agi

constexpr u32 kSbMagic = 0x58465342;    ///< "XFSB"
constexpr u32 kAgfMagic = 0x58414746;   ///< "XAGF"
constexpr u32 kAgiMagic = 0x58414749;   ///< "XAGI"
constexpr u32 kAgflMagic = 0x5841464C;  ///< "XAFL"
constexpr u32 kNull = 0xFFFFFFFF;       ///< NULLAGBLOCK and NULLAGINO.
/// The smallest new last AG that xfs_growfs makes: a smaller rest of the new size stays unused.
constexpr u64 kMinAgBlocks = 64;
/// The largest AG count (NULLAGNUMBER - 1).
constexpr u64 kMaxAgCount = 0xFFFFFFFE;

/// The incompat features that a grow does not change: FTYPE, SPINODES, META_UUID, BIGTIME, NREXT64, EXCHRANGE and
/// PARENT. NEEDSREPAIR, METADIR and ZONED stop the grow.
constexpr u32 kKnownIncompat = 0x01 | 0x02 | 0x04 | 0x08 | 0x20 | 0x40 | 0x80;
constexpr u32 kIncompatMetaUuid = 0x04;  ///< The metadata has sb_meta_uuid, not sb_uuid.
constexpr u32 kRoFinobt = 0x01;          ///< Free inode B+tree.
constexpr u32 kRoRmapbt = 0x02;          ///< Reverse map B+tree.
constexpr u32 kRoReflink = 0x04;         ///< Reference count B+tree.
constexpr u32 kRoInobtcnt = 0x08;        ///< The AGI counts the blocks of the inode B+trees.

/// The log record header (struct xlog_rec_header) and the unmount record.
constexpr u32 kLogMagic = 0xFEEDBABE;
constexpr usize kLogBb = 512;         ///< The log counts in basic blocks of 512 bytes.
constexpr u32 kLogCycleSize = 32768;  ///< The data bytes that one header block covers (XLOG_HEADER_CYCLE_SIZE).
constexpr u8 kUnmountTrans = 0x20;    ///< XLOG_UNMOUNT_TRANS in the flags of an operation header.
constexpr u64 kLogSearchBbs = 4096;   ///< How far back from the head the search for the last record goes.

/// The magic numbers of the short-form B+tree blocks of an AG, without and with CRC.
struct TreeMagic {
    u32 v4;  ///< Version 4 (no CRC).
    u32 v5;  ///< Version 5 (CRC).
};
constexpr TreeMagic kBnoMagic{0x41425442, 0x41423342};   ///< "ABTB", "AB3B"
constexpr TreeMagic kCntMagic{0x41425443, 0x41423343};   ///< "ABTC", "AB3C"
constexpr TreeMagic kInoMagic{0x49414254, 0x49414233};   ///< "IABT", "IAB3"
constexpr TreeMagic kFinoMagic{0x46494254, 0x46494233};  ///< "FIBT", "FIB3"
constexpr u32 kRmapMagic = 0x524D4233;                   ///< "RMB3"
constexpr u32 kRefcMagic = 0x52334643;                   ///< "R3FC"

/// The owners of the static metadata in the reverse map (XFS_RMAP_OWN_*).
constexpr u64 kOwnFs = ~u64{0} - 2;
constexpr u64 kOwnAg = ~u64{0} - 4;
constexpr u64 kOwnInobt = ~u64{0} - 5;
constexpr u64 kOwnRefc = ~u64{0} - 7;

/// A free extent of an AG: the first block and the block count.
struct FreeExtent {
    u32 start{0};  ///< The first AG block.
    u32 count{0};  ///< The blocks.
};

/// Writes the XFS CRC of a buffer: CRC-32C of the buffer with the field at zero, stored little-endian.
void seal(std::span<u8> buffer, usize at) {
    put_le32(&buffer[at], 0);
    Crc32c c;
    c.update(buffer);
    put_le32(&buffer[at], c.value());
}

/// Tells if the XFS CRC of a buffer is correct.
bool sealed(std::span<const u8> buffer, usize at) {
    std::vector<u8> copy(buffer.begin(), buffer.end());
    const u32 stored = detail::le32(&copy[at]);
    seal(copy, at);
    return detail::le32(&copy[at]) == stored;
}

/// An XFS volume (version 4 or 5) with an internal log. The grow follows xfs_growfs: the AG headers and the free
/// space B+trees change, nothing moves. Only a clean volume (the last log record is an unmount record) can grow,
/// because a log replay would write the old geometry back.
class XfsResizer final : public ClusterResizer {
public:
    /// Keeps the drive and the place of the volume.
    XfsResizer(RawDrive& drive, u64 offset, u64 bytes) noexcept : ClusterResizer(drive, offset, bytes) {}

    /// Reads the superblock, the headers of the last AG and the log.
    Result<void> load() override {
        const u32 drive_sector = drive_.sector_size();
        std::vector<u8> first(std::max<usize>(drive_sector, 512));
        if (auto r = read_at(0, first); !r.ok()) {
            return r.error();
        }
        const u32 version = be16(&first[sb::versionnum]) & 0xFU;
        sect_ = be16(&first[sb::sectsize]);
        bs_ = be32(&first[sb::blocksize]);
        if (be32(&first[sb::magic]) != kSbMagic || (version != 4 && version != 5) || sect_ < 512 || bs_ < sect_ ||
            (bs_ & (bs_ - 1)) != 0 || (sect_ & (sect_ - 1)) != 0 || bs_ > 65536) {
            return fail(ErrorCode::parse, "The XFS superblock is not valid");
        }
        if (bs_ % drive_sector != 0) {
            return fail(ErrorCode::unsupported, "The XFS block is smaller than a sector of the drive");
        }
        crc_ = version == 5;
        if (auto r = read_head(0, head_); !r.ok()) {
            return r.error();
        }
        super_.assign(head_.begin(), head_.begin() + static_cast<std::ptrdiff_t>(sect_));
        if (crc_ && !sealed(super_, sb::crc)) {
            return fail(ErrorCode::parse, "The CRC of the XFS superblock is not correct");
        }
        blocks_ = be64(&super_[sb::dblocks]);
        agblocks_ = be32(&super_[sb::agblocks]);
        agcount_ = be32(&super_[sb::agcount]);
        agblklog_ = super_[sb::agblklog];
        free_ = be64(&super_[sb::fdblocks]);
        if (agblocks_ < kMinAgBlocks || agcount_ == 0 || agblklog_ > 31 || (u64{1} << agblklog_) < agblocks_ ||
            blocks_ <= u64{agcount_ - 1} * agblocks_ || blocks_ > u64{agcount_} * agblocks_ ||
            blocks_ > (bytes_ / bs_)) {
            return fail(ErrorCode::parse, "The XFS geometry is not valid or the volume is too small");
        }
        if (super_[sb::inprogress] != 0) {
            return fail(ErrorCode::unsupported, "The XFS volume was not completely made (sb_inprogress)");
        }
        if (crc_) {
            const u32 incompat = be32(&super_[sb::incompat]);
            const u32 ro = be32(&super_[sb::ro_compat]);
            if ((incompat & ~kKnownIncompat) != 0 || (ro & ~(kRoFinobt | kRoRmapbt | kRoReflink | kRoInobtcnt)) != 0) {
                return fail(ErrorCode::unsupported, "The XFS volume has features that Dub cannot grow");
            }
            if (be32(&super_[sb::log_incompat]) != 0) {
                return fail(ErrorCode::unsupported, "The XFS log is not clean: mount and unmount the volume first");
            }
            finobt_ = (ro & kRoFinobt) != 0;
            rmap_ = (ro & kRoRmapbt) != 0;
            reflink_ = (ro & kRoReflink) != 0;
            inobtcnt_ = (ro & kRoInobtcnt) != 0;
            std::memcpy(meta_uuid_.data(), &super_[(incompat & kIncompatMetaUuid) != 0 ? sb::meta_uuid : sb::uuid], 16);
        }
        if (be64(&super_[sb::logstart]) == 0) {
            return fail(ErrorCode::unsupported, "The XFS volume has an external log");
        }
        cluster_bytes_ = bs_;
        if (auto r = check_log(); !r.ok()) {
            return r;
        }
        return load_last_ag();
    }

    /// Gives the current size as the smallest size (XFS cannot shrink) and the AG limit as the largest. A short last
    /// AG with free space B+trees of more than one block cannot grow (Dub changes only one-block trees): then the
    /// largest size is the current size.
    [[nodiscard]] ResizeLimits limits() const override {
        ResizeLimits l;
        l.file_system = "XFS";
        l.bytes = blocks_ * bs_;
        l.cluster_bytes = bs_;
        l.used_bytes = (blocks_ - std::min(blocks_, free_)) * bs_;
        l.min_bytes = l.bytes;
        const u64 most = std::min<u64>(kMaxAgCount * agblocks_, (u64{1} << 62U) / bs_);
        l.max_bytes = last_len_ < agblocks_ && !can_extend_ ? l.bytes : most * bs_;
        return l;
    }

protected:
    /// Fills the last AG, adds the new AGs and writes the superblock to each AG.
    Result<void> apply(u64 new_bytes) override {
        u64 nb = new_bytes / bs_;
        u64 nag = (nb + agblocks_ - 1) / agblocks_;
        if (nag > agcount_ && nb % agblocks_ != 0 && nb % agblocks_ < kMinAgBlocks) {
            --nag;
            nb = nag * agblocks_;
        }
        if (nb <= blocks_) {
            return {};
        }
        const u32 last = agcount_ - 1;
        const u64 last_new = nag > agcount_ ? agblocks_ : nb - u64{last} * agblocks_;
        u64 added_free = last_new - last_len_;
        for (u64 ag = agcount_; ag < nag; ++ag) {
            added_free += (ag + 1 == nag ? nb - ag * agblocks_ : agblocks_) - prealloc();
        }
        put_be64(&super_[sb::dblocks], nb);
        put_be32(&super_[sb::agcount], static_cast<u32>(nag));
        put_be64(&super_[sb::fdblocks], free_ + added_free);
        if (crc_) {
            seal(super_, sb::crc);
        }
        // The new AGs are after the old end: nothing points to them before the superblock changes.
        for (u64 ag = agcount_; ag < nag; ++ag) {
            if (auto r = check_cancel(); !r.ok()) {
                return r;
            }
            const u64 len = ag + 1 == nag ? nb - ag * agblocks_ : agblocks_;
            const auto headers = new_ag(static_cast<u32>(ag), static_cast<u32>(len));
            if (auto r = write_at(ag * agblocks_ * bs_, headers); !r.ok()) {
                return r;
            }
            report(0.8 * static_cast<f64>(ag - agcount_ + 1) / static_cast<f64>(nag - agcount_));
        }
        if (last_new > last_len_) {
            if (auto r = extend_last(static_cast<u32>(last_new)); !r.ok()) {
                return r;
            }
        }
        // The primary superblock is the commit, then the copies in the other AGs.
        for (u64 ag = 0; ag < agcount_; ++ag) {
            std::vector<u8> block;
            if (auto r = read_head(ag, block); !r.ok()) {
                return r;
            }
            std::copy(super_.begin(), super_.end(), block.begin());
            if (auto r = write_at(ag * agblocks_ * bs_, block); !r.ok()) {
                return r;
            }
        }
        blocks_ = nb;
        free_ += added_free;
        agcount_ = static_cast<u32>(nag);
        last_len_ = static_cast<u32>(nb - u64{agcount_ - 1} * agblocks_);
        return {};
    }

    /// Gives the blocks of the volume.
    [[nodiscard]] u64 cluster_count() const noexcept override { return blocks_; }
    /// Gives the free blocks of the superblock.
    [[nodiscard]] u64 free_clusters() const noexcept override { return std::min(free_, blocks_); }
    /// Gives the byte offset of a block.
    [[nodiscard]] u64 cluster_offset(u64 index) const noexcept override { return index * bs_; }

private:
    /// Gives the AG block of the AGFL (the block of the fourth sector).
    [[nodiscard]] u32 agfl_block() const noexcept { return 3 * sect_ / bs_; }
    /// Gives the AG block of the root of the free space B+tree by block number.
    [[nodiscard]] u32 bno_block() const noexcept { return agfl_block() + 1; }
    /// Gives the AG block of the root of the free space B+tree by size.
    [[nodiscard]] u32 cnt_block() const noexcept { return bno_block() + 1; }
    /// Gives the AG block of the root of the inode B+tree.
    [[nodiscard]] u32 ino_block() const noexcept { return cnt_block() + 1; }
    /// Gives the AG block of the root of the free inode B+tree.
    [[nodiscard]] u32 fino_block() const noexcept { return ino_block() + 1; }
    /// Gives the AG block of the root of the reverse map B+tree.
    [[nodiscard]] u32 rmap_block() const noexcept { return (finobt_ ? fino_block() : ino_block()) + 1; }
    /// Gives the AG block of the root of the reference count B+tree.
    [[nodiscard]] u32 refc_block() const noexcept { return rmap_ ? rmap_block() + 1 : rmap_block(); }
    /// Gives the first AG block after the roots of the B+trees (xfs_prealloc_blocks).
    [[nodiscard]] u32 prealloc() const noexcept {
        if (reflink_) {
            return refc_block() + 1;
        }
        if (rmap_) {
            return rmap_block() + 1;
        }
        return (finobt_ ? fino_block() : ino_block()) + 1;
    }
    /// Gives the bytes of the header of a short-form B+tree block.
    [[nodiscard]] usize tree_header() const noexcept { return crc_ ? 56 : 16; }
    /// Gives the byte offset (from the volume start) of an AG block.
    [[nodiscard]] u64 at(u64 ag, u64 block) const noexcept { return (ag * agblocks_ + block) * bs_; }

    /// Reads the whole blocks of an AG that hold its four header sectors.
    Result<void> read_head(u64 ag, std::vector<u8>& out) {
        out.assign(usize{agfl_block() + 1} * bs_, 0);
        return read_at(at(ag, 0), out);
    }

    /// Reads the AGF, the AGI and the free space roots of the last AG, and checks if the grow can add a free extent
    /// to them.
    Result<void> load_last_ag() {
        const u32 last = agcount_ - 1;
        if (auto r = read_head(last, last_head_); !r.ok()) {
            return r;
        }
        const u8* f = &last_head_[sect_];
        const u8* i = &last_head_[2 * usize{sect_}];
        if (be32(f) != kAgfMagic || be32(i) != kAgiMagic || be32(f + 8) != last || be32(i + 8) != last) {
            return fail(ErrorCode::parse, "The headers of the last XFS allocation group are not valid");
        }
        last_len_ = be32(f + agf::length);
        if (u64{last} * agblocks_ + last_len_ != blocks_ || be32(i + agi::length) != last_len_) {
            return fail(ErrorCode::parse, "The size of the last XFS allocation group is not correct");
        }
        can_extend_ = false;
        if (be32(f + agf::bno_level) != 1 || be32(f + agf::cnt_level) != 1) {
            return {};
        }
        bno_.assign(bs_, 0);
        cnt_.assign(bs_, 0);
        if (auto r = read_at(at(last, be32(f + agf::bno_root)), bno_); !r.ok()) {
            return r;
        }
        if (auto r = read_at(at(last, be32(f + agf::cnt_root)), cnt_); !r.ok()) {
            return r;
        }
        const auto leaf = [&](const std::vector<u8>& b, const TreeMagic& m) {
            return be32(b.data()) == (crc_ ? m.v5 : m.v4) && be16(&b[4]) == 0 &&
                   (be16(&b[6]) + 1U) * 8U <= bs_ - tree_header();
        };
        can_extend_ = leaf(bno_, kBnoMagic) && leaf(cnt_, kCntMagic);
        return {};
    }

    /// Gives the free extents of a one-block free space tree.
    [[nodiscard]] std::vector<FreeExtent> records(const std::vector<u8>& block) const {
        std::vector<FreeExtent> out(be16(&block[6]));
        for (usize k = 0; k < out.size(); ++k) {
            const u8* p = &block[tree_header() + 8 * k];
            out[k] = {be32(p), be32(p + 4)};
        }
        return out;
    }

    /// Writes free extents into a one-block free space tree, and its CRC.
    void put_records(std::vector<u8>& block, const std::vector<FreeExtent>& recs) const {
        put_be16(&block[6], static_cast<u16>(recs.size()));
        std::fill(block.begin() + static_cast<std::ptrdiff_t>(tree_header()), block.end(), u8{0});
        for (usize k = 0; k < recs.size(); ++k) {
            u8* p = &block[tree_header() + 8 * k];
            put_be32(p, recs[k].start);
            put_be32(p + 4, recs[k].count);
        }
        if (crc_) {
            seal(block, 52);
        }
    }

    /// Makes the last AG new_len blocks long, as xfs_ag_extend_space() does: the lengths in the AGF and the AGI
    /// change, and the new blocks become one free extent (joined to the last free extent when it ends at the old
    /// end). The reverse map does not list free space, so it stays as it is.
    Result<void> extend_last(u32 new_len) {
        const u32 last = agcount_ - 1;
        const u32 added = new_len - last_len_;
        auto by_block = records(bno_);
        auto by_size = records(cnt_);
        FreeExtent grown{last_len_, added};
        if (!by_block.empty() && by_block.back().start + by_block.back().count == last_len_) {
            const FreeExtent old = by_block.back();
            grown = {old.start, old.count + added};
            by_block.back() = grown;
            const auto it = std::find_if(by_size.begin(), by_size.end(), [&](const FreeExtent& e) {
                return e.start == old.start && e.count == old.count;
            });
            if (it == by_size.end()) {
                return fail(ErrorCode::parse, "The XFS free space trees of the last allocation group do not agree");
            }
            by_size.erase(it);
        } else {
            by_block.push_back(grown);
        }
        by_size.push_back(grown);
        std::sort(by_size.begin(), by_size.end(), [](const FreeExtent& a, const FreeExtent& b) {
            return a.count != b.count ? a.count < b.count : a.start < b.start;
        });
        put_records(bno_, by_block);
        put_records(cnt_, by_size);

        u8* f = &last_head_[sect_];
        u8* i = &last_head_[2 * usize{sect_}];
        put_be32(f + agf::length, new_len);
        put_be32(f + agf::freeblks, be32(f + agf::freeblks) + added);
        put_be32(f + agf::longest, by_size.back().count);
        put_be32(i + agi::length, new_len);
        if (crc_) {
            seal({f, sect_}, agf::crc);
            seal({i, sect_}, agi::crc);
        }
        if (auto r = write_at(at(last, be32(f + agf::bno_root)), bno_); !r.ok()) {
            return r;
        }
        if (auto r = write_at(at(last, be32(f + agf::cnt_root)), cnt_); !r.ok()) {
            return r;
        }
        // The superblock copy of this AG stays old here: apply() writes it last.
        return write_at(at(last, 0), last_head_);
    }

    /// Fills the header of a short-form B+tree block (level 0) of an AG.
    void tree_block(std::span<u8> block, u32 magic, u32 ag, u32 agbno, u16 records) const {
        put_be32(&block[0], magic);
        put_be16(&block[4], 0);
        put_be16(&block[6], records);
        put_be32(&block[8], kNull);
        put_be32(&block[12], kNull);
        if (crc_) {
            put_be64(&block[16], (u64{ag} * agblocks_ + agbno) * (bs_ / kLogBb));
            std::memcpy(&block[32], meta_uuid_.data(), 16);
            put_be32(&block[48], ag);
        }
    }

    /// Seals a B+tree block when the volume has CRCs.
    void seal_tree(std::span<u8> block) const {
        if (crc_) {
            seal(block, 52);
        }
    }

    /// Makes the first blocks of a new AG of len blocks (xfs_ag_init_headers): the superblock copy, the AGF, the
    /// AGI, the AGFL and the roots of the B+trees. The free space trees hold one extent: the rest of the AG.
    [[nodiscard]] std::vector<u8> new_ag(u32 ag, u32 len) const {
        std::vector<u8> out(usize{prealloc()} * bs_, 0);
        std::copy(super_.begin(), super_.end(), out.begin());
        const u32 free = len - prealloc();

        u8* f = &out[sect_];
        put_be32(f, kAgfMagic);
        put_be32(f + 4, 1);
        put_be32(f + 8, ag);
        put_be32(f + agf::length, len);
        put_be32(f + agf::bno_root, bno_block());
        put_be32(f + agf::cnt_root, cnt_block());
        put_be32(f + agf::bno_level, 1);
        put_be32(f + agf::cnt_level, 1);
        if (rmap_) {
            put_be32(f + agf::rmap_root, rmap_block());
            put_be32(f + agf::rmap_level, 1);
            put_be32(f + agf::rmap_blocks, 1);
        }
        put_be32(f + agf::flfirst, 1);
        put_be32(f + agf::freeblks, free);
        put_be32(f + agf::longest, free);
        if (reflink_) {
            put_be32(f + agf::refcount_root, refc_block());
            put_be32(f + agf::refcount_level, 1);
            put_be32(f + agf::refcount_blocks, 1);
        }

        u8* i = &out[2 * usize{sect_}];
        put_be32(i, kAgiMagic);
        put_be32(i + 4, 1);
        put_be32(i + 8, ag);
        put_be32(i + agi::length, len);
        put_be32(i + agi::root, ino_block());
        put_be32(i + agi::level, 1);
        put_be32(i + agi::newino, kNull);
        put_be32(i + agi::dirino, kNull);
        for (usize b = 0; b < 64; ++b) {
            put_be32(i + agi::unlinked + 4 * b, kNull);
        }
        if (finobt_) {
            put_be32(i + agi::free_root, fino_block());
            put_be32(i + agi::free_level, 1);
        }
        if (inobtcnt_) {
            put_be32(i + agi::iblocks, 1);
            put_be32(i + agi::fblocks, finobt_ ? 1 : 0);
        }

        u8* l = &out[3 * usize{sect_}];
        usize list = 0;
        if (crc_) {
            put_be32(l, kAgflMagic);
            put_be32(l + 4, ag);
            std::memcpy(l + 8, meta_uuid_.data(), 16);
            std::memcpy(f + agf::uuid, meta_uuid_.data(), 16);
            std::memcpy(i + agi::uuid, meta_uuid_.data(), 16);
            list = 36;
        }
        for (usize p = list; p + 4 <= sect_; p += 4) {
            put_be32(l + p, kNull);
        }
        if (crc_) {
            seal({f, sect_}, agf::crc);
            seal({i, sect_}, agi::crc);
            seal({l, sect_}, 32);
        }

        const auto block = [&](u32 b) { return std::span<u8>(&out[usize{b} * bs_], bs_); };
        for (const auto& [b, m] : {std::pair{bno_block(), kBnoMagic}, std::pair{cnt_block(), kCntMagic}}) {
            tree_block(block(b), crc_ ? m.v5 : m.v4, ag, b, free > 0 ? 1 : 0);
            if (free > 0) {
                put_be32(&block(b)[tree_header()], prealloc());
                put_be32(&block(b)[tree_header() + 4], free);
            }
            seal_tree(block(b));
        }
        tree_block(block(ino_block()), crc_ ? kInoMagic.v5 : kInoMagic.v4, ag, ino_block(), 0);
        seal_tree(block(ino_block()));
        if (finobt_) {
            tree_block(block(fino_block()), crc_ ? kFinoMagic.v5 : kFinoMagic.v4, ag, fino_block(), 0);
            seal_tree(block(fino_block()));
        }
        if (reflink_) {
            tree_block(block(refc_block()), kRefcMagic, ag, refc_block(), 0);
            seal_tree(block(refc_block()));
        }
        if (rmap_) {
            // The static metadata, the free space roots, the inode roots, the reverse map root and the reference
            // count root, as xfs_rmaproot_init() lists them.
            struct Owned {
                u32 start;
                u32 count;
                u64 owner;
            };
            std::vector<Owned> owned{{0, bno_block(), kOwnFs},
                                     {bno_block(), 2, kOwnAg},
                                     {ino_block(), rmap_block() - ino_block(), kOwnInobt},
                                     {rmap_block(), 1, kOwnAg}};
            if (reflink_) {
                owned.push_back({refc_block(), 1, kOwnRefc});
            }
            const auto root = block(rmap_block());
            tree_block(root, kRmapMagic, ag, rmap_block(), static_cast<u16>(owned.size()));
            for (usize k = 0; k < owned.size(); ++k) {
                u8* p = &root[tree_header() + 24 * k];
                put_be32(p, owned[k].start);
                put_be32(p + 4, owned[k].count);
                put_be64(p + 8, owned[k].owner);
            }
            seal_tree(root);
        }
        return out;
    }

    /// Reads one basic block (512 bytes) of the log.
    Result<void> read_log_bb(u64 log_at, u64 bb, std::array<u8, kLogBb>& out) {
        const u32 sector = drive_.sector_size();
        const u64 byte = log_at + bb * kLogBb;
        const u64 start = byte / sector * sector;
        log_buf_.resize(sector);
        if (auto r = read_at(start, log_buf_); !r.ok()) {
            return r;
        }
        std::memcpy(out.data(), &log_buf_[static_cast<usize>(byte - start)], kLogBb);
        return {};
    }

    /// Checks that the log is clean: the last record before the head (the first block of an older cycle) is an
    /// unmount record, as xlog_find_tail() and xlog_check_unmount_rec() find it.
    Result<void> check_log() {
        const u64 start = be64(&super_[sb::logstart]);
        const u64 log_block = (start >> agblklog_) * agblocks_ + (start & ((u64{1} << agblklog_) - 1));
        const u64 bbs = u64{be32(&super_[sb::logblocks])} * (bs_ / kLogBb);
        if (bbs < 2 || (log_block + be32(&super_[sb::logblocks])) > blocks_) {
            return fail(ErrorCode::parse, "The place of the XFS log is not valid");
        }
        const u64 log_at = log_block * bs_;
        std::array<u8, kLogBb> bb{};
        const auto cycle = [&](u64 n) -> Result<u32> {
            if (auto r = read_log_bb(log_at, n, bb); !r.ok()) {
                return r.error();
            }
            return be32(bb.data()) == kLogMagic ? be32(&bb[4]) : be32(bb.data());
        };
        auto first = cycle(0);
        auto end = cycle(bbs - 1);
        if (!first.ok() || !end.ok()) {
            return fail(ErrorCode::io, "Cannot read the XFS log");
        }
        // The blocks before the head have the cycle of block 0; the head is the first block with another cycle.
        u64 head = 0;
        if (end.value() != first.value()) {
            u64 lo = 1;
            u64 hi = bbs - 1;
            while (lo < hi) {
                const u64 mid = lo + (hi - lo) / 2;
                auto c = cycle(mid);
                if (!c.ok()) {
                    return c.error();
                }
                if (c.value() == first.value()) {
                    lo = mid + 1;
                } else {
                    hi = mid;
                }
            }
            head = lo;
        }
        for (u64 back = 1; back <= std::min(bbs, kLogSearchBbs); ++back) {
            const u64 n = (head + bbs - back) % bbs;
            if (auto r = read_log_bb(log_at, n, bb); !r.ok()) {
                return r;
            }
            if (be32(bb.data()) != kLogMagic) {
                continue;
            }
            const u32 size = be32(&bb[320]);
            const u64 hblks =
                (be32(&bb[8]) & 2U) != 0 && size > kLogCycleSize ? (size + kLogCycleSize - 1) / kLogCycleSize : 1;
            if (be32(&bb[40]) != 1) {
                break;
            }
            if (auto r = read_log_bb(log_at, (n + hblks) % bbs, bb); !r.ok()) {
                return r;
            }
            if ((bb[9] & kUnmountTrans) != 0) {
                return {};
            }
            break;
        }
        return fail(ErrorCode::unsupported,
                    "The XFS log is not clean: mount and unmount the volume, or run xfs_repair, before the grow");
    }

    u32 bs_{0};
    u32 sect_{0};
    u64 blocks_{0};
    u32 agblocks_{0};
    u32 agcount_{0};
    u32 agblklog_{0};
    u64 free_{0};
    bool crc_{false};
    bool finobt_{false};
    bool rmap_{false};
    bool reflink_{false};
    bool inobtcnt_{false};
    std::array<u8, 16> meta_uuid_{};
    std::vector<u8> head_;
    std::vector<u8> super_;
    std::vector<u8> last_head_;
    std::vector<u8> bno_;
    std::vector<u8> cnt_;
    std::vector<u8> log_buf_;
    u32 last_len_{0};
    bool can_extend_{false};
};

}  // namespace

/// Finds "XFSB" at the start of the volume.
std::unique_ptr<ClusterResizer> make_xfs_resizer(RawDrive& drive, u64 offset, u64 bytes, std::span<const u8> head) {
    if (head.size() >= 4 && be32(head.data()) == kSbMagic) {
        return std::make_unique<XfsResizer>(drive, offset, bytes);
    }
    return nullptr;
}

}  // namespace dc::fs::detail
