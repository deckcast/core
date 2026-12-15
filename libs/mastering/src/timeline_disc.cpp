// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/path.hpp>
#include <deckcast/cd/cdtext.hpp>
#include <deckcast/cd/ddp.hpp>
#include <deckcast/cd/pq_sheet.hpp>
#include <deckcast/mastering/disc.hpp>
#include <deckcast/mastering/timeline_disc.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <fstream>
#include <string>
#include <system_error>
#include <utility>

namespace dc::mastering {

namespace {

/// The bytes of one CD sector of audio.
constexpr usize sector_bytes = 2352;

/// The sectors that the sources and the exports process in one step (1 second).
constexpr s64 step_sectors = 75;

/// Gives a sector of the timeline as CD time for a message.
std::string at_time(s64 sector) {
    return format_time(sector_to_samples(sector), TimeFormat::cd_time);
}

/// Tells if a character is an ASCII digit.
bool is_digit(char c) noexcept {
    return c >= '0' && c <= '9';
}

/// Tells if a character is an ASCII letter.
bool is_letter(char c) noexcept {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

/// Gives the upper-case form of an ASCII text.
std::string upper(std::string_view text) {
    std::string out(text);
    for (auto& c : out) {
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
    }
    return out;
}

/// Gives the sector where each track ends: the start of the pause of the next track, or the end of
/// the timeline for the last track.
std::vector<s64> track_ends(const TimelineState& s, s64 end) {
    std::vector<s64> out;
    for (usize i = 0; i < s.tracks.size(); ++i) {
        out.push_back(i + 1 < s.tracks.size() ? s.tracks[i + 1].position - s.tracks[i + 1].pause : end);
    }
    return out;
}

/// Gives the first sector after the last event.
s64 timeline_end(const TimelineState& s) {
    s64 end = 0;
    for (const auto& e : s.events) {
        end = std::max(end, e.end());
    }
    return end;
}

/// Tells if the disc has any CD-Text.
bool has_text(const TimelineState& s) {
    const auto& d = s.disc;
    if (!d.title.empty() || !d.performer.empty() || !d.songwriter.empty() || !d.composer.empty() ||
        !d.arranger.empty() || !d.message.empty()) {
        return true;
    }
    return std::any_of(s.tracks.begin(), s.tracks.end(), [](const TrackMarker& t) {
        const auto& x = t.data;
        return !x.title.empty() || !x.performer.empty() || !x.songwriter.empty() || !x.composer.empty() ||
               !x.arranger.empty() || !x.message.empty();
    });
}

/// Makes one CD-Text block (English, ISO 8859-1) with the album and the track text.
cd::CdText make_text(const TimelineState& s) {
    cd::CdTextBlock block;
    block.language = 0x09;
    block.charset = 0x00;
    block.album.title = s.disc.title;
    block.album.performer = s.disc.performer;
    block.album.songwriter = s.disc.songwriter;
    block.album.composer = s.disc.composer;
    block.album.arranger = s.disc.arranger;
    block.album.message = s.disc.message;
    block.album.code = s.disc.upc;
    for (const auto& t : s.tracks) {
        cd::CdTextEntry e;
        e.title = t.data.title;
        e.performer = t.data.performer;
        e.songwriter = t.data.songwriter;
        e.composer = t.data.composer;
        e.arranger = t.data.arranger;
        e.message = t.data.message;
        e.code = upper(t.data.isrc);
        block.tracks.push_back(std::move(e));
    }
    cd::CdText text;
    text.blocks.push_back(std::move(block));
    return text;
}

/// The state of a disc source: a renderer or a mastered buffer, the dither and the buffers.
struct SourceState {
    std::unique_ptr<Renderer> renderer;                       ///< The renderer, without a mastering chain.
    formats::PcmAudio mastered;                               ///< The mastered program, with a mastering chain.
    std::optional<dsp::Dither> dither;                        ///< The dither, without a mastering chain.
    s64 position{0};                                          ///< The next frame from LBA 0.
    std::vector<f32> floats;                                  ///< One block of floats.
    std::vector<s16> ints;                                    ///< One block of 16-bit values.
    std::shared_ptr<s64> clipped = std::make_shared<s64>(0);  ///< The clipped samples.
};

/// Fills the stereo floats of one block from the renderer or the mastered buffer.
void fill(SourceState& s, usize frames) {
    s.floats.resize(frames * 2);
    if (s.renderer) {
        s.renderer->render(s.floats);
        return;
    }
    const auto& m = s.mastered.samples;
    for (usize i = 0; i < frames * 2; ++i) {
        const usize at = static_cast<usize>(s.position) * 2 + i;
        s.floats[i] = at < m.size() ? m[at] : 0.0F;
    }
}

/// Makes the byte source over a shared state.
cd::BurnSource make_source(std::shared_ptr<SourceState> state) {
    return [state = std::move(state)](std::span<u8> out) -> Result<void> {
        if (out.size() % 4 != 0) {
            return fail(ErrorCode::invalid_argument, "The audio source gives whole stereo frames only.");
        }
        SourceState& s = *state;
        usize done = 0;
        while (done < out.size()) {
            const usize frames = std::min<usize>(Renderer::block_frames, (out.size() - done) / 4);
            fill(s, frames);
            for (const f32 v : s.floats) {
                const f64 scaled = std::round(static_cast<f64>(v) * 32768.0);
                if (scaled > 32767.0 || scaled < -32768.0) {
                    ++*s.clipped;
                }
            }
            if (s.dither) {
                s.dither->process(s.floats, 2);
            } else {
                for (auto& v : s.floats) {
                    v = static_cast<f32>(std::round(static_cast<f64>(v) * 32768.0) / 32768.0);
                }
            }
            s.ints.resize(s.floats.size());
            dsp::float_to_int16(s.floats, s.ints);
            for (usize i = 0; i < s.ints.size(); ++i) {
                const auto u = static_cast<u16>(s.ints[i]);
                out[done + i * 2] = static_cast<u8>(u & 0xFFU);
                out[done + i * 2 + 1] = static_cast<u8>(u >> 8U);
            }
            done += frames * 4;
            s.position += static_cast<s64>(frames);
        }
        return {};
    };
}

/// Writes text to a file.
Result<void> write_text(const std::filesystem::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
    out.close();
    if (!out) {
        return fail(ErrorCode::io, "Cannot write \"" + path_to_utf8(path) + "\".");
    }
    return {};
}

/// Puts a 32-bit little-endian value into a header.
void put_u32(std::array<u8, 44>& h, usize at, u32 v) {
    for (usize i = 0; i < 4; ++i) {
        h[at + i] = static_cast<u8>((v >> (8U * i)) & 0xFFU);
    }
}

/// Puts a 16-bit little-endian value into a header.
void put_u16(std::array<u8, 44>& h, usize at, u16 v) {
    h[at] = static_cast<u8>(v & 0xFFU);
    h[at + 1] = static_cast<u8>(v >> 8U);
}

/// Puts a four-character code into a header.
void put_tag(std::array<u8, 44>& h, usize at, const char* tag) {
    for (usize i = 0; i < 4; ++i) {
        h[at + i] = static_cast<u8>(tag[i]);
    }
}

/// Makes the 44-byte header of a 16-bit stereo 44.1 kHz WAV file with a data size.
std::array<u8, 44> wav_header(u32 data_bytes) {
    std::array<u8, 44> h{};
    put_tag(h, 0, "RIFF");
    put_u32(h, 4, 36 + data_bytes);
    put_tag(h, 8, "WAVE");
    put_tag(h, 12, "fmt ");
    put_u32(h, 16, 16);
    put_u16(h, 20, 1);
    put_u16(h, 22, 2);
    put_u32(h, 24, 44100);
    put_u32(h, 28, 44100 * 4);
    put_u16(h, 32, 4);
    put_u16(h, 34, 16);
    put_tag(h, 36, "data");
    put_u32(h, 40, data_bytes);
    return h;
}

/// Makes the disc, runs the clip check when asked, and makes the audio source: the common start of the exports.
Result<std::pair<DiscExportReport, DiscOutput>> prepare_export(const TimelineState& state, const MediaAudio& media,
                                                               const DiscExportOptions& options,
                                                               const std::function<bool(f64)>& progress) {
    auto disc = make_disc(state);
    if (!disc.ok()) {
        return disc.error();
    }
    auto plan = RenderPlan::make(state, media);
    if (!plan.ok()) {
        return plan.error();
    }
    DiscExportReport report;
    report.disc = disc.value();
    const s64 from = sector_to_samples(report.disc.first_sector);
    const s64 to = from + sector_to_samples(report.disc.sectors);
    if (options.check_clips && !options.audio.master) {
        ClipCheckOptions clip_options;
        clip_options.from = from;
        clip_options.to = to;
        auto clips = check_clips(plan.value(), clip_options,
                                 progress ? [&](f64 p) { return progress(p * 0.2); } : std::function<bool(f64)>{});
        if (!clips.ok()) {
            return clips.error();
        }
        if (clips.value().clips > 0) {
            const s64 first = clips.value().positions.front();
            return fail(ErrorCode::conflict, "Possible digital clipping in audio has been detected at time " +
                                                 format_time(first - from, TimeFormat::cd_time) + " (" +
                                                 std::to_string(clips.value().clips) + " clips). Lower the level.");
        }
        report.clips = std::move(clips).value();
    }
    auto output =
        make_disc_output(plan.value(), report.disc, options.audio,
                         progress ? [&](f64 p) { return progress(0.2 + p * 0.3); } : std::function<bool(f64)>{});
    if (!output.ok()) {
        return output.error();
    }
    report.mastering = output.value().mastering;
    return std::make_pair(std::move(report), std::move(output).value());
}

}  // namespace

/// Checks the length, the character classes and the order of the ISRC fields.
bool valid_isrc(std::string_view isrc) noexcept {
    if (isrc.size() != 12) {
        return false;
    }
    for (usize i = 0; i < 12; ++i) {
        const char c = isrc[i];
        if (i < 2 && !is_letter(c)) {
            return false;
        }
        if (i >= 2 && i < 5 && !is_letter(c) && !is_digit(c)) {
            return false;
        }
        if (i >= 5 && !is_digit(c)) {
            return false;
        }
    }
    return true;
}

/// Checks the 13 digits and the EAN-13 check digit.
bool valid_upc(std::string_view upc) noexcept {
    if (upc.size() != 13 || !std::all_of(upc.begin(), upc.end(), is_digit)) {
        return false;
    }
    int sum = 0;
    for (usize i = 0; i < 12; ++i) {
        sum += (upc[i] - '0') * (i % 2 == 0 ? 1 : 3);
    }
    return (10 - sum % 10) % 10 == upc[12] - '0';
}

/// Applies each Red Book rule to the markers, the events and the disc data.
std::vector<DiscIssue> check_disc(const TimelineState& s) {
    std::vector<DiscIssue> out;
    /// Adds an issue.
    const auto add = [&](DiscIssueLevel level, std::string message, s64 position = -1) {
        out.push_back(DiscIssue{level, std::move(message), position});
    };
    const s64 end = timeline_end(s);
    if (s.tracks.empty()) {
        add(DiscIssueLevel::error, "The disc has no tracks. Add a CD track marker.");
        return out;
    }
    if (s.tracks.size() > 99) {
        add(DiscIssueLevel::error, "The disc has " + std::to_string(s.tracks.size()) + " tracks. A CD holds 99.");
    }
    const s64 first = s.tracks.front().position;
    for (const auto& e : s.events) {
        if (e.start < first && !e.mute) {
            add(DiscIssueLevel::warning,
                "Audio before the first track marker (at " + at_time(e.start) + ") is not on the disc.", e.start);
            break;
        }
    }
    const auto ends = track_ends(s, end);
    for (usize i = 0; i < s.tracks.size(); ++i) {
        const auto& t = s.tracks[i];
        const std::string name = "Track " + std::to_string(i + 1);
        const s64 length = ends[i] - t.position;
        if (length <= 0) {
            add(DiscIssueLevel::error, name + " has no audio after its marker.", t.position);
        } else if (length < min_track_sectors) {
            add(DiscIssueLevel::error, name + " is shorter than 4 seconds (" + at_time(length) + ").", t.position);
        }
        if (!t.data.isrc.empty() && !valid_isrc(t.data.isrc)) {
            add(DiscIssueLevel::error,
                name + " has a bad ISRC \"" + t.data.isrc +
                    "\". Use 12 characters: country (2 letters), registrant (3), year (2 digits), number (5 digits).",
                t.position);
        }
        usize count = 0;
        for (const auto& x : s.indexes) {
            if (x.position > t.position && x.position < ends[i]) {
                ++count;
            }
            if (i + 1 < s.tracks.size() && x.position >= ends[i] && x.position < s.tracks[i + 1].position) {
                add(DiscIssueLevel::error,
                    "An index marker at " + at_time(x.position) + " is in the pause before track " +
                        std::to_string(i + 2) + ".",
                    x.position);
            }
        }
        if (count > 98) {
            add(DiscIssueLevel::error, name + " has more than 99 indexes.", t.position);
        }
    }
    for (const auto& x : s.indexes) {
        if (x.position < first) {
            add(DiscIssueLevel::error, "An index marker at " + at_time(x.position) + " is before the first track.",
                x.position);
        } else if (x.position >= ends.back()) {
            add(DiscIssueLevel::error, "An index marker at " + at_time(x.position) + " is after the end of the disc.",
                x.position);
        }
    }
    const auto& upc = s.disc.upc;
    if (!upc.empty()) {
        if (upc.size() != 13 || !std::all_of(upc.begin(), upc.end(), is_digit)) {
            add(DiscIssueLevel::error, "The catalogue number \"" + upc + "\" must have 13 digits.");
        } else if (!valid_upc(upc)) {
            add(DiscIssueLevel::warning, "The check digit of the catalogue number \"" + upc + "\" is not correct.");
        }
    }
    if (s.disc.cd_text && has_text(s) && s.tracks.size() <= 99) {
        if (auto packs = cd::encode_cd_text(make_text(s)); !packs.ok()) {
            add(DiscIssueLevel::error, "The CD-Text is too long for the lead-in. Shorten the titles and names.");
        }
    }
    const s64 program = end - first;
    const s64 capacity = static_cast<s64>(s.disc.cd_minutes) * 60 * sectors_per_second;
    if (program > capacity) {
        add(DiscIssueLevel::warning, "The program (" + at_time(program) + ") is longer than a " +
                                         std::to_string(s.disc.cd_minutes) + "-minute disc.");
    }
    return out;
}

/// Converts the markers to the tracks of a layout and checks the layout.
Result<TimelineDisc> make_disc(const TimelineState& s) {
    TimelineDisc disc;
    for (auto& issue : check_disc(s)) {
        if (issue.level == DiscIssueLevel::error) {
            return fail(ErrorCode::invalid_argument, issue.message);
        }
        disc.warnings.push_back(std::move(issue));
    }
    const s64 end = timeline_end(s);
    const auto ends = track_ends(s, end);
    disc.first_sector = s.tracks.front().position;
    disc.sectors = end - disc.first_sector;
    disc.layout.mcn = s.disc.upc;
    for (usize i = 0; i < s.tracks.size(); ++i) {
        const auto& t = s.tracks[i];
        cd::BurnTrack track;
        track.pregap = i == 0 ? 0 : static_cast<s32>(t.pause);
        track.sectors = static_cast<s32>(ends[i] - t.position);
        for (const auto& x : s.indexes) {
            if (x.position > t.position && x.position < ends[i]) {
                track.indexes.push_back(static_cast<s32>(x.position - t.position));
            }
        }
        track.isrc = upper(t.data.isrc);
        track.pre_emphasis = t.data.pre_emphasis;
        track.copy_permitted = t.data.copy_permitted;
        disc.layout.tracks.push_back(std::move(track));
    }
    if (s.disc.cd_text && has_text(s)) {
        disc.layout.cd_text = make_text(s);
    }
    if (auto valid = cd::validate_layout(disc.layout); !valid.ok()) {
        return valid.error();
    }
    return disc;
}

/// Makes a source from a renderer with dither, or from the mastered program.
Result<DiscOutput> make_disc_output(std::shared_ptr<const RenderPlan> plan, const TimelineDisc& disc,
                                    const DiscOutputOptions& options, const std::function<bool(f64)>& progress) {
    if (!plan) {
        return fail(ErrorCode::invalid_argument, "The disc output needs a render plan.");
    }
    auto state = std::make_shared<SourceState>();
    DiscOutput out;
    const s64 from = sector_to_samples(disc.first_sector);
    if (options.master) {
        if (options.master->dither_bits != 16) {
            return fail(ErrorCode::invalid_argument, "The mastering chain of a CD must end at 16 bits.");
        }
        auto program = render_range(plan, from, from + sector_to_samples(disc.sectors),
                                    progress ? [&](f64 p) { return progress(p * 0.5); } : std::function<bool(f64)>{});
        if (!program.ok()) {
            return program.error();
        }
        MasteringReport report;
        auto mastered = master_track(program.value(), *options.master, &report,
                                     progress ? [&](f64 p) { return progress(0.5 + p * 0.5); } : MasteringProgress{});
        if (!mastered.ok()) {
            return mastered.error();
        }
        state->mastered = std::move(mastered).value();
        out.mastering = report;
    } else {
        auto renderer = Renderer::make(std::move(plan));
        if (!renderer.ok()) {
            return renderer.error();
        }
        state->renderer = std::move(renderer).value();
        state->renderer->seek(from);
        if (options.dither) {
            state->dither.emplace(16, options.noise_shaping, options.seed);
        }
    }
    out.clipped = state->clipped;
    out.source = make_source(std::move(state));
    return out;
}

/// Writes the tracks of the layout as one FILE block with absolute INDEX times.
formats::CueSheet make_disc_cue(const TimelineDisc& disc, const TimelineState& state, const std::string& audio_file) {
    formats::CueSheet sheet;
    sheet.catalog = disc.layout.mcn;
    sheet.title = state.disc.title;
    sheet.performer = state.disc.performer;
    sheet.songwriter = state.disc.songwriter;
    formats::CueFile file;
    file.path = audio_file;
    file.type = "WAVE";
    const auto starts = cd::layout_track_starts(disc.layout);
    for (usize i = 0; i < disc.layout.tracks.size(); ++i) {
        const auto& bt = disc.layout.tracks[i];
        formats::CueTrack t;
        t.number = static_cast<int>(i + 1);
        if (i < state.tracks.size()) {
            const auto& d = state.tracks[i].data;
            t.title = d.title;
            t.performer = d.performer;
            t.songwriter = d.songwriter;
            if (!d.composer.empty()) {
                t.rems.push_back({"COMPOSER", d.composer});
            }
        }
        t.isrc = bt.isrc;
        if (bt.pre_emphasis) {
            t.flags.emplace_back("PRE");
        }
        if (bt.copy_permitted) {
            t.flags.emplace_back("DCP");
        }
        const auto lba = static_cast<u32>(starts[i]);
        if (bt.pregap > 0) {
            t.indexes.push_back({0, lba - static_cast<u32>(bt.pregap), std::nullopt});
        }
        t.indexes.push_back({1, lba, std::nullopt});
        int number = 2;
        for (const s32 x : bt.indexes) {
            t.indexes.push_back({number++, lba + static_cast<u32>(x), std::nullopt});
        }
        file.tracks.push_back(std::move(t));
    }
    sheet.files.push_back(std::move(file));
    return sheet;
}

/// Prepares the export, writes the fileset through cd::write_ddp(), then the PQ sheets.
Result<DiscExportReport> export_timeline_ddp(const std::filesystem::path& directory, const TimelineState& state,
                                             const MediaAudio& media, const DiscExportOptions& options,
                                             const std::function<bool(f64)>& progress) {
    auto prepared = prepare_export(state, media, options, progress);
    if (!prepared.ok()) {
        return prepared.error();
    }
    auto& [report, output] = prepared.value();
    cd::DdpWriteOptions write_options;
    write_options.master_id = options.master_id;
    if (write_options.master_id.empty()) {
        write_options.master_id = state.disc.upc.empty() ? std::string("DECKCAST") : state.disc.upc;
    }
    write_options.checksums = options.checksums;
    if (auto written = cd::write_ddp(
            directory, report.disc.layout, output.source, write_options,
            progress ? cd::BurnProgress([&](f64 p) { return progress(0.5 + p * 0.5); }) : cd::BurnProgress{});
        !written.ok()) {
        return written.error();
    }
    if (options.pq_sheet) {
        const auto text = directory / std::string(pq_sheet_text_name);
        const auto csv = directory / std::string(pq_sheet_csv_name);
        if (auto r = write_text(text, cd::format_pq_sheet(report.disc.layout)); !r.ok()) {
            return r.error();
        }
        if (auto r = write_text(csv, cd::format_pq_csv(report.disc.layout)); !r.ok()) {
            return r.error();
        }
        report.files.push_back(text);
        report.files.push_back(csv);
    }
    report.clipped = *output.clipped;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(directory, ec)) {
        if (entry.is_regular_file(ec) &&
            std::find(report.files.begin(), report.files.end(), entry.path()) == report.files.end()) {
            report.files.push_back(entry.path());
        }
    }
    std::sort(report.files.begin(), report.files.end());
    return std::move(report);
}

/// Prepares the export, streams the audio into the WAV file, then writes the CUE sheet.
Result<DiscExportReport> export_timeline_wav_cue(const std::filesystem::path& directory, std::string_view name,
                                                 const TimelineState& state, const MediaAudio& media,
                                                 const DiscExportOptions& options,
                                                 const std::function<bool(f64)>& progress) {
    if (name.empty()) {
        return fail(ErrorCode::invalid_argument, "The export needs a file name.");
    }
    auto prepared = prepare_export(state, media, options, progress);
    if (!prepared.ok()) {
        return prepared.error();
    }
    auto& [report, output] = prepared.value();
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    const std::string wav_name = std::string(name) + ".wav";
    const auto wav_path = directory / path_from_utf8(wav_name);
    const auto cue_path = directory / path_from_utf8(std::string(name) + ".cue");
    const u64 bytes = static_cast<u64>(report.disc.sectors) * sector_bytes;
    if (bytes > 0xFFFFFFFFULL - 36) {
        return fail(ErrorCode::invalid_argument, "The disc is too long for one WAV file.");
    }
    {
        std::ofstream out(wav_path, std::ios::binary | std::ios::trunc);
        if (!out) {
            return fail(ErrorCode::io, "Cannot write \"" + path_to_utf8(wav_path) + "\".");
        }
        const auto header = wav_header(static_cast<u32>(bytes));
        out.write(reinterpret_cast<const char*>(header.data()), static_cast<std::streamsize>(header.size()));
        std::vector<u8> block(static_cast<usize>(step_sectors) * sector_bytes);
        for (s64 done = 0; done < report.disc.sectors; done += step_sectors) {
            const auto n = static_cast<usize>(std::min(step_sectors, report.disc.sectors - done)) * sector_bytes;
            std::span<u8> part(block.data(), n);
            if (auto r = output.source(part); !r.ok()) {
                return r.error();
            }
            out.write(reinterpret_cast<const char*>(part.data()), static_cast<std::streamsize>(n));
            if (progress && !progress(0.5 + 0.5 * static_cast<f64>(done + step_sectors) /
                                                static_cast<f64>(std::max<s64>(1, report.disc.sectors)))) {
                out.close();
                std::filesystem::remove(wav_path, ec);
                return fail(ErrorCode::conflict, "The export was cancelled.");
            }
        }
        out.close();
        if (!out) {
            return fail(ErrorCode::io, "Cannot write \"" + path_to_utf8(wav_path) + "\".");
        }
    }
    if (auto r = formats::write_cue(cue_path, make_disc_cue(report.disc, state, wav_name)); !r.ok()) {
        return r.error();
    }
    report.clipped = *output.clipped;
    report.files = {wav_path, cue_path};
    return std::move(report);
}

}  // namespace dc::mastering
