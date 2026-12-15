// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Read the frame headers of MPEG audio files (MP1, MP2 and MP3), and find if a file has a constant
/// or a variable bit rate.
///
/// The scan does not decode audio. It skips the ID3v2 tags at the start, finds two frames in sequence,
/// and reads the Xing, Info or VBRI tag in the first frame. A file without such a tag gets a scan of
/// the frame headers that follow. See docs/modules/formats.md.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <filesystem>
#include <optional>
#include <span>

namespace dc::formats {

/// The version of MPEG audio.
enum class MpegVersion : u8 {
    mpeg1,    ///< MPEG-1 (ISO/IEC 11172-3): 32, 44.1 and 48 kHz.
    mpeg2,    ///< MPEG-2 (ISO/IEC 13818-3): 16, 22.05 and 24 kHz.
    mpeg2_5,  ///< MPEG 2.5, an extension: 8, 11.025 and 12 kHz.
};

/// The channel mode of an MPEG audio frame.
enum class MpegChannelMode : u8 {
    stereo = 0,        ///< Two independent channels.
    joint_stereo = 1,  ///< Two channels with joint coding.
    dual_channel = 2,  ///< Two mono channels.
    mono = 3,          ///< One channel.
};

/// The fields of one MPEG audio frame header.
struct MpegFrameHeader {
    MpegVersion version{MpegVersion::mpeg1};            ///< The MPEG version.
    u8 layer{3};                                        ///< The layer: 1, 2 or 3.
    bool crc{false};                                    ///< A 16-bit CRC follows the header.
    u32 bitrate_kbps{0};                                ///< The bit rate in kbit/s.
    u32 sample_rate{0};                                 ///< The sample rate in Hz.
    bool padding{false};                                ///< The frame has one more slot.
    MpegChannelMode channels{MpegChannelMode::stereo};  ///< The channel mode.
    u32 frame_bytes{0};                                 ///< The size of the frame with its header, in bytes.
    u32 samples{0};                                     ///< The samples of each channel in the frame.
};

/// Reads a frame header from its four bytes, big-endian. It gives no value for a word without the sync
/// bits, or with a reserved version, layer, sample rate or emphasis, a free bit rate or a bad bit rate.
[[nodiscard]] std::optional<MpegFrameHeader> parse_mpeg_frame_header(u32 word) noexcept;

/// The bit rate mode of an MPEG audio file.
enum class MpegBitrateMode : u8 {
    constant,  ///< All frames have the same bit rate (CBR).
    variable,  ///< The bit rate changes from frame to frame (VBR or ABR).
};

/// The tag in the first frame of an MPEG audio file that encoders write.
enum class MpegVbrTag : u8 {
    none,  ///< No tag.
    xing,  ///< A "Xing" tag: LAME writes it for VBR and ABR.
    info,  ///< An "Info" tag: LAME writes it for CBR.
    vbri,  ///< A "VBRI" tag of the Fraunhofer encoder, for VBR.
};

/// What scan_mpeg_audio() found.
struct MpegAudioInfo {
    MpegFrameHeader first;                            ///< The header of the first frame.
    MpegBitrateMode mode{MpegBitrateMode::constant};  ///< The bit rate mode.
    MpegVbrTag tag{MpegVbrTag::none};                 ///< The tag in the first frame.
    u64 audio_offset{0};                              ///< The offset of the first frame in the bytes or the file.
    u32 frames{0};                                    ///< The frame headers that the scan read.
    u32 min_kbps{0};                                  ///< The lowest bit rate of the frames that the scan read.
    u32 max_kbps{0};                                  ///< The highest bit rate of the frames that the scan read.
};

/// The bytes after the ID3v2 tags that read_mpeg_audio_info() reads.
inline constexpr usize kMpegScanBytes = 64 * 1024;

/// Gives the size of the ID3v2 tags at the start of the bytes, with their headers and footers. It gives 0
/// when the bytes do not start with an ID3v2 tag. A tag that is longer than the bytes gives its full size.
[[nodiscard]] u64 id3v2_size(std::span<const u8> bytes) noexcept;

/// Scans the bytes of an MPEG audio file from its start. A Xing or VBRI tag gives variable, an Info tag
/// gives constant. Else the frame headers in the bytes give the mode: variable when two bit rates differ.
/// It fails with parse when the bytes have no two MPEG audio frames in sequence.
[[nodiscard]] Result<MpegAudioInfo> scan_mpeg_audio(std::span<const u8> bytes);

/// Reads the ID3v2 tags at the start of the file, then scans head_bytes bytes after them with
/// scan_mpeg_audio(). audio_offset is the offset in the file. It fails with not_found for a file that is not
/// there, with io for a read error, and with parse for a file that is not MPEG audio.
[[nodiscard]] Result<MpegAudioInfo> read_mpeg_audio_info(const std::filesystem::path& file,
                                                         usize head_bytes = kMpegScanBytes);

}  // namespace dc::formats
