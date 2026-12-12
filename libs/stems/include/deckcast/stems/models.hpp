// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The model files that dc_stems can download, and the download with a SHA-256 check. The files
/// are assets of a GitHub release of deckcast/core (tools/stems/models.json lists them). A file
/// that is already in the model folder with the correct SHA-256 is not downloaded again.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/stems/stems.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>

namespace dc::stems {

/// A model file that dc_stems can download.
struct ModelDownload {
    const char* file_name;  ///< The file name, for example "htdemucs.onnx".
    const char* url;        ///< The download URL.
    const char* sha256;     ///< The SHA-256 of the file, in lowercase hexadecimal.
    u64 size;               ///< The file size in bytes.
    Engine engine;          ///< The model family.
};

/// Gives the model files that dc_stems can download: htdemucs.onnx (Demucs, 4 stems) and
/// UVR-MDX-NET-Inst_HQ_3.onnx (MDX-Net, instrumental and vocals).
[[nodiscard]] std::span<const ModelDownload> model_downloads() noexcept;

/// Gives the downloadable model with a file name, or nullptr.
[[nodiscard]] const ModelDownload* find_model_download(std::string_view file_name) noexcept;

/// Gives the default model folder: the "models/stems" folder in dc::user_data_folder(). Gives an
/// empty path when the data folder is not known.
[[nodiscard]] std::filesystem::path default_model_folder();

/// Downloads a URL into a file. The file must contain the complete response body. Fails with
/// io when the download fails.
using Fetch = std::function<Result<void>(const std::string& url, const std::filesystem::path& file)>;

/// Gives a Fetch that uses dc_net (libcurl). In a build without dc_net (DC_WITH_NET=OFF), the
/// Fetch fails with unsupported.
[[nodiscard]] Fetch http_fetch();

/// Gives the SHA-256 of a file in lowercase hexadecimal. Fails with not_found or io.
[[nodiscard]] Result<std::string> sha256_of_file(const std::filesystem::path& file);

/// Makes sure that a model file is in a folder: when the file is missing or its SHA-256 is wrong,
/// downloads it to "<name>.part", checks the size and the SHA-256, and renames it. Gives the path
/// of the file. Fails with io when the folder cannot be made or the download fails, and with parse
/// when the downloaded file does not have the correct size or SHA-256 (the file is then deleted).
[[nodiscard]] Result<std::filesystem::path> ensure_model(const ModelDownload& model,
                                                         const std::filesystem::path& folder, const Fetch& fetch);

/// Makes sure that all downloadable models are in a folder, and gives the ModelFiles for
/// open_separator(). An empty folder uses default_model_folder().
[[nodiscard]] Result<ModelFiles> ensure_default_models(const std::filesystem::path& folder, const Fetch& fetch);

}  // namespace dc::stems
