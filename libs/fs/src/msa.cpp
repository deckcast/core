// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/msa.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <string>

namespace dc::fs {
namespace {

/// The mark of an MSA file.
constexpr u16 kMsaMark = 0x0E0F;
/// The bytes of the MSA header.
constexpr usize kHeaderBytes = 10;
/// The byte that starts a run.
constexpr u8 kRunMark = 0xE5;
/// The most sectors of a track that the reader takes (a track of an Atari ST floppy has 9 to 11, and a high-density
/// track 18 to 21).
constexpr u32 kMaxSectors = 64;
/// The most tracks that the reader takes.
constexpr u32 kMaxTracks = 256;

/// Reads a big-endian 16-bit value.
u16 be16(const u8* p) noexcept {
    return static_cast<u16>((p[0] << 8) | p[1]);
}

/// Reads a little-endian 16-bit value.
u16 le16(const u8* p) noexcept {
    return static_cast<u16>(p[0] | (p[1] << 8));
}

/// Puts a big-endian 16-bit value at the end of the bytes.
void put_be16(std::vector<u8>& out, u32 v) {
    out.push_back(static_cast<u8>(v >> 8));
    out.push_back(static_cast<u8>(v));
}

/// The fields of the MSA header.
struct Header {
    u32 sectors{0};  ///< The sectors of a track.
    u32 heads{0};    ///< The sides.
    u32 first{0};    ///< The first track.
    u32 last{0};     ///< The last track.
};

/// Reads and checks the header.
Result<Header> read_header(std::span<const u8> file) {
    if (file.size() < kHeaderBytes || be16(file.data()) != kMsaMark) {
        return fail(ErrorCode::parse, "The file is not an MSA image: the mark 0x0E0F is missing");
    }
    Header h;
    h.sectors = be16(file.data() + 2);
    const u32 sides = be16(file.data() + 4);
    h.first = be16(file.data() + 6);
    h.last = be16(file.data() + 8);
    if (h.sectors == 0 || h.sectors > kMaxSectors || sides > 1 || h.first > h.last || h.last >= kMaxTracks) {
        return fail(ErrorCode::parse, "The MSA header gives a geometry that is not valid");
    }
    h.heads = sides + 1;
    return h;
}

/// Encodes one track side with runs, or gives an empty result when the encoding is not smaller than the track.
std::vector<u8> encode_track(std::span<const u8> track) {
    std::vector<u8> out;
    out.reserve(track.size());
    usize i = 0;
    while (i < track.size()) {
        const u8 b = track[i];
        usize run = 1;
        while (i + run < track.size() && track[i + run] == b && run < 0xFFFF) {
            ++run;
        }
        if (run >= 4 || b == kRunMark) {
            out.push_back(kRunMark);
            out.push_back(b);
            put_be16(out, static_cast<u32>(run));
        } else {
            out.insert(out.end(), track.begin() + static_cast<std::ptrdiff_t>(i),
                       track.begin() + static_cast<std::ptrdiff_t>(i + run));
        }
        i += run;
        if (out.size() >= track.size()) {
            return {};
        }
    }
    return out;
}

}  // namespace

/// Checks the mark and the geometry of the header.
bool is_msa(std::span<const u8> file) noexcept {
    return read_header(file).ok();
}

/// Reads the header of the file and checks it.
bool is_msa_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    u8 header[kHeaderBytes] = {};
    if (!in.read(reinterpret_cast<char*>(header), sizeof header)) {
        return false;
    }
    return is_msa(header);
}

/// Decodes each block into its place in the image, from track 0.
Result<MsaDisk> decode_msa(std::span<const u8> file) {
    auto header = read_header(file);
    if (!header.ok()) {
        return header.error();
    }
    const auto& h = header.value();
    const usize track_bytes = static_cast<usize>(h.sectors) * kAtariSectorBytes;
    MsaDisk disk;
    disk.sectors_per_track = h.sectors;
    disk.heads = h.heads;
    disk.first_track = h.first;
    disk.last_track = h.last;
    disk.image.assign(track_bytes * h.heads * (h.last + 1), 0);
    usize at = kHeaderBytes;
    for (u32 track = h.first; track <= h.last; ++track) {
        for (u32 side = 0; side < h.heads; ++side) {
            if (at + 2 > file.size()) {
                return fail(ErrorCode::parse, "The MSA file ends before track " + std::to_string(track));
            }
            const usize length = be16(file.data() + at);
            at += 2;
            if (length > file.size() - at) {
                return fail(ErrorCode::parse, "The block of track " + std::to_string(track) + " runs past the file");
            }
            const auto block = file.subspan(at, length);
            at += length;
            u8* out = disk.image.data() + (static_cast<usize>(track) * h.heads + side) * track_bytes;
            if (length == track_bytes) {
                std::copy(block.begin(), block.end(), out);
                continue;
            }
            usize n = 0;
            usize i = 0;
            while (i < block.size()) {
                if (block[i] != kRunMark) {
                    if (n >= track_bytes) {
                        n = track_bytes + 1;
                        break;
                    }
                    out[n++] = block[i++];
                    continue;
                }
                if (i + 4 > block.size()) {
                    n = track_bytes + 1;
                    break;
                }
                const u8 b = block[i + 1];
                const usize run = be16(block.data() + i + 2);
                if (run > track_bytes - n) {
                    n = track_bytes + 1;
                    break;
                }
                std::fill(out + n, out + n + run, b);
                n += run;
                i += 4;
            }
            if (n != track_bytes) {
                return fail(ErrorCode::parse, "Track " + std::to_string(track) + " side " + std::to_string(side) +
                                                  " does not decode to a whole track");
            }
        }
    }
    return disk;
}

/// Writes the header, then each track side as a run-length block or as it is.
Result<std::vector<u8>> encode_msa(std::span<const u8> image, u32 sectors_per_track, u32 heads) {
    const usize track_bytes = static_cast<usize>(sectors_per_track) * kAtariSectorBytes;
    if (sectors_per_track == 0 || sectors_per_track > kMaxSectors || heads == 0 || heads > 2 || image.empty() ||
        image.size() % (track_bytes * heads) != 0) {
        return fail(ErrorCode::invalid_argument, "The image is not a whole number of tracks of an MSA geometry");
    }
    const usize tracks = image.size() / (track_bytes * heads);
    if (tracks > kMaxTracks) {
        return fail(ErrorCode::invalid_argument, "The image has more tracks than MSA holds");
    }
    std::vector<u8> out;
    out.reserve(kHeaderBytes + image.size() / 2);
    put_be16(out, kMsaMark);
    put_be16(out, sectors_per_track);
    put_be16(out, heads - 1);
    put_be16(out, 0);
    put_be16(out, static_cast<u32>(tracks - 1));
    for (usize t = 0; t < tracks * heads; ++t) {
        const auto track = image.subspan(t * track_bytes, track_bytes);
        const auto packed = encode_track(track);
        if (packed.empty()) {
            put_be16(out, static_cast<u32>(track_bytes));
            out.insert(out.end(), track.begin(), track.end());
        } else {
            put_be16(out, static_cast<u32>(packed.size()));
            out.insert(out.end(), packed.begin(), packed.end());
        }
    }
    return out;
}

/// Reads the sectors of a track and the heads from the BIOS parameter block.
Result<std::pair<u32, u32>> floppy_geometry(std::span<const u8> image) {
    if (image.size() < kAtariSectorBytes) {
        return fail(ErrorCode::parse, "The image is smaller than a boot sector");
    }
    const u32 sectors = le16(image.data() + 24);
    const u32 heads = le16(image.data() + 26);
    if (sectors == 0 || sectors > kMaxSectors || heads == 0 || heads > 2 ||
        image.size() % (static_cast<usize>(sectors) * heads * kAtariSectorBytes) != 0) {
        return fail(ErrorCode::parse, "The boot sector does not give the geometry of the image");
    }
    return std::pair<u32, u32>{sectors, heads};
}

/// Checks the first bytes, the sector size and the media byte.
bool is_atari_boot_sector(std::span<const u8> sector) noexcept {
    if (sector.size() < kAtariSectorBytes) {
        return false;
    }
    const bool start = sector[0] == 0x60 || (sector[0] == 0 && sector[1] == 0);
    return start && le16(sector.data() + 11) == kAtariSectorBytes && sector[21] >= 0xF0;
}

/// Adds the 256 big-endian words.
bool atari_boot_executable(std::span<const u8> sector) noexcept {
    if (sector.size() < kAtariSectorBytes) {
        return false;
    }
    u32 sum = 0;
    for (usize i = 0; i < kAtariSectorBytes; i += 2) {
        sum += be16(sector.data() + i);
    }
    return (sum & 0xFFFF) == 0x1234;
}

/// Reads the whole file, decodes it and keeps the image in memory.
Result<std::unique_ptr<BlockSource>> open_msa_source(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open the MSA file");
    }
    const std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto disk = decode_msa(bytes);
    if (!disk.ok()) {
        return disk.error();
    }
    return std::unique_ptr<BlockSource>(std::make_unique<MemorySource>(std::move(disk.value().image), 512));
}

}  // namespace dc::fs
