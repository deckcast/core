// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/hdcd.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <span>
#include <string>
#include <vector>

namespace dc::dsp {
namespace {

/// The descrambled control bits of the channels of a test signal, one bit for each sample.
struct HdcdBits {
    std::vector<std::vector<u8>> bits;  ///< The bits of each channel.

    /// Makes zero bits for the channels and frames.
    HdcdBits(u32 channels, usize frames) : bits(channels, std::vector<u8>(frames, 0)) {}

    /// Puts a format A code (sync word and control byte) that ends on frame last.
    void packet_a(u32 channel, usize last, u32 byte) { put(channel, last, (u64{0x7E0FA005U} << 8U) | byte, 40); }

    /// Puts a format B code (sync word, control byte and check byte) that ends on frame last.
    void packet_b(u32 channel, usize last, u32 byte, u32 check) {
        put(channel, last, (u64{0x7E0FA006U} << 16U) | (u64{byte} << 8U) | check, 48);
    }

    /// Puts a format B code with a correct check byte in all channels.
    void packet_b_all(usize last, u32 byte) {
        for (u32 c = 0; c < bits.size(); ++c) {
            packet_b(c, last, byte, byte ^ 0xFFU);
        }
    }

    /// Puts count bits of value, the most significant bit first, so that the last bit is on frame last.
    void put(u32 channel, usize last, u64 value, u32 count) {
        for (u32 k = 0; k < count; ++k) {
            bits[channel][last + 1 - count + k] = static_cast<u8>((value >> (count - 1 - k)) & 1U);
        }
    }
};

/// Makes interleaved 16-bit audio with a constant level in each channel, and scrambles the control bits into the
/// low bits: b[n] = d[n] ^ b[n - 5] ^ b[n - 23].
std::vector<s16> make_audio(const HdcdBits& d, const std::vector<s16>& levels) {
    const usize n = d.bits.size();
    const usize frames = d.bits[0].size();
    std::vector<s16> out(frames * n);
    for (usize c = 0; c < n; ++c) {
        std::vector<u8> raw(frames, 0);
        for (usize i = 0; i < frames; ++i) {
            const u8 b5 = i >= 5 ? raw[i - 5] : 0;
            const u8 b23 = i >= 23 ? raw[i - 23] : 0;
            raw[i] = static_cast<u8>(d.bits[c][i] ^ b5 ^ b23);
            const auto level = static_cast<u16>(levels[c]);
            out[i * n + c] = static_cast<s16>((level & 0xFFFEU) | raw[i]);
        }
    }
    return out;
}

/// Decodes all of the audio in one call.
std::vector<s32> decode(HdcdDecoder& dec, const std::vector<s16>& in) {
    std::vector<s32> out(in.size());
    dec.process(in, out);
    return out;
}

/// Gives the output for a sample at an attenuation, without peak extension.
s32 attenuated(s16 sample, u32 attenuation) {
    const s64 v = static_cast<s64>(sample) * 32768;
    return static_cast<s32>((v * static_cast<s64>(HdcdDecoder::gain_coefficient(attenuation))) >> 23);
}

/// Checks the gain coefficients at the values of the description.
TEST(Hdcd, GainCoefficients) {
    EXPECT_EQ(HdcdDecoder::gain_coefficient(0), 8388608U);
    EXPECT_EQ(HdcdDecoder::gain_coefficient(1), 8384836U);
    EXPECT_EQ(HdcdDecoder::gain_coefficient(128), 7919356U);
    EXPECT_EQ(HdcdDecoder::gain_coefficient(256), 7476354U);
    EXPECT_EQ(HdcdDecoder::gain_coefficient(768), 5938679U);
    EXPECT_EQ(HdcdDecoder::gain_coefficient(1024), 5292854U);
    EXPECT_EQ(HdcdDecoder::gain_coefficient(1536), 4204263U);
    EXPECT_EQ(HdcdDecoder::gain_coefficient(1920), 3537446U);
}

/// Checks the peak extension curve at the check points of the description.
TEST(Hdcd, PeakExtendCurve) {
    const std::vector<std::pair<u32, u32>> points{
        {22913, 0x2CC08300U}, {23000, 0x2CED0800U}, {23424, 0x2DC60000U}, {24000, 0x2EF5C000U}, {24448, 0x2FE20000U},
        {25000, 0x31257000U}, {26000, 0x338E7F00U}, {27000, 0x36442800U}, {28000, 0x395EFF00U}, {29000, 0x3D160000U},
        {30000, 0x41CFBF00U}, {30592, 0x4575FF00U}, {31000, 0x48AFFF00U}, {31500, 0x4E45FF00U}, {31872, 0x55D5FF00U},
        {32000, 0x5A9DFF00U}, {32064, 0x5DA00000U}, {32400, 0x6E080000U}, {32767, 0x7FF38000U}, {32768, 0x80000000U}};
    for (const auto& [x, level] : points) {
        EXPECT_EQ(HdcdDecoder::peak_extend_level(x), level) << x;
    }
}

/// Audio without codes comes out 6 dB down and unchanged.
TEST(Hdcd, NoCodesIsPlainScaling) {
    HdcdBits bits(2, 5000);
    const auto in = make_audio(bits, {12345, -32768});
    HdcdDecoder dec(44100, 2);
    const auto out = decode(dec, in);
    for (usize i = 0; i < in.size(); ++i) {
        ASSERT_EQ(out[i], static_cast<s32>(in[i]) * 32768);
    }
    EXPECT_FALSE(dec.report().detected);
    EXPECT_EQ(dec.stats(0).expirations, -1);
    EXPECT_EQ(dec.stats(0).syncs, 0U);
}

/// A format A code with gain field 3 ramps the gain to -3 dB at 1/256 dB per sample, from its last sample.
TEST(Hdcd, FormatAGainRamp) {
    HdcdBits bits(2, 4000);
    const usize p = 500;
    bits.packet_a(0, p, 3);
    bits.packet_a(1, p, 3);
    const auto in = make_audio(bits, {20000, -20000});
    HdcdDecoder dec(44100, 2);
    const auto out = decode(dec, in);
    EXPECT_EQ(out[(p - 1) * 2], static_cast<s32>(in[(p - 1) * 2]) * 32768);
    EXPECT_EQ(out[p * 2], attenuated(in[p * 2], 1));
    EXPECT_EQ(out[(p + 1) * 2 + 1], attenuated(in[(p + 1) * 2 + 1], 2));
    EXPECT_EQ(out[(p + 767) * 2], attenuated(in[(p + 767) * 2], 768));
    EXPECT_EQ(out[(p + 2000) * 2 + 1], attenuated(in[(p + 2000) * 2 + 1], 768));
    EXPECT_EQ(dec.stats(0).packets_a, 1U);
    EXPECT_EQ(dec.stats(1).syncs, 1U);
    EXPECT_EQ(dec.stats(0).gains[6], 1U);
    const HdcdReport r = dec.report();
    EXPECT_TRUE(r.detected);
    EXPECT_TRUE(r.format_a);
    EXPECT_FALSE(r.format_b);
    EXPECT_EQ(r.packets, 2U);
    EXPECT_FLOAT_EQ(r.max_gain_db, -3.0F);
    EXPECT_EQ(r.peak_extend, HdcdPeakExtend::never);
}

/// The control expires N samples after the last code, and the gain then recovers at 1/32 dB per sample.
TEST(Hdcd, TimerExpiry) {
    const usize n = 88200;
    HdcdBits bits(2, n + 3000);
    const usize p = 300;
    bits.packet_b_all(p, 12);  // -6 dB.
    const auto in = make_audio(bits, {10000, 10000});
    HdcdDecoder dec(44100, 2);
    const auto out = decode(dec, in);
    EXPECT_EQ(out[(p + n - 1) * 2], attenuated(in[(p + n - 1) * 2], 1536));
    EXPECT_EQ(out[(p + n) * 2], attenuated(in[(p + n) * 2], 1528));
    EXPECT_EQ(out[(p + n + 191) * 2], static_cast<s32>(in[(p + n + 191) * 2]) * 32768);
    EXPECT_EQ(dec.stats(0).expirations, 1);
    EXPECT_EQ(dec.stats(1).packets_b, 1U);
}

/// The timer is 2 s at 48 kHz too: 96000 samples.
TEST(Hdcd, TimerFollowsTheRate) {
    HdcdBits bits(1, 97000);
    bits.packet_b(0, 100, 2, 0xFDU);
    const auto in = make_audio(bits, {8000});
    HdcdDecoder dec(48000, 1);
    const auto out = decode(dec, in);
    EXPECT_EQ(out[100 + 95999], attenuated(in[100 + 95999], 256));
    EXPECT_EQ(out[100 + 96000], attenuated(in[100 + 96000], 248));
}

/// Rejected codes count as errors and change nothing.
TEST(Hdcd, RejectsBadCodes) {
    HdcdBits bits(2, 3000);
    bits.packet_b(0, 200, 4, 0x00);
    bits.packet_b(1, 200, 4, 0x00);
    bits.packet_a(0, 1000, 0x08 | 2);
    bits.packet_a(1, 1000, 0x40);
    const auto in = make_audio(bits, {5000, 5000});
    HdcdDecoder dec(44100, 2);
    const auto out = decode(dec, in);
    for (usize i = 0; i < in.size(); ++i) {
        ASSERT_EQ(out[i], static_cast<s32>(in[i]) * 32768);
    }
    EXPECT_EQ(dec.stats(0).syncs, 2U);
    EXPECT_EQ(dec.stats(0).check_failed, 1U);
    EXPECT_EQ(dec.stats(0).almost_a, 1U);
    EXPECT_EQ(dec.stats(1).almost_a, 1U);
    EXPECT_EQ(dec.stats(0).expirations, -1);
    const HdcdReport r = dec.report();
    EXPECT_FALSE(r.detected);
    EXPECT_EQ(r.errors, 4U);
    EXPECT_EQ(r.packets, 0U);
}

/// In stereo the gain changes only when both channels select the same gain.
TEST(Hdcd, StereoGainNeedsAgreement) {
    HdcdBits bits(2, 6000);
    bits.packet_b(0, 100, 4, 4 ^ 0xFFU);    // -2 dB.
    bits.packet_b(1, 100, 10, 10 ^ 0xFFU);  // -5 dB.
    bits.packet_b_all(3000, 2);             // -1 dB.
    const auto in = make_audio(bits, {9000, 9000});
    HdcdDecoder dec(44100, 2);
    const auto out = decode(dec, in);
    EXPECT_EQ(out[2000 * 2], static_cast<s32>(in[2000 * 2]) * 32768);
    EXPECT_EQ(out[2000 * 2 + 1], static_cast<s32>(in[2000 * 2 + 1]) * 32768);
    EXPECT_EQ(out[5000 * 2], attenuated(in[5000 * 2], 256));
    EXPECT_EQ(out[5000 * 2 + 1], attenuated(in[5000 * 2 + 1], 256));
    EXPECT_FLOAT_EQ(dec.report().max_gain_db, -5.0F);

    // Without the stereo rule, each channel uses its own gain.
    HdcdDecoder own(44100, 2, HdcdOptions{2000, false, false});
    const auto out2 = decode(own, in);
    EXPECT_EQ(out2[2000 * 2], attenuated(in[2000 * 2], 512));
    EXPECT_EQ(out2[2000 * 2 + 1], attenuated(in[2000 * 2 + 1], 1280));
}

/// Peak extension changes only the samples at or above 22913, in the channel that selects it.
TEST(Hdcd, PeakExtension) {
    HdcdBits bits(2, 400);
    bits.packet_b(0, 100, 0x10, 0x10 ^ 0xFFU);
    const auto in = make_audio(bits, {32000, 32000});
    HdcdDecoder dec(44100, 2);
    const auto out = decode(dec, in);
    EXPECT_EQ(out[99 * 2], static_cast<s32>(in[99 * 2]) * 32768);
    const auto mag = static_cast<u32>(in[200 * 2]);
    EXPECT_EQ(out[200 * 2], static_cast<s32>(HdcdDecoder::peak_extend_level(mag)));
    EXPECT_EQ(out[200 * 2 + 1], static_cast<s32>(in[200 * 2 + 1]) * 32768);
    EXPECT_EQ(dec.report().peak_extend, HdcdPeakExtend::permanent);
    EXPECT_FALSE(dec.report().detected);  // Only one channel had a code.

    // Negative full scale and the linear part below the threshold.
    HdcdDecoder forced(44100, 1, HdcdOptions{2000, true, true});
    const std::vector<s16> samples{-32768, 22912, -22913, 0};
    std::vector<s32> o(samples.size());
    forced.process(samples, o);
    EXPECT_EQ(o[0], std::numeric_limits<s32>::min());
    EXPECT_EQ(o[1], 22912 * 32768);
    EXPECT_EQ(o[2], -static_cast<s32>(0x2CC08300U));
    EXPECT_EQ(o[3], 0);
}

/// Format A and B codes, the transient filter bit and intermittent peak extension are reported.
TEST(Hdcd, ReportMixedCodes) {
    HdcdBits bits(2, 4000);
    for (u32 c = 0; c < 2; ++c) {
        bits.packet_a(c, 200, 0x20 | 2);             // Filter, -2 dB.
        bits.packet_b(c, 2000, 0x1F, 0x1F ^ 0xFFU);  // Peak extension, -7.5 dB.
    }
    const auto in = make_audio(bits, {1000, 1000});
    HdcdDecoder dec(44100, 2);
    (void)decode(dec, in);
    const HdcdReport r = dec.report();
    EXPECT_TRUE(r.format_a);
    EXPECT_TRUE(r.format_b);
    EXPECT_TRUE(r.transient_filter);
    EXPECT_EQ(r.peak_extend, HdcdPeakExtend::intermittent);
    EXPECT_FLOAT_EQ(r.max_gain_db, -7.5F);
    EXPECT_EQ(dec.stats(0).transient_filter, 1U);
    dec.reset();
    EXPECT_EQ(dec.report().packets, 0U);
}

/// The output does not depend on the size of the blocks.
TEST(Hdcd, BlockSizeDoesNotMatter) {
    HdcdBits bits(2, 20000);
    for (usize p = 100; p < 20000; p += 3001) {
        bits.packet_b_all(p, (p / 3001 % 2 == 0) ? 0x19 : 0x04);
    }
    const auto in = make_audio(bits, {30000, -25000});
    HdcdDecoder whole(44100, 2);
    const auto expected = decode(whole, in);
    for (const usize block : {1U, 37U, 4096U}) {
        HdcdDecoder dec(44100, 2);
        std::vector<s32> out(in.size());
        for (usize at = 0; at < in.size(); at += block * 2) {
            const usize len = std::min(block * 2, in.size() - at);
            dec.process(std::span<const s16>(in).subspan(at, len), std::span<s32>(out).subspan(at, len));
        }
        EXPECT_EQ(out, expected) << block;
    }
}

/// Reads the interleaved 16-bit samples and the rate of a PCM WAV file.
bool read_wav(const std::filesystem::path& path, std::vector<s16>& samples, u32& rate, u32& channels) {
    std::ifstream f(path, std::ios::binary);
    std::vector<u8> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (b.size() < 12 || std::memcmp(b.data(), "RIFF", 4) != 0) {
        return false;
    }
    const auto le32 = [&](usize at) {
        return static_cast<u32>(b[at]) | (static_cast<u32>(b[at + 1]) << 8U) | (static_cast<u32>(b[at + 2]) << 16U) |
               (static_cast<u32>(b[at + 3]) << 24U);
    };
    for (usize at = 12; at + 8 <= b.size();) {
        const u32 size = le32(at + 4);
        if (std::memcmp(b.data() + at, "fmt ", 4) == 0) {
            channels = static_cast<u32>(b[at + 10]) | (static_cast<u32>(b[at + 11]) << 8U);
            rate = le32(at + 12);
        } else if (std::memcmp(b.data() + at, "data", 4) == 0) {
            samples.resize(std::min<usize>(size, b.size() - at - 8) / 2);
            std::memcpy(samples.data(), b.data() + at + 8, samples.size() * 2);
            return true;
        }
        at += 8 + size + (size & 1U);
    }
    return false;
}

/// Gives the value of an environment variable, or an empty string.
std::string environment(const char* name) {
#if defined(_MSC_VER)
    char* buffer = nullptr;
    usize size = 0;
    if (_dupenv_s(&buffer, &size, name) != 0 || buffer == nullptr) {
        return {};
    }
    std::string value(buffer);
    std::free(buffer);
    return value;
#else
    const char* value = std::getenv(name);  // NOLINT(concurrency-mt-unsafe): read before the test runs threads.
    return value != nullptr ? std::string(value) : std::string();
#endif
}

/// Compares the decoder with the FFmpeg output of the clean-room test vectors, when DC_HDCD_VECTORS names their
/// folder. The vectors are not in the repository, because they are large.
TEST(Hdcd, MatchesFfmpegVectors) {
    const std::string dir = environment("DC_HDCD_VECTORS");
    if (dir.empty()) {
        GTEST_SKIP() << "Set DC_HDCD_VECTORS to the folder of the HDCD test vectors.";
    }
    usize vectors = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        if (entry.path().extension() != ".wav") {
            continue;
        }
        std::vector<s16> in;
        u32 rate = 0;
        u32 channels = 0;
        ASSERT_TRUE(read_wav(entry.path(), in, rate, channels)) << entry.path();
        std::filesystem::path ref = entry.path();
        ref.replace_extension(".ffmpeg.s32le.raw");
        std::ifstream f(ref, std::ios::binary);
        std::vector<s32> expected(in.size());
        f.read(reinterpret_cast<char*>(expected.data()), static_cast<std::streamsize>(expected.size() * 4));
        ASSERT_EQ(static_cast<usize>(f.gcount()), expected.size() * 4) << ref;
        HdcdDecoder dec(rate, channels);
        const auto out = decode(dec, in);
        usize diff = 0;
        for (usize i = 0; i < out.size(); ++i) {
            diff += out[i] != expected[i] ? 1U : 0U;
        }
        EXPECT_EQ(diff, 0U) << entry.path().filename();
        ++vectors;
    }
    EXPECT_GT(vectors, 0U);
}

}  // namespace
}  // namespace dc::dsp

namespace dc::dsp {
namespace {

/// Gives a stereo master: a sine at a level in dBFS, with the level changed at the given frames.
std::vector<f32> sine_master(usize frames, const std::vector<std::pair<usize, f64>>& levels, f64 rate = 44100.0) {
    std::vector<f32> out(frames * 2);
    usize at = 0;
    for (usize i = 0; i < frames; ++i) {
        while (at + 1 < levels.size() && levels[at + 1].first <= i) {
            ++at;
        }
        const f64 amp = std::pow(10.0, levels[at].second / 20.0);
        const f64 v = amp * std::sin(2.0 * 3.14159265358979 * 997.0 * static_cast<f64>(i) / rate);
        out[i * 2] = static_cast<f32>(v);
        out[i * 2 + 1] = static_cast<f32>(-v);
    }
    return out;
}

/// Gives the largest difference between the decoded audio and the master times 2^31, in LSBs of 20 bits, from frame
/// first.
f64 max_error_20_bits(const std::vector<f32>& master, const std::vector<s32>& decoded, usize first) {
    f64 worst = 0.0;
    for (usize i = first * 2; i < master.size(); ++i) {
        const f64 want = static_cast<f64>(master[i]) * 2147483648.0;
        worst = std::max(worst, std::fabs(static_cast<f64>(decoded[i]) - want));
    }
    return worst / 4096.0;  // One LSB of 20 bits is 2^12 in 32 bits.
}

/// A quiet master gets the largest gain step, and the decoder gives it back within the 20-bit range.
TEST(HdcdEncoder, QuietMasterRoundTrip) {
    const auto master = sine_master(44100 * 2, {{0, -30.0}});
    HdcdEncoder enc(44100, 2, HdcdEncoderOptions{true, true, 12, 250, false, 1});
    const HdcdEncodeResult r = enc.encode(master);
    EXPECT_EQ(r.codes, 8U);
    EXPECT_FALSE(r.peak_extend);
    EXPECT_FLOAT_EQ(r.max_gain_db, -6.0F);
    EXPECT_EQ(r.clipped, 0U);
    HdcdDecoder dec(44100, 2);
    std::vector<s32> out(r.samples.size());
    dec.process(r.samples, out);
    const HdcdReport rep = dec.report();
    EXPECT_TRUE(rep.detected);
    EXPECT_TRUE(rep.format_b);
    EXPECT_EQ(rep.packets, 16U);
    EXPECT_EQ(rep.errors, 0U);
    EXPECT_FLOAT_EQ(rep.max_gain_db, -6.0F);
    // After the first code and the gain ramp, the error is below one 20-bit LSB (the gain makes the 16-bit step
    // 6 dB finer, and the code bits add at most one 16-bit step).
    EXPECT_LT(max_error_20_bits(master, out, 47 + 1536), 9.0);
    // A player without a decoder plays the quiet passage 12 dB louder: 6 dB of gain step, and the 6 dB of headroom
    // that the decoder output has.
    f64 plain = 0.0;
    for (usize i = 44100 * 2; i < r.samples.size(); ++i) {
        plain = std::max(plain, std::fabs(static_cast<f64>(r.samples[i])) / 32768.0);
    }
    EXPECT_NEAR(20.0 * std::log10(plain), -18.0, 0.1);
}

/// A loud master uses peak extension, and its peaks come back up to near 0 dBFS. A player without a decoder gets
/// soft-limited peaks.
TEST(HdcdEncoder, LoudMasterUsesPeakExtension) {
    // The first code ends on frame 47, so the master is silent until then.
    const auto master = sine_master(44100, {{0, -200.0}, {48, -0.5}});
    HdcdEncoder enc(44100, 2);
    const HdcdEncodeResult r = enc.encode(master);
    EXPECT_TRUE(r.peak_extend);
    EXPECT_FLOAT_EQ(r.max_gain_db, 0.0F);
    EXPECT_EQ(r.clipped, 0U);
    HdcdDecoder dec(44100, 2);
    std::vector<s32> out(r.samples.size());
    dec.process(r.samples, out);
    EXPECT_EQ(dec.report().peak_extend, HdcdPeakExtend::permanent);
    // On the steep top of the curve one 16-bit step is up to 3200 × 256 in 32 bits: about 200 LSBs of 20 bits.
    EXPECT_LT(max_error_20_bits(master, out, 48), 210.0);
    s32 peak = 0;
    for (const s16 s : r.samples) {
        peak = std::max(peak, std::abs(static_cast<s32>(s)));
    }
    EXPECT_LE(peak, 32768);
    EXPECT_GT(peak, 30000);
}

/// The gain follows a master that changes from loud to quiet and back, and the decoder output stays correct while
/// the gain moves.
TEST(HdcdEncoder, GainFollowsTheLevel) {
    const auto master = sine_master(44100 * 4, {{0, -8.0}, {44100, -40.0}, {44100 * 3, -8.0}});
    HdcdEncoder enc(44100, 2, HdcdEncoderOptions{true, true, 12, 250, true, 7});
    const HdcdEncodeResult r = enc.encode(master);
    EXPECT_EQ(r.clipped, 0U);
    HdcdDecoder dec(44100, 2);
    std::vector<s32> out(r.samples.size());
    dec.process(r.samples, out);
    EXPECT_FLOAT_EQ(dec.report().max_gain_db, -6.0F);
    EXPECT_LT(max_error_20_bits(master, out, 48), 20.0);
    EXPECT_EQ(dec.stats(0).gains[12] + dec.stats(0).gains[0] + dec.stats(0).gains[3] + dec.stats(0).gains[4] +
                  dec.stats(0).gains[1] + dec.stats(0).gains[2],
              r.codes);
}

/// Without codes options the master is plain 16-bit audio with codes of gain 0, and a decoder only removes 6 dB.
TEST(HdcdEncoder, NoGainNoPeakExtension) {
    const auto master = sine_master(44100, {{0, -20.0}});
    HdcdEncoder enc(44100, 2, HdcdEncoderOptions{false, false, 12, 500, false, 1});
    const HdcdEncodeResult r = enc.encode(master);
    EXPECT_FALSE(r.peak_extend);
    EXPECT_FLOAT_EQ(r.max_gain_db, 0.0F);
    EXPECT_EQ(r.codes, 2U);
    HdcdDecoder dec(44100, 2);
    std::vector<s32> out(r.samples.size());
    dec.process(r.samples, out);
    EXPECT_EQ(dec.report().packets, 4U);
    EXPECT_LT(max_error_20_bits(master, out, 0), 17.0);
}

/// Low bits that make a sync word by chance are changed, so that a decoder reads only the real codes.
TEST(HdcdEncoder, RemovesChanceSyncWords) {
    // Random low bits give about 2^-31 sync words for each sample. Make one on purpose: a master whose 16-bit
    // samples carry a sync word in their scrambled low bits, between two codes.
    HdcdBits bits(2, 4000);
    bits.put(0, 2000, 0x7E0FA006U, 32);
    bits.put(1, 2000, 0x7E0FA006U, 32);
    const auto marked = make_audio(bits, {0, 0});
    std::vector<f32> master(marked.size());
    for (usize i = 0; i < marked.size(); ++i) {
        master[i] = static_cast<f32>(marked[i]) / 65536.0F;  // The decoder output is 6 dB down: s × 2^15 / 2^31.
    }
    HdcdEncoder enc(44100, 2, HdcdEncoderOptions{true, false, 12, 250, false, 1});
    const HdcdEncodeResult r = enc.encode(master);
    EXPECT_EQ(r.sync_fixes, 2U);
    HdcdDecoder dec(44100, 2);
    std::vector<s32> out(r.samples.size());
    dec.process(r.samples, out);
    EXPECT_EQ(dec.stats(0).syncs, dec.stats(0).packets_b);
    EXPECT_EQ(dec.report().errors, 0U);
}

/// A mono master and a 48 kHz master give codes that the decoder reads.
TEST(HdcdEncoder, MonoAnd48k) {
    std::vector<f32> mono(48000);
    for (usize i = 0; i < mono.size(); ++i) {
        mono[i] = static_cast<f32>(0.01 * std::sin(static_cast<f64>(i) * 0.1));
    }
    HdcdEncoder enc(48000, 1);
    const HdcdEncodeResult r = enc.encode(mono);
    HdcdDecoder dec(48000, 1);
    std::vector<s32> out(r.samples.size());
    dec.process(r.samples, out);
    EXPECT_TRUE(dec.report().detected);
    EXPECT_EQ(dec.report().packets, r.codes);
    EXPECT_TRUE(enc.encode({}).samples.empty());
}

}  // namespace
}  // namespace dc::dsp
