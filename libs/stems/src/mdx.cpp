// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
// The MDX-Net separator. The steps are those of SeperateMDX.demix in Ultimate Vocal Remover 5.6
// with the default overlap: chunks that overlap by n_fft samples, joined with a Hann window.
#include <deckcast/base/types.hpp>
#include <deckcast/stems/spectrogram.hpp>
#include <deckcast/stems/stems.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include "common.hpp"
#include "onnx_model.hpp"

namespace dc::stems {

namespace {

using detail::OnnxModel;
using detail::Tensor;

/// Gives a symmetric Hann window of a length, as numpy.hanning does.
std::vector<f32> symmetric_hann(usize length) {
    std::vector<f32> window(length, 1.0F);
    if (length < 2) {
        return window;
    }
    for (usize i = 0; i < length; ++i) {
        const f64 phase = 2.0 * std::numbers::pi * static_cast<f64>(i) / static_cast<f64>(length - 1);
        window[i] = static_cast<f32>(0.5 - 0.5 * std::cos(phase));
    }
    return window;
}

/// The MDX-Net separator.
class MdxSeparator final : public Separator {
public:
    /// Makes the separator from the opened model.
    MdxSeparator(OnnxModel model, ModelInfo info, const MdxOptions& options, MdxSpectrogram spectrogram)
        : model_(std::move(model)),
          info_(std::move(info)),
          options_(options),
          spec_(std::move(spectrogram)),
          window_(symmetric_hann(spec_.chunk())) {}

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
        const bool want_primary = detail::is_wanted(wanted, options_.primary);
        const bool want_secondary = detail::is_wanted(wanted, options_.secondary);
        if (!want_primary && !want_secondary) {
            return set;
        }
        const auto mix = detail::to_planar_stereo(interleaved, channels, frames);

        // Zeros before the mix (trim) and after it, so that the chunks cover the mix.
        const usize chunk = spec_.chunk();
        const usize trim = options_.n_fft / 2;
        const usize gen = chunk - 2 * trim;
        const usize pad = gen + trim - frames % gen;
        const usize total = trim + frames + pad;
        const usize step = chunk - options_.n_fft;
        std::vector<f32> mixture(2 * total, 0.0F);
        for (usize c = 0; c < 2; ++c) {
            std::copy_n(mix.begin() + static_cast<ssize>(c * frames), frames,
                        mixture.begin() + static_cast<ssize>(c * total + trim));
        }

        std::vector<f32> result(2 * total, 0.0F);
        std::vector<f32> divider(total, 0.0F);
        part_.resize(2 * chunk);
        part_out_.resize(2 * chunk);
        spec_in_.resize(spec_.spectrogram_size());
        spec_out_.resize(spec_.spectrogram_size());
        const usize count = (total + step - 1) / step;
        usize done = 0;
        for (usize start = 0; start < total; start += step) {
            const usize end = std::min(start + chunk, total);
            const usize actual = end - start;
            for (usize c = 0; c < 2; ++c) {
                std::fill(part_.begin() + static_cast<ssize>(c * chunk),
                          part_.begin() + static_cast<ssize>((c + 1) * chunk), 0.0F);
                std::copy_n(mixture.begin() + static_cast<ssize>(c * total + start), actual,
                            part_.begin() + static_cast<ssize>(c * chunk));
            }
            auto r = run_chunk();
            if (!r) {
                return r.error();
            }
            const auto short_window = actual == chunk ? std::vector<f32>{} : symmetric_hann(actual);
            const std::vector<f32>& w = actual == chunk ? window_ : short_window;
            for (usize c = 0; c < 2; ++c) {
                const f32* from = part_out_.data() + c * chunk;
                f32* to = result.data() + c * total + start;
                for (usize i = 0; i < actual; ++i) {
                    to[i] += from[i] * w[i];
                }
            }
            for (usize i = 0; i < actual; ++i) {
                divider[start + i] += w[i];
            }
            ++done;
            if (progress && !progress(static_cast<f64>(done) / static_cast<f64>(count))) {
                return detail::cancelled();
            }
        }

        std::vector<f32> primary(2 * frames);
        for (usize c = 0; c < 2; ++c) {
            for (usize f = 0; f < frames; ++f) {
                const f32 d = divider[trim + f];
                const f32 v = d > 0.0F ? result[c * total + trim + f] / d : 0.0F;
                primary[c * frames + f] = v * options_.compensate;
            }
        }
        if (want_primary) {
            set.stems.push_back({options_.primary, detail::to_interleaved(primary, frames)});
        }
        if (want_secondary) {
            // The secondary stem is the mix minus the primary stem.
            for (usize i = 0; i < primary.size(); ++i) {
                primary[i] = mix[i] - primary[i];
            }
            set.stems.push_back({options_.secondary, detail::to_interleaved(primary, frames)});
        }
        return set;
    }

private:
    /// Runs the model on part_ and writes the separated audio to part_out_.
    Result<void> run_chunk() {
        spec_.forward(part_, spec_in_);
        const auto shape = std::vector<s64>{1, 4, static_cast<s64>(options_.dim_f), static_cast<s64>(options_.dim_t)};
        {
            const Tensor in[] = {{spec_in_, shape}};
            const Tensor out[] = {{spec_out_, shape}};
            auto r = model_.run(in, out);
            if (!r) {
                return r.error();
            }
        }
        if (options_.denoise) {
            // Run the model on the inverted spectrogram too, and keep the mean of the two results:
            // the noise that the model adds is not inverted, so most of it cancels.
            negated_.resize(spec_in_.size());
            negated_out_.resize(spec_out_.size());
            for (usize i = 0; i < spec_in_.size(); ++i) {
                negated_[i] = -spec_in_[i];
            }
            const Tensor in[] = {{negated_, shape}};
            const Tensor out[] = {{negated_out_, shape}};
            auto r = model_.run(in, out);
            if (!r) {
                return r.error();
            }
            for (usize i = 0; i < spec_out_.size(); ++i) {
                spec_out_[i] = 0.5F * (spec_out_[i] - negated_out_[i]);
            }
        }
        spec_.inverse(spec_out_, part_out_);
        return {};
    }

    OnnxModel model_;
    ModelInfo info_;
    MdxOptions options_;
    MdxSpectrogram spec_;
    std::vector<f32> window_;
    std::vector<f32> part_;
    std::vector<f32> part_out_;
    std::vector<f32> spec_in_;
    std::vector<f32> spec_out_;
    std::vector<f32> negated_;
    std::vector<f32> negated_out_;
};

}  // namespace

/// Opens an MDX-Net model file.
Result<std::unique_ptr<Separator>> open_mdx(const std::filesystem::path& file, const MdxOptions& options,
                                            const RuntimeOptions& runtime) {
    if (options.primary == options.secondary) {
        return fail(ErrorCode::invalid_argument, "The MDX-Net primary and secondary stems must be different");
    }
    auto spectrogram = MdxSpectrogram::create(options.n_fft, options.hop, options.dim_f, options.dim_t);
    if (!spectrogram) {
        return spectrogram.error();
    }
    auto model = OnnxModel::open(file, runtime);
    if (!model) {
        return model.error();
    }
    auto& m = model.value();
    const auto in = m.input_shape(0);
    const auto out = m.output_shape(0);
    const auto f = static_cast<s64>(options.dim_f);
    const auto t = static_cast<s64>(options.dim_t);
    /// Tells if a shape is [batch, 4, dim_f, dim_t], where the batch can be any value.
    const auto fits = [f, t](const std::vector<s64>& s) {
        return s.size() == 4 && (s[0] < 0 || s[0] == 1) && s[1] == 4 && s[2] == f && s[3] == t;
    };
    if (m.input_count() != 1 || !fits(in) || !fits(out)) {
        return fail(ErrorCode::parse,
                    file.filename().string() + " does not have the input of an MDX-Net model with dim_f " +
                        std::to_string(options.dim_f) + " and dim_t " + std::to_string(options.dim_t));
    }
    ModelInfo info;
    info.engine = Engine::mdx;
    info.name = options.name.empty() ? file.stem().string() : options.name;
    info.stems = {options.primary, options.secondary};
    return std::unique_ptr<Separator>(
        new MdxSeparator(std::move(m), std::move(info), options, std::move(spectrogram).value()));
}

}  // namespace dc::stems
