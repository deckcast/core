// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "rip_files.hpp"
#include "rip_log_lines.hpp"
#include "rip_repair.hpp"
#include "track_encoder.hpp"

#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/rip_log.hpp>
#include <deckcast/disc_jobs/cover_art.hpp>
#include <deckcast/disc_jobs/cue_sheet.hpp>
#include <deckcast/disc_jobs/rip_session.hpp>
#include <deckcast/media/encode_queue.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <ctime>
#include <set>
#include <utility>

namespace dc::disc_jobs {

namespace {

/// The part of the progress that the reads take. The encodes and the files of the album take the rest.
constexpr f64 kReadShare = 0.95;

/// Gives the time now in UTC as "YYYY-MM-DD HH:MM:SS UTC".
std::string utc_now() {
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &now);
#else
    gmtime_r(&now, &tm);
#endif
    std::array<char, 32> buffer{};
    std::strftime(buffer.data(), buffer.size(), "%Y-%m-%d %H:%M:%S UTC", &tm);
    return buffer.data();
}

/// Writes text to a file, through a temporary file, so that a failure leaves no part-written file.
Result<void> write_text(const std::filesystem::path& file, const std::string& text) {
    if (!write_file_atomic(file, text, true)) {
        return fail(ErrorCode::io, "Cannot write the file " + file.string());
    }
    return {};
}

/// Tells if a track has a file in the list of selected tracks. An empty list selects all tracks.
bool is_selected(const std::vector<int>& tracks, int number) {
    return tracks.empty() || std::find(tracks.begin(), tracks.end(), number) != tracks.end();
}

}  // namespace

/// Counts the words and the sectors, or gives the error.
std::string ctdb_repair_summary(const CtdbRepairReport& repair) {
    if (!repair.repaired) {
        return "not done, " + repair.error;
    }
    return std::to_string(repair.words) + " words in " + std::to_string(repair.sectors.size()) + " sectors repaired";
}

/// Checks each track.
bool RipReport::ok() const noexcept {
    if (!cdg_error.empty() || (cdg && cdg->dropped() > 0)) {
        return false;
    }
    return std::all_of(tracks.begin(), tracks.end(), [](const TrackResult& t) {
        return t.secure() && t.encoded && t.hdcd_error.empty() && (!t.test || t.test->matches()) &&
               (!t.accurate || t.accurate->accurate()) && (!t.ctdb || !t.ctdb->checked || t.ctdb->accurate());
    });
}

/// One run of a rip: the state that its steps share. The steps run in the order of run().
class RipJob::Run {
public:
    /// Takes the inputs of the job.
    Run(RipJob& job, const JobControl& control)
        : job_(job),
          control_(control),
          settings_(job.settings_),
          toc_(job.disc_.toc),
          track_total_(static_cast<int>(toc_.audio_tracks().size())) {}

    /// Rips the tracks, repairs them when that is necessary, waits for the encodes and writes the files of the album.
    [[nodiscard]] Result<RipReport> run() {
        if (track_total_ == 0) {
            return fail(ErrorCode::invalid_argument, "The disc has no audio track");
        }
        if (auto ok = plan_files(); !ok.ok()) {
            return ok.error();
        }
        find_needed_tracks();
        encoder_.emplace(files_, job_.album_, settings_, track_total_, job_.events_.on_encode);
        if (auto ok = read_tracks(); !ok.ok()) {
            return ok.error();
        }
        if (auto ok = repair(); !ok.ok()) {
            return ok.error();
        }
        for (auto* f : deferred_) {
            encoder_->add(*f);
        }
        control_.part(kReadShare, 1.0, "Encoding").report(0.0);
        encoder_->finish(files_);
        collect_tracks();
        write_cover();
        if (may_submit_) {
            make_submission(report_, *ctdb_sum_, *ctdb(), best_, settings_, job_.disc_, job_.album_, all_tracks());
        }
        if (settings_.write_cue && all_tracks()) {
            if (auto ok = write_cue(); !ok.ok()) {
                return ok.error();
            }
        }
        if (auto ok = write_log(); !ok.ok()) {
            return ok.error();
        }
        return std::move(report_);
    }

private:
    /// Gives the CTDB lookup answer.
    [[nodiscard]] const std::optional<cd::CtdbData>& ctdb() const { return job_.databases_.ctdb; }

    /// Tells if the CTDB lookup found the disc.
    [[nodiscard]] bool ctdb_found() const { return ctdb() && ctdb()->found; }

    /// Tells if the report has all audio tracks of the disc.
    [[nodiscard]] bool all_tracks() const { return static_cast<int>(report_.tracks.size()) == track_total_; }

    /// Gives the codec whose extension the file names get.
    [[nodiscard]] media::Codec name_codec() const { return settings_.codec.value_or(media::Codec::flac); }

    /// Makes the file of each selected track, and checks that no file exists.
    [[nodiscard]] Result<void> plan_files() {
        plan_ = plan_track_files(toc_, job_.disc_.pregaps, settings_.gap_mode);
        for (usize k = 0; k < plan_.size(); ++k) {
            const int number = plan_[k].number;
            if (!is_selected(settings_.tracks, number)) {
                continue;
            }
            FileState f;
            f.audio_index = k;
            f.result.number = number;
            f.result.plan = plan_[k];
            auto relative = media::expand_output_template(settings_.name_pattern,
                                                          track_tags(job_.album_, number, track_total_), name_codec());
            if (!relative.ok()) {
                return relative.error();
            }
            const auto output = settings_.output_dir / relative.value();
            f.result.wav = output;
            f.result.wav.replace_extension(".wav");
            f.result.output = settings_.codec ? output : f.result.wav;
            if (!settings_.overwrite) {
                for (const auto& p : {f.result.output, f.result.wav}) {
                    if (std::filesystem::exists(p)) {
                        return fail(ErrorCode::conflict, "The file exists: " + p.string());
                    }
                }
            }
            files_.push_back(std::move(f));
        }
        if (files_.empty()) {
            return fail(ErrorCode::invalid_argument, "No selected track is an audio track of the disc");
        }
        return {};
    }

    /// Finds the TOC tracks whose sectors the files need, and what the rip can do with CTDB. The TOC range of a track
    /// ends at the next track, or at the end of the audio for the last audio track.
    void find_needed_tracks() {
        for (usize k = 0; k < plan_.size(); ++k) {
            const usize index = plan_[k].toc_index;
            const s32 first = toc_.tracks[index].lba;
            const s32 end =
                k + 1 == plan_.size() ? std::min(toc_.track_end(index), toc_.audio_leadout()) : toc_.track_end(index);
            for (const auto& f : files_) {
                if (first < f.result.plan.end && f.result.plan.first < end) {
                    needed_.insert(k);
                }
            }
        }
        // The CTDB check needs the audio of all tracks, in order. The repair and the submission also need the
        // syndromes. A repair changes the files, so the encodes wait for it.
        const bool all_needed = needed_.size() == plan_.size();
        may_repair_ = ctdb_found() && all_needed && static_cast<bool>(settings_.ctdb_parity);
        may_submit_ = ctdb() && all_needed && settings_.ctdb_submit;
        if ((ctdb_found() && all_needed) || may_submit_) {
            ctdb_sum_.emplace(toc_, may_repair_ || may_submit_);
        }
    }

    /// Reads one track securely.
    /// @param k        The position of the track in the plan.
    /// @param sink     Receives the audio.
    /// @param event    The progress event of the track. It can be empty.
    /// @param control  The part of the progress of this read.
    [[nodiscard]] Result<cd::TrackRip> read_track(usize k, const cd::AudioSink& sink,
                                                  const std::function<void(int, f64)>& event,
                                                  const JobControl& control) {
        return cd::rip_track(job_.reader_, toc_, plan_[k].toc_index, settings_.rip, sink,
                             [&, number = plan_[k].number](f64 p) {
                                 if (control.cancelled()) {
                                     return false;
                                 }
                                 if (event) {
                                     event(number, p);
                                 }
                                 control.report(p);
                                 return true;
                             });
    }

    /// Rips each needed track into its files, and queues the encodes.
    [[nodiscard]] Result<void> read_tracks() {
        router_.emplace(files_, may_repair_);
        const f64 share = kReadShare / static_cast<f64>(needed_.size());
        f64 start = 0.0;
        for (const usize k : needed_) {
            const std::string name = "track " + std::to_string(plan_[k].number);
            const auto file =
                std::find_if(files_.begin(), files_.end(), [k](const FileState& f) { return f.audio_index == k; });
            // A track that is read only for the pregap of the next track has no result, so it has no test read.
            const bool test = settings_.test_and_copy && file != files_.end();
            const f64 copy_start = test ? start + share / 2.0 : start;
            std::optional<u32> test_crc;
            if (test) {
                auto tested = test_track(k, control_.part(start, copy_start, "Testing " + name));
                if (!tested.ok()) {
                    return tested.error();
                }
                test_crc = tested.value();
            }
            router_->seek(toc_.tracks[plan_[k].toc_index].lba);
            const auto sink = [this](std::span<const u8> data) {
                if (ctdb_sum_) {
                    ctdb_sum_->add(data);
                }
                return router_->write(data);
            };
            auto ripped = read_track(k, sink, job_.events_.on_rip_progress,
                                     control_.part(copy_start, start + share, "Ripping " + name));
            if (!ripped.ok()) {
                return ripped.error();
            }
            if (file != files_.end()) {
                if (auto ok = finish_track(*file, ripped.value(), test_crc); !ok.ok()) {
                    return ok;
                }
            }
            start += share;
        }
        return {};
    }

    /// Reads a track and gives its CRC. The next read of the track comes from the disc, not from the cache.
    [[nodiscard]] Result<u32> test_track(usize k, const JobControl& control) {
        auto tested =
            read_track(k, [](std::span<const u8>) { return Result<void>{}; }, job_.events_.on_test_progress, control);
        if (!tested.ok()) {
            return tested.error();
        }
        if (settings_.rip.defeat_cache) {
            // A short track can fit in the cache of the drive.
            job_.reader_.defeat_cache(toc_.tracks[plan_[k].toc_index].lba, toc_.audio_leadout());
        }
        return tested.value().crc32;
    }

    /// Closes the file of a track: its end is in the TOC range of the track. Then it checks the track and queues its
    /// encode.
    [[nodiscard]] Result<void> finish_track(FileState& f, const cd::TrackRip& rip, std::optional<u32> test_crc) {
        if (auto ok = f.finish(); !ok.ok()) {
            return ok;
        }
        f.result.rip = rip;
        if (test_crc) {
            f.result.test = TestRead{*test_crc, rip.crc32};
        }
        const auto& accuraterip = job_.databases_.accuraterip;
        if (accuraterip && accuraterip->found) {
            f.result.accurate = cd::match_accuraterip(accuraterip->entries, job_.disc_.accuraterip, f.audio_index,
                                                      rip.accuraterip_v1, rip.accuraterip_v2);
        }
        if (!settings_.codec) {
            f.result.encoded = true;
        }
        if (may_repair_) {
            deferred_.push_back(&f);
        } else {
            encoder_->add(f);
        }
        if (job_.events_.on_track_ripped) {
            job_.events_.on_track_ripped(f.result);
        }
        return {};
    }

    /// Finds the CTDB entry of the rip. When the entry matches with errors, it repairs the files and calculates the
    /// checksums again.
    [[nodiscard]] Result<void> repair() {
        ctdb_complete_ = ctdb_sum_ && ctdb_sum_->complete();
        if (ctdb_complete_ && ctdb_sum_->has_syndromes() && ctdb_found()) {
            best_ = best_ctdb_check(*ctdb_sum_, *ctdb());
        }
        if (!may_repair_ || !best_ || !best_->second.has_errors) {
            return {};
        }
        DiscAudio audio(files_, router_->dropped());
        report_.ctdb_repair = repair_rip(*ctdb_sum_, best_->first, best_->second, settings_, toc_, audio);
        if (!report_.ctdb_repair->repaired) {
            return {};
        }
        if (auto ok = recalculate(audio, files_, job_.disc_, job_.databases_.accuraterip); !ok.ok()) {
            return ok;
        }
        auto again = accumulate_again(audio, toc_);
        if (!again.ok()) {
            return again.error();
        }
        ctdb_sum_.emplace(std::move(again).value());
        return {};
    }

    /// Moves the results into the report, with the CTDB result of each track, and finds the folder and the name of the
    /// album files: the folder of the first file, and the album title.
    void collect_tracks() {
        for (auto& f : files_) {
            report_.tracks.push_back(std::move(f.result));
        }
        if (ctdb_complete_ && ctdb_found()) {
            report_.ctdb_found = true;
            for (const auto& m : ctdb_sum_->match(*ctdb())) {
                for (auto& t : report_.tracks) {
                    if (t.number == m.number) {
                        t.ctdb = m;
                    }
                }
            }
        }
        const auto& first = report_.tracks.front();
        folder_ = first.output.parent_path();
        auto stem =
            media::expand_output_template("{album}", track_tags(job_.album_, first.number, track_total_), name_codec());
        base_ = stem.ok() ? stem.value().stem().string() : std::string("Rip");
    }

    /// Puts the cover in the tags of each encoded file, and writes it as a file in the folder.
    void write_cover() {
        const auto& cover = job_.album_.cover;
        if (!cover || cover->data.empty()) {
            return;
        }
        if (settings_.codec) {
            for (const auto& t : report_.tracks) {
                if (!t.encoded || !t.encode_error.empty()) {
                    continue;
                }
                if (auto ok = embed_cover(t.output, *cover); !ok.ok() && report_.cover_error.empty()) {
                    report_.cover_error = ok.error().message;
                }
            }
        }
        if (auto file = write_cover_file(folder_, *cover, settings_.overwrite); file.ok()) {
            report_.cover = file.value();
        } else if (report_.cover_error.empty()) {
            report_.cover_error = file.error().message;
        }
    }

    /// Writes the CUE sheet of all tracks.
    [[nodiscard]] Result<void> write_cue() {
        const auto& isrcs = job_.disc_.isrcs;
        std::vector<CueTrackFile> cue_files;
        for (const auto& t : report_.tracks) {
            const auto& track = toc_.tracks[t.plan.toc_index];
            CueTrackFile c;
            c.plan = t.plan;
            c.file_name = t.output.lexically_relative(folder_).generic_string();
            const int index = t.plan.number - job_.disc_.first_audio_track();
            if (index >= 0 && static_cast<usize>(index) < isrcs.size()) {
                c.isrc = isrcs[static_cast<usize>(index)];
            }
            c.pre_emphasis = track.pre_emphasis;
            c.copy_permitted = track.copy_permitted;
            cue_files.push_back(std::move(c));
        }
        report_.cue = folder_ / (base_ + ".cue");
        return write_text(
            report_.cue, make_cue_sheet(job_.album_, cue_files, settings_.gap_mode, job_.disc_.mcn, settings_.program));
    }

    /// Makes the text of the log, and writes the file when the settings ask for it.
    [[nodiscard]] Result<void> write_log() {
        cd::RipLog log;
        log.program = settings_.program;
        log.date = settings_.date.empty() ? utc_now() : settings_.date;
        log.artist = job_.album_.artist;
        log.album = job_.album_.title;
        log.drive = job_.disc_.drive;
        log.options = settings_.rip;
        log.c2_used = settings_.rip.use_c2 && job_.reader_.has_c2();
        log.toc = toc_;
        log.accuraterip = job_.disc_.accuraterip;
        log.accuraterip_found = job_.databases_.accuraterip && job_.databases_.accuraterip->found;
        for (const auto& t : report_.tracks) {
            cd::RipLogTrack track;
            track.rip = t.rip;
            // The CRCs of the log cover the audio in the file, so that they can be checked against the file.
            track.rip.crc32 = t.file_crc32;
            track.rip.crc32_skip_zero = t.file_crc32_skip_zero;
            track.accuraterip = t.accurate;
            track.file = t.output.lexically_relative(folder_).generic_string();
            log.tracks.push_back(std::move(track));
        }
        report_.log_text = cd::format_rip_log(log) + rip_log_lines(report_, job_.disc_, settings_, ctdb(), folder_);
        if (!settings_.write_log) {
            return {};
        }
        report_.log = folder_ / (base_ + ".log");
        return write_text(report_.log, report_.log_text);
    }

    RipJob& job_;
    const JobControl& control_;
    const RipSettings& settings_;
    const cd::Toc& toc_;
    int track_total_;
    std::vector<TrackFile> plan_;       // All audio tracks of the disc.
    std::vector<FileState> files_;      // The selected tracks. It does not grow after plan_files().
    std::set<usize> needed_;            // The positions in plan_ of the tracks to read.
    std::vector<FileState*> deferred_;  // The files whose encodes wait for a repair.
    std::optional<AudioRouter> router_;
    std::optional<cd::CtdbAccumulator> ctdb_sum_;
    CtdbBest best_;
    bool may_repair_{false};
    bool may_submit_{false};
    bool ctdb_complete_{false};
    RipReport report_;
    std::filesystem::path folder_;
    std::string base_;
    std::optional<TrackEncoder> encoder_;  // The last member: its threads stop first.
};

/// Keeps the inputs for the runs.
RipJob::RipJob(cd::DiscReader& reader, DiscInfo disc, AlbumMetadata album, RipSettings settings, RipDatabases databases,
               RipEvents events)
    : reader_(reader),
      disc_(std::move(disc)),
      album_(std::move(album)),
      settings_(std::move(settings)),
      databases_(std::move(databases)),
      events_(std::move(events)) {}

/// Makes the state of one run and does its steps.
Result<RipReport> RipJob::execute(const JobControl& control) {
    return Run(*this, control).run();
}

/// Makes a job and runs it with the cancel flag.
Result<RipReport> rip_album(cd::DiscReader& reader, const DiscInfo& disc, const AlbumMetadata& album,
                            const RipSettings& settings, const std::optional<AccurateRipData>& accuraterip,
                            const RipEvents& events, const std::atomic<bool>* cancel,
                            const std::optional<cd::CtdbData>& ctdb) {
    return RipJob(reader, disc, album, settings, {accuraterip, ctdb}, events).run(JobControl({}, cancel));
}

/// Maps each track of the rip to its .cdg file, then rips the packs of the sectors of its file into
/// the .cdg and .mid files.
Result<CdgReport> rip_cdg_files(cd::DiscReader& reader, const DiscInfo& disc, const RipReport& rip,
                                const RipSettings& settings, const std::function<void(int, f64)>& progress,
                                const std::atomic<bool>* cancel) {
    if (!disc.cdg) {
        return fail(ErrorCode::invalid_argument, "The disc has no CD+G, CD+EG or CD+MIDI data");
    }
    if (rip.tracks.empty()) {
        return fail(ErrorCode::invalid_argument, "The rip has no track");
    }
    std::vector<TrackFile> files;
    std::vector<std::filesystem::path> outputs;
    for (const auto& t : rip.tracks) {
        files.push_back(t.plan);
        outputs.push_back(cdg_file_for(t.output));
    }
    CdgSettings cdg;
    cdg.overwrite = settings.overwrite;
    std::function<void(usize, f64)> each;
    if (progress) {
        each = [&](usize f, f64 p) { progress(files[f].number, p); };
    }
    return rip_cdg(reader, disc.toc, *disc.cdg, files, outputs, cdg, each, cancel);
}

/// Expands the folder part of the name pattern, then adds the album title (or the disc kind and a
/// TOC number) as the name.
Result<std::filesystem::path> image_path(const RipSettings& settings, const AlbumMetadata& album,
                                         const DiscInfo& disc) {
    AlbumMetadata named = album;
    if (named.title.empty()) {
        u32 id = 2166136261U;  // FNV-1a of the track starts and the lead-out.
        auto mix = [&id](s32 v) {
            for (int b = 0; b < 4; ++b) {
                id = (id ^ ((static_cast<u32>(v) >> (8 * b)) & 0xFFU)) * 16777619U;
            }
        };
        for (const auto& t : disc.toc.tracks) {
            mix(t.lba);
        }
        mix(disc.toc.leadout);
        std::array<char, 16> hex{};
        std::snprintf(hex.data(), hex.size(), "%08X", static_cast<unsigned>(id));
        named.title = disc.kind() + " " + hex.data();
    }
    const int first = disc.toc.tracks.empty() ? 1 : disc.toc.tracks.front().number;
    const auto tags = track_tags(named, first, static_cast<int>(disc.toc.tracks.size()));
    const auto pattern = std::filesystem::path(settings.name_pattern).parent_path();
    std::filesystem::path folder = settings.output_dir;
    if (!pattern.empty()) {
        auto expanded = media::expand_output_template(pattern.generic_string() + "/x", tags, media::Codec::flac);
        if (!expanded.ok()) {
            return expanded.error();
        }
        folder /= expanded.value().parent_path();
    }
    auto name = media::expand_output_template("{album}", tags, media::Codec::flac);
    if (!name.ok()) {
        return name.error();
    }
    return folder / (name.value().stem().string() + ".bin");
}

}  // namespace dc::disc_jobs
