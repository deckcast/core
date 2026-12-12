// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
// The Demucs separator. The steps are those of demucs.apply.apply_model and of the Demucs
// command line program, so the result is the same as the PyTorch result: normalize the mix,
// divide it into segments that overlap, run the model on each segment, and join the segments
// with triangular weights.
#include <deckcast/base/log.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/stems/spectrogram.hpp>
#include <deckcast/stems/stems.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "common.hpp"
#include "onnx_model.hpp"

namespace dc::stems {

namespace {

using detail::OnnxModel;
using detail::Tensor;

/// The maximum time shift of DemucsOptions::shifts: 0.5 s, as in Demucs.
constexpr usize max_shift = model_sample_rate / 2;

/// Divides comma-separated text into parts.
std::vector<std::string> split_list(const std::string& text) {
    std::vector<std::string> parts;
    usize at = 0;
    while (at <= text.size()) {
        const auto comma = text.find(',', at);
        const auto end = comma == std::string::npos ? text.size() : comma;
        parts.push_back(text.substr(at, end - at));
        at = end + 1;
    }
    return parts;
}

/// Gives a number from metadata text, or 0 when the text is not a number.
usize to_size(const std::optional<std::string>& text) {
    if (!text) {
        return 0;
    }
    try {
        return static_cast<usize>(std::stoull(*text));
    } catch (...) {
        return 0;
    }
}

/// One ONNX file of a Demucs model and the stems that it gives.
struct Part {
    OnnxModel model;
    std::vector<Stem> stems;
};

/// The Demucs separator.
class DemucsSeparator final : public Separator {
public:
    /// Makes the separator from the opened parts.
    DemucsSeparator(std::vector<Part> parts, ModelInfo info, usize segment, DemucsSpectrogram spectrogram,
                    const DemucsOptions& options)
        : parts_(std::move(parts)),
          info_(std::move(info)),
          segment_(segment),
          spec_(std::move(spectrogram)),
          options_(options) {
        options_.overlap = std::clamp(options_.overlap, 0.0, 0.9);
    }

    /// Gives the facts about the model.
    [[nodiscard]] const ModelInfo& info() const noexcept override { return info_; }

    /// Separates the audio.
    [[nodiscard]] Result<StemSet> separate(std::span<const f32> interleaved, u16 channels, u32 sample_rate,
                                           std::span<const Stem> wanted, const Progress& progress) override {
        auto checked = detail::check_input(interleaved, channels, sample_rate);
        if (!checked) {
            return checked.error();
        }
        const usize frames = checked.value();
        StemSet set;
        set.frames = frames;

        // The stems to keep, and the parts that give them.
        std::vector<Stem> keep;
        std::vector<usize> run_parts;
        for (usize p = 0; p < parts_.size(); ++p) {
            bool used = false;
            for (const Stem stem : parts_[p].stems) {
                if (detail::is_wanted(wanted, stem)) {
                    keep.push_back(stem);
                    used = true;
                }
            }
            if (used) {
                run_parts.push_back(p);
            }
        }
        if (keep.empty() || frames == 0) {
            for (const Stem stem : keep) {
                set.stems.push_back({stem, {}});
            }
            return set;
        }

        // Normalize as the Demucs program does: the mean and the standard deviation of the mono mix.
        auto mix = detail::to_planar_stereo(interleaved, channels, frames);
        f64 sum = 0.0;
        for (usize f = 0; f < frames; ++f) {
            sum += 0.5 * (static_cast<f64>(mix[f]) + mix[frames + f]);
        }
        const f64 mean = sum / static_cast<f64>(frames);
        f64 squares = 0.0;
        for (usize f = 0; f < frames; ++f) {
            const f64 d = 0.5 * (static_cast<f64>(mix[f]) + mix[frames + f]) - mean;
            squares += d * d;
        }
        f64 deviation = frames > 1 ? std::sqrt(squares / static_cast<f64>(frames - 1)) : 0.0;
        if (deviation < 1e-8) {
            deviation = 1.0;  // Silence. Demucs divides by 0 here.
        }
        for (auto& v : mix) {
            v = static_cast<f32>((v - mean) / deviation);
        }

        const usize passes = std::max<usize>(options_.shifts, 1);
        work_ = Work{0, passes * chunk_count(frames + (options_.shifts > 0 ? max_shift : 0)) * run_parts.size()};
        std::vector<std::vector<f32>> sums(keep.size(), std::vector<f32>(2 * frames, 0.0F));
        if (options_.shifts == 0) {
            auto r = apply(mix, frames, run_parts, wanted, sums, 0, progress);
            if (!r) {
                return r.error();
            }
        } else {
            for (usize s = 0; s < options_.shifts; ++s) {
                // Demucs takes a random shift. A fixed spread gives the same result on each run.
                const usize offset = (s + 1) * max_shift / (options_.shifts + 1);
                const usize lead = max_shift - offset;
                const usize length = frames + lead;
                std::vector<f32> shifted(2 * length, 0.0F);
                for (usize c = 0; c < 2; ++c) {
                    std::copy_n(mix.begin() + static_cast<ssize>(c * frames), frames,
                                shifted.begin() + static_cast<ssize>(c * length + lead));
                }
                auto r = apply(shifted, length, run_parts, wanted, sums, lead, progress);
                if (!r) {
                    return r.error();
                }
            }
        }

        const auto scale = static_cast<f32>(deviation / static_cast<f64>(passes));
        const auto shift = static_cast<f32>(mean);
        for (usize k = 0; k < keep.size(); ++k) {
            for (auto& v : sums[k]) {
                v = v * scale + shift;
            }
            set.stems.push_back({keep[k], detail::to_interleaved(sums[k], frames)});
        }
        return set;
    }

private:
    /// The progress of one separation.
    struct Work {
        usize done{0};
        usize total{1};
    };

    /// Gives the segment count of a signal length.
    [[nodiscard]] usize chunk_count(usize length) const noexcept {
        const usize stride = this->stride();
        return (length + stride - 1) / stride;
    }

    /// Gives the step from one segment to the next.
    [[nodiscard]] usize stride() const noexcept {
        return std::max<usize>(1, static_cast<usize>((1.0 - options_.overlap) * static_cast<f64>(segment_)));
    }

    /// Runs the parts on planar audio of a length, in segments that overlap, and adds the stems to
    /// sums. The first `skip` samples of the result are dropped (the lead of a shift).
    Result<void> apply(std::span<const f32> planar, usize length, std::span<const usize> run_parts,
                       std::span<const Stem> wanted, std::vector<std::vector<f32>>& sums, usize skip,
                       const Progress& progress) {
        const usize seg = segment_;
        const usize out_frames = length - skip;
        // Triangular weights, as in apply_model with transition_power 1.
        if (weight_.size() != seg) {
            weight_.assign(seg, 0.0F);
            const usize half = seg / 2;
            const auto top = static_cast<f32>(std::max(half, seg - half));
            for (usize i = 0; i < seg; ++i) {
                weight_[i] = static_cast<f32>(i < half ? i + 1 : seg - i) / top;
            }
        }
        std::vector<std::vector<f32>> acc(sums.size(), std::vector<f32>(2 * length, 0.0F));
        std::vector<f32> total(length, 0.0F);
        chunk_.resize(2 * seg);
        stem_.resize(2 * seg);
        spec_in_.resize(spec_.spectrogram_size());
        const auto t_frames = static_cast<s64>(spec_.frames());
        const auto seg64 = static_cast<s64>(seg);

        for (usize offset = 0; offset < length; offset += stride()) {
            // The segment is centred on the chunk, with real audio around it where there is audio.
            const usize chunk_length = std::min(seg, length - offset);
            const usize delta = seg - chunk_length;
            const auto start = static_cast<ssize>(offset) - static_cast<ssize>(delta / 2);
            for (usize c = 0; c < 2; ++c) {
                const f32* in = planar.data() + c * length;
                f32* out = chunk_.data() + c * seg;
                for (usize i = 0; i < seg; ++i) {
                    const auto at = start + static_cast<ssize>(i);
                    out[i] = at >= 0 && at < static_cast<ssize>(length) ? in[at] : 0.0F;
                }
            }
            spec_.forward(chunk_, spec_in_);

            usize k = 0;  // The index of the next kept stem in sums.
            for (usize p = 0; p < parts_.size(); ++p) {
                const bool runs = std::find(run_parts.begin(), run_parts.end(), p) != run_parts.end();
                auto& part = parts_[p];
                if (!runs) {
                    continue;
                }
                const usize count = part.stems.size();
                spec_out_.resize(count * spec_.spectrogram_size());
                wave_out_.resize(count * 2 * seg);
                const auto n = static_cast<s64>(count);
                const Tensor inputs[] = {{chunk_, {1, 2, seg64}}, {spec_in_, {1, 4, 2048, t_frames}}};
                const Tensor outputs[] = {{spec_out_, {1, n, 4, 2048, t_frames}}, {wave_out_, {1, n, 2, seg64}}};
                auto r = part.model.run(inputs, outputs);
                if (!r) {
                    return r.error();
                }
                for (usize s = 0; s < count; ++s) {
                    if (!detail::is_wanted(wanted, part.stems[s])) {
                        continue;
                    }
                    // The time branch plus the inverse STFT of the frequency branch.
                    std::copy_n(wave_out_.begin() + static_cast<ssize>(s * 2 * seg), 2 * seg, stem_.begin());
                    spec_.inverse_add(
                        std::span<const f32>(spec_out_).subspan(s * spec_.spectrogram_size(), spec_.spectrogram_size()),
                        stem_);
                    auto& a = acc[k];
                    for (usize c = 0; c < 2; ++c) {
                        const f32* from = stem_.data() + c * seg + delta / 2;
                        f32* to = a.data() + c * length + offset;
                        for (usize i = 0; i < chunk_length; ++i) {
                            to[i] += weight_[i] * from[i];
                        }
                    }
                    ++k;
                }
                ++work_.done;
                if (progress && !progress(static_cast<f64>(work_.done) / static_cast<f64>(work_.total))) {
                    return detail::cancelled();
                }
            }
            for (usize i = 0; i < chunk_length; ++i) {
                total[offset + i] += weight_[i];
            }
        }
        for (usize k = 0; k < sums.size(); ++k) {
            for (usize c = 0; c < 2; ++c) {
                for (usize i = 0; i < out_frames; ++i) {
                    const usize at = skip + i;
                    sums[k][c * out_frames + i] += acc[k][c * length + at] / total[at];
                }
            }
        }
        return {};
    }

    std::vector<Part> parts_;
    ModelInfo info_;
    usize segment_;
    DemucsSpectrogram spec_;
    DemucsOptions options_;
    Work work_;
    std::vector<f32> weight_;
    std::vector<f32> chunk_;
    std::vector<f32> spec_in_;
    std::vector<f32> spec_out_;
    std::vector<f32> wave_out_;
    std::vector<f32> stem_;
};

}  // namespace

/// Opens a Demucs model from its ONNX files.
Result<std::unique_ptr<Separator>> open_demucs(std::span<const std::filesystem::path> files,
                                               const DemucsOptions& options, const RuntimeOptions& runtime) {
    if (files.empty()) {
        return fail(ErrorCode::not_found, "No Demucs model file was given");
    }
    std::vector<Part> parts;
    ModelInfo info;
    info.engine = Engine::demucs;
    usize segment = 0;
    for (const auto& file : files) {
        auto model = OnnxModel::open(file, runtime);
        if (!model) {
            return model.error();
        }
        auto& m = model.value();
        const auto name = file.filename().string();
        if (m.metadata("deckcast.layout") != std::optional<std::string>("demucs-cac-v1")) {
            return fail(ErrorCode::parse,
                        name + " is not a dc_stems Demucs model. Make it with tools/stems/export_demucs_onnx.py");
        }
        const auto rate = to_size(m.metadata("deckcast.sample_rate"));
        const auto seg = to_size(m.metadata("deckcast.segment"));
        if (rate != model_sample_rate || to_size(m.metadata("deckcast.nfft")) != DemucsSpectrogram::fft_size ||
            to_size(m.metadata("deckcast.hop")) != DemucsSpectrogram::hop || seg <= DemucsSpectrogram::fft_size) {
            return fail(ErrorCode::parse, name + " has Demucs settings that dc_stems does not support");
        }
        if (segment != 0 && seg != segment) {
            return fail(ErrorCode::invalid_argument, "The Demucs files have different segment lengths");
        }
        segment = seg;
        Part part{std::move(m), {}};
        for (const auto& text : split_list(part.model.metadata("deckcast.sources").value_or(""))) {
            const auto stem = parse_stem(text);
            if (!stem) {
                return fail(ErrorCode::parse, name + " has an unknown source \"" + text + "\"");
            }
            if (std::find(info.stems.begin(), info.stems.end(), *stem) != info.stems.end()) {
                return fail(ErrorCode::invalid_argument, "Two Demucs files give the stem " + text);
            }
            part.stems.push_back(*stem);
            info.stems.push_back(*stem);
        }
        const auto frames = static_cast<s64>((seg + DemucsSpectrogram::hop - 1) / DemucsSpectrogram::hop);
        const auto seg64 = static_cast<s64>(seg);
        const auto p64 = static_cast<s64>(part.stems.size());
        /// Tells if a model shape is the expected shape. -1 in the model matches any value.
        const auto matches = [](const std::vector<s64>& got, const std::vector<s64>& want) {
            if (got.size() != want.size()) {
                return false;
            }
            for (usize i = 0; i < got.size(); ++i) {
                if (got[i] >= 0 && got[i] != want[i]) {
                    return false;
                }
            }
            return true;
        };
        if (part.model.input_count() != 2 || !matches(part.model.input_shape(0), {1, 2, seg64}) ||
            !matches(part.model.input_shape(1), {1, 4, 2048, frames}) ||
            !matches(part.model.output_shape(0), {1, p64, 4, 2048, frames}) ||
            !matches(part.model.output_shape(1), {1, p64, 2, seg64})) {
            return fail(ErrorCode::parse, name + " does not have the tensor shapes of a dc_stems Demucs model");
        }
        if (info.name.empty()) {
            info.name = part.model.metadata("deckcast.model").value_or("demucs");
        }
        parts.push_back(std::move(part));
    }
    auto spectrogram = DemucsSpectrogram::create(segment);
    if (!spectrogram) {
        return spectrogram.error();
    }
    return std::unique_ptr<Separator>(
        new DemucsSeparator(std::move(parts), std::move(info), segment, std::move(spectrogram).value(), options));
}

}  // namespace dc::stems
