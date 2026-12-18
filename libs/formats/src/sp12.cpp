// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/formats/sp12.hpp>

#include <array>
#include <string>

namespace dc::formats {
namespace {

/// The bytes of one 1541 sector.
constexpr usize kSector = 256;
/// The track that the SP-12 does not use (the directory track of the 1541).
constexpr u32 kSkippedTrack = 18;
/// The tracks of the image.
constexpr u32 kTracks = 35;
/// The bytes of the SP-12 RAM at the start of the stream.
constexpr usize kRamBytes = 1280;
/// The samples of the data before bank 1.
constexpr u64 kBankLead = 6;
/// The stream offset of the 8 start and length pairs.
constexpr usize kTableAt = 0x161;
/// The stream offset of the end of the used memory of bank 0, then of bank 1.
constexpr usize kEndsAt = 0x189;
/// The stream offset of the first sound record.
constexpr usize kRecordsAt = 0x27F;
/// The bytes of one sound record.
constexpr usize kRecordBytes = 10;
/// The user sounds.
constexpr usize kSounds = 8;

/// Gives the sectors in a track of a 1541 disk.
constexpr usize sectors_in(u32 track) noexcept {
    return track <= 17 ? 21 : track <= 24 ? 19 : track <= 30 ? 18 : 17;
}

/// Reads a 16-bit little-endian value.
u32 le16(std::span<const u8> b, usize at) noexcept {
    return b[at] | (u32{b[at + 1]} << 8U);
}

/// Gives the 12-bit value of sample i of the data.
u16 sample_at(std::span<const u8> stream, u64 i) noexcept {
    const usize at = kRamBytes + static_cast<usize>(i / 2) * 3;
    const u8 low = stream[at + 2];
    if (i % 2 == 0) {
        return static_cast<u16>((u32{stream[at]} << 4U) | (low & 0x0FU));
    }
    return static_cast<u16>((u32{stream[at + 1]} << 4U) | (low >> 4U));
}

/// Gives the samples that the data of the stream holds.
u64 samples_in(std::span<const u8> stream) noexcept {
    return stream.size() <= kRamBytes ? 0 : (stream.size() - kRamBytes) / 3 * 2;
}

}  // namespace

/// Walks the tracks and puts the sectors of each track in the interleave order.
Result<std::vector<u8>> sp12_stream(std::span<const u8> image) {
    if (image.size() < kSp12DiskBytes) {
        return fail(ErrorCode::parse, "The image is too short for a 1541 disk");
    }
    std::vector<u8> out;
    out.reserve(kSp12DiskBytes);
    usize track_at = 0;
    for (u32 t = 1; t <= kTracks; ++t) {
        const usize n = sectors_in(t);
        if (t != kSkippedTrack) {
            const usize step = t < kSkippedTrack ? 12 : 11;
            std::array<bool, 21> used{};
            usize s = 0;
            for (usize k = 0; k < n; ++k) {
                while (used[s]) {
                    s = (s + 1) % n;
                }
                used[s] = true;
                const auto* p = image.data() + track_at + s * kSector;
                out.insert(out.end(), p, p + kSector);
                s = (s + step) % n;
            }
        }
        track_at += n * kSector;
    }
    return out;
}

/// Names the format.
std::string Sp12Disk::format_name() const {
    return "E-mu SP-12 disk";
}

/// Copies the 12-bit values of the sound.
Result<std::vector<u16>> Sp12Disk::raw(usize index) const {
    if (index >= sounds_.size()) {
        return fail(ErrorCode::invalid_argument, "No sound has this index");
    }
    const auto& s = sounds_[index];
    std::vector<u16> out(s.length);
    for (usize i = 0; i < out.size(); ++i) {
        out[i] = sample_at(stream_, s.offset + i);
    }
    return out;
}

/// Converts the 12-bit values to float, with 800h as 0.
Result<PcmAudio> Sp12Disk::decode(usize index) const {
    auto values = raw(index);
    if (!values.ok()) {
        return values.error();
    }
    PcmAudio audio;
    audio.sample_rate = kSp12SampleRate;
    audio.channels = 1;
    audio.source_format = SampleFormat::int16;
    audio.samples.reserve(values.value().size());
    for (const u16 v : values.value()) {
        audio.samples.push_back(int_to_float(static_cast<s32>(v) - 2048, 12));
    }
    return audio;
}

/// Reads the table, the ends of the banks and the records, and checks that each sound is inside its bank and the disk.
Result<Sp12Disk> open_sp12_disk(std::span<const u8> image) {
    auto stream = sp12_stream(image);
    if (!stream.ok()) {
        return stream.error();
    }
    Sp12Disk disk;
    disk.stream_ = std::move(stream.value());
    const std::span<const u8> b = disk.stream_;
    const std::array<u32, 2> ends{le16(b, kEndsAt), le16(b, kEndsAt + 2)};
    const std::array<u64, 2> base{kBankLead + (u64{ends[1]} / 256 + 2) * 256, kBankLead};
    const u64 available = samples_in(b);
    for (usize k = 0; k < kSounds; ++k) {
        const usize r = kRecordsAt + k * kRecordBytes;
        if (b[r + 8] != 0xFD || b[r + 9] != 0xFF) {
            return fail(ErrorCode::parse, "A sound record of the SP-12 does not end in FDh FFh");
        }
        Sp12Sound s;
        s.start = le16(b, kTableAt + k * 4);
        s.length = le16(b, kTableAt + k * 4 + 2);
        if (s.length == 0) {
            continue;
        }
        s.bank = static_cast<u8>(b[r + 1] & 1U);
        s.offset = base[s.bank] + s.start;
        if (u64{s.start} + s.length > ends[s.bank] || s.offset + s.length > available) {
            return fail(ErrorCode::parse, "A sound of the SP-12 table is outside its memory bank");
        }
        BankSample sample;
        sample.number = static_cast<u32>(k + 1);
        sample.name = "Sound " + std::to_string(k + 1);
        sample.info.sample_rate = kSp12SampleRate;
        sample.info.channels = 1;
        sample.info.frames = s.length;
        disk.sounds_.push_back(s);
        disk.samples_.push_back(std::move(sample));
    }
    return disk;
}

/// Opens the image and asks for one sound or more.
bool has_sp12_disk(std::span<const u8> image) {
    auto disk = open_sp12_disk(image);
    return disk.ok() && !disk.value().samples().empty();
}

}  // namespace dc::formats
