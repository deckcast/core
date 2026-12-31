// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/media/encode_queue.hpp>

#include <deckcast/base/types.hpp>

#include <deckcast/base/file_bytes.hpp>
#include <deckcast/formats/wav.hpp>
#include <deckcast/media/decoder.hpp>
#include <deckcast/media/dvd_video.hpp>
#include <deckcast/media/video_reader.hpp>
#include <deckcast/media/video_writer.hpp>

#include <benchmark/benchmark.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <numbers>
#include <string>
#include <system_error>
#include <vector>

using dc::f32;
using dc::f64;
using dc::s16;
using dc::s64;
using dc::usize;

namespace {

/// Gives 10 s of stereo audio, as one track of a rip.
std::shared_ptr<const dc::formats::PcmAudio> make_track() {
    auto audio = std::make_shared<dc::formats::PcmAudio>();
    constexpr usize frames = 441000;
    audio->samples.reserve(frames * 2);
    for (usize f = 0; f < frames; ++f) {
        const f64 t = static_cast<f64>(f) / 44100.0;
        audio->samples.push_back(static_cast<f32>(0.4 * std::sin(2.0 * std::numbers::pi * 440.0 * t)));
        audio->samples.push_back(static_cast<f32>(0.3 * std::sin(2.0 * std::numbers::pi * 660.0 * t)));
    }
    return audio;
}

/// Measures an EncodeQueue that encodes 8 tracks of 10 s to FLAC. The argument is the thread count.
void BM_EncodeQueueFlac(benchmark::State& state) {
    const auto track = make_track();
    const auto dir = std::filesystem::temp_directory_path() / "dc_media_bench";
    std::filesystem::create_directories(dir);
    for (auto _ : state) {
        dc::media::EncodeQueue queue(static_cast<usize>(state.range(0)));
        for (int i = 0; i < 8; ++i) {
            dc::media::EncodeJob job;
            job.input = track;
            job.output = dir / ("track" + std::to_string(i) + ".flac");
            job.overwrite = true;
            queue.submit(std::move(job));
        }
        queue.wait_all();
    }
    state.SetBytesProcessed(static_cast<s64>(state.iterations()) * 8 *
                            static_cast<s64>(track->samples.size() * sizeof(s16)));
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}
BENCHMARK(BM_EncodeQueueFlac)->Arg(1)->Arg(4)->Unit(benchmark::kMillisecond)->UseRealTime();

}  // namespace

namespace {

/// Decodes a whole decoder in blocks of 4096 frames and gives the number of frames.
dc::s64 decode_all(dc::media::Decoder& decoder) {
    std::vector<f32> block(4096 * 2);
    dc::s64 frames = 0;
    for (;;) {
        auto got = decoder.read(block);
        if (!got || got.value() == 0) {
            return frames;
        }
        frames += static_cast<dc::s64>(got.value());
    }
}

/// Writes the 10 s test track as a 16-bit WAV file and gives its path.
std::filesystem::path write_track_wav() {
    const auto path = std::filesystem::temp_directory_path() / "dc_media_bench_memory.wav";
    (void)dc::formats::write_wav(path, *make_track(), dc::formats::SampleFormat::int16);
    return path;
}

/// Encodes 30 NTSC frames (1 s) of a moving picture with silence into a DVD program stream: the encode of a title
/// writes each frame through the same path.
void BM_DvdWriteFrames(benchmark::State& state) {
    const auto file = std::filesystem::temp_directory_path() / "dc_media_bench_dvd.mpg";
    std::vector<dc::media::RgbFrame> frames(2);
    for (usize i = 0; i < frames.size(); ++i) {
        frames[i].width = 720;
        frames[i].height = 480;
        frames[i].pixels.resize(720 * 480 * 3);
        for (usize p = 0; p < frames[i].pixels.size(); ++p) {
            frames[i].pixels[p] = static_cast<dc::u8>((p / 3 + i * 97) % 251);
        }
    }
    const std::vector<f32> silence(1602 * 2, 0.0f);
    for (auto _ : state) {
        auto writer = dc::media::DvdStreamWriter::create(file, {});
        if (!writer.ok()) {
            state.SkipWithError(writer.error().message.c_str());
            return;
        }
        for (int i = 0; i < 30; ++i) {
            (void)writer.value()->write_frame(frames[static_cast<usize>(i) % frames.size()]);
            (void)writer.value()->write_audio(silence);
        }
        (void)writer.value()->finish();
    }
    std::error_code ec;
    std::filesystem::remove(file, ec);
    state.SetItemsProcessed(state.iterations() * 30);
}
BENCHMARK(BM_DvdWriteFrames)->Unit(benchmark::kMillisecond);

/// Writes 2 s of moving noise bars as a looping test video for the decode, and gives its path.
std::filesystem::path write_video() {
    const auto file = std::filesystem::temp_directory_path() / "dc_media_bench_video.mpg";
    auto writer = dc::media::DvdStreamWriter::create(file, {});
    const std::vector<f32> silence(1602 * 2, 0.0f);
    for (usize i = 0; writer.ok() && i < 60; ++i) {
        dc::media::RgbFrame frame{720, 480, std::vector<dc::u8>(720 * 480 * 3)};
        for (usize p = 0; p < frame.pixels.size(); ++p) {
            frame.pixels[p] = static_cast<dc::u8>((p / 9 + i * 5) % 251);
        }
        (void)writer.value()->write_frame(frame);
        (void)writer.value()->write_audio(silence);
    }
    if (writer.ok()) {
        (void)writer.value()->finish();
    }
    return file;
}

/// Decodes the frames of a 720 x 480 MPEG-2 video for playback, with one thread.
void BM_VideoRead(benchmark::State& state) {
    dc::media::VideoReaderOptions options;
    options.looping = true;
    options.threads = 1;
    auto reader = dc::media::VideoReader::open(write_video(), options);
    if (!reader.ok()) {
        state.SkipWithError(reader.error().message.c_str());
        return;
    }
    for (auto _ : state) {
        auto frame = reader.value()->read();
        benchmark::DoNotOptimize(frame);
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_VideoRead)->Unit(benchmark::kMicrosecond);

/// Measures the write of PAL pictures. The argument is the VideoFileKind.
void BM_VideoWrite(benchmark::State& state) {
    const auto file = std::filesystem::temp_directory_path() / "dc_media_bench_write.video";
    dc::media::VideoWriterOptions options;
    options.kind = static_cast<dc::media::VideoFileKind>(state.range(0));
    options.width = 922;
    auto writer = dc::media::VideoWriter::create(file, options);
    if (!writer.ok()) {
        state.SkipWithError(writer.error().message.c_str());
        return;
    }
    dc::media::VideoPicture picture;
    picture.resize(922, 576);
    for (usize i = 0; i < picture.y.size(); ++i) {
        picture.y[i] = static_cast<dc::u16>(300 + (i * 7919) % 64 + i % 922 / 4);  // A ramp with some noise.
    }
    std::fill(picture.cb.begin(), picture.cb.end(), dc::u16{500});
    std::fill(picture.cr.begin(), picture.cr.end(), dc::u16{530});
    for (auto _ : state) {
        benchmark::DoNotOptimize(writer.value()->write_picture(picture).ok());
    }
    state.SetItemsProcessed(state.iterations());
    writer.value().reset();
    std::error_code error;
    std::filesystem::remove(file, error);
}
BENCHMARK(BM_VideoWrite)->Arg(0)->Arg(1)->Unit(benchmark::kMillisecond)->UseRealTime();

/// Converts a video frame to RGBA at the height of the argument: 480 changes only the colours, 360 is a video in a
/// window and 1080 fills an HD screen.
void BM_VideoScale(benchmark::State& state) {
    auto reader = dc::media::VideoReader::open(write_video());
    if (!reader.ok()) {
        state.SkipWithError(reader.error().message.c_str());
        return;
    }
    const auto frame = reader.value()->read();
    const auto height = static_cast<dc::u32>(state.range(0));
    const dc::u32 width = height * 3 / 2;
    std::vector<dc::u8> pixels(static_cast<usize>(width) * height * 4);
    dc::media::VideoScaler scaler;
    for (auto _ : state) {
        (void)scaler.scale(frame.value(), {pixels, static_cast<usize>(width) * 4, width, height});
        benchmark::DoNotOptimize(pixels.data());
        benchmark::ClobberMemory();
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_VideoScale)->Arg(360)->Arg(480)->Arg(1080)->Unit(benchmark::kMicrosecond);

/// Lays a 640 x 480 page with see-through, half see-through and covered parts over a 720 x 480 frame: the encode of a
/// moving menu does this for each frame.
void BM_LayOverlay(benchmark::State& state) {
    dc::media::RgbaFrame overlay{640, 480, std::vector<dc::u8>(640 * 480 * 4)};
    for (usize p = 0; p < overlay.pixels.size(); p += 4) {
        overlay.pixels[p] = static_cast<dc::u8>(p % 251);
        overlay.pixels[p + 3] = static_cast<dc::u8>((p / 4) % 3 * 127);
    }
    dc::media::RgbFrame frame{720, 480, std::vector<dc::u8>(720 * 480 * 3, 90)};
    for (auto _ : state) {
        dc::media::lay_over(frame, overlay);
        benchmark::DoNotOptimize(frame.pixels.data());
        benchmark::ClobberMemory();
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_LayOverlay)->Unit(benchmark::kMicrosecond);

/// Reads 2 s of a DVD stream as 12 small frames in a second for the menu editor (24 frames of 320 x 240).
void BM_ReadVideoFrames(benchmark::State& state) {
    const auto file = std::filesystem::temp_directory_path() / "dc_media_bench_frames.mpg";
    {
        auto writer = dc::media::DvdStreamWriter::create(file, {});
        if (!writer.ok()) {
            state.SkipWithError(writer.error().message.c_str());
            return;
        }
        dc::media::RgbFrame frame{720, 480, std::vector<dc::u8>(720 * 480 * 3)};
        const std::vector<f32> silence(1602 * 2, 0.0f);
        for (int i = 0; i < 60; ++i) {
            for (usize p = 0; p < frame.pixels.size(); ++p) {
                frame.pixels[p] = static_cast<dc::u8>((p / 3 + static_cast<usize>(i) * 7) % 251);
            }
            (void)writer.value()->write_frame(frame);
            (void)writer.value()->write_audio(silence);
        }
        (void)writer.value()->finish();
    }
    for (auto _ : state) {
        auto frames = dc::media::read_video_frames(file);
        benchmark::DoNotOptimize(frames);
    }
    std::error_code ec;
    std::filesystem::remove(file, ec);
    state.SetItemsProcessed(state.iterations() * 24);
}
BENCHMARK(BM_ReadVideoFrames)->Unit(benchmark::kMillisecond);

}  // namespace

/// Opens and decodes 10 s of WAV from a file. The reference for BM_DecodeMemory.
void BM_DecodeFile(benchmark::State& state) {
    const auto path = write_track_wav();
    for (auto _ : state) {
        auto decoder = dc::media::Decoder::open(path);
        benchmark::DoNotOptimize(decode_all(*decoder.value()));
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
}
BENCHMARK(BM_DecodeFile)->Unit(benchmark::kMillisecond);

/// Decodes 4 million samples of a FLAC file with one channel, as a raw capture has. The argument is the number of
/// threads.
void BM_DecodeFlac(benchmark::State& state) {
    const auto path = std::filesystem::temp_directory_path() / "dc_media_bench_capture.flac";
    dc::formats::PcmAudio audio;
    audio.sample_rate = 40000;
    audio.channels = 1;
    dc::u32 noise = 1;
    for (usize i = 0; i < 4'000'000; ++i) {
        noise = noise * 1664525U + 1013904223U;
        const auto dither = static_cast<f32>(noise >> 16U) / 65536.0F - 0.5F;
        audio.samples.push_back(0.5F * std::sin(1.3F * static_cast<f32>(i % 10'000)) + 0.01F * dither);
    }
    dc::media::EncoderOptions options;
    options.codec = dc::media::Codec::flac;
    if (!dc::media::encode_file(path, audio, options).ok()) {
        state.SkipWithError("Cannot write the file");
        return;
    }
    dc::media::DecoderOptions threads;
    threads.threads = static_cast<usize>(state.range(0));
    for (auto _ : state) {
        auto decoder = dc::media::Decoder::open(path, threads);
        benchmark::DoNotOptimize(decode_all(*decoder.value()));
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
    state.SetItemsProcessed(state.iterations() * static_cast<dc::s64>(audio.samples.size()));
}
BENCHMARK(BM_DecodeFlac)->Arg(1)->Arg(4)->Unit(benchmark::kMillisecond)->UseRealTime();

/// Opens and decodes 10 s of WAV from bytes in memory, as a deck does for a track from a removable
/// drive. It must not be slower than BM_DecodeFile.
void BM_DecodeMemory(benchmark::State& state) {
    const auto path = write_track_wav();
    const auto bytes = dc::read_file_bytes(path).value();
    for (auto _ : state) {
        auto decoder = dc::media::Decoder::open_memory(bytes, "track.wav");
        benchmark::DoNotOptimize(decode_all(*decoder.value()));
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
}
BENCHMARK(BM_DecodeMemory)->Unit(benchmark::kMillisecond);
