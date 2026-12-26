// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/net/http.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#if defined(_WIN32)

/// The loopback server of these tests uses POSIX sockets. Windows uses the same libcurl code.
TEST(CurlClient, NeedsPosixSockets) {
    GTEST_SKIP() << "The loopback test server uses POSIX sockets";
}

#else

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

namespace dc::net {
namespace {

using namespace std::chrono_literals;

#if defined(MSG_NOSIGNAL)
constexpr int send_flags = MSG_NOSIGNAL;  // A closed connection gives an error, not SIGPIPE.
#else
constexpr int send_flags = 0;  // macOS: SO_NOSIGPIPE on each connection.
#endif

/// Gives the body of the /range path: 5000 bytes of the letters a to z.
std::string range_body() {
    std::string body(5000, ' ');
    for (usize i = 0; i < body.size(); ++i) {
        body[i] = static_cast<char>('a' + i % 26);
    }
    return body;
}

/// Reads a whole file as text, or gives an empty text.
std::string read_text(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// Writes text to a file.
void write_text(const std::filesystem::path& file, const std::string& text) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << text;
}

/// A small HTTP/1.1 server on 127.0.0.1 for the tests. It answers each connection once and closes it.
/// Paths: /hello (200 with a header), /redirect (302 to /hello), /big (2000 bytes), /echo (the
/// method, the request body and the User-Agent), /slow (waits 0.5 s), /range (range_body(), with
/// Range requests of the form "bytes=N-").
class LoopbackServer {
public:
    /// Opens the socket on a free port and starts the server thread.
    LoopbackServer() {
        socket_ = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = 0;
        ok_ = socket_ >= 0 && ::bind(socket_, reinterpret_cast<sockaddr*>(&address), sizeof address) == 0 &&
              ::listen(socket_, 8) == 0;
        socklen_t length = sizeof address;
        if (ok_ && ::getsockname(socket_, reinterpret_cast<sockaddr*>(&address), &length) == 0) {
            port_ = ntohs(address.sin_port);
        }
        if (ok_) {
            thread_ = std::thread([this] { run(); });
        }
    }

    /// Stops the server thread and closes the socket.
    ~LoopbackServer() {
        stop_ = true;
        if (thread_.joinable()) {
            // A connection wakes the accept() call, so that the thread sees the stop flag.
            const int wake = ::socket(AF_INET, SOCK_STREAM, 0);
            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            address.sin_port = htons(static_cast<u16>(port_));
            if (wake >= 0) {
                (void)::connect(wake, reinterpret_cast<sockaddr*>(&address), sizeof address);
                ::close(wake);
            }
            thread_.join();
        }
        if (socket_ >= 0) {
            ::close(socket_);
        }
    }

    LoopbackServer(const LoopbackServer&) = delete;
    LoopbackServer& operator=(const LoopbackServer&) = delete;

    /// Tells if the server listens.
    [[nodiscard]] bool ok() const noexcept { return ok_ && port_ != 0; }

    /// Gives the URL of a path on the server.
    [[nodiscard]] std::string url(const std::string& path) const {
        return "http://127.0.0.1:" + std::to_string(port_) + path;
    }

private:
    /// Accepts connections until the server stops.
    void run() {
        while (!stop_) {
            const int client = ::accept(socket_, nullptr, nullptr);
            if (client < 0) {
                return;
            }
#if defined(SO_NOSIGPIPE)
            const int on = 1;
            ::setsockopt(client, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
            serve(client);
            ::close(client);
        }
    }

    /// Reads one request and writes the response.
    void serve(int client) {
        std::string request;
        char buffer[4096];
        usize header_end = std::string::npos;
        usize body_length = 0;
        while (true) {
            if (header_end != std::string::npos && request.size() >= header_end + 4 + body_length) {
                break;
            }
            const auto count = ::recv(client, buffer, sizeof buffer, 0);
            if (count <= 0) {
                return;
            }
            request.append(buffer, static_cast<usize>(count));
            if (header_end == std::string::npos) {
                header_end = request.find("\r\n\r\n");
                if (header_end != std::string::npos) {
                    body_length = static_cast<usize>(std::atoi(header_value(request, "Content-Length").c_str()));
                }
            }
        }
        const std::string method = request.substr(0, request.find(' '));
        const auto path_start = request.find(' ') + 1;
        const std::string path = request.substr(path_start, request.find(' ', path_start) - path_start);
        const std::string body = request.substr(header_end + 4, body_length);

        std::string response;
        if (path == "/hello") {
            response = reply(200, "X-Test: yes\r\nContent-Type: text/plain\r\n", "hello");
        } else if (path == "/redirect") {
            response = reply(302, "Location: /hello\r\n", "");
        } else if (path == "/big") {
            response = reply(200, "", std::string(2000, 'x'));
        } else if (path == "/echo") {
            response = reply(200, "",
                             method + "|" + body + "|" + header_value(request, "User-Agent") + "|" +
                                 header_value(request, "X-Custom"));
        } else if (path == "/range") {
            const std::string full = range_body();
            const std::string range = header_value(request, "Range");
            if (range.starts_with("bytes=")) {
                const auto from = static_cast<usize>(std::atoll(range.c_str() + 6));
                if (from >= full.size()) {
                    response = reply(416, "", "");
                } else {
                    response = reply(206,
                                     "Content-Range: bytes " + std::to_string(from) + "-" +
                                         std::to_string(full.size() - 1) + "/" + std::to_string(full.size()) + "\r\n",
                                     full.substr(from));
                }
            } else {
                response = reply(200, "", full);
            }
        } else if (path == "/slow") {
            std::this_thread::sleep_for(500ms);
            response = reply(200, "", "late");
        } else {
            response = reply(404, "", "missing");
        }
        usize sent = 0;
        while (sent < response.size()) {
            const auto count = ::send(client, response.data() + sent, response.size() - sent, send_flags);
            if (count <= 0) {
                return;
            }
            sent += static_cast<usize>(count);
        }
    }

    /// Gives the value of a request header, or an empty string. The name must match exactly.
    static std::string header_value(const std::string& request, const std::string& name) {
        const std::string key = "\r\n" + name + ": ";
        const auto start = request.find(key);
        if (start == std::string::npos) {
            return {};
        }
        const auto value = start + key.size();
        return request.substr(value, request.find("\r\n", value) - value);
    }

    /// Makes a complete response.
    static std::string reply(int status, const std::string& headers, const std::string& body) {
        return "HTTP/1.1 " + std::to_string(status) +
               " X\r\nConnection: close\r\nContent-Length: " + std::to_string(body.size()) + "\r\n" + headers + "\r\n" +
               body;
    }

    int socket_{-1};
    int port_{0};
    bool ok_{false};
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

/// Makes a client for the tests. The loopback server must not go through a proxy.
std::unique_ptr<HttpClient> test_client(usize max_body = 64U << 20U) {
    ::setenv("no_proxy", "127.0.0.1,localhost", 1);
    ::setenv("NO_PROXY", "127.0.0.1,localhost", 1);
    CurlClientOptions options;
    options.user_agent = "DeckCast-Test/1.0";
    options.max_body = max_body;
    return make_curl_client(options);
}

/// A GET gives the status, the headers and the body.
TEST(CurlClient, GetsABody) {
    LoopbackServer server;
    ASSERT_TRUE(server.ok());
    auto client = test_client();
    HttpRequest request;
    request.url = server.url("/hello");
    const auto response = client->send(request);
    ASSERT_TRUE(response.ok()) << response.error().message;
    EXPECT_EQ(response.value().status, 200);
    EXPECT_EQ(response.value().body, "hello");
    EXPECT_EQ(response.value().header("x-test"), "yes");
    EXPECT_EQ(response.value().header("Content-Type"), "text/plain");
}

/// A client for the local network goes to the server and not to the proxy of the environment.
TEST(CurlClient, GoesAroundAProxy) {
    LoopbackServer server;
    ASSERT_TRUE(server.ok());
    HttpRequest request;
    request.url = server.url("/hello");
    ::unsetenv("no_proxy");
    ::unsetenv("NO_PROXY");
    ::setenv("http_proxy", "http://127.0.0.1:1", 1);
    CurlClientOptions options;
    EXPECT_FALSE(make_curl_client(options)->send(request).ok());
    options.use_proxy = false;
    EXPECT_TRUE(make_curl_client(options)->send(request).ok());
    ::unsetenv("http_proxy");
}

/// A redirect is followed; the headers and the URL are those of the last response.
TEST(CurlClient, FollowsRedirects) {
    LoopbackServer server;
    ASSERT_TRUE(server.ok());
    auto client = test_client();
    HttpRequest request;
    request.url = server.url("/redirect");
    const auto response = client->send(request);
    ASSERT_TRUE(response.ok()) << response.error().message;
    EXPECT_EQ(response.value().status, 200);
    EXPECT_EQ(response.value().body, "hello");
    EXPECT_EQ(response.value().final_url, server.url("/hello"));
    EXPECT_EQ(response.value().header("Location"), "");
}

/// A POST sends the body and the headers; the client sends its User-Agent.
TEST(CurlClient, PostsABody) {
    LoopbackServer server;
    ASSERT_TRUE(server.ok());
    auto client = test_client();
    HttpRequest request;
    request.method = "POST";
    request.url = server.url("/echo");
    request.body = "a=1&b=2";
    request.headers.emplace_back("X-Custom", "value");
    const auto response = client->send(request);
    ASSERT_TRUE(response.ok()) << response.error().message;
    EXPECT_EQ(response.value().body, "POST|a=1&b=2|DeckCast-Test/1.0|value");
}

/// An error status is a response, not a failure.
TEST(CurlClient, GivesErrorStatuses) {
    LoopbackServer server;
    ASSERT_TRUE(server.ok());
    auto client = test_client();
    HttpRequest request;
    request.url = server.url("/nothing");
    const auto response = client->send(request);
    ASSERT_TRUE(response.ok());
    EXPECT_EQ(response.value().status, 404);
}

/// A body larger than the limit is an io failure.
TEST(CurlClient, LimitsTheBodySize) {
    LoopbackServer server;
    ASSERT_TRUE(server.ok());
    auto client = test_client(1000);
    HttpRequest request;
    request.url = server.url("/big");
    const auto response = client->send(request);
    ASSERT_FALSE(response.ok());
    EXPECT_EQ(response.error().code, ErrorCode::io);
}

/// A timeout and a closed port are io failures; an empty URL is refused.
TEST(CurlClient, ReportsConnectionFailures) {
    LoopbackServer server;
    ASSERT_TRUE(server.ok());
    auto client = test_client();
    HttpRequest slow;
    slow.url = server.url("/slow");
    slow.timeout = 100ms;
    const auto timed_out = client->send(slow);
    ASSERT_FALSE(timed_out.ok());
    EXPECT_EQ(timed_out.error().code, ErrorCode::io);

    HttpRequest closed;
    closed.url = "http://127.0.0.1:1/";
    const auto refused = client->send(closed);
    ASSERT_FALSE(refused.ok());
    EXPECT_EQ(refused.error().code, ErrorCode::io);

    EXPECT_EQ(client->send(HttpRequest{}).error().code, ErrorCode::invalid_argument);
}

}  // namespace
/// Gives an empty folder for the download tests.
std::filesystem::path download_folder(const std::string& name) {
    const auto dir = std::filesystem::temp_directory_path() / ("dc_net_download_" + name);
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    return dir;
}

/// A download writes the body to the file and leaves no ".part" file.
TEST(CurlDownload, WritesTheFile) {
    LoopbackServer server;
    ASSERT_TRUE(server.ok());
    auto client = test_client(100);  // The body limit of send() does not apply to downloads.
    const auto dir = download_folder("writes");
    HttpRequest request;
    request.url = server.url("/big");
    u64 last = 0;
    DownloadOptions options;
    options.progress = [&](u64 received, u64) {
        last = received;
        return true;
    };
    const auto result = client->download(request, dir / "big.bin", options);
    ASSERT_TRUE(result.ok()) << result.error().message;
    EXPECT_EQ(result.value().status, 200);
    EXPECT_EQ(result.value().bytes, 2000U);
    EXPECT_EQ(last, 2000U);
    EXPECT_EQ(read_text(dir / "big.bin"), std::string(2000, 'x'));
    EXPECT_FALSE(std::filesystem::exists(part_file(dir / "big.bin")));
    std::filesystem::remove_all(dir);
}

/// A ".part" file continues with a range request. The first bytes come from the ".part" file.
TEST(CurlDownload, ResumesAPartFile) {
    LoopbackServer server;
    ASSERT_TRUE(server.ok());
    auto client = test_client();
    const auto dir = download_folder("resume");
    write_text(part_file(dir / "r.bin"), std::string(1000, 'Z'));
    HttpRequest request;
    request.url = server.url("/range");
    const auto result = client->download(request, dir / "r.bin");
    ASSERT_TRUE(result.ok()) << result.error().message;
    EXPECT_EQ(result.value().status, 206);
    EXPECT_EQ(result.value().resumed_from, 1000U);
    EXPECT_EQ(result.value().bytes, 5000U);
    EXPECT_EQ(read_text(dir / "r.bin"), std::string(1000, 'Z') + range_body().substr(1000));
    std::filesystem::remove_all(dir);
}

/// A server that ignores the range sends the whole file, which replaces the ".part" file. A ".part"
/// file that is longer than the file starts again from the start.
TEST(CurlDownload, StartsAgainWithoutRange) {
    LoopbackServer server;
    ASSERT_TRUE(server.ok());
    auto client = test_client();
    const auto dir = download_folder("again");
    write_text(part_file(dir / "big.bin"), std::string(500, 'Z'));
    HttpRequest request;
    request.url = server.url("/big");
    auto result = client->download(request, dir / "big.bin");
    ASSERT_TRUE(result.ok()) << result.error().message;
    EXPECT_EQ(result.value().resumed_from, 0U);
    EXPECT_EQ(read_text(dir / "big.bin"), std::string(2000, 'x'));

    write_text(part_file(dir / "r.bin"), std::string(6000, 'Z'));
    request.url = server.url("/range");
    result = client->download(request, dir / "r.bin");
    ASSERT_TRUE(result.ok()) << result.error().message;
    EXPECT_EQ(read_text(dir / "r.bin"), range_body());
    std::filesystem::remove_all(dir);
}

/// A missing file gives not_found and leaves no file. A stop keeps the ".part" file.
TEST(CurlDownload, FailsAndStops) {
    LoopbackServer server;
    ASSERT_TRUE(server.ok());
    auto client = test_client();
    const auto dir = download_folder("fails");
    HttpRequest request;
    request.url = server.url("/nothing");
    auto result = client->download(request, dir / "n.bin");
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().code, ErrorCode::not_found);
    EXPECT_FALSE(std::filesystem::exists(dir / "n.bin"));
    EXPECT_FALSE(std::filesystem::exists(part_file(dir / "n.bin")));

    request.url = server.url("/range");
    DownloadOptions options;
    options.progress = [](u64, u64) { return false; };
    result = client->download(request, dir / "r.bin", options);
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().code, ErrorCode::conflict);
    EXPECT_FALSE(std::filesystem::exists(dir / "r.bin"));
    EXPECT_TRUE(std::filesystem::exists(part_file(dir / "r.bin")));
    std::filesystem::remove_all(dir);
}

}  // namespace dc::net

#endif
