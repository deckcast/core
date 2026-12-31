// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analog/rf_decode.hpp>
#include <deckcast/base/object_pool.hpp>
#include <deckcast/base/thread_pool.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <deque>
#include <future>
#include <limits>
#include <memory>
#include <span>
#include <thread>
#include <utility>
#include <vector>

#include "digital_slicer.hpp"
#include "field_finder.hpp"
#include "field_renderer.hpp"
#include "rf_demodulator.hpp"
#include "sound_renderer.hpp"
#include "tbc_writer.hpp"

namespace dc::analog {

namespace {

using detail::BlockShape;
using detail::ChunkWindow;
using detail::DigitalSlicer;
using detail::FieldFinder;
using detail::FieldPlan;
using detail::FieldRenderer;
using detail::RenderedField;
using detail::RfChunk;
using detail::RfDemodulator;
using detail::RfFilters;
using detail::SoundRenderer;

/// The blocks of a chunk. A chunk of a 40 MHz capture has 11 ms.
constexpr usize kChunkBlocks = 64;
constexpr usize kChunkNet = kChunkBlocks * BlockShape::net;
/// The chunks that use the same filters. The filters of a group use the bursts of the group before the last one.
constexpr u64 kGroup = 64;
/// The chunks of a test part.
constexpr usize kTestChunks = 12;
/// The limits of the boost of the fine detail.
constexpr f64 kDetailMin = -0.6;
constexpr f64 kDetailMax = 1.5;
/// The largest error of the bit clock for a digital track, in bits. Noise gives 0.29.
constexpr f64 kDigitalJitter = 0.2;

/// The weight of a steady burst in the test of a capture. It decides only between two systems with the same lines.
constexpr f64 kSteadyWeight = 0.1;
/// A capture with a smaller part of good lines has no known signal.
constexpr f64 kSmallestPart = 0.5;
/// The weight of an error of the level of the pulses, and the largest error. The range from blanking to white is 1.
constexpr f64 kLevelWeight = 0.5;
constexpr f64 kLargestError = 0.5;

/// Reads the capture as chunks with a guard at each end.
class ChunkReader {
public:
    /// Makes a reader that starts at a sample of the source. The part before the first sample is silence.
    explicit ChunkReader(RfSource& source) : source_(source), tail_(2 * BlockShape::guard, 0.0F) {}

    /// Fills the first guard, which comes before the first chunk.
    Result<void> start() {
        auto got = source_.read(std::span(tail_).last(BlockShape::guard));
        return got.ok() ? Result<void>() : Result<void>(got.error());
    }

    /// Reads the next chunk. The part after the end of the capture is silence.
    /// It gives false when the chunk has no new samples.
    Result<bool> next(std::vector<f32>& out) {
        out.resize(kChunkNet + 2 * BlockShape::guard);
        std::copy(tail_.begin(), tail_.end(), out.begin());
        const std::span<f32> part = std::span(out).subspan(tail_.size());
        auto got = source_.read(part);
        if (!got) {
            return got.error();
        }
        std::fill(part.begin() + static_cast<std::ptrdiff_t>(got.value()), part.end(), 0.0F);
        silence_ = part.size() - got.value();
        std::copy(out.end() - static_cast<std::ptrdiff_t>(tail_.size()), out.end(), tail_.begin());
        return got.value() > 0;
    }

    /// Gives the samples at the end of the last chunk that are not from the capture.
    [[nodiscard]] usize silence() const noexcept { return silence_; }

private:
    RfSource& source_;
    std::vector<f32> tail_;
    usize silence_{0};
};

/// Gives the boost that makes the burst correct, from the boost that gave a burst. Without a burst it stays the same.
f64 corrected_detail(f64 detail, f64 burst, const detail::TbcLayout& layout) noexcept {
    return burst > 0.0 ? std::clamp((1.0 + detail) * layout.burst_level / burst - 1.0, kDetailMin, kDetailMax) : detail;
}

/// Gives the median of a list, or 0.
f64 median(std::vector<f64> values) {
    if (values.empty()) {
        return 0.0;
    }
    const auto middle = values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2);
    std::nth_element(values.begin(), middle, values.end());
    return *middle;
}

/// What a test part gave for one system.
struct TestResult {
    f64 good_part{0.0};    ///< The part of the lines with a pulse, times the part of the fields with vertical pulses.
    f64 level_error{0.0};  ///< The error of the level of the pulses.
    f64 steadiness{0.0};   ///< The steadiness of the burst of a tape.
    f64 burst{0.0};
    f64 jitter{1.0};
};

/// Decodes a test part with one standard.
Result<TestResult> test_standard(const std::vector<std::vector<f32>>& parts, const detail::RfStandard& standard,
                                 f64 rate) {
    auto demodulator = RfDemodulator::create();
    if (!demodulator) {
        return demodulator.error();
    }
    const RfFilters filters(standard, rate, 0.0);
    const f64 video_rate = rate / BlockShape::video_step;
    FieldFinder finder(standard, video_rate);
    DigitalSlicer slicer(video_rate);
    ChunkWindow window;
    std::vector<FieldPlan> plans;
    for (usize i = 0; i < parts.size(); ++i) {
        auto chunk = std::make_shared<RfChunk>();
        demodulator.value()->run(parts[i], i * kChunkNet, filters, *chunk);
        finder.push(*chunk, plans);
        if (!standard.tape()) {
            slicer.push(*chunk);
        }
        window.chunks.push_back(std::move(chunk));
    }
    finder.finish(plans);
    TestResult out;
    out.level_error = std::abs(finder.level_error());
    out.jitter = standard.tape() ? 1.0 : slicer.jitter();
    f64 lines = 0.0;
    f64 good = 0.0;
    f64 found = 0.0;
    std::vector<f64> bursts;
    std::vector<f64> steady;
    const auto renderer = FieldRenderer::create(standard, video_rate);
    RenderedField field;
    for (const FieldPlan& plan : plans) {
        renderer->run(plan, window, field);
        found += plan.found ? 1.0 : 0.0;
        steady.push_back(field.steadiness);
        lines += static_cast<f64>(plan.lines.size());
        good += plan.good_lines;
        bursts.push_back(field.burst);
    }
    out.good_part = lines > 0.0 ? good / lines * found / static_cast<f64>(plans.size()) : 0.0;
    out.steadiness = median(std::move(steady));
    out.burst = median(std::move(bursts));
    return out;
}

/// Reads and tests the part of the source that starts at its place.
/// @param source   The capture.
/// @param medium   The medium to test, or no value for all.
/// @param system   The system to test, or other for all.
Result<RfFacts> examine_here(RfSource& source, std::optional<RfMedium> medium, VideoSystem system) {
    ChunkReader reader(source);
    if (auto done = reader.start(); !done) {
        return done.error();
    }
    std::vector<std::vector<f32>> parts;
    while (parts.size() < kTestChunks) {
        parts.emplace_back();
        auto more = reader.next(parts.back());
        if (!more) {
            return more.error();
        }
        if (!more.value()) {
            parts.pop_back();
            break;
        }
    }
    RfFacts facts;
    std::vector<const detail::RfStandard*> standards;
    for (const detail::RfStandard& one : detail::rf_standards()) {
        if (medium.value_or(one.medium) == one.medium && (system == VideoSystem::other || system == one.system)) {
            standards.push_back(&one);
        }
    }
    f64 best = 0.0;
    std::vector<std::future<Result<TestResult>>> tests;
    for (const detail::RfStandard* one : standards) {
        tests.push_back(std::async(std::launch::async, [&parts, one, rate = source.sample_rate()] {
            return test_standard(parts, *one, rate);
        }));
    }
    for (usize i = 0; i < standards.size(); ++i) {
        auto result = tests[i].get();
        if (!result) {
            return result.error();
        }
        // NTSC and PAL-M have the same lines. The burst tells which one it is.
        // VHS and S-VHS have different levels.
        const TestResult& test = result.value();
        const f64 score = test.good_part + kSteadyWeight * test.steadiness - kLevelWeight * test.level_error;
        if (test.good_part > kSmallestPart && test.level_error < kLargestError && score > best) {
            best = score;
            facts.medium = standards[i]->medium;
            facts.system = standards[i]->system;
            facts.digital = test.jitter < kDigitalJitter;
            facts.detail = corrected_detail(0.0, test.burst, detail::TbcLayout::of(facts.system));
        }
    }
    return facts;
}

/// The stages of the decode. The caller gives the chunks in order, and the fields come out in order.
class Pipeline {
public:
    /// Makes the stages.
    Pipeline(const detail::RfStandard& standard, f64 rate, f64 detail, bool fixed_detail, usize threads,
             detail::TbcWriter& writer, RfDecodeReport& report)
        : standard_(standard),
          rate_(rate),
          detail_(detail),
          fixed_detail_(fixed_detail),
          writer_(writer),
          report_(report),
          finder_(standard, rate / BlockShape::video_step),
          sound_(standard, rate / BlockShape::video_step),
          slicer_(rate / BlockShape::video_step),
          limit_(2 * threads),
          pool_(threads) {}

    /// Makes the objects for the threads.
    Result<void> prepare() {
        auto demodulators = ObjectPool<RfDemodulator>::create({&RfDemodulator::create, {}, {}}, pool_.thread_count());
        if (!demodulators) {
            return demodulators.error();
        }
        demodulators_ = std::move(demodulators).value();
        const auto open = [this]() -> Result<std::unique_ptr<FieldRenderer>> {
            return FieldRenderer::create(standard_, rate_ / BlockShape::video_step);
        };
        auto renderers = ObjectPool<FieldRenderer>::create({open, {}, {}}, pool_.thread_count());
        if (!renderers) {
            return renderers.error();
        }
        renderers_ = std::move(renderers).value();
        return {};
    }

    /// Adds a chunk. It waits when enough chunks are in work.
    Result<void> push(std::vector<f32> samples) {
        if (number_ % kGroup == 0) {
            if (auto done = start_group(); !done) {
                return done;
            }
        }
        while (chunks_.size() >= limit_) {
            if (auto done = take_chunk(); !done) {
                return done;
            }
        }
        const u64 start = number_++ * kChunkNet;
        chunks_.push_back(
            pool_.submit([this, start, filters = filters_, samples = std::move(samples)]() -> ChunkResult {
                const auto demodulator = demodulators_->acquire(kNoWait);
                if (!demodulator) {
                    return demodulator.error();
                }
                auto chunk = std::make_shared<RfChunk>();
                demodulator.value()->run(samples, start, *filters, *chunk);
                return std::shared_ptr<const RfChunk>(std::move(chunk));
            }));
        return {};
    }

    /// Sets the end of the capture. The decoder leaves out a field that is not complete there.
    /// @param end  The sample after the last one.
    void set_end(u64 end) noexcept { end_ = static_cast<f64>(end) / static_cast<f64>(BlockShape::video_step); }

    /// Completes all the work.
    Result<void> finish() {
        while (!chunks_.empty()) {
            if (auto done = take_chunk(); !done) {
                return done;
            }
        }
        std::vector<FieldPlan> plans;
        finder_.finish(plans);
        if (auto done = add_fields(std::move(plans)); !done) {
            return done;
        }
        return take_fields(0);
    }

    /// Gives the median noise of the fields.
    [[nodiscard]] f64 noise() const { return median(noises_); }

private:
    using ChunkResult = Result<std::shared_ptr<const RfChunk>>;
    /// The pools have an object for each thread, so a thread does not wait for one.
    static constexpr std::chrono::milliseconds kNoWait{0};
    /// The lines that the last field can lose at its end. The picture does not show them.
    static constexpr u32 kLinesOptional = 3;

    /// A field in work.
    struct Work {
        std::future<std::unique_ptr<RenderedField>> field;
        u64 chunk{0};  ///< The number of chunks that were complete when the field was found.
        std::vector<s16> sound;
        std::future<std::vector<u8>> digital;
    };

    /// Selects the filters for the next group of chunks. The result must not depend on the speed of the threads, so
    /// the bursts come from a fixed part of the capture.
    Result<void> start_group() {
        const u64 group = number_ / kGroup;
        if (group >= 2 && !fixed_detail_) {
            while (completed_ < (group - 1) * kGroup) {
                if (auto done = take_chunk(); !done) {
                    return done;
                }
            }
            while (!fields_.empty() && fields_.front().chunk <= (group - 1) * kGroup) {
                if (auto done = take_field(); !done) {
                    return done;
                }
            }
            std::vector<f64> bursts;
            for (const auto& [chunk, burst] : bursts_) {
                if (chunk > (group - 2) * kGroup && chunk <= (group - 1) * kGroup && burst > 0.0) {
                    bursts.push_back(burst);
                }
            }
            std::erase_if(bursts_, [&](const auto& one) { return one.first <= (group - 1) * kGroup; });
            older_detail_ = group == 2 ? detail_ : older_detail_;
            const f64 next =
                corrected_detail(older_detail_, median(std::move(bursts)), detail::TbcLayout::of(standard_.system));
            older_detail_ = detail_;
            detail_ = next;
        }
        filters_ = std::make_shared<const RfFilters>(standard_, rate_, detail_);
        return {};
    }

    /// Waits for the oldest chunk and does the stages that need the order.
    Result<void> take_chunk() {
        ChunkResult taken = chunks_.front().get();
        chunks_.pop_front();
        if (!taken) {
            return taken.error();
        }
        std::shared_ptr<const RfChunk> chunk = std::move(taken).value();
        ++completed_;
        std::vector<FieldPlan> plans;
        finder_.push(*chunk, plans);
        if (!standard_.tape()) {
            sound_.push(*chunk);
            digital_pool_.submit([this, chunk] { slicer_.push(*chunk); });
        }
        window_.chunks.push_back(std::move(chunk));
        if (auto done = add_fields(std::move(plans)); !done) {
            return done;
        }
        const f64 oldest = finder_.oldest() * BlockShape::video_step;
        auto& chunks = window_.chunks;
        const auto first = std::find_if(chunks.begin(), chunks.end(), [&](const auto& one) {
            return static_cast<f64>(one->start + kChunkNet) > oldest;
        });
        chunks.erase(chunks.begin(), first);
        return take_fields(limit_);
    }

    /// Starts the work for new fields.
    Result<void> add_fields(std::vector<FieldPlan> plans) {
        for (FieldPlan& plan : plans) {
            const u32 rows = detail::FieldShape::of(standard_.system).rows(plan.first);
            if (plan.lines[rows - kLinesOptional] > end_) {
                continue;
            }
            Work work;
            work.chunk = completed_;
            if (first_field_ && !standard_.tape()) {
                // The T-values before the first field do not belong to the set.
                take_digital(plan.lines.front());
                first_field_ = false;
            }
            if (!standard_.tape()) {
                sound_.run(plan.lines, rows, work.sound);
                work.digital = take_digital(plan.lines[rows]);
            }
            work.field = pool_.submit([this, plan = std::move(plan), window = window_] {
                auto field = std::make_unique<RenderedField>();
                if (const auto renderer = renderers_->acquire(kNoWait)) {
                    renderer.value()->run(plan, window, *field);
                }
                return field;
            });
            fields_.push_back(std::move(work));
        }
        return {};
    }

    /// Asks for the T-values before a time. The slicer works on its own thread, because it needs the order and takes
    /// more time than the other ordered stages.
    std::future<std::vector<u8>> take_digital(f64 end) {
        return digital_pool_.submit([this, end] {
            std::vector<u8> values;
            slicer_.take(end, values);
            return values;
        });
    }

    /// Writes the oldest fields until not more than a number are in work.
    Result<void> take_fields(usize keep) {
        while (fields_.size() > keep) {
            if (auto done = take_field(); !done) {
                return done;
            }
        }
        return {};
    }

    /// Waits for the oldest field and writes it.
    Result<void> take_field() {
        Work work = std::move(fields_.front());
        fields_.pop_front();
        const auto field = work.field.get();
        ++report_.fields;
        report_.lost_fields += field->found ? u64{0} : u64{1};
        report_.dropouts += field->dropouts.size();
        noises_.push_back(field->noise);
        bursts_.emplace_back(work.chunk, field->burst);
        return writer_.write(*field, work.sound, work.digital.valid() ? work.digital.get() : std::vector<u8>());
    }

    const detail::RfStandard& standard_;
    f64 rate_;
    f64 detail_;
    f64 older_detail_{0.0};  // The boost of the group before the last one.
    bool fixed_detail_;
    detail::TbcWriter& writer_;
    RfDecodeReport& report_;
    std::shared_ptr<const RfFilters> filters_;
    FieldFinder finder_;
    SoundRenderer sound_;
    DigitalSlicer slicer_;
    ChunkWindow window_;
    std::unique_ptr<ObjectPool<RfDemodulator>> demodulators_;
    std::unique_ptr<ObjectPool<FieldRenderer>> renderers_;
    std::deque<std::future<ChunkResult>> chunks_;
    std::deque<Work> fields_;
    std::vector<f64> noises_;
    std::vector<std::pair<u64, f64>> bursts_;  // The burst of each field, with Work::chunk.
    usize limit_;
    u64 number_{0};     // The chunks that push() got.
    u64 completed_{0};  // The chunks that the ordered stages got.
    bool first_field_{true};
    f64 end_{std::numeric_limits<f64>::infinity()};  // The end of the capture, in video samples.
    // The pools are the last members, so that their threads stop first.
    ThreadPool digital_pool_{1};
    ThreadPool pool_;
};

/// Tests the middle of the capture, because the start can have no signal.
/// @param medium  The medium to test, or no value for all.
/// @param system  The system to test, or other for all.
Result<RfFacts> examine_middle(RfSource& source, std::optional<RfMedium> medium, VideoSystem system) {
    const u64 needed = (kTestChunks + 1) * kChunkNet;
    const u64 start = source.samples() > needed ? (source.samples() - needed) / 2 : 0;
    if (auto done = source.seek(start); !done) {
        return done.error();
    }
    return examine_here(source, medium, system);
}

}  // namespace

/// Gives a fixed text.
const char* to_string(RfMedium medium) noexcept {
    return medium == RfMedium::vhs ? "VHS" : medium == RfMedium::svhs ? "S-VHS" : "LaserDisc";
}

/// Tests all the formats.
Result<RfFacts> examine_rf(RfSource& source) {
    return examine_middle(source, std::nullopt, VideoSystem::other);
}

/// Reads chunks and gives them to the stages.
Result<RfDecodeReport> RfDecode::execute(const JobControl& control) {
    auto examined = examine_middle(source_, options_.medium, options_.system);
    if (!examined) {
        return examined.error();
    }
    RfFacts facts = examined.value();
    if (options_.system != VideoSystem::other) {
        facts.system = options_.system;
    }
    facts.medium = options_.medium.value_or(facts.medium);
    const detail::RfStandard* const known = detail::find_standard(facts.medium, facts.system);
    if (known == nullptr) {
        return fail(ErrorCode::unsupported, "The capture has no signal of a LaserDisc, a VHS tape or an S-VHS tape");
    }
    detail::RfStandard standard = *known;
    if (options_.long_play) {
        standard.colour.burst_boost = 1.0;
    }
    const f64 rate = source_.sample_rate();
    const auto first = static_cast<u64>(std::max(0.0, options_.start) * rate);
    const u64 left = source_.samples() > first ? source_.samples() - first : 0;
    u64 wanted = source_.samples() == 0 ? ~u64{0} : left;
    if (options_.length) {
        wanted = std::min(wanted, static_cast<u64>(std::max(0.0, *options_.length) * rate));
    }
    if (wanted == 0) {
        return fail(ErrorCode::invalid_argument, "The range has no part of the capture");
    }
    // The loss of detail changes along the disc, so the start of the range gives a better first value than the middle.
    if (auto done = source_.seek(first); !done) {
        return done.error();
    }
    auto start = examine_here(source_, facts.medium, facts.system);
    if (!start) {
        return start.error();
    }
    const f64 detail =
        options_.detail.value_or(start.value().system == facts.system ? start.value().detail : facts.detail);
    if (auto done = source_.seek(first); !done) {
        return done.error();
    }

    RfDecodeReport report;
    report.medium = facts.medium;
    report.system = facts.system;
    report.sound = options_.sound && !standard.tape();
    report.digital = !standard.tape() && options_.digital && (facts.digital || start.value().digital);
    detail::TbcWriterOptions settings;
    settings.system = facts.system;
    settings.decoder = options_.decoder;
    settings.tape_format = standard.tape() ? to_string(facts.medium) : "";
    settings.sound = report.sound;
    settings.digital = report.digital;
    settings.overwrite = options_.overwrite;
    auto created = detail::TbcWriter::create(base_, settings, outputs());
    if (!created) {
        return created.error();
    }
    const auto writer = std::move(created).value();
    const usize threads =
        options_.threads != 0 ? options_.threads : std::max<usize>(1, std::thread::hardware_concurrency());
    // The burst of a tape does not show the loss of detail, because the colour has its own carrier.
    Pipeline pipeline(standard, rate, standard.tape() ? 0.0 : detail, options_.detail.has_value() || standard.tape(),
                      threads, *writer, report);
    if (auto done = pipeline.prepare(); !done) {
        return done.error();
    }
    ChunkReader reader(source_);
    if (auto done = reader.start(); !done) {
        return done.error();
    }
    u64 done_samples = 0;
    while (done_samples < wanted) {
        std::vector<f32> samples;
        auto more = reader.next(samples);
        if (!more) {
            return more.error();
        }
        if (!more.value()) {
            break;
        }
        done_samples += kChunkNet;
        if (reader.silence() > 0) {
            pipeline.set_end(done_samples + BlockShape::guard - reader.silence());
        }
        if (auto done = pipeline.push(std::move(samples)); !done) {
            return done.error();
        }
        control.report(static_cast<f64>(done_samples) / static_cast<f64>(std::max(wanted, done_samples)));
        if (auto go = control.check(); !go) {
            return go.error();
        }
    }
    if (auto done = pipeline.finish(); !done) {
        return done.error();
    }
    if (report.fields == 0) {
        return fail(ErrorCode::unsupported, "The capture has no complete picture");
    }
    if (auto done = writer->finish(); !done) {
        return done.error();
    }
    report.seconds = static_cast<f64>(std::min(done_samples, wanted)) / rate;
    report.noise_db = -20.0 * std::log10(std::max(pipeline.noise(), 1.0e-6));
    report.video = base_;
    report.video += ".tbc";
    return report;
}

}  // namespace dc::analog
