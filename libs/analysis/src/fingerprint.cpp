// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/analysis/fingerprint.hpp>

#include <deckcast/base/path.hpp>

#include <algorithm>
#include <cmath>
#include <memory>

#ifdef DC_ANALYSIS_HAS_CHROMAPRINT
#include <chromaprint.h>
#endif
#ifdef DC_ANALYSIS_HAS_MEDIA
#include <deckcast/media/decoder.hpp>
#endif

namespace dc::analysis {

#ifdef DC_ANALYSIS_HAS_CHROMAPRINT
namespace {

/// The sample rate that Chromaprint works at. Audio at this rate needs no resampler in Chromaprint.
constexpr u32 chromaprint_rate = 11025;

/// Frees a Chromaprint context at the end of the scope.
struct ContextFree {
    /// Frees the context.
    void operator()(ChromaprintContext* context) const noexcept { chromaprint_free(context); }
};

/// Converts a float sample to a 16-bit sample, with clipping.
s16 to_s16(f32 sample) noexcept {
    const f32 scaled = std::clamp(sample, -1.0F, 1.0F) * 32767.0F;
    return static_cast<s16>(std::lround(scaled));
}

/// Makes a fingerprint from interleaved float frames that come in blocks from a function.
/// next(buffer) fills interleaved frames and gives the number of frames, or 0 at the end.
template <class Next>
Result<AudioFingerprint> run_chromaprint(u32 sample_rate, u16 channels, f64 max_seconds, Next&& next) {
    if (sample_rate == 0 || channels == 0) {
        return fail(ErrorCode::invalid_argument, "The audio has no sample rate or no channels");
    }
    const std::unique_ptr<ChromaprintContext, ContextFree> context(chromaprint_new(CHROMAPRINT_ALGORITHM_DEFAULT));
    if (!context) {
        return fail(ErrorCode::internal, "Chromaprint cannot make a context");
    }
    // Chromaprint mixes stereo itself. More channels are mixed here to mono.
    const int fed_channels = channels <= 2 ? channels : 1;
    if (chromaprint_start(context.get(), static_cast<int>(sample_rate), fed_channels) != 1) {
        return fail(ErrorCode::internal, "Chromaprint cannot start");
    }
    const auto max_frames = static_cast<s64>(max_seconds * sample_rate);
    constexpr usize block_frames = 8192;
    std::vector<f32> block(block_frames * channels);
    std::vector<s16> samples(block_frames * static_cast<usize>(fed_channels));
    s64 done = 0;
    while (done < max_frames) {
        auto got = next(std::span<f32>(block));
        if (!got) {
            return got.error();
        }
        usize frames = got.value();
        if (frames == 0) {
            break;
        }
        frames = static_cast<usize>(std::min<s64>(static_cast<s64>(frames), max_frames - done));
        if (fed_channels == channels) {
            for (usize i = 0; i < frames * channels; ++i) {
                samples[i] = to_s16(block[i]);
            }
        } else {
            for (usize f = 0; f < frames; ++f) {
                f32 sum = 0.0F;
                for (usize c = 0; c < channels; ++c) {
                    sum += block[f * channels + c];
                }
                samples[f] = to_s16(sum / static_cast<f32>(channels));
            }
        }
        if (chromaprint_feed(context.get(), samples.data(),
                             static_cast<int>(frames * static_cast<usize>(fed_channels))) != 1) {
            return fail(ErrorCode::internal, "Chromaprint cannot take the audio");
        }
        done += static_cast<s64>(frames);
    }
    if (chromaprint_finish(context.get()) != 1) {
        return fail(ErrorCode::internal, "Chromaprint cannot finish the fingerprint");
    }
    AudioFingerprint fingerprint;
    fingerprint.algorithm = CHROMAPRINT_ALGORITHM_DEFAULT;
    fingerprint.item_ms = static_cast<u32>(chromaprint_get_item_duration_ms(context.get()));
    fingerprint.duration_s = static_cast<f64>(done) / sample_rate;
    u32* raw = nullptr;
    int size = 0;
    if (chromaprint_get_raw_fingerprint(context.get(), &raw, &size) != 1) {
        return fingerprint;  // Too short for one item.
    }
    fingerprint.items.assign(raw, raw + std::max(size, 0));
    chromaprint_dealloc(raw);
    return fingerprint;
}

}  // namespace
#endif

/// Tells if the build has Chromaprint.
bool has_fingerprints() noexcept {
#ifdef DC_ANALYSIS_HAS_CHROMAPRINT
    return true;
#else
    return false;
#endif
}

/// Makes the fingerprint of audio in memory.
Result<AudioFingerprint> fingerprint_audio(const formats::PcmAudio& audio, const FingerprintOptions& options) {
#ifdef DC_ANALYSIS_HAS_CHROMAPRINT
    usize position = 0;
    return run_chromaprint(audio.sample_rate, audio.channels, options.max_seconds,
                           [&](std::span<f32> out) -> Result<usize> {
                               const usize count = std::min(out.size(), audio.samples.size() - position);
                               std::copy_n(audio.samples.begin() + static_cast<ssize>(position), count, out.begin());
                               position += count;
                               return count / audio.channels;
                           });
#else
    (void)audio;
    (void)options;
    return fail(ErrorCode::unsupported, "This build has no Chromaprint");
#endif
}

/// Decodes the start of a file and makes its fingerprint.
Result<AudioFingerprint> fingerprint_file(const std::filesystem::path& file, const FingerprintOptions& options) {
#if defined(DC_ANALYSIS_HAS_CHROMAPRINT) && defined(DC_ANALYSIS_HAS_MEDIA)
    // FFmpeg mixes to mono and resamples to the rate of Chromaprint, so the decode is small.
    auto decoder = media::Decoder::open(file, media::DecoderOptions{chromaprint_rate, 1});
    if (!decoder) {
        return decoder.error();
    }
    return run_chromaprint(chromaprint_rate, 1, options.max_seconds,
                           [&](std::span<f32> out) { return decoder.value()->read(out); });
#else
    (void)file;
    (void)options;
    return fail(ErrorCode::unsupported, "This build has no Chromaprint or no FFmpeg");
#endif
}

/// Gives the compressed Base64 text of a fingerprint.
Result<std::string> acoustid_text(const AudioFingerprint& fingerprint) {
#ifdef DC_ANALYSIS_HAS_CHROMAPRINT
    char* encoded = nullptr;
    int size = 0;
    if (chromaprint_encode_fingerprint(fingerprint.items.data(), static_cast<int>(fingerprint.items.size()),
                                       fingerprint.algorithm, &encoded, &size, 1) != 1) {
        return fail(ErrorCode::internal, "Chromaprint cannot encode the fingerprint");
    }
    std::string text(encoded, static_cast<usize>(std::max(size, 0)));
    chromaprint_dealloc(encoded);
    return text;
#else
    (void)fingerprint;
    return fail(ErrorCode::unsupported, "This build has no Chromaprint");
#endif
}

}  // namespace dc::analysis
