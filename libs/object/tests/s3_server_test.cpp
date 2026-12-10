// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
//
// Tests against a real S3 service, for example MinIO in CI. Set DC_TEST_S3 to
// "endpoint=http://127.0.0.1:9000;bucket=deckcast-test;access_key_id=...;secret_access_key=...;region=us-east-1"
// (path_style=0 for a service with virtual hosts). Without the variable, the tests are skipped.
#include <deckcast/base/folders.hpp>
#include <deckcast/object/s3.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <memory>
#include <optional>
#include <string>

namespace dc::object {
namespace {

/// Reads the settings of the test service from DC_TEST_S3, or gives no value.
std::optional<std::pair<S3Location, Credentials>> test_service() {
    const auto text = environment_variable("DC_TEST_S3");
    if (!text || text->empty()) {
        return std::nullopt;
    }
    S3Location location;
    Credentials keys;
    std::size_t pos = 0;
    while (pos < text->size()) {
        const auto end = std::min(text->find(';', pos), text->size());
        const std::string field = text->substr(pos, end - pos);
        const auto equals = field.find('=');
        if (equals != std::string::npos) {
            const std::string name = field.substr(0, equals);
            const std::string value = field.substr(equals + 1);
            if (name == "endpoint") {
                location.endpoint = value;
            } else if (name == "bucket") {
                location.bucket = value;
            } else if (name == "region") {
                location.region = value;
            } else if (name == "path_style") {
                location.path_style = value != "0";
            } else if (name == "access_key_id") {
                keys.access_key_id = value;
            } else if (name == "secret_access_key") {
                keys.secret_access_key = value;
            }
        }
        pos = end + 1;
    }
    return std::make_pair(location, keys);
}

/// The fixture: a client of the test bucket, and a key prefix for each run.
class S3ServerTest : public ::testing::Test {
protected:
    /// Makes the client and the bucket, or skips the test.
    void SetUp() override {
        const auto service = test_service();
        if (!service) {
            GTEST_SKIP() << "DC_TEST_S3 is not set";
        }
        http_ = net::make_curl_client({"DeckCast-Tests/1.0", {}, 0, std::size_t{256} << 20U});
        S3Options options;
        options.retry.max_attempts = 2;
        client_ = std::make_unique<S3Client>(*http_, service->first, service->second, options);
        auto bucket = client_->create_bucket();
        ASSERT_TRUE(bucket.ok()) << bucket.error().message;
        prefix_ = "dc-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "/";
    }

    /// Removes the objects of the run.
    void TearDown() override {
        if (!client_) {
            return;
        }
        auto page = client_->list_objects(prefix_);
        if (page) {
            for (const auto& object : page.value().objects) {
                (void)client_->delete_object(object.key);
            }
        }
    }

    std::unique_ptr<net::HttpClient> http_;
    std::unique_ptr<S3Client> client_;
    std::string prefix_;
};

/// Write, read, ranges, metadata, condition, copy, list with pages, presigned read and delete.
TEST_F(S3ServerTest, Objects) {
    const std::string key = prefix_ + "a b/ä+&.flac";
    PutOptions options;
    options.metadata = {{"deckcast-blake3", "blake3:01"}};
    auto put = client_->put_object(key, "0123456789", options);
    ASSERT_TRUE(put.ok()) << put.error().message;
    auto head = client_->head_object(key);
    ASSERT_TRUE(head.ok()) << head.error().message;
    EXPECT_EQ(head.value().size, 10);
    EXPECT_EQ(head.value().etag, put.value().etag);
    EXPECT_GT(head.value().modified_ms, 0);
    ASSERT_EQ(head.value().metadata.size(), 1U);
    EXPECT_EQ(head.value().metadata[0].second, "blake3:01");
    EXPECT_EQ(client_->get_object(key).value(), "0123456789");
    EXPECT_EQ(client_->get_object(key, 3, 4).value(), "3456");
    EXPECT_EQ(client_->get_object(key, 8).value(), "89");
    EXPECT_TRUE(client_->get_object(key, 50, 10).value().empty());

    options.if_none_match = true;
    auto again = client_->put_object(key, "x", options);
    ASSERT_FALSE(again.ok());
    EXPECT_EQ(again.error().code, ErrorCode::conflict) << again.error().message;

    auto copy = client_->copy_object(key, prefix_ + "copy.flac");
    ASSERT_TRUE(copy.ok()) << copy.error().message;
    auto copied = client_->head_object(prefix_ + "copy.flac");
    ASSERT_TRUE(copied.ok());
    ASSERT_EQ(copied.value().metadata.size(), 1U);
    ASSERT_TRUE(client_->put_object(prefix_ + "z.wav", "z").ok());

    std::vector<std::string> keys;
    std::string token;
    int pages = 0;
    do {
        auto page = client_->list_objects(prefix_, token, {}, 2);
        ASSERT_TRUE(page.ok()) << page.error().message;
        for (const auto& object : page.value().objects) {
            keys.push_back(object.key);
        }
        token = page.value().next_token;
        ++pages;
        if (!page.value().truncated) {
            break;
        }
    } while (pages < 10);
    EXPECT_EQ(pages, 2);
    ASSERT_EQ(keys.size(), 3U);
    EXPECT_EQ(keys[0], key);
    auto folders = client_->list_objects(prefix_, {}, "/");
    ASSERT_TRUE(folders.ok());
    ASSERT_EQ(folders.value().prefixes.size(), 1U);
    EXPECT_EQ(folders.value().prefixes[0], prefix_ + "a b/");

    auto url = client_->presign_get(key);
    ASSERT_TRUE(url.ok());
    net::HttpRequest plain;
    plain.url = url.value();
    auto response = http_->send(plain);
    ASSERT_TRUE(response.ok()) << response.error().message;
    EXPECT_EQ(response.value().status, 200) << response.value().body;
    EXPECT_EQ(response.value().body, "0123456789");

    ASSERT_TRUE(client_->delete_object(key).ok());
    EXPECT_EQ(client_->head_object(key).error().code, ErrorCode::not_found);
    EXPECT_TRUE(client_->delete_object(key).ok());
}

/// A multipart upload of two parts (5 MiB and 1 byte), a list of its parts, the list of uploads,
/// and an abort.
TEST_F(S3ServerTest, Multipart) {
    const std::string key = prefix_ + "big.bin";
    auto id = client_->create_multipart_upload(key);
    ASSERT_TRUE(id.ok()) << id.error().message;
    const std::string first(std::size_t{5} << 20U, 'a');
    auto part1 = client_->upload_part(key, id.value(), 1, first);
    ASSERT_TRUE(part1.ok()) << part1.error().message;
    auto part2 = client_->upload_part(key, id.value(), 2, "b");
    ASSERT_TRUE(part2.ok()) << part2.error().message;
    auto listed = client_->list_parts(key, id.value());
    ASSERT_TRUE(listed.ok()) << listed.error().message;
    ASSERT_EQ(listed.value().size(), 2U);
    EXPECT_EQ(listed.value()[0].size, static_cast<std::int64_t>(first.size()));
    // MinIO lists the uploads only when the prefix is the full key.
    auto uploads = client_->list_multipart_uploads(key);
    ASSERT_TRUE(uploads.ok()) << uploads.error().message;
    ASSERT_EQ(uploads.value().size(), 1U);
    EXPECT_EQ(uploads.value()[0].upload_id, id.value());
    // Continue from the list of the service, as after a stop.
    auto done = client_->complete_multipart_upload(key, id.value(), listed.value());
    ASSERT_TRUE(done.ok()) << done.error().message;
    auto head = client_->head_object(key);
    ASSERT_TRUE(head.ok());
    EXPECT_EQ(head.value().size, static_cast<std::int64_t>(first.size() + 1));
    EXPECT_EQ(client_->get_object(key, static_cast<std::int64_t>(first.size()) - 1).value(), "ab");

    auto stopped = client_->create_multipart_upload(prefix_ + "stopped.bin");
    ASSERT_TRUE(stopped.ok());
    ASSERT_TRUE(client_->upload_part(prefix_ + "stopped.bin", stopped.value(), 1, "x").ok());
    EXPECT_TRUE(client_->abort_multipart_upload(prefix_ + "stopped.bin", stopped.value()).ok());
    EXPECT_EQ(client_->list_parts(prefix_ + "stopped.bin", stopped.value()).error().code, ErrorCode::not_found);
}

/// The settings for services without checksum headers or conditional writes also work on a service
/// that has them.
TEST_F(S3ServerTest, CompatibleSettings) {
    auto location = client_->location();
    location.checksums = false;
    location.conditional_writes = false;
    S3Client plain(*http_, location, test_service()->second);
    PutOptions options;
    options.if_none_match = true;
    const std::string key = prefix_ + "plain.bin";
    ASSERT_TRUE(plain.put_object(key, "abc", options).ok());
    EXPECT_EQ(plain.put_object(key, "abc", options).error().code, ErrorCode::conflict);
    auto id = plain.create_multipart_upload(prefix_ + "plain-big.bin");
    ASSERT_TRUE(id.ok()) << id.error().message;
    auto part = plain.upload_part(prefix_ + "plain-big.bin", id.value(), 1, "only part");
    ASSERT_TRUE(part.ok()) << part.error().message;
    auto done = plain.complete_multipart_upload(prefix_ + "plain-big.bin", id.value(), {part.value()});
    ASSERT_TRUE(done.ok()) << done.error().message;
    EXPECT_EQ(plain.get_object(prefix_ + "plain-big.bin").value(), "only part");
}

/// Wrong keys are refused by the service, as io.
TEST_F(S3ServerTest, WrongKeys) {
    const auto service = test_service();
    auto keys = service->second;
    keys.secret_access_key += "x";
    S3Options options;
    options.retry.max_attempts = 1;
    S3Client wrong(*http_, service->first, keys, options);
    auto head = wrong.list_objects(prefix_);
    ASSERT_FALSE(head.ok());
    EXPECT_EQ(head.error().code, ErrorCode::io);
    EXPECT_NE(head.error().message.find("SignatureDoesNotMatch"), std::string::npos) << head.error().message;
}

}  // namespace
}  // namespace dc::object
