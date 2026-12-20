// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "flux_sides.hpp"

#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/scp.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>

namespace dc::fs {
namespace {

/// The bytes of the header.
constexpr usize kHeaderBytes = 0x10;
/// The entries of the track table.
constexpr u32 kTrackSlots = 168;
/// The offset of the track table when the extended flag is set.
constexpr usize kExtendedTable = 0x80;
/// The bytes of the footer, with "FPCS".
constexpr usize kFooterBytes = 0x30;
/// The ticks that a flux value of 0 adds to the next value.
constexpr u64 kOverflow = 0x10000;

/// Reads a little-endian 16-bit value.
u32 le16(const u8* p) noexcept {
    return u32{p[0]} | (u32{p[1]} << 8U);
}

/// Reads a little-endian 32-bit value.
u32 le32(const u8* p) noexcept {
    return u32{p[0]} | (u32{p[1]} << 8U) | (u32{p[2]} << 16U) | (u32{p[3]} << 24U);
}

/// Writes a little-endian 32-bit value at an offset.
void set32(std::vector<u8>& out, usize at, u32 v) {
    for (u32 i = 0; i < 4; ++i) {
        out[at + i] = static_cast<u8>(v >> (8 * i));
    }
}

/// Gives the 32-bit sum of the bytes from offset 10h.
u32 checksum(std::span<const u8> bytes) noexcept {
    u32 sum = 0;
    for (usize i = kHeaderBytes; i < bytes.size(); ++i) {
        sum += bytes[i];
    }
    return sum;
}

/// Reads a footer string: a little-endian 16-bit length and the UTF-8 bytes. It gives an empty string for offset 0
/// or a string that is not in the file.
std::string footer_string(std::span<const u8> bytes, u32 offset) {
    if (offset == 0 || usize{offset} + 2 > bytes.size()) {
        return {};
    }
    const u32 length = le16(bytes.data() + offset);
    if (usize{offset} + 2 + length > bytes.size()) {
        return {};
    }
    return {reinterpret_cast<const char*>(bytes.data() + offset + 2), length};
}

/// Reads the footer, when the file ends with "FPCS".
void read_footer(std::span<const u8> bytes, ScpImage& image) {
    if (bytes.size() < kHeaderBytes + kFooterBytes ||
        std::string_view(reinterpret_cast<const char*>(bytes.data() + bytes.size() - 4), 4) != "FPCS") {
        return;
    }
    const u8* f = bytes.data() + bytes.size() - kFooterBytes;
    const auto maker = footer_string(bytes, le32(f));
    const auto model = footer_string(bytes, le32(f + 4));
    image.drive = maker.empty() || model.empty() ? maker + model : maker + " " + model;
    image.application = footer_string(bytes, le32(f + 0x10));
}

/// Converts the flux of a track to 25 ns ticks. The time is kept from the start, so rounding does not add up.
std::vector<u64> to_scp_ticks(const FluxTrack& track) {
    std::vector<u64> out;
    out.reserve(track.flux.size());
    const double scale = track.sample_freq == 0 ? 1.0 : double{kScpBaseClock} / track.sample_freq;
    u64 time = 0;
    u64 done = 0;
    for (const u32 f : track.flux) {
        time += f;
        const auto now = static_cast<u64>(std::llround(static_cast<double>(time) * scale));
        out.push_back(std::max<u64>(now - std::min(now, done), 1));
        done = std::max(now, done + 1);
    }
    return out;
}

/// The flux of one revolution, in 25 ns ticks.
struct Revolution {
    u64 time{0};            ///< The ticks from index to index.
    std::vector<u64> flux;  ///< The intervals.
};

/// Cuts the flux of a track at its index pulses. The flux before the first pulse is dropped. The flux after the last
/// pulse is a revolution when it is at least half as long as the one before (or when there is only one pulse).
std::vector<Revolution> revolutions(const FluxTrack& track) {
    std::vector<Revolution> revs;
    if (track.index.empty()) {
        return revs;
    }
    const auto ticks = to_scp_ticks(track);
    const double scale = track.sample_freq == 0 ? 1.0 : double{kScpBaseClock} / track.sample_freq;
    std::vector<u64> pulses;  // The pulse times in 25 ns ticks.
    u64 at = 0;
    for (const u32 i : track.index) {
        at += i;
        pulses.push_back(static_cast<u64>(std::llround(static_cast<double>(at) * scale)));
    }
    u64 time = 0;
    usize next = 0;
    Revolution* current = nullptr;
    for (const u64 f : ticks) {
        time += f;
        while (next < pulses.size() && time > pulses[next]) {
            revs.emplace_back();
            current = &revs.back();
            ++next;
        }
        if (current != nullptr) {
            current->flux.push_back(f);
            current->time += f;
        }
    }
    if (revs.size() >= 2 && revs.back().time * 2 < revs[revs.size() - 2].time) {
        revs.pop_back();
    }
    return revs;
}

}  // namespace

/// Checks the three signature bytes.
bool is_scp(std::span<const u8> bytes) noexcept {
    return bytes.size() >= 3 && bytes[0] == 'S' && bytes[1] == 'C' && bytes[2] == 'P';
}

/// Compares the extension without case.
bool is_scp_file(const std::filesystem::path& file) {
    std::string ext = file.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   /// Makes a letter small.
                   [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    return ext == ".scp";
}

/// Names the disk types of the specification.
std::string scp_disk_type_name(u8 disk_type) {
    switch (disk_type) {
        case 0x00: return "Commodore 64";
        case 0x04: return "Amiga";
        case 0x08: return "Amiga HD";
        case 0x10: return "Atari FM single sided";
        case 0x11: return "Atari FM double sided";
        case 0x12: return "Atari FM extended";
        case 0x14: return "Atari ST single sided";
        case 0x15: return "Atari ST double sided";
        case 0x16: return "Atari ST single sided HD";
        case 0x17: return "Atari ST double sided HD";
        case 0x20: return "Apple II";
        case 0x21: return "Apple II Pro";
        case 0x24: return "Apple 400 KB";
        case 0x25: return "Apple 800 KB";
        case 0x26: return "Apple 1.44 MB";
        case 0x30: return "PC 360 KB";
        case 0x31: return "PC 720 KB";
        case 0x32: return "PC 1.2 MB";
        case 0x33: return "PC 1.44 MB";
        case 0x40: return "TRS-80 SSSD";
        case 0x41: return "TRS-80 SSDD";
        case 0x42: return "TRS-80 DSSD";
        case 0x43: return "TRS-80 DSDD";
        case 0x50: return "TI-99/4A";
        case 0x60: return "Roland D-20";
        case 0x70: return "Amstrad CPC";
        case 0x80: return "Other 360 KB";
        case 0x81: return "Other 1.2 MB";
        case 0x84: return "Other 720 KB";
        case 0x85: return "Other 1.44 MB";
        case 0xE0: return "Tape GCR1";
        case 0xE1: return "Tape GCR2";
        case 0xE2: return "Tape MFM";
        case 0xF0: return "Hard disk MFM";
        case 0xF1: return "Hard disk RLL";
        default: break;
    }
    char text[16];
    std::snprintf(text, sizeof(text), "type %02Xh", static_cast<unsigned>(disk_type));
    return text;
}

/// Reads the header, the track table, each track and the footer.
Result<ScpImage> decode_scp(std::span<const u8> bytes) {
    if (bytes.size() < kHeaderBytes || !is_scp(bytes)) {
        return fail(ErrorCode::parse, "The file is not an SCP image");
    }
    ScpImage image;
    image.version = bytes[3];
    image.disk_type = bytes[4];
    image.revolutions = bytes[5];
    image.flags = bytes[8];
    image.heads = bytes[0x0A];
    image.resolution = bytes[0x0B];
    if (bytes[9] != 0) {
        return fail(ErrorCode::parse, "The SCP image does not have 16-bit flux values");
    }
    if (image.revolutions == 0) {
        return fail(ErrorCode::parse, "The SCP image has no revolutions");
    }
    const u32 stored = le32(bytes.data() + 12);
    if ((image.flags & kScpWritable) == 0 && stored != 0) {
        image.checksum_ok = stored == checksum(bytes);
    }
    const usize table = (image.flags & kScpExtended) != 0 ? kExtendedTable : kHeaderBytes;
    if (table + usize{kTrackSlots} * 4 > bytes.size()) {
        return fail(ErrorCode::parse, "The SCP image ends in its track table");
    }
    const u32 sample_freq = kScpBaseClock / (u32{image.resolution} + 1);
    for (u32 n = 0; n < kTrackSlots; ++n) {
        const usize at = le32(bytes.data() + table + usize{n} * 4);
        if (at == 0) {
            continue;
        }
        const usize header = 4 + usize{image.revolutions} * 12;
        if (at + header > bytes.size() || bytes[at] != 'T' || bytes[at + 1] != 'R' || bytes[at + 2] != 'K') {
            return fail(ErrorCode::parse, "The SCP image has a bad track header for track " + std::to_string(n));
        }
        FluxTrack track;
        track.sample_freq = sample_freq;
        u64 previous = 0;
        for (u32 r = 0; r < image.revolutions; ++r) {
            const u8* e = bytes.data() + at + 4 + usize{r} * 12;
            const usize count = le32(e + 4);
            const usize data = at + le32(e + 8);
            if (data < at || count > bytes.size() || data + count * 2 > bytes.size()) {
                return fail(ErrorCode::parse, "The flux of track " + std::to_string(n) + " is not in the SCP image");
            }
            // An index pulse at the start of each revolution: the first at the start of the flux, the next ones
            // after the flux of the revolution before.
            track.index.push_back(static_cast<u32>(std::min<u64>(previous, 0xFFFFFFFFU)));
            previous = 0;
            u64 carry = 0;
            track.flux.reserve(track.flux.size() + count);
            for (usize i = 0; i < count; ++i) {
                const u32 v = (u32{bytes[data + i * 2]} << 8U) | bytes[data + i * 2 + 1];
                if (v == 0) {
                    carry += kOverflow;
                    continue;
                }
                const u64 f = carry + v;
                carry = 0;
                track.flux.push_back(static_cast<u32>(std::min<u64>(f, 0xFFFFFFFFU)));
                previous += f;
            }
        }
        image.tracks.emplace(n, std::move(track));
    }
    if ((image.flags & kScpFooter) != 0) {
        read_footer(bytes, image);
    }
    return image;
}

/// Writes the header, the track table and each track; then sets the checksum.
Result<std::vector<u8>> encode_scp(std::span<const FluxTrack> tracks, u32 heads, u8 disk_type) {
    if (heads == 0 || heads > 2) {
        return fail(ErrorCode::invalid_argument, "An SCP image has one or two heads");
    }
    if (tracks.empty() || tracks.size() > kTrackSlots / 2 * heads) {
        return fail(ErrorCode::invalid_argument, "An SCP image holds 1 to 84 cylinders");
    }
    std::vector<std::vector<Revolution>> sides;
    sides.reserve(tracks.size());
    usize revs = 255;
    for (const auto& t : tracks) {
        sides.push_back(revolutions(t));
        revs = std::min(revs, sides.back().size());
    }
    if (revs == 0) {
        return fail(ErrorCode::invalid_argument, "Each track of an SCP image needs an index pulse");
    }
    /// Gives the track number of a side: the side itself for two heads, twice the cylinder for one head.
    const auto number = [heads](usize side) { return static_cast<u32>(heads == 2 ? side : side * 2); };
    std::vector<u8> out(kHeaderBytes + usize{kTrackSlots} * 4, 0);
    out[0] = 'S';
    out[1] = 'C';
    out[2] = 'P';
    out[3] = 0x25;
    out[4] = disk_type;
    out[5] = static_cast<u8>(revs);
    out[6] = static_cast<u8>(number(0));
    out[7] = static_cast<u8>(number(tracks.size() - 1));
    out[8] = kScpIndex | kScpOtherDevice;
    out[0x0A] = static_cast<u8>(heads == 2 ? 0 : 1);
    for (usize s = 0; s < sides.size(); ++s) {
        const usize at = out.size();
        set32(out, kHeaderBytes + usize{number(s)} * 4, static_cast<u32>(at));
        out.push_back('T');
        out.push_back('R');
        out.push_back('K');
        out.push_back(static_cast<u8>(number(s)));
        const usize entries = out.size();
        out.resize(out.size() + revs * 12);
        for (usize r = 0; r < revs; ++r) {
            const auto& rev = sides[s][r];
            const usize data = out.size();
            for (const u64 f : rev.flux) {
                // Each 0 adds 65536 ticks. A multiple of 65536 loses one tick, because a value of 0 cannot end it.
                u64 zeros = f >> 16U;
                u64 rest = f & 0xFFFFU;
                if (rest == 0) {
                    --zeros;
                    rest = 0xFFFF;
                }
                out.insert(out.end(), static_cast<usize>(zeros * 2), u8{0});
                out.push_back(static_cast<u8>(rest >> 8U));
                out.push_back(static_cast<u8>(rest));
            }
            set32(out, entries + r * 12, static_cast<u32>(std::min<u64>(rev.time, 0xFFFFFFFFU)));
            set32(out, entries + r * 12 + 4, static_cast<u32>((out.size() - data) / 2));
            set32(out, entries + r * 12 + 8, static_cast<u32>(data - at));
        }
    }
    set32(out, 12, checksum(out));
    return out;
}

/// Picks the PC type from the sectors and the cylinders.
u8 scp_pc_disk_type(const FloppyTrackGeometry& g) noexcept {
    const u64 bytes = u64{g.cylinders} * g.heads * g.sectors * g.sector_bytes;
    switch (bytes) {
        case 368640: return 0x30;
        case 737280: return 0x31;
        case 1228800: return 0x32;
        case 1474560: return 0x33;
        default: return 0x80;
    }
}

/// Gives each track as a side whose head is the low bit of its number.
Result<FloppyReport> read_scp_image(const ScpImage& image, const std::atomic<bool>* cancel) {
    std::vector<detail::FluxSide> sides;
    sides.reserve(image.tracks.size());
    for (const auto& [n, track] : image.tracks) {
        /// Gives the flux of the track (the side loads it from the decoded image).
        sides.push_back({n % 2, [&track]() -> Result<FluxTrack> { return track; }, n / 2});
    }
    return detail::read_flux_sides(sides, "SCP image", cancel);
}

/// Encodes the MFM flux at 25 ns and writes the file.
Result<std::vector<u8>> save_scp_image(const FloppyTrackGeometry& geometry, std::span<const u8> image) {
    auto tracks = detail::mfm_flux_tracks(geometry, image, kScpBaseClock, 2);
    if (!tracks.ok()) {
        return tracks.error();
    }
    return encode_scp(tracks.value(), geometry.heads, scp_pc_disk_type(geometry));
}

/// Reads the file, decodes it and keeps the sectors in memory.
Result<std::unique_ptr<BlockSource>> open_scp_source(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open the SCP image " + file.filename().string());
    }
    const std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto scp = decode_scp(bytes);
    if (!scp.ok()) {
        return scp.error();
    }
    auto report = read_scp_image(scp.value());
    if (!report.ok()) {
        return report.error();
    }
    if (report.value().image.empty()) {
        return fail(ErrorCode::parse, "The SCP image has no sectors");
    }
    auto& image = report.value().image;
    const u32 block = image.size() % 512 == 0 ? 512 : (image.size() % 256 == 0 ? 256 : 128);
    return std::unique_ptr<BlockSource>(std::make_unique<MemorySource>(std::move(image), block));
}

}  // namespace dc::fs
