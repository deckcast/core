// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/formats/akai_sample.hpp>
#include <deckcast/formats/cdg.hpp>
#include <deckcast/formats/cdi_image.hpp>
#include <deckcast/formats/cmi_voice.hpp>
#include <deckcast/formats/dsd.hpp>
#include <deckcast/formats/emu_bank.hpp>
#include <deckcast/formats/ensoniq_instrument.hpp>
#include <deckcast/formats/mpeg_audio.hpp>
#include <deckcast/formats/os9_module.hpp>
#include <deckcast/formats/pcm.hpp>
#include <deckcast/formats/sp12.hpp>
#include <deckcast/formats/synth_sysex.hpp>
#include <deckcast/formats/sysex.hpp>
#include <deckcast/formats/wav.hpp>

#include <benchmark/benchmark.h>

#include "../tests/akai_sample_writer.hpp"
#include "../tests/emu_bank_writer.hpp"
#include "../tests/ensoniq_instrument_writer.hpp"
#include "../tests/sp12_writer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <span>
#include <system_error>
#include <vector>

using dc::f32;
using dc::f64;
using dc::s64;
using dc::usize;

namespace {

/// Makes ten seconds of stereo audio at 44.1 kHz.
dc::formats::PcmAudio make_audio() {
    dc::formats::PcmAudio audio;
    audio.sample_rate = 44100;
    audio.channels = 2;
    audio.samples.resize(441000 * 2);
    for (usize i = 0; i < audio.samples.size(); ++i) {
        audio.samples[i] = 0.5F * static_cast<f32>(std::sin(static_cast<f64>(i) * 0.013));
    }
    return audio;
}

/// Measures the conversion of float samples to 24-bit integers and back.
void BM_FloatIntRoundTrip(benchmark::State& state) {
    const auto audio = make_audio();
    std::vector<f32> out(audio.samples.size());
    for (auto _ : state) {
        for (usize i = 0; i < audio.samples.size(); ++i) {
            out[i] = dc::formats::int_to_float(dc::formats::float_to_int(audio.samples[i], 24), 24);
        }
        benchmark::ClobberMemory();
    }
    state.SetItemsProcessed(state.iterations() * static_cast<s64>(audio.samples.size()));
}
BENCHMARK(BM_FloatIntRoundTrip);

/// Measures the encoding of ten seconds of audio to WAV. The argument is the bits per sample.
void BM_EncodeWav(benchmark::State& state) {
    const auto audio = make_audio();
    const auto format = state.range(0) == 16 ? dc::formats::SampleFormat::int16 : dc::formats::SampleFormat::int24;
    s64 bytes = 0;
    for (auto _ : state) {
        auto encoded = dc::formats::encode_wav(audio, format);
        bytes = static_cast<s64>(encoded.value().size());
        benchmark::DoNotOptimize(encoded);
    }
    state.SetBytesProcessed(state.iterations() * bytes);
}
BENCHMARK(BM_EncodeWav)->Arg(16)->Arg(24);

/// Measures the decoding of ten seconds of WAV audio. The argument is the bits per sample.
void BM_DecodeWav(benchmark::State& state) {
    const auto format = state.range(0) == 16 ? dc::formats::SampleFormat::int16 : dc::formats::SampleFormat::int24;
    const auto encoded = dc::formats::encode_wav(make_audio(), format).value();
    for (auto _ : state) {
        auto decoded = dc::formats::decode_wav(encoded);
        benchmark::DoNotOptimize(decoded);
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(encoded.size()));
}
BENCHMARK(BM_DecodeWav)->Arg(16)->Arg(24);

/// Decodes a stereo E4 sample of 10 seconds at 44.1 kHz to float PCM, as a WAV export does.
void BM_DecodeEmuSample(benchmark::State& state) {
    dc::formats::test::TestSample sample{
        "Pad", std::vector<dc::s16>(441000, 1000), std::vector<dc::s16>(441000, -1000), 44100, false, 0, 0};
    const auto bank = dc::formats::test::build_emu_bank({}, {sample});
    const auto item = dc::formats::read_emu_bank(bank).value().items.front();
    for (auto _ : state) {
        auto audio = dc::formats::decode_emu_sample(bank, item);
        benchmark::DoNotOptimize(audio.value().samples.data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<int64_t>(item.size));
}
BENCHMARK(BM_DecodeEmuSample);

/// Decodes a stereo Emulator X sample file (.ebl) of 10 seconds at 44.1 kHz to float PCM, as a WAV export does.
void BM_DecodeEmulatorXSample(benchmark::State& state) {
    dc::formats::test::TestSample sample{
        "Pad", std::vector<dc::s16>(441000, 1000), std::vector<dc::s16>(441000, -1000), 44100, true, 0, 440999};
    const auto file = dc::formats::test::build_emux_sample(1, sample);
    const auto item = dc::formats::read_emu_bank(file).value().items.front();
    for (auto _ : state) {
        auto audio = dc::formats::decode_emu_sample(file, item);
        benchmark::DoNotOptimize(audio.value().samples.data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<int64_t>(item.size));
}
BENCHMARK(BM_DecodeEmulatorXSample);
/// Reads the presets of a SysEx bank of 1000 E-mu preset dumps (128 parameters each), as a preset list does.
void BM_ReadEmuPresets(benchmark::State& state) {
    dc::formats::EmuPreset preset;
    preset.product = 0x04;
    preset.params.assign(128, 0x41);
    std::vector<dc::u8> bank;
    for (dc::u32 i = 0; i < 1000; ++i) {
        const auto m = dc::formats::write_emu_preset(preset, i, 0);
        bank.insert(bank.end(), m.begin(), m.end());
    }
    for (auto _ : state) {
        auto presets = dc::formats::read_emu_presets(bank);
        benchmark::DoNotOptimize(presets.value().data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<int64_t>(bank.size()));
}
BENCHMARK(BM_ReadEmuPresets);

/// Makes ten seconds of stereo DSD64.
dc::formats::DsdAudio make_dsd() {
    dc::formats::DsdAudio audio;
    audio.samples = static_cast<dc::u64>(dc::formats::kDsd64Rate) * 10;
    for (int c = 0; c < 2; ++c) {
        std::vector<dc::u8> bytes(static_cast<usize>(audio.samples / 8));
        for (usize i = 0; i < bytes.size(); ++i) {
            bytes[i] = static_cast<dc::u8>((i * 0x9DU + static_cast<unsigned>(c)) ^ 0x69U);
        }
        audio.channels.push_back(std::move(bytes));
    }
    return audio;
}

/// Measures the encoding of ten seconds of stereo DSD64. The argument is 0 for DSF and 1 for DSDIFF.
void BM_EncodeDsd(benchmark::State& state) {
    const auto audio = make_dsd();
    s64 bytes = 0;
    for (auto _ : state) {
        auto encoded = state.range(0) == 0 ? dc::formats::encode_dsf(audio) : dc::formats::encode_dsdiff(audio);
        bytes = static_cast<s64>(encoded.value().size());
        benchmark::DoNotOptimize(encoded);
    }
    state.SetBytesProcessed(state.iterations() * bytes);
}
BENCHMARK(BM_EncodeDsd)->Arg(0)->Arg(1);

/// Measures the decoding of ten seconds of stereo DSD64. The argument is 0 for DSF and 1 for DSDIFF.
void BM_DecodeDsd(benchmark::State& state) {
    const auto audio = make_dsd();
    const auto encoded =
        (state.range(0) == 0 ? dc::formats::encode_dsf(audio) : dc::formats::encode_dsdiff(audio)).value();
    for (auto _ : state) {
        auto decoded = state.range(0) == 0 ? dc::formats::decode_dsf(encoded) : dc::formats::decode_dsdiff(encoded);
        benchmark::DoNotOptimize(decoded);
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(encoded.size()));
}
BENCHMARK(BM_DecodeDsd)->Arg(0)->Arg(1);

/// Measures the streaming writer on ten seconds of stereo DSD64 in SACD frames (4704 bytes of each channel). The
/// argument is 0 for DSF and 1 for DSDIFF.
void BM_DsdFileWriter(benchmark::State& state) {
    const auto audio = make_dsd();
    const auto file = std::filesystem::temp_directory_path() / "dc_bench_writer.dsd";
    dc::formats::DsdFileFormat format;
    format.kind = state.range(0) == 0 ? dc::formats::DsdFileKind::dsf : dc::formats::DsdFileKind::dsdiff;
    constexpr usize frame = 4704;
    for (auto _ : state) {
        auto w = dc::formats::DsdFileWriter::create(file, format);
        for (usize at = 0; at < audio.channels[0].size(); at += frame) {
            const usize n = std::min(frame, audio.channels[0].size() - at);
            const std::array<std::span<const dc::u8>, 2> parts{
                std::span<const dc::u8>(audio.channels[0]).subspan(at, n),
                std::span<const dc::u8>(audio.channels[1]).subspan(at, n)};
            benchmark::DoNotOptimize(w.value().write(parts));
        }
        benchmark::DoNotOptimize(w.value().finish());
    }
    std::error_code ec;
    std::filesystem::remove(file, ec);
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(audio.channels[0].size() * 2));
}
BENCHMARK(BM_DsdFileWriter)->Arg(0)->Arg(1)->Unit(benchmark::kMillisecond);

/// Gives a 384 x 280 test picture with gradients.
std::vector<dc::u8> cdi_picture() {
    std::vector<dc::u8> rgb(384 * 280 * 3);
    for (usize y = 0; y < 280; ++y) {
        for (usize x = 0; x < 384; ++x) {
            rgb[(y * 384 + x) * 3] = static_cast<dc::u8>(x * 255 / 383);
            rgb[(y * 384 + x) * 3 + 1] = static_cast<dc::u8>(y * 255 / 279);
            rgb[(y * 384 + x) * 3 + 2] = static_cast<dc::u8>((x + y) / 3);
        }
    }
    return rgb;
}

/// Encodes a full-screen DYUV picture.
void BM_CdiDyuvEncode(benchmark::State& state) {
    const auto rgb = cdi_picture();
    for (auto _ : state) {
        auto img = dc::formats::encode_dyuv(rgb, 384, 280);
        benchmark::DoNotOptimize(img.ok());
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_CdiDyuvEncode)->Unit(benchmark::kMillisecond);

/// Decodes a full-screen DYUV picture, as the preview does.
void BM_CdiDyuvDecode(benchmark::State& state) {
    const auto img = dc::formats::encode_dyuv(cdi_picture(), 384, 280).value();
    for (auto _ : state) {
        auto rgb = dc::formats::decode_dyuv(img);
        benchmark::DoNotOptimize(rgb.data());
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_CdiDyuvDecode)->Unit(benchmark::kMillisecond);

/// Makes a 128-colour table, maps a full-screen picture to it and codes it as RL7.
void BM_CdiPaletteRl7(benchmark::State& state) {
    const auto rgb = cdi_picture();
    for (auto _ : state) {
        const auto pal = dc::formats::make_palette(rgb, 128);
        const auto idx = dc::formats::map_to_palette(rgb, pal);
        auto rl = dc::formats::encode_clut(idx, 384, 280, dc::formats::CdiClutCoding::rl7);
        benchmark::DoNotOptimize(rl.ok());
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_CdiPaletteRl7)->Unit(benchmark::kMillisecond);

/// Measures the CRC check of a 256 KiB OS-9 module (the size of a large CD-i program).
void BM_Os9Crc(benchmark::State& state) {
    std::vector<dc::u8> data(256 * 1024);
    for (usize i = 0; i < data.size(); ++i) {
        data[i] = static_cast<dc::u8>(i * 7);
    }
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::formats::os9_crc(data));
    }
    state.SetBytesProcessed(static_cast<s64>(state.iterations()) * static_cast<s64>(data.size()));
}
BENCHMARK(BM_Os9Crc);

/// Measures the scan of the first 64 KiB of a CBR MP3 file without an encoder tag: the worst case of
/// scan_mpeg_audio(), which then reads each frame header. A data disc check scans each MP3 file once.
void BM_ScanMpegAudio(benchmark::State& state) {
    constexpr dc::u32 kHeader = 0xFFFB9040U;  // MPEG-1 Layer III, 128 kbit/s, 44.1 kHz, joint stereo.
    const auto header = dc::formats::parse_mpeg_frame_header(kHeader);
    std::vector<dc::u8> data;
    while (data.size() + header->frame_bytes <= dc::formats::kMpegScanBytes) {
        const usize at = data.size();
        data.resize(at + header->frame_bytes, 0x55);
        data[at] = 0xFF;
        data[at + 1] = 0xFB;
        data[at + 2] = 0x90;
        data[at + 3] = 0x40;
    }
    for (auto _ : state) {
        auto info = dc::formats::scan_mpeg_audio(data);
        benchmark::DoNotOptimize(info);
    }
    state.SetBytesProcessed(static_cast<s64>(state.iterations()) * static_cast<s64>(data.size()));
}
BENCHMARK(BM_ScanMpegAudio);

}  // namespace

/// Decodes a 16-bit Sample Dump Standard dump of one second at 44.1 kHz (about 740 packets): the packets, their
/// checksums and the words.
void BM_SdsDecode(benchmark::State& state) {
    dc::formats::PcmAudio audio;
    audio.channels = 1;
    audio.sample_rate = 44100;
    for (int i = 0; i < 44100; ++i) {
        audio.samples.push_back(static_cast<float>(std::sin(i * 0.01)));
    }
    const auto dump = dc::formats::write_sds_sample(audio, 16, 0).value();
    for (auto _ : state) {
        auto samples = dc::formats::read_sds_samples(dump);
        benchmark::DoNotOptimize(samples.value().data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(dump.size()));
}
BENCHMARK(BM_SdsDecode);

/// Opens an SP-12 disk whose one sound fills 60000 samples of bank 1 and decodes the sound: the sector order, the
/// table and the 12-bit unpacking.
void BM_Sp12OpenDecode(benchmark::State& state) {
    std::vector<dc::u8> stream((683 - 19) * 256, 0x5A);
    constexpr dc::u32 kLength = 60000;
    /// Writes a 16-bit little-endian value.
    const auto put16 = [&stream](dc::usize at, dc::u32 v) {
        stream[at] = static_cast<dc::u8>(v);
        stream[at + 1] = static_cast<dc::u8>(v >> 8U);
    };
    for (dc::usize k = 0; k < 8; ++k) {
        put16(0x161 + k * 4, 0);
        put16(0x163 + k * 4, k == 0 ? kLength : 0);
        stream[0x27F + k * 10 + 1] = 0x87;
        stream[0x27F + k * 10 + 8] = 0xFD;
        stream[0x27F + k * 10 + 9] = 0xFF;
    }
    put16(0x18B, kLength);
    const auto image = dc::formats::make_sp12_image(stream);
    for (auto _ : state) {
        auto disk = dc::formats::open_sp12_disk(image);
        if (!disk.ok()) {
            state.SkipWithError(disk.error().message.c_str());
            break;
        }
        benchmark::DoNotOptimize(disk.value().decode(0).value().samples.data());
    }
    state.SetItemsProcessed(state.iterations() * static_cast<dc::s64>(kLength));
}
BENCHMARK(BM_Sp12OpenDecode);

/// Opens an Ensoniq instrument with one wavesample of 60000 samples and decodes it: the object walk and the 16-bit
/// conversion.
void BM_EnsoniqInstrumentOpenDecode(benchmark::State& state) {
    constexpr dc::usize kLength = 60000;
    dc::formats::TestWavesample wave{"BENCH", std::vector<dc::s16>(kLength, 1234), 0, kLength - 1, 0, 0, 0x1400};
    const auto data = dc::formats::make_ensoniq_instrument("BENCH", {wave});
    for (auto _ : state) {
        auto inst = dc::formats::open_ensoniq_instrument(data);
        if (!inst.ok()) {
            state.SkipWithError(inst.error().message.c_str());
            break;
        }
        benchmark::DoNotOptimize(inst.value().decode(0).value().samples.data());
    }
    state.SetItemsProcessed(state.iterations() * static_cast<dc::s64>(kLength));
}
BENCHMARK(BM_EnsoniqInstrumentOpenDecode);

/// Opens an Akai S900 sample of 60000 samples and decodes it: the 12-bit unpacking.
void BM_AkaiS900OpenDecode(benchmark::State& state) {
    constexpr dc::usize kLength = 60000;
    std::vector<dc::s32> values(kLength);
    for (dc::usize i = 0; i < kLength; ++i) {
        values[i] = static_cast<dc::s32>(i % 4096) - 2048;
    }
    const auto data = dc::formats::test::make_s900_sample("BENCH", values, 40000, 'O', kLength, 0);
    for (auto _ : state) {
        auto sample = dc::formats::open_akai_sample(data, dc::formats::AkaiSampleFamily::s900);
        if (!sample.ok()) {
            state.SkipWithError(sample.error().message.c_str());
            break;
        }
        benchmark::DoNotOptimize(sample.value().decode(0).value().samples.data());
    }
    state.SetItemsProcessed(state.iterations() * static_cast<dc::s64>(kLength));
}
BENCHMARK(BM_AkaiS900OpenDecode);

/// Opens an Akai S1000 sample of 60000 samples and decodes it: the 16-bit conversion.
void BM_AkaiS1000OpenDecode(benchmark::State& state) {
    constexpr dc::usize kLength = 60000;
    const auto data =
        dc::formats::test::make_s1000_sample("BENCH", std::vector<dc::s16>(kLength, 1234), 44100, 60, 0, 0);
    for (auto _ : state) {
        auto sample = dc::formats::open_akai_sample(data, dc::formats::AkaiSampleFamily::s1000);
        if (!sample.ok()) {
            state.SkipWithError(sample.error().message.c_str());
            break;
        }
        benchmark::DoNotOptimize(sample.value().decode(0).value().samples.data());
    }
    state.SetItemsProcessed(state.iterations() * static_cast<dc::s64>(kLength));
}
BENCHMARK(BM_AkaiS1000OpenDecode);

/// Gives a mono sine sound with a loop over its second half.
/// @param frames The samples.
/// @param rate The sample rate in Hz.
dc::formats::EnsoniqSound sampler_sound(usize frames, dc::u32 rate) {
    dc::formats::EnsoniqSound sound;
    sound.audio.sample_rate = rate;
    sound.audio.channels = 1;
    sound.audio.samples.resize(frames);
    for (usize i = 0; i < frames; ++i) {
        sound.audio.samples[i] = 0.5F * static_cast<f32>(std::sin(static_cast<f64>(i) * 0.013));
    }
    sound.sample.name = "BENCH";
    sound.sample.info.loop = true;
    sound.sample.info.loop_start = frames / 2;
    sound.sample.info.loop_end = frames - 1;
    return sound;
}

/// Makes sampler files in a loop and counts the samples.
/// @param frames The samples of one file.
/// @param encode Gives the result of one encoder.
template <class Encode>
void run_sampler_encoder(benchmark::State& state, usize frames, const Encode& encode) {
    for (auto _ : state) {
        auto file = encode();
        if (!file.ok()) {
            state.SkipWithError(file.error().message.c_str());
            break;
        }
        benchmark::DoNotOptimize(file.value().data());
    }
    state.SetItemsProcessed(state.iterations() * static_cast<s64>(frames));
}

/// Encodes a sound of 60000 samples as an Akai S900 (0), S1000 (1) or S3000 (2) sample file.
void BM_AkaiSampleEncode(benchmark::State& state) {
    using Family = dc::formats::AkaiSampleFamily;
    const auto family = std::array{Family::s900, Family::s1000, Family::s3000}[static_cast<usize>(state.range(0))];
    const auto sound = sampler_sound(60000, 40000);
    run_sampler_encoder(state, 60000,
                        [&] { return dc::formats::encode_akai_sample(sound.audio, sound.sample, family); });
}
BENCHMARK(BM_AkaiSampleEncode)->DenseRange(0, 2);

/// Encodes an Ensoniq instrument with 8 sounds of 60000 samples.
void BM_EnsoniqInstrumentEncode(benchmark::State& state) {
    const std::vector<dc::formats::EnsoniqSound> sounds(8, sampler_sound(60000, 31250));
    run_sampler_encoder(state, 8 * 60000, [&] { return dc::formats::encode_ensoniq_instrument("BENCH", sounds); });
}
BENCHMARK(BM_EnsoniqInstrumentEncode);

/// Encodes a full Fairlight CMI voice (16384 samples).
void BM_CmiVoiceEncode(benchmark::State& state) {
    const auto sound = sampler_sound(dc::formats::kCmiVoiceSamples, dc::formats::kCmiSampleRate);
    run_sampler_encoder(state, dc::formats::kCmiVoiceSamples,
                        [&] { return dc::formats::encode_cmi_voice(sound.audio, sound.sample.info); });
}
BENCHMARK(BM_CmiVoiceEncode);

/// Opens a Fairlight CMI voice and decodes it.
void BM_CmiVoiceOpenDecode(benchmark::State& state) {
    const auto sound = sampler_sound(dc::formats::kCmiVoiceSamples, dc::formats::kCmiSampleRate);
    const auto file = dc::formats::encode_cmi_voice(sound.audio, sound.sample.info).value();
    for (auto _ : state) {
        auto voice = dc::formats::open_cmi_voice(file);
        if (!voice.ok()) {
            state.SkipWithError(voice.error().message.c_str());
            break;
        }
        benchmark::DoNotOptimize(voice.value().decode(0).value().samples.data());
    }
    state.SetItemsProcessed(state.iterations() * static_cast<s64>(dc::formats::kCmiVoiceSamples));
}
BENCHMARK(BM_CmiVoiceOpenDecode);

/// Checks the parity of the packs of one minute of CD+G (18000 packs), as a rip and a reader of .cdg files do.
void BM_CdgParityMinute(benchmark::State& state) {
    constexpr dc::usize kPacks = 18000;
    std::vector<dc::u8> packs(kPacks * dc::formats::cdg_pack_bytes, 0);
    const auto pack_at = [&packs](dc::usize p) {
        return std::span(packs).subspan(p * dc::formats::cdg_pack_bytes, dc::formats::cdg_pack_bytes);
    };
    for (dc::usize p = 0; p < kPacks; ++p) {
        auto pack = pack_at(p);
        pack[0] = dc::formats::cdg_command;
        pack[4] = static_cast<dc::u8>(p & 0x3FU);
        dc::formats::cdg_add_parity(pack);
    }
    for (auto _ : state) {
        dc::usize good = 0;
        for (dc::usize p = 0; p < kPacks; ++p) {
            good += dc::formats::cdg_parity_ok(pack_at(p)) ? 1U : 0U;
        }
        benchmark::DoNotOptimize(good);
    }
    state.SetItemsProcessed(state.iterations() * static_cast<dc::s64>(kPacks));
}
BENCHMARK(BM_CdgParityMinute)->Unit(benchmark::kMillisecond);
