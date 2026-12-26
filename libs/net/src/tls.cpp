// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// TLS with OpenSSL. OpenSSL reads and writes memory buffers, and the socket moves their bytes. Thus the timeouts of
/// the socket also apply to TLS.

#include "tls.hpp"

#include <deckcast/base/block_digest.hpp>
#include <deckcast/base/crypto.hpp>

#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <array>
#include <chrono>
#include <utility>

namespace dc::net {

namespace {

using detail::Socket;
using detail::Stream;

using Context = std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)>;
using Session = std::unique_ptr<SSL, decltype(&SSL_free)>;

/// Makes an error with the last text of OpenSSL.
Error tls_error(const std::string& what) {
    const unsigned long code = ERR_get_error();
    ERR_clear_error();
    const char* reason = code != 0 ? ERR_reason_error_string(code) : nullptr;
    return Error{ErrorCode::io, what + (reason != nullptr ? std::string(": ") + reason : std::string()) + "."};
}

/// Loads the certificates of the trusted issuers.
bool load_issuers(SSL_CTX* context, const std::string& ca_bundle) {
    if (!ca_bundle.empty()) {
        return SSL_CTX_load_verify_locations(context, ca_bundle.c_str(), nullptr) == 1;
    }
#if defined(_WIN32) && OPENSSL_VERSION_NUMBER >= 0x30200000L
    if (SSL_CTX_load_verify_store(context, "org.openssl.winstore://") == 1) {
        return true;
    }
#elif defined(__APPLE__)
    if (SSL_CTX_load_verify_locations(context, "/etc/ssl/cert.pem", nullptr) == 1) {
        return true;
    }
#endif
    return SSL_CTX_set_default_verify_paths(context) == 1;
}

/// Gives the fingerprint of the key of the server, or an empty text.
std::string server_key_of(const SSL* session) {
    const std::unique_ptr<X509, decltype(&X509_free)> certificate(SSL_get1_peer_certificate(session), X509_free);
    if (!certificate) {
        return {};
    }
    unsigned char* der = nullptr;
    const int size = i2d_X509_PUBKEY(X509_get_X509_PUBKEY(certificate.get()), &der);
    if (size <= 0) {
        return {};
    }
    const std::string fingerprint =
        to_hex(sha256(std::string_view(reinterpret_cast<const char*>(der), static_cast<usize>(size))));
    OPENSSL_free(der);
    return fingerprint;
}

/// TLS over a socket.
class TlsStream final : public Stream {
public:
    /// Takes the socket and the session. The session owns its two buffers.
    TlsStream(Socket socket, Session session, BIO* in, BIO* out) noexcept
        : socket_(std::move(socket)), session_(std::move(session)), in_(in), out_(out) {}

    /// Closes the connection.
    ~TlsStream() override { close(); }

    TlsStream(const TlsStream&) = delete;
    TlsStream& operator=(const TlsStream&) = delete;

    /// Does the handshake.
    Result<void> connect(u32 timeout_ms) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        while (true) {
            ERR_clear_error();
            const int done = SSL_connect(session_.get());
            const int state = SSL_get_error(session_.get(), done);
            const Error failure = done != 1 && state != SSL_ERROR_WANT_READ
                                      ? tls_error("The encrypted connection failed")
                                      : Error{ErrorCode::io, ""};
            // Send also after a failure: the server then gets the alert.
            if (auto sent = flush(); !sent) {
                return sent;
            }
            if (done == 1) {
                return {};
            }
            if (state != SSL_ERROR_WANT_READ) {
                return failure;
            }
            const auto left =
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
            auto got = left.count() > 0 ? fill(static_cast<u32>(left.count())) : Result<bool>(false);
            if (!got) {
                return got.error();
            }
            if (!got.value()) {
                return Error{ErrorCode::io, "The encrypted connection timed out."};
            }
        }
    }

    /// Encrypts the bytes and sends them.
    Result<void> send_all(std::span<const u8> data) override {
        usize written = 0;
        ERR_clear_error();
        // The buffer grows as necessary, so one call takes all the bytes.
        if (!data.empty() && SSL_write_ex(session_.get(), data.data(), data.size(), &written) != 1) {
            return tls_error("Could not send on the encrypted connection");
        }
        return flush();
    }

    /// Reads bytes that are ready, or waits for the socket.
    Result<usize> receive(std::span<u8> buffer, u32 timeout_ms) override {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        while (true) {
            usize count = 0;
            ERR_clear_error();
            if (SSL_read_ex(session_.get(), buffer.data(), buffer.size(), &count) == 1) {
                return count;
            }
            switch (SSL_get_error(session_.get(), 0)) {
                case SSL_ERROR_WANT_READ: break;
                case SSL_ERROR_ZERO_RETURN: return Error{ErrorCode::io, "The other side closed the connection."};
                default: return tls_error("Could not read from the encrypted connection");
            }
            if (auto sent = flush(); !sent) {
                return sent.error();
            }
            const auto left =
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
            auto got = fill(left.count() > 0 ? static_cast<u32>(left.count()) : 0);
            if (!got) {
                return got.error();
            }
            if (!got.value()) {
                return usize{0};
            }
        }
    }

    /// Tells if the socket is open.
    bool valid() const noexcept override { return socket_.valid(); }

    /// Tells the other side and closes the socket.
    void close() noexcept override {
        if (socket_.valid()) {
            ERR_clear_error();
            if (SSL_is_init_finished(session_.get()) == 1) {
                SSL_shutdown(session_.get());
                (void)flush();
            }
            socket_.close();
        }
    }

private:
    /// Sends what TLS wrote to its buffer.
    Result<void> flush() {
        std::array<u8, 16384> buffer{};
        while (BIO_ctrl_pending(out_) > 0) {
            const int count = BIO_read(out_, buffer.data(), static_cast<int>(buffer.size()));
            if (count <= 0) {
                break;
            }
            if (auto sent = socket_.send_all(std::span(buffer).first(static_cast<usize>(count))); !sent) {
                return sent;
            }
        }
        return {};
    }

    /// Moves bytes from the socket to the buffer of TLS. Gives false after the timeout.
    Result<bool> fill(u32 timeout_ms) {
        std::array<u8, 16384> buffer{};
        auto count = socket_.receive(buffer, timeout_ms);
        if (!count) {
            return count.error();
        }
        if (count.value() == 0) {
            return false;
        }
        if (BIO_write(in_, buffer.data(), static_cast<int>(count.value())) != static_cast<int>(count.value())) {
            return Error{ErrorCode::internal, "Out of memory for the encrypted connection."};
        }
        return true;
    }

    Socket socket_;
    Session session_;
    BIO* in_;   ///< What arrived. The session owns it.
    BIO* out_;  ///< What goes out. The session owns it.
};

}  // namespace

/// This build has OpenSSL.
bool has_tls() noexcept {
    return true;
}

/// Checks the issuer and the name during the handshake, or the key after it. The key check is safe, because the
/// handshake proves that the server has the private key, and no data of the program goes out before the check.
Result<detail::TlsConnection> detail::start_tls(Socket socket, const std::string& host, const TlsOptions& options,
                                                u32 timeout_ms) {
    const bool check_issuer = options.pinned_key.empty() && !options.any_server;
    const Context context(SSL_CTX_new(TLS_client_method()), SSL_CTX_free);
    if (!context || SSL_CTX_set_min_proto_version(context.get(), TLS1_2_VERSION) != 1) {
        return tls_error("Encrypted connections did not start");
    }
    if (check_issuer && !load_issuers(context.get(), options.ca_bundle)) {
        return tls_error("Cannot read the certificates of the trusted issuers");
    }
    SSL_CTX_set_verify(context.get(), check_issuer ? SSL_VERIFY_PEER : SSL_VERIFY_NONE, nullptr);
    Session session(SSL_new(context.get()), SSL_free);
    BIO* in = BIO_new(BIO_s_mem());
    BIO* out = BIO_new(BIO_s_mem());
    if (!session || in == nullptr || out == nullptr) {
        BIO_free(in);
        BIO_free(out);
        return tls_error("Encrypted connections did not start");
    }
    SSL_set_bio(session.get(), in, out);

    X509_VERIFY_PARAM* names = SSL_get0_param(session.get());
    const bool is_ip = X509_VERIFY_PARAM_set1_ip_asc(names, host.c_str()) == 1;
    if (!is_ip && (SSL_set1_host(session.get(), host.c_str()) != 1 ||
                   SSL_set_tlsext_host_name(session.get(), host.c_str()) != 1)) {
        return tls_error("The name of the server is not correct");
    }
    const SSL* view = session.get();
    auto stream = std::make_unique<TlsStream>(std::move(socket), std::move(session), in, out);
    if (auto connected = stream->connect(timeout_ms); !connected) {
        return connected.error();
    }
    TlsConnection connection{nullptr, server_key_of(view)};
    if (connection.server_key.empty() || (!options.pinned_key.empty() && connection.server_key != options.pinned_key)) {
        return Error{ErrorCode::io, "The server does not have the key that this program knows."};
    }
    connection.stream = std::move(stream);
    return connection;
}

}  // namespace dc::net
