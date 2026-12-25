// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/client/server_link.hpp>
#include <deckcast/net/http.hpp>
#include <deckcast/server/server.hpp>

#include <gtest/gtest.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509v3.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <utility>

#include "sample_api.hpp"

namespace dc::server {
namespace {

/// A file in the folder for temporary files that the destructor removes.
class TempFile {
public:
    /// Takes a name that only one test uses, because ctest can run more than one test at the same time.
    explicit TempFile(const std::string& name) : path(std::filesystem::temp_directory_path() / name) {}

    /// Removes the file.
    ~TempFile() {
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
    }

    TempFile(const TempFile&) = delete;
    TempFile& operator=(const TempFile&) = delete;

    /// Replaces the contents.
    void write(std::string_view text) const {
        std::ofstream(path, std::ios::binary).write(text.data(), static_cast<std::streamsize>(text.size()));
    }

    std::filesystem::path path;  ///< The file.
};

/// Writes the text of a memory BIO to a file and frees the BIO.
void write_bio(BIO* bio, const TempFile& file) {
    char* data = nullptr;
    const auto size = BIO_get_mem_data(bio, &data);
    file.write(std::string_view(data, static_cast<usize>(size)));
    BIO_free(bio);
}

/// Makes a certificate for 127.0.0.1 that signs itself, and its key.
void make_certificate(const TempFile& cert_file, const TempFile& key_file) {
    EVP_PKEY* key = EVP_EC_gen("P-256");
    X509* cert = X509_new();
    X509_set_version(cert, 2);
    ASN1_INTEGER_set(X509_get_serialNumber(cert), 1);
    X509_gmtime_adj(X509_getm_notBefore(cert), -3600);
    X509_gmtime_adj(X509_getm_notAfter(cert), 3600);
    X509_set_pubkey(cert, key);
    X509_NAME* name = X509_NAME_new();
    X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("DeckCast test"), -1,
                               -1, 0);
    X509_set_subject_name(cert, name);
    X509_set_issuer_name(cert, name);
    X509_NAME_free(name);
    X509V3_CTX context;
    X509V3_set_ctx(&context, cert, cert, nullptr, nullptr, 0);
    for (const auto& [id, value] :
         {std::pair{NID_subject_alt_name, "IP:127.0.0.1"}, std::pair{NID_basic_constraints, "critical,CA:TRUE"}}) {
        X509_EXTENSION* extension = X509V3_EXT_conf_nid(nullptr, &context, id, value);
        X509_add_ext(cert, extension, -1);
        X509_EXTENSION_free(extension);
    }
    X509_sign(cert, key, EVP_sha256());
    BIO* bio = BIO_new(BIO_s_mem());
    PEM_write_bio_X509(bio, cert);
    write_bio(bio, cert_file);
    bio = BIO_new(BIO_s_mem());
    PEM_write_bio_PrivateKey(bio, key, nullptr, nullptr, 0, nullptr, nullptr);
    write_bio(bio, key_file);
    X509_free(cert);
    EVP_PKEY_free(key);
}

/// Sends a request with a new client.
Result<net::HttpResponse> send(const std::string& method, const std::string& url, const std::string& token = {},
                               std::string body = {}, const std::string& ca_bundle = {}) {
    net::CurlClientOptions options;
    options.user_agent = "deckcast-test";
    options.ca_bundle = ca_bundle;
    net::HttpRequest request;
    request.method = method;
    request.url = url;
    request.body = std::move(body);
    if (!token.empty()) {
        request.headers.emplace_back("Authorization", "Bearer " + token);
    }
    return net::make_curl_client(options)->send(request);
}

/// The one web server of this process. The framework can run only one time, so one test uses it for all the checks.
/// ctest starts a new process for each test.
class WebServer : public ::testing::Test {
protected:
    /// Starts a server, or skips the test.
    void start(ServerOptions options) {
        if (!has_web_server()) {
            GTEST_SKIP() << "This build has no web server.";
        }
        Api api = test::sample_api(tokens_);
        api.router.add({"GET", "/api/v1/file", "read", file_handler_});
        auto made = make_web_server(std::move(api), std::move(options));
        if (!made && made.error().code == ErrorCode::unsupported) {
            GTEST_SKIP() << made.error().message;  // The Drogon package of Debian and Ubuntu has no TLS.
        }
        ASSERT_TRUE(made.ok()) << made.error().message;
        const auto started = made.value()->start();
        if (!started && started.error().code == ErrorCode::conflict) {
            GTEST_SKIP() << started.error().message;
        }
        ASSERT_TRUE(started.ok()) << started.error().message;
        server_ = std::move(made).value();
    }

    /// Gives the address of a path.
    [[nodiscard]] std::string url(const std::string& path, const std::string& scheme = "http") const {
        return scheme + "://127.0.0.1:" + std::to_string(server_->port()) + path;
    }

    test::TestTokens tokens_;  ///< The tokens.
    /// The handler of /api/v1/file.
    Handler file_handler_{[](const Caller&, const HttpRequest&) { return HttpReply::empty(); }};
    std::unique_ptr<HttpServer> server_;  ///< The server.
};

/// The rules of the server work over the network.
TEST_F(WebServer, Requests) {
    const TempFile file("dc_web_server_requests.bin");
    file.write("0123456789");
    file_handler_ = [&file](const Caller&, const HttpRequest& request) {
        HttpReply reply;
        reply.content_type = "audio/flac";
        reply.file = FilePart{request.query == "missing" ? file.path / "none" : file.path};
        if (request.query == "part") {
            reply.status = 206;
            reply.file->offset = 2;
            reply.file->length = 3;
            reply.headers.emplace_back("Content-Range", "bytes 2-4/10");
        }
        return reply;
    };
    start({});
    if (!server_) {
        return;
    }
    EXPECT_GT(server_->port(), 0);

    // The link of a program works with the server.
    client::ServerLink link({true, url(""), tokens_.reader}, net::make_curl_client({}));
    EXPECT_EQ(link.check(), client::LinkState::online) << link.message();
    EXPECT_EQ(link.message(), "test 1");
    EXPECT_EQ(link.send({"POST", "/items", "{}", {{"Content-Type", "application/json"}}}).error().message,
              "The role of the caller does not permit this.");

    const auto item = send("GET", url("/api/v1/items/3?x=1"), tokens_.reader).value();
    EXPECT_EQ(item.body, "\"Reader 3\"");
    EXPECT_EQ(item.header("Content-Type"), "application/json");
    EXPECT_EQ(item.header("X-Content-Type-Options"), "nosniff");
    EXPECT_EQ(send("GET", url("/api/v1/items/3")).value().header("WWW-Authenticate"), "Bearer");
    EXPECT_EQ(send("OPTIONS", url("/api/v1/items")).value().header("Allow"), "POST");
    const auto head = send("HEAD", url("/api/v1/status")).value();
    EXPECT_EQ(head.status, 200);
    EXPECT_EQ(head.body, "");

    // The file server of the framework is off: a path outside the API never gives a file.
    for (const char* path : {"/", "/CMakeCache.txt", "/index.html", "/api/v1/%2e%2e/CMakeCache.txt"}) {
        EXPECT_EQ(send("GET", url(path)).value().status, 404) << path;
    }

    const auto whole = send("GET", url("/api/v1/file"), tokens_.reader).value();
    EXPECT_EQ(whole.body, "0123456789");
    EXPECT_EQ(whole.header("Content-Type"), "audio/flac");
    const auto part = send("GET", url("/api/v1/file?part"), tokens_.reader).value();
    EXPECT_EQ(part.status, 206);
    EXPECT_EQ(part.body, "234");
    EXPECT_EQ(send("GET", url("/api/v1/file?missing"), tokens_.reader).value().status, 404);

    // A second server cannot start: not on the same port, and not in the same process.
    ServerOptions same;
    same.settings.port = server_->port();
    EXPECT_EQ(make_web_server({}, same).value()->start().error().code, ErrorCode::conflict);
    EXPECT_EQ(make_web_server({}, {}).value()->start().error().code, ErrorCode::conflict);

    // Off refuses all, and on accepts again on the same port.
    server_->stop();
    const auto off = send("GET", url("/api/v1/status"));
    EXPECT_TRUE(!off.ok() || off.value().status == 503);
    ASSERT_TRUE(server_->start().ok());
    EXPECT_EQ(send("GET", url("/api/v1/status")).value().status, 200);
}

/// A body goes to the handler from memory and from a temporary file, and a body over the limit does not.
TEST_F(WebServer, Bodies) {
    ServerOptions options;
    options.settings.max_body_bytes = u64{4} << 20U;
    start(std::move(options));
    if (!server_) {
        return;
    }
    for (const usize size : {usize{0}, usize{100}, usize{3} << 20U}) {
        const auto reply = send("POST", url("/api/v1/items"), tokens_.admin, std::string(size, 'x'));
        ASSERT_TRUE(reply.ok()) << reply.error().message;
        EXPECT_EQ(reply.value().body, std::to_string(size) + " 5");
    }
    // The framework can close the connection before the client sent all the data.
    const auto large = send("POST", url("/api/v1/items"), tokens_.admin, std::string(usize{5} << 20U, 'x'));
    EXPECT_TRUE(!large.ok() || large.value().status == 413);
}

/// With a certificate, the server accepts only encrypted connections, and the client checks the certificate.
TEST_F(WebServer, Tls) {
    const TempFile cert("dc_web_server_tls_cert.pem");
    const TempFile key("dc_web_server_tls_key.pem");
    make_certificate(cert, key);
    ServerOptions options;
    options.settings.tls_cert = cert.path;
    options.settings.tls_key = key.path;
    start(std::move(options));
    if (!server_) {
        return;
    }
    const auto known = send("GET", url("/api/v1/status", "https"), "", "", cert.path.string());
    ASSERT_TRUE(known.ok()) << known.error().message;
    EXPECT_EQ(known.value().status, 200);
    EXPECT_FALSE(send("GET", url("/api/v1/status", "https")).ok());
    EXPECT_FALSE(send("GET", url("/api/v1/status")).ok());
}

/// Settings that the framework would answer with the end of the program give an error.
TEST(WebServerSettings, Mistakes) {
    if (!has_web_server()) {
        EXPECT_EQ(make_web_server({}, {}).error().code, ErrorCode::unsupported);
        GTEST_SKIP() << "This build has no web server.";
    }
    ServerOptions options;
    options.settings.listen = "0.0.0.0";
    EXPECT_FALSE(make_web_server({}, options).ok());
    options.settings.listen = "127.0.0.example";
    EXPECT_EQ(make_web_server({}, options).error().message, "The address \"127.0.0.example\" is not an IP address.");

    const TempFile cert("dc_web_server_mistakes_cert.pem");
    const TempFile key("dc_web_server_mistakes_key.pem");
    const TempFile other("dc_web_server_mistakes_other.pem");
    make_certificate(cert, other);
    make_certificate(cert, key);
    options = {};
    options.settings.tls_cert = cert.path;
    options.settings.tls_key = key.path;
    const auto correct = make_web_server({}, options);
    EXPECT_TRUE(correct.ok() || correct.error().code == ErrorCode::unsupported);
    for (const auto& [cert_file, key_file] : {std::pair{cert.path, other.path}, std::pair{cert.path, cert.path},
                                              std::pair{std::filesystem::path("/no/file.pem"), key.path}}) {
        options.settings.tls_cert = cert_file;
        options.settings.tls_key = key_file;
        EXPECT_EQ(make_web_server({}, options).error().code, ErrorCode::invalid_argument);
    }
}

}  // namespace
}  // namespace dc::server
