// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/byte_order.hpp>
#include <deckcast/cd/drive.hpp>
#include <deckcast/cd/dvd_frame.hpp>
#include <deckcast/cd/game_disc.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <initializer_list>
#include <string_view>
#include <utility>

namespace dc::cd {

using endian::be16;
using endian::be24;
using endian::be32;
using endian::put_be32;

namespace {

constexpr usize sector_size = 2048;
constexpr std::chrono::milliseconds read_timeout{30000};

/// Makes a command.
/// @param bytes  The first bytes. The other bytes are zero.
/// @param size   The length of the command.
Cdb make_cdb(std::initializer_list<u8> bytes, usize size) noexcept {
    Cdb cdb;
    std::copy(bytes.begin(), bytes.end(), cdb.bytes.begin());
    cdb.size = size;
    return cdb;
}

/// Tells if a text has one of some parts.
bool has_any(std::string_view text, std::initializer_list<std::string_view> parts) noexcept {
    return std::any_of(parts.begin(), parts.end(),
                       /// Looks for one part.
                       [text](std::string_view part) { return text.find(part) != std::string_view::npos; });
}

// ---- Kreon ----------------------------------------------------------------------------------------------------------

/// The lock states of the Kreon firmware that Dub uses.
enum class KreonState : u8 {
    locked = 0,      ///< The drive shows only the video part of an Xbox disc.
    whole_disc = 2,  ///< The drive shows all sectors of the disc.
};

/// Reads the feature list of the Kreon firmware: words of 16 bits after the marks A55Ah and 5AA5h, and 0 at the end.
/// @return True when the firmware can show a whole Xbox or Xbox 360 disc.
bool kreon_can_unlock(Drive& drive) {
    std::array<u8, 26> list{};
    if (!drive.run(make_cdb({0xFF, 0x08, 0x01, 0x10}, 10), list, DataDirection::from_device).ok()) {
        return false;
    }
    // The sources do not give the byte order, but the marks show it.
    const bool big = be16(list, 0) == 0xA55A && be16(list, 2) == 0x5AA5;
    const bool little = be16(list, 0) == 0x5AA5 && be16(list, 2) == 0xA55A;
    if (!big && !little) {
        return false;
    }
    for (usize at = 4; at + 2 <= list.size(); at += 2) {
        const u16 word = big ? be16(list, at) : static_cast<u16>(list[at] | (list[at + 1] << 8U));
        if (word == 0x0101 || word == 0x0201) {
            return true;
        }
        if (word == 0) {
            break;
        }
    }
    return false;
}

/// Sets the lock state of the Kreon firmware and gives the number of sectors that the drive then shows.
Result<s32> set_kreon_state(Drive& drive, KreonState state) {
    if (auto set = drive.run(make_cdb({0xFF, 0x08, 0x01, 0x11, static_cast<u8>(state)}, 10), {}, DataDirection::none);
        !set.ok()) {
        return set.error();
    }
    // The first command after the change can fail with a unit attention.
    auto sectors = drive.read_capacity();
    for (int i = 0; i < 3 && !sectors.ok() && sectors.error().code == ErrorCode::conflict; ++i) {
        sectors = drive.read_capacity();
    }
    return sectors;
}

/// Reads the security sector. The firmware gives it in up to four steps, and the last step has the most data.
/// @return The 2048 bytes, or nothing when the drive refuses all steps.
std::vector<u8> read_kreon_security(Drive& drive) {
    std::vector<u8> best;
    for (const u8 step : {u8{0x01}, u8{0x03}, u8{0x05}, u8{0x07}}) {
        std::vector<u8> sector(sector_size);
        const auto cdb = make_cdb({0xAD, 0x00, 0xFF, 0x02, 0xFD, 0xFF, 0xFE, 0x00, 0x08, 0x00, step, 0xC0}, 12);
        if (drive.run(cdb, sector, DataDirection::from_device, read_timeout).ok()) {
            best = std::move(sector);
        }
    }
    return best;
}

/// Reads all sectors of an Xbox disc. The protected sectors come as zeros without a read, because each read of them
/// fails after a long time. The drive goes back to the locked state at the end.
class KreonReader final : public DiscReader {
public:
    /// Makes a reader of an unlocked drive.
    /// @param drive  The drive.
    /// @param blank  The protected sectors, in order.
    KreonReader(Drive& drive, std::vector<SectorRange> blank)
        : drive_(drive), sectors_(drive), blank_(std::move(blank)) {}

    KreonReader(const KreonReader&) = delete;
    KreonReader& operator=(const KreonReader&) = delete;

    /// Locks the drive again, so that it reads the next disc as a usual drive does.
    ~KreonReader() override { (void)set_kreon_state(drive_, KreonState::locked); }

    /// Reads the sectors between the protected parts.
    [[nodiscard]] Result<void> read_data(s32 lba, u32 count, std::span<u8> out) override {
        if (out.size() < usize{count} * sector_size) {
            return fail(ErrorCode::invalid_argument, "The buffer is too small for the sectors");
        }
        const s32 end = lba + static_cast<s32>(count);
        s32 at = lba;
        /// Gives the part of the buffer for some sectors.
        const auto part = [&](s32 first, s32 last) {
            return out.subspan(static_cast<usize>(first - lba) * sector_size,
                               static_cast<usize>(last - first) * sector_size);
        };
        for (const auto& range : blank_) {
            if (range.end <= at || range.first >= end) {
                continue;
            }
            const s32 first = std::max(range.first, at);
            if (first > at) {
                if (auto ok = sectors_.read_data(at, static_cast<u32>(first - at), part(at, first)); !ok.ok()) {
                    return ok;
                }
            }
            at = std::min(range.end, end);
            const auto zeros = part(first, at);
            std::fill(zeros.begin(), zeros.end(), u8{0});
        }
        return at < end ? sectors_.read_data(at, static_cast<u32>(end - at), part(at, end)) : Result<void>{};
    }

private:
    Drive& drive_;
    DriveReader sectors_;
    std::vector<SectorRange> blank_;
};

/// Unlocks a Kreon drive and compares the size of the disc. An Xbox disc is larger in the unlocked state, and each
/// other disc keeps its size.
Result<std::optional<GameDisc>> open_kreon_disc(Drive& drive) {
    if (!kreon_can_unlock(drive)) {
        return std::optional<GameDisc>{};
    }
    const auto video = set_kreon_state(drive, KreonState::locked);
    const auto whole = set_kreon_state(drive, KreonState::whole_disc);
    if (!video.ok() || !whole.ok() || whole.value() <= video.value()) {
        (void)set_kreon_state(drive, KreonState::locked);
        return std::optional<GameDisc>{};
    }
    GameDisc disc;
    disc.sectors = whole.value();
    disc.kind = GameDiscKind::xbox_360;
    if (auto security = parse_xbox_security(read_kreon_security(drive), disc.sectors); security.ok()) {
        disc.kind = security.value().kind;
        disc.blank = std::move(security.value().ranges);
    } else {
        disc.note = "The drive did not give the list of protected sectors. These sectors show as read errors.";
    }
    disc.reader = std::make_unique<KreonReader>(drive, disc.blank);
    return std::optional<GameDisc>(std::move(disc));
}

// ---- LG GDR ---------------------------------------------------------------------------------------------------------

constexpr s32 block_sectors = static_cast<s32>(dvd_block_frames);
constexpr usize raw_block_bytes = dvd_block_frames * dvd_frame_bytes;
constexpr usize block_bytes = dvd_block_frames * sector_size;
constexpr s32 cache_blocks = 5;  ///< The blocks that the drive puts in its cache for one read.
constexpr int load_tries = 5;    ///< The times that the reader loads a block before it fails.

constexpr s32 gamecube_sectors = 712880;
constexpr s32 wii_sectors = 2294912;
constexpr s32 wii_two_layer_sectors = 4155840;

/// Reads the raw frames of a GameCube or Wii disc from the cache of an LG GDR drive. READ puts a block and the next
/// four blocks at the start of the cache, also when the drive cannot remove the scramble of the disc. A vendor command
/// then gives the bytes of the cache.
class GdrReader final : public DiscReader {
public:
    /// Makes a reader. Call set_disc() before a read after the first block.
    explicit GdrReader(Drive& drive)
        : drive_(drive), raw_(raw_block_bytes), scratch_(block_bytes), data_(block_bytes * cache_blocks) {}

    /// Sets the size of the disc.
    /// @param sectors     The number of sectors.
    /// @param layer_size  The number of sectors of the first layer. It is the same as sectors for one layer.
    void set_disc(s32 sectors, s32 layer_size) noexcept {
        sectors_ = sectors;
        layer_size_ = layer_size;
    }

    /// Reads the blocks of the sectors and copies the sectors.
    [[nodiscard]] Result<void> read_data(s32 lba, u32 count, std::span<u8> out) override {
        if (out.size() < usize{count} * sector_size) {
            return fail(ErrorCode::invalid_argument, "The buffer is too small for the sectors");
        }
        if (lba < 0 || static_cast<s64>(lba) + count > sectors_) {
            return fail(ErrorCode::invalid_argument, "The sectors are not on the disc");
        }
        const s32 end = lba + static_cast<s32>(count);
        for (s32 at = lba; at < end;) {
            const s32 block = at / block_sectors;
            if (auto ok = load(block); !ok.ok()) {
                return ok;
            }
            const s32 stop = std::min(end, (first_block_ + loaded_) * block_sectors);
            const auto from = static_cast<usize>(at - first_block_ * block_sectors) * sector_size;
            std::copy_n(data_.begin() + static_cast<ssize>(from), static_cast<usize>(stop - at) * sector_size,
                        out.begin() + static_cast<ssize>(static_cast<usize>(at - lba) * sector_size));
            at = stop;
        }
        return {};
    }

private:
    /// Puts a block in data_, with the blocks after it that the cache of the drive also has.
    Result<void> load(s32 block) {
        if (block >= first_block_ && block < first_block_ + loaded_) {
            return {};
        }
        loaded_ = 0;
        first_block_ = block;
        const s32 lba = block * block_sectors;
        for (int attempt = 0; attempt < load_tries && loaded_ == 0; ++attempt) {
            // A read at another place makes the drive start again at the beginning of its cache. A later attempt goes
            // farther away.
            const s32 step = attempt == 0 ? cache_blocks * block_sectors : 992;
            const s32 away = lba + step + block_sectors <= sectors_ ? lba + step : std::max(lba - 2 * step, 0);
            if (auto ok = cache(away); !ok.ok()) {
                return ok;
            }
            if (auto ok = cache(lba); !ok.ok()) {
                return ok;
            }
            while (loaded_ < cache_blocks && (block + loaded_) * block_sectors < sectors_) {
                auto got = take(loaded_);
                if (!got.ok()) {
                    return got.error();
                }
                if (!got.value()) {
                    break;
                }
                ++loaded_;
            }
        }
        if (loaded_ == 0) {
            return fail(ErrorCode::io, "The sectors from LBA " + std::to_string(lba) + " cannot be read");
        }
        return {};
    }

    /// Makes the drive put a block in its cache. The drive can report an error for the scramble of the disc, so only a
    /// failure of the connection counts. take() checks the bytes.
    Result<void> cache(s32 lba) {
        Cdb cdb = make_cdb({0xA8}, 12);
        put_be32(cdb.bytes.data() + 2, static_cast<u32>(lba));
        cdb.bytes[9] = static_cast<u8>(block_sectors);
        cdb.bytes[10] = 0x80;  // Streaming: the drive does not stop for an error.
        auto sent = drive_.transport().execute(cdb, scratch_, DataDirection::from_device, read_timeout);
        return sent.ok() ? Result<void>{} : Result<void>(sent.error());
    }

    /// Reads one block of the cache and decodes it into data_.
    /// @param index  The number of the block in the cache.
    /// @return False when the cache does not have the block, or when the block has an error.
    Result<bool> take(s32 index) {
        constexpr u32 cache_address = 0x80000000U;
        Cdb cdb = make_cdb({0xE7, 'H', 'I', 'T', 0x01}, 12);
        put_be32(cdb.bytes.data() + 6, cache_address + static_cast<u32>(index) * static_cast<u32>(raw_block_bytes));
        cdb.bytes[10] = static_cast<u8>(raw_block_bytes >> 8U);
        cdb.bytes[11] = static_cast<u8>(raw_block_bytes & 0xFFU);
        if (auto got = drive_.run(cdb, raw_, DataDirection::from_device, read_timeout); !got.ok()) {
            return got.error();
        }
        const s32 lba = (first_block_ + index) * block_sectors;
        for (s32 i = 0; i < block_sectors; ++i) {
            if (!is_sector(std::span<const u8>(raw_).subspan(static_cast<usize>(i) * dvd_frame_bytes), lba + i)) {
                return false;
            }
        }
        return decode_nintendo_block(raw_,
                                     std::span(data_).subspan(static_cast<usize>(index) * block_bytes, block_bytes));
    }

    /// Tells if a frame is a sector. The numbers of the second layer go from the outer edge to the center: they are the
    /// complement of the numbers of the first layer.
    [[nodiscard]] bool is_sector(std::span<const u8> frame, s32 lba) const noexcept {
        const auto id = parse_dvd_frame_id(frame);
        const bool layer1 = lba >= layer_size_;
        const s32 number = lba + dvd_first_psn - (layer1 ? 2 * (layer_size_ + dvd_first_psn) : 0);
        return id.layer1 == layer1 && id.number == (static_cast<u32>(number) & 0xFFFFFFU);
    }

    Drive& drive_;
    s32 sectors_{block_sectors};
    s32 layer_size_{block_sectors};
    s32 first_block_{0};
    s32 loaded_{0};
    std::vector<u8> raw_;
    std::vector<u8> scratch_;
    std::vector<u8> data_;
};

/// Tells if the drive refuses a sector because it is after the end of the disc.
bool after_disc_end(Drive& drive, s32 lba) {
    std::vector<u8> sector(sector_size);
    return !drive.read_data(lba, 1, sector).ok() && drive.last_sense().key == 5 && drive.last_sense().asc == 0x21;
}

/// Reads the number of sectors of the first layer from the physical format information of the disc.
/// @return 0 when the drive does not give it.
s32 first_layer_sectors(Drive& drive) {
    std::array<u8, 4 + 17> data{};
    const auto cdb = read_disc_structure_cdb(disc_structure::physical_format, 0, static_cast<u16>(data.size()));
    if (!drive.run(cdb, data, DataDirection::from_device, read_timeout).ok()) {
        return 0;
    }
    return static_cast<s32>(be24(data, 4 + 13)) - dvd_first_psn + 1;
}

/// Reads the first block from the cache and looks for the marks of a GameCube or Wii disc.
Result<std::optional<GameDisc>> open_gdr_disc(Drive& drive) {
    auto reader = std::make_unique<GdrReader>(drive);
    std::vector<u8> header(sector_size);
    if (!reader->read_data(0, 1, header).ok()) {
        return std::optional<GameDisc>{};
    }
    GameDisc disc;
    s32 layer = 0;
    if (be32(header, 0x18) == 0x5D1C9EA3U) {
        disc.kind = GameDiscKind::wii;
        disc.sectors = layer = wii_sectors;
        if (!after_disc_end(drive, wii_sectors + 100)) {
            disc.sectors = wii_two_layer_sectors;
            layer = first_layer_sectors(drive);
            if (layer <= 0 || layer >= disc.sectors || layer % block_sectors != 0) {
                return fail(ErrorCode::unsupported, "The drive does not give the size of the first layer of the disc");
            }
        }
    } else if (be32(header, 0x1C) == 0xC2339F3DU) {
        disc.kind = GameDiscKind::gamecube;
        disc.sectors = layer = gamecube_sectors;
    } else {
        return std::optional<GameDisc>{};
    }
    reader->set_disc(disc.sectors, layer);
    disc.reader = std::move(reader);
    return std::optional<GameDisc>(std::move(disc));
}

}  // namespace

/// Gives the name of the console.
const char* game_disc_name(GameDiscKind kind) noexcept {
    switch (kind) {
        case GameDiscKind::xbox: return "Xbox";
        case GameDiscKind::xbox_360: return "Xbox 360";
        case GameDiscKind::gamecube: return "GameCube";
        case GameDiscKind::wii: return "Wii";
    }
    return "";
}

/// Reads the entries that have protected sectors: the first 16 of an Xbox disc, and the entries 0 and 3 of an Xbox 360
/// disc. The end of the first layer tells the type of the disc.
Result<XboxSecurity> parse_xbox_security(std::span<const u8> sector, s32 sectors) {
    constexpr usize table_at = 0x661;
    constexpr usize entry_bytes = 9;
    if (sector.size() < sector_size) {
        return fail(ErrorCode::parse, "The security sector is too short");
    }
    XboxSecurity security;
    const auto layer_end = static_cast<s32>(be24(sector, 13));
    std::vector<usize> entries{0, 3};
    if (layer_end == 0x2033AF) {
        security.kind = GameDiscKind::xbox;
        entries.resize(16);
        for (usize i = 0; i < entries.size(); ++i) {
            entries[i] = i;
        }
    } else if (layer_end != 0x20339F && layer_end != 0x238E0F) {
        return fail(ErrorCode::parse, "The security sector is not from an Xbox disc");
    }
    /// Changes a sector number of the disc to an LBA. The numbers of the second layer are negative, with 24 bits.
    const auto to_lba = [&](usize at) {
        const auto number = static_cast<s32>(be24(sector, at));
        return number - dvd_first_psn + (number >= 0x800000 ? 2 * (layer_end + 1) - 0x1000000 : 0);
    };
    for (const usize i : entries) {
        const usize at = table_at + i * entry_bytes;
        const SectorRange range{to_lba(at + 3), to_lba(at + 6) + 1};
        if (range.first >= 0 && range.first < range.end && range.end <= sectors) {
            security.ranges.push_back(range);
        }
    }
    std::sort(security.ranges.begin(), security.ranges.end(),
              /// Compares the first sectors.
              [](const SectorRange& a, const SectorRange& b) { return a.first < b.first; });
    return security;
}

/// Uses the name of the drive to select the commands.
Result<std::optional<GameDisc>> open_game_disc(Drive& drive) {
    auto identity = drive.identity();
    if (!identity.ok()) {
        return identity.error();
    }
    if (auto profile = drive.current_profile(); profile.ok() && media_family(profile.value()) == MediaFamily::cd) {
        return std::optional<GameDisc>{};
    }
    const std::string name = identity.value().vendor + " " + identity.value().product;
    if (has_any(name, {"TSST", "SH-D16", "TS-H35"})) {
        return open_kreon_disc(drive);
    }
    if (has_any(name, {"GDR8082N", "GDR8161B", "GDR8162B", "GDR8163B", "GDR8164B"})) {
        return open_gdr_disc(drive);
    }
    return std::optional<GameDisc>{};
}

}  // namespace dc::cd
