// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/dsp/dsd.hpp>
#include <deckcast/dsp/dsd_edit.hpp>
#include <deckcast/dsp/dst.hpp>
#include <deckcast/sacd/render.hpp>

#include <algorithm>
#include <cstddef>
#include <fstream>
#include <utility>

namespace dc::sacd {
namespace {

/// The bytes of the start of a file that the probe reads.
constexpr usize kProbeBytes = usize{1} << 20;

/// Gives the bytes of a vector as std::byte.
std::span<const std::byte> as_bytes(const std::vector<u8>& v) {
    return {reinterpret_cast<const std::byte*>(v.data()), v.size()};
}

/// Tells if the start of a file is the start of a DSF ("DSD ") or a DSDIFF ("FRM8") file.
bool has_dsd_magic(const std::vector<u8>& head) {
    const auto starts = [&](const char* magic) {
        /// Compares the first four bytes with a magic text.
        return head.size() >= 4 && std::equal(head.begin(), head.begin() + 4, magic);
    };
    return starts("DSD ") || starts("FRM8");
}

/// Gives the place of a clip in its file for messages.
std::string clip_name(const Clip& clip) {
    return "\"" + clip.file + "\"";
}

/// Cuts the frames of a clip out of decoded DSD audio.
Result<std::vector<std::vector<u8>>> cut_plain(const Clip& clip, u32 channels, const formats::DsdAudio& audio) {
    if (audio.sample_rate != kSacdDsdRate) {
        return fail(ErrorCode::unsupported, clip_name(clip) + " is not DSD64; an SACD needs DSD64.");
    }
    if (audio.channel_count() != channels) {
        return fail(ErrorCode::invalid_argument, clip_name(clip) + " has " + std::to_string(audio.channel_count()) +
                                                     " channel(s); the area needs " + std::to_string(channels) + ".");
    }
    const u64 first = clip.source_start * kFrameBytes;
    const u64 bytes = clip.length * kFrameBytes;
    std::vector<std::vector<u8>> out;
    for (const auto& ch : audio.channels) {
        if (first + bytes > ch.size()) {
            return fail(ErrorCode::invalid_argument, "The clip ends after the end of " + clip_name(clip) + ".");
        }
        const auto begin = ch.begin() + static_cast<std::ptrdiff_t>(first);
        out.emplace_back(begin, begin + static_cast<std::ptrdiff_t>(bytes));
    }
    return out;
}

/// Decodes the DST frames of a clip.
Result<std::vector<std::vector<u8>>> decode_dst(const Clip& clip, u32 channels, const formats::DsdInfo& info,
                                                std::span<const std::byte> bytes) {
    if (info.sample_rate != kSacdDsdRate) {
        return fail(ErrorCode::unsupported, clip_name(clip) + " is not DSD64; an SACD needs DSD64.");
    }
    if (info.channels != channels) {
        return fail(ErrorCode::invalid_argument, clip_name(clip) + " has " + std::to_string(info.channels) +
                                                     " channel(s); the area needs " + std::to_string(channels) + ".");
    }
    auto frames = formats::read_dst_frames(bytes);
    if (!frames) {
        return frames.error();
    }
    if (clip.source_start + clip.length > frames.value().size()) {
        return fail(ErrorCode::invalid_argument, "The clip ends after the end of " + clip_name(clip) + ".");
    }
    dsp::DstDecoder decoder(channels);
    std::vector<u8> frame_out(decoder.output_bytes());
    std::vector<std::vector<u8>> out(channels, std::vector<u8>(static_cast<usize>(clip.length * kFrameBytes)));
    for (u64 f = 0; f < clip.length; ++f) {
        const auto& frame = frames.value()[static_cast<usize>(clip.source_start + f)];
        const std::span<const u8> in{reinterpret_cast<const u8*>(frame.data()), frame.size()};
        if (auto r = decoder.decode(in, frame_out); !r) {
            return fail(r.error().code, clip_name(clip) + ": DST frame " + std::to_string(clip.source_start + f) +
                                            ": " + r.error().message);
        }
        for (u64 b = 0; b < kFrameBytes; ++b) {
            for (u32 c = 0; c < channels; ++c) {
                out[c][static_cast<usize>(f * kFrameBytes + b)] = frame_out[static_cast<usize>(b * channels + c)];
            }
        }
    }
    return out;
}

/// Reads a PCM clip and converts it to DSD64.
Result<std::vector<std::vector<u8>>> convert_pcm(const Clip& clip, u32 channels, const PcmReadFn& pcm) {
    if (!pcm) {
        return fail(ErrorCode::unsupported, clip_name(clip) + " is not a DSD file, and PCM files cannot be read here.");
    }
    auto block = pcm(clip.file, clip.source_start, clip.length);
    if (!block) {
        return block.error();
    }
    if (block.value().channels != channels) {
        return fail(ErrorCode::invalid_argument, clip_name(clip) + " has " + std::to_string(block.value().channels) +
                                                     " channel(s); the area needs " + std::to_string(channels) + ".");
    }
    auto converter = dsp::PcmToDsd::make(block.value().sample_rate, kSacdDsdRate, channels);
    if (!converter) {
        return fail(ErrorCode::unsupported, clip_name(clip) + ": " + converter.error().message);
    }
    const u64 pcm_frames = clip.length * block.value().sample_rate / kFramesPerSecond;
    auto& samples = block.value().samples;
    samples.resize(static_cast<usize>(pcm_frames * channels), 0.0F);
    std::vector<std::vector<u8>> out(channels);
    for (auto& ch : out) {
        ch.reserve(static_cast<usize>(clip.length * kFrameBytes));
    }
    converter.value().process(samples, out);
    converter.value().finish(out);
    for (auto& ch : out) {
        ch.resize(static_cast<usize>(clip.length * kFrameBytes), formats::kDsdSilence);
    }
    return out;
}

/// Gives the larger of two edit results into a report.
void add_edit(RenderReport& report, const dsp::DsdEditResult& edit) {
    ++report.edits;
    report.modulator_resets += edit.modulator_resets;
    report.join_error = std::max(report.join_error, edit.join_error);
}

/// Applies the gain and the fades of a clip to its DSD.
Result<void> edit_clip(const Clip& clip, std::vector<std::vector<u8>>& channels, RenderReport& report) {
    if (clip.gain_db != 0.0F) {
        auto r = dsp::apply_dsd_gain(channels, kSacdDsdRate, {0, clip.length}, clip.gain_db);
        if (!r) {
            return r.error();
        }
        add_edit(report, r.value());
    }
    if (clip.fade_in > 0) {
        auto r = dsp::apply_dsd_fade(channels, kSacdDsdRate, {0, clip.fade_in}, clip.curve, true);
        if (!r) {
            return r.error();
        }
        add_edit(report, r.value());
    }
    if (clip.fade_out > 0) {
        auto r = dsp::apply_dsd_fade(channels, kSacdDsdRate, {clip.length - clip.fade_out, clip.fade_out}, clip.curve,
                                     false);
        if (!r) {
            return r.error();
        }
        add_edit(report, r.value());
    }
    return {};
}

}  // namespace

/// Reads the file, then cuts, decodes or converts the clip by the kind of file.
Result<std::vector<std::vector<u8>>> read_clip(const Clip& clip, u32 channels, const PcmReadFn& pcm) {
    const auto file = path_from_utf8(clip.file);
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::io, "Cannot open " + clip_name(clip) + ".");
    }
    std::vector<u8> head(16);
    in.read(reinterpret_cast<char*>(head.data()), static_cast<std::streamsize>(head.size()));
    head.resize(static_cast<usize>(in.gcount()));
    in.close();
    if (!has_dsd_magic(head)) {
        return convert_pcm(clip, channels, pcm);
    }
    auto bytes = read_whole_file(file);
    if (!bytes) {
        return fail(ErrorCode::io, "Cannot read " + clip_name(clip) + ".");
    }
    const auto span = as_bytes(bytes.value());
    auto info = formats::probe_dsd(span);
    if (!info) {
        return fail(info.error().code, clip_name(clip) + ": " + info.error().message);
    }
    if (info.value().compression == formats::DsdCompression::dst) {
        return decode_dst(clip, channels, info.value(), span);
    }
    auto audio = info.value().dsdiff ? formats::decode_dsdiff(span) : formats::decode_dsf(span);
    if (!audio) {
        return fail(audio.error().code, clip_name(clip) + ": " + audio.error().message);
    }
    return cut_plain(clip, channels, audio.value());
}

/// Reads the start of the file and probes its DSD header, or asks pcm_probe for other files.
std::optional<AudioProbe> probe_audio(const std::string& file, const AudioProbeFn& pcm_probe) {
    std::ifstream in(path_from_utf8(file), std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::vector<u8> head(kProbeBytes);
    in.read(reinterpret_cast<char*>(head.data()), static_cast<std::streamsize>(head.size()));
    head.resize(static_cast<usize>(in.gcount()));
    if (!has_dsd_magic(head)) {
        return pcm_probe ? pcm_probe(file) : std::nullopt;
    }
    const auto info = formats::probe_dsd(as_bytes(head));
    if (!info) {
        return std::nullopt;
    }
    AudioProbe p;
    p.dsd = true;
    p.dst = info.value().compression == formats::DsdCompression::dst;
    p.channels = info.value().channels;
    p.sample_rate = info.value().sample_rate;
    const u64 frame_samples = formats::sacd_frame_samples(info.value().sample_rate);
    p.frames = p.dst ? info.value().dst_frames : (frame_samples == 0 ? 0 : info.value().samples / frame_samples);
    return p;
}

/// Reads, edits and gives each clip to the sink in order.
Result<RenderReport> render_area(const Area& area, const ClipReadFn& read, const DsdSinkFn& sink,
                                 const RenderProgressFn& progress, const std::atomic<bool>* cancel) {
    RenderReport report;
    report.frames = area_length(area);
    const u32 channels = area_channels(area.kind);
    u64 done = 0;
    for (const auto& clip : area.clips) {
        if (cancel != nullptr && cancel->load()) {
            return fail(ErrorCode::conflict, "The render was cancelled.");
        }
        if (clip.length == 0) {
            return fail(ErrorCode::invalid_argument, "A clip of " + clip_name(clip) + " has no length.");
        }
        if (clip.fade_in + clip.fade_out > clip.length) {
            return fail(ErrorCode::invalid_argument, "The fades of a clip of " + clip_name(clip) + " are too long.");
        }
        auto audio = read(clip, channels);
        if (!audio) {
            return audio.error();
        }
        auto& bytes = audio.value();
        if (bytes.size() != channels || std::any_of(bytes.begin(), bytes.end(), [&](const std::vector<u8>& ch) {
                /// Tells if a channel does not have the bytes of the clip.
                return ch.size() != clip.length * kFrameBytes;
            })) {
            return fail(ErrorCode::internal, "The reader gave the wrong size for " + clip_name(clip) + ".");
        }
        const u64 edits_before = report.edits;
        if (auto r = edit_clip(clip, bytes, report); !r) {
            return r.error();
        }
        ++report.clips;
        if (report.edits == edits_before) {
            ++report.kept_clips;
        }
        if (auto r = sink(bytes); !r) {
            return r.error();
        }
        done += clip.length;
        if (progress) {
            progress(done, report.frames);
        }
    }
    return report;
}

/// Collects the clips of the render in one DsdAudio.
Result<formats::DsdAudio> render_area_audio(const Area& area, const ClipReadFn& read, RenderReport* report) {
    formats::DsdAudio audio;
    audio.sample_rate = kSacdDsdRate;
    const u32 channels = area_channels(area.kind);
    audio.channels.resize(channels);
    for (auto& ch : audio.channels) {
        ch.reserve(static_cast<usize>(area_length(area) * kFrameBytes));
    }
    auto r = render_area(area, read, [&](std::span<const std::vector<u8>> part) -> Result<void> {
        /// Appends the bytes of a clip to each channel.
        for (u32 c = 0; c < channels; ++c) {
            audio.channels[c].insert(audio.channels[c].end(), part[c].begin(), part[c].end());
        }
        return {};
    });
    if (!r) {
        return r.error();
    }
    audio.samples = r.value().frames * kFrameBytes * 8;
    if (report != nullptr) {
        *report = r.value();
    }
    return audio;
}

}  // namespace dc::sacd
