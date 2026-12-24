// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// CD+G, CD+EG and CD+MIDI rips: finds the graphics and the MIDI data in the R to W sub-channel of an
/// audio CD. It writes a .cdg file next to the audio file of each track (the MP3+G and FLAC+G form) for
/// graphics, and a Standard MIDI File (.mid) for MIDI data. Run it on a worker thread.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/cdg.hpp>
#include <deckcast/cd/disc_reader.hpp>
#include <deckcast/cd/subcode_modes.hpp>
#include <deckcast/cd/toc.hpp>
#include <deckcast/disc_jobs/gap_plan.hpp>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace dc::disc_jobs {

/// How the drive gives the R to W data of a disc, and what the data is.
struct CdgFormat {
    cd::SubchannelMode subchannel{cd::SubchannelMode::raw};  ///< The sub-channel of the reads: raw or rw.
    cd::RwLayout layout{cd::RwLayout::packs};                ///< The form of the R to W data.
    usize cdg_packs{0};                                      ///< The CD+G (0x09) packs with good parity in the sample.
    usize eg_packs{0};    ///< The CD+EG item 2 (0x0A) packs with good parity in the sample.
    usize midi_packs{0};  ///< The CD+MIDI (0x18) packs with good parity in the sample.

    /// Tells if the disc has graphics: CD+G or CD+EG packs. A format with no counts (made by hand, for
    /// example for a demo disc) is CD+G.
    [[nodiscard]] bool graphics() const noexcept { return cdg_packs + eg_packs > 0 || midi_packs == 0; }

    /// Tells if the disc has MIDI data.
    [[nodiscard]] bool midi() const noexcept { return midi_packs > 0; }

    /// Gives the name of the kind: "CD+G", "CD+EG", "CD+MIDI", "CD+G and CD+MIDI" or "CD+EG and CD+MIDI".
    /// A format with no counts is "CD+G".
    [[nodiscard]] std::string kind() const;
};

/// The least good graphics and MIDI packs that a sample must have.
inline constexpr usize kSubcodeMinPacks = 8;

/// Finds the layout of the R to W data of consecutive sectors (96 bytes each): it decodes the data in
/// each layout, and keeps the layout with the most CD+G, CD+EG and CD+MIDI packs with good parity. It
/// gives nothing when no layout has at least kSubcodeMinPacks of them. The subchannel field of the
/// result is raw.
[[nodiscard]] std::optional<CdgFormat> detect_subcode(std::span<const u8> sectors);

/// Looks for CD+G, CD+EG and CD+MIDI data: it reads sample_sectors sectors with the sub-channel at
/// some places in the audio tracks, and finds the layout with detect_subcode(). It tries the raw
/// sub-channel first, then the R to W data of the drive. It gives nothing when the disc has no such
/// data, or the drive cannot read the sub-channel.
[[nodiscard]] std::optional<CdgFormat> detect_cdg(cd::DiscReader& reader, const cd::Toc& toc, s32 sample_sectors = 300);

/// The settings of a CD+G rip.
struct CdgSettings {
    int max_reads{4};       ///< The most new reads of the sectors of a pack with bad parity.
    bool overwrite{false};  ///< Replace files that exist.
};

/// The result of the .cdg and .mid files of one track.
struct CdgTrack {
    int number{0};                    ///< The track number.
    std::filesystem::path file;       ///< The .cdg file, or empty when the disc has no graphics.
    std::filesystem::path midi_file;  ///< The .mid file, or empty when the track has no MIDI data.
    s64 packs{0};                     ///< All packs of the track file: 4 for each sector.
    s64 cdg_packs{0};                 ///< The CD+G graphics packs (0x09).
    s64 eg_packs{0};                  ///< The CD+EG item 2 packs (0x0A).
    s64 midi_packs{0};                ///< The CD+MIDI packs (0x18).
    s64 midi_bytes{0};                ///< The MIDI bytes in the MIDI packs.
    s64 repaired{0};                  ///< Packs with bad parity that a new read made good.
    s64 dropped{0};                   ///< Packs with bad parity after all reads. The file has zeros there.
};

/// The result of a CD+G, CD+EG or CD+MIDI rip.
struct CdgReport {
    std::vector<CdgTrack> tracks;  ///< One for each track file, in order.

    /// Gives the packs with bad parity of all tracks.
    [[nodiscard]] s64 dropped() const noexcept;

    /// Gives the number of .cdg files.
    [[nodiscard]] usize cdg_files() const noexcept;

    /// Gives the number of .mid files.
    [[nodiscard]] usize midi_files() const noexcept;
};

/// Gives the .cdg file of an audio file: the same name with the extension .cdg.
[[nodiscard]] std::filesystem::path cdg_file_for(const std::filesystem::path& audio);

/// Gives the .mid file of an audio file: the same name with the extension .mid.
[[nodiscard]] std::filesystem::path midi_file_for(const std::filesystem::path& audio);

/// Writes the files of each track file of a rip, from the packs of the sectors of the plan, so that
/// they stay in time with the audio file of the same gap mode. outputs has the .cdg file of each track
/// file; the .mid file has the same name with the extension .mid.
/// - When the disc has graphics, each track gets a .cdg file with all packs (CD+G, CD+EG and MIDI).
/// - When a track has MIDI packs, it gets a Standard MIDI File with one tick for each pack (300 ticks
///   in each second). The time of the first sector of the track file is 0.
///
/// A pack with bad parity gets new reads; when they do not repair it, it becomes zero (a pack with no
/// command) and the report counts it. The progress gives the index of the track file and 0 to 1. When
/// cancel becomes true, it fails with conflict. It fails with conflict when a file exists and
/// overwrite is false, with io for a read or write error.
[[nodiscard]] Result<CdgReport> rip_cdg(cd::DiscReader& reader, const cd::Toc& toc, const CdgFormat& format,
                                        std::span<const TrackFile> files,
                                        std::span<const std::filesystem::path> outputs,
                                        const CdgSettings& settings = {},
                                        const std::function<void(usize, f64)>& progress = {},
                                        const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::disc_jobs
