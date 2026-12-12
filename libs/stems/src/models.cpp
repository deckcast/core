// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/folders.hpp>
#include <deckcast/base/log.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/stems/models.hpp>

#include <array>
#include <fstream>
#include <system_error>
#include <vector>

#ifdef DC_STEMS_HAS_NET
#include <deckcast/net/http.hpp>
#endif

#include "sha256.hpp"

namespace dc::stems {

namespace {

/// The downloadable models. tools/stems/models.json has the same values; a unit test compares them.
constexpr std::array<ModelDownload, 2> downloads = {{
    {"htdemucs.onnx", "https://github.com/deckcast/core/releases/download/stems-models-v1/htdemucs.onnx",
     "07e46fbc02e390e8923c05cf7134d82d15a9b0c22144b35f20f75337cd4712a0", 174206320, Engine::demucs},
    {"UVR-MDX-NET-Inst_HQ_3.onnx",
     "https://github.com/deckcast/core/releases/download/stems-models-v1/UVR-MDX-NET-Inst_HQ_3.onnx",
     "317554b07fe1ea5279a77f2b1520a41ea4b93432560c4ffd08792c30fddf9adc", 66759214, Engine::mdx},
}};

/// Tells if a file has a size and a SHA-256.
bool file_matches(const std::filesystem::path& file, const ModelDownload& model) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file, ec) || std::filesystem::file_size(file, ec) != model.size || ec) {
        return false;
    }
    auto hash = sha256_of_file(file);
    return hash && hash.value() == model.sha256;
}

}  // namespace

/// Gives the downloadable models.
std::span<const ModelDownload> model_downloads() noexcept {
    return downloads;
}

/// Gives the downloadable model with a file name.
const ModelDownload* find_model_download(std::string_view file_name) noexcept {
    for (const auto& d : downloads) {
        if (file_name == d.file_name) {
            return &d;
        }
    }
    return nullptr;
}

/// Gives the default model folder.
std::filesystem::path default_model_folder() {
    const auto data = user_data_folder();
    return data.empty() ? data : data / "models" / "stems";
}

/// Gives a Fetch that uses dc_net.
Fetch http_fetch() {
#ifdef DC_STEMS_HAS_NET
    return [](const std::string& url, const std::filesystem::path& file) -> Result<void> {
        net::CurlClientOptions options;
        options.user_agent = "DeckCast-Stems/0.1 ( https://github.com/deckcast/core )";
        options.max_body = usize{1} << 30U;
        auto client = net::make_curl_client(options);
        net::HttpRequest request;
        request.url = url;
        request.timeout = std::chrono::minutes(30);
        auto response = client->send(request);
        if (!response) {
            return response.error();
        }
        if (response.value().status != 200) {
            return fail(ErrorCode::io,
                        "The download of " + url + " gave HTTP status " + std::to_string(response.value().status));
        }
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out.write(response.value().body.data(), static_cast<std::streamsize>(response.value().body.size()));
        if (!out) {
            return fail(ErrorCode::io, "Cannot write " + file.string());
        }
        return {};
    };
#else
    return [](const std::string&, const std::filesystem::path&) -> Result<void> {
        return fail(ErrorCode::unsupported, "This build has no dc_net (DC_WITH_NET=OFF), so it cannot download models");
    };
#endif
}

/// Gives the SHA-256 of a file.
Result<std::string> sha256_of_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        std::error_code ec;
        return fail(std::filesystem::exists(file, ec) ? ErrorCode::io : ErrorCode::not_found,
                    "Cannot open " + file.string());
    }
    detail::Sha256 hash;
    std::vector<char> buffer(usize{1} << 20U);
    while (in) {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto got = static_cast<usize>(in.gcount());
        hash.add(std::as_bytes(std::span(buffer.data(), got)));
    }
    if (in.bad()) {
        return fail(ErrorCode::io, "Cannot read " + file.string());
    }
    return hash.finish_hex();
}

/// Makes sure that a model file is in a folder, and downloads it when it is not.
Result<std::filesystem::path> ensure_model(const ModelDownload& model, const std::filesystem::path& folder,
                                           const Fetch& fetch) {
    const auto file = folder / model.file_name;
    if (file_matches(file, model)) {
        return file;
    }
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    if (ec) {
        return fail(ErrorCode::io, "Cannot make the model folder " + folder.string() + ": " + ec.message());
    }
    log::info(std::string("dc_stems: downloading ") + model.url);
    auto part = file;
    part += ".part";
    auto fetched = fetch(model.url, part);
    if (!fetched) {
        std::filesystem::remove(part, ec);
        return fetched.error();
    }
    if (!file_matches(part, model)) {
        std::filesystem::remove(part, ec);
        return fail(ErrorCode::parse,
                    std::string("The download of ") + model.file_name + " does not have the expected size and SHA-256");
    }
    std::filesystem::rename(part, file, ec);
    if (ec) {
        return fail(ErrorCode::io, "Cannot rename " + part.string() + ": " + ec.message());
    }
    return file;
}

/// Makes sure that all downloadable models are in a folder.
Result<ModelFiles> ensure_default_models(const std::filesystem::path& folder, const Fetch& fetch) {
    const auto dir = folder.empty() ? default_model_folder() : folder;
    if (dir.empty()) {
        return fail(ErrorCode::not_found, "The data folder of the user is not known");
    }
    ModelFiles files;
    for (const auto& model : downloads) {
        auto path = ensure_model(model, dir, fetch);
        if (!path) {
            return path.error();
        }
        if (model.engine == Engine::demucs) {
            files.demucs.push_back(path.value());
        } else {
            files.mdx = path.value();
            files.mdx_options = mdx_preset(model.file_name);
        }
    }
    return files;
}

}  // namespace dc::stems
