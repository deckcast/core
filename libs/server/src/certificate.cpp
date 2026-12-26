// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/server/certificate.hpp>

#include <deckcast/base/block_digest.hpp>
#include <deckcast/base/crypto.hpp>
#include <deckcast/base/path.hpp>

#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <openssl/x509.h>

#include <array>
#include <fstream>
#include <iterator>
#include <memory>
#include <system_error>

namespace dc::server {

namespace {

using Certificate = std::unique_ptr<X509, decltype(&X509_free)>;
using Key = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
using Bio = std::unique_ptr<BIO, decltype(&BIO_free)>;

/// The certificate works for 30 years. The screens check the key and not the dates.
constexpr long lifetime_days = 30L * 365;

/// Reads a PEM file into a memory BIO of OpenSSL. This also works for each file name on Windows.
template <class Read>
auto read_pem(const std::filesystem::path& file, Read read) {
    std::ifstream in(file, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    const Bio bio(BIO_new_mem_buf(text.data(), static_cast<int>(text.size())), BIO_free);
    // An empty password: OpenSSL must not ask for one on the terminal.
    return read(bio.get(), nullptr, nullptr, const_cast<char*>(""));
}

/// Reads a certificate file.
Result<Certificate> read_certificate(const std::filesystem::path& file) {
    Certificate certificate(read_pem(file, PEM_read_bio_X509), X509_free);
    if (!certificate) {
        return fail(ErrorCode::invalid_argument, "Cannot read the certificate " + path_to_utf8(file) + ".");
    }
    return certificate;
}

/// Writes a new file. A secret file permits only its owner, from before the data is in it.
Result<void> write_file(const std::filesystem::path& file, BIO* data, bool secret) {
    char* text = nullptr;
    const long size = BIO_get_mem_data(data, &text);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    std::error_code error;
    if (out && secret) {
        std::filesystem::permissions(file, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
                                     error);
    }
    if (!error) {
        out.write(text, size);
        out.close();
    }
    if (error || !out) {
        std::filesystem::remove(file, error);
        return fail(ErrorCode::io, "Cannot write " + path_to_utf8(file) + ".");
    }
    return {};
}

/// Makes a certificate for a new P-256 key and signs it with this key.
Certificate make_certificate(EVP_PKEY* key, std::string_view name) {
    Certificate certificate(X509_new(), X509_free);
    std::array<u8, 16> serial{};
    if (!certificate || RAND_bytes(serial.data(), static_cast<int>(serial.size())) != 1) {
        return {nullptr, X509_free};
    }
    serial[0] = static_cast<u8>((serial[0] & 0x7fU) | 0x40U);  // The number must be positive and not start with 0.
    const std::unique_ptr<BIGNUM, decltype(&BN_free)> number(
        BN_bin2bn(serial.data(), static_cast<int>(serial.size()), nullptr), BN_free);
    X509* x = certificate.get();
    X509_NAME* subject = X509_get_subject_name(x);
    constexpr long day = 24L * 3600;
    const std::string text(name.substr(0, 64));  // The longest common name.
    const bool made =
        number && X509_set_version(x, 2) == 1 &&
        BN_to_ASN1_INTEGER(number.get(), X509_get_serialNumber(x)) != nullptr &&
        // The clock of a screen can be a little behind.
        X509_gmtime_adj(X509_getm_notBefore(x), -day) != nullptr &&
        X509_time_adj_ex(X509_getm_notAfter(x), lifetime_days, 0, nullptr) != nullptr && X509_set_pubkey(x, key) == 1 &&
        X509_NAME_add_entry_by_txt(subject, "CN", MBSTRING_UTF8, reinterpret_cast<const unsigned char*>(text.data()),
                                   static_cast<int>(text.size()), -1, 0) == 1 &&
        X509_set_issuer_name(x, subject) == 1 && X509_sign(x, key, EVP_sha256()) > 0;
    return made ? std::move(certificate) : Certificate(nullptr, X509_free);
}

}  // namespace

/// Writes the key first: a certificate with no key would look complete.
Result<void> use_own_certificate(ServerSettings& settings, const std::filesystem::path& folder, std::string_view name) {
    settings.tls_cert = folder / "server.crt";
    settings.tls_key = folder / "server.key";
    std::error_code error;
    const bool has_certificate = std::filesystem::exists(settings.tls_cert, error);
    if (has_certificate || std::filesystem::exists(settings.tls_key, error)) {
        return check_certificate(settings);
    }
    std::filesystem::create_directories(folder, error);
    const Key key(EVP_EC_gen("P-256"), EVP_PKEY_free);
    const Certificate certificate = key ? make_certificate(key.get(), name) : Certificate(nullptr, X509_free);
    const Bio key_text(BIO_new(BIO_s_mem()), BIO_free);
    const Bio certificate_text(BIO_new(BIO_s_mem()), BIO_free);
    if (!certificate || !key_text || !certificate_text ||
        PEM_write_bio_PrivateKey(key_text.get(), key.get(), nullptr, nullptr, 0, nullptr, nullptr) != 1 ||
        PEM_write_bio_X509(certificate_text.get(), certificate.get()) != 1) {
        return fail(ErrorCode::internal, "Cannot make the certificate of the server.");
    }
    if (auto written = write_file(settings.tls_key, key_text.get(), true); !written) {
        return written;
    }
    if (auto written = write_file(settings.tls_cert, certificate_text.get(), false); !written) {
        std::filesystem::remove(settings.tls_key, error);  // The next start can then make both files.
        return written;
    }
    return {};
}

/// The web framework ends the program when the files are wrong, so the server checks them first.
Result<void> check_certificate(const ServerSettings& settings) {
    const auto certificate = read_certificate(settings.tls_cert);
    if (!certificate) {
        return certificate.error();
    }
    const Key key(read_pem(settings.tls_key, PEM_read_bio_PrivateKey), EVP_PKEY_free);
    if (!key) {
        return fail(ErrorCode::invalid_argument, "Cannot read the private key " + path_to_utf8(settings.tls_key) + ".");
    }
    if (X509_check_private_key(certificate.value().get(), key.get()) != 1) {
        return fail(ErrorCode::invalid_argument, "The private key does not belong to the certificate.");
    }
    return {};
}

/// Hashes the public key in its DER form, as the clients do.
Result<std::string> key_fingerprint(const std::filesystem::path& file) {
    const auto certificate = read_certificate(file);
    if (!certificate) {
        return certificate.error();
    }
    unsigned char* der = nullptr;
    const int size = i2d_X509_PUBKEY(X509_get_X509_PUBKEY(certificate.value().get()), &der);
    if (size <= 0) {
        return fail(ErrorCode::invalid_argument, "The certificate has no public key.");
    }
    std::string out = to_hex(sha256(std::string_view(reinterpret_cast<const char*>(der), static_cast<usize>(size))));
    OPENSSL_free(der);
    return out;
}

}  // namespace dc::server
