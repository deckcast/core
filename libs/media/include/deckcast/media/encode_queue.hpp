// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A queue that encodes audio files on worker threads: after a CD rip, or to convert files.
/// Do not use it from the audio thread: it allocates, locks a mutex and does file I/O.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/formats/pcm.hpp>
#include <deckcast/media/encoder.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace dc::media {

/// The audio of a job: audio in memory, or a file to decode. More than one job can share the same
/// audio in memory, for example to encode one rip to FLAC and to MP3.
using EncodeInput = std::variant<std::shared_ptr<const formats::PcmAudio>, std::filesystem::path>;

/// One file to encode.
struct EncodeJob {
    EncodeInput input;             ///< The audio to encode.
    std::filesystem::path output;  ///< The file to write. The job makes the folders that do not exist.
    EncoderOptions options;        ///< The codec and the tags. The sample rate and the channels come from the input.
    bool overwrite{false};         ///< Replace a file that exists. When false, the job fails with conflict.
};

/// Gives the progress of a job, 0 to 1. Return false to cancel the job.
using EncodeProgress = std::function<bool(f64)>;

/// Encodes one job on the thread that calls it. It fails with conflict when the output exists and
/// overwrite is false, or when progress cancels the job. A failed or cancelled job leaves no output file.
[[nodiscard]] Result<void> run_encode_job(const EncodeJob& job, const EncodeProgress& progress = {});

/// Makes an output path from a pattern and the tags, and adds the file extension of the codec.
/// The pattern uses "/" between folders. "{key}" gives the value of a tag (the key is compared without
/// case), "{key:N}" gives the first number in the value with N digits (for example "{tracknumber:2}"
/// gives "03" for "3/12"), and "{{" and "}}" give "{" and "}". A missing tag gives "Unknown". Characters
/// that a file system does not accept become "_". It fails with parse when a brace is not closed.
[[nodiscard]] Result<std::filesystem::path> expand_output_template(
    std::string_view pattern, const std::vector<std::pair<std::string, std::string>>& tags, Codec codec);

/// The identifier of a job in an EncodeQueue. The first job has the value 1.
using JobId = u64;

/// The state of a job in an EncodeQueue.
enum class JobState {
    queued,     ///< The job waits for a worker.
    running,    ///< A worker encodes the job.
    done,       ///< The output file is complete.
    failed,     ///< The job stopped with an error. JobStatus::error tells why.
    cancelled,  ///< The job was cancelled.
};

/// Gives the English name of a job state, for logs.
[[nodiscard]] const char* to_string(JobState state) noexcept;

/// Tells if a job in this state will not change again.
[[nodiscard]] constexpr bool is_finished(JobState state) noexcept {
    return state == JobState::done || state == JobState::failed || state == JobState::cancelled;
}

/// The status of a job, at one time.
struct JobStatus {
    JobId id{0};                       ///< The job.
    JobState state{JobState::queued};  ///< The state of the job.
    f64 progress{0.0};                 ///< 0 to 1. A file input without a duration gives 0 until the end.
    std::filesystem::path output;      ///< The file that the job writes.
    std::string error;                 ///< The failure, when state is failed.
};

/// Receives each change of a job: a state change, or progress in steps of 1 %. It is called on a
/// worker thread, or on the thread that cancels. It must not call the queue that calls it.
using JobCallback = std::function<void(const JobStatus&)>;

/// Encodes jobs on a fixed number of worker threads, in the order they arrive.
class EncodeQueue {
public:
    /// Starts the workers. A thread count of 0 uses the number of hardware threads.
    explicit EncodeQueue(usize thread_count = 0, JobCallback on_change = {});

    /// Cancels the jobs, and waits until the running jobs stop.
    ~EncodeQueue();

    EncodeQueue(const EncodeQueue&) = delete;
    EncodeQueue& operator=(const EncodeQueue&) = delete;

    /// Adds a job to the queue and gives its identifier.
    JobId submit(EncodeJob job);

    /// Cancels a queued or running job. It gives false when the job is not known or is finished.
    /// A running job stops at its next block of audio.
    bool cancel(JobId id);

    /// Cancels all queued and running jobs.
    void cancel_all();

    /// Gives the status of a job, or nothing when the job is not known.
    [[nodiscard]] std::optional<JobStatus> status(JobId id) const;

    /// Gives the status of all known jobs, in the order they arrived.
    [[nodiscard]] std::vector<JobStatus> statuses() const;

    /// Waits until a job is finished and its last callback returned, and gives its status. It gives
    /// nothing when the job is not known.
    std::optional<JobStatus> wait(JobId id);

    /// Waits until all jobs are finished and their last callbacks returned.
    void wait_all();

    /// Forgets the finished jobs, and gives their number.
    usize clear_finished();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace dc::media
