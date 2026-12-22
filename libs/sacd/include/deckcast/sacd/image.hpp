// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The writer of SACD disc images (Scarlet Book, Dub milestone 8, step 6). It writes the high density layer of one
/// disc of a project as an image of 2048-byte sectors without encryption: the master TOC with its text and its two
/// copies, the area TOC of each area (twice) with the track lists, the ISRCs, the genres, the access list, the track
/// text and the index points, and the audio sectors (plain DSD or DST frames).
///
/// The layout comes from the documents of the format, not from the code of other programs (see
/// docs/modules/sacd.md). The image is for archives, for players of SACD image files and for the check of the reader
/// of dc_fs. It is not a cutting master: it has no encryption and no disc mark.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_sink.hpp>
#include <deckcast/sacd/project.hpp>
#include <deckcast/sacd/render.hpp>

#include <atomic>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::sacd {

/// The size of a sector of the image.
inline constexpr u32 kImageSector = 2048;
/// The first sector of the master TOC. Copies of its 10 sectors follow at 520 and 530.
inline constexpr u32 kMasterTocSector = 510;
/// The first sector of the first area TOC.
inline constexpr u32 kFirstAreaSector = 544;

/// Codes one frame of an area as a DST frame. The frame is channels × 4704 bytes, interleaved by channel (byte k of
/// channel c at k × channels + c), with the first sample in bit 7. The coded frame must not be empty and can have one
/// byte more than the plain frame. The writer calls the function from one thread, in the order of the frames.
using FrameCoderFn = std::function<Result<std::vector<u8>>(std::span<const u8> frame, u32 channels)>;

/// The choices of the image writer. The format needs DST in the multi-channel area, so that area is never plain DSD.
struct ImageOptions {
    bool encode_stereo{false};      ///< True: the DST encoder of dc_dsp codes the stereo area. False: plain DSD.
    FrameCoderFn stereo_dst;        ///< Codes the stereo area in place of the DST encoder of dc_dsp.
    FrameCoderFn multichannel_dst;  ///< Codes the multi-channel area in place of the DST encoder of dc_dsp.
};

/// What the writer did with one area.
struct ImageAreaReport {
    bool present{false};         ///< The disc has the area.
    bool dst{false};             ///< The area holds DST frames.
    u32 toc_sector{0};           ///< The first sector of TOC-1.
    u32 toc_sectors{0};          ///< The sectors of one area TOC.
    u32 first_audio{0};          ///< The first audio sector.
    u32 last_audio{0};           ///< The last audio sector.
    u64 frame_bytes{0};          ///< The bytes of all frames, after the coder.
    u32 max_byte_rate{0};        ///< The highest byte rate of the audio sectors, in bytes each second.
    bool over_byte_rate{false};  ///< The byte rate is higher than the format allows, so a player can stop.
    RenderReport render;         ///< The report of the render of the area.
};

/// What the writer did.
struct ImageReport {
    u64 sectors{0};                ///< The sectors of the image.
    ImageAreaReport stereo;        ///< The stereo area.
    ImageAreaReport multichannel;  ///< The multi-channel area.
};

/// Writes the high density layer of a disc of the project to the sink, which must have 2048-byte blocks. The writer
/// checks the disc first (check_project with the file check off) and fails with invalid_argument on the first error.
/// It renders each area with render_area and read, and codes its frames with the coder of the options. It fails with
/// conflict when cancel becomes true, with unsupported for text that the character set of its channel cannot hold,
/// and with the errors of the reader, the coder and the sink. The sink can hold a part of the image after an error.
[[nodiscard]] Result<ImageReport> write_sacd_image(const Project& project, const Disc& disc, const ClipReadFn& read,
                                                   fs::BlockSink& sink, const ImageOptions& options = {},
                                                   const RenderProgressFn& progress = {},
                                                   const std::atomic<bool>* cancel = nullptr);

/// Changes UTF-8 text to the bytes of a character set. ASCII takes U+0020 to U+007E; Latin and Latin with escape
/// codes take the characters to U+00FF. The format does not allow control characters and DEL, but Latin with escape
/// codes takes the escape character. The Asian character sets take ASCII text only, because core has no tables for
/// them. Other text gives unsupported; CharacterSet::none gives invalid_argument.
[[nodiscard]] Result<std::string> encode_sacd_text(std::string_view utf8, CharacterSet charset);

}  // namespace dc::sacd
