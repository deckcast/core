// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/log.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/stems/stems.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <utility>

namespace dc::stems {

namespace {

/// The name of each stem, in the order of the enum.
constexpr std::array<const char*, 7> stem_names = {"vocals",       "drums",  "bass", "other",
                                                   "instrumental", "guitar", "piano"};

/// Compares two names and ignores the case of ASCII letters.
bool same_name(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

/// A known MDX-Net model. The values come from the model data of Ultimate Vocal Remover
/// (TRvlvr/application_data, mdx_model_data/model_data_new.json).
struct MdxPreset {
    const char* name;
    usize n_fft;
    usize dim_f;
    f32 compensate;
    Stem primary;
    Stem secondary;
};

/// The known MDX-Net models.
constexpr std::array<MdxPreset, 4> mdx_presets = {{
    {"UVR-MDX-NET-Inst_HQ_3", 6144, 3072, 1.022F, Stem::instrumental, Stem::vocals},
    {"UVR-MDX-NET-Inst_HQ_4", 5120, 2560, 1.019F, Stem::instrumental, Stem::vocals},
    {"UVR-MDX-NET-Inst_HQ_5", 5120, 2560, 1.010F, Stem::instrumental, Stem::vocals},
    // A karaoke model: the instrumental keeps the backing voices, and "vocals" is the lead voice.
    {"UVR_MDXNET_KARA_2", 5120, 2048, 1.065F, Stem::instrumental, Stem::vocals},
}};

}  // namespace

/// Gives the name of a stem.
const char* to_string(Stem stem) noexcept {
    const auto index = static_cast<usize>(stem);
    return index < stem_names.size() ? stem_names[index] : "unknown";
}

/// Gives the stem of a name.
std::optional<Stem> parse_stem(std::string_view name) noexcept {
    for (usize i = 0; i < stem_names.size(); ++i) {
        if (same_name(name, stem_names[i])) {
            return static_cast<Stem>(i);
        }
    }
    return std::nullopt;
}

/// Gives the samples of a stem.
const std::vector<f32>* StemSet::find(Stem stem) const noexcept {
    for (const auto& s : stems) {
        if (s.stem == stem) {
            return &s.samples;
        }
    }
    return nullptr;
}

/// Gives the mix without the vocals.
std::optional<std::vector<f32>> without_vocals(const StemSet& set) {
    if (const auto* instrumental = set.find(Stem::instrumental)) {
        return *instrumental;
    }
    std::optional<std::vector<f32>> sum;
    for (const auto& s : set.stems) {
        if (s.stem == Stem::vocals) {
            continue;
        }
        if (!sum) {
            sum = s.samples;
            continue;
        }
        const usize n = std::min(sum->size(), s.samples.size());
        for (usize i = 0; i < n; ++i) {
            (*sum)[i] += s.samples[i];
        }
    }
    return sum;
}

/// Gives the settings of a known MDX-Net model from its file name.
std::optional<MdxOptions> mdx_preset(std::string_view file_name) {
    // Remove the folders and the extension.
    if (const auto slash = file_name.find_last_of("/\\"); slash != std::string_view::npos) {
        file_name.remove_prefix(slash + 1);
    }
    if (const auto dot = file_name.rfind('.'); dot != std::string_view::npos) {
        file_name = file_name.substr(0, dot);
    }
    for (const auto& p : mdx_presets) {
        if (same_name(file_name, p.name)) {
            MdxOptions options;
            options.n_fft = p.n_fft;
            options.dim_f = p.dim_f;
            options.dim_t = 256;
            options.hop = 1024;
            options.compensate = p.compensate;
            options.primary = p.primary;
            options.secondary = p.secondary;
            options.name = p.name;
            return options;
        }
    }
    return std::nullopt;
}

/// Opens the first model that opens, in the order of the quality.
Result<std::unique_ptr<Separator>> open_separator(const ModelFiles& files, Quality quality, const DemucsOptions& demucs,
                                                  const RuntimeOptions& runtime) {
    Error last = fail(ErrorCode::not_found, "No stem separation model file was given");

    /// Tries the Demucs files. Gives no value when there are none or they do not open.
    const auto try_demucs = [&]() -> std::unique_ptr<Separator> {
        if (files.demucs.empty()) {
            return nullptr;
        }
        auto r = open_demucs(files.demucs, demucs, runtime);
        if (r) {
            return std::move(r).value();
        }
        last = r.error();
        log::warning("dc_stems: the Demucs model does not open: " + last.message);
        return nullptr;
    };
    /// Tries the MDX-Net file. Gives no value when there is none or it does not open.
    const auto try_mdx = [&]() -> std::unique_ptr<Separator> {
        if (files.mdx.empty()) {
            return nullptr;
        }
        auto options = files.mdx_options ? files.mdx_options : mdx_preset(files.mdx.filename().string());
        if (!options) {
            last = fail(ErrorCode::invalid_argument,
                        "No MDX-Net settings for " + files.mdx.filename().string() + ". Give ModelFiles::mdx_options");
            log::warning("dc_stems: " + last.message);
            return nullptr;
        }
        auto r = open_mdx(files.mdx, *options, runtime);
        if (r) {
            return std::move(r).value();
        }
        last = r.error();
        log::warning("dc_stems: the MDX-Net model does not open: " + last.message);
        return nullptr;
    };

    auto first = quality == Quality::best ? try_demucs() : try_mdx();
    if (first) {
        return first;
    }
    auto second = quality == Quality::best ? try_mdx() : try_demucs();
    if (second) {
        return second;
    }
    return last;
}

}  // namespace dc::stems
