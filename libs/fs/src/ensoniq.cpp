// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/fs/ensoniq.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <fstream>
#include <iterator>

namespace dc::fs {

namespace {

/// The bytes of one block.
constexpr u32 kBlock = 512;
/// The block of the device ID, of the operating system and of the main directory.
constexpr u32 kIdBlock = 1;
constexpr u32 kOsBlock = 2;
constexpr u32 kMainDirectory = 3;
/// The first file allocation block, and the 3-byte entries in each one.
constexpr u32 kFirstFatBlock = 5;
constexpr u32 kFatEntries = 170;
/// The blocks of a directory, its entries and the bytes of an entry.
constexpr u32 kDirectoryBlocks = 2;
constexpr usize kEntries = 39;
constexpr usize kEntryBytes = 26;
/// The file types of a folder and of the pointer to the parent folder.
constexpr u8 kTypeFolder = 2;
constexpr u8 kTypeParent = 8;
/// The most blocks of a disk: a large SCSI disk of the ASR has 24 bits of block numbers.
constexpr u32 kMaxBlocks = 1U << 24U;

/// The bytes before the tags of a GKH header, the bytes of one tag, and the ID of the tag with the offset of the
/// blocks.
constexpr usize kGkhLead = 8;
constexpr usize kGkhTagBytes = 10;
constexpr u8 kGkhDataTag = 0x0B;

/// Reads a 16-bit value, most significant byte first.
u16 be16(const u8* p) {
    return static_cast<u16>((p[0] << 8U) | p[1]);
}

/// Reads a 24-bit value, most significant byte first.
u32 be24(const u8* p) {
    return (u32{p[0]} << 16U) | (u32{p[1]} << 8U) | p[2];
}

/// Reads a 32-bit value, most significant byte first.
u32 be32(const u8* p) {
    return (u32{p[0]} << 24U) | (u32{p[1]} << 16U) | (u32{p[2]} << 8U) | p[3];
}

/// Gives the name of a directory entry: the 12 bytes without the spaces at the end. Bytes that are not printable
/// ASCII, and "/", become "_".
std::string entry_name(const u8* p, usize n) {
    std::string name;
    for (usize i = 0; i < n && p[i] != 0; ++i) {
        const u8 c = p[i];
        name += c >= 0x20 && c < 0x7F && c != '/' ? static_cast<char>(c) : '_';
    }
    while (!name.empty() && name.back() == ' ') {
        name.pop_back();
    }
    return name.empty() ? std::string("_") : name;
}

/// Tells if two names are the same without case.
bool same_name(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

/// Puts folders first, then sorts by name.
bool entry_before(const Entry& a, const Entry& b) {
    if (a.folder != b.folder) {
        return a.folder;
    }
    return a.name < b.name;
}

}  // namespace

/// Names the types of the Giebler list.
const char* ensoniq_type_name(u8 type) noexcept {
    static constexpr std::array<const char*, 28> kNames{
        "Unused",
        "EPS operating system",
        "Folder",
        "EPS instrument",
        "EPS bank",
        "EPS sequence",
        "EPS song",
        "EPS system exclusive",
        "Parent folder",
        "EPS macro",
        "SD-1 or VFX-SD 1 program",
        "SD-1 or VFX-SD 6 programs",
        "SD-1 or VFX-SD 30 programs",
        "SD-1 or VFX-SD 60 programs",
        "SD-1 or VFX-SD 1 preset",
        "SD-1 or VFX-SD 10 presets",
        "SD-1 or VFX-SD 20 presets",
        "SD-1 or VFX-SD 1 sequence or song",
        "SD-1 or VFX-SD 30 sequences or songs",
        "SD-1 or VFX-SD 60 sequences or songs",
        "SD-1 or VFX-SD system exclusive",
        "SD-1 or VFX-SD system setup",
        "SD-1 or VFX-SD sequencer operating system",
        "EPS-16 Plus bank",
        "EPS-16 Plus effect",
        "EPS-16 Plus sequence",
        "EPS-16 Plus song",
        "EPS-16 Plus operating system",
    };
    return type < kNames.size() ? kNames[type] : "Unknown";
}

/// Checks the "ID" and "OS" signatures.
bool has_ensoniq(BlockSource& source) {
    if (source.block_count() * source.block_size() < u64{16} * kBlock) {
        return false;
    }
    std::array<u8, 40> id{};
    std::array<u8, 30> os{};
    if (!source.read_bytes(u64{kIdBlock} * kBlock, id).ok() || !source.read_bytes(u64{kOsBlock} * kBlock, os).ok()) {
        return false;
    }
    return id[38] == 'I' && id[39] == 'D' && os[28] == 'O' && os[29] == 'S';
}

/// Reads the device ID and operating system blocks, then all directories.
Result<EnsoniqVolume> open_ensoniq(BlockSource& source, const ReadLimits& limits) {
    if (!has_ensoniq(source)) {
        return fail(ErrorCode::parse, "The source has no Ensoniq disk");
    }
    EnsoniqVolume volume(source, limits);
    std::array<u8, 40> id{};
    std::array<u8, 30> os{};
    if (auto r = source.read_bytes(u64{kIdBlock} * kBlock, id); !r.ok()) {
        return r.error();
    }
    if (auto r = source.read_bytes(u64{kOsBlock} * kBlock, os); !r.ok()) {
        return r.error();
    }
    auto& info = volume.info_;
    info.sectors = be16(&id[4]);
    info.heads = be16(&id[6]);
    info.cylinders = be16(&id[8]);
    const u32 block_bytes = be32(&id[10]);
    info.blocks = be32(&id[14]);
    const u64 source_blocks = source.block_count() * source.block_size() / kBlock;
    if (block_bytes != kBlock || info.blocks < kFirstFatBlock + 1 || info.blocks > kMaxBlocks) {
        return fail(ErrorCode::parse, "The device ID block of the Ensoniq disk is not valid");
    }
    // A shorter image (for example one without its last blocks) reads as far as it goes.
    info.blocks = static_cast<u32>(std::min<u64>(info.blocks, source_blocks));
    if (id[30] == 0xFF) {
        info.label = entry_name(&id[31], 7);
    }
    info.free_blocks = be32(&os[0]);
    info.family = be16(&os[8]) == 1 ? EnsoniqFamily::vfx : EnsoniqFamily::eps;
    volume.root_.folder = true;
    volume.root_.name = "/";
    volume.root_.size = u64{kDirectoryBlocks} * kBlock;
    volume.root_.extents.push_back({u64{kMainDirectory} * kBlock, u64{kDirectoryBlocks} * kBlock});
    if (auto r = volume.read_directory(volume.root_.extents, 0, 0); !r.ok()) {
        return r.error();
    }
    for (const auto& rec : volume.records_) {
        info.has_os = info.has_os || rec.file.type == 1 || rec.file.type == 22 || rec.file.type == 27;
    }
    return volume;
}

/// Reads the 3-byte entry of the block from its file allocation block, with a cache of one block.
Result<u32> EnsoniqVolume::fat_entry(u32 block) {
    const u32 fat = kFirstFatBlock + block / kFatEntries;
    if (fat_block_ != fat) {
        fat_cache_.resize(kBlock);
        if (auto r = source_->read_bytes(u64{fat} * kBlock, fat_cache_); !r.ok()) {
            fat_block_ = 0;
            return r.error();
        }
        fat_block_ = fat;
    }
    return be24(fat_cache_.data() + usize{block % kFatEntries} * 3);
}

/// Takes the contiguous blocks, then follows the FAT from the last of them until the size is complete.
Result<std::vector<Extent>> EnsoniqVolume::chain(u32 first, u32 contiguous, u32 blocks) {
    std::vector<Extent> extents;
    /// Adds one block, and joins it to the last extent when it follows it.
    const auto add = [&extents](u32 block) {
        const u64 at = u64{block} * kBlock;
        if (!extents.empty() && extents.back().block + extents.back().length == at) {
            extents.back().length += kBlock;
        } else {
            extents.push_back({at, kBlock});
        }
    };
    if (blocks == 0) {
        return extents;
    }
    if (first < kFirstFatBlock || first >= info_.blocks) {
        return fail(ErrorCode::parse, "An Ensoniq file starts outside the disk");
    }
    u32 block = first;
    const u32 run = std::clamp<u32>(contiguous, 1, blocks);
    if (first + run > info_.blocks) {
        return fail(ErrorCode::parse, "An Ensoniq file goes past the end of the disk");
    }
    for (u32 i = 0; i < run; ++i) {
        add(first + i);
    }
    block = first + run - 1;
    for (u32 done = run; done < blocks; ++done) {
        auto next = fat_entry(block);
        if (!next.ok()) {
            return next.error();
        }
        if (next.value() < kFirstFatBlock || next.value() >= info_.blocks) {
            return fail(ErrorCode::parse, "The FAT chain of an Ensoniq file ends before its size");
        }
        block = next.value();
        add(block);
    }
    return extents;
}

/// Reads the 39 entries of the two directory blocks, then the folders that they name.
Result<void> EnsoniqVolume::read_directory(const std::vector<Extent>& blocks, u64 parent, int depth) {
    if (depth > limits_.max_depth) {
        return fail(ErrorCode::parse, "The Ensoniq folders are too deep");
    }
    std::vector<u8> dir(usize{kDirectoryBlocks} * kBlock);
    usize at = 0;
    for (const auto& e : blocks) {
        const usize n = static_cast<usize>(std::min<u64>(e.length, dir.size() - at));
        if (auto r = source_->read_bytes(e.block, std::span<u8>(dir).subspan(at, n)); !r.ok()) {
            return r.error();
        }
        at += n;
        if (at == dir.size()) {
            break;
        }
    }
    std::vector<usize> folders;
    for (usize i = 0; i < kEntries; ++i) {
        const u8* p = dir.data() + i * kEntryBytes;
        const u8 type = p[1];
        if (type == 0 || type == kTypeParent) {
            continue;
        }
        if (records_.size() >= limits_.max_entries) {
            return fail(ErrorCode::parse, "The Ensoniq disk has too many entries");
        }
        Record rec;
        rec.file.type_info = p[0];
        rec.file.type = type;
        rec.file.blocks = be16(p + 14);
        rec.file.contiguous = be16(p + 16);
        rec.file.first_block = be32(p + 18);
        rec.file.number = p[22];
        rec.entry.name = entry_name(p + 2, info_.family == EnsoniqFamily::vfx ? 11 : 12);
        rec.entry.folder = type == kTypeFolder;
        auto extents = chain(rec.file.first_block, rec.file.contiguous,
                             rec.entry.folder ? kDirectoryBlocks : u32{rec.file.blocks});
        if (!extents.ok()) {
            continue;  // A damaged entry does not hide the others.
        }
        rec.entry.extents = std::move(extents).value();
        rec.entry.size = u64{rec.entry.folder ? kDirectoryBlocks : rec.file.blocks} * kBlock;
        const u32 bytes = be24(p + 23);
        if (info_.family == EnsoniqFamily::vfx && bytes != 0 && bytes <= rec.entry.size) {
            rec.entry.size = bytes;
        }
        rec.entry.id = records_.size() + 1;
        children_.emplace(parent, records_.size());
        if (rec.entry.folder) {
            folders.push_back(records_.size());
        }
        records_.push_back(std::move(rec));
    }
    for (const usize f : folders) {
        const auto extents = records_[f].entry.extents;
        if (auto r = read_directory(extents, records_[f].entry.id, depth + 1); !r.ok()) {
            return r;
        }
    }
    return {};
}

/// Gives the record of Entry::id.
Result<const EnsoniqVolume::Record*> EnsoniqVolume::record_of(const Entry& entry) const {
    if (entry.id == 0 || entry.id > records_.size()) {
        return fail(ErrorCode::not_found, "The entry is not on this Ensoniq disk");
    }
    return &records_[static_cast<usize>(entry.id - 1)];
}

/// Gives the children of the folder from the map.
Result<std::vector<Entry>> EnsoniqVolume::list(const Entry& folder) {
    if (!folder.folder) {
        return fail(ErrorCode::invalid_argument, "The entry is not a folder");
    }
    std::vector<Entry> out;
    const auto [from, to] = children_.equal_range(folder.id);
    for (auto it = from; it != to; ++it) {
        out.push_back(records_[it->second].entry);
    }
    std::sort(out.begin(), out.end(), entry_before);
    return out;
}

/// Copies the bytes from the extents.
Result<usize> EnsoniqVolume::read(const Entry& file, u64 offset, std::span<u8> out) {
    if (file.folder) {
        return fail(ErrorCode::invalid_argument, "The entry is a folder");
    }
    if (offset >= file.size) {
        return usize{0};
    }
    const u64 want = std::min<u64>(out.size(), file.size - offset);
    u64 done = 0;
    u64 pos = 0;
    for (const auto& e : file.extents) {
        if (done == want) {
            break;
        }
        if (offset + done < pos + e.length) {
            const u64 inside = offset + done - pos;
            const u64 n = std::min(e.length - inside, want - done);
            if (auto r =
                    source_->read_bytes(e.block + inside, out.subspan(static_cast<usize>(done), static_cast<usize>(n)));
                !r.ok()) {
                return r.error();
            }
            done += n;
        }
        pos += e.length;
    }
    return static_cast<usize>(done);
}

/// Gives the facts of the record.
Result<EnsoniqFile> EnsoniqVolume::file_info(const Entry& entry) const {
    auto rec = record_of(entry);
    if (!rec.ok()) {
        return rec.error();
    }
    return rec.value()->file;
}

/// Compares the two names with the rule of the file system.
bool EnsoniqVolume::names_match(std::string_view entry_name, std::string_view path_part) const {
    return same_name(entry_name, path_part);
}

/// Gives the depth limit of the read limits.
int EnsoniqVolume::max_depth() const noexcept {
    return limits_.max_depth;
}

/// Checks the magic, then finds the tag with the offset of the blocks.
Result<usize> gkh_data_offset(std::span<const u8> file) {
    constexpr std::string_view kMagic = "TDDFI";
    if (file.size() < kGkhLead || std::memcmp(file.data(), kMagic.data(), kMagic.size()) != 0) {
        return fail(ErrorCode::parse, "The file has no GKH header");
    }
    const usize tags = file[6];
    for (usize t = 0; t < tags; ++t) {
        const usize at = kGkhLead + t * kGkhTagBytes;
        if (at + kGkhTagBytes > file.size()) {
            break;
        }
        if (file[at] == kGkhDataTag) {
            const usize offset = file[at + 6] | (usize{file[at + 7]} << 8U) | (usize{file[at + 8]} << 16U) |
                                 (usize{file[at + 9]} << 24U);
            if (offset < kGkhLead + tags * kGkhTagBytes || offset >= file.size()) {
                break;
            }
            return offset;
        }
    }
    return fail(ErrorCode::parse, "The GKH header has no valid offset of the disk blocks");
}

/// Reads the start of the file and checks the magic.
bool is_gkh_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::array<char, 5> magic{};
    return in.read(magic.data(), magic.size()) && std::memcmp(magic.data(), "TDDFI", magic.size()) == 0;
}

/// Reads the whole file (a floppy image is small) and keeps the bytes after the header.
Result<std::unique_ptr<BlockSource>> open_gkh_source(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open the GKH file");
    }
    std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto offset = gkh_data_offset(bytes);
    if (!offset.ok()) {
        return offset.error();
    }
    bytes.erase(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(offset.value()));
    return std::unique_ptr<BlockSource>(std::make_unique<MemorySource>(std::move(bytes), kBlock));
}

}  // namespace dc::fs
