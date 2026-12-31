// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/track_volume.hpp>

#include <deckcast/fs/cd_sector.hpp>

#include "le_bytes.hpp"

#include <algorithm>
#include <cstring>
#include <string_view>
#include <utility>

namespace dc::fs {

using detail::put_be16;
using detail::put_le16;
using detail::put_le32;

namespace {

/// The sectors that one read of the image takes.
constexpr u32 kRunSectors = 32;

/// Gives a RIFF header with a 16-byte format chunk that is still zeros.
std::array<u8, kRawSectorHeaderBytes> riff_header(std::string_view type, u32 data_bytes) noexcept {
    std::array<u8, kRawSectorHeaderBytes> h{};
    std::memcpy(&h[0], "RIFF", 4);
    put_le32(&h[4], data_bytes + static_cast<u32>(kRawSectorHeaderBytes) - 8);
    std::memcpy(&h[8], type.data(), 4);
    std::memcpy(&h[12], "fmt ", 4);
    put_le32(&h[16], 16);
    std::memcpy(&h[36], "data", 4);
    put_le32(&h[40], data_bytes);
    return h;
}

/// Gives the name of a track file, for example "Track 02.wav".
std::string track_name(int number, std::string_view extension) {
    return "Track " + std::string(number < 10 ? "0" : "") + std::to_string(number) + std::string(extension);
}

/// Copies a part of a file that is made of equal pieces, through a buffer of some pieces.
/// @param offset The byte in the pieces where the copy starts.
/// @param piece The bytes of one piece.
/// @param pieces The number of pieces of the file.
/// @param out Where the bytes go. It must not go past the last piece.
/// @param load Loads count pieces from the first into a buffer: Result<void>(u32 first, u32 count, std::span<u8>).
template <class Load>
Result<void> copy_pieces(u64 offset, u32 piece, u32 pieces, std::span<u8> out, const Load& load) {
    std::vector<u8> buffer(usize{std::min(kRunSectors, pieces)} * piece);
    for (usize done = 0; done < out.size();) {
        const auto first = static_cast<u32>((offset + done) / piece);
        const auto inside = static_cast<usize>((offset + done) % piece);
        const usize wanted = (inside + out.size() - done + piece - 1) / piece;
        const auto count = static_cast<u32>(std::min<usize>(wanted, kRunSectors));
        const auto part = std::span<u8>(buffer).first(usize{count} * piece);
        if (auto r = load(first, count, part); !r.ok()) {
            return r.error();
        }
        const usize n = std::min(part.size() - inside, out.size() - done);
        std::copy_n(part.begin() + static_cast<std::ptrdiff_t>(inside), n,
                    out.begin() + static_cast<std::ptrdiff_t>(done));
        done += n;
    }
    return {};
}

}  // namespace

/// Fills the format chunk with the values of CD audio.
std::array<u8, kRawSectorHeaderBytes> wav_sector_header(u32 sectors) noexcept {
    auto h = riff_header("WAVE", sectors * kRawSectorBytes);
    put_le16(&h[20], 1);          // PCM.
    put_le16(&h[22], 2);          // Channels.
    put_le32(&h[24], 44100);      // Frames each second.
    put_le32(&h[28], 44100 * 4);  // Bytes each second.
    put_le16(&h[32], 4);          // Bytes of a frame.
    put_le16(&h[34], 16);         // Bits of a sample.
    return h;
}

/// Fills the format chunk with the CD-ROM XA record: the owner (zeros), the attributes, "XA" and the file number.
std::array<u8, kRawSectorHeaderBytes> cdxa_sector_header(u32 sectors, const Entry& file) noexcept {
    auto h = riff_header("CDXA", sectors * kRawSectorBytes);
    put_be16(&h[24], file.xa_attributes);
    h[26] = 'X';
    h[27] = 'A';
    h[28] = file.xa_file;
    return h;
}

/// Copies the part of the header, then the part of the sectors.
Result<usize> read_raw_sector_file(DiscImage& image, std::span<const u8> header, s32 first, u32 sectors, u64 offset,
                                   std::span<u8> out) {
    const u64 size = header.size() + u64{sectors} * kRawSectorBytes;
    if (offset >= size) {
        return usize{0};
    }
    out = out.first(static_cast<usize>(std::min<u64>(out.size(), size - offset)));
    usize done = 0;
    if (offset < header.size()) {
        const auto part = header.subspan(static_cast<usize>(offset));
        done = std::min(part.size(), out.size());
        std::copy_n(part.begin(), done, out.begin());
    }
    if (done < out.size()) {
        const auto r = copy_pieces(offset + done - header.size(), kRawSectorBytes, sectors, out.subspan(done),
                                   [&](u32 at, u32 count, std::span<u8> to) {
                                       return image.read_raw(first + static_cast<s32>(at), count, to);
                                   });
        if (!r.ok()) {
            return r.error();
        }
    }
    return out.size();
}

/// The programs come first, then the tracks in their order.
TrackVolume::TrackVolume(DiscImage& image, const ConsoleDiscInfo& disc) : image_(image) {
    root_.folder = true;
    for (const auto& p : disc.programs) {
        add_file(p.name, Kind::user, p.lba, p.sectors);
    }
    for (const auto& t : image.layout().tracks) {
        const auto sectors = static_cast<u32>(t.end - t.start);
        const bool program = disc.system == ConsoleSystem::jaguar_cd && t.session > 1;
        if (t.mode == TrackMode::audio && !program) {
            add_file(track_name(t.number, ".wav"), Kind::wav, t.start, sectors);
        } else if (t.mode == TrackMode::mode1) {
            add_file(track_name(t.number, ".iso"), Kind::user, t.start, sectors);
        } else {
            add_file(track_name(t.number, ".bin"), Kind::raw, t.start, sectors);
        }
    }
}

/// Makes the entry with the size of its kind.
void TrackVolume::add_file(std::string name, Kind kind, s32 first, u32 sectors) {
    File file;
    file.kind = kind;
    file.first = first;
    file.sectors = sectors;
    file.entry.name = std::move(name);
    file.entry.id = files_.size() + 1;
    file.entry.size = kind == Kind::user
                          ? u64{sectors} * kUserSectorBytes
                          : u64{sectors} * kRawSectorBytes + (kind == Kind::wav ? kRawSectorHeaderBytes : 0);
    files_.push_back(std::move(file));
}

/// The volume has one folder.
Result<std::vector<Entry>> TrackVolume::list(const Entry& folder) {
    if (!folder.folder || folder.id != 0) {
        return fail(ErrorCode::invalid_argument, "The entry is not a folder of this volume");
    }
    std::vector<Entry> out;
    out.reserve(files_.size());
    for (const auto& f : files_) {
        out.push_back(f.entry);
    }
    return out;
}

/// Takes the user data of raw Mode 1 sectors.
Result<usize> TrackVolume::read_user(const File& file, u64 offset, std::span<u8> out) {
    if (offset >= file.entry.size) {
        return usize{0};
    }
    out = out.first(static_cast<usize>(std::min<u64>(out.size(), file.entry.size - offset)));
    std::vector<u8> raw(usize{kRunSectors} * kRawSectorBytes);
    /// Reads raw sectors and keeps their user data, which starts after the sync and the header.
    const auto load = [&](u32 at, u32 count, std::span<u8> to) -> Result<void> {
        constexpr usize kUserAt = 16;
        if (auto r = image_.read_raw(file.first + static_cast<s32>(at), count, raw); !r.ok()) {
            return r;
        }
        for (usize i = 0; i < count; ++i) {
            std::copy_n(raw.data() + i * kRawSectorBytes + kUserAt, kUserSectorBytes, to.data() + i * kUserSectorBytes);
        }
        return {};
    };
    if (auto r = copy_pieces(offset, kUserSectorBytes, file.sectors, out, load); !r.ok()) {
        return r.error();
    }
    return out.size();
}

/// Finds the file of the ID and reads it as its kind.
Result<usize> TrackVolume::read(const Entry& entry, u64 offset, std::span<u8> out) {
    if (entry.folder || entry.id == 0 || entry.id > files_.size()) {
        return fail(ErrorCode::invalid_argument, "The entry is not a file of this volume");
    }
    const File& file = files_[static_cast<usize>(entry.id - 1)];
    if (file.kind == Kind::user) {
        return read_user(file, offset, out);
    }
    if (file.kind == Kind::raw) {
        return read_raw_sector_file(image_, {}, file.first, file.sectors, offset, out);
    }
    return read_raw_sector_file(image_, wav_sector_header(file.sectors), file.first, file.sectors, offset, out);
}

}  // namespace dc::fs
