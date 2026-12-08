// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/path.hpp>
#include <deckcast/base/thread_pool.hpp>
#include <deckcast/media/decoder.hpp>
#include <deckcast/media/encode_queue.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <condition_variable>
#include <exception>
#include <map>
#include <mutex>
#include <span>
#include <system_error>

namespace dc::media {

namespace {

/// The number of frames that a job encodes between two progress checks.
constexpr std::size_t block_frames = 4096;

/// The longest file or folder name that the template makes, in bytes.
constexpr std::size_t max_name_bytes = 200;

/// Gives the error of a cancelled job.
Error cancelled_error() {
    return Error{ErrorCode::conflict, "The encode job was cancelled."};
}

/// Calls the progress function, when there is one. It gives false when the job must stop.
bool report(const EncodeProgress& progress, double value) {
    return !progress || progress(std::clamp(value, 0.0, 1.0));
}

/// Encodes audio that is in memory, in blocks.
Result<void> encode_memory(const EncodeJob& job, const formats::PcmAudio& audio, const EncodeProgress& progress) {
    if (audio.channels == 0 || audio.sample_rate == 0) {
        return Error{ErrorCode::invalid_argument, "The input audio has no channels or no sample rate."};
    }
    EncoderOptions options = job.options;
    options.sample_rate = audio.sample_rate;
    options.channels = audio.channels;
    auto encoder = Encoder::create(job.output, options);
    if (!encoder.ok()) {
        return encoder.error();
    }
    const std::size_t frames = audio.frames();
    const std::span<const float> samples(audio.samples.data(), frames * audio.channels);
    for (std::size_t frame = 0; frame < frames; frame += block_frames) {
        if (!report(progress, static_cast<double>(frame) / static_cast<double>(frames))) {
            return cancelled_error();
        }
        const std::size_t count = std::min(block_frames, frames - frame);
        auto written = encoder.value()->write(samples.subspan(frame * audio.channels, count * audio.channels));
        if (!written.ok()) {
            return written.error();
        }
    }
    if (!report(progress, 1.0)) {
        return cancelled_error();
    }
    return encoder.value()->finish();
}

/// Decodes a file and encodes it, in blocks.
Result<void> encode_from_file(const EncodeJob& job, const std::filesystem::path& input,
                              const EncodeProgress& progress) {
    auto decoder = Decoder::open(input);
    if (!decoder.ok()) {
        return decoder.error();
    }
    Decoder& d = *decoder.value();
    EncoderOptions options = job.options;
    options.sample_rate = d.sample_rate();
    options.channels = d.channels();
    if (options.channels == 0) {
        return Error{ErrorCode::parse, "The input file has no audio channels."};
    }
    double total_frames = 0.0;
    if (d.info().duration_s && *d.info().duration_s > 0.0) {
        total_frames = *d.info().duration_s * static_cast<double>(d.sample_rate());
    }
    auto encoder = Encoder::create(job.output, options);
    if (!encoder.ok()) {
        return encoder.error();
    }
    std::vector<float> buffer(block_frames * options.channels);
    double done = 0.0;
    for (;;) {
        if (!report(progress, total_frames > 0.0 ? done / total_frames : 0.0)) {
            return cancelled_error();
        }
        auto read = d.read(buffer);
        if (!read.ok()) {
            return read.error();
        }
        const std::size_t frames = read.value();
        if (frames == 0) {
            break;
        }
        auto written = encoder.value()->write(std::span<const float>(buffer.data(), frames * options.channels));
        if (!written.ok()) {
            return written.error();
        }
        done += static_cast<double>(frames);
    }
    if (!report(progress, 1.0)) {
        return cancelled_error();
    }
    return encoder.value()->finish();
}

/// Gives the text in lower case (ASCII only).
std::string to_lower(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

/// Gives the value of a tag, with the key compared without case, or nothing.
std::optional<std::string> find_tag(const std::vector<std::pair<std::string, std::string>>& tags,
                                    std::string_view key) {
    const std::string wanted = to_lower(key);
    for (const auto& [k, v] : tags) {
        if (to_lower(k) == wanted && !v.empty()) {
            return v;
        }
    }
    return std::nullopt;
}

/// Gives the first run of digits in the text, with leading zeros added to the width. A text without
/// digits is given back without change.
std::string pad_number(const std::string& value, std::size_t width) {
    const auto first = std::find_if(value.begin(), value.end(), [](unsigned char c) { return std::isdigit(c); });
    if (first == value.end()) {
        return value;
    }
    const auto last = std::find_if(first, value.end(), [](unsigned char c) { return !std::isdigit(c); });
    std::string digits(first, last);
    const auto nonzero = digits.find_first_not_of('0');
    digits = nonzero == std::string::npos ? "0" : digits.substr(nonzero);
    if (digits.size() < width) {
        digits.insert(0, width - digits.size(), '0');
    }
    return digits;
}

/// Gives a file or folder name that Windows, macOS and Linux accept: forbidden characters become "_",
/// trailing dots and spaces are removed, long names are cut at a UTF-8 character boundary, and
/// device names of Windows get a "_" in front.
std::string sanitize_name(std::string name) {
    for (char& c : name) {
        const auto u = static_cast<unsigned char>(c);
        if (u < 0x20 || u == 0x7f || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos) {
            c = '_';
        }
    }
    if (name.size() > max_name_bytes) {
        std::size_t cut = max_name_bytes;
        while (cut > 0 && (static_cast<unsigned char>(name[cut]) & 0xc0) == 0x80) {
            --cut;  // Do not cut inside a UTF-8 sequence.
        }
        name.resize(cut);
    }
    while (!name.empty() && (name.back() == '.' || name.back() == ' ')) {
        name.pop_back();
    }
    while (!name.empty() && name.front() == ' ') {
        name.erase(name.begin());
    }
    if (name.empty()) {
        return "_";
    }
    static constexpr std::array<std::string_view, 22> reserved{
        "con",  "prn",  "aux",  "nul",  "com1", "com2", "com3", "com4", "com5", "com6", "com7",
        "com8", "com9", "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9"};
    const std::string stem = to_lower(name.substr(0, name.find('.')));
    if (std::find(reserved.begin(), reserved.end(), stem) != reserved.end()) {
        name.insert(0, "_");
    }
    return name;
}

}  // namespace

/// Encodes one job on the thread that calls it.
Result<void> run_encode_job(const EncodeJob& job, const EncodeProgress& progress) {
    if (job.output.empty()) {
        return Error{ErrorCode::invalid_argument, "The encode job has no output file."};
    }
    if (const auto* memory = std::get_if<std::shared_ptr<const formats::PcmAudio>>(&job.input);
        memory != nullptr && !*memory) {
        return Error{ErrorCode::invalid_argument, "The encode job has no input audio."};
    }
    std::error_code ec;
    if (!job.overwrite && std::filesystem::exists(job.output, ec)) {
        return Error{ErrorCode::conflict, "The output file exists: " + path_to_utf8(job.output)};
    }
    if (job.output.has_parent_path()) {
        std::filesystem::create_directories(job.output.parent_path(), ec);
        if (ec) {
            return Error{ErrorCode::io, "Cannot make the output folder: " + ec.message()};
        }
    }
    if (const auto* memory = std::get_if<std::shared_ptr<const formats::PcmAudio>>(&job.input)) {
        return encode_memory(job, **memory, progress);
    }
    return encode_from_file(job, std::get<std::filesystem::path>(job.input), progress);
}

/// Makes an output path from a pattern and the tags, and adds the file extension of the codec.
Result<std::filesystem::path> expand_output_template(std::string_view pattern,
                                                     const std::vector<std::pair<std::string, std::string>>& tags,
                                                     Codec codec) {
    std::vector<std::string> names(1);
    for (std::size_t i = 0; i < pattern.size(); ++i) {
        const char c = pattern[i];
        if (c == '{' && i + 1 < pattern.size() && pattern[i + 1] == '{') {
            names.back() += '{';
            ++i;
        } else if (c == '}' && i + 1 < pattern.size() && pattern[i + 1] == '}') {
            names.back() += '}';
            ++i;
        } else if (c == '{') {
            const std::size_t close = pattern.find('}', i);
            if (close == std::string_view::npos) {
                return Error{ErrorCode::parse, "A brace in the output pattern is not closed."};
            }
            std::string_view field = pattern.substr(i + 1, close - i - 1);
            std::size_t width = 0;
            if (const std::size_t colon = field.find(':'); colon != std::string_view::npos) {
                for (const char w : field.substr(colon + 1)) {
                    if (w < '0' || w > '9' || width > 9) {
                        return Error{ErrorCode::parse, "The width in the output pattern is not a number."};
                    }
                    width = width * 10 + static_cast<std::size_t>(w - '0');
                }
                field = field.substr(0, colon);
            }
            std::string value = find_tag(tags, field).value_or("Unknown");
            if (width > 0) {
                value = pad_number(value, width);
            }
            for (char& v : value) {
                if (v == '/' || v == '\\') {
                    v = '_';  // A tag value never makes a new folder.
                }
            }
            names.back() += value;
            i = close;
        } else if (c == '}') {
            return Error{ErrorCode::parse, "The output pattern has a \"}\" without a \"{\"."};
        } else if (c == '/') {
            names.emplace_back();
        } else {
            names.back() += c;
        }
    }
    std::filesystem::path out;
    for (std::size_t n = 0; n < names.size(); ++n) {
        std::string name = sanitize_name(names[n]);
        if (n + 1 == names.size()) {
            name += file_extension(codec);
        }
        out /= path_from_utf8(name);
    }
    return out;
}

/// Gives the English name of a job state, for logs.
const char* to_string(JobState state) noexcept {
    switch (state) {
        case JobState::queued: return "queued";
        case JobState::running: return "running";
        case JobState::done: return "done";
        case JobState::failed: return "failed";
        case JobState::cancelled: return "cancelled";
    }
    return "unknown";
}

/// The shared state of a queue and its jobs.
struct EncodeQueue::Impl {
    /// One job and its status.
    struct Record {
        EncodeJob job;                    ///< The job. Its input is released when the job is finished.
        JobStatus status;                 ///< The status. Guard it with the mutex.
        std::atomic<bool> cancel{false};  ///< Set to stop a running job.
        bool settled{false};              ///< The job is finished and its last callback returned.
    };

    JobCallback on_change;                             ///< The callback of the owner.
    mutable std::mutex mutex;                          ///< Guards records, next_id and the statuses.
    std::condition_variable finished;                  ///< Signals when a job is finished.
    std::map<JobId, std::shared_ptr<Record>> records;  ///< The known jobs, in the order they arrived.
    JobId next_id{1};                                  ///< The identifier of the next job.
    std::unique_ptr<ThreadPool> pool;                  ///< The workers.

    /// Calls the callback of the owner, when there is one. Call it without the mutex.
    void notify(const JobStatus& status) const {
        if (on_change) {
            on_change(status);
        }
    }

    /// Marks a finished job as settled, after its last callback, and wakes the waiters.
    void settle(Record& record) {
        {
            const std::lock_guard lock(mutex);
            record.settled = true;
        }
        finished.notify_all();
    }

    /// Runs one job on a worker thread.
    void run(const std::shared_ptr<Record>& record) {
        JobStatus snapshot;
        {
            const std::lock_guard lock(mutex);
            if (record->status.state != JobState::queued) {
                return;  // It was cancelled before it started.
            }
            record->status.state = JobState::running;
            snapshot = record->status;
        }
        notify(snapshot);

        int last_percent = 0;
        const EncodeProgress progress = [&](double value) {
            if (record->cancel.load(std::memory_order_relaxed)) {
                return false;
            }
            const int percent = static_cast<int>(std::floor(value * 100.0));
            if (percent != last_percent) {
                last_percent = percent;
                JobStatus step;
                {
                    const std::lock_guard lock(mutex);
                    record->status.progress = value;
                    step = record->status;
                }
                notify(step);
            }
            return !record->cancel.load(std::memory_order_relaxed);
        };
        Result<void> result = Error{ErrorCode::internal, "The encode job stopped with an exception."};
        try {
            result = run_encode_job(record->job, progress);
        } catch (const std::exception& e) {
            result = Error{ErrorCode::internal, std::string("The encode job stopped with an exception: ") + e.what()};
        }

        {
            const std::lock_guard lock(mutex);
            if (result.ok()) {
                record->status.state = JobState::done;
                record->status.progress = 1.0;
            } else if (record->cancel.load()) {
                record->status.state = JobState::cancelled;
            } else {
                record->status.state = JobState::failed;
                record->status.error = result.error().message;
            }
            record->job.input = EncodeInput{};  // Release the audio in memory.
            snapshot = record->status;
        }
        notify(snapshot);
        settle(*record);
    }

    /// Cancels one record. Call it with the mutex. It gives the status to report when a queued job
    /// became cancelled.
    std::optional<JobStatus> cancel_locked(Record& record) {
        if (record.status.state == JobState::queued) {
            record.status.state = JobState::cancelled;
            record.job.input = EncodeInput{};
            return record.status;
        }
        if (record.status.state == JobState::running) {
            record.cancel.store(true);
        }
        return std::nullopt;
    }
};

/// Starts the workers. A thread count of 0 uses the number of hardware threads.
EncodeQueue::EncodeQueue(std::size_t thread_count, JobCallback on_change) : impl_(std::make_unique<Impl>()) {
    impl_->on_change = std::move(on_change);
    impl_->pool = std::make_unique<ThreadPool>(thread_count);
}

/// Cancels the jobs, and waits until the running jobs stop.
EncodeQueue::~EncodeQueue() {
    cancel_all();
    impl_->pool.reset();  // Joins the workers while the records still exist.
}

/// Adds a job to the queue and gives its identifier.
JobId EncodeQueue::submit(EncodeJob job) {
    auto record = std::make_shared<Impl::Record>();
    record->status.output = job.output;
    record->job = std::move(job);
    JobStatus snapshot;
    {
        const std::lock_guard lock(impl_->mutex);
        record->status.id = impl_->next_id++;
        impl_->records.emplace(record->status.id, record);
        snapshot = record->status;
    }
    impl_->notify(snapshot);
    Impl* impl = impl_.get();
    (void)impl_->pool->submit([impl, record] { impl->run(record); });
    return snapshot.id;
}

/// Cancels a queued or running job.
bool EncodeQueue::cancel(JobId id) {
    std::optional<JobStatus> changed;
    std::shared_ptr<Impl::Record> record;
    {
        const std::lock_guard lock(impl_->mutex);
        const auto it = impl_->records.find(id);
        if (it == impl_->records.end() || is_finished(it->second->status.state)) {
            return false;
        }
        record = it->second;
        changed = impl_->cancel_locked(*record);
    }
    if (changed) {
        impl_->notify(*changed);
        impl_->settle(*record);
    }
    return true;
}

/// Cancels all queued and running jobs.
void EncodeQueue::cancel_all() {
    std::vector<std::pair<std::shared_ptr<Impl::Record>, JobStatus>> changed;
    {
        const std::lock_guard lock(impl_->mutex);
        for (auto& [id, record] : impl_->records) {
            if (auto status = impl_->cancel_locked(*record)) {
                changed.emplace_back(record, *status);
            }
        }
    }
    for (const auto& [record, status] : changed) {
        impl_->notify(status);
        impl_->settle(*record);
    }
}

/// Gives the status of a job, or nothing when the job is not known.
std::optional<JobStatus> EncodeQueue::status(JobId id) const {
    const std::lock_guard lock(impl_->mutex);
    const auto it = impl_->records.find(id);
    if (it == impl_->records.end()) {
        return std::nullopt;
    }
    return it->second->status;
}

/// Gives the status of all known jobs, in the order they arrived.
std::vector<JobStatus> EncodeQueue::statuses() const {
    const std::lock_guard lock(impl_->mutex);
    std::vector<JobStatus> out;
    out.reserve(impl_->records.size());
    for (const auto& [id, record] : impl_->records) {
        out.push_back(record->status);
    }
    return out;
}

/// Waits until a job is finished and gives its status.
std::optional<JobStatus> EncodeQueue::wait(JobId id) {
    std::unique_lock lock(impl_->mutex);
    const auto it = impl_->records.find(id);
    if (it == impl_->records.end()) {
        return std::nullopt;
    }
    const std::shared_ptr<Impl::Record> record = it->second;
    impl_->finished.wait(lock, [&] { return record->settled; });
    return record->status;
}

/// Waits until all jobs are finished.
void EncodeQueue::wait_all() {
    std::unique_lock lock(impl_->mutex);
    impl_->finished.wait(lock, [&] {
        return std::all_of(impl_->records.begin(), impl_->records.end(),
                           [](const auto& entry) { return entry.second->settled; });
    });
}

/// Forgets the finished jobs, and gives their number.
std::size_t EncodeQueue::clear_finished() {
    const std::lock_guard lock(impl_->mutex);
    return static_cast<std::size_t>(
        std::erase_if(impl_->records, [](const auto& entry) { return entry.second->settled; }));
}

}  // namespace dc::media
