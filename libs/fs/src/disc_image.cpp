// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/cancel.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/formats/cue.hpp>
#include <deckcast/fs/alcohol.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/clonecd.hpp>
#include <deckcast/fs/disc_containers.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/discjuggler.hpp>
#include <deckcast/fs/dmg.hpp>
#include <deckcast/fs/ewf.hpp>
#include <deckcast/fs/isobuster.hpp>
#include <deckcast/fs/nero.hpp>
#include <deckcast/fs/packed_image.hpp>
#include <deckcast/fs/raw_image.hpp>
#include <deckcast/fs/scrambled_image.hpp>
#include <deckcast/fs/virtual_disk.hpp>

#include "chd.hpp"
#include "checksum.hpp"
#include "dmg_store.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <string_view>
#include <utility>

namespace dc::fs {

using detail::crc16_ccitt;

namespace {

/// Gives the mode of a track for a sector that the files do not hold.
void make_empty_sector(const ImageTrack& track, s32 lba, std::span<u8, kRawSectorBytes> out) noexcept {
    static constexpr std::array<u8, kUserSectorBytes> kZeros{};
    if (track.mode == TrackMode::audio || lba < 0) {
        std::fill(out.begin(), out.end(), u8{0});
    } else if (track.mode == TrackMode::mode1) {
        encode_mode1_sector(static_cast<u32>(lba), kZeros, out);
    } else {
        encode_mode2_form1_sector(static_cast<u32>(lba), XaSubheader{}, kZeros, out);
    }
}

/// Writes the sync pattern and the header of a Mode 2 sector of an LBA.
void put_mode2_header(s32 lba, std::span<u8, kRawSectorBytes> out) noexcept {
    out[0] = 0;
    std::fill_n(out.begin() + 1, 10, u8{0xFF});
    out[11] = 0;
    const auto msf = lba_to_msf(lba);
    out[12] = to_bcd(msf[0]);
    out[13] = to_bcd(msf[1]);
    out[14] = to_bcd(msf[2]);
    out[15] = 2;
}

/// Removes the scrambler from a sector of a scrambled dump. It changes a sector with a correct sync, and a sector with
/// a damaged sync when the scrambled header has the time of the LBA. It does not change a sector that is not scrambled
/// (the header has the time of the LBA) or a sector that the drive did not read.
void descramble_sector(s32 lba, std::span<u8, kRawSectorBytes> sector) noexcept {
    std::array<u8, 16> expected{};
    std::fill_n(expected.begin() + 1, 10, u8{0xFF});
    const auto msf = lba_to_msf(lba);
    std::transform(msf.begin(), msf.end(), expected.begin() + 12, [](u8 v) { return to_bcd(v); });
    const auto has_time = [&] { return std::equal(expected.begin() + 12, expected.begin() + 15, sector.begin() + 12); };
    if (has_time()) {
        return;
    }
    const bool sync = std::equal(expected.begin(), expected.begin() + 12, sector.begin());
    scramble_cd_sector(sector);
    if (!sync && !has_time()) {
        scramble_cd_sector(sector);  // Not a data sector: give the stored bytes.
    }
}

/// A source of the 2048-byte user data of a data track, read through its DiscImage.
class TrackSource final : public BlockSource {
public:
    /// Makes the source of count sectors from start.
    TrackSource(DiscImage& image, s32 start, u32 count, u32 user_offset) noexcept
        : image_(image), start_(start), count_(count), user_offset_(user_offset) {}

    /// Gives 2048.
    [[nodiscard]] u32 block_size() const noexcept override { return kUserSectorBytes; }
    /// Gives the sectors of the track.
    [[nodiscard]] u64 block_count() const noexcept override { return count_; }

    /// Reads raw sectors and copies their user data.
    Result<void> read(u64 first, u32 count, std::span<u8> out) override {
        if (first + count > count_ || out.size() < u64{count} * kUserSectorBytes) {
            return fail(ErrorCode::invalid_argument, "The read is past the end of the track");
        }
        std::array<u8, kRawSectorBytes> raw{};
        for (u32 i = 0; i < count; ++i) {
            if (auto r = image_.read_raw(start_ + static_cast<s32>(first + i), 1, raw); !r.ok()) {
                return r;
            }
            std::memcpy(out.data() + usize{i} * kUserSectorBytes, raw.data() + user_offset_, kUserSectorBytes);
        }
        return {};
    }

private:
    DiscImage& image_;
    s32 start_;
    u32 count_;
    u32 user_offset_;
};

/// Tells if a file name ends with an extension, without case.
bool has_extension(const std::filesystem::path& file, std::string_view ext) {
    std::string e = file.extension().string();
    std::transform(e.begin(), e.end(), e.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
    return e == ext;
}

/// The extensions of the raw images and of the containers that dc_fs reads from their sectors.
constexpr std::array<std::pair<std::string_view, ImageFormat>, 27> kExtensionFormats{{
    {".tao", ImageFormat::raw},
    {".dao", ImageFormat::raw},
    {".raw", ImageFormat::raw},
    {".2352", ImageFormat::raw},
    {".2448", ImageFormat::raw},
    {".scram", ImageFormat::scrambled},
    {".scrap", ImageFormat::scrambled},
    {".scm", ImageFormat::scrambled},
    {".b5t", ImageFormat::blindwrite},
    {".b5i", ImageFormat::blindwrite},
    {".b6t", ImageFormat::blindwrite},
    {".b6i", ImageFormat::blindwrite},
    {".pdi", ImageFormat::pinnacle},
    {".gi", ImageFormat::global_image},
    {".c2d", ImageFormat::winoncd},
    {".cif", ImageFormat::easy_cd_creator},
    {".vc4", ImageFormat::virtual_cd},
    {".fcd", ImageFormat::virtual_cd},
    {".p01", ImageFormat::gear},
    {".pxi", ImageFormat::plextools},
    {".gcd", ImageFormat::prassi},
    {".rmg", ImageFormat::rimage},
    {".gdi", ImageFormat::gdi},
    {".ibp", ImageFormat::isobuster},
    {".ibq", ImageFormat::isobuster},
    {".ibdat", ImageFormat::isobuster_dump},
    {".ibadr", ImageFormat::isobuster_dump},
}};

/// Tells if a file starts with a raw data sector: the sync bytes and a valid header.
bool starts_with_sync(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::array<u8, 16> head{};
    in.read(reinterpret_cast<char*>(head.data()), head.size());
    return in && find_cd_sync(head) == usize{0};
}

}  // namespace

/// The names of the modes.
const char* to_string(TrackMode mode) noexcept {
    switch (mode) {
        case TrackMode::audio: return "Audio";
        case TrackMode::mode1: return "Mode 1";
        case TrackMode::mode2: return "Mode 2";
    }
    return "Audio";
}

/// Searches the tracks from the first.
std::optional<usize> DiscLayout::track_at(s32 lba) const noexcept {
    for (usize i = 0; i < tracks.size(); ++i) {
        if (lba >= tracks[i].pregap && lba < tracks[i].end) {
            return i;
        }
    }
    return std::nullopt;
}

/// Searches the sessions for the number.
std::optional<usize> DiscLayout::session_index(int number) const noexcept {
    for (usize i = 0; i < sessions.size(); ++i) {
        if (sessions[i].number == number) {
            return i;
        }
    }
    return std::nullopt;
}

/// Checks the order of the tracks, their indexes, their sessions and the lead-outs.
bool DiscLayout::valid() const noexcept {
    if (tracks.empty() || tracks.size() > 99 || sessions.empty()) {
        return false;
    }
    s32 last_end = -kLbaOffset;
    int last_number = 0;
    for (const auto& t : tracks) {
        const auto session = session_index(t.session);
        if (!session || t.number <= last_number || t.number > 99 || t.pregap < last_end || t.pregap > t.start ||
            t.start >= t.end || t.end > sessions[*session].leadout) {
            return false;
        }
        s32 at = t.start;
        for (const s32 index : t.indexes) {
            if (index <= at || index >= t.end) {
                return false;
            }
            at = index;
        }
        last_end = t.end;
        last_number = t.number;
    }
    for (usize i = 1; i < sessions.size(); ++i) {
        if (sessions[i].number <= sessions[i - 1].number || sessions[i].leadout <= sessions[i - 1].leadout) {
            return false;
        }
    }
    return true;
}

/// The open files of an image.
struct DiscImage::Files {
    std::vector<std::unique_ptr<std::ifstream>> streams;  ///< One stream for each file, opened on the first read.
    std::vector<ImageReader> readers;                     ///< The readers of the files, or empty.
};

/// Keeps the layout, the files and the extents.
DiscImage::DiscImage(DiscLayout layout, std::vector<std::filesystem::path> files, std::vector<ImageExtent> extents)
    : layout_(std::move(layout)),
      files_(std::move(files)),
      extents_(std::move(extents)),
      open_(std::make_unique<Files>()) {
    open_->streams.resize(files_.size());
}

/// Keeps the layout, the readers and the extents.
DiscImage::DiscImage(DiscLayout layout, std::vector<std::filesystem::path> files, std::vector<ImageReader> readers,
                     std::vector<ImageExtent> extents)
    : DiscImage(std::move(layout), std::move(files), std::move(extents)) {
    open_->readers = std::move(readers);
}

/// Closes the streams.
DiscImage::~DiscImage() = default;

/// All extents have a sub-channel file.
bool DiscImage::has_subchannel() const noexcept {
    return !extents_.empty() &&
           std::all_of(extents_.begin(), extents_.end(), [](const ImageExtent& e) { return e.sub_file.has_value(); });
}

namespace {

/// Gives the extent that holds a sector.
const ImageExtent* extent_at(const std::vector<ImageExtent>& extents, s32 lba) noexcept {
    for (const auto& e : extents) {
        if (lba >= e.first && static_cast<s64>(lba) < static_cast<s64>(e.first) + e.count) {
            return &e;
        }
    }
    return nullptr;
}

/// Reads bytes of a file of an image, and opens the file on the first read.
Result<void> read_file(std::vector<std::unique_ptr<std::ifstream>>& streams,
                       const std::vector<std::filesystem::path>& files, usize file, u64 offset, std::span<u8> out) {
    if (file >= files.size()) {
        return fail(ErrorCode::internal, "An extent names a file that the image does not have");
    }
    auto& stream = streams[file];
    if (!stream) {
        stream = std::make_unique<std::ifstream>(files[file], std::ios::binary);
        if (!*stream) {
            stream.reset();
            return fail(ErrorCode::not_found, "Cannot open " + path_to_utf8(files[file]));
        }
    }
    stream->clear();
    stream->seekg(static_cast<std::streamoff>(offset));
    stream->read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
    if (static_cast<usize>(stream->gcount()) != out.size()) {
        return fail(ErrorCode::io, "Cannot read " + path_to_utf8(files[file]) + " at byte " + std::to_string(offset));
    }
    return {};
}

}  // namespace

/// Uses the reader of the file when the image has readers.
Result<void> DiscImage::read_bytes(usize file, u64 offset, std::span<u8> out) {
    if (file < open_->readers.size() && open_->readers[file]) {
        return open_->readers[file](offset, out);
    }
    return read_file(open_->streams, files_, file, offset, out);
}

/// Reads each sector from its extent, or makes it from its track.
Result<void> DiscImage::read_raw(s32 first, u32 count, std::span<u8> out) {
    if (out.size() < u64{count} * kRawSectorBytes) {
        return fail(ErrorCode::invalid_argument, "The buffer is too small for the sectors");
    }
    for (u32 i = 0; i < count; ++i) {
        const s32 lba = first + static_cast<s32>(i);
        std::span<u8, kRawSectorBytes> sector(out.data() + usize{i} * kRawSectorBytes, kRawSectorBytes);
        const ImageExtent* e = extent_at(extents_, lba);
        if (e == nullptr) {
            const auto track = layout_.track_at(lba);
            if (!track) {
                return fail(ErrorCode::not_found, "Sector " + std::to_string(lba) + " is not in a track of the image");
            }
            make_empty_sector(layout_.tracks[*track], lba, sector);
            continue;
        }
        const u64 at = e->offset + u64(lba - e->first) * e->stride;
        if (e->sector_bytes == kRawSectorBytes) {
            if (auto r = read_bytes(e->file, at, sector); !r.ok()) {
                return r;
            }
            if (e->big_endian) {
                for (usize b = 0; b + 1 < kRawSectorBytes; b += 2) {
                    std::swap(sector[b], sector[b + 1]);
                }
            }
            if (e->scrambled) {
                descramble_sector(lba, sector);
            }
        } else if (e->sector_bytes == kUserSectorBytes) {
            std::array<u8, kUserSectorBytes> user{};
            if (auto r = read_bytes(e->file, at, user); !r.ok()) {
                return r;
            }
            if (e->mode == TrackMode::mode2) {
                encode_mode2_form1_sector(static_cast<u32>(lba), XaSubheader{}, user, sector);
            } else {
                encode_mode1_sector(static_cast<u32>(lba), user, sector);
            }
        } else if (e->sector_bytes == 2336) {
            put_mode2_header(lba, sector);
            if (auto r = read_bytes(e->file, at, sector.subspan(16)); !r.ok()) {
                return r;
            }
        } else {
            return fail(ErrorCode::internal, "An extent has a sector size that is not 2048, 2336 or 2352");
        }
    }
    return {};
}

/// Reads the stored sub-channel, or makes P and Q from the layout.
Result<void> DiscImage::read_subchannel(s32 first, u32 count, std::span<u8> out) {
    if (out.size() < u64{count} * kSubchannelBytes) {
        return fail(ErrorCode::invalid_argument, "The buffer is too small for the sub-channel");
    }
    for (u32 i = 0; i < count; ++i) {
        const s32 lba = first + static_cast<s32>(i);
        std::span<u8, kSubchannelBytes> sub(out.data() + usize{i} * kSubchannelBytes, kSubchannelBytes);
        const ImageExtent* e = extent_at(extents_, lba);
        if (e != nullptr && e->sub_file) {
            const u64 at = e->sub_offset + u64(lba - e->first) * e->sub_stride;
            if (e->sub_format == SubFormat::packed) {
                if (auto r = read_bytes(*e->sub_file, at, sub); !r.ok()) {
                    return r;
                }
            } else {
                std::array<u8, kSubchannelBytes> raw{};
                if (auto r = read_bytes(*e->sub_file, at, raw); !r.ok()) {
                    return r;
                }
                pack_subchannel(raw, sub);
            }
            continue;
        }
        std::fill(sub.begin(), sub.end(), u8{0});
        const auto track = layout_.track_at(lba);
        if (track && lba < layout_.tracks[*track].start) {
            std::fill_n(sub.begin(), 12, u8{0xFF});  // P is set in a pause.
        }
        const auto q = make_q_subchannel(layout_, lba);
        std::copy(q.begin(), q.end(), sub.begin() + 12);
    }
    return {};
}

/// Makes a TrackSource of the track from index 1 to its end.
Result<std::unique_ptr<BlockSource>> DiscImage::track_source(usize track) {
    if (track >= layout_.tracks.size()) {
        return fail(ErrorCode::invalid_argument, "The image has no such track");
    }
    const auto& t = layout_.tracks[track];
    if (t.mode == TrackMode::audio) {
        return fail(ErrorCode::invalid_argument, "Track " + std::to_string(t.number) + " is an audio track");
    }
    const u32 offset = t.mode == TrackMode::mode1 ? 16 : 24;
    return std::unique_ptr<BlockSource>(
        std::make_unique<TrackSource>(*this, t.start, static_cast<u32>(t.end - t.start), offset));
}

/// Bit c of raw byte j * 8 + b is bit b of byte j of channel c, from the most significant bit.
void pack_subchannel(std::span<const u8, kSubchannelBytes> raw, std::span<u8, kSubchannelBytes> packed) noexcept {
    std::fill(packed.begin(), packed.end(), u8{0});
    for (u32 n = 0; n < kSubchannelBytes; ++n) {
        const u32 byte = n / 8;
        const u32 bit = 7 - n % 8;
        for (u32 c = 0; c < 8; ++c) {
            if ((raw[n] >> (7 - c)) & 1U) {
                packed[c * 12 + byte] = static_cast<u8>(packed[c * 12 + byte] | (1U << bit));
            }
        }
    }
}

/// The inverse of pack_subchannel().
void unpack_subchannel(std::span<const u8, kSubchannelBytes> packed, std::span<u8, kSubchannelBytes> raw) noexcept {
    std::fill(raw.begin(), raw.end(), u8{0});
    for (u32 n = 0; n < kSubchannelBytes; ++n) {
        const u32 byte = n / 8;
        const u32 bit = 7 - n % 8;
        for (u32 c = 0; c < 8; ++c) {
            if ((packed[c * 12 + byte] >> bit) & 1U) {
                raw[n] = static_cast<u8>(raw[n] | (1U << (7 - c)));
            }
        }
    }
}

/// CRC-16/CCITT from 0, most significant bit first, then inverted.
u16 cd_crc16(std::span<const u8> bytes) noexcept {
    return static_cast<u16>(~crc16_ccitt(bytes));
}

/// The track, index and times of a sector; the lead-out after the tracks of a session.
std::array<u8, 12> make_q_subchannel(const DiscLayout& layout, s32 lba) noexcept {
    std::array<u8, 12> q{};
    const auto track = layout.track_at(lba);
    s32 relative = 0;
    if (track) {
        const auto& t = layout.tracks[*track];
        q[0] = static_cast<u8>((u32{t.control} << 4U) | 1U);
        q[1] = to_bcd(static_cast<u32>(t.number));
        u32 index = lba < t.start ? 0 : 1;
        for (const s32 at : t.indexes) {
            if (lba >= at) {
                ++index;
            }
        }
        q[2] = to_bcd(index);
        relative = lba < t.start ? t.start - lba : lba - t.start;
    } else {
        s32 leadout = layout.end();
        u8 control = 0;
        for (const auto& s : layout.sessions) {
            if (lba >= s.leadout) {
                leadout = s.leadout;
            }
        }
        for (const auto& t : layout.tracks) {
            if (t.end <= leadout) {
                control = t.control;
            }
        }
        q[0] = static_cast<u8>((u32{control} << 4U) | 1U);
        q[1] = 0xAA;
        q[2] = 1;
        relative = std::max(0, lba - leadout);
    }
    q[3] = to_bcd(static_cast<u32>(relative) / 4500);
    q[4] = to_bcd(static_cast<u32>(relative) / 75 % 60);
    q[5] = to_bcd(static_cast<u32>(relative) % 75);
    const auto msf = lba_to_msf(lba);
    q[7] = to_bcd(msf[0]);
    q[8] = to_bcd(msf[1]);
    q[9] = to_bcd(msf[2]);
    const u16 crc = cd_crc16(std::span<const u8>(q.data(), 10));
    q[10] = static_cast<u8>(crc >> 8U);
    q[11] = static_cast<u8>(crc & 0xFFU);
    return q;
}

/// LBA + 150 frames, or LBA + 450150 for the lead-in.
std::array<u8, 3> lba_to_msf(s32 lba) noexcept {
    const s64 f = lba >= -kLbaOffset ? s64{lba} + kLbaOffset : s64{lba} + 450150;
    const auto frames = static_cast<u32>(std::max<s64>(0, f));
    return {static_cast<u8>(frames / 4500 % 100), static_cast<u8>(frames / 75 % 60), static_cast<u8>(frames % 75)};
}

/// Frames - 150. Times from 90 minutes are in the lead-in.
s32 msf_to_lba(u8 minutes, u8 seconds, u8 frames) noexcept {
    const s32 f = (s32{minutes} * 60 + seconds) * 75 + frames;
    return minutes >= 90 ? f - 450150 : f - kLbaOffset;
}

namespace {
/// The reader that opens a disc image file of one format.
using ImageOpener = Result<std::unique_ptr<DiscImage>> (*)(const std::filesystem::path&, const ImageOpenOptions&);

/// Calls a reader that takes only the path of the file.
template <Result<std::unique_ptr<DiscImage>> (*Open)(const std::filesystem::path&)>
Result<std::unique_ptr<DiscImage>> open_path(const std::filesystem::path& file, const ImageOpenOptions&) {
    return Open(file);
}

/// Gives the companion file with the extension, in lower case or in upper case, or the file if it has the extension.
std::filesystem::path companion(const std::filesystem::path& file, std::string_view lower, std::string_view upper) {
    if (has_extension(file, lower)) {
        return file;
    }
    auto other = file;
    other.replace_extension(lower);
    if (!std::filesystem::exists(other)) {
        other.replace_extension(upper);
    }
    return other;
}

/// Opens the .ccd file of a CloneCD image from any of its files.
Result<std::unique_ptr<DiscImage>> open_clonecd_set(const std::filesystem::path& file, const ImageOpenOptions&) {
    return open_clonecd(companion(file, ".ccd", ".CCD"));
}

/// Opens the .mds file of an Alcohol 120% image from any of its files.
Result<std::unique_ptr<DiscImage>> open_alcohol_set(const std::filesystem::path& file, const ImageOpenOptions&) {
    return open_alcohol(companion(file, ".mds", ".MDS"));
}

/// Opens a DMG file with the password of the options.
Result<std::unique_ptr<DiscImage>> open_dmg_file(const std::filesystem::path& file, const ImageOpenOptions& options) {
    return open_dmg(file, {options.password});
}

/// The facts about one image format: its name, its reader, and the packed or virtual disk format that it comes from.
struct FormatInfo {
    ImageFormat format;
    const char* name;
    ImageOpener open;
    PackedFormat packed{PackedFormat::unknown};
    VirtualDiskFormat disk{VirtualDiskFormat::unknown};
};

/// All the image formats that DeckCast can open. Add a format here, not in a switch statement.
constexpr std::array kFormats{
    FormatInfo{ImageFormat::clonecd, "CloneCD", open_clonecd_set},
    FormatInfo{ImageFormat::cue, "CUE sheet", open_path<open_cue_image>},
    FormatInfo{ImageFormat::iso, "ISO", open_path<open_iso_image>},
    FormatInfo{ImageFormat::toast, "Toast", open_path<open_iso_image>},
    FormatInfo{ImageFormat::cdr, "Apple CD/DVD master", open_path<open_iso_image>},
    FormatInfo{ImageFormat::dmg, "Apple disk image", open_dmg_file},
    FormatInfo{ImageFormat::alcohol, "Alcohol 120%", open_alcohol_set},
    FormatInfo{ImageFormat::nero, "Nero", open_path<open_nero>},
    FormatInfo{ImageFormat::discjuggler, "DiscJuggler", open_path<open_discjuggler>},
    FormatInfo{ImageFormat::cso, "CISO", open_path<open_packed_image>, PackedFormat::cso},
    FormatInfo{ImageFormat::zso, "ZISO", open_path<open_packed_image>, PackedFormat::zso},
    FormatInfo{ImageFormat::jso, "JSO", open_path<open_packed_image>, PackedFormat::jso},
    FormatInfo{ImageFormat::dax, "DAX", open_path<open_packed_image>, PackedFormat::dax},
    FormatInfo{ImageFormat::isz, "ISZ", open_path<open_packed_image>, PackedFormat::isz},
    FormatInfo{ImageFormat::gzip, "gzip", open_path<open_packed_image>, PackedFormat::gzip},
    FormatInfo{ImageFormat::bzip2, "bzip2", open_path<open_packed_image>, PackedFormat::bzip2},
    FormatInfo{ImageFormat::zip, "ZIP", open_path<open_packed_image>, PackedFormat::zip},
    FormatInfo{ImageFormat::gcz, "GCZ", open_path<open_packed_image>, PackedFormat::gcz},
    FormatInfo{ImageFormat::wbfs, "WBFS", open_path<open_packed_image>, PackedFormat::wbfs},
    FormatInfo{ImageFormat::nintendo_ciso, "Nintendo CISO", open_path<open_packed_image>, PackedFormat::nintendo_ciso},
    FormatInfo{ImageFormat::wux, "WUX", open_path<open_packed_image>, PackedFormat::wux},
    FormatInfo{ImageFormat::wia, "WIA", open_path<open_packed_image>, PackedFormat::wia},
    FormatInfo{ImageFormat::rvz, "RVZ", open_path<open_packed_image>, PackedFormat::rvz},
    FormatInfo{ImageFormat::chd, "CHD", open_path<detail::open_chd_image>, PackedFormat::chd},
    FormatInfo{ImageFormat::vhd, "VHD", open_path<open_virtual_disk_image>, PackedFormat::unknown,
               VirtualDiskFormat::vhd},
    FormatInfo{ImageFormat::vhdx, "VHDX", open_path<open_virtual_disk_image>, PackedFormat::unknown,
               VirtualDiskFormat::vhdx},
    FormatInfo{ImageFormat::vmdk, "VMDK", open_path<open_virtual_disk_image>, PackedFormat::unknown,
               VirtualDiskFormat::vmdk},
    FormatInfo{ImageFormat::vdi, "VDI", open_path<open_virtual_disk_image>, PackedFormat::unknown,
               VirtualDiskFormat::vdi},
    FormatInfo{ImageFormat::qcow, "QCOW", open_path<open_virtual_disk_image>, PackedFormat::unknown,
               VirtualDiskFormat::qcow},
    FormatInfo{ImageFormat::qcow, "QCOW", open_path<open_virtual_disk_image>, PackedFormat::unknown,
               VirtualDiskFormat::qcow2},
    FormatInfo{ImageFormat::gdi, "GDI", open_path<open_gdi_image>},
    FormatInfo{ImageFormat::scrambled, "Scrambled CD dump", open_path<open_scrambled_image>},
    FormatInfo{ImageFormat::raw, "Raw sectors", open_path<open_raw_image>},
    FormatInfo{ImageFormat::blindwrite, "BlindWrite", open_path<open_blindwrite>},
    FormatInfo{ImageFormat::pinnacle, "Pinnacle InstantCopy", open_path<open_scanned_image>},
    FormatInfo{ImageFormat::global_image, "Global Image", open_path<open_scanned_image>},
    FormatInfo{ImageFormat::winoncd, "WinOnCD", open_path<open_winoncd>},
    FormatInfo{ImageFormat::easy_cd_creator, "Easy CD Creator", open_path<open_scanned_image>},
    FormatInfo{ImageFormat::virtual_cd, "Virtual CD", open_path<open_scanned_image>},
    FormatInfo{ImageFormat::gear, "Gear", open_path<open_scanned_image>},
    FormatInfo{ImageFormat::plextools, "PlexTools", open_path<open_scanned_image>},
    FormatInfo{ImageFormat::prassi, "Prassi", open_path<open_scanned_image>},
    FormatInfo{ImageFormat::rimage, "Rimage", open_path<open_scanned_image>},
    FormatInfo{ImageFormat::isobuster, "IsoBuster", open_path<open_ibp>},
    FormatInfo{ImageFormat::isobuster_dump, "IsoBuster debug dump", open_path<open_ib_dump>},
    FormatInfo{ImageFormat::ewf, "EnCase forensic image", open_path<open_ewf>},
};

/// Gives the facts about a format, or null for an unknown format.
const FormatInfo* format_info(ImageFormat format) noexcept {
    const auto it = std::find_if(kFormats.begin(), kFormats.end(),
                                 [format](const FormatInfo& info) { return info.format == format; });
    return it == kFormats.end() ? nullptr : &*it;
}

/// Gives the image format of a compressed ISO format.
ImageFormat image_format_of(PackedFormat format) noexcept {
    if (format == PackedFormat::unknown) {
        return ImageFormat::unknown;
    }
    const auto it = std::find_if(kFormats.begin(), kFormats.end(),
                                 [format](const FormatInfo& info) { return info.packed == format; });
    return it == kFormats.end() ? ImageFormat::unknown : it->format;
}

/// Gives the image format of a virtual disk format.
ImageFormat image_format_of(VirtualDiskFormat format) noexcept {
    if (format == VirtualDiskFormat::unknown) {
        return ImageFormat::unknown;
    }
    const auto it = std::find_if(kFormats.begin(), kFormats.end(),
                                 [format](const FormatInfo& info) { return info.disk == format; });
    return it == kFormats.end() ? ImageFormat::unknown : it->format;
}
}  // namespace

/// The names of the formats.
const char* to_string(ImageFormat format) noexcept {
    const auto* info = format_info(format);
    return info == nullptr ? "Unknown" : info->name;
}

namespace {
/// Gives true when the file ends with the "koly" trailer of a DMG file.
bool has_koly(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::array<char, 4> koly{};
    in.seekg(-512, std::ios::end);
    in.read(koly.data(), 4);
    return in && std::memcmp(koly.data(), "koly", 4) == 0;
}
}  // namespace

/// The extension, then the signature of a compressed ISO or a virtual disk, then the footers of DMG and Nero, "CD001"
/// at byte 32769 for an ISO without the extension, a raw data sector at byte 0 for raw sectors (a .bin or .img file
/// without a CUE sheet), and the extension of a floppy disk image for a plain file of 512-byte sectors. A DMG file is
/// not examined for a compressed format, because a bzip2 DMG starts with "BZh".
ImageFormat detect_image_format(const std::filesystem::path& file) {
    if (has_extension(file, ".ccd")) {
        return ImageFormat::clonecd;
    }
    if (has_extension(file, ".cue")) {
        return ImageFormat::cue;
    }
    if (has_extension(file, ".img") || has_extension(file, ".sub")) {
        auto ccd = file;
        if (std::filesystem::exists(ccd.replace_extension(".ccd")) ||
            std::filesystem::exists(ccd.replace_extension(".CCD"))) {
            return ImageFormat::clonecd;
        }
    }
    if (has_extension(file, ".mds")) {
        return ImageFormat::alcohol;
    }
    if (has_extension(file, ".mdf")) {
        auto mds = file;
        if (std::filesystem::exists(mds.replace_extension(".mds")) ||
            std::filesystem::exists(mds.replace_extension(".MDS"))) {
            return ImageFormat::alcohol;
        }
    }
    if (has_extension(file, ".nrg")) {
        return ImageFormat::nero;
    }
    if (has_extension(file, ".cdi")) {
        return ImageFormat::discjuggler;
    }
    // Apple images found by their content: an encrypted container, a sparse image or a Disk Copy 4.2 image.
    if (auto store = dmg::open_file_store(file); store.ok()) {
        auto& s = *store.value();
        if (dmg::encryption_of(s) != dmg::Encryption::none || dmg::is_sparse_image(s) || dmg::is_diskcopy42(s)) {
            return ImageFormat::dmg;
        }
    }
    for (const auto& [ext, format] : kExtensionFormats) {
        if (has_extension(file, ext)) {
            return format;
        }
    }
    if (!has_extension(file, ".dmg") && !has_koly(file)) {
        if (const auto packed = detect_packed_format(file); packed != PackedFormat::unknown) {
            return image_format_of(packed);
        }
        if (const auto disk = detect_virtual_disk(file); disk != VirtualDiskFormat::unknown) {
            return image_format_of(disk);
        }
    }
    // A .gcm file is a GameCube disc and a .wud file is a Wii U disc, both as 2048-byte sectors.
    if (has_extension(file, ".iso") || has_extension(file, ".gcm") || has_extension(file, ".wud")) {
        return ImageFormat::iso;
    }
    if (has_extension(file, ".toast")) {
        return ImageFormat::toast;
    }
    if (has_extension(file, ".cdr")) {
        return ImageFormat::cdr;
    }
    if (has_extension(file, ".dmg") || has_extension(file, ".sparseimage") || has_extension(file, ".sparsebundle") ||
        has_extension(file, ".image") || dmg::is_sparse_bundle(file)) {
        return ImageFormat::dmg;
    }
    if (has_extension(file, ".e01") || has_extension(file, ".ex01") || has_extension(file, ".s01") ||
        is_ewf_file(file)) {
        return ImageFormat::ewf;
    }
    std::ifstream in(file, std::ios::binary);
    // The signatures of an IBP file ("IBP file") and of the .ibdat file of a debug dump.
    std::array<char, 26> head{};
    in.read(head.data(), head.size());
    if (in && std::memcmp(head.data(), "IBP file\0\0\xAA\xBB\xCC\xDD\xEE\xFF", 16) == 0) {
        return ImageFormat::isobuster;
    }
    if (in && std::memcmp(head.data(), "ISOBUSTER DEBUG DUMP FILE ", 26) == 0) {
        return ImageFormat::isobuster_dump;
    }
    in.clear();
    std::array<char, 4> koly{};
    in.seekg(-512, std::ios::end);
    in.read(koly.data(), 4);
    if (in && std::memcmp(koly.data(), "koly", 4) == 0) {
        return ImageFormat::dmg;
    }
    in.clear();
    std::array<char, 12> footer{};
    in.seekg(-12, std::ios::end);
    in.read(footer.data(), 12);
    if (in && (std::memcmp(footer.data(), "NER5", 4) == 0 || std::memcmp(footer.data() + 4, "NERO", 4) == 0)) {
        return ImageFormat::nero;
    }
    in.clear();
    std::array<char, 5> magic{};
    in.seekg(32769);
    in.read(magic.data(), 5);
    if (in && std::memcmp(magic.data(), "CD001", 5) == 0) {
        return ImageFormat::iso;
    }
    in.close();
    if (starts_with_sync(file)) {
        return ImageFormat::raw;
    }
    // A floppy disk image (.img, .ima, .vfd, .flp, .dsk, or .st of an Atari ST) is a plain file of 512-byte sectors.
    // It reads as a file of user data, and the image browser finds its file system (FAT, an Ensoniq disk and others).
    for (const char* ext : {".img", ".ima", ".vfd", ".flp", ".dsk", ".st"}) {
        std::error_code ec;
        const auto size = std::filesystem::file_size(file, ec);
        if (has_extension(file, ext) && !ec && size >= kUserSectorBytes && size % 512 == 0) {
            return ImageFormat::iso;
        }
    }
    return ImageFormat::unknown;
}

/// An encrypted DMG file, sparse image or sparse bundle.
bool image_needs_password(const std::filesystem::path& file) {
    return detect_image_format(file) == ImageFormat::dmg && dmg_needs_password(file);
}

/// Opens the file with the reader of its format, then takes the DPM file next to it when the image has no DPM data
/// of its own. A DPM file that cannot be read is left out.
Result<std::unique_ptr<DiscImage>> open_disc_image(const std::filesystem::path& file, const ImageOpenOptions& options) {
    const auto* info = format_info(detect_image_format(file));
    if (info != nullptr) {
        auto image = info->open(file, options);
        if (image.ok() && image.value()->dpm().empty()) {
            std::error_code ignored;
            const auto dpm_file = formats::dpm_file_for(file);
            if (dpm_file != file && std::filesystem::is_regular_file(dpm_file, ignored)) {
                if (auto dpm = formats::read_dpm_file(dpm_file); dpm.ok()) {
                    image.value()->set_dpm(std::move(dpm.value()));
                }
            }
        }
        return image;
    }
    return fail(ErrorCode::invalid_argument, "Not a known disc image: " + path_to_utf8(file));
}

/// One track of 2048-byte sectors from LBA 0.
Result<std::unique_ptr<DiscImage>> open_iso_image(const std::filesystem::path& file) {
    std::error_code error;
    const u64 size = std::filesystem::file_size(file, error);
    if (error) {
        return fail(ErrorCode::not_found, "Cannot open " + path_to_utf8(file));
    }
    const u64 sectors = size / kUserSectorBytes;
    if (sectors == 0 || sectors > 0x7FFFFFFF) {
        return fail(ErrorCode::parse, path_to_utf8(file) + " has no whole 2048-byte sector");
    }
    DiscLayout layout;
    const auto end = static_cast<s32>(sectors);
    layout.sessions.push_back({1, end, 0});
    ImageTrack t;
    t.mode = TrackMode::mode1;
    t.control = kControlData;
    t.end = end;
    layout.tracks.push_back(t);
    ImageExtent e;
    e.count = static_cast<u32>(sectors);
    e.sector_bytes = kUserSectorBytes;
    e.stride = kUserSectorBytes;
    e.mode = TrackMode::mode1;
    return std::make_unique<DiscImage>(std::move(layout), std::vector<std::filesystem::path>{file},
                                       std::vector<ImageExtent>{e});
}

/// Copies the user data of the first data track through track_source(), 64 sectors at a time.
Result<void> write_user_data_image(const std::filesystem::path& file, DiscImage& image,
                                   const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    const auto& tracks = image.layout().tracks;
    const auto data =
        std::find_if(tracks.begin(), tracks.end(), [](const ImageTrack& t) { return t.mode != TrackMode::audio; });
    if (data == tracks.end()) {
        return fail(ErrorCode::invalid_argument, "The image has no data track");
    }
    auto source = image.track_source(static_cast<usize>(data - tracks.begin()));
    if (!source.ok()) {
        return source.error();
    }
    auto temp = file;
    temp += ".part";
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    const auto abandon = [&](Error error) -> Result<void> {
        out.close();
        std::error_code ignored;
        std::filesystem::remove(temp, ignored);
        return error;
    };
    if (!out) {
        return abandon(fail(ErrorCode::io, "Cannot write " + path_to_utf8(file)));
    }
    const u64 total = source.value()->block_count();
    std::vector<u8> buffer(usize{64} * kUserSectorBytes);
    for (u64 at = 0; at < total;) {
        if (is_cancelled(cancel)) {
            return abandon(fail(ErrorCode::conflict, "The write was cancelled"));
        }
        const auto n = static_cast<u32>(std::min<u64>(64, total - at));
        if (auto r = source.value()->read(at, n, buffer); !r.ok()) {
            return abandon(r.error());
        }
        out.write(reinterpret_cast<const char*>(buffer.data()),
                  static_cast<std::streamsize>(usize{n} * kUserSectorBytes));
        if (!out) {
            return abandon(fail(ErrorCode::io, "Cannot write " + path_to_utf8(file)));
        }
        at += n;
        if (progress) {
            progress(static_cast<f64>(at) / static_cast<f64>(total));
        }
    }
    out.close();
    std::error_code error;
    std::filesystem::rename(temp, file, error);
    if (error) {
        return abandon(fail(ErrorCode::io, "Cannot rename " + path_to_utf8(temp) + ": " + error.message()));
    }
    return {};
}

namespace {

/// The mode and stored size of a CUE track type.
struct CueType {
    TrackMode mode{TrackMode::audio};  ///< The mode.
    u32 sector_bytes{2352};            ///< The stored bytes of a sector.
    u32 stride{2352};                  ///< The bytes from one sector to the next.
    bool sub{false};                   ///< 96 bytes of raw sub-channel after each sector (CDG).
};

/// Gives the mode and the size of a CUE track type, for example MODE1/2352.
std::optional<CueType> cue_type(std::string_view type) {
    std::string u(type);
    std::transform(u.begin(), u.end(), u.begin(),
                   [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c; });
    if (u == "AUDIO") {
        return CueType{TrackMode::audio, 2352, 2352, false};
    }
    if (u == "CDG") {
        return CueType{TrackMode::audio, 2352, 2448, true};
    }
    if (u == "MODE1/2048") {
        return CueType{TrackMode::mode1, 2048, 2048, false};
    }
    if (u == "MODE1/2352") {
        return CueType{TrackMode::mode1, 2352, 2352, false};
    }
    if (u == "MODE2/2048") {
        return CueType{TrackMode::mode2, 2048, 2048, false};
    }
    if (u == "MODE2/2336" || u == "CDI/2336") {
        return CueType{TrackMode::mode2, 2336, 2336, false};
    }
    if (u == "MODE2/2352" || u == "CDI/2352") {
        return CueType{TrackMode::mode2, 2352, 2352, false};
    }
    return std::nullopt;
}

/// Gives the session number of a "REM SESSION nn" line, or 0.
int rem_session(const std::vector<formats::CueRem>& rems) {
    for (const auto& r : rems) {
        std::string key = r.key;
        std::transform(key.begin(), key.end(), key.begin(),
                       [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c; });
        if (key == "SESSION") {
            return std::atoi(r.value.c_str());
        }
    }
    return 0;
}

/// Gives the TrackControl bits of the FLAGS of a track.
u8 cue_control(const formats::CueTrack& t, TrackMode mode) {
    u8 control = mode == TrackMode::audio ? 0 : kControlData;
    for (const auto& f : t.flags) {
        if (f == "DCP") {
            control |= kControlCopy;
        } else if (f == "4CH") {
            control |= kControlFourChannel;
        } else if (f == "PRE") {
            control |= kControlPreEmphasis;
        }
    }
    return control;
}

}  // namespace

/// Lays the tracks of each FILE block one after the other. A new session starts after the lead-out and the lead-in
/// of the session before it (11,250 sectors after the first session, 6,750 after the others) and a pregap of 150
/// sectors when the track has no pregap.
Result<std::unique_ptr<DiscImage>> open_cue_image(const std::filesystem::path& cue) {
    auto sheet = formats::read_cue(cue);
    if (!sheet.ok()) {
        return sheet.error();
    }
    const auto folder = cue.parent_path();
    DiscLayout layout;
    layout.catalog = sheet.value().catalog;
    std::vector<std::filesystem::path> files;
    std::vector<ImageExtent> extents;
    s32 cursor = 0;
    int session = std::max(1, rem_session(sheet.value().rems));
    int next_session = 0;
    bool first_track = true;
    for (const auto& f : sheet.value().files) {
        std::string ftype = f.type;
        std::transform(ftype.begin(), ftype.end(), ftype.begin(),
                       [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c; });
        if (ftype != "BINARY" && ftype != "MOTOROLA") {
            return fail(ErrorCode::unsupported, "The FILE \"" + f.path + "\" is " + f.type +
                                                    ": only BINARY and MOTOROLA files can be opened as a disc image");
        }
        if (f.tracks.empty()) {
            continue;
        }
        const auto path = folder / path_from_utf8(f.path);
        std::error_code error;
        const u64 file_bytes = std::filesystem::file_size(path, error);
        if (error) {
            return fail(ErrorCode::not_found, "Cannot find " + path_to_utf8(path));
        }
        const usize file_index = files.size();
        files.push_back(path);
        for (usize i = 0; i < f.tracks.size(); ++i) {
            const auto& t = f.tracks[i];
            const auto type = cue_type(t.type);
            if (!type) {
                return fail(ErrorCode::unsupported, "Track " + std::to_string(t.number) + " has the type " + t.type);
            }
            if (t.indexes.empty()) {
                return fail(ErrorCode::parse, "Track " + std::to_string(t.number) + " has no INDEX");
            }
            if (next_session != 0 && next_session != session) {
                if (layout.sessions.empty() || layout.sessions.back().number != session) {
                    layout.sessions.push_back({session, cursor, 0});
                }
                cursor += layout.sessions.size() == 1 ? 11250 : 6750;
                session = next_session;
            }
            next_session = 0;
            const bool session_start =
                !first_track && !layout.tracks.empty() && layout.tracks.back().session != session;
            ImageTrack track;
            track.number = t.number;
            track.session = session;
            track.mode = type->mode;
            track.control = cue_control(t, type->mode);
            track.isrc = t.isrc;
            const u32 first_frames = t.indexes.front().frames;
            u32 unstored = t.pregap.value_or(0);
            const bool has_pregap = t.pregap.has_value() || t.indexes.front().number == 0;
            if (session_start && !has_pregap) {
                unstored = 150;
            }
            track.pregap = cursor;
            const s32 base = cursor + static_cast<s32>(unstored);
            track.start = base;
            for (const auto& index : t.indexes) {
                const s32 at = base + static_cast<s32>(index.frames - first_frames);
                if (index.number == 1) {
                    track.start = at;
                } else if (index.number > 1) {
                    track.indexes.push_back(at);
                }
            }
            const u64 file_sectors = file_bytes / type->stride;
            const u64 end_frames = i + 1 < f.tracks.size() && !f.tracks[i + 1].indexes.empty()
                                       ? f.tracks[i + 1].indexes.front().frames
                                       : file_sectors;
            if (end_frames <= first_frames) {
                return fail(ErrorCode::parse, "Track " + std::to_string(t.number) + " has no sectors in its file");
            }
            const u32 count = static_cast<u32>(end_frames - first_frames);
            ImageExtent e;
            e.first = base;
            e.count = count;
            e.file = file_index;
            e.offset = u64{first_frames} * type->stride;
            e.sector_bytes = type->sector_bytes;
            e.stride = type->stride;
            e.mode = type->mode;
            e.big_endian = ftype == "MOTOROLA" && type->mode == TrackMode::audio;
            if (type->sub) {
                e.sub_file = file_index;
                e.sub_offset = e.offset + type->sector_bytes;
                e.sub_stride = type->stride;
                e.sub_format = SubFormat::raw;
            }
            extents.push_back(e);
            track.end = base + static_cast<s32>(count) + static_cast<s32>(t.postgap.value_or(0));
            cursor = track.end;
            layout.tracks.push_back(std::move(track));
            first_track = false;
            next_session = rem_session(t.rems);
        }
    }
    if (layout.tracks.empty()) {
        return fail(ErrorCode::parse, "The CUE sheet has no tracks");
    }
    if (layout.sessions.empty() || layout.sessions.back().number != session) {
        layout.sessions.push_back({session, cursor, 0});
    }
    // Each lead-out is the end of the last track of its session; the disc type follows the modes.
    for (auto& s : layout.sessions) {
        for (const auto& t : layout.tracks) {
            if (t.session == s.number) {
                s.leadout = t.end;
                if (t.mode == TrackMode::mode2) {
                    s.disc_type = 0x20;
                }
            }
        }
    }
    if (!layout.valid()) {
        return fail(ErrorCode::parse, "The tracks of the CUE sheet do not make a valid disc");
    }
    return std::make_unique<DiscImage>(std::move(layout), std::move(files), std::move(extents));
}

}  // namespace dc::fs
