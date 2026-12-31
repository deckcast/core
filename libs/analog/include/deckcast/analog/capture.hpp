// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The files that a software decoder of LaserDiscs and video tapes writes. ld-decode, vhs-decode and cvbs-decode make
/// a set of files with one base name: the video, the metadata, the analogue sound and, for a LaserDisc, the digital
/// track. open_capture() finds the files of a set and gives a Capture. A Capture gives the frames of each kind of set
/// in one form (CompositeFrame), so the colour decoder and the exporters do not depend on the files.
///
/// Two kinds of set exist: the .tbc video with its .tbc.db or .tbc.json metadata, and the CVBS file format (.cvbs, or
/// .cvbsy with .cvbsc, and .meta).

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <array>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::analog {

/// The television systems that a capture can have.
enum class VideoSystem : u8 {
    ntsc,   ///< 525 lines with NTSC colour.
    pal,    ///< 625 lines with PAL colour.
    pal_m,  ///< 525 lines with PAL colour (Brazil).
    secam,  ///< 625 lines with SECAM or MESECAM colour. The colour is frequency modulated.
    other,  ///< Another system. The library shows it without colour.
};

/// Gives the name of a system, for example "PAL-M".
[[nodiscard]] const char* to_string(VideoSystem system) noexcept;

/// Gives the system of a name in the metadata, for example "PAL_M" or "NTSC". Unknown names give other.
[[nodiscard]] VideoSystem parse_video_system(std::string_view name) noexcept;

/// The fixed numbers of a television system.
struct SystemTraits {
    u32 frame_lines{525};          ///< The lines of a frame.
    u32 rate_num{30000};           ///< The frames in a second: rate_num / rate_den.
    u32 rate_den{1001};            ///< See rate_num.
    f64 cycles_per_line{227.5};    ///< The subcarrier cycles in one line.
    f64 burst_level{20.0 / 92.5};  ///< The burst amplitude, when the range from black to white is 1.
    f64 pixel_aspect{6.0 / 7.0};   ///< The width of a pixel at four times the subcarrier, when its height is 1.
    u32 first_active_row{43};      ///< The first row of a CompositeFrame with picture.
    u32 active_rows{480};          ///< The rows with picture.
    bool phase_alternates{false};  ///< The V part of the colour changes its sign on each line (PAL).
};

/// Gives the numbers of a system. other gives the numbers of PAL for 625 lines.
[[nodiscard]] const SystemTraits& traits_of(VideoSystem system) noexcept;

/// The format of the analogue sound.
struct SoundFormat {
    u32 rate{44100};     ///< The samples in a second.
    u16 channels{2};     ///< The channels.
    u16 bits{16};        ///< The bits of a sample. The samples are signed and little-endian.
    u64 data_offset{0};  ///< The first byte of the samples in the file.
    u64 frames{0};       ///< The sample frames in the file.
};

/// What a Capture knows about its set.
struct CaptureInfo {
    VideoSystem system{VideoSystem::ntsc};
    std::string system_name;      ///< The name of the system in the metadata.
    std::string decoder;          ///< The program that made the set, for example "ld-decode". Can be empty.
    std::string tape_format;      ///< The tape format, for example "VHS". Empty for a LaserDisc.
    std::string notes;            ///< The notes of the decoder.
    bool separate_chroma{false};  ///< The set has luma and chroma in two files, as for colour-under tapes.
    bool widescreen{false};       ///< The picture is 16:9 (anamorphic).
    f64 sample_rate{0.0};         ///< The video samples in a second.
    u32 width{0};                 ///< The samples of a line.
    u32 lines{0};                 ///< The lines of a frame.
    u32 active_start{0};          ///< The first sample of the picture in a line.
    u32 active_end{0};            ///< The sample after the last sample of the picture.
    u32 burst_start{0};           ///< The first sample of the colour burst.
    u32 burst_end{0};             ///< The sample after the last sample of the colour burst.
    u64 frames{0};                ///< The frames in the video file.
};

/// The files of a set. An empty path means that the set does not have the file.
struct CaptureFiles {
    std::filesystem::path video;               ///< The composite video, or the luma.
    std::filesystem::path chroma;              ///< The chroma of a tape.
    std::filesystem::path metadata;            ///< The metadata.
    std::filesystem::path dropouts;            ///< The dropout metadata of a CVBS set.
    std::vector<std::filesystem::path> sound;  ///< The analogue sound: one file for each pair of channels.
    std::filesystem::path digital;             ///< The digital track of a LaserDisc (.efm).
    std::filesystem::path digital_index;       ///< The index of the digital track of a CVBS set (.efm.meta).
};

/// A part of a line where the decoder found no usable signal.
struct Dropout {
    u32 row{0};    ///< The row in the frame, as in CompositeFrame.
    u32 start{0};  ///< The first sample.
    u32 end{0};    ///< The sample after the last sample.
};

/// The three codes in the vertical interval of a LaserDisc field: lines 16, 17 and 18. A value of 0 is no code.
using FieldCodes = std::array<u32, 3>;

/// One frame before the colour decode. The rows are in the order of the picture, from the top: line n of the first
/// field is row 2n, and line n of the second field is row 2n + 1. The levels are linear: black is 0 and white is 1.
struct CompositeFrame {
    u32 width{0};             ///< The samples of a row.
    u32 rows{0};              ///< The rows: the lines of both fields.
    std::vector<f32> signal;  ///< The composite video, or the luma when chroma is not empty.
    std::vector<f32> chroma;  ///< The modulated chroma of a tape, around 0. Empty for composite video.
    /// The distance from the line start to the first sample of each row, in samples. PAL at four times the subcarrier
    /// has no whole number of samples in a line, so the rows of a CVBS file start at different places.
    std::vector<f32> row_offset;
    /// The phase of the subcarrier at the first sample of each row, in cycles, against an unknown start for each field.
    std::vector<f64> row_phase;
    std::vector<Dropout> dropouts;      ///< The dropouts of the frame.
    std::array<FieldCodes, 2> codes{};  ///< The codes of both fields, from the metadata or from the lines.

    /// Gives the samples of a row.
    [[nodiscard]] const f32* row(u32 y) const noexcept { return signal.data() + static_cast<usize>(y) * width; }
    /// Gives the chroma of a row. Call it only when chroma is not empty.
    [[nodiscard]] const f32* chroma_row(u32 y) const noexcept { return chroma.data() + static_cast<usize>(y) * width; }
};

/// A range of bytes in a file.
struct ByteSpan {
    u64 offset{0};  ///< The first byte.
    u64 size{0};    ///< The number of bytes.
};

/// An open set. One thread at a time can use a Capture.
class Capture {
public:
    /// Closes the files.
    virtual ~Capture() = default;
    Capture(const Capture&) = delete;
    Capture& operator=(const Capture&) = delete;

    /// Gives the facts of the set.
    [[nodiscard]] const CaptureInfo& info() const noexcept { return info_; }
    /// Gives the files of the set.
    [[nodiscard]] const CaptureFiles& files() const noexcept { return files_; }
    /// Gives the format of a sound file of files().sound. Call it with an index that exists.
    [[nodiscard]] const SoundFormat& sound(usize index) const noexcept { return sound_[index]; }

    /// Reads one frame.
    /// @param frame  The frame, from 0.
    /// @param out    Gets the frame. Its memory is used again when it is large enough.
    /// It fails with invalid_argument for a frame after the end, and with io.
    [[nodiscard]] virtual Result<void> read(u64 frame, CompositeFrame& out) = 0;

    /// Gives the codes of both fields without a decode of the picture.
    /// It fails with the errors of read().
    [[nodiscard]] virtual Result<std::array<FieldCodes, 2>> read_codes(u64 frame) = 0;

    /// Gives the first sample frame of the sound that belongs to a frame. The frame after the last frame gives the end.
    /// @param index  The index of the sound file.
    /// @param frame  The frame, from 0.
    [[nodiscard]] virtual u64 sound_position(usize index, u64 frame) const noexcept;

    /// Gives the bytes of the digital track that belong to a frame. A set without a digital track gives no bytes.
    [[nodiscard]] virtual ByteSpan digital_span(u64 frame) const noexcept = 0;

protected:
    /// Makes the base of a set.
    Capture(CaptureInfo info, CaptureFiles files, std::vector<SoundFormat> sound)
        : info_(std::move(info)), files_(std::move(files)), sound_(std::move(sound)) {}

    CaptureInfo info_;
    CaptureFiles files_;
    std::vector<SoundFormat> sound_;
};

/// Tells if the name of a file is the name of a video or metadata file of a set.
[[nodiscard]] bool is_capture_file(const std::filesystem::path& file);

/// Opens a set from any of its files. It uses the .tbc.db metadata of a .tbc file when it exists, else .tbc.json.
/// It fails with not_found when the video or the metadata does not exist, with parse for damaged metadata, and with
/// unsupported for a set that has no fixed line length (a raw capture).
[[nodiscard]] Result<std::unique_ptr<Capture>> open_capture(const std::filesystem::path& file);

}  // namespace dc::analog
