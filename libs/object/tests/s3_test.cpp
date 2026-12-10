// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/object/crypto.hpp>
#include <deckcast/object/s3.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <deque>
#include <string>
#include <utility>
#include <vector>

namespace dc::object {
namespace {

using namespace std::chrono;

/// Gives prepared answers in order and records each request. With no answer left, it gives 500.
class FakeHttp final : public net::HttpClient {
public:
    /// Adds an answer.
    void add(int status, std::string body = {}, net::Fields headers = {}) {
        net::HttpResponse response;
        response.status = status;
        response.body = std::move(body);
        response.headers = std::move(headers);
        answers_.emplace_back(std::move(response));
    }

    /// Records the request and gives the next answer.
    Result<net::HttpResponse> send(const net::HttpRequest& request) override {
        requests.push_back(request);
        if (answers_.empty()) {
            net::HttpResponse none;
            none.status = 500;
            return none;
        }
        auto next = std::move(answers_.front());
        answers_.pop_front();
        return next;
    }

    std::vector<net::HttpRequest> requests;  ///< The requests, in order.

private:
    std::deque<net::HttpResponse> answers_;
};

/// Gives the value of a header of a request, or an empty string.
std::string header_of(const net::HttpRequest& request, std::string_view name) {
    for (const auto& [n, v] : request.headers) {
        if (n == name) {
            return v;
        }
    }
    return {};
}

/// Makes the settings of a client with a fixed clock and no retries.
S3Options test_options() {
    S3Options options;
    options.retry.max_attempts = 1;
    options.clock = [] { return system_clock::time_point{sys_days{year{2026} / December / 10}}; };
    return options;
}

/// The test fixture: a path-style client of the bucket "media" on a MinIO endpoint.
class S3ClientTest : public ::testing::Test {
protected:
    FakeHttp http_;
    S3Client client_{http_, S3Location{"http://minio:9000/", "us-east-1", "media", true},
                     Credentials{"id", "secret", ""}, test_options()};
};

/// The URLs of both styles encode the key and keep the slashes.
TEST_F(S3ClientTest, Urls) {
    EXPECT_EQ(client_.object_url("a b/c+d.flac"), "http://minio:9000/media/a%20b/c%2Bd.flac");
    S3Client virtual_host(http_, S3Location{"https://s3.eu-west-1.amazonaws.com", "eu-west-1", "media", false},
                          Credentials{"id", "secret", ""}, test_options());
    EXPECT_EQ(virtual_host.object_url("x/y.wav"), "https://media.s3.eu-west-1.amazonaws.com/x/y.wav");
    auto url = client_.presign_get("x/y.wav");
    ASSERT_TRUE(url.ok());
    EXPECT_TRUE(url.value().starts_with("http://minio:9000/media/x/y.wav?X-Amz-Algorithm=AWS4-HMAC-SHA256"));
    EXPECT_NE(url.value().find("X-Amz-Expires=900"), std::string::npos);
}

/// A write sends the SHA-256 checksum, the settings and the metadata, and signs them.
TEST_F(S3ClientTest, PutObject) {
    http_.add(200, "", {{"ETag", "\"abc\""}});
    PutOptions options;
    options.storage_class = "STANDARD_IA";
    options.encryption = "aws:kms:key-1";
    options.metadata = {{"DeckCast-Blake3", "blake3:00"}};
    options.if_none_match = true;
    auto info = client_.put_object("a/b.flac", "Welcome to Amazon S3.", options);
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_EQ(info.value().etag, "\"abc\"");
    EXPECT_EQ(info.value().size, 21);
    const auto& r = http_.requests.at(0);
    EXPECT_EQ(r.method, "PUT");
    EXPECT_EQ(r.url, "http://minio:9000/media/a/b.flac");
    EXPECT_EQ(r.body, "Welcome to Amazon S3.");
    EXPECT_EQ(header_of(r, "x-amz-checksum-sha256"), "RM591nyVng01JP+sF3Hfu6h9K2tLTpnkIDSouAP4sHI=");
    EXPECT_EQ(header_of(r, "x-amz-content-sha256"), to_hex(sha256("Welcome to Amazon S3.")));
    EXPECT_EQ(header_of(r, "x-amz-storage-class"), "STANDARD_IA");
    EXPECT_EQ(header_of(r, "x-amz-server-side-encryption"), "aws:kms");
    EXPECT_EQ(header_of(r, "x-amz-server-side-encryption-aws-kms-key-id"), "key-1");
    EXPECT_EQ(header_of(r, "x-amz-meta-deckcast-blake3"), "blake3:00");
    EXPECT_EQ(header_of(r, "If-None-Match"), "*");
    EXPECT_EQ(header_of(r, "Host"), "minio:9000");
    const auto authorization = header_of(r, "Authorization");
    EXPECT_NE(authorization.find("Credential=id/20261210/us-east-1/s3/aws4_request"), std::string::npos);
    EXPECT_NE(authorization.find("if-none-match"), std::string::npos);
    EXPECT_NE(authorization.find("x-amz-meta-deckcast-blake3"), std::string::npos);

    // A failed condition is a conflict; a bad setting does not send a request.
    http_.add(412,
              "<Error><Code>PreconditionFailed</Code><Message>At least one of the pre-conditions you "
              "specified did not hold</Message></Error>");
    auto again = client_.put_object("a/b.flac", "x", options);
    ASSERT_FALSE(again.ok());
    EXPECT_EQ(again.error().code, ErrorCode::conflict);
    EXPECT_NE(again.error().message.find("PreconditionFailed"), std::string::npos);
    options.encryption = "rot13";
    EXPECT_EQ(client_.put_object("a", "x", options).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(client_.put_object("", "x").error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(http_.requests.size(), 2U);
}

/// HEAD gives the size, the ETag, the time and the user metadata; 404 is not_found and 403 is io.
TEST_F(S3ClientTest, HeadObject) {
    http_.add(200, "",
              {{"Content-Length", "1234"},
               {"ETag", "\"e\""},
               {"Last-Modified", "Mon, 12 Oct 2009 17:50:30 GMT"},
               {"X-Amz-Meta-DeckCast-Blake3", "blake3:ff"},
               {"x-amz-storage-class", "GLACIER_IR"}});
    auto info = client_.head_object("k");
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_EQ(http_.requests.at(0).method, "HEAD");
    EXPECT_EQ(info.value().size, 1234);
    EXPECT_EQ(info.value().etag, "\"e\"");
    EXPECT_EQ(info.value().modified_ms, 1255369830000);
    EXPECT_EQ(info.value().storage_class, "GLACIER_IR");
    ASSERT_EQ(info.value().metadata.size(), 1U);
    EXPECT_EQ(info.value().metadata[0].first, "deckcast-blake3");
    EXPECT_EQ(info.value().metadata[0].second, "blake3:ff");
    http_.add(404);
    EXPECT_EQ(client_.head_object("k").error().code, ErrorCode::not_found);
    http_.add(403, "<Error><Code>AccessDenied</Code></Error>");
    EXPECT_EQ(client_.head_object("k").error().code, ErrorCode::io);
    http_.add(200);
    EXPECT_EQ(client_.head_object("k").error().code, ErrorCode::parse);
}

/// A read sends a Range header, accepts a service that ignores the range, and gives an empty
/// result for a range after the end.
TEST_F(S3ClientTest, GetObject) {
    http_.add(206, "cdef");
    auto part = client_.get_object("k", 2, 4);
    ASSERT_TRUE(part.ok());
    EXPECT_EQ(part.value(), "cdef");
    EXPECT_EQ(header_of(http_.requests.at(0), "Range"), "bytes=2-5");
    http_.add(200, "abcdefgh");
    part = client_.get_object("k", 2, 4);
    ASSERT_TRUE(part.ok());
    EXPECT_EQ(part.value(), "cdef");
    http_.add(206, "fgh");
    part = client_.get_object("k", 5);
    ASSERT_TRUE(part.ok());
    EXPECT_EQ(header_of(http_.requests.at(2), "Range"), "bytes=5-");
    http_.add(200, "all");
    part = client_.get_object("k");
    ASSERT_TRUE(part.ok());
    EXPECT_EQ(header_of(http_.requests.at(3), "Range"), "");
    http_.add(416);
    part = client_.get_object("k", 100, 10);
    ASSERT_TRUE(part.ok());
    EXPECT_TRUE(part.value().empty());
    EXPECT_TRUE(client_.get_object("k", 0, 0).value().empty());
    EXPECT_EQ(client_.get_object("k", -1).error().code, ErrorCode::invalid_argument);
}

/// A list reads the objects, the common prefixes and the token of the next page.
TEST_F(S3ClientTest, ListObjects) {
    http_.add(200,
              "<?xml version=\"1.0\" encoding=\"UTF-8\"?><ListBucketResult><Name>media</Name><Prefix>m/</Prefix>"
              "<KeyCount>2</KeyCount><MaxKeys>2</MaxKeys><IsTruncated>true</IsTruncated>"
              "<NextContinuationToken>t+1</NextContinuationToken>"
              "<Contents><Key>m/a&amp;b.flac</Key><LastModified>2009-10-12T17:50:30.000Z</LastModified>"
              "<ETag>&quot;e1&quot;</ETag><Size>10</Size><StorageClass>STANDARD</StorageClass></Contents>"
              "<Contents><Key>m/c.wav</Key><LastModified>2009-10-12T17:50:31.000Z</LastModified>"
              "<ETag>\"e2\"</ETag><Size>20</Size><StorageClass>STANDARD</StorageClass></Contents>"
              "<CommonPrefixes><Prefix>m/sub/</Prefix></CommonPrefixes></ListBucketResult>");
    auto page = client_.list_objects("m/", "t+0", "/", 2);
    ASSERT_TRUE(page.ok()) << page.error().message;
    EXPECT_EQ(http_.requests.at(0).url,
              "http://minio:9000/media?continuation-token=t%2B0&delimiter=%2F&list-type=2&max-keys=2&prefix=m%2F");
    ASSERT_EQ(page.value().objects.size(), 2U);
    EXPECT_EQ(page.value().objects[0].key, "m/a&b.flac");
    EXPECT_EQ(page.value().objects[0].etag, "\"e1\"");
    EXPECT_EQ(page.value().objects[0].size, 10);
    EXPECT_EQ(page.value().objects[1].modified_ms, 1255369831000);
    ASSERT_EQ(page.value().prefixes.size(), 1U);
    EXPECT_EQ(page.value().prefixes[0], "m/sub/");
    EXPECT_TRUE(page.value().truncated);
    EXPECT_EQ(page.value().next_token, "t+1");
    http_.add(200, "<ListBucketResult><IsTruncated>true</IsTruncated></ListBucketResult>");
    EXPECT_EQ(client_.list_objects("m/").error().code, ErrorCode::parse);
    EXPECT_EQ(client_.list_objects("m/", {}, {}, 0).error().code, ErrorCode::invalid_argument);
    http_.add(404, "<Error><Code>NoSuchBucket</Code></Error>");
    EXPECT_EQ(client_.list_objects("m/").error().code, ErrorCode::not_found);
}

/// A multipart upload starts with SHA-256 checksums, sends the parts, lists them, completes in the
/// order of the part numbers, and finds an error in a 200 answer.
TEST_F(S3ClientTest, Multipart) {
    http_.add(200,
              "<InitiateMultipartUploadResult><Bucket>media</Bucket><Key>big</Key>"
              "<UploadId>up/1</UploadId></InitiateMultipartUploadResult>");
    auto id = client_.create_multipart_upload("big");
    ASSERT_TRUE(id.ok()) << id.error().message;
    EXPECT_EQ(id.value(), "up/1");
    EXPECT_EQ(http_.requests.at(0).method, "POST");
    EXPECT_EQ(http_.requests.at(0).url, "http://minio:9000/media/big?uploads=");
    EXPECT_EQ(header_of(http_.requests.at(0), "x-amz-checksum-algorithm"), "SHA256");

    http_.add(200, "", {{"ETag", "\"p2\""}});
    auto part2 = client_.upload_part("big", "up/1", 2, "second");
    ASSERT_TRUE(part2.ok());
    EXPECT_EQ(http_.requests.at(1).url, "http://minio:9000/media/big?partNumber=2&uploadId=up%2F1");
    EXPECT_EQ(part2.value().checksum_sha256, to_base64(sha256("second")));
    EXPECT_EQ(part2.value().etag, "\"p2\"");
    EXPECT_EQ(client_.upload_part("big", "up/1", 0, "x").error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(client_.upload_part("big", "up/1", 10001, "x").error().code, ErrorCode::invalid_argument);

    http_.add(200,
              "<ListPartsResult><IsTruncated>true</IsTruncated><NextPartNumberMarker>2</NextPartNumberMarker>"
              "<Part><PartNumber>2</PartNumber><ETag>\"p2\"</ETag><Size>6</Size>"
              "<ChecksumSHA256>c2</ChecksumSHA256></Part></ListPartsResult>");
    http_.add(200,
              "<ListPartsResult><IsTruncated>false</IsTruncated>"
              "<Part><PartNumber>1</PartNumber><ETag>\"p1\"</ETag><Size>5</Size></Part></ListPartsResult>");
    auto parts = client_.list_parts("big", "up/1");
    ASSERT_TRUE(parts.ok()) << parts.error().message;
    ASSERT_EQ(parts.value().size(), 2U);
    EXPECT_EQ(parts.value()[0].number, 1);
    EXPECT_EQ(parts.value()[1].checksum_sha256, "c2");
    EXPECT_EQ(http_.requests.at(3).url, "http://minio:9000/media/big?part-number-marker=2&uploadId=up%2F1");

    http_.add(200, "<CompleteMultipartUploadResult><ETag>\"all-2\"</ETag></CompleteMultipartUploadResult>");
    auto done = client_.complete_multipart_upload("big", "up/1", {part2.value(), parts.value()[0]});
    ASSERT_TRUE(done.ok()) << done.error().message;
    EXPECT_EQ(done.value().etag, "\"all-2\"");
    EXPECT_EQ(done.value().size, 11);
    const auto& body = http_.requests.at(4).body;
    EXPECT_LT(body.find("<PartNumber>1</PartNumber>"), body.find("<PartNumber>2</PartNumber>"));
    EXPECT_NE(body.find("<ETag>&quot;p2&quot;</ETag><ChecksumSHA256>" + to_base64(sha256("second"))),
              std::string::npos);

    http_.add(200, "<?xml version=\"1.0\"?>\n<Error><Code>InternalError</Code></Error>");
    EXPECT_EQ(client_.complete_multipart_upload("big", "up/1", parts.value()).error().code, ErrorCode::io);
    EXPECT_EQ(client_.complete_multipart_upload("big", "up/1", {}).error().code, ErrorCode::invalid_argument);

    http_.add(204);
    EXPECT_TRUE(client_.abort_multipart_upload("big", "up/1").ok());
    EXPECT_EQ(http_.requests.back().method, "DELETE");
    http_.add(404, "<Error><Code>NoSuchUpload</Code></Error>");
    EXPECT_EQ(client_.abort_multipart_upload("big", "up/1").error().code, ErrorCode::not_found);
}

/// The list of uploads reads each page.
TEST_F(S3ClientTest, ListUploads) {
    http_.add(200,
              "<ListMultipartUploadsResult><IsTruncated>true</IsTruncated><NextKeyMarker>a</NextKeyMarker>"
              "<NextUploadIdMarker>u1</NextUploadIdMarker><Upload><Key>a</Key><UploadId>u1</UploadId>"
              "<Initiated>2009-10-12T17:50:30.000Z</Initiated></Upload></ListMultipartUploadsResult>");
    http_.add(200,
              "<ListMultipartUploadsResult><IsTruncated>false</IsTruncated><Upload><Key>b</Key>"
              "<UploadId>u2</UploadId><Initiated>2009-10-12T17:50:31.000Z</Initiated></Upload>"
              "</ListMultipartUploadsResult>");
    auto uploads = client_.list_multipart_uploads("p/");
    ASSERT_TRUE(uploads.ok()) << uploads.error().message;
    ASSERT_EQ(uploads.value().size(), 2U);
    EXPECT_EQ(uploads.value()[0].initiated_ms, 1255369830000);
    EXPECT_EQ(uploads.value()[1].upload_id, "u2");
    EXPECT_EQ(http_.requests.at(0).url, "http://minio:9000/media?prefix=p%2F&uploads=");
    EXPECT_EQ(http_.requests.at(1).url,
              "http://minio:9000/media?key-marker=a&prefix=p%2F&upload-id-marker=u1&uploads=");
}

/// Delete accepts a missing object; copy sends the source and keeps the metadata.
TEST_F(S3ClientTest, DeleteAndCopy) {
    http_.add(204);
    EXPECT_TRUE(client_.delete_object("k").ok());
    http_.add(404);
    EXPECT_TRUE(client_.delete_object("k").ok());
    http_.add(403);
    EXPECT_EQ(client_.delete_object("k").error().code, ErrorCode::io);
    http_.add(200,
              "<CopyObjectResult><LastModified>2009-10-12T17:50:30.000Z</LastModified>"
              "<ETag>\"c\"</ETag></CopyObjectResult>");
    auto copy = client_.copy_object("a b/src", "dst");
    ASSERT_TRUE(copy.ok()) << copy.error().message;
    EXPECT_EQ(copy.value().etag, "\"c\"");
    EXPECT_EQ(copy.value().key, "dst");
    EXPECT_EQ(header_of(http_.requests.back(), "x-amz-copy-source"), "/media/a%20b/src");
    EXPECT_EQ(header_of(http_.requests.back(), "x-amz-metadata-directive"), "COPY");
    http_.add(200, "<Error><Code>SlowDown</Code></Error>");
    EXPECT_EQ(client_.copy_object("a", "b").error().code, ErrorCode::io);
}

/// Create bucket accepts a bucket of the same account, and sends the region outside us-east-1.
TEST_F(S3ClientTest, CreateBucket) {
    http_.add(409, "<Error><Code>BucketAlreadyOwnedByYou</Code></Error>");
    EXPECT_TRUE(client_.create_bucket().ok());
    EXPECT_EQ(http_.requests.at(0).url, "http://minio:9000/media");
    EXPECT_TRUE(http_.requests.at(0).body.empty());
    S3Client other(http_, S3Location{"http://minio:9000", "eu-west-1", "media", true}, Credentials{"id", "secret", ""},
                   test_options());
    http_.add(409, "<Error><Code>BucketAlreadyExists</Code></Error>");
    EXPECT_EQ(other.create_bucket().error().code, ErrorCode::conflict);
    EXPECT_NE(http_.requests.at(1).body.find("<LocationConstraint>eu-west-1</LocationConstraint>"), std::string::npos);
}

/// A service without the checksum headers and the If-None-Match condition: the client sends no
/// checksum header, still signs the SHA-256 of the body, and reads the key before a conditional write.
TEST(S3Client, CompatibleServices) {
    FakeHttp http;
    S3Location location{"https://s3.example.net", "auto", "media", true};
    location.checksums = false;
    location.conditional_writes = false;
    S3Client client(http, location, Credentials{"id", "secret", ""}, test_options());
    PutOptions options;
    options.if_none_match = true;
    http.add(404);
    http.add(200, "", {{"ETag", "\"e\""}});
    ASSERT_TRUE(client.put_object("k", "body", options).ok());
    ASSERT_EQ(http.requests.size(), 2U);
    EXPECT_EQ(http.requests[0].method, "HEAD");
    const auto& put = http.requests[1];
    EXPECT_EQ(header_of(put, "x-amz-checksum-sha256"), "");
    EXPECT_EQ(header_of(put, "If-None-Match"), "");
    EXPECT_EQ(header_of(put, "x-amz-content-sha256"), to_hex(sha256("body")));
    EXPECT_NE(header_of(put, "Authorization").find("/auto/s3/aws4_request"), std::string::npos);
    http.add(200, "", {{"Content-Length", "4"}});
    EXPECT_EQ(client.put_object("k", "body", options).error().code, ErrorCode::conflict);
    EXPECT_EQ(http.requests.size(), 3U);

    http.add(200, "<InitiateMultipartUploadResult><UploadId>u</UploadId></InitiateMultipartUploadResult>");
    ASSERT_TRUE(client.create_multipart_upload("k", options).ok());
    EXPECT_EQ(header_of(http.requests.back(), "x-amz-checksum-algorithm"), "");
    EXPECT_EQ(header_of(http.requests.back(), "If-None-Match"), "");
    http.add(200, "", {{"ETag", "\"p\""}});
    auto part = client.upload_part("k", "u", 1, "x");
    ASSERT_TRUE(part.ok());
    EXPECT_TRUE(part.value().checksum_sha256.empty());
    EXPECT_EQ(header_of(http.requests.back(), "x-amz-checksum-sha256"), "");
    http.add(200, "<CompleteMultipartUploadResult><ETag>\"a\"</ETag></CompleteMultipartUploadResult>");
    ASSERT_TRUE(client.complete_multipart_upload("k", "u", {part.value()}).ok());
    EXPECT_EQ(http.requests.back().body.find("ChecksumSHA256"), std::string::npos);
}

/// Without keys, no request leaves the client.
TEST(S3Client, NoKeys) {
    FakeHttp http;
    S3Client client(http, S3Location{"http://minio:9000", "us-east-1", "media", true}, Credentials{}, test_options());
    EXPECT_EQ(client.head_object("k").error().code, ErrorCode::invalid_argument);
    EXPECT_TRUE(http.requests.empty());
}

}  // namespace
}  // namespace dc::object
