// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/minidisc/titles.hpp>
#include <deckcast/minidisc/utoc.hpp>

#include <algorithm>
#include <string>
#include <vector>

namespace dc::minidisc {
namespace {

// Offsets in a UTOC sector.
constexpr usize signature_offset = 0x0C;    // Sector 0: u16 signature.
constexpr usize nonempty_offset = 0x0E;     // Sector 0: not 0 when the disc has tracks.
constexpr usize track_count_offset = 0x0F;  // Sector 0: number of tracks.
constexpr usize free_slot_offset = 0x1F;    // First free slot of the table.
constexpr usize map_offset = 0x20;          // 256 one-byte slots.
constexpr usize table_offset = 0x120;       // 256 entries of 8 bytes.
constexpr usize entry_size = 8;
constexpr s32 slot_count = 256;

/// Gives the 8 bytes of entry slot of a sector.
std::span<const u8> entry(std::span<const u8> sector, s32 slot) {
    return sector.subspan(table_offset + static_cast<usize>(slot) * entry_size, entry_size);
}

/// Checks that a sector has the UTOC size.
Result<void> check_size(std::span<const u8> sector, const char* name) {
    if (sector.size() != utoc_sector_size) {
        return fail(ErrorCode::parse, std::string("UTOC ") + name + " is " + std::to_string(sector.size()) +
                                          " bytes, not " + std::to_string(utoc_sector_size) + ".");
    }
    return {};
}

/// Follows the link bytes of a chain from slot and gives the slots in order. It stops at a link
/// to a slot that the chain already has, and adds a warning.
std::vector<s32> follow_chain(std::span<const u8> sector, s32 slot, std::vector<std::string>& warnings) {
    std::vector<s32> chain;
    std::vector<bool> seen(slot_count, false);
    while (slot != 0) {
        if (seen[static_cast<usize>(slot)]) {
            warnings.push_back("A UTOC chain has a loop at slot " + std::to_string(slot) + ".");
            break;
        }
        seen[static_cast<usize>(slot)] = true;
        chain.push_back(slot);
        slot = entry(sector, slot)[7];
    }
    return chain;
}

/// Converts a number from 0 to 99 to BCD.
u8 to_bcd(s32 value) {
    return static_cast<u8>(((value / 10) % 10) << 4 | (value % 10));
}

/// Converts a BCD byte to a number.
s32 from_bcd(u8 value) {
    return (value >> 4) * 10 + (value & 0x0F);
}

/// Makes a sector from base, or a zero sector when base does not have the UTOC size.
std::vector<u8> start_sector(std::span<const u8> base) {
    if (base.size() == utoc_sector_size) {
        return {base.begin(), base.end()};
    }
    return std::vector<u8>(utoc_sector_size, 0);
}

/// Clears the map and the table of a sector.
void clear_tables(std::vector<u8>& sector) {
    std::fill(sector.begin() + map_offset, sector.end(), u8{0});
}

/// Writes one fragment entry at slot.
void put_fragment(std::vector<u8>& sector, s32 slot, const Fragment& fragment, s32 link) {
    const usize at = table_offset + static_cast<usize>(slot) * entry_size;
    const auto start = pack_address(fragment.start);
    const auto end = pack_address(fragment.end);
    std::copy(start.begin(), start.end(), sector.begin() + static_cast<std::ptrdiff_t>(at));
    sector[at + 3] = fragment.mode;
    std::copy(end.begin(), end.end(), sector.begin() + static_cast<std::ptrdiff_t>(at + 4));
    sector[at + 7] = static_cast<u8>(link);
}

/// Writes a chain of fragments from slot next_slot, and gives the first slot (0 for no fragment).
s32 put_chain(std::vector<u8>& sector, const std::vector<Fragment>& fragments, s32& next_slot) {
    if (fragments.empty()) {
        return 0;
    }
    const s32 first = next_slot;
    for (usize i = 0; i < fragments.size(); ++i) {
        const s32 slot = next_slot++;
        const s32 link = (i + 1 < fragments.size()) ? next_slot : 0;
        put_fragment(sector, slot, fragments[i], link);
    }
    return first;
}

/// Writes a title as a chain of 7-character cells from next_slot, and gives the first slot.
s32 put_title(std::vector<u8>& sector, const std::string& title, s32& next_slot) {
    const s32 cells = title_cells(title.size());
    if (cells == 0) {
        return 0;
    }
    const s32 first = next_slot;
    for (s32 i = 0; i < cells; ++i) {
        const s32 slot = next_slot++;
        const usize at = table_offset + static_cast<usize>(slot) * entry_size;
        const usize from = static_cast<usize>(i) * title_cell_chars;
        const usize count = std::min<usize>(title_cell_chars, title.size() - from);
        std::copy_n(title.begin() + static_cast<std::ptrdiff_t>(from), count,
                    sector.begin() + static_cast<std::ptrdiff_t>(at));
        sector[at + 7] = static_cast<u8>(i + 1 < cells ? next_slot : 0);
    }
    return first;
}

/// Writes a date cell at slot.
void put_date(std::vector<u8>& sector, s32 slot, const RecordDate& date) {
    const usize at = table_offset + static_cast<usize>(slot) * entry_size;
    sector[at + 0] = to_bcd(date.year);
    sector[at + 1] = to_bcd(date.month);
    sector[at + 2] = to_bcd(date.day);
    sector[at + 3] = to_bcd(date.hour);
    sector[at + 4] = to_bcd(date.minute);
    sector[at + 5] = to_bcd(date.second);
    sector[at + 6] = static_cast<u8>(date.signature >> 8);
    sector[at + 7] = static_cast<u8>(date.signature & 0xFF);
}

/// Reads a date cell at slot.
RecordDate get_date(std::span<const u8> sector, s32 slot) {
    const auto bytes = entry(sector, slot);
    RecordDate date;
    date.year = from_bcd(bytes[0]);
    date.month = from_bcd(bytes[1]);
    date.day = from_bcd(bytes[2]);
    date.hour = from_bcd(bytes[3]);
    date.minute = from_bcd(bytes[4]);
    date.second = from_bcd(bytes[5]);
    date.signature = static_cast<u16>(bytes[6] << 8 | bytes[7]);
    return date;
}

/// Reads the title chain that starts at slot.
std::string get_title(std::span<const u8> sector, s32 slot, std::vector<std::string>& warnings) {
    std::string title;
    for (const s32 cell : follow_chain(sector, slot, warnings)) {
        const auto bytes = entry(sector, cell);
        for (usize i = 0; i < static_cast<usize>(title_cell_chars); ++i) {
            if (bytes[i] == 0) {
                break;
            }
            title += static_cast<char>(bytes[i]);
        }
    }
    return title;
}

}  // namespace

/// Makes the 3 bytes of a disc address.
std::array<u8, 3> pack_address(const DiscAddress& address) noexcept {
    const u32 cluster = static_cast<u32>(address.cluster) & 0x3FFF;
    const u32 sector = static_cast<u32>(address.sector) & 0x3F;
    const u32 unit = static_cast<u32>(address.unit) & 0x0F;
    return {static_cast<u8>(cluster >> 6), static_cast<u8>((cluster & 0x3F) << 2 | sector >> 4),
            static_cast<u8>((sector & 0x0F) << 4 | unit)};
}

/// Reads the 3 bytes of a disc address.
DiscAddress unpack_address(std::span<const u8, 3> bytes) noexcept {
    DiscAddress address;
    address.cluster = bytes[0] << 6 | bytes[1] >> 2;
    address.sector = (bytes[1] & 0x03) << 4 | bytes[2] >> 4;
    address.unit = bytes[2] & 0x0F;
    return address;
}

/// Gives the address of a count of sound units from the start of the disc.
DiscAddress address_from_linear(s64 units) noexcept {
    DiscAddress address;
    address.unit = static_cast<s32>(units % units_per_sector);
    const s64 sectors = units / units_per_sector;
    address.sector = static_cast<s32>(sectors % sectors_per_cluster);
    address.cluster = static_cast<s32>(sectors / sectors_per_cluster);
    return address;
}

/// Gives the number of sound units in the fragment.
s64 UtocTrack::units() const noexcept {
    s64 total = 0;
    for (const Fragment& fragment : fragments) {
        total += fragment.units();
    }
    return total;
}

/// Reads UTOC sector 0 into utoc: the signature, the tracks and the free list.
Result<void> parse_utoc0(std::span<const u8> sector, Utoc& utoc) {
    if (auto size = check_size(sector, "sector 0"); !size) {
        return size;
    }
    utoc.signature = static_cast<u16>(sector[signature_offset] << 8 | sector[signature_offset + 1]);
    const s32 track_count = sector[track_count_offset];
    utoc.tracks.resize(static_cast<usize>(track_count));
    auto read_chain = [&](s32 first) {
        std::vector<Fragment> fragments;
        for (const s32 slot : follow_chain(sector, first, utoc.warnings)) {
            const auto bytes = entry(sector, slot);
            Fragment fragment;
            fragment.start = unpack_address(bytes.subspan<0, 3>());
            fragment.mode = bytes[3];
            fragment.end = unpack_address(bytes.subspan<4, 3>());
            fragments.push_back(fragment);
        }
        return fragments;
    };
    utoc.free_list = read_chain(sector[map_offset]);
    for (s32 track = 1; track <= track_count; ++track) {
        const s32 slot = sector[map_offset + static_cast<usize>(track)];
        if (slot == 0) {
            return fail(ErrorCode::parse, "UTOC sector 0 gives no fragment for track " + std::to_string(track) + ".");
        }
        utoc.tracks[static_cast<usize>(track - 1)].fragments = read_chain(slot);
    }
    return {};
}

/// Reads UTOC sector 1 into utoc: the disc title and the track titles.
Result<void> parse_utoc1(std::span<const u8> sector, Utoc& utoc) {
    if (auto size = check_size(sector, "sector 1"); !size) {
        return size;
    }
    utoc.disc_title = get_title(sector, sector[map_offset], utoc.warnings);
    for (usize track = 1; track <= utoc.tracks.size() && track < static_cast<usize>(slot_count); ++track) {
        utoc.tracks[track - 1].title = get_title(sector, sector[map_offset + track], utoc.warnings);
    }
    return {};
}

/// Reads UTOC sector 2 into utoc: the recording dates.
Result<void> parse_utoc2(std::span<const u8> sector, Utoc& utoc) {
    if (auto size = check_size(sector, "sector 2"); !size) {
        return size;
    }
    if (const s32 slot = sector[map_offset]; slot != 0) {
        utoc.disc_date = get_date(sector, slot);
    }
    for (usize track = 1; track <= utoc.tracks.size() && track < static_cast<usize>(slot_count); ++track) {
        if (const s32 slot = sector[map_offset + track]; slot != 0) {
            utoc.tracks[track - 1].date = get_date(sector, slot);
        }
    }
    return {};
}

/// Reads the three sectors in one call.
Result<Utoc> parse_utoc(std::span<const u8> sector0, std::span<const u8> sector1, std::span<const u8> sector2) {
    Utoc utoc;
    if (auto r = parse_utoc0(sector0, utoc); !r) {
        return r.error();
    }
    if (auto r = parse_utoc1(sector1, utoc); !r) {
        return r.error();
    }
    if (auto r = parse_utoc2(sector2, utoc); !r) {
        return r.error();
    }
    return utoc;
}

/// Makes UTOC sector 0.
Result<std::vector<u8>> make_utoc0(const Utoc& utoc, std::span<const u8> base) {
    if (utoc.tracks.size() > 255) {
        return fail(ErrorCode::invalid_argument, "A MiniDisc has at most 255 tracks.");
    }
    usize fragments = utoc.free_list.size();
    for (const UtocTrack& track : utoc.tracks) {
        if (track.fragments.empty()) {
            return fail(ErrorCode::invalid_argument, "Each track of the UTOC needs at least one fragment.");
        }
        fragments += track.fragments.size();
    }
    if (fragments > 255) {
        return fail(ErrorCode::invalid_argument,
                    "The UTOC has room for 255 fragments, and the disc needs " + std::to_string(fragments) + ".");
    }
    std::vector<u8> sector = start_sector(base);
    clear_tables(sector);
    sector[signature_offset] = static_cast<u8>(utoc.signature >> 8);
    sector[signature_offset + 1] = static_cast<u8>(utoc.signature & 0xFF);
    sector[nonempty_offset] = utoc.tracks.empty() ? 0 : 1;
    sector[track_count_offset] = static_cast<u8>(utoc.tracks.size());
    s32 next_slot = 1;
    sector[map_offset] = static_cast<u8>(put_chain(sector, utoc.free_list, next_slot));
    for (usize i = 0; i < utoc.tracks.size(); ++i) {
        sector[map_offset + i + 1] = static_cast<u8>(put_chain(sector, utoc.tracks[i].fragments, next_slot));
    }
    sector[free_slot_offset] = static_cast<u8>(next_slot < slot_count ? next_slot : 0);
    return sector;
}

/// Makes UTOC sector 1.
Result<std::vector<u8>> make_utoc1(const Utoc& utoc, std::span<const u8> base) {
    if (utoc.tracks.size() > 255) {
        return fail(ErrorCode::invalid_argument, "A MiniDisc has at most 255 tracks.");
    }
    std::vector<std::string> titles;
    titles.reserve(utoc.tracks.size());
    for (const UtocTrack& track : utoc.tracks) {
        titles.push_back(track.title);
    }
    const TitleBudget budget = title_budget(utoc.disc_title, titles);
    if (!budget.fits) {
        return fail(ErrorCode::invalid_argument,
                    "The titles need " + std::to_string(budget.cells_used) + " title cells, and a MiniDisc has 255.");
    }
    if (!is_half_width(utoc.disc_title) ||
        !std::all_of(titles.begin(), titles.end(), [](const std::string& t) { return is_half_width(t); })) {
        return fail(ErrorCode::invalid_argument, "UTOC sector 1 takes printable ASCII titles only. Use half_width().");
    }
    std::vector<u8> sector = start_sector(base);
    clear_tables(sector);
    s32 next_slot = 1;
    sector[map_offset] = static_cast<u8>(put_title(sector, utoc.disc_title, next_slot));
    for (usize i = 0; i < titles.size(); ++i) {
        sector[map_offset + i + 1] = static_cast<u8>(put_title(sector, titles[i], next_slot));
    }
    sector[free_slot_offset] = static_cast<u8>(next_slot < slot_count ? next_slot : 0);
    return sector;
}

/// Makes UTOC sector 2.
Result<std::vector<u8>> make_utoc2(const Utoc& utoc, std::span<const u8> base) {
    if (utoc.tracks.size() > 255) {
        return fail(ErrorCode::invalid_argument, "A MiniDisc has at most 255 tracks.");
    }
    std::vector<u8> sector = start_sector(base);
    clear_tables(sector);
    s32 next_slot = 1;
    if (utoc.disc_date) {
        put_date(sector, next_slot, *utoc.disc_date);
        sector[map_offset] = static_cast<u8>(next_slot++);
    }
    for (usize i = 0; i < utoc.tracks.size(); ++i) {
        if (utoc.tracks[i].date) {
            put_date(sector, next_slot, *utoc.tracks[i].date);
            sector[map_offset + i + 1] = static_cast<u8>(next_slot++);
        }
    }
    sector[free_slot_offset] = static_cast<u8>(next_slot < slot_count ? next_slot : 0);
    return sector;
}

}  // namespace dc::minidisc
