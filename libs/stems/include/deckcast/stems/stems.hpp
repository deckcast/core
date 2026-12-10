// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// AI stem separation: divides a stereo mix into stems (vocals, drums, bass, other, or vocals and
/// instrumental) with a neural network model that ONNX Runtime runs. Two model families are
/// supported: HT-Demucs v4 (4 stems, slow, best quality) and MDX-Net from Ultimate Vocal Remover
/// (2 stems, fast). The models do not come with core: the caller gives the model files.

#include <deckcast/base/result.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::stems {

/// A part of a mix that a model can separate.
enum class Stem : std::uint8_t {
    vocals,        ///< The voices. For a karaoke model, only the lead voice.
    drums,         ///< Drums and percussion.
    bass,          ///< The bass instruments.
    other,         ///< All other instruments.
    instrumental,  ///< All instruments together. For a karaoke model, also the backing voices.
    guitar,        ///< Guitars (6-stem models only).
    piano,         ///< Piano and keys (6-stem models only).
};

/// Gives the name of a stem, for example "vocals". The name is the same as in the model files.
[[nodiscard]] const char* to_string(Stem stem) noexcept;

/// Gives the stem of a name, such as "vocals" or "Instrumental". The case is ignored. No value for
/// an unknown name.
[[nodiscard]] std::optional<Stem> parse_stem(std::string_view name) noexcept;

/// The sample rate of all supported models, in Hz.
inline constexpr std::uint32_t model_sample_rate = 44100;

/// The audio of one stem: interleaved stereo float samples at model_sample_rate.
struct StemAudio {
    Stem stem{Stem::other};      ///< The stem.
    std::vector<float> samples;  ///< Interleaved samples: frames × 2.
};

/// The result of a separation. All stems have the same length as the input.
struct StemSet {
    std::uint32_t sample_rate{model_sample_rate};  ///< Frames per second.
    std::uint16_t channels{2};                     ///< Always 2: the output is stereo.
    std::uint64_t frames{0};                       ///< The frame count of each stem.
    std::vector<StemAudio> stems;                  ///< The stems, in the order of the model.

    /// Gives the samples of a stem, or nullptr when the set does not have it.
    [[nodiscard]] const std::vector<float>* find(Stem stem) const noexcept;
};

/// Gives the mix without the vocals, for loops that must play without voices: the instrumental
/// stem when the set has it, otherwise the sum of all stems except vocals. No value when the set
/// has no stem other than vocals.
[[nodiscard]] std::optional<std::vector<float>> without_vocals(const StemSet& set);

/// Receives the progress of a separation, 0 to 1. Return false to cancel.
using Progress = std::function<bool(double fraction)>;

/// The settings of ONNX Runtime.
struct RuntimeOptions {
    /// The number of threads of one model run. 0 lets ONNX Runtime select (one for each core).
    std::size_t threads{0};
    /// Execution providers to try before the CPU, in order, for example "CoreML" on macOS. A
    /// provider that is not in the ONNX Runtime build is skipped with a log message.
    std::vector<std::string> execution_providers;
};

/// The model family of a separator.
enum class Engine : std::uint8_t {
    demucs,  ///< HT-Demucs v4: 4 or 6 stems.
    mdx,     ///< MDX-Net of Ultimate Vocal Remover: 2 stems.
};

/// Facts about an open model.
struct ModelInfo {
    Engine engine{Engine::demucs};  ///< The model family.
    std::string name;               ///< The model name, for example "htdemucs_ft".
    std::vector<Stem> stems;        ///< The stems that the model gives.
};

/// Separates stems with one model. A separator is not thread-safe: use one separator on one thread
/// at a time. The separation is not real-time safe: run it on a worker thread, as a library pre-pass.
class Separator {
public:
    /// Releases the model.
    virtual ~Separator() = default;

    /// Gives the facts about the model.
    [[nodiscard]] virtual const ModelInfo& info() const noexcept = 0;

    /// Separates interleaved audio with 1 or 2 channels at model_sample_rate. Mono audio is used
    /// as the same audio in both channels. wanted gives the stems to keep; empty keeps all. A
    /// Demucs bag runs only the models of the wanted stems. Fails with invalid_argument for another
    /// sample rate or channel count, with conflict when progress cancels, and with internal when
    /// ONNX Runtime fails.
    [[nodiscard]] virtual Result<StemSet> separate(std::span<const float> interleaved, std::uint16_t channels,
                                                   std::uint32_t sample_rate, std::span<const Stem> wanted = {},
                                                   const Progress& progress = {}) = 0;
};

/// The settings of a Demucs separator.
struct DemucsOptions {
    double overlap{0.25};  ///< The overlap of two segments, 0 to 0.9. Demucs uses 0.25.
    /// Extra passes with the audio moved in time by up to 0.5 s. The result is the mean of all
    /// passes. Each pass adds the time of one separation, and gives a small gain in quality.
    std::size_t shifts{0};
};

/// The settings of an MDX-Net model. The model files have no metadata, so the values come from
/// mdx_preset() or from the model data of Ultimate Vocal Remover.
struct MdxOptions {
    std::size_t n_fft{6144};           ///< The FFT size.
    std::size_t dim_f{3072};           ///< The frequency bins of the model input.
    std::size_t dim_t{256};            ///< The time frames of the model input.
    std::size_t hop{1024};             ///< The hop size of the STFT.
    float compensate{1.0F};            ///< The gain of the model output.
    Stem primary{Stem::instrumental};  ///< The stem that the model gives.
    Stem secondary{Stem::vocals};      ///< The stem that is the mix minus the primary stem.
    bool denoise{false};               ///< Run the model also on the inverted mix (2× time, less noise).
    std::string name;                  ///< The model name for ModelInfo. Empty uses the file name.
};

/// Gives the settings of a known MDX-Net model from its file name, for example
/// "UVR-MDX-NET-Inst_HQ_3.onnx" or "UVR_MDXNET_KARA_2.onnx". No value for an unknown model.
[[nodiscard]] std::optional<MdxOptions> mdx_preset(std::string_view file_name);

/// Opens a Demucs model: one ONNX file, or one file for each model of a bag (htdemucs_ft). The
/// files come from tools/stems/export_demucs_onnx.py. Fails with not_found for a missing file,
/// with parse when a file is not a dc_stems Demucs model, and with invalid_argument when the files
/// do not form one model.
[[nodiscard]] Result<std::unique_ptr<Separator>> open_demucs(std::span<const std::filesystem::path> files,
                                                             const DemucsOptions& options = {},
                                                             const RuntimeOptions& runtime = {});

/// Opens an MDX-Net model file. Fails with not_found for a missing file and with parse when the
/// model input does not agree with the options.
[[nodiscard]] Result<std::unique_ptr<Separator>> open_mdx(const std::filesystem::path& file, const MdxOptions& options,
                                                          const RuntimeOptions& runtime = {});

/// The model files that a program has.
struct ModelFiles {
    std::vector<std::filesystem::path> demucs;  ///< The Demucs files. Empty when there is none.
    std::filesystem::path mdx;                  ///< The MDX-Net file. Empty when there is none.
    std::optional<MdxOptions> mdx_options;      ///< The MDX-Net settings. No value uses mdx_preset().
};

/// The model to try first.
enum class Quality : std::uint8_t {
    best,  ///< Demucs first (slow), MDX-Net when Demucs cannot open.
    fast,  ///< MDX-Net first, Demucs when MDX-Net cannot open.
};

/// Opens the first model that opens, in the order of the quality. Each model that does not open is
/// written to the log. Fails with the error of the last model, or with not_found when there are
/// no files.
[[nodiscard]] Result<std::unique_ptr<Separator>> open_separator(const ModelFiles& files, Quality quality,
                                                                const DemucsOptions& demucs = {},
                                                                const RuntimeOptions& runtime = {});

}  // namespace dc::stems
