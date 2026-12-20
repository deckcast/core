// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/stems/models.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <string>

#include <deckcast/base/crypto.hpp>

using dc::u64;
using dc::usize;

namespace {

using dc::ErrorCode;
using dc::stems::ModelDownload;

/// Gives the SHA-256 of text.
std::string sha256_of(const std::string& text) {
    dc::Sha256 hash;
    hash.update(std::string_view(text));
    return hash.finish_hex();
}

/// Writes text into a file.
void write_file(const std::filesystem::path& file, const std::string& text) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << text;
}

/// A fresh temporary folder for one test.
class ModelFolder : public ::testing::Test {
protected:
    /// Makes the folder.
    void SetUp() override {
        dir_ = std::filesystem::temp_directory_path() /
               ("dc_stems_models_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
        std::filesystem::remove_all(dir_);
    }

    /// Deletes the folder.
    void TearDown() override { std::filesystem::remove_all(dir_); }

    std::filesystem::path dir_;
};

/// The table in the library has the same files, URLs, sizes and SHA-256 values as
/// tools/stems/models.json, which the release workflow and the update check read.
TEST(Models, TableMatchesModelsJson) {
    std::ifstream in(DC_STEMS_MODELS_JSON);
    ASSERT_TRUE(in);
    const auto json = nlohmann::json::parse(in);
    const std::string base = json.at("release_url");
    const auto table = dc::stems::model_downloads();
    ASSERT_EQ(json.at("models").size(), table.size());
    for (usize i = 0; i < table.size(); ++i) {
        const auto& m = json.at("models")[i];
        EXPECT_EQ(m.at("file").get<std::string>(), table[i].file_name);
        EXPECT_EQ(base + m.at("file").get<std::string>(), table[i].url);
        EXPECT_EQ(m.at("sha256").get<std::string>(), table[i].sha256);
        EXPECT_EQ(m.at("size").get<u64>(), table[i].size);
        EXPECT_EQ(m.at("engine").get<std::string>(), table[i].engine == dc::stems::Engine::demucs ? "demucs" : "mdx");
    }
    ASSERT_NE(dc::stems::find_model_download("htdemucs.onnx"), nullptr);
    EXPECT_EQ(dc::stems::find_model_download("nothing.onnx"), nullptr);
    EXPECT_TRUE(dc::stems::mdx_preset("UVR-MDX-NET-Inst_HQ_4.onnx").has_value());
}

/// A missing file is downloaded, checked and renamed. A second call does not download again.
TEST_F(ModelFolder, DownloadsOnceAndChecks) {
    const std::string content = "model bytes";
    const auto hash = sha256_of(content);
    const ModelDownload model{"test.onnx", "https://example.invalid/test.onnx", hash.c_str(), content.size(),
                              dc::stems::Engine::mdx};
    int calls = 0;
    const dc::stems::Fetch fetch = [&](const std::string& url, const std::filesystem::path& file) -> dc::Result<void> {
        ++calls;
        EXPECT_EQ(url, model.url);
        EXPECT_EQ(file.filename().string(), "test.onnx.part");
        write_file(file, content);
        return {};
    };
    auto path = dc::stems::ensure_model(model, dir_, fetch);
    ASSERT_TRUE(path.ok()) << path.error().message;
    EXPECT_EQ(path.value(), dir_ / "test.onnx");
    EXPECT_FALSE(std::filesystem::exists(dir_ / "test.onnx.part"));
    EXPECT_EQ(dc::stems::sha256_of_file(path.value()).value(), hash);
    ASSERT_TRUE(dc::stems::ensure_model(model, dir_, fetch).ok());
    EXPECT_EQ(calls, 1);
}

/// A download with the wrong content is deleted and gives parse. A damaged file is downloaded again.
TEST_F(ModelFolder, RejectsWrongContent) {
    const std::string content = "model bytes";
    const auto hash = sha256_of(content);
    const ModelDownload model{"test.onnx", "https://example.invalid/test.onnx", hash.c_str(), content.size(),
                              dc::stems::Engine::mdx};
    const dc::stems::Fetch bad = [](const std::string&, const std::filesystem::path& file) -> dc::Result<void> {
        write_file(file, "MODEL BYTES");  // Same size, other content.
        return {};
    };
    auto r = dc::stems::ensure_model(model, dir_, bad);
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::parse);
    EXPECT_FALSE(std::filesystem::exists(dir_ / "test.onnx.part"));
    EXPECT_FALSE(std::filesystem::exists(dir_ / "test.onnx"));

    write_file(dir_ / "test.onnx", "damaged!!!!");
    const dc::stems::Fetch good = [&](const std::string&, const std::filesystem::path& file) -> dc::Result<void> {
        write_file(file, content);
        return {};
    };
    ASSERT_TRUE(dc::stems::ensure_model(model, dir_, good).ok());
    EXPECT_EQ(dc::stems::sha256_of_file(dir_ / "test.onnx").value(), hash);
}

/// A failed download gives its error and leaves no part file.
TEST_F(ModelFolder, PassesFetchErrors) {
    const ModelDownload model{"test.onnx", "https://example.invalid/test.onnx", "00", 1, dc::stems::Engine::mdx};
    const dc::stems::Fetch failing = [](const std::string&, const std::filesystem::path& file) -> dc::Result<void> {
        write_file(file, "x");
        return dc::fail(ErrorCode::io, "no network");
    };
    auto r = dc::stems::ensure_model(model, dir_, failing);
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::io);
    EXPECT_FALSE(std::filesystem::exists(dir_ / "test.onnx.part"));
}

/// The SHA-256 of a missing file gives not_found.
TEST(Models, HashOfMissingFile) {
    auto r = dc::stems::sha256_of_file("/no/such/file.onnx");
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::not_found);
}

}  // namespace
