// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The CD-i real-time record planner. A real-time record mixes audio, video and data sectors that
/// the player reads at 75 sectors each second. The audio sectors are the clock: each audio stream
/// needs one sector in every N sectors (cdi-format.md 7.1). The planner puts the audio sectors at
/// their fixed places, then fills the free places with the video and data payloads in the order
/// that the author gave. A payload that cannot be read before its deadline is reported as late.
///
/// The code is written from the clean-room description `dub/clean-room/cdi-format.md` sections 6
/// and 7.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/cdi.hpp>

#include <span>
#include <string>
#include <vector>

namespace dc::fs {

/// The sectors that a CD-i drive reads in one second.
inline constexpr u32 kCdiSectorsPerSecond = 75;

/// One ADPCM audio stream of a record: already-encoded sound blocks, one for each audio sector.
struct CdiAudioStream {
    u8 channel{0};                         ///< The channel number, 0 to 31.
    u8 coding{0};                          ///< The audio coding byte (formats::CdiAudioFormat::coding).
    u32 interleave{16};                    ///< One audio sector in every interleave sectors.
    u32 first{0};                          ///< The record sector of the first audio sector.
    std::vector<std::vector<u8>> sectors;  ///< The sound blocks (2304 bytes, at most 2324).
};

/// The kind of sector that a payload uses.
enum class CdiPayloadKind : u8 {
    data,   ///< Program data (submode Data). Form 1 when form2 is false.
    video,  ///< Picture data (submode Video).
};

/// A block of video or data bytes that the player must read before a given sector.
struct CdiPayload {
    CdiPayloadKind kind{CdiPayloadKind::data};  ///< The sector kind.
    u8 channel{0};                              ///< The channel number, 0 to 31.
    u8 coding{0};                               ///< The video coding byte, or 0 for data.
    bool form2{false};                          ///< Use Form 2 sectors (2324 bytes, no ECC).
    bool trigger{false};                        ///< Set the trigger bit on the last sector.
    u32 deadline{0};                            ///< The record sector by which all bytes must be read. 0: none.
    std::string label;                          ///< A name for reports, for example the picture file.
    std::vector<u8> bytes;                      ///< The bytes, split into sectors in order.
};

/// A payload that the drive reads too late.
struct CdiLatePayload {
    usize index{0};      ///< The index of the payload in the input.
    std::string label;   ///< The label of the payload.
    u32 last_sector{0};  ///< The record sector of its last sector.
    u32 deadline{0};     ///< Its deadline.
};

/// Options for plan_cdi_record.
struct CdiPlanOptions {
    u8 file_number{1};       ///< The file number of all sectors of the record, 1 to 255.
    bool end_of_file{true};  ///< Set EOF on the last sector, when the record is the last one of its file.
};

/// A planned record and its report.
struct CdiRecordPlan {
    CdiRealtimeFile record;            ///< The sectors, ready for CdiBuilder::add_realtime_file.
    std::vector<CdiLatePayload> late;  ///< Payloads that miss their deadline.
    u32 audio_sectors{0};              ///< The audio sectors.
    u32 payload_sectors{0};            ///< The video and data sectors.
    u32 empty_sectors{0};              ///< The filler sectors.

    /// Gives the play time of the record in seconds.
    [[nodiscard]] f64 seconds() const noexcept {
        return static_cast<f64>(record.subheaders.size()) / kCdiSectorsPerSecond;
    }
};

/// Plans one real-time record. Fails when two audio streams want the same sector, when an
/// interleave is 0, when a channel number is above 31, or when a sound block is longer than 2324
/// bytes. A late payload is not a failure: it is in CdiRecordPlan::late.
[[nodiscard]] Result<CdiRecordPlan> plan_cdi_record(std::span<const CdiAudioStream> audio,
                                                    std::span<const CdiPayload> payloads,
                                                    const CdiPlanOptions& options = {});

}  // namespace dc::fs
