// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/fs/ensoniq.hpp"

#include "deckcast/fs/extent_read.hpp"
#include "le_bytes.hpp"
#include "text_codec.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>

namespace dc::fs {

using detail::be16;
using detail::be24;
using detail::be32;
using detail::put_be;
using detail::put_be16;
using detail::put_be32;
using detail::same_name_ascii;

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

namespace {

/// The geometry of a new disk: 80 cylinders and 2 heads, with 10 or 20 sectors in each track.
constexpr u32 kCylinders = 80;
constexpr u32 kHeads = 2;
constexpr u32 kDoubleDensitySectors = 10;
constexpr u32 kHighDensitySectors = 20;
/// The 2 bytes that a formatted block repeats.
constexpr std::array<u8, 2> kFormatFill{0x6D, 0xB6};
/// The place of the label in the ID block, and its characters after the mark FFh.
constexpr usize kLabelAt = 30;
constexpr usize kLabelChars = 7;
/// The place of the marks "ID" and "OS" in their blocks. The marks "DR" and "FB" are the last bytes of a directory and
/// of a file allocation block.
constexpr usize kIdMarkAt = 38;
constexpr usize kOsMarkAt = 28;
constexpr usize kEndMarkAt = kBlock - 2;
/// The file allocation value of the last block of a file and of a block of the system.
constexpr u32 kFatEnd = 1;
constexpr usize kNameChars = 12;

/// Gives a name with capitals, filled with spaces to a length. It gives nothing for a name that is empty or too long,
/// or that has a character that is not printable.
std::optional<std::string> fixed_name(std::string_view name, usize length) {
    std::string out(length, ' ');
    if (name.empty() || name.size() > length) {
        return std::nullopt;
    }
    for (usize i = 0; i < name.size(); ++i) {
        const char c = name[i];
        if (c < 0x20 || c == 0x7F || c == '/') {
            return std::nullopt;
        }
        out[i] = c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
    }
    return out;
}

/// Writes a mark of two letters.
void put_mark(u8* p, std::string_view mark) {
    std::copy(mark.begin(), mark.end(), p);
}

/// An Ensoniq image in the making.
class EnsoniqImage {
public:
    /// Makes an empty disk. label has 7 characters, or none.
    EnsoniqImage(bool high_density, std::string_view label)
        : sectors_(high_density ? kHighDensitySectors : kDoubleDensitySectors),
          blocks_(kCylinders * kHeads * sectors_),
          first_data_(kFirstFatBlock + (blocks_ + kFatEntries - 1) / kFatEntries),
          next_(first_data_),
          image_(usize{blocks_} * kBlock) {
        for (usize i = 0; i < image_.size(); ++i) {
            image_[i] = kFormatFill[i % 2];
        }
        std::fill(block(kIdBlock), block(first_data_), u8{0});
        put_id(label);
        put_mark(block(kOsBlock) + kOsMarkAt, "OS");
        put_mark(block(kMainDirectory + kDirectoryBlocks - 1) + kEndMarkAt, "DR");
        for (u32 b = kFirstFatBlock; b < first_data_; ++b) {
            put_mark(block(b) + kEndMarkAt, "FB");
        }
        for (u32 b = 0; b < first_data_; ++b) {
            set_fat(b, kFatEnd);
        }
    }

    /// Adds a file after the files before it, in directory entry index.
    Result<void> add(usize index, const EnsoniqNewFile& file) {
        const auto name = fixed_name(file.name, kNameChars);
        if (!name || file.data.empty() || file.type == 0) {
            return fail(ErrorCode::invalid_argument,
                        "The file \"" + file.name + "\" has no data, or its name is not valid on an Ensoniq disk");
        }
        const usize count = (file.data.size() + kBlock - 1) / kBlock;
        if (count > blocks_ - next_) {
            return fail(ErrorCode::invalid_argument, "The files do not fit on the disk");
        }
        u8* const directory = block(kMainDirectory);
        for (usize i = 0; i < index; ++i) {
            const u8* other = directory + i * kEntryBytes;
            if (other[1] == file.type && std::equal(name->begin(), name->end(), other + 2)) {
                return fail(ErrorCode::invalid_argument,
                            "Two files have the name \"" + file.name + "\" on the Ensoniq disk");
            }
        }
        u8* entry = directory + index * kEntryBytes;
        entry[1] = file.type;
        std::copy(name->begin(), name->end(), entry + 2);
        put_be16(entry + 14, static_cast<u32>(count));
        put_be16(entry + 16, static_cast<u32>(count));
        put_be32(entry + 18, next_);
        std::fill_n(block(next_), count * kBlock, u8{0});
        std::copy(file.data.begin(), file.data.end(), block(next_));
        for (usize i = 1; i < count; ++i) {
            set_fat(next_, next_ + 1);
            ++next_;
        }
        set_fat(next_++, kFatEnd);
        return {};
    }

    /// Writes the count of the free blocks and gives the image.
    [[nodiscard]] std::vector<u8> take() {
        put_be32(block(kOsBlock), blocks_ - next_);
        return std::move(image_);
    }

private:
    /// Gives the start of a block.
    [[nodiscard]] u8* block(u32 number) noexcept { return image_.data() + usize{number} * kBlock; }

    /// Writes the file allocation value of a block.
    void set_fat(u32 number, u32 value) noexcept {
        put_be(block(kFirstFatBlock + number / kFatEntries) + usize{number % kFatEntries} * 3, value, 3);
    }

    /// Writes the ID block: the device type of a removable disk, the geometry and the label.
    void put_id(std::string_view label) noexcept {
        u8* id = block(kIdBlock);
        put_be32(id, 0x00800100);
        put_be16(id + 4, sectors_);
        put_be16(id + 6, kHeads);
        put_be16(id + 8, kCylinders);
        put_be32(id + 10, kBlock);
        put_be32(id + 14, blocks_);
        put_be16(id + 18, 0x1E02);
        if (!label.empty()) {
            id[kLabelAt] = 0xFF;
            std::copy(label.begin(), label.end(), id + kLabelAt + 1);
        }
        put_mark(id + kIdMarkAt, "ID");
    }

    u32 sectors_;
    u32 blocks_;
    u32 first_data_;
    u32 next_;  // The first free block.
    std::vector<u8> image_;
};

}  // namespace

/// Makes an empty disk and adds the files from directory entry 1.
Result<std::vector<u8>> make_ensoniq_image(std::span<const EnsoniqNewFile> files, std::string_view label,
                                           bool high_density) {
    if (files.size() > kEntries - 1) {
        return fail(ErrorCode::invalid_argument, "The main directory of an Ensoniq disk has at most 38 files");
    }
    std::string text;
    if (!label.empty()) {
        const auto name = fixed_name(label, kLabelChars);
        if (!name) {
            return fail(ErrorCode::invalid_argument, "The label of an Ensoniq disk has at most 7 characters");
        }
        text = *name;
    }
    EnsoniqImage image(high_density, text);
    for (usize i = 0; i < files.size(); ++i) {
        if (auto added = image.add(i + 1, files[i]); !added.ok()) {
            return added.error();
        }
    }
    return image.take();
}

}  // namespace dc::fs
