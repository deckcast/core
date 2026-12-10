// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/path.hpp>
#include <deckcast/cd/cdtext.hpp>
#include <deckcast/cd/ddp.hpp>
#include <deckcast/cd/pq_sheet.hpp>
#include <deckcast/mastering/disc.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace dc::mastering {

namespace {

/// The frames that the source converts in one step.
constexpr std::size_t block_frames = 4096;

/// Gives a number of seconds as frames at 44.1 kHz, rounded.
std::int64_t to_frames(double seconds) {
    return static_cast<std::int64_t>(std::llround(seconds * static_cast<double>(cd_sample_rate)));
}

/// Gives the sector that has a frame.
std::int32_t sector_of(std::int64_t frame) {
    return static_cast<std::int32_t>(frame / frames_per_sector);
}

/// Tells if a disc has any text for CD-TEXT.
bool has_text(const DiscInfo& info) {
    if (!info.title.empty() || !info.performer.empty()) {
        return true;
    }
    return std::any_of(info.tracks.begin(), info.tracks.end(), [](const DiscTrack& t) {
        return !t.title.empty() || !t.performer.empty() || !t.songwriter.empty() || !t.composer.empty();
    });
}

/// Makes one CD-TEXT block (English, ISO 8859-1) with the album and the track text.
cd::CdText make_cd_text(const DiscInfo& info) {
    cd::CdTextBlock block;
    block.block = 0;
    block.language = 0x09;
    block.charset = 0x00;
    block.album.title = info.title;
    block.album.performer = info.performer;
    block.album.code = info.upc;
    for (const auto& t : info.tracks) {
        cd::CdTextEntry entry;
        entry.title = t.title;
        entry.performer = t.performer;
        entry.songwriter = t.songwriter;
        entry.composer = t.composer;
        entry.code = t.isrc;
        block.tracks.push_back(std::move(entry));
    }
    cd::CdText text;
    text.blocks.push_back(std::move(block));
    return text;
}

/// The state of the audio source: the position in the stream, the dither and the buffers.
struct SourceState {
    std::span<const formats::PcmAudio> tracks;  ///< The tracks.
    DiscPlan plan;                              ///< The plan, for the start of each track.
    std::optional<dsp::Dither> dither;          ///< The dither, when the options ask for it.
    std::int64_t position{0};                   ///< The next frame of the stream.
    std::size_t track{0};                       ///< The track at the position, or past the last track.
    std::vector<float> floats;                  ///< One block of stereo floats.
    std::vector<std::int16_t> ints;             ///< One block of 16-bit samples.
    std::int64_t clipped{0};                    ///< Samples out of range.
};

/// Fills one block of stereo floats from the position: track audio, or silence in the pauses and
/// after the last track.
void fill_block(SourceState& s, std::size_t frames) {
    s.floats.assign(frames * 2, 0.0F);
    for (std::size_t i = 0; i < frames; ++i) {
        const std::int64_t frame = s.position + static_cast<std::int64_t>(i);
        while (s.track < s.tracks.size() &&
               frame >= s.plan.start_frames[s.track] + static_cast<std::int64_t>(s.tracks[s.track].frames())) {
            ++s.track;
        }
        if (s.track >= s.tracks.size() || frame < s.plan.start_frames[s.track]) {
            continue;
        }
        const auto& audio = s.tracks[s.track];
        const auto offset = static_cast<std::size_t>(frame - s.plan.start_frames[s.track]);
        if (audio.channels == 1) {
            const float v = audio.samples[offset];
            s.floats[i * 2] = v;
            s.floats[i * 2 + 1] = v;
        } else {
            s.floats[i * 2] = audio.samples[offset * audio.channels];
            s.floats[i * 2 + 1] = audio.samples[offset * audio.channels + 1];
        }
    }
}

/// Makes the source over a shared state.
cd::BurnSource make_source(std::shared_ptr<SourceState> state) {
    return [state = std::move(state)](std::span<std::uint8_t> out) -> Result<void> {
        if (out.size() % 4 != 0) {
            return Error{ErrorCode::invalid_argument, "The audio source gives whole stereo frames only."};
        }
        SourceState& s = *state;
        std::size_t done = 0;
        while (done < out.size()) {
            const std::size_t frames = std::min(block_frames, (out.size() - done) / 4);
            fill_block(s, frames);
            for (const float v : s.floats) {
                if (v >= 1.0F || v < -1.0F) {
                    if (std::round(static_cast<double>(v) * 32768.0) > 32767.0 ||
                        std::round(static_cast<double>(v) * 32768.0) < -32768.0) {
                        ++s.clipped;
                    }
                }
            }
            if (s.dither) {
                s.dither->process(s.floats, 2);
            }
            s.ints.resize(s.floats.size());
            dsp::float_to_int16(s.floats, s.ints);
            for (std::size_t i = 0; i < s.ints.size(); ++i) {
                const auto u = static_cast<std::uint16_t>(s.ints[i]);
                out[done + i * 2] = static_cast<std::uint8_t>(u & 0xFFU);
                out[done + i * 2 + 1] = static_cast<std::uint8_t>(u >> 8U);
            }
            done += frames * 4;
            s.position += static_cast<std::int64_t>(frames);
        }
        return {};
    };
}

/// Makes the shared state of a source.
std::shared_ptr<SourceState> make_state(std::span<const formats::PcmAudio> tracks, const DiscPlan& plan,
                                        const DiscAudioOptions& options) {
    auto state = std::make_shared<SourceState>();
    state->tracks = tracks;
    state->plan = plan;
    if (options.dither) {
        state->dither.emplace(16, options.noise_shaping, options.seed);
    }
    return state;
}

/// Writes text to a file.
Result<void> write_text(const std::filesystem::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
    out.close();
    if (!out) {
        return Error{ErrorCode::io, "Cannot write \"" + path_to_utf8(path) + "\"."};
    }
    return {};
}

}  // namespace

/// Places the tracks and their pauses in one stream, then rounds each boundary to a sector.
Result<DiscPlan> disc_layout(std::span<const formats::PcmAudio> tracks, const DiscInfo& info) {
    if (tracks.empty()) {
        return Error{ErrorCode::invalid_argument, "A disc needs one track or more."};
    }
    if (info.tracks.size() != tracks.size()) {
        return Error{ErrorCode::invalid_argument, "The disc data must have one entry for each track."};
    }
    DiscPlan plan;
    std::vector<std::int64_t> pause_starts;
    std::int64_t position = 0;
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        const auto& audio = tracks[i];
        if (audio.sample_rate != cd_sample_rate) {
            return Error{ErrorCode::invalid_argument,
                         "Track " + std::to_string(i + 1) + " is not 44.1 kHz. Resample it first."};
        }
        if (audio.channels != 1 && audio.channels != 2) {
            return Error{ErrorCode::invalid_argument, "Track " + std::to_string(i + 1) + " is not mono or stereo."};
        }
        if (audio.frames() == 0) {
            return Error{ErrorCode::invalid_argument, "Track " + std::to_string(i + 1) + " has no audio."};
        }
        const double pause_s = info.tracks[i].pause_s;
        if (pause_s < 0.0 || !std::isfinite(pause_s)) {
            return Error{ErrorCode::invalid_argument, "The pause of a track cannot be negative."};
        }
        const std::int64_t pause = i == 0 ? 0 : to_frames(pause_s);
        pause_starts.push_back(position);
        position += pause;
        plan.pause_frames.push_back(pause);
        plan.start_frames.push_back(position);
        position += static_cast<std::int64_t>(audio.frames());
    }
    plan.frames = (position + frames_per_sector - 1) / frames_per_sector * frames_per_sector;
    const std::int32_t total_sectors = sector_of(plan.frames);

    cd::DiscLayout& layout = plan.layout;
    layout.mcn = info.upc;
    std::vector<std::int32_t> index1;
    std::vector<std::int32_t> index0;
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        index1.push_back(sector_of(plan.start_frames[i]));
        index0.push_back(sector_of(pause_starts[i]));
    }
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        const DiscTrack& data = info.tracks[i];
        cd::BurnTrack track;
        track.pregap = i == 0 ? 0 : index1[i] - index0[i];
        const std::int32_t end = i + 1 < tracks.size() ? index0[i + 1] : total_sectors;
        track.sectors = end - index1[i];
        for (const double s : data.index_s) {
            if (s <= 0.0 || !std::isfinite(s)) {
                return Error{ErrorCode::invalid_argument,
                             "An index of track " + std::to_string(i + 1) + " must be after the start of the track."};
            }
            const std::int32_t sector = sector_of(plan.start_frames[i] + to_frames(s)) - index1[i];
            if (sector <= 0 || sector >= track.sectors || (!track.indexes.empty() && sector <= track.indexes.back())) {
                return Error{ErrorCode::invalid_argument, "The indexes of track " + std::to_string(i + 1) +
                                                              " must increase and be inside the track."};
            }
            track.indexes.push_back(sector);
        }
        track.isrc = data.isrc;
        track.pre_emphasis = data.pre_emphasis;
        track.copy_permitted = data.copy_permitted;
        layout.tracks.push_back(std::move(track));
    }
    if (info.cd_text && has_text(info)) {
        layout.cd_text = make_cd_text(info);
    }
    if (auto valid = cd::validate_layout(layout); !valid) {
        return valid.error();
    }
    return plan;
}

/// Makes a source with its own state.
cd::BurnSource disc_audio_source(std::span<const formats::PcmAudio> tracks, const DiscPlan& plan,
                                 const DiscAudioOptions& options) {
    return make_source(make_state(tracks, plan, options));
}

/// Makes the plan, writes the fileset with a source that counts clipped samples, then the PQ sheets.
Result<DdpExportReport> export_ddp(const std::filesystem::path& directory, std::span<const formats::PcmAudio> tracks,
                                   const DiscInfo& info, const DdpExportOptions& options,
                                   const std::function<bool(double)>& progress) {
    auto plan = disc_layout(tracks, info);
    if (!plan) {
        return plan.error();
    }
    auto state = make_state(tracks, plan.value(), options.audio);
    cd::DdpWriteOptions write_options;
    write_options.master_id = options.master_id;
    if (write_options.master_id.empty()) {
        write_options.master_id = info.upc.empty() ? std::string("DECKCAST") : info.upc;
    }
    write_options.checksums = options.checksums;
    if (auto written = cd::write_ddp(directory, plan.value().layout, make_source(state), write_options, progress);
        !written) {
        return written.error();
    }
    if (options.pq_sheet) {
        if (auto text =
                write_text(directory / std::string(pq_sheet_text_name), cd::format_pq_sheet(plan.value().layout));
            !text) {
            return text.error();
        }
        if (auto csv = write_text(directory / std::string(pq_sheet_csv_name), cd::format_pq_csv(plan.value().layout));
            !csv) {
            return csv.error();
        }
    }
    DdpExportReport report;
    report.plan = std::move(plan).value();
    report.clipped = state->clipped;
    return report;
}

}  // namespace dc::mastering
