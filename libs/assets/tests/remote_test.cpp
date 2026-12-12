// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/assets/content.hpp>
#include <deckcast/assets/hash.hpp>
#include <deckcast/assets/remote.hpp>
#include <deckcast/assets/store.hpp>
#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "assets_test_util.hpp"

using dc::s64;
using dc::usize;

namespace {

using dc::ErrorCode;
using namespace dc::assets;  // NOLINT(google-build-using-namespace): the test uses many names.
using dc::assets::test::add_host;
using dc::assets::test::add_replica;
using dc::assets::test::add_storage;
using dc::assets::test::TempFolder;
namespace net = dc::net;

/// Gives the content of a file, or an empty text.
std::string read_text(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

/// Gives the BLAKE3 hash text of a text.
std::string hash_of(std::string_view text) {
    Blake3 hash;
    hash.update(text);
    return hash.text();
}

/// A Keep server in memory: it sends ranges of one body with parse_range_header(), as Keep does.
class FakeKeep : public net::HttpClient {
public:
    /// Answers a request from the body and the settings of the test.
    dc::Result<net::HttpResponse> send(const net::HttpRequest& request) override {
        ranges.push_back(request_header(request, "Range"));
        auth.push_back(request_header(request, "Authorization"));
        ++requests;
        if (fail_at == requests) {
            return net::HttpResponse{500, {}, "error", request.url};
        }
        if (status != 0) {
            return net::HttpResponse{status, {}, {}, request.url};
        }
        net::HttpResponse response;
        response.final_url = request.url;
        if (!digest.empty()) {
            response.headers.emplace_back("Digest", digest);
        }
        const auto size = static_cast<s64>(body.size());
        auto range = ignore_range ? dc::Result<std::optional<ByteRange>>{std::optional<ByteRange>{}}
                                  : parse_range_header(ranges.back(), size);
        if (!range && range.error().code == ErrorCode::conflict) {
            response.status = 416;
            return response;
        }
        if (!range || !range.value()) {
            response.status = 200;
            response.body = body;
            return response;
        }
        response.status = 206;
        response.headers.emplace_back("Content-Range", content_range_value(*range.value(), size));
        response.body =
            body.substr(static_cast<usize>(range.value()->offset), static_cast<usize>(range.value()->length));
        return response;
    }

    std::string body;                 ///< The content of the file.
    std::string digest;               ///< The Digest header, or empty.
    bool ignore_range{false};         ///< Send the whole file with status 200.
    int status{0};                    ///< When not 0, the status of each answer, with no body.
    int fail_at{0};                   ///< When not 0, the number of the request that gets status 500.
    int requests{0};                  ///< The requests so far.
    std::vector<std::string> ranges;  ///< The Range header of each request.
    std::vector<std::string> auth;    ///< The Authorization header of each request.

private:
    /// Gives the first request header with a name, or an empty text.
    static std::string request_header(const net::HttpRequest& request, std::string_view name) {
        for (const auto& [key, value] : request.headers) {
            if (key == name) {
                return value;
            }
        }
        return {};
    }
};

/// Runs the tests of the copies from Keep, on each back end. One engine has a cache; the file is
/// on a storage that only Keep mounts.
class RemoteCopy : public dc::assets::test::BackendTest {
protected:
    /// Opens the store, and makes the engine, its online cache, and a file with a pending replica.
    void SetUp() override {
        BackendTest::SetUp();
        if (IsSkipped() || HasFatalFailure()) {
            return;
        }
        store_ = open_store();
        ASSERT_TRUE(store_);
        engine_ = add_host(*store_, "Engine 2");
        cache_ = add_storage(*store_, "Cache", StorageKind::local, purpose_cache, 100, engine_);
        ASSERT_TRUE(store_->prepare_root(cache_, cache_root_.path()).ok());
        ASSERT_TRUE(store_->set_mount(Mount{engine_, cache_, cache_root_.utf8()}).ok());
        keep_.body = "The content of the file on Keep.";
        auto asset = store_->add_asset(Asset{0, {}, AssetKind::audio, "Song", AssetState::active, 0, 0});
        ASSERT_TRUE(asset.ok());
        AssetFile file;
        file.asset = asset.value();
        file.size = static_cast<s64>(keep_.body.size());
        file.content_hash = hash_of(keep_.body);
        auto id = store_->add_file(file);
        ASSERT_TRUE(id.ok());
        file_ = id.value();
        replica_ = add_replica(*store_, file_, cache_, "music/song.flac", ReplicaState::pending);
        source_.url = "https://keep.test/files/1/content";
        source_.headers.emplace_back("Authorization", "Bearer host");
        source_.range_bytes = 10;
        options_.cache.min_free_fraction = 0;
    }

    /// Gives the state of the replica.
    ReplicaState state() { return store_->find_replica(replica_).value()->state; }

    /// The path of the copy in the cache.
    std::filesystem::path destination() const { return cache_root_.path() / "music" / "song.flac"; }

    /// The part file of the copy.
    std::filesystem::path part() const { return cache_root_.path() / "music" / "song.flac.deckcast-part"; }

    FakeKeep keep_;                      ///< The server.
    std::unique_ptr<AssetStore> store_;  ///< The store.
    HostId engine_{0};                   ///< The engine.
    StorageId cache_{0};                 ///< Its cache.
    FileId file_{0};                     ///< The file.
    ReplicaId replica_{0};               ///< Its pending replica on the cache.
    TempFolder cache_root_;              ///< The root of the cache.
    RemoteSource source_;                ///< The URL on Keep.
    CopyOptions options_;                ///< No minimum free space.
};

/// Copies the file in ranges of 10 bytes, and checks the requests, the file and the replica.
TEST_P(RemoteCopy, CopiesInRanges) {
    keep_.digest = digest_header_value(hash_of(keep_.body));
    auto copied = run_remote_copy(*store_, replica_, engine_, keep_, source_, options_);
    ASSERT_TRUE(copied.ok()) << copied.error().message;
    EXPECT_EQ(copied.value().bytes, 32);
    EXPECT_EQ(keep_.ranges, (std::vector<std::string>{"bytes=0-9", "bytes=10-19", "bytes=20-29", "bytes=30-39"}));
    EXPECT_EQ(keep_.auth[0], "Bearer host");
    EXPECT_EQ(read_text(destination()), keep_.body);
    EXPECT_FALSE(std::filesystem::exists(part()));
    const auto replica = store_->find_replica(replica_).value();
    EXPECT_EQ(replica->state, ReplicaState::present);
    EXPECT_EQ(replica->size, 32);
    EXPECT_GT(replica->mtime, 0);
    EXPECT_GT(replica->verified_ms, 0);
    EXPECT_GT(replica->last_used_ms, 0);
    // A present replica has no planned copy.
    EXPECT_EQ(run_remote_copy(*store_, replica_, engine_, keep_, source_, options_).error().code, ErrorCode::conflict);
}

/// A failed request keeps the part file, and the next copy continues after its bytes.
TEST_P(RemoteCopy, ContinuesAfterFailure) {
    keep_.fail_at = 3;
    auto failed = run_remote_copy(*store_, replica_, engine_, keep_, source_, options_);
    ASSERT_FALSE(failed.ok());
    EXPECT_EQ(failed.error().code, ErrorCode::io);
    EXPECT_EQ(state(), ReplicaState::pending);
    EXPECT_EQ(read_text(part()), keep_.body.substr(0, 20));
    keep_.fail_at = 0;
    keep_.ranges.clear();
    auto copied = run_remote_copy(*store_, replica_, engine_, keep_, source_, options_);
    ASSERT_TRUE(copied.ok()) << copied.error().message;
    EXPECT_EQ(keep_.ranges.front(), "bytes=20-29");
    EXPECT_EQ(read_text(destination()), keep_.body);
    EXPECT_EQ(state(), ReplicaState::present);
}

/// A server that ignores the Range header sends the whole file, also after a part file.
TEST_P(RemoteCopy, WholeFile) {
    keep_.fail_at = 2;
    ASSERT_FALSE(run_remote_copy(*store_, replica_, engine_, keep_, source_, options_).ok());
    keep_.fail_at = 0;
    keep_.ignore_range = true;
    keep_.requests = 0;
    auto copied = run_remote_copy(*store_, replica_, engine_, keep_, source_, options_);
    ASSERT_TRUE(copied.ok()) << copied.error().message;
    EXPECT_EQ(keep_.requests, 1);
    EXPECT_EQ(read_text(destination()), keep_.body);
}

/// A file with no size and no hash gets them from the copy.
TEST_P(RemoteCopy, UnknownSizeAndHash) {
    AssetFile file = *store_->find_file(file_).value();
    file.size = 0;
    file.content_hash.clear();
    ASSERT_TRUE(store_->update_file(file).ok());
    source_.range_bytes = 16;
    auto copied = run_remote_copy(*store_, replica_, engine_, keep_, source_, options_);
    ASSERT_TRUE(copied.ok()) << copied.error().message;
    EXPECT_EQ(keep_.requests, 2);
    const auto updated = store_->find_file(file_).value();
    EXPECT_EQ(updated->size, 32);
    EXPECT_EQ(updated->content_hash, hash_of(keep_.body));
}

/// A different digest, a different hash of the data, a missing file, an error and a stop.
TEST_P(RemoteCopy, Failures) {
    keep_.digest = digest_header_value(hash_of("a different version"));
    EXPECT_EQ(run_remote_copy(*store_, replica_, engine_, keep_, source_, options_).error().code, ErrorCode::parse);
    EXPECT_EQ(keep_.requests, 1);
    EXPECT_FALSE(std::filesystem::exists(part()));
    EXPECT_EQ(state(), ReplicaState::pending);

    keep_.digest.clear();
    keep_.body = "The content of the file on Kept.";
    EXPECT_EQ(run_remote_copy(*store_, replica_, engine_, keep_, source_, options_).error().code, ErrorCode::parse);
    EXPECT_FALSE(std::filesystem::exists(part()));
    EXPECT_FALSE(std::filesystem::exists(destination()));
    EXPECT_EQ(state(), ReplicaState::pending);

    keep_.status = 404;
    EXPECT_EQ(run_remote_copy(*store_, replica_, engine_, keep_, source_, options_).error().code, ErrorCode::not_found);
    keep_.status = 503;
    EXPECT_EQ(run_remote_copy(*store_, replica_, engine_, keep_, source_, options_).error().code, ErrorCode::io);
    keep_.status = 0;

    std::atomic<bool> cancel{true};
    options_.cancel = &cancel;
    EXPECT_EQ(run_remote_copy(*store_, replica_, engine_, keep_, source_, options_).error().code, ErrorCode::conflict);
    EXPECT_EQ(state(), ReplicaState::pending);
    options_.cancel = nullptr;

    source_.url.clear();
    EXPECT_EQ(run_remote_copy(*store_, replica_, engine_, keep_, source_, options_).error().code,
              ErrorCode::invalid_argument);
    source_.url = "https://keep.test/x";
    EXPECT_EQ(run_remote_copy(*store_, 9999, engine_, keep_, source_, options_).error().code, ErrorCode::not_found);
}

INSTANTIATE_TEST_SUITE_P(Backends, RemoteCopy, dc::assets::test::all_backends(), dc::assets::test::backend_name);

}  // namespace
