// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/disc_jobs/hdcd_scan.hpp>

#include <deckcast/disc_jobs/wav_writer.hpp>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <system_error>

namespace dc::disc_jobs {

namespace {

constexpr u32 kRate = 44100;
constexpr u16 kChannels = 2;
constexpr usize kFrameBytes = 4;
constexpr usize kBlockFrames = 4096;
constexpr usize kWavHeader = 44;

/// Gives the 16-bit samples of little-endian audio bytes. The byte count is a multiple of 2.
void to_samples(std::span<const u8> audio, std::vector<s16>& out) {
    out.resize(audio.size() / 2);
    for (usize i = 0; i < out.size(); ++i) {
        out[i] = static_cast<s16>(static_cast<u16>(audio[2 * i] | (audio[2 * i + 1] << 8U)));
    }
}

}  // namespace

/// Makes a stereo decoder at 44.1 kHz with the default options.
HdcdScan::HdcdScan() : decoder_(kRate, kChannels) {}

/// Clears the decoder and the bytes of a part frame.
void HdcdScan::reset() noexcept {
    decoder_.reset();
    carried_ = 0;
}

/// Completes the part frame of the last call first, then decodes the whole frames, and keeps the
/// rest.
void HdcdScan::add(std::span<const u8> audio) {
    if (carried_ > 0) {
        const usize take = std::min(kFrameBytes - carried_, audio.size());
        std::copy_n(audio.begin(), take, carry_.begin() + static_cast<std::ptrdiff_t>(carried_));
        carried_ += take;
        audio = audio.subspan(take);
        if (carried_ < kFrameBytes) {
            return;
        }
        decode(carry_);
        carried_ = 0;
    }
    const usize whole = audio.size() / kFrameBytes * kFrameBytes;
    decode(audio.first(whole));
    const auto rest = audio.subspan(whole);
    std::copy(rest.begin(), rest.end(), carry_.begin());
    carried_ = rest.size();
}

/// Decodes whole frames in blocks of kBlockFrames, so that the buffers stay small.
void HdcdScan::decode(std::span<const u8> audio) {
    constexpr usize block = kBlockFrames * kFrameBytes;
    while (!audio.empty()) {
        const usize n = std::min(block, audio.size());
        to_samples(audio.first(n), input_);
        output_.resize(input_.size());
        decoder_.process(input_, output_);
        audio = audio.subspan(n);
    }
}

/// Names the peak extension, the largest gain step and the number of codes.
std::string hdcd_summary(const dsp::HdcdReport& report) {
    std::string out = "peak extension ";
    switch (report.peak_extend) {
        case dsp::HdcdPeakExtend::never: out += "never"; break;
        case dsp::HdcdPeakExtend::permanent: out += "permanent"; break;
        case dsp::HdcdPeakExtend::intermittent: out += "intermittent"; break;
    }
    std::array<char, 32> gain{};
    std::snprintf(gain.data(), gain.size(), "%.1f", static_cast<f64>(report.max_gain_db));
    out += report.max_gain_db < 0.0F ? std::string(", gain down to ") + gain.data() + " dB" : ", no gain";
    out += ", " + std::to_string(report.packets) + " codes";
    if (report.format_a && report.format_b) {
        out += ", format A and B";
    }
    if (report.errors > 0) {
        out += ", " + std::to_string(report.errors) + " bad codes";
    }
    return out;
}

/// Puts the file name of the track file into the folder kHdcdFolder next to it.
std::filesystem::path hdcd_output_for(const std::filesystem::path& track_file, const char* extension) {
    auto name = track_file.filename();
    name.replace_extension(extension);
    return track_file.parent_path() / kHdcdFolder / name;
}

/// Reads the CD audio in blocks, decodes each block and writes the top 24 bits of each 32-bit sample.
Result<dsp::HdcdReport> write_hdcd_wav(const std::filesystem::path& cd_wav, const std::filesystem::path& output) {
    std::ifstream in(cd_wav, std::ios::binary);
    in.seekg(static_cast<std::streamoff>(kWavHeader));
    if (!in) {
        return fail(ErrorCode::io, "Cannot read the file " + cd_wav.string());
    }
    std::error_code ec;
    if (output.has_parent_path()) {
        std::filesystem::create_directories(output.parent_path(), ec);
    }
    auto part = output;
    part += ".part";
    std::ofstream out(part, std::ios::binary | std::ios::trunc);
    const auto failed = [&](const std::filesystem::path& file) {
        out.close();
        std::error_code ignored;
        std::filesystem::remove(part, ignored);
        return fail(ErrorCode::io, "Cannot write the file " + file.string());
    };
    auto header = pcm_wav_header(0, kRate, kChannels, 24);
    out.write(reinterpret_cast<const char*>(header.data()), static_cast<std::streamsize>(header.size()));

    dsp::HdcdDecoder decoder(kRate, kChannels);
    std::vector<u8> bytes(kBlockFrames * kFrameBytes);
    std::vector<s16> samples;
    std::vector<s32> decoded;
    std::vector<u8> packed;
    u64 data_bytes = 0;
    while (in) {
        in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        const auto got = static_cast<usize>(in.gcount()) / kFrameBytes * kFrameBytes;
        if (got == 0) {
            break;
        }
        to_samples(std::span<const u8>(bytes).first(got), samples);
        decoded.resize(samples.size());
        decoder.process(samples, decoded);
        packed.resize(decoded.size() * 3);
        for (usize i = 0; i < decoded.size(); ++i) {
            const auto v = static_cast<u32>(decoded[i]);
            packed[3 * i] = static_cast<u8>((v >> 8U) & 0xFFU);
            packed[3 * i + 1] = static_cast<u8>((v >> 16U) & 0xFFU);
            packed[3 * i + 2] = static_cast<u8>((v >> 24U) & 0xFFU);
        }
        out.write(reinterpret_cast<const char*>(packed.data()), static_cast<std::streamsize>(packed.size()));
        data_bytes += packed.size();
    }
    if (!in.eof()) {
        return failed(cd_wav);
    }
    if (data_bytes > 0xFFFFFFFFULL - 36) {
        return failed(output);
    }
    header = pcm_wav_header(static_cast<u32>(data_bytes), kRate, kChannels, 24);
    out.seekp(0);
    out.write(reinterpret_cast<const char*>(header.data()), static_cast<std::streamsize>(header.size()));
    out.close();
    if (!out) {
        return failed(output);
    }
    std::filesystem::rename(part, output, ec);
    if (ec) {
        std::filesystem::remove(part, ec);
        return fail(ErrorCode::io, "Cannot write the file " + output.string());
    }
    return decoder.report();
}

}  // namespace dc::disc_jobs
