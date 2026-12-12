// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/dsp/linear_phase.hpp>
#include <deckcast/dsp/loudness.hpp>
#include <deckcast/mastering/mastering.hpp>

#include <algorithm>
#include <cmath>
#include <memory>

namespace dc::mastering {

namespace {

/// The frames that each processing step takes at a time.
constexpr usize block_frames = 4096;

/// The largest gain that the loudness search uses, in dB.
constexpr f64 max_gain_db = 40.0;

/// Gives decibels from a linear value, with a floor for silence.
f64 to_db(f64 linear) noexcept {
    return 20.0 * std::log10(std::max(linear, 1e-12));
}

/// The loudness and the peaks of a set of tracks, measured together.
struct Measurement {
    f64 lufs{dsp::silence_lufs};  ///< The integrated loudness over all tracks.
    f64 true_peak{0.0};           ///< The largest true peak, linear.
    f64 sample_peak{0.0};         ///< The largest sample peak, linear.
};

/// Measures the integrated loudness of all tracks together, and the peaks.
Result<Measurement> measure(std::span<const formats::PcmAudio> tracks) {
    std::vector<dsp::LoudnessMeter> meters;
    meters.reserve(tracks.size());
    Measurement out;
    for (const auto& track : tracks) {
        auto meter = dsp::LoudnessMeter::create(track.sample_rate, track.channels);
        if (!meter.ok()) {
            return meter.error();
        }
        meter.value().process(track.samples);
        out.true_peak = std::max(out.true_peak, meter.value().true_peak());
        out.sample_peak = std::max(out.sample_peak, meter.value().sample_peak());
        meters.push_back(std::move(meter.value()));
    }
    std::vector<const dsp::LoudnessMeter*> pointers;
    for (const auto& meter : meters) {
        pointers.push_back(&meter);
    }
    auto lufs = dsp::LoudnessMeter::integrated_lufs(pointers);
    if (!lufs.ok()) {
        return lufs.error();
    }
    out.lufs = lufs.value();
    return out;
}

/// Runs biquad filters and the three-band compressor over a track, one block at a time.
void run_blocks(formats::PcmAudio& audio, std::vector<dsp::Biquad>& filters, dsp::MultibandCompressor* multiband) {
    std::span<f32> samples(audio.samples.data(), audio.frames() * audio.channels);
    for (usize at = 0; at < samples.size(); at += block_frames * audio.channels) {
        auto block = samples.subspan(at, std::min(block_frames * audio.channels, samples.size() - at));
        for (auto& filter : filters) {
            filter.process(block, audio.channels);
        }
        if (multiband != nullptr) {
            multiband->process(block, audio.channels);
        }
    }
}

/// Designs the linear-phase FIR filter that has the magnitude response of the EQ bands.
Result<std::vector<f32>> design_linear_eq(const MasteringSettings& settings, f64 rate) {
    std::vector<dsp::BiquadCoeffs> bands;
    f64 lowest = rate / 2.0;
    for (const EqBand& band : settings.eq) {
        bands.push_back(dsp::make_biquad(band.type, rate, band.freq_hz, band.q, band.gain_db));
        lowest = std::min(lowest, band.freq_hz);
    }
    usize taps = settings.linear_phase_taps;
    if (taps == 0) {
        taps = dsp::linear_phase_taps_for(rate, lowest);
    } else if (taps % 2 == 0) {
        ++taps;
    }
    const dsp::GainFunction gain = [&bands, rate](f64 freq_hz) {
        f64 db = 0.0;
        for (const auto& c : bands) {
            db += dsp::magnitude_db(c, rate, freq_hz);
        }
        return std::pow(10.0, db / 20.0);
    };
    return dsp::design_linear_phase_fir(gain, rate, std::max<usize>(taps, 3));
}

/// Runs the filters, the EQ and the three-band compressor of the settings over a track. With linear-phase
/// EQ, the high-pass filter runs first, then the EQ as one FIR filter over the whole track, then the compressor.
Result<formats::PcmAudio> pre_process(const formats::PcmAudio& input, const MasteringSettings& settings,
                                      std::span<const f32> linear_eq) {
    formats::PcmAudio out = input;
    const f64 rate = input.sample_rate;
    std::vector<dsp::Biquad> filters;
    if (settings.high_pass_hz) {
        filters.emplace_back().set(
            dsp::make_biquad(dsp::BiquadType::highpass, rate, *settings.high_pass_hz, 0.7071067811865476));
    }
    std::unique_ptr<dsp::MultibandCompressor> multiband;
    if (settings.multiband) {
        multiband = std::make_unique<dsp::MultibandCompressor>(rate, input.channels, block_frames);
        multiband->set(*settings.multiband);
    }
    if (linear_eq.empty()) {
        for (const EqBand& band : settings.eq) {
            filters.emplace_back().set(dsp::make_biquad(band.type, rate, band.freq_hz, band.q, band.gain_db));
        }
        run_blocks(out, filters, multiband.get());
        return out;
    }
    run_blocks(out, filters, nullptr);
    auto filtered = dsp::filter_linear_phase(std::span<f32>(out.samples.data(), out.frames() * out.channels),
                                             out.channels, linear_eq);
    if (!filtered.ok()) {
        return filtered.error();
    }
    std::vector<dsp::Biquad> none;
    run_blocks(out, none, multiband.get());
    return out;
}

/// Applies the gain and the limiter to a track, and removes the delay of the limiter.
formats::PcmAudio limit(const formats::PcmAudio& input, const MasteringSettings& settings, f64 gain_db,
                        f64 ceiling_db) {
    dsp::Limiter limiter(input.sample_rate, input.channels);
    dsp::LimiterSettings limiter_settings = settings.limiter;
    limiter_settings.input_gain_db = gain_db;
    limiter_settings.ceiling_db = ceiling_db;
    limiter.set(limiter_settings);
    const usize latency = limiter.latency();
    const usize frames = input.frames();
    std::vector<f32> buffer(input.samples.begin(), input.samples.begin() + static_cast<ssize>(frames * input.channels));
    buffer.resize((frames + latency) * input.channels, 0.0F);
    for (usize at = 0; at < buffer.size(); at += block_frames * input.channels) {
        limiter.process(
            std::span<f32>(buffer).subspan(at, std::min(block_frames * input.channels, buffer.size() - at)));
    }
    formats::PcmAudio out = input;
    std::copy(buffer.begin() + static_cast<ssize>(latency * input.channels), buffer.end(), out.samples.begin());
    return out;
}

/// The sums of an HDCD check over one or more tracks.
struct HdcdErrorSum {
    f64 squares{0.0};         ///< The sum of the squared differences.
    u64 samples{0};           ///< The number of samples.
    f64 peak{0.0};            ///< The largest difference.
    bool all_detected{true};  ///< True while the decoder found HDCD in each track.
};

/// Decodes one track of 16-bit HDCD samples, adds its differences from the master to the sums, and
/// puts the decoder facts into the check.
void add_hdcd_track(const formats::PcmAudio& master, std::span<const s16> encoded, HdcdCheck& check,
                    HdcdErrorSum& sum) {
    dsp::HdcdDecoder decoder(master.sample_rate, master.channels);
    constexpr usize kBlock = 4096;
    std::vector<s32> out(kBlock);
    constexpr f64 kScale = 1.0 / 2147483648.0;
    for (usize at = 0; at < encoded.size(); at += kBlock) {
        const usize n = std::min(kBlock, encoded.size() - at);
        decoder.process(encoded.subspan(at, n), std::span<s32>(out.data(), n));
        for (usize i = 0; i < n; ++i) {
            const f64 d = static_cast<f64>(out[i]) * kScale - static_cast<f64>(master.samples[at + i]);
            sum.squares += d * d;
            sum.peak = std::max(sum.peak, std::abs(d));
        }
    }
    sum.samples += encoded.size();
    const auto report = decoder.report();
    sum.all_detected = sum.all_detected && report.detected;
    check.detected = sum.all_detected;
    check.peak_extend = check.peak_extend || report.peak_extend != dsp::HdcdPeakExtend::never;
    check.max_gain_db = std::min(check.max_gain_db, report.max_gain_db);
    check.decoder_errors += report.errors;
    check.peak_error_db = to_db(sum.peak);
    check.rms_error_db = sum.samples == 0 ? -200.0 : to_db(std::sqrt(sum.squares / static_cast<f64>(sum.samples)));
}

/// Encodes each track to 16-bit HDCD in place (as float values of 16-bit samples), and checks each
/// track with the decoder against its float master.
HdcdCheck encode_hdcd(std::vector<formats::PcmAudio>& tracks, const dsp::HdcdEncoderOptions& options) {
    HdcdCheck check;
    HdcdErrorSum sum;
    for (usize t = 0; t < tracks.size(); ++t) {
        auto& track = tracks[t];
        auto track_options = options;
        track_options.seed = options.seed + t;
        const dsp::HdcdEncoder encoder(track.sample_rate, track.channels, track_options);
        const auto result = encoder.encode(track.samples);
        check.codes += result.codes;
        check.clipped += result.clipped;
        add_hdcd_track(track, result.samples, check, sum);
        for (usize i = 0; i < result.samples.size(); ++i) {
            track.samples[i] = formats::int_to_float(result.samples[i], 16);
        }
    }
    return check;
}

/// Checks that the tracks can be mastered together.
Result<void> validate(std::span<const formats::PcmAudio> tracks) {
    if (tracks.empty()) {
        return fail(ErrorCode::invalid_argument, "There is no audio to master");
    }
    for (const auto& track : tracks) {
        if (track.channels == 0 || track.channels > 8 || track.sample_rate < 8000) {
            return fail(ErrorCode::invalid_argument, "The audio must have 1 to 8 channels and 8 kHz or more");
        }
        if (track.channels != tracks.front().channels || track.sample_rate != tracks.front().sample_rate) {
            return fail(ErrorCode::invalid_argument, "All tracks must have the same sample rate and channel count");
        }
    }
    return {};
}

/// Masters a set of tracks with one gain.
Result<std::vector<formats::PcmAudio>> master(std::span<const formats::PcmAudio> tracks,
                                              const MasteringSettings& settings, MasteringReport* report,
                                              const MasteringProgress& progress) {
    auto valid = validate(tracks);
    if (!valid.ok()) {
        return valid.error();
    }
    if (settings.cd_encoding == CdEncoding::hdcd &&
        (settings.dither_bits != 16 || tracks.front().channels > dsp::HdcdDecoder::kMaxChannels)) {
        return fail(ErrorCode::invalid_argument, "HDCD needs 16-bit output and 1 or 2 channels");
    }
    const int passes = std::max(settings.max_passes, 1);
    const f64 steps = 3.0 + passes;
    f64 step = 0.0;
    auto advance = [&]() {
        step += 1.0;
        return !progress || progress(std::min(step / steps, 1.0));
    };
    auto cancelled = [] {
        return Result<std::vector<formats::PcmAudio>>(fail(ErrorCode::conflict, "Mastering was cancelled"));
    };

    MasteringReport result;
    auto input = measure(tracks);
    if (!input.ok()) {
        return input.error();
    }
    result.input_lufs = input.value().lufs;
    result.input_true_peak_db = to_db(input.value().true_peak);
    if (!advance()) {
        return cancelled();
    }

    std::vector<formats::PcmAudio> pre;
    pre.reserve(tracks.size());
    std::vector<f32> linear_eq;
    if (settings.eq_phase == EqPhase::linear && !settings.eq.empty()) {
        auto designed = design_linear_eq(settings, tracks.front().sample_rate);
        if (!designed.ok()) {
            return designed.error();
        }
        linear_eq = std::move(designed).value();
    }
    for (const auto& track : tracks) {
        auto processed = pre_process(track, settings, linear_eq);
        if (!processed.ok()) {
            return processed.error();
        }
        pre.push_back(std::move(processed).value());
    }
    auto pre_measure = measure(pre);
    if (!pre_measure.ok()) {
        return pre_measure.error();
    }
    if (!advance()) {
        return cancelled();
    }

    // The gain search: the limiter lowers the loudness of loud audio, so measure the output and
    // correct the gain until the loudness is in the tolerance.
    const bool silent = !std::isfinite(pre_measure.value().lufs);
    f64 gain = settings.gain_db;
    if (settings.target_lufs && !silent) {
        gain = std::min(*settings.target_lufs - pre_measure.value().lufs, max_gain_db);
    }
    f64 ceiling = std::min(settings.limiter.ceiling_db, 0.0);
    std::vector<formats::PcmAudio> out;
    Measurement output;
    for (int pass = 1; pass <= passes; ++pass) {
        out.clear();
        for (const auto& track : pre) {
            out.push_back(limit(track, settings, gain, ceiling));
        }
        auto measured = measure(out);
        if (!measured.ok()) {
            return measured.error();
        }
        output = measured.value();
        result.passes = pass;
        if (!advance()) {
            return cancelled();
        }
        if (silent) {
            break;
        }
        // The true peak between samples can be above the sample peak ceiling: lower the ceiling by the excess.
        const f64 excess =
            settings.true_peak_ceiling_db ? to_db(output.true_peak) - *settings.true_peak_ceiling_db : 0.0;
        const f64 error = settings.target_lufs ? *settings.target_lufs - output.lufs : 0.0;
        const bool loudness_ok = std::abs(error) <= settings.tolerance_lu;
        if (excess <= 0.0 && loudness_ok) {
            break;
        }
        if (pass == passes || (!loudness_ok && error > 0.0 && gain >= max_gain_db && excess <= 0.0)) {
            result.target_reached = false;
            break;
        }
        if (excess > 0.0) {
            ceiling -= excess + 0.05;
        }
        if (!loudness_ok) {
            gain = std::min(gain + error, max_gain_db);
        }
    }
    result.gain_db = gain;
    result.limiter_ceiling_db = ceiling;
    result.peak_reduction_db = std::max(0.0, to_db(pre_measure.value().sample_peak) + gain - to_db(output.sample_peak));
    step = steps - 1.0;

    const bool hdcd = settings.dither_bits && settings.cd_encoding == CdEncoding::hdcd;
    if (settings.dither_bits && !hdcd) {
        for (usize t = 0; t < out.size(); ++t) {
            dsp::Dither dither(*settings.dither_bits, settings.noise_shaping, 0x5EED + t);
            dither.process(out[t].samples, out[t].channels);
        }
    }
    // For HDCD, the output values are the master that a decoder gives back, so the chain measures
    // the master before the encoder; the undecoded level goes into the HDCD check.
    auto final_measure = measure(out);
    if (!final_measure.ok()) {
        return final_measure.error();
    }
    result.output_lufs = final_measure.value().lufs;
    result.output_true_peak_db = to_db(final_measure.value().true_peak);
    if (hdcd) {
        result.hdcd = encode_hdcd(out, settings.hdcd);
        auto undecoded = measure(out);
        if (!undecoded.ok()) {
            return undecoded.error();
        }
        result.hdcd->undecoded_lufs = undecoded.value().lufs;
    }
    if (!advance()) {
        return cancelled();
    }
    if (report != nullptr) {
        *report = result;
    }
    return out;
}

}  // namespace

/// Masters one track.
Result<formats::PcmAudio> master_track(const formats::PcmAudio& input, const MasteringSettings& settings,
                                       MasteringReport* report, const MasteringProgress& progress) {
    auto out = master(std::span<const formats::PcmAudio>(&input, 1), settings, report, progress);
    if (!out.ok()) {
        return out.error();
    }
    return std::move(out.value().front());
}

/// Masters the tracks of an album with one gain for all tracks.
Result<std::vector<formats::PcmAudio>> master_album(std::span<const formats::PcmAudio> tracks,
                                                    const MasteringSettings& settings, MasteringReport* report,
                                                    const MasteringProgress& progress) {
    return master(tracks, settings, report, progress);
}

/// Checks the shapes, then decodes the encoded audio and compares it with the master.
Result<HdcdCheck> check_hdcd(const formats::PcmAudio& master, const formats::PcmAudio& encoded) {
    if (master.channels == 0 || master.channels > dsp::HdcdDecoder::kMaxChannels ||
        master.channels != encoded.channels || master.sample_rate != encoded.sample_rate ||
        master.samples.size() != encoded.samples.size()) {
        return fail(ErrorCode::invalid_argument,
                    "The master and the HDCD audio must have the same rate, length and 1 or 2 channels");
    }
    std::vector<s16> samples(encoded.samples.size());
    for (usize i = 0; i < samples.size(); ++i) {
        samples[i] = static_cast<s16>(formats::float_to_int(encoded.samples[i], 16));
    }
    HdcdCheck check;
    HdcdErrorSum sum;
    add_hdcd_track(master, samples, check, sum);
    return check;
}

}  // namespace dc::mastering
