// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/path.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/media/decoder.hpp>
#include <deckcast/media/encode_queue.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <vector>

#include "media_test_util.hpp"

using dc::f64;
using dc::usize;

namespace {

using dc::media::Codec;
using dc::media::EncodeJob;
using dc::media::EncodeQueue;
using dc::media::JobState;
using dc::media::JobStatus;
using Tags = std::vector<std::pair<std::string, std::string>>;

/// Makes an empty temporary folder for one test, and removes it when the test ends.
class TempDir {
public:
    /// Makes the folder.
    explicit TempDir(const std::string& name) : path_(dc::media::test::temp_file(name)) {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
        std::filesystem::create_directories(path_);
    }

    /// Removes the folder and its files.
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }

    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    /// Gives the path of a file in the folder.
    [[nodiscard]] std::filesystem::path operator/(const std::string& name) const { return path_ / name; }

private:
    std::filesystem::path path_;
};

/// Gives shared stereo test audio of the given length.
std::shared_ptr<const dc::formats::PcmAudio> shared_signal(usize frames) {
    return std::make_shared<const dc::formats::PcmAudio>(dc::media::test::make_signal(44100, frames));
}

/// Gives a FLAC job that encodes audio in memory.
EncodeJob flac_job(std::shared_ptr<const dc::formats::PcmAudio> audio, std::filesystem::path output) {
    EncodeJob job;
    job.input = std::move(audio);
    job.output = std::move(output);
    job.options.codec = Codec::flac;
    return job;
}

/// Gives the path that a template makes, as UTF-8 text with "/" between the names.
std::string expand(std::string_view pattern, const Tags& tags, Codec codec = Codec::flac) {
    auto path = dc::media::expand_output_template(pattern, tags, codec);
    EXPECT_TRUE(path.ok());
    std::string text = path.ok() ? dc::path_to_utf8(path.value()) : std::string{};
    std::replace(text.begin(), text.end(), '\\', '/');
    return text;
}

/// Checks the fields, the number width and the extension of an output template.
TEST(OutputTemplate, ExpandsFieldsAndWidths) {
    const Tags tags{{"ARTIST", "Ann"}, {"album", "First"}, {"tracknumber", "3/12"}, {"title", "Go"}};
    EXPECT_EQ(expand("{artist}/{album}/{tracknumber:2} {Title}", tags), "Ann/First/03 Go.flac");
    EXPECT_EQ(expand("{tracknumber:3}", tags, Codec::mp3), "003.mp3");
    EXPECT_EQ(expand("{{x}} {artist}", tags), "{x} Ann.flac");
    EXPECT_EQ(expand("{genre}/{title}", tags), "Unknown/Go.flac");
    EXPECT_EQ(expand("{title:2}", tags), "Go.flac");
}

/// Checks that a tag value cannot make folders or names that a file system refuses.
TEST(OutputTemplate, SanitizesNames) {
    const Tags tags{{"artist", "AC/DC"}, {"album", ".."}, {"title", "What? <Live>: \"1\"*|"}, {"genre", "con"}};
    EXPECT_EQ(expand("{artist}/{album}/{title}", tags), "AC_DC/_/What_ _Live__ _1___.flac");
    EXPECT_EQ(expand("{genre}", tags), "_con.flac");
    EXPECT_EQ(expand("a. /b", tags), "a/b.flac");
    const std::string long_name(300, 'x');
    EXPECT_EQ(expand(long_name, tags).size(), 200 + std::string(".flac").size());
    // A cut never splits a UTF-8 character: "é" is two bytes.
    std::string accents;
    for (int i = 0; i < 150; ++i) {
        accents += "\xc3\xa9";
    }
    EXPECT_EQ(expand(accents, tags).size(), 200 + std::string(".flac").size());
}

/// Checks that a pattern with bad braces fails.
TEST(OutputTemplate, RejectsBadBraces) {
    EXPECT_FALSE(dc::media::expand_output_template("{artist", {}, Codec::flac).ok());
    EXPECT_FALSE(dc::media::expand_output_template("artist}", {}, Codec::flac).ok());
    EXPECT_FALSE(dc::media::expand_output_template("{n:x}", {}, Codec::flac).ok());
}

/// Checks that a job from memory makes folders and gives back the same samples, with progress to 1.
TEST(RunEncodeJob, EncodesMemoryAndMakesFolders) {
    const TempDir dir("run_memory");
    const auto audio = shared_signal(10000);
    auto job = flac_job(audio, dir / "a/b/out.flac");
    job.options.tags = {{"title", "T"}};
    std::vector<f64> steps;
    const auto result = dc::media::run_encode_job(job, [&](f64 p) {
        steps.push_back(p);
        return true;
    });
    ASSERT_TRUE(result.ok()) << result.error().message;
    ASSERT_FALSE(steps.empty());
    EXPECT_DOUBLE_EQ(steps.front(), 0.0);
    EXPECT_DOUBLE_EQ(steps.back(), 1.0);
    EXPECT_TRUE(std::is_sorted(steps.begin(), steps.end()));
    const auto decoded = dc::media::decode_file(job.output);
    ASSERT_TRUE(decoded.ok());
    EXPECT_EQ(decoded.value().samples, audio->samples);
}

/// Checks that a job from a file transcodes it without a change to the samples.
TEST(RunEncodeJob, TranscodesFile) {
    const TempDir dir("run_file");
    const auto audio = shared_signal(30000);
    ASSERT_TRUE(dc::media::run_encode_job(flac_job(audio, dir / "in.flac")).ok());
    EncodeJob job;
    job.input = dir / "in.flac";
    job.output = dir / "out.m4a";
    job.options.codec = Codec::alac;
    f64 last = -1.0;
    const auto result = dc::media::run_encode_job(job, [&](f64 p) {
        last = p;
        return true;
    });
    ASSERT_TRUE(result.ok()) << result.error().message;
    EXPECT_DOUBLE_EQ(last, 1.0);
    const auto decoded = dc::media::decode_file(job.output);
    ASSERT_TRUE(decoded.ok());
    EXPECT_EQ(decoded.value().samples, audio->samples);
}

/// Checks that a job does not replace a file unless overwrite is set.
TEST(RunEncodeJob, OverwriteOnlyWhenAsked) {
    const TempDir dir("run_overwrite");
    auto job = flac_job(shared_signal(1000), dir / "x.flac");
    ASSERT_TRUE(dc::media::run_encode_job(job).ok());
    const auto again = dc::media::run_encode_job(job);
    ASSERT_FALSE(again.ok());
    EXPECT_EQ(again.error().code, dc::ErrorCode::conflict);
    job.overwrite = true;
    EXPECT_TRUE(dc::media::run_encode_job(job).ok());
}

/// Checks that a cancelled job and a job without input leave no file.
TEST(RunEncodeJob, CancelAndBadInputLeaveNoFile) {
    const TempDir dir("run_cancel");
    const auto job = flac_job(shared_signal(20000), dir / "c.flac");
    const auto cancelled = dc::media::run_encode_job(job, [](f64 p) { return p < 0.5; });
    ASSERT_FALSE(cancelled.ok());
    EXPECT_EQ(cancelled.error().code, dc::ErrorCode::conflict);
    EXPECT_FALSE(std::filesystem::exists(job.output));

    const auto empty = dc::media::run_encode_job(flac_job(nullptr, dir / "e.flac"));
    ASSERT_FALSE(empty.ok());
    EXPECT_EQ(empty.error().code, dc::ErrorCode::invalid_argument);

    EncodeJob missing;
    missing.input = dir / "missing.wav";
    missing.output = dir / "m.flac";
    EXPECT_FALSE(dc::media::run_encode_job(missing).ok());
    EXPECT_FALSE(std::filesystem::exists(missing.output));
}

/// Checks that a queue encodes all jobs, with one shared input, and reports each state.
TEST(EncodeQueue, EncodesAllJobs) {
    const TempDir dir("queue_all");
    std::mutex mutex;
    std::map<dc::media::JobId, std::vector<JobStatus>> seen;
    EncodeQueue queue(3, [&](const JobStatus& s) {
        const std::lock_guard lock(mutex);
        seen[s.id].push_back(s);
    });
    const auto audio = shared_signal(20000);
    std::vector<dc::media::JobId> ids;
    for (int i = 0; i < 6; ++i) {
        ids.push_back(queue.submit(flac_job(audio, dir / ("t" + std::to_string(i) + ".flac"))));
    }
    queue.wait_all();
    for (const auto id : ids) {
        const auto status = queue.status(id);
        ASSERT_TRUE(status.has_value());
        EXPECT_EQ(status->state, JobState::done) << status->error;
        EXPECT_DOUBLE_EQ(status->progress, 1.0);
        EXPECT_TRUE(std::filesystem::exists(status->output));
    }
    const std::lock_guard lock(mutex);
    for (const auto id : ids) {
        const auto& events = seen[id];
        ASSERT_GE(events.size(), 3U);
        EXPECT_EQ(events.front().state, JobState::queued);
        EXPECT_EQ(events[1].state, JobState::running);
        EXPECT_EQ(events.back().state, JobState::done);
        for (usize e = 1; e < events.size(); ++e) {
            EXPECT_GE(events[e].progress, events[e - 1].progress);
        }
    }
    EXPECT_EQ(queue.statuses().size(), ids.size());
    EXPECT_EQ(queue.clear_finished(), ids.size());
    EXPECT_TRUE(queue.statuses().empty());
}

/// Checks that cancel stops a queued job and a running job, and that neither leaves a file.
TEST(EncodeQueue, CancelsQueuedAndRunningJobs) {
    const TempDir dir("queue_cancel");
    std::promise<void> started;
    std::promise<void> release;
    std::shared_future<void> released = release.get_future().share();
    std::atomic<dc::media::JobId> blocker{1};
    EncodeQueue queue(1, [&](const JobStatus& s) {
        if (s.id == blocker.load() && s.state == JobState::running) {
            started.set_value();
            released.wait();  // Hold the only worker.
        }
    });
    const auto audio = shared_signal(50000);
    const auto running = queue.submit(flac_job(audio, dir / "running.flac"));
    const auto queued = queue.submit(flac_job(audio, dir / "queued.flac"));
    started.get_future().wait();
    EXPECT_TRUE(queue.cancel(queued));
    EXPECT_EQ(queue.status(queued)->state, JobState::cancelled);
    EXPECT_TRUE(queue.cancel(running));
    release.set_value();

    EXPECT_EQ(queue.wait(running)->state, JobState::cancelled);
    EXPECT_EQ(queue.wait(queued)->state, JobState::cancelled);
    EXPECT_FALSE(queue.cancel(running));
    EXPECT_FALSE(std::filesystem::exists(dir / "running.flac"));
    EXPECT_FALSE(std::filesystem::exists(dir / "queued.flac"));
}

/// Checks that a job that fails gives its error, and that unknown jobs give nothing.
TEST(EncodeQueue, ReportsFailuresAndUnknownJobs) {
    const TempDir dir("queue_fail");
    EncodeQueue queue(1);
    EncodeJob job;
    job.input = dir / "missing.wav";
    job.output = dir / "out.flac";
    const auto id = queue.submit(job);
    const auto status = queue.wait(id);
    ASSERT_TRUE(status.has_value());
    EXPECT_EQ(status->state, JobState::failed);
    EXPECT_FALSE(status->error.empty());
    EXPECT_FALSE(queue.status(999).has_value());
    EXPECT_FALSE(queue.wait(999).has_value());
    EXPECT_FALSE(queue.cancel(999));
    EXPECT_STREQ(dc::media::to_string(JobState::failed), "failed");
}

/// Checks that the destructor cancels queued jobs and does not wait for them.
TEST(EncodeQueue, DestructorCancelsQueuedJobs) {
    const TempDir dir("queue_destroy");
    const auto audio = shared_signal(44100);
    std::atomic<int> cancelled{0};
    {
        EncodeQueue queue(1, [&](const JobStatus& s) {
            if (s.state == JobState::cancelled) {
                ++cancelled;
            }
        });
        for (int i = 0; i < 20; ++i) {
            queue.submit(flac_job(audio, dir / ("d" + std::to_string(i) + ".flac")));
        }
    }
    EXPECT_GE(cancelled.load(), 18);
}

}  // namespace
