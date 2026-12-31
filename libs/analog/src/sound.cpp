// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analog/sound.hpp>
#include <deckcast/base/byte_order.hpp>
#include <deckcast/formats/pcm.hpp>

#include <algorithm>
#include <cstdlib>
#include <system_error>
#include <utility>

namespace dc::analog {

namespace {

/// The longest distance between the sound and the video before the source corrects it, in seconds.
constexpr f64 kMaxDrift = 0.01;
/// The video frames before the first frame that the digital decoder gets, to fill its delay memory.
constexpr u64 kWarmUpFrames = 5;
/// The longest error that the digital sound fills with a line between the good samples, in sample frames.
constexpr usize kMaxSmooth = 32;

/// The analogue sound from the sound file of the capture.
class AnalogueSound final : public SoundSource {
public:
    /// Makes the source.
    AnalogueSound(const Capture& capture, usize index, u64 first)
        : SoundSource(
              capture, first, capture.sound(index).rate, capture.sound(index).channels, capture.sound(index).bits,
              capture.files().sound.size() > 1 ? "Analogue sound " + std::to_string(index + 1) : "Analogue sound"),
          index_(index),
          file_(capture.files().sound[index], std::ios::binary) {}

    /// Tells if the file is open.
    [[nodiscard]] bool is_open() const { return file_.is_open(); }

protected:
    /// See SoundSource::load().
    Result<void> load(u64 frame) override {
        const SoundFormat& format = capture_.sound(index_);
        const u64 from = capture_.sound_position(index_, frame);
        const u64 to = capture_.sound_position(index_, frame + 1);
        if (frame >= capture_.info().frames || to <= from) {
            return {};
        }
        const usize sample_bytes = format.bits / 8U;
        const usize samples = static_cast<usize>(to - from) * format.channels;
        bytes_.resize(samples * sample_bytes);
        file_.clear();
        file_.seekg(static_cast<std::streamoff>(format.data_offset + from * format.channels * sample_bytes));
        file_.read(reinterpret_cast<char*>(bytes_.data()), static_cast<std::streamsize>(bytes_.size()));
        if (!file_) {
            return fail(ErrorCode::io, "Cannot read the sound file");
        }
        const u32 shift = 32U - format.bits;
        for (usize i = 0; i < samples; ++i) {
            const auto value = static_cast<u32>(endian::get_le(bytes_.data() + i * sample_bytes, sample_bytes));
            queue_.push_back(formats::int_to_float(static_cast<s32>(value << shift) >> shift, format.bits));
        }
        return {};
    }

private:
    usize index_;
    std::ifstream file_;
    std::vector<u8> bytes_;
};

/// The sound of the digital track.
class DigitalSound final : public SoundSource {
public:
    /// Makes the source.
    DigitalSound(const Capture& capture, u64 first)
        : SoundSource(capture, first, 44100, 2, 16, "Digital sound"),
          decoder_([this](const CircBlock& block) { add(block); }) {}

    /// Opens the file and fills the memory of the decoder with the frames before the first frame.
    Result<void> open(u64 first) {
        if (auto done = reader_.open(capture_); !done) {
            return done;
        }
        for (u64 frame = first - std::min(first, kWarmUpFrames); frame < first; ++frame) {
            if (auto done = load(frame); !done) {
                return done;
            }
        }
        queue_.clear();
        gap_ = 0;
        return {};
    }

protected:
    /// See SoundSource::load().
    Result<void> load(u64 frame) override {
        if (frame >= capture_.info().frames) {
            return {};
        }
        auto values = reader_.read(capture_, frame);
        if (!values) {
            return values.error();
        }
        decoder_.feed(values.value());
        return {};
    }

private:
    /// Adds the six sample frames of a block. A bad sample gets the value 0 until the next good sample comes.
    void add(const CircBlock& block) {
        for (usize i = 0; i < 24; i += 4) {
            if ((block.bad >> i & 0xFU) != 0) {
                queue_.insert(queue_.end(), 2, 0.0F);
                ++gap_;
                continue;
            }
            for (const usize at : {i, i + 2}) {
                queue_.push_back(formats::int_to_float(static_cast<s16>(endian::le16(block.bytes.data() + at)), 16));
            }
            smooth();
            gap_ = 0;
        }
    }

    /// Fills a short gap before the last sample with a line.
    void smooth() {
        const usize frames = queue_.size() / 2;
        if (gap_ == 0 || gap_ > kMaxSmooth || frames < gap_ + 2) {
            return;
        }
        const usize last = frames - 1;
        const usize before = last - gap_ - 1;
        for (usize channel = 0; channel < 2; ++channel) {
            const f32 a = queue_[2 * before + channel];
            const f32 step = (queue_[2 * last + channel] - a) / static_cast<f32>(gap_ + 1);
            for (usize i = 1; i <= gap_; ++i) {
                queue_[2 * (before + i) + channel] = a + step * static_cast<f32>(i);
            }
        }
    }

    DigitalTrackReader reader_;
    DigitalDecoder decoder_;
    usize gap_{0};  // The bad sample frames at the end of the queue.
};

}  // namespace

/// Keeps the format and the start of the range.
SoundSource::SoundSource(const Capture& capture, u64 first, u32 rate, u16 channels, u16 bits, std::string name)
    : capture_(capture), rate_(rate), channels_(channels), bits_(bits), name_(std::move(name)), first_(first) {}

/// Uses whole numbers, so the position does not drift.
u64 SoundSource::position_of(u64 frame) const noexcept {
    const SystemTraits& traits = traits_of(capture_.info().system);
    return frame * rate_ * traits.rate_den / traits.rate_num;
}

/// Loads frames until the queue has the sound of this frame, and corrects the length.
Result<void> SoundSource::read_frame(std::vector<f32>& out) {
    const auto want = static_cast<usize>(position_of(next_ + 1) - position_of(next_));
    // A source can end a frame some samples early, so it can load one frame more.
    while (queue_.size() < want * channels_ && loaded_ < next_ + 2) {
        const usize before = queue_.size();
        if (auto done = load(first_ + loaded_); !done) {
            return done;
        }
        ++loaded_;
        added_ += (queue_.size() - before) / channels_;
        const u64 expected = position_of(loaded_);
        const auto limit = static_cast<u64>(rate_ * kMaxDrift);
        if (added_ + limit < expected) {
            queue_.resize(queue_.size() + static_cast<usize>(expected - added_) * channels_, 0.0F);
            added_ = expected;
        } else if (added_ > expected + limit) {
            const auto extra = std::min(static_cast<usize>(added_ - expected), queue_.size() / channels_);
            queue_.resize(queue_.size() - extra * channels_);
            added_ -= extra;
        }
    }
    const usize have = std::min(queue_.size(), want * channels_);
    out.assign(queue_.begin(), queue_.begin() + static_cast<std::ptrdiff_t>(have));
    out.resize(want * channels_, 0.0F);
    queue_.erase(queue_.begin(), queue_.begin() + static_cast<std::ptrdiff_t>(have));
    ++next_;
    return {};
}

/// Opens the file and keeps its size.
Result<void> DigitalTrackReader::open(const Capture& capture) {
    const std::filesystem::path& file = capture.files().digital;
    if (file.empty()) {
        return fail(ErrorCode::not_found, "The capture has no digital track");
    }
    std::error_code error;
    size_ = std::filesystem::file_size(file, error);
    file_.open(file, std::ios::binary);
    if (error || !file_) {
        return fail(ErrorCode::io, "Cannot open the digital track");
    }
    return {};
}

/// Reads the span of the frame, but not past the end of the file.
Result<std::span<const u8>> DigitalTrackReader::read(const Capture& capture, u64 frame) {
    const ByteSpan span = capture.digital_span(frame);
    const u64 size = span.offset < size_ ? std::min(span.size, size_ - span.offset) : 0;
    // One frame has at most about 60000 values. A damaged index can give a larger number.
    bytes_.resize(static_cast<usize>(std::min<u64>(size, u64{1} << 20U)));
    if (!bytes_.empty()) {
        file_.clear();
        file_.seekg(static_cast<std::streamoff>(span.offset));
        file_.read(reinterpret_cast<char*>(bytes_.data()), static_cast<std::streamsize>(bytes_.size()));
        if (!file_) {
            return fail(ErrorCode::io, "Cannot read the digital track");
        }
    }
    return std::span<const u8>(bytes_);
}

/// Decodes about 0.4 s at each of the three places.
Result<DigitalTrackInfo> examine_digital_track(const Capture& capture) {
    DigitalTrackInfo out;
    const u64 frames = capture.info().frames;
    if (capture.files().digital.empty() || frames == 0) {
        return out;
    }
    DigitalTrackReader reader;
    if (auto done = reader.open(capture); !done) {
        return done.error();
    }
    constexpr u64 kPart = 12;  // The frames of one part: about 0.4 s.
    u64 data = 0;
    u64 sound = 0;
    u64 last_end = 0;
    for (const u64 start : {u64{0}, frames / 2, frames - std::min(frames, 2 * kPart)}) {
        if (start < last_end) {
            continue;
        }
        DigitalDecoder decoder({}, [&](const DigitalSection& section) {
            if (section.position) {
                ++((section.position->control & 0x04U) != 0 ? data : sound);
            }
            const auto same = [&section](const DigitalTocEntry& entry) { return entry.point == section.toc->point; };
            if (section.toc && section.toc->point != 0 && std::none_of(out.toc.begin(), out.toc.end(), same)) {
                out.toc.push_back(*section.toc);
            }
        });
        last_end = std::min(frames, start + kPart);
        for (u64 frame = start; frame < last_end; ++frame) {
            auto values = reader.read(capture, frame);
            if (!values) {
                return values.error();
            }
            decoder.feed(values.value());
        }
        const EfmStatistics& part = decoder.statistics();
        out.statistics.frames += part.frames;
        out.statistics.lost_syncs += part.lost_syncs;
        out.statistics.bad_symbols += part.bad_symbols;
        out.statistics.c1_corrected += part.c1_corrected;
        out.statistics.c1_failed += part.c1_failed;
        out.statistics.c2_corrected += part.c2_corrected;
        out.statistics.c2_failed += part.c2_failed;
        out.statistics.sections += part.sections;
        out.statistics.good_q += part.good_q;
    }
    // Noise makes no Q sub-channel with a correct CRC.
    out.present = out.statistics.good_q > 0;
    out.data = data > sound;
    return out;
}

/// Makes the source and opens its file.
Result<std::unique_ptr<SoundSource>> open_analogue_sound(const Capture& capture, usize index, u64 first) {
    if (index >= capture.files().sound.size()) {
        return fail(ErrorCode::not_found, "The capture has no such sound file");
    }
    auto source = std::make_unique<AnalogueSound>(capture, index, first);
    if (!source->is_open()) {
        return fail(ErrorCode::io, "Cannot open the sound file");
    }
    return std::unique_ptr<SoundSource>(std::move(source));
}

/// Makes the source and starts the decoder before the first frame, so the error correction is ready.
Result<std::unique_ptr<SoundSource>> open_digital_sound(const Capture& capture, u64 first) {
    auto source = std::make_unique<DigitalSound>(capture, first);
    if (auto done = source->open(first); !done) {
        return done.error();
    }
    return std::unique_ptr<SoundSource>(std::move(source));
}

}  // namespace dc::analog
