// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Reads the MPEG program streams of a Video CD or a Super Video CD. PackFile::open() reads a file once: it finds the
/// packs (each pack goes into one Form 2 sector), the facts of the pictures and the sound, and the access points. The
/// disc writer then copies the packs. check_stream() compares the facts with the rules of the disc format, so that a
/// file that already agrees is not encoded again.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/vcd/disc.hpp>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <functional>
#include <span>
#include <vector>

namespace dc::vcd {

/// The largest pack, and the size of the user data of its sector.
inline constexpr usize kPackBytes = fs::kForm2SectorBytes;

/// What a pack holds.
enum class PackKind : u8 {
    empty,       ///< No stream data: a pack of zeros or of padding.
    video,       ///< Motion video (stream E0).
    still,       ///< A still of normal resolution (stream E1).
    still_high,  ///< A still of high resolution (stream E2).
    audio,       ///< Sound (streams C0 to C2).
};

/// What the pictures of a stream are.
enum class PictureKind : u8 {
    none,        ///< No pictures.
    still,       ///< A still of normal resolution.
    still_high,  ///< A still of high resolution. The stream can also have the still of normal resolution.
    motion,      ///< Motion video.
};

/// The channel mode of MPEG audio, as in its frame header.
enum class AudioMode : u8 {
    stereo,        ///< Two channels.
    joint_stereo,  ///< Two channels with shared bands.
    dual_channel,  ///< Two sounds, one in each channel.
    mono,          ///< One channel.
};

/// The facts of one MPEG audio stream.
struct AudioFacts {
    u8 layer{0};                        ///< The layer, 1 to 3.
    u32 rate{0};                        ///< The sample rate in Hz.
    u32 bits_per_second{0};             ///< The bit rate. 0: a free format.
    AudioMode mode{AudioMode::stereo};  ///< The channel mode.
};

/// A picture where a player can start: its pack has a sequence header, a GOP header and an I-picture.
struct AccessPoint {
    u32 pack{0};  ///< The index of the pack.
    s64 time{0};  ///< The time from the start of the stream in ticks.
};

/// A part of a scan information block (Super Video CD), whose bytes the disc writer fills. A block has 12 bytes. It is
/// in one or two packs. Each picture can have a block.
struct ScanField {
    u32 point{0};         ///< The index of the access point of its group of pictures.
    bool on_point{true};  ///< The block is of the access point itself, not of a later picture of the group.
    u32 pack{0};          ///< The index of the pack.
    u16 offset{0};        ///< The place in the pack.
    u8 first{0};          ///< The first byte of the block that is here.
    u8 count{0};          ///< The number of bytes that are here.
};

/// The facts of a program stream.
struct StreamFacts {
    bool mpeg2{false};                       ///< An MPEG-2 program stream (else MPEG-1).
    PictureKind picture{PictureKind::none};  ///< The kind of the pictures.
    u32 width{0};                            ///< The width of the pictures (of the high-resolution still, if any).
    u32 height{0};                           ///< The height of the pictures.
    f64 frames_per_second{0};                ///< The frame rate.
    u32 pictures{0};                         ///< The number of coded pictures.
    u32 video_bits_per_second{0};            ///< The bit rate in the sequence header. 0: variable.
    std::vector<AudioFacts> audio;           ///< The audio streams.
    u32 mux_bytes_per_second{0};             ///< The multiplex rate in the first pack header.
    usize largest_pack{0};                   ///< The size of the largest pack in bytes.
    s64 duration{0};                         ///< The playing time in ticks. 0 for a still without sound.
    std::vector<AccessPoint> access_points;  ///< The access points in order.
    std::vector<ScanField> scan_fields;      ///< The scan information blocks in order.

    /// Gives the TV system: PAL for 25 frames a second or for a PAL picture height.
    [[nodiscard]] VideoSystem system() const noexcept;
    /// Gives the access point that is nearest to a time, as an index in access_points. The stream must have one.
    [[nodiscard]] usize nearest_access_point(s64 time) const noexcept;
};

/// Options for PackFile::open().
struct OpenOptions {
    const std::atomic<bool>* cancel{nullptr};           ///< When it becomes true, the scan stops.
    std::function<void(u64 done, u64 total)> progress;  ///< Gets the bytes done and the bytes in all.
};

/// A program stream file, as packs of at most kPackBytes. It also reads the .DAT files that a computer copies from a
/// Video CD (RIFF "CDXA" files with raw sectors).
class PackFile {
public:
    /// Opens a file and reads it once. It fails when the file is not an MPEG program stream, or when a pack does not go
    /// into a sector.
    [[nodiscard]] static Result<PackFile> open(const std::filesystem::path& file, const OpenOptions& options = {});

    /// Gives the number of packs.
    [[nodiscard]] u32 packs() const noexcept { return static_cast<u32>(places_.size()); }
    /// Gives what a pack holds.
    [[nodiscard]] PackKind kind(u32 pack) const noexcept { return places_[pack].kind; }
    /// Gives the facts of the stream.
    [[nodiscard]] const StreamFacts& facts() const noexcept { return facts_; }
    /// Gives the path of the file.
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

    /// Reads packs from a first pack. out gets kPackBytes for each pack, with zeros after a short pack.
    Result<void> read(u32 first, std::span<u8> out);

private:
    friend class PackScan;

    /// The place of one pack in the file.
    struct Place {
        u64 offset{0};                   ///< The byte offset.
        u16 size{0};                     ///< The number of bytes.
        PackKind kind{PackKind::empty};  ///< What it holds.
    };

    std::filesystem::path path_;
    std::ifstream file_;
    std::vector<Place> places_;
    StreamFacts facts_;
    std::vector<u8> buffer_;
};

/// Where a stream goes on the disc.
enum class StreamUse : u8 {
    track,    ///< An MPEG track.
    segment,  ///< A segment item.
};

/// Compares the facts of a stream with the rules of the disc format. An empty result means that the stream can go on
/// the disc as it is.
[[nodiscard]] std::vector<Problem> check_stream(const StreamFacts& facts, DiscKind disc, StreamUse use);

}  // namespace dc::vcd
