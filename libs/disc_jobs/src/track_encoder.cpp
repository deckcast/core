// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "track_encoder.hpp"

#include <deckcast/disc_jobs/hdcd_scan.hpp>

#include <system_error>

namespace dc::disc_jobs {

namespace {

/// Gives the error of a finished job, or an empty text for a job that succeeded or still runs.
std::string job_error(const media::JobStatus& status) {
    if (status.state == media::JobState::failed) {
        return status.error.empty() ? "The encode failed" : status.error;
    }
    return status.state == media::JobState::cancelled ? "The encode was cancelled" : "";
}

/// Gives the track number of each output file. A rip with no codec has no encoded files.
std::map<std::filesystem::path, int> numbers_of(const std::vector<FileState>& files) {
    std::map<std::filesystem::path, int> out;
    for (const auto& f : files) {
        out[f.result.output] = f.result.number;
    }
    return out;
}

/// Removes a WAV file whose encode is complete.
void remove_quietly(const std::filesystem::path& file) {
    std::error_code ignored;
    std::filesystem::remove(file, ignored);
}

}  // namespace

/// The callback of the queue finds the track of a job from its output file. The decoded HDCD files are not in the map,
/// so they give no event.
TrackEncoder::TrackEncoder(const std::vector<FileState>& files, const AlbumMetadata& album, const RipSettings& settings,
                           int track_total, std::function<void(int, f64, bool, const std::string&)> on_encode)
    : album_(album),
      settings_(settings),
      track_total_(track_total),
      number_of_output_(numbers_of(files)),
      queue_(settings.encode_threads, [this, on_encode = std::move(on_encode)](const media::JobStatus& status) {
          const auto it = number_of_output_.find(status.output);
          if (on_encode && it != number_of_output_.end()) {
              on_encode(it->second, status.progress, media::is_finished(status.state), job_error(status));
          }
      }) {}

/// Makes the tags and the options, then queues the jobs.
void TrackEncoder::add(FileState& file) {
    auto tags = track_tags(album_, file.result.number, track_total_);
    if (settings_.codec) {
        media::EncoderOptions options;
        options.codec = *settings_.codec;
        options.compression_level = settings_.compression_level;
        options.bit_rate = settings_.bit_rate;
        options.tags = tags;
        if (file.result.hdcd) {
            options.tags.emplace_back(kHdcdTag, kHdcdTagEncoded);
        }
        track_jobs_[file.result.number] = submit(file.result.wav, file.result.output, std::move(options));
    }
    if (file.result.hdcd && settings_.hdcd_decode) {
        add_hdcd(file, std::move(tags));
    }
}

/// Keeps the 24-bit WAV file when the rip has no codec, else encodes it to FLAC.
void TrackEncoder::add_hdcd(FileState& file, Tags tags) {
    auto& result = file.result;
    const auto wav = hdcd_output_for(result.output, ".wav");
    const auto decoded = settings_.codec ? hdcd_output_for(result.output, ".flac") : wav;
    if (!settings_.overwrite && (std::filesystem::exists(wav) || std::filesystem::exists(decoded))) {
        result.hdcd_error = "The file exists: " + decoded.string();
        return;
    }
    if (auto made = write_hdcd_wav(result.wav, wav); !made.ok()) {
        result.hdcd_error = made.error().message;
        return;
    }
    if (!settings_.codec) {
        result.hdcd_output = wav;
        return;
    }
    media::EncoderOptions options;
    options.codec = media::Codec::flac;
    options.compression_level = settings_.codec == media::Codec::flac ? settings_.compression_level : -1;
    options.bits_per_sample = 24;
    options.tags = std::move(tags);
    options.tags.emplace_back(kHdcdTag, kHdcdTagDecoded);
    hdcd_jobs_[result.number] = submit(wav, decoded, std::move(options));
}

/// Adds the job to the queue.
media::JobId TrackEncoder::submit(const std::filesystem::path& wav, const std::filesystem::path& output,
                                  media::EncoderOptions options) {
    media::EncodeJob job;
    job.input = wav;
    job.output = output;
    job.overwrite = settings_.overwrite;
    job.options = std::move(options);
    return queue_.submit(std::move(job));
}

/// Looks up the status of the job in the queue.
std::string TrackEncoder::error_of(const std::map<int, media::JobId>& jobs, int number) const {
    const auto job = jobs.find(number);
    const auto status = job == jobs.end() ? std::nullopt : queue_.status(job->second);
    return status ? job_error(*status) : "The encode did not run";
}

/// Copies the state of each job into the result of its track.
void TrackEncoder::finish(std::vector<FileState>& files) {
    queue_.wait_all();
    if (!settings_.codec) {
        return;
    }
    for (auto& f : files) {
        auto& result = f.result;
        result.encode_error = error_of(track_jobs_, result.number);
        result.encoded = result.encode_error.empty();
        if (result.encoded && !settings_.keep_wav) {
            remove_quietly(result.wav);
        }
        if (!hdcd_jobs_.contains(result.number)) {
            continue;
        }
        result.hdcd_error = error_of(hdcd_jobs_, result.number);
        if (result.hdcd_error.empty()) {
            result.hdcd_output = hdcd_output_for(result.output, ".flac");
            if (!settings_.keep_wav) {
                remove_quietly(hdcd_output_for(result.output, ".wav"));
            }
        }
    }
}

}  // namespace dc::disc_jobs
