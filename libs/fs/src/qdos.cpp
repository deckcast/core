// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/fs/qdos.hpp"

#include "le_bytes.hpp"

#include <algorithm>
#include <optional>
#include <utility>

namespace dc::fs {

using detail::be16;
using detail::put_be16;

namespace {

/// The places of the system on a disk, in sectors.
constexpr usize kSector = kQdosSectorBytes;
constexpr usize kTableSector = 1;
constexpr usize kLockoutSector = 2;
constexpr usize kDirSector = 3;
constexpr usize kDirSectors = 20;
constexpr usize kHeadSectors = kDirSector + kDirSectors;
/// The clusters of 4 sectors that the system uses on each disk (24 sectors), and the bytes of a cluster.
constexpr usize kClusterSectors = 4;
constexpr usize kClusterBytes = kClusterSectors * kSector;
constexpr usize kSystemClusters = 6;
/// The directory entries.
constexpr usize kEntryBytes = 16;
constexpr usize kSectorEntries = kSector / kEntryBytes;
constexpr usize kMaxFiles = kDirSectors * kSectorEntries;
constexpr usize kNameChars = 8;
constexpr usize kSuffixChars = 2;
constexpr u8 kNeverUsed = 0x00;
constexpr u8 kDeleted = 0xFF;
/// The segment words of a RIB: the end mark, the first cluster and the count of clusters.
constexpr usize kMaxSegments = 57;
constexpr u32 kSegmentEnd = 0x8000;
constexpr u32 kClusterMask = 0x3FF;
constexpr u32 kCountShift = 10;
constexpr u32 kCountMask = 0x1F;
constexpr usize kMaxSegmentClusters = 32;
/// The fields of the ID sector.
constexpr usize kVersionAt = 8;
constexpr usize kDateAt = 12;
constexpr usize kDateChars = 6;
constexpr usize kUserAt = 18;
constexpr usize kUserChars = 20;

/// The system sectors at the start of a disk: the ID, the tables and the directory.
struct QdosHead {
    std::vector<u8> bytes;  ///< Sectors 0 to 22.
    usize sectors{0};       ///< The sectors of the disk.

    /// Gives the clusters of the disk.
    [[nodiscard]] usize clusters() const noexcept { return sectors / kClusterSectors; }
    /// Tells if the allocation table has the bit of a cluster.
    [[nodiscard]] bool in_use(usize cluster) const noexcept {
        return (bytes[kTableSector * kSector + cluster / 8] >> (7 - cluster % 8) & 1) != 0;
    }
    /// Gives directory entry i (0 to 159).
    [[nodiscard]] const u8* entry(usize i) const noexcept {
        return bytes.data() + kDirSector * kSector + i * kEntryBytes;
    }
};

/// Tells if a directory entry holds a file.
bool used_entry(const u8* p) noexcept {
    return p[0] != kNeverUsed && p[0] != kDeleted;
}

/// Tells if a byte is a printable ASCII character.
bool printable(u8 c) noexcept {
    return c >= 0x20 && c < 0x7F;
}

/// Gives a text field without the spaces and zeros at the end. A byte that is not printable gives "_".
std::string field_text(const u8* p, usize size) {
    std::string text;
    for (usize i = 0; i < size; ++i) {
        text += p[i] == 0 ? ' ' : (printable(p[i]) && p[i] != '/' ? static_cast<char>(p[i]) : '_');
    }
    text.erase(text.find_last_not_of(' ') + 1);
    return text;
}

/// Reads the system sectors and checks the allocation table and the names of the directory. It gives nothing for a
/// source that is not a QDOS disk.
std::optional<QdosHead> read_head(BlockSource& source) {
    const u64 size = source.block_count() * source.block_size();
    // A source with 512-byte blocks rounds the size of a disk up.
    const bool two_sides = size >= kQdosDoubleSidedBytes && size < kQdosDoubleSidedBytes + 512;
    const bool one_side = size >= kQdosSingleSidedBytes && size < kQdosSingleSidedBytes + 512;
    if (!two_sides && !one_side) {
        return std::nullopt;
    }
    QdosHead head;
    head.sectors = static_cast<usize>((two_sides ? kQdosDoubleSidedBytes : kQdosSingleSidedBytes) / kSector);
    head.bytes.resize(kHeadSectors * kSector);
    if (!source.read_bytes(0, head.bytes).ok()) {
        return std::nullopt;
    }
    if (!printable(head.bytes[0])) {
        return std::nullopt;
    }
    for (usize c = head.clusters(); c < kSector * 8; ++c) {
        if (!head.in_use(c)) {
            return std::nullopt;
        }
    }
    bool files = false;
    for (usize i = 0; i < kMaxFiles; ++i) {
        const u8* p = head.entry(i);
        if (!used_entry(p)) {
            continue;
        }
        if (!std::all_of(p, p + kNameChars + kSuffixChars, printable)) {
            return std::nullopt;
        }
        files = true;
    }
    // Some disks do not have the system clusters in the table. Then only the files show that it is a QDOS disk.
    for (usize c = 0; c < kSystemClusters && !files; ++c) {
        if (!head.in_use(c)) {
            return std::nullopt;
        }
    }
    return head;
}

/// Reads the RIB of a file and fills the size and the extents of its entry. It gives false when the RIB is damaged.
bool read_rib(BlockSource& source, const QdosHead& head, u32 first_sector, Entry& e) {
    std::array<u8, kSector> rib{};
    if (first_sector >= head.sectors || !source.read_bytes(u64{first_sector} * kSector, rib).ok()) {
        return false;
    }
    u64 space = 0;
    for (usize i = 0; i <= kMaxSegments; ++i) {
        const u32 word = be16(rib.data() + 2 * i);
        if ((word & kSegmentEnd) != 0) {
            e.size = u64{(word & ~kSegmentEnd) + 1} * kSector;
            // The RIB is the first sector of the first segment, and it is not a part of the data.
            if (space < e.size + kSector || e.extents.front().block != u64{first_sector} * kSector) {
                return false;
            }
            e.extents.front().block += kSector;
            e.extents.front().length -= kSector;
            return true;
        }
        const u64 cluster = word & kClusterMask;
        const u64 count = ((word >> kCountShift) & kCountMask) + 1;
        if (cluster + count > head.clusters()) {
            return false;
        }
        e.extents.push_back({cluster * kClusterBytes, count * kClusterBytes});
        space += count * kClusterBytes;
    }
    return false;
}

/// Writes a text into a field that is full of spaces.
void put_text(u8* field, std::string_view text) {
    std::copy(text.begin(), text.end(), field);
}

/// Tells if a name part has 1 to max letters and digits, with capitals only.
bool valid_part(std::string_view part, usize max) noexcept {
    return !part.empty() && part.size() <= max && std::all_of(part.begin(), part.end(), [](char c) {
        return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
    });
}

/// Gives a text with its ASCII letters as capitals.
std::string capitals(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](char c) { return static_cast<char>(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c); });
    return text;
}

/// Tells if all characters of a text are printable and the text is not longer than max.
bool valid_text(std::string_view text, usize max) noexcept {
    return text.size() <= max &&
           std::all_of(text.begin(), text.end(), [](char c) { return printable(static_cast<u8>(c)); });
}

/// An image in the making.
class QdosImage {
public:
    /// Makes an empty disk with its ID and its tables.
    explicit QdosImage(const QdosDiskOptions& options)
        : clusters_((options.double_sided ? kQdosDoubleSidedBytes : kQdosSingleSidedBytes) / kClusterBytes),
          image_(static_cast<usize>(options.double_sided ? kQdosDoubleSidedBytes : kQdosSingleSidedBytes), 0) {
        std::fill_n(image_.begin(), kNameChars, u8{' '});
        put_text(image_.data(), options.label);
        put_text(image_.data() + kVersionAt, "0300");
        std::fill_n(image_.begin() + kDateAt, kDateChars + kUserChars, u8{' '});
        put_text(image_.data() + kDateAt, options.date);
        put_text(image_.data() + kUserAt, options.user);
        for (usize c = 0; c < kSystemClusters; ++c) {
            set_bit(kTableSector, c);
            set_bit(kLockoutSector, c);
        }
        for (usize c = clusters_; c < kSector * 8; ++c) {
            set_bit(kTableSector, c);
        }
    }

    /// Adds a file after the files before it. It fails with invalid_argument for a bad name, a name that is on the
    /// disk already, no data or not enough space.
    Result<void> add(const QdosNewFile& file) {
        const std::string name = capitals(file.name);
        const std::string suffix = capitals(file.suffix);
        const std::string shown = file.name + "." + file.suffix;
        if (!valid_part(name, kNameChars) || (name[0] >= '0' && name[0] <= '9') || !valid_part(suffix, kSuffixChars)) {
            return fail(ErrorCode::invalid_argument, "\"" + shown + "\" is not a valid name on a Fairlight disk");
        }
        if (file.data.empty()) {
            return fail(ErrorCode::invalid_argument, "The file \"" + shown + "\" has no data");
        }
        const usize sectors = (file.data.size() + kSector - 1) / kSector;
        const usize count = (sectors + 1 + kClusterSectors - 1) / kClusterSectors;
        if (count > clusters_ - next_) {
            return fail(ErrorCode::invalid_argument, "The files do not fit on the disk");
        }
        std::array<u8, kNameChars + kSuffixChars> key{};
        key.fill(' ');
        put_text(key.data(), name);
        put_text(key.data() + kNameChars, suffix);
        u8* entry = free_entry(key);
        if (entry == nullptr) {
            return fail(ErrorCode::invalid_argument,
                        "The directory is full, or it has two files with the name \"" + shown + "\"");
        }
        std::copy(key.begin(), key.end(), entry);
        put_be16(entry + 10, static_cast<u32>(next_ * kClusterSectors));
        put_be16(entry + 12, u32{file.attributes} | kQdosContiguous);
        u8* rib = image_.data() + next_ * kClusterBytes;
        std::copy(file.data.begin(), file.data.end(), rib + kSector);
        for (usize left = count; left > 0;) {
            const usize part = std::min(left, kMaxSegmentClusters);
            put_be16(rib, static_cast<u32>(next_ | ((part - 1) << kCountShift)));
            rib += 2;
            for (usize i = 0; i < part; ++i) {
                set_bit(kTableSector, next_++);
            }
            left -= part;
        }
        put_be16(rib, kSegmentEnd | static_cast<u32>(sectors - 1));
        return {};
    }

    /// Gives the image.
    [[nodiscard]] std::vector<u8> take() noexcept { return std::move(image_); }

private:
    /// Sets the bit of a cluster in a table sector.
    void set_bit(usize sector, usize cluster) noexcept {
        image_[sector * kSector + cluster / 8] |= static_cast<u8>(0x80U >> (cluster % 8));
    }

    /// Gives the first unused directory entry for a name, from its hash sector on. It gives nullptr for a name that is
    /// in the directory and for a full directory.
    u8* free_entry(const std::array<u8, kNameChars + kSuffixChars>& key) noexcept {
        const usize first = qdos_directory_sector(key) * kSectorEntries;
        for (usize i = 0; i < kMaxFiles; ++i) {
            u8* p = image_.data() + kDirSector * kSector + (first + i) % kMaxFiles * kEntryBytes;
            if (!used_entry(p)) {
                return p;
            }
            if (std::equal(key.begin(), key.end(), p)) {
                return nullptr;
            }
        }
        return nullptr;
    }

    usize clusters_;
    std::vector<u8> image_;
    usize next_{kSystemClusters};  // The first free cluster.
};

}  // namespace

/// Follows the 8-bit arithmetic of the routine in appendix G of the MDOS guide, with its carry bit.
u32 qdos_directory_sector(std::span<const u8, 10> name) noexcept {
    u32 sum = 0;
    u32 carry = 0;
    /// Rotates an 8-bit value left through the carry bit.
    const auto rotate_left = [&carry](u32 v) {
        const u32 out = ((v << 1U) | carry) & 0xFFU;
        carry = v >> 7U;
        return out;
    };
    /// Rotates an 8-bit value right through the carry bit.
    const auto rotate_right = [&carry](u32 v) {
        const u32 out = (v >> 1U) | (carry << 7U);
        carry = v & 1U;
        return out;
    };
    for (const u8 c : name) {
        const u32 value = (c - 0x25U) & 0xFFU;
        sum += (value < 0x80 ? value : 0) + carry;
        carry = sum >> 8U;
        sum = rotate_left(sum & 0xFFU);
    }
    sum = rotate_right(sum);
    u32 top = sum;
    for (int i = 0; i < 4; ++i) {
        top = rotate_right(top);
    }
    const u32 mixed = (top + sum) & 0xFFU;
    const u32 index = mixed & 0x1FU;
    if (index < kDirSectors) {
        return index;
    }
    const u32 over = index - static_cast<u32>(kDirSectors);
    return over > 9 ? over : over * 2 + (mixed & 1U);
}

/// Reads and checks the system sectors.
bool has_qdos(BlockSource& source) {
    return read_head(source).has_value();
}

/// Reads the ID, counts the free clusters and reads the RIB of each file.
Result<QdosVolume> open_qdos(BlockSource& source) {
    const auto head = read_head(source);
    if (!head) {
        return fail(ErrorCode::parse, "The source is not a Fairlight CMI (QDOS) disk");
    }
    QdosVolume volume(source);
    volume.root_.name = "/";
    volume.root_.folder = true;
    volume.root_.id = 0;
    auto& info = volume.info_;
    info.label = field_text(head->bytes.data(), kNameChars);
    info.date = field_text(head->bytes.data() + kDateAt, kDateChars);
    info.user = field_text(head->bytes.data() + kUserAt, kUserChars);
    info.sectors = static_cast<u32>(head->sectors);
    for (usize c = 0; c < head->clusters(); ++c) {
        info.free_clusters += head->in_use(c) ? 0U : 1U;
    }
    for (usize i = 0; i < kMaxFiles; ++i) {
        const u8* p = head->entry(i);
        if (!used_entry(p)) {
            continue;
        }
        Entry e;
        e.name = field_text(p, kNameChars) + "." + field_text(p + kNameChars, kSuffixChars);
        const QdosFile file{be16(p + 12), be16(p + 10)};
        if (!read_rib(source, *head, file.first_sector, e)) {
            continue;  // A damaged file does not hide the others.
        }
        volume.records_.push_back({std::move(e), file, {}});
    }
    std::sort(volume.records_.begin(), volume.records_.end(),
              /// Compares the names of two records.
              [](const auto& a, const auto& b) { return a.entry.name < b.entry.name; });
    for (usize i = 0; i < volume.records_.size(); ++i) {
        volume.records_[i].entry.id = i + 1;
    }
    return volume;
}

/// Gives the files of the root.
Result<std::vector<Entry>> QdosVolume::list(const Entry& folder) {
    if (!folder.folder || folder.id != 0) {
        return fail(ErrorCode::invalid_argument, "A Fairlight disk has only its root folder");
    }
    return all_entries();
}

/// Checks the texts of the ID, then adds the files.
Result<std::vector<u8>> make_qdos_image(std::span<const QdosNewFile> files, const QdosDiskOptions& options) {
    if (!valid_text(options.label, kNameChars) || !valid_text(options.user, kUserChars) ||
        !valid_text(options.date, kDateChars)) {
        return fail(ErrorCode::invalid_argument,
                    "The name of a Fairlight disk has at most 8 characters, and the name of the user at most 20");
    }
    QdosImage image(options);
    for (const auto& file : files) {
        if (auto added = image.add(file); !added.ok()) {
            return added.error();
        }
    }
    return image.take();
}

}  // namespace dc::fs
