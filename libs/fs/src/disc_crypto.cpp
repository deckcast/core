// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "disc_crypto.hpp"

#include "text_codec.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>

#if DC_FS_HAVE_OPENSSL
#include <openssl/evp.h>
#endif

namespace dc::fs {

namespace detail {

/// The cipher context of OpenSSL.
struct AesCbc::Context {
#if DC_FS_HAVE_OPENSSL
    /// Makes an empty context.
    Context() : cipher(EVP_CIPHER_CTX_new()) {}
    /// Releases the context and its key.
    ~Context() { EVP_CIPHER_CTX_free(cipher); }
    Context(const Context&) = delete;
    Context& operator=(const Context&) = delete;

    EVP_CIPHER_CTX* cipher;
#endif
    bool ready{false};
};

/// Sets the cipher and the key one time.
AesCbc::AesCbc(const DiscKey& key, Mode mode) : context_(std::make_unique<Context>()) {
#if DC_FS_HAVE_OPENSSL
    context_->ready =
        context_->cipher != nullptr && EVP_CipherInit_ex(context_->cipher, EVP_aes_128_cbc(), nullptr, key.data(),
                                                         nullptr, mode == Mode::encrypt ? 1 : 0) == 1;
#else
    (void)key;
    (void)mode;
#endif
}

/// The context releases the key.
AesCbc::~AesCbc() = default;
/// Moves the context.
AesCbc::AesCbc(AesCbc&&) noexcept = default;
AesCbc& AesCbc::operator=(AesCbc&&) noexcept = default;

/// Sets only the IV, then processes the bytes in one call.
bool AesCbc::run(const AesIv& iv, std::span<const u8> in, std::span<u8> out) {
#if DC_FS_HAVE_OPENSSL
    int written = 0;
    return context_->ready && in.size() == out.size() && in.size() % iv.size() == 0 &&
           EVP_CipherInit_ex(context_->cipher, nullptr, nullptr, nullptr, iv.data(), -1) == 1 &&
           EVP_CIPHER_CTX_set_padding(context_->cipher, 0) == 1 &&
           EVP_CipherUpdate(context_->cipher, out.data(), &written, in.data(), static_cast<int>(in.size())) == 1 &&
           static_cast<usize>(written) == in.size();
#else
    (void)iv;
    (void)in;
    (void)out;
    return false;
#endif
}

/// One block of AES-CBC.
DiscKey ticket_key(std::span<const u8> ticket, const DiscKey& common) {
    AesIv iv{};
    std::copy_n(ticket.begin() + 0x1DC, 8, iv.begin());
    DiscKey key{};
    (void)AesCbc(common, AesCbc::Mode::decrypt).run(iv, ticket.subspan(0x1BF, key.size()), key);
    return key;
}

}  // namespace detail

/// Two digits for each byte.
std::optional<DiscKey> parse_disc_key(std::string_view text) {
    text = detail::trim(text);
    if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        text.remove_prefix(2);
    }
    DiscKey key{};
    if (text.size() != key.size() * 2) {
        return std::nullopt;
    }
    /// Gives the value of a digit, or 16.
    const auto digit = [](char c) -> u32 {
        const char upper = detail::ascii_upper(c);
        if (c >= '0' && c <= '9') {
            return static_cast<u32>(c - '0');
        }
        return upper >= 'A' && upper <= 'F' ? static_cast<u32>(upper - 'A') + 10U : 16U;
    };
    for (usize i = 0; i < key.size(); ++i) {
        const u32 high = digit(text[i * 2]);
        const u32 low = digit(text[i * 2 + 1]);
        if (high > 15 || low > 15) {
            return std::nullopt;
        }
        key[i] = static_cast<u8>(high << 4U | low);
    }
    return key;
}

/// A file of 16 bytes is one key. Other files are text.
Result<std::vector<DiscKey>> read_disc_keys(const std::filesystem::path& file) {
    constexpr usize kMaxBytes = usize{1} << 20U;
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "The key file cannot be opened");
    }
    std::string bytes(kMaxBytes, '\0');
    in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    bytes.resize(static_cast<usize>(in.gcount()));
    std::vector<DiscKey> keys;
    if (bytes.size() == DiscKey{}.size()) {
        std::copy(bytes.begin(), bytes.end(), keys.emplace_back().begin());
        return keys;
    }
    for (std::string_view rest = bytes; !rest.empty();) {
        const auto end = rest.find_first_of("\r\n");
        std::string_view line = rest.substr(0, end);
        rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
        line = line.substr(0, line.find_first_of("#;"));
        if (const auto equal = line.rfind('='); equal != std::string_view::npos) {
            line.remove_prefix(equal + 1);
        }
        if (const auto key = parse_disc_key(line)) {
            keys.push_back(*key);
        }
    }
    if (keys.empty()) {
        return fail(ErrorCode::parse, "The key file has no key of 16 bytes or 32 hexadecimal digits");
    }
    return keys;
}

/// The build option.
bool disc_decryption_available() noexcept {
    return DC_FS_HAVE_OPENSSL != 0;
}

}  // namespace dc::fs
