// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The web server with Drogon. This is the only file of core that uses Drogon.

#include <deckcast/base/block_digest.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/server/certificate.hpp>
#include <deckcast/server/server.hpp>

#include <drogon/WebSocketController.h>
#include <drogon/drogon.h>
#include <openssl/rand.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <future>
#include <system_error>
#include <thread>
#include <utility>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace dc::server {

namespace {

using drogon::HttpRequestPtr;
using drogon::HttpResponse;
using drogon::HttpResponsePtr;

/// Drogon can run only one time in a process. True after the first server.
std::atomic<bool> framework_used{false};

/// Larger bodies go to a temporary file and not to memory.
constexpr usize max_memory_body = usize{1} << 20U;

/// The largest message of a live connection.
constexpr usize max_live_message = usize{256} << 10U;

/// The longest time that the framework can need to open the port.
constexpr std::chrono::seconds start_timeout{15};

#ifdef _WIN32
using SocketHandle = SOCKET;
using AddressLength = int;
constexpr SocketHandle no_socket = INVALID_SOCKET;
#else
using SocketHandle = int;
using AddressLength = socklen_t;
constexpr SocketHandle no_socket = -1;
#endif

/// A TCP socket to test a port. The destructor closes it.
class TestSocket {
public:
    /// Makes a socket for the kind of the address.
    explicit TestSocket(const trantor::InetAddress& address)
        : address_(address),
          length_(address.isIpV6() ? sizeof(sockaddr_in6) : sizeof(sockaddr_in)),
          handle_(::socket(address.family(), SOCK_STREAM, 0)) {}

    /// Closes the socket.
    ~TestSocket() {
        if (handle_ == no_socket) {
            return;
        }
#ifdef _WIN32
        ::closesocket(handle_);
#else
        ::close(handle_);
#endif
    }

    TestSocket(const TestSocket&) = delete;
    TestSocket& operator=(const TestSocket&) = delete;

    /// Opens the port and gives its number, which the system selects for port 0. Gives 0 for a port that is not free.
    [[nodiscard]] u16 listen() const {
        const int on = 1;
#ifdef _WIN32
        // Windows permits two sockets on one port with SO_REUSEADDR, so this test asks for the only use.
        constexpr int option = SO_EXCLUSIVEADDRUSE;
#else
        constexpr int option = SO_REUSEADDR;  // The same as the framework: a closed server does not keep the port.
#endif
        (void)::setsockopt(handle_, SOL_SOCKET, option, reinterpret_cast<const char*>(&on), sizeof on);
        sockaddr_in6 bound{};  // Large enough for both kinds. The port is at the same place in both.
        AddressLength size = sizeof bound;
        const bool open = ::bind(handle_, address_.getSockAddr(), length_) == 0 && ::listen(handle_, 1) == 0 &&
                          ::getsockname(handle_, reinterpret_cast<sockaddr*>(&bound), &size) == 0;
        return open ? ntohs(bound.sin6_port) : u16{0};
    }

    /// Tells if a server accepts connections on the address.
    [[nodiscard]] bool connect() const { return ::connect(handle_, address_.getSockAddr(), length_) == 0; }

private:
    trantor::InetAddress address_;
    AddressLength length_;
    SocketHandle handle_;
};

/// Selects the port. The framework ends the program when it cannot open the port, so this function tests it first. It
/// also replaces port 0, because the framework opens one socket for each thread, and they need the same port.
Result<trantor::InetAddress> select_port(const trantor::InetAddress& address) {
    const u16 port = TestSocket(address).listen();
    if (port == 0) {
        return fail(ErrorCode::conflict, "Cannot listen on " + address.toIpPort() +
                                             ". A different program uses the port, or this computer does not have the "
                                             "address.");
    }
    return trantor::InetAddress(address.toIp(), port, address.isIpV6());
}

/// Waits until the framework accepts connections. Its threads open the port after its start.
bool wait_for_port(const trantor::InetAddress& address) {
    trantor::InetAddress target = address;
    if (address.toIp() == "0.0.0.0" || address.toIp() == "::") {
        target = trantor::InetAddress(address.isIpV6() ? "::1" : "127.0.0.1", address.toPort(), address.isIpV6());
    }
    const auto end = std::chrono::steady_clock::now() + start_timeout;
    while (!TestSocket(target).connect()) {
        if (std::chrono::steady_clock::now() > end) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return true;
}

/// A folder for large bodies that only this user can read. The destructor removes it.
class SpoolFolder {
public:
    /// Makes no folder.
    SpoolFolder() = default;

    /// Removes the folder and its files.
    ~SpoolFolder() {
        if (!path_.empty()) {
            std::error_code ignored;
            std::filesystem::remove_all(path_, ignored);
        }
    }

    SpoolFolder(const SpoolFolder&) = delete;
    SpoolFolder& operator=(const SpoolFolder&) = delete;

    /// Makes the folder with a random name, so that a different user cannot make it first.
    Result<void> make() {
        std::array<u8, 16> bytes{};
        std::error_code error;
        const auto parent = std::filesystem::temp_directory_path(error);
        if (error || RAND_bytes(bytes.data(), static_cast<int>(bytes.size())) != 1) {
            return fail(ErrorCode::io, "The system has no folder for temporary files.");
        }
        const auto path = parent / ("deckcast-server-" + to_hex(bytes));
        if (!std::filesystem::create_directory(path, error)) {
            return fail(ErrorCode::io, "Cannot make the folder " + path_to_utf8(path) + ".");
        }
        path_ = path;
        std::filesystem::permissions(path, std::filesystem::perms::owner_all, error);
        if (error) {
            return fail(ErrorCode::io, "Cannot protect the folder " + path_to_utf8(path) + ".");
        }
        return {};
    }

    /// Gives the folder.
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

/// Tells if a GET request arrived as HEAD. Drogon 1.8 cannot tell it, but it removes the body of the reply.
template <class Request>
bool is_head(const Request& request) {
    if constexpr (requires { request.isHead(); }) {
        return request.isHead();
    } else {
        return false;
    }
}

/// Copies a request. The body stays in the memory of the framework, which the owner keeps. plain_port is the second
/// port, or 0.
HttpRequest from_drogon(const HttpRequestPtr& in, u16 plain_port) {
    HttpRequest out;
    out.method = is_head(*in) ? "HEAD" : in->getMethodString();
    out.path = in->getOriginalPath();
    out.query = in->query();
    out.address = in->peerAddr().toIp();
    out.plain = plain_port != 0 && in->localAddr().toPort() == plain_port;
    out.headers.reserve(in->headers().size());
    for (const auto& [name, value] : in->headers()) {  // The names have lower-case letters.
        out.headers.emplace_back(name, value);
    }
    // Drogon takes the cookies out of the headers. Put them back, so that a handler sees what the browser sent.
    std::string cookies;
    for (const auto& [name, value] : in->cookies()) {
        cookies.append(cookies.empty() ? "" : "; ").append(name).append("=").append(value);
    }
    if (!cookies.empty()) {
        out.headers.emplace_back("cookie", std::move(cookies));
    }
    out.body = std::string_view(in->bodyData(), in->bodyLength());
    out.owner = in;
    return out;
}

/// Makes the response of the framework.
HttpResponsePtr to_drogon(const HttpReply& reply) {
    HttpResponsePtr out;
    if (reply.file) {
        const FilePart& part = *reply.file;
        out = HttpResponse::newFileResponse(path_to_utf8(part.path), static_cast<usize>(part.offset),
                                            static_cast<usize>(part.length), false);
        if (out->statusCode() == drogon::k404NotFound) {
            return to_drogon(HttpReply::error(fail(ErrorCode::not_found, "The file does not exist.")));
        }
    } else {
        out = HttpResponse::newHttpResponse();
        out->setBody(reply.body);
    }
    out->setStatusCode(static_cast<drogon::HttpStatusCode>(reply.status));
    if (reply.content_type.empty()) {
        out->setContentTypeCode(drogon::CT_NONE);
    } else {
        out->setContentTypeString(reply.content_type);
    }
    // A browser must not guess a type, for example run a text file as a script.
    out->addHeader("X-Content-Type-Options", "nosniff");
    for (const auto& [name, value] : reply.headers) {
        out->addHeader(name, value);
    }
    return out;
}

/// How often the server asks a live connection for a sign of life, and how long it waits for one.
constexpr std::chrono::seconds ping_every{10};
constexpr std::chrono::seconds longest_silence{30};

/// The network side of a live connection.
class DrogonTransport final : public LiveTransport {
public:
    /// Keeps the connection.
    explicit DrogonTransport(drogon::WebSocketConnectionPtr connection) : connection_(std::move(connection)) {}

    /// Gives the message to the thread of the connection.
    void send(std::string_view message) override {
        if (connection_->connected()) {
            connection_->send(message.data(), message.size());
        }
    }

    /// Sends the close frame.
    void close(u16 code, std::string_view why) override {
        connection_->shutdown(static_cast<drogon::CloseCode>(code), std::string(why));
    }

private:
    drogon::WebSocketConnectionPtr connection_;
};

/// The server with Drogon. The framework runs on a thread of this object.
class DrogonServer final : public HttpServer {
public:
    using HttpServer::live_ended;
    using HttpServer::live_heard;
    using HttpServer::live_message;
    using HttpServer::live_opened;

    /// Keeps the API. open() starts the framework.
    DrogonServer(Api api, ServerOptions options, trantor::InetAddress address)
        : HttpServer(std::move(api), std::move(options)), address_(std::move(address)) {}

    /// Sends the open replies, then closes the port.
    ~DrogonServer() override {
        stop();
        finish_requests();
        if (thread_.joinable()) {
            drogon::app().quit();
            thread_.join();
        }
    }

    DrogonServer(const DrogonServer&) = delete;
    DrogonServer& operator=(const DrogonServer&) = delete;

    /// Gives the port that the system selected, also when the setting is 0.
    [[nodiscard]] u16 port() const noexcept override { return port_; }

    /// Gives the second port.
    [[nodiscard]] u16 plain_port() const noexcept override { return plain_port_; }

protected:
    /// Sets the framework up, starts its thread and waits until the port is open.
    [[nodiscard]] Result<void> open() override {
        auto selected = select_port(address_);
        if (!selected) {
            return selected.error();
        }
        if (!options().plain.path.empty()) {
            const auto opened = select_plain_port(selected.value());
            if (!opened) {
                return opened.error();
            }
            plain_port_ = opened.value();
        }
        if (auto made = spool_.make(); !made) {
            return made;
        }
        if (framework_used.exchange(true)) {
            return fail(ErrorCode::conflict, "This process had a web server before. It can have only one.");
        }
        address_ = selected.value();
        set_up();
        std::promise<void> ready;
        auto opened = ready.get_future();
        thread_ = std::thread([&ready] {
            drogon::app().getLoop()->queueInLoop([&ready] { ready.set_value(); });
            drogon::app().run();
        });
        opened.wait();
        if (!wait_for_port(address_) ||
            (plain_port_ != 0 && !wait_for_port({address_.toIp(), plain_port_, address_.isIpV6()}))) {
            return fail(ErrorCode::io, "The web server did not open its port.");
        }
        port_ = address_.toPort();
        return {};
    }

private:
    /// Selects the second port. A different program can have the port of the settings, so the system then selects one.
    [[nodiscard]] Result<u16> select_plain_port(const trantor::InetAddress& main) const {
        for (const u16 wanted : {options().plain.port, u16{0}}) {
            if (wanted == main.toPort()) {
                continue;
            }
            if (const auto found = select_port({main.toIp(), wanted, main.isIpV6()});
                found && found.value().toPort() != main.toPort()) {
                return found.value().toPort();
            }
        }
        return fail(ErrorCode::conflict, "No port is free for the page with plain HTTP.");
    }

    /// Gives the settings and the one request function to the framework.
    void set_up() {
        const ServerSettings& s = options().settings;
        auto& app = drogon::app();
        app.setLogLevel(trantor::Logger::kWarn);
        app.addListener(address_.toIp(), address_.toPort(), !s.tls_cert.empty(), path_to_utf8(s.tls_cert),
                        path_to_utf8(s.tls_key));
        if (plain_port_ != 0) {
            app.addListener(address_.toIp(), plain_port_, false);
        }
        app.setThreadNum(s.io_threads);
        app.setClientMaxBodySize(static_cast<usize>(max_body()));
        app.setClientMaxMemoryBodySize(max_memory_body);
        app.setUploadPath(path_to_utf8(spool_.path()));
        app.setServerHeaderField(options().name);
        if (options().end_on_signals) {
            app.setTermSignalHandler([this] { end(); });
            app.setIntSignalHandler([this] { end(); });
        } else {
            app.disableSigtermHandling();
        }
        app.registerNewConnectionAdvice(
            [this](const trantor::InetAddress&, const trantor::InetAddress&) { return running(); });
        // This function answers each request that is not for a live route, so the routes, the file server and the views
        // of the framework never run.
        app.registerPreRoutingAdvice([this](const HttpRequestPtr& request, drogon::AdviceCallback&& callback,
                                            drogon::AdviceChainCallback&& go_on) {
            // A live connection to the second port gets the answer of handle(), which is 404.
            if (is_live(request) && request->localAddr().toPort() != plain_port_) {
                go_on();
                return;
            }
            handle(from_drogon(request, plain_port_),
                   [callback = std::move(callback)](const HttpReply& reply) { callback(to_drogon(reply)); });
        });
        set_up_live();
        // The file server is on by default. Turn it off also, in case a new version changes the order.
        app.setFileTypes({});
        app.setImplicitPageEnable(false);
    }

    /// Tells if a request opens a live connection. Drogon 1.8 does not ask before it opens one, and 1.9 does.
    [[nodiscard]] bool is_live(const HttpRequestPtr& request) const {
        return !request->getHeader("sec-websocket-key").empty() &&
               std::ranges::find(live_routes(), request->path(), &LiveRoute::path) != live_routes().end();
    }

    /// Connects the live routes.
    void set_up_live();

    trantor::InetAddress address_;
    SpoolFolder spool_;
    std::thread thread_;
    u16 port_{0};
    u16 plain_port_{0};
};

/// Gives the events of the live connections to the server. The framework calls it on its network threads.
class LiveController final : public drogon::WebSocketController<LiveController, false> {
public:
    /// Keeps the server, which lives as long as the framework runs.
    explicit LiveController(DrogonServer& server) : server_(server) {}

    /// Starts a session and keeps it with the connection.
    void handleNewConnection(const HttpRequestPtr& request, const drogon::WebSocketConnectionPtr& connection) override {
        connection->setPingMessage("", ping_every);
        connection->setContext(server_.live_opened(from_drogon(request, server_.plain_port()),
                                                   std::make_shared<DrogonTransport>(connection)));
    }

    /// Gives a text message to the session.
    void handleNewMessage(const drogon::WebSocketConnectionPtr& connection, std::string&& message,
                          const drogon::WebSocketMessageType& type) override {
        const auto session = connection->getContext<LiveSession>();
        if (!session) {
            return;
        }
        if (type == drogon::WebSocketMessageType::Text) {
            server_.live_message(session, std::move(message));
        } else {
            DrogonServer::live_heard(session);
        }
    }

    /// Ends the session.
    void handleConnectionClosed(const drogon::WebSocketConnectionPtr& connection) override {
        if (const auto session = connection->getContext<LiveSession>()) {
            server_.live_ended(session);
        }
        connection->clearContext();
    }

    /// The framework needs this function. The paths come from the API.
    static void initPathRouting() {}

private:
    DrogonServer& server_;
};

/// The framework finds the controller by its class name.
void DrogonServer::set_up_live() {
    if (live_routes().empty()) {
        return;
    }
    auto& app = drogon::app();
    app.registerController(std::make_shared<LiveController>(*this));
    for (const LiveRoute& route : live_routes()) {
        app.registerWebSocketController(route.path, LiveController::classTypeName());
    }
    app.setClientMaxWebSocketMessageSize(max_live_message);
    app.getLoop()->runEvery(std::chrono::duration<f64>(ping_every).count() / 2, [this] {
        close_live(CloseCode::away, "The connection gave no sign of life.", longest_silence);
    });
}

}  // namespace

/// This build has Drogon.
bool has_web_server() noexcept {
    return true;
}

/// Checks all that can make the framework end the program.
Result<std::unique_ptr<HttpServer>> make_web_server(Api api, ServerOptions options) {
    const ServerSettings& s = options.settings;
    if (auto checked = check_settings(s); !checked) {
        return checked.error();
    }
    if (auto routes = api.router.check(); !routes) {
        return routes.error();
    }
    if (!s.tls_cert.empty()) {
        if (auto certificate = check_certificate(s); !certificate) {
            return certificate.error();
        }
        // Without this test, the framework writes a line to the log and sends the tokens as plain text.
        if (!drogon::app().supportSSL()) {
            return fail(ErrorCode::unsupported, "The web framework of this build has no TLS.");
        }
    }
    const std::string ip = s.listen == "localhost" ? "127.0.0.1" : s.listen;
    trantor::InetAddress address(ip, s.port, ip.find(':') != std::string::npos);
    // The framework uses all the addresses of the computer when it cannot read the address.
    if (address.isUnspecified()) {
        return fail(ErrorCode::invalid_argument, "The address \"" + s.listen + "\" is not an IP address.");
    }
    return std::unique_ptr<HttpServer>(new DrogonServer(std::move(api), std::move(options), std::move(address)));
}

}  // namespace dc::server
