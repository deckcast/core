// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// dc_stems_separate: divides a WAV file (44.1 kHz, mono or stereo) into stem WAV files.
//   dc_stems_separate [--fast] [--download] [--demucs <file>]... [--mdx <file>] [--only <stem>]... <in.wav>
//   <out-folder>
// --download gets the default models (htdemucs and UVR-MDX-NET-Inst_HQ_3) from the DeckCast
// release into the user data folder first, when they are not there.
// The stems are written as <out-folder>/<stem>.wav in 32-bit float.

#include <deckcast/base/types.hpp>
#include <deckcast/formats/wav.hpp>
#include <deckcast/stems/models.hpp>
#include <deckcast/stems/stems.hpp>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

using dc::f64;

namespace {

/// Writes the usage text to stderr and gives the exit code for a usage error.
int usage() {
    std::fputs(
        "usage: dc_stems_separate [--fast] [--demucs <file>]... [--mdx <file>] [--only <stem>]... <in.wav> "
        "<out-folder>\n"
        "  --demucs <file>  a Demucs ONNX file from tools/stems/export_demucs_onnx.py (one for each file of a bag)\n"
        "  --mdx <file>     an MDX-Net ONNX file with a known name, such as UVR-MDX-NET-Inst_HQ_3.onnx\n"
        "  --fast           try MDX-Net first (default: Demucs first)\n"
        "  --only <stem>    keep only this stem, for example vocals (can repeat)\n",
        stderr);
    return 2;
}

}  // namespace

/// Reads the arguments, separates the file and writes the stems.
int main(int argc, char** argv) {
    dc::stems::ModelFiles files;
    auto quality = dc::stems::Quality::best;
    std::vector<dc::stems::Stem> only;
    std::vector<std::string> rest;
    bool download = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--fast") {
            quality = dc::stems::Quality::fast;
        } else if (arg == "--download") {
            download = true;
        } else if ((arg == "--demucs" || arg == "--mdx" || arg == "--only") && i + 1 < argc) {
            const std::string value = argv[++i];
            if (arg == "--demucs") {
                files.demucs.emplace_back(value);
            } else if (arg == "--mdx") {
                files.mdx = value;
            } else {
                const auto stem = dc::stems::parse_stem(value);
                if (!stem) {
                    std::fprintf(stderr, "dc_stems_separate: unknown stem %s\n", value.c_str());
                    return 2;
                }
                only.push_back(*stem);
            }
        } else if (!arg.empty() && arg[0] == '-') {
            return usage();
        } else {
            rest.emplace_back(arg);
        }
    }
    if (rest.size() != 2) {
        return usage();
    }
    auto audio = dc::formats::read_wav(rest[0]);
    if (!audio) {
        std::fprintf(stderr, "dc_stems_separate: %s\n", audio.error().message.c_str());
        return 1;
    }
    if (download) {
        std::fprintf(stderr, "models: %s\n", dc::stems::default_model_folder().string().c_str());
        auto downloaded = dc::stems::ensure_default_models({}, dc::stems::http_fetch());
        if (!downloaded) {
            std::fprintf(stderr, "dc_stems_separate: %s\n", downloaded.error().message.c_str());
            return 1;
        }
        if (files.demucs.empty()) {
            files.demucs = downloaded.value().demucs;
        }
        if (files.mdx.empty()) {
            files.mdx = downloaded.value().mdx;
            files.mdx_options = downloaded.value().mdx_options;
        }
    }
    auto separator = dc::stems::open_separator(files, quality);
    if (!separator) {
        std::fprintf(stderr, "dc_stems_separate: %s\n", separator.error().message.c_str());
        return 1;
    }
    const auto& info = separator.value()->info();
    std::fprintf(stderr, "model: %s\n", info.name.c_str());
    const auto start = std::chrono::steady_clock::now();
    auto set = separator.value()->separate(audio.value().samples, audio.value().channels, audio.value().sample_rate,
                                           only, [](f64 fraction) {
                                               std::fprintf(stderr, "\r%5.1f %%", fraction * 100.0);
                                               return true;
                                           });
    std::fputc('\n', stderr);
    if (!set) {
        std::fprintf(stderr, "dc_stems_separate: %s\n", set.error().message.c_str());
        return 1;
    }
    const std::chrono::duration<f64> took = std::chrono::steady_clock::now() - start;
    std::fprintf(stderr, "%.1f s of audio in %.1f s\n",
                 static_cast<f64>(set.value().frames) / dc::stems::model_sample_rate, took.count());
    std::error_code ec;
    std::filesystem::create_directories(rest[1], ec);
    for (const auto& stem : set.value().stems) {
        dc::formats::PcmAudio out;
        out.sample_rate = set.value().sample_rate;
        out.channels = set.value().channels;
        out.samples = stem.samples;
        const auto path = std::filesystem::path(rest[1]) / (std::string(dc::stems::to_string(stem.stem)) + ".wav");
        auto written = dc::formats::write_wav(path, out, dc::formats::SampleFormat::float32);
        if (!written) {
            std::fprintf(stderr, "dc_stems_separate: %s\n", written.error().message.c_str());
            return 1;
        }
        std::printf("%s\n", path.string().c_str());
    }
    return 0;
}
