// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/disc_jobs/karaoke.hpp>

#include <deckcast/base/cancel.hpp>
#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/types.hpp>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <system_error>

namespace dc::disc_jobs {

namespace {

/// The sectors of each read command.
constexpr u32 kReadSectors = 26;

/// The sectors after a pack that hold its delayed symbols: 7 packs, rounded up.
constexpr s32 kDelaySectors = 2;

/// The places of the samples: at most this many audio tracks.
constexpr usize kSampleTracks = 3;

/// Reads the sub-channel of count sectors from lba into sub, 96 bytes each. The audio is not kept.
Result<void> read_subchannel(cd::DiscReader& reader, cd::SubchannelMode mode, s32 lba, u32 count, std::span<u8> sub) {
    const usize raw = cd::raw_read_size(mode);
    std::vector<u8> buffer(usize{kReadSectors} * raw);
    for (u32 done = 0; done < count;) {
        const u32 n = std::min(kReadSectors, count - done);
        const std::span<u8> out(buffer.data(), usize{n} * raw);
        if (auto read = reader.read_raw(lba + static_cast<s32>(done), n, mode, out); !read.ok()) {
            return read.error();
        }
        for (u32 i = 0; i < n; ++i) {
            std::memcpy(sub.data() + usize{done + i} * cd::subchannel_bytes,
                        out.data() + usize{i} * raw + cd::sector_bytes, cd::subchannel_bytes);
        }
        done += n;
    }
    return {};
}

/// Gives pack p of the packs (24 bytes).
std::span<u8> pack_at(std::vector<u8>& packs, usize p) {
    return std::span<u8>(packs).subspan(p * cd::cdg_pack_bytes, cd::cdg_pack_bytes);
}

using dc::write_file_atomic;

}  // namespace

/// Names the kinds of data that the sample has.
std::string CdgFormat::kind() const {
    std::string out;
    if (eg_packs > 0) {
        out = "CD+EG";
    } else if (graphics()) {
        out = "CD+G";
    }
    if (midi_packs > 0) {
        out += out.empty() ? "CD+MIDI" : " and CD+MIDI";
    }
    return out;
}

/// Decodes the sectors in each layout and keeps the layout with the most graphics and MIDI packs.
std::optional<CdgFormat> detect_subcode(std::span<const u8> sectors) {
    std::optional<CdgFormat> best;
    usize best_count = 0;
    for (const auto layout : cd::all_rw_layouts) {
        const auto packs = cd::decode_rw(sectors, layout);
        const auto scan = cd::scan_subcode(packs, 1);
        const usize cdg = scan.good[cd::cdg_command];
        const usize eg = scan.good[cd::cdeg_command];
        const usize midi = scan.good[cd::cdmidi_command];
        if (cdg + eg + midi > best_count) {
            best_count = cdg + eg + midi;
            best = CdgFormat{cd::SubchannelMode::raw, layout, cdg, eg, midi};
        }
    }
    if (best_count < kSubcodeMinPacks) {
        return std::nullopt;
    }
    return best;
}

/// Adds the dropped packs of the tracks.
s64 CdgReport::dropped() const noexcept {
    s64 n = 0;
    for (const auto& t : tracks) {
        n += t.dropped;
    }
    return n;
}

/// Counts the tracks with a .cdg file.
usize CdgReport::cdg_files() const noexcept {
    return static_cast<usize>(
        std::count_if(tracks.begin(), tracks.end(), [](const CdgTrack& t) { return !t.file.empty(); }));
}

/// Counts the tracks with a .mid file.
usize CdgReport::midi_files() const noexcept {
    return static_cast<usize>(
        std::count_if(tracks.begin(), tracks.end(), [](const CdgTrack& t) { return !t.midi_file.empty(); }));
}

/// Changes the extension to .mid.
std::filesystem::path midi_file_for(const std::filesystem::path& audio) {
    auto out = audio;
    out.replace_extension(".mid");
    return out;
}

/// Changes the extension to .cdg.
std::filesystem::path cdg_file_for(const std::filesystem::path& audio) {
    auto out = audio;
    out.replace_extension(".cdg");
    return out;
}

/// Reads a sample in up to three audio tracks, 15 seconds after the start (or in the middle of a
/// short track), first with the raw sub-channel and then with the R to W data.
std::optional<CdgFormat> detect_cdg(cd::DiscReader& reader, const cd::Toc& toc, s32 sample_sectors) {
    const auto audio = toc.audio_tracks();
    for (const auto mode : {cd::SubchannelMode::raw, cd::SubchannelMode::rw}) {
        bool read_ok = false;
        for (usize k = 0; k < audio.size() && k < kSampleTracks; ++k) {
            const auto index = audio[k];
            const s32 length = toc.track_sectors(index);
            const s32 count = std::min(sample_sectors, length);
            if (count <= 0) {
                continue;
            }
            const s32 lba = toc.tracks[index].lba + std::min(15 * cd::sectors_per_second, (length - count) / 2);
            std::vector<u8> sub(static_cast<usize>(count) * cd::subchannel_bytes);
            if (!read_subchannel(reader, mode, lba, static_cast<u32>(count), sub).ok()) {
                break;  // The drive cannot read this sub-channel mode.
            }
            read_ok = true;
            if (auto found = detect_subcode(sub); found) {
                found->subchannel = mode;
                return found;
            }
        }
        if (read_ok) {
            return std::nullopt;  // The drive reads the sub-channel, and it has no graphics or MIDI.
        }
    }
    return std::nullopt;
}

/// For each track file: reads the sub-channel of its sectors and 2 more, decodes the packs, reads
/// again the sectors of each pack with bad parity, and writes the packs of the file.
Result<CdgReport> rip_cdg(cd::DiscReader& reader, const cd::Toc& toc, const CdgFormat& format,
                          std::span<const TrackFile> files, std::span<const std::filesystem::path> outputs,
                          const CdgSettings& settings, const std::function<void(usize, f64)>& progress,
                          const std::atomic<bool>* cancel) {
    if (outputs.size() != files.size()) {
        return fail(ErrorCode::invalid_argument, "Each track file needs one .cdg file");
    }
    if (!settings.overwrite) {
        for (const auto& p : outputs) {
            if (format.graphics() && std::filesystem::exists(p)) {
                return fail(ErrorCode::conflict, "The file exists: " + p.string());
            }
            if (format.midi() && std::filesystem::exists(midi_file_for(p))) {
                return fail(ErrorCode::conflict, "The file exists: " + midi_file_for(p).string());
            }
        }
    }
    const s32 disc_end = toc.leadout;
    CdgReport report;
    for (usize f = 0; f < files.size(); ++f) {
        if (is_cancelled(cancel)) {
            return fail(ErrorCode::conflict, "The rip was cancelled");
        }
        const auto& file = files[f];
        CdgTrack track;
        track.number = file.number;
        const s32 first = file.first;
        const s32 read_end = std::min(file.end + kDelaySectors, std::max(disc_end, file.end));
        const auto sectors = static_cast<u32>(std::max(read_end - first, 0));
        std::vector<u8> sub(usize{sectors} * cd::subchannel_bytes);
        // Read in parts, so that the progress moves and cancel works.
        for (u32 done = 0; done < sectors;) {
            if (is_cancelled(cancel)) {
                return fail(ErrorCode::conflict, "The rip was cancelled");
            }
            const u32 n = std::min<u32>(kReadSectors * 8, sectors - done);
            auto part = std::span<u8>(sub).subspan(usize{done} * cd::subchannel_bytes, usize{n} * cd::subchannel_bytes);
            if (auto read = read_subchannel(reader, format.subchannel, first + static_cast<s32>(done), n, part);
                !read.ok()) {
                return read.error();
            }
            done += n;
            if (progress) {
                progress(f, 0.9 * static_cast<f64>(done) / static_cast<f64>(sectors));
            }
        }
        auto packs = cd::decode_rw(sub, format.layout);
        const auto pack_count = static_cast<usize>(file.sectors()) * 4;
        packs.resize(pack_count * cd::cdg_pack_bytes);
        // At the end of the disc, the delayed symbols of the last packs are in the lead-out, which
        // has no R to W data. Those packs are zero, and they are not counted as dropped.
        const usize complete = usize{sectors} * 4 - std::min<usize>(usize{sectors} * 4, cd::rw_interleave_delay);

        // New reads of the sectors that hold the symbols of each bad pack.
        s32 retried_to = -1;
        for (usize p = 0; p < pack_count; ++p) {
            if (p >= complete || cd::cdg_parity_ok(pack_at(packs, p))) {
                continue;
            }
            const auto s0 = static_cast<s32>(p / 4);
            const auto s1 =
                std::min(static_cast<s32>((p + cd::rw_interleave_delay) / 4), static_cast<s32>(sectors) - 1);
            if (s1 <= retried_to) {
                continue;  // These sectors had their new reads already.
            }
            const auto n = static_cast<u32>(s1 - s0 + 1);
            std::vector<u8> window(usize{n} * cd::subchannel_bytes);
            bool fixed = false;
            for (int r = 0; r < settings.max_reads && !fixed; ++r) {
                reader.defeat_raw_cache(first + s0, disc_end);
                if (!read_subchannel(reader, format.subchannel, first + s0, n, window).ok()) {
                    continue;
                }
                auto decoded = cd::decode_rw(window, format.layout);
                const usize at = p - usize{static_cast<u32>(s0)} * 4;
                if (cd::cdg_parity_ok(pack_at(decoded, at))) {
                    std::memcpy(sub.data() + usize{static_cast<u32>(s0)} * cd::subchannel_bytes, window.data(),
                                window.size());
                    std::memcpy(pack_at(packs, p).data(), pack_at(decoded, at).data(), cd::cdg_pack_bytes);
                    ++track.repaired;
                    fixed = true;
                }
            }
            if (!fixed) {
                retried_to = s1;
            }
        }
        // The new reads can change the symbols of other packs: decode all again, then drop the bad packs.
        if (track.repaired > 0) {
            packs = cd::decode_rw(sub, format.layout);
            packs.resize(pack_count * cd::cdg_pack_bytes);
        }
        for (usize p = 0; p < pack_count; ++p) {
            auto pack = pack_at(packs, p);
            if (!cd::cdg_parity_ok(pack)) {
                std::fill(pack.begin(), pack.end(), u8{0});
                track.dropped += p < complete ? 1 : 0;
                continue;
            }
            switch (pack[0] & 0x3FU) {
                case cd::cdg_command: ++track.cdg_packs; break;
                case cd::cdeg_command: ++track.eg_packs; break;
                case cd::cdmidi_command: ++track.midi_packs; break;
                default: break;
            }
        }
        track.packs = static_cast<s64>(pack_count);
        if (format.graphics()) {
            track.file = outputs[f];
            if (auto written = write_file_atomic(track.file, packs); !written.ok()) {
                return written.error();
            }
        }
        if (track.midi_packs > 0) {
            const auto midi = cd::extract_midi(packs);
            track.midi_bytes = static_cast<s64>(midi.size());
            track.midi_file = midi_file_for(outputs[f]);
            if (auto written = write_file_atomic(track.midi_file, cd::midi_to_smf(midi, pack_count)); !written.ok()) {
                return written.error();
            }
        }
        if (progress) {
            progress(f, 1.0);
        }
        report.tracks.push_back(std::move(track));
    }
    return report;
}

}  // namespace dc::disc_jobs
