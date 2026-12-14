// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "dmg_store.hpp"

#include <deckcast/base/path.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <mutex>
#include <optional>
#include <random>
#include <string>

#if DC_FS_HAVE_OPENSSL
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#endif

namespace dc::fs::dmg {

namespace {

/// The size of the footer of an encrypted container of version 1.
constexpr usize kV1FooterBytes = 1276;
/// The PBKDF2 algorithm identifier of CDSA (CSSM_ALGID_PKCS5_PBKDF2).
constexpr u32 kAlgPbkdf2 = 103;
/// Triple DES with three keys (CSSM_ALGID_3DES_3KEY_EDE).
constexpr u32 kAlg3des = 17;
/// AES (CSSM_ALGID_AES).
constexpr u32 kAlgAes = 0x80000001;
/// The key protector type of a password (CSSM_APPLE_UNLOCK_TYPE_KEY_DIRECT).
constexpr u32 kUnlockPassword = 1;
/// The fixed first IV of the key unwrap of version 1 (RFC 3217).
constexpr std::array<u8, 8> kUnwrapIv{0x4a, 0xdd, 0xa2, 0x2c, 0x79, 0xe8, 0x21, 0x05};
/// The offset of the encrypted data in a container of version 2 that encrypt_store() writes.
constexpr u64 kV2DataOffset = 122368;
/// The block size of a container that encrypt_store() writes.
constexpr u32 kWriteBlockBytes = 512;

/// Reads a big-endian value of n bytes.
u64 be(const u8* p, usize n) noexcept {
    u64 v = 0;
    for (usize i = 0; i < n; ++i) {
        v = (v << 8U) | p[i];
    }
    return v;
}

/// Writes a big-endian value of n bytes.
void put(u8* p, u64 v, usize n) noexcept {
    for (usize i = 0; i < n; ++i) {
        p[n - 1 - i] = static_cast<u8>(v >> (8U * i));
    }
}

/// A store over a file. Reads are serialized, so one store can serve more than one reader.
class FileStore final : public ByteStore {
public:
    /// Keeps the open file and its size.
    FileStore(std::ifstream file, u64 size, std::filesystem::path path)
        : file_(std::move(file)), size_(size), path_(std::move(path)) {}

    /// Gives the file size.
    [[nodiscard]] u64 size() const noexcept override { return size_; }

    /// Reads from the file.
    Result<void> read(u64 offset, std::span<u8> out) override {
        if (offset > size_ || out.size() > size_ - offset) {
            return fail(ErrorCode::invalid_argument, "The read is past the end of " + path_to_utf8(path_));
        }
        const std::lock_guard lock(mutex_);
        file_.clear();
        file_.seekg(static_cast<std::streamoff>(offset));
        file_.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
        if (static_cast<usize>(file_.gcount()) != out.size()) {
            return fail(ErrorCode::io, "Cannot read " + path_to_utf8(path_) + " at byte " + std::to_string(offset));
        }
        return {};
    }

private:
    std::ifstream file_;
    u64 size_;
    std::filesystem::path path_;
    std::mutex mutex_;
};

/// A store over bytes in memory.
class MemoryStore final : public ByteStore {
public:
    /// Keeps the bytes.
    explicit MemoryStore(std::vector<u8> bytes) : bytes_(std::move(bytes)) {}

    /// Gives the number of bytes.
    [[nodiscard]] u64 size() const noexcept override { return bytes_.size(); }

    /// Copies the bytes.
    Result<void> read(u64 offset, std::span<u8> out) override {
        if (offset > bytes_.size() || out.size() > bytes_.size() - offset) {
            return fail(ErrorCode::invalid_argument, "The read is past the end of the data");
        }
        std::memcpy(out.data(), bytes_.data() + offset, out.size());
        return {};
    }

private:
    std::vector<u8> bytes_;
};

/// A part of another store.
class SliceStore final : public ByteStore {
public:
    /// Keeps the store and the part.
    SliceStore(std::shared_ptr<ByteStore> store, u64 offset, u64 size)
        : store_(std::move(store)), offset_(offset), size_(size) {}

    /// Gives the size of the part.
    [[nodiscard]] u64 size() const noexcept override { return size_; }

    /// Reads from the store, after the offset of the part.
    Result<void> read(u64 offset, std::span<u8> out) override {
        if (offset > size_ || out.size() > size_ - offset) {
            return fail(ErrorCode::invalid_argument, "The read is past the end of the data");
        }
        return store_->read(offset_ + offset, out);
    }

private:
    std::shared_ptr<ByteStore> store_;
    u64 offset_;
    u64 size_;
};

/// Stores one after the other.
class ConcatStore final : public ByteStore {
public:
    /// Keeps the parts and the offset where each starts.
    explicit ConcatStore(std::vector<std::shared_ptr<ByteStore>> parts) : parts_(std::move(parts)) {
        for (const auto& p : parts_) {
            starts_.push_back(size_);
            size_ += p->size();
        }
    }

    /// Gives the sum of the sizes.
    [[nodiscard]] u64 size() const noexcept override { return size_; }

    /// Reads from each part that the range touches.
    Result<void> read(u64 offset, std::span<u8> out) override {
        if (offset > size_ || out.size() > size_ - offset) {
            return fail(ErrorCode::invalid_argument, "The read is past the end of the data");
        }
        usize done = 0;
        while (done < out.size()) {
            const u64 at = offset + done;
            const auto it = std::upper_bound(starts_.begin(), starts_.end(), at);
            const auto i = static_cast<usize>(it - starts_.begin()) - 1;
            const u64 inside = at - starts_[i];
            const auto n = static_cast<usize>(std::min<u64>(out.size() - done, parts_[i]->size() - inside));
            if (auto r = parts_[i]->read(inside, out.subspan(done, n)); !r.ok()) {
                return r;
            }
            done += n;
        }
        return {};
    }

private:
    std::vector<std::shared_ptr<ByteStore>> parts_;
    std::vector<u64> starts_;
    u64 size_{0};
};

#if DC_FS_HAVE_OPENSSL

/// Frees an OpenSSL cipher context.
struct CipherFree {
    /// Calls EVP_CIPHER_CTX_free().
    void operator()(EVP_CIPHER_CTX* c) const noexcept { EVP_CIPHER_CTX_free(c); }
};
using Cipher = std::unique_ptr<EVP_CIPHER_CTX, CipherFree>;

/// Gives the OpenSSL CBC cipher of a CDSA algorithm and key size, or nullptr.
const EVP_CIPHER* cbc_cipher(u32 algorithm, u32 key_bits) noexcept {
    if (algorithm == kAlg3des && key_bits == 192) {
        return EVP_des_ede3_cbc();
    }
    if (algorithm == kAlgAes && key_bits == 128) {
        return EVP_aes_128_cbc();
    }
    if (algorithm == kAlgAes && key_bits == 192) {
        return EVP_aes_192_cbc();
    }
    if (algorithm == kAlgAes && key_bits == 256) {
        return EVP_aes_256_cbc();
    }
    return nullptr;
}

/// Runs a CBC cipher over data. With padding, PKCS #7 padding is added or removed. Gives nullopt when the
/// padding is not valid, which is the usual sign of a wrong key.
std::optional<std::vector<u8>> run_cbc(const EVP_CIPHER* cipher, std::span<const u8> key, std::span<const u8> iv,
                                       std::span<const u8> in, bool encrypt, bool padding) {
    const Cipher c(EVP_CIPHER_CTX_new());
    std::vector<u8> full_iv(static_cast<usize>(EVP_CIPHER_get_iv_length(cipher)), 0);
    std::copy_n(iv.begin(), std::min(iv.size(), full_iv.size()), full_iv.begin());
    if (!c || EVP_CipherInit_ex(c.get(), cipher, nullptr, key.data(), full_iv.data(), encrypt ? 1 : 0) != 1) {
        return std::nullopt;
    }
    EVP_CIPHER_CTX_set_padding(c.get(), padding ? 1 : 0);
    std::vector<u8> out(in.size() + 32);
    int n = 0;
    int end = 0;
    if (EVP_CipherUpdate(c.get(), out.data(), &n, in.data(), static_cast<int>(in.size())) != 1 ||
        EVP_CipherFinal_ex(c.get(), out.data() + n, &end) != 1) {
        return std::nullopt;
    }
    out.resize(static_cast<usize>(n + end));
    return out;
}

/// Gives the PBKDF2-HMAC-SHA1 key of a password.
std::vector<u8> pbkdf2(std::string_view password, std::span<const u8> salt, u32 iterations, usize bytes) {
    std::vector<u8> key(bytes);
    PKCS5_PBKDF2_HMAC_SHA1(password.data(), static_cast<int>(password.size()), salt.data(),
                           static_cast<int>(salt.size()), static_cast<int>(iterations), static_cast<int>(bytes),
                           key.data());
    return key;
}

#endif

/// The keys and the data area of an unlocked container.
struct Keys {
    std::vector<u8> aes;   ///< The key of the data blocks.
    std::vector<u8> hmac;  ///< The HMAC-SHA1 key that gives the IV of each block.
    u32 block_bytes{0};    ///< The size of a block.
    u64 data_offset{0};    ///< The first byte of the data in the container.
    u64 data_size{0};      ///< The bytes of plain data.
    u64 band_blocks{0};    ///< Not 0: the IV numbers start again at 0 in each band of this many blocks.
};

#if DC_FS_HAVE_OPENSSL

/// The decrypted data of a container: each block is AES-CBC with the IV HMAC-SHA1(key, block number).
class EncryptedStore final : public ByteStore {
public:
    /// Keeps the store of encrypted blocks and the keys. With holes, a block of zeros stays zeros: hdiutil leaves
    /// the unused parts of a sparse image or a sparse bundle as zeros.
    EncryptedStore(std::shared_ptr<ByteStore> store, Keys keys, bool holes)
        : store_(std::move(store)),
          keys_(std::move(keys)),
          holes_(holes),
          cipher_(keys_.aes.size() == 16 ? EVP_aes_128_cbc() : EVP_aes_256_cbc()) {}

    /// Gives the bytes of plain data.
    [[nodiscard]] u64 size() const noexcept override { return keys_.data_size; }

    /// Decrypts each block that the range touches.
    Result<void> read(u64 offset, std::span<u8> out) override {
        if (offset > keys_.data_size || out.size() > keys_.data_size - offset) {
            return fail(ErrorCode::invalid_argument, "The read is past the end of the encrypted data");
        }
        const std::lock_guard lock(mutex_);
        usize done = 0;
        while (done < out.size()) {
            const u64 at = offset + done;
            const u64 block = at / keys_.block_bytes;
            if (auto r = load(block); !r.ok()) {
                return r;
            }
            const auto inside = static_cast<usize>(at % keys_.block_bytes);
            const usize n = std::min(out.size() - done, plain_.size() - inside);
            std::memcpy(out.data() + done, plain_.data() + inside, n);
            done += n;
        }
        return {};
    }

private:
    /// Decrypts one block into plain_, unless it is there already.
    Result<void> load(u64 block) {
        if (loaded_ == block) {
            return {};
        }
        loaded_ = std::numeric_limits<u64>::max();
        std::vector<u8> cipher_bytes(keys_.block_bytes, 0);
        const u64 at = keys_.data_offset + block * keys_.block_bytes;
        const u64 have = at < store_->size() ? std::min<u64>(keys_.block_bytes, store_->size() - at) : 0;
        if (have > 0) {
            if (auto r = store_->read(at, std::span<u8>(cipher_bytes).first(static_cast<usize>(have))); !r.ok()) {
                return r;
            }
        }
        if (holes_ && std::all_of(cipher_bytes.begin(), cipher_bytes.end(), [](u8 b) { return b == 0; })) {
            plain_.assign(keys_.block_bytes, 0);
            loaded_ = block;
            return {};
        }
        std::array<u8, 4> number{};
        put(number.data(), keys_.band_blocks != 0 ? block % keys_.band_blocks : block, 4);
        std::array<u8, EVP_MAX_MD_SIZE> mac{};
        unsigned mac_bytes = 0;
        HMAC(EVP_sha1(), keys_.hmac.data(), static_cast<int>(keys_.hmac.size()), number.data(), number.size(),
             mac.data(), &mac_bytes);
        auto plain = run_cbc(cipher_, keys_.aes, std::span<const u8>(mac.data(), 16), cipher_bytes, false, false);
        if (!plain) {
            return fail(ErrorCode::parse, "Cannot decrypt block " + std::to_string(block) + " of the disk image");
        }
        plain_ = std::move(*plain);
        loaded_ = block;
        return {};
    }

    std::shared_ptr<ByteStore> store_;
    Keys keys_;
    bool holes_;
    const EVP_CIPHER* cipher_;
    std::mutex mutex_;
    u64 loaded_{std::numeric_limits<u64>::max()};
    std::vector<u8> plain_;
};

/// Unwraps the keys of a version 1 footer: 3DES with the fixed IV, the bytes reversed, then 3DES with the IV in
/// front of them (RFC 3217). The key data starts after 4 bytes.
std::optional<std::vector<u8>> unwrap_v1(std::span<const u8> kek, std::span<const u8> wrapped) {
    auto first = run_cbc(EVP_des_ede3_cbc(), kek, kUnwrapIv, wrapped, false, true);
    if (!first || first->size() < 16) {
        return std::nullopt;
    }
    std::reverse(first->begin(), first->end());
    auto second = run_cbc(EVP_des_ede3_cbc(), kek, std::span<const u8>(first->data(), 8),
                          std::span<const u8>(first->data() + 8, first->size() - 8), false, true);
    if (!second || second->size() < 4) {
        return std::nullopt;
    }
    return std::vector<u8>(second->begin() + 4, second->end());
}

/// Reads the keys of a version 1 container from its footer.
Result<Keys> unlock_v1(ByteStore& store, std::string_view password) {
    std::array<u8, kV1FooterBytes> f{};
    if (auto r = store.read(store.size() - kV1FooterBytes, f); !r.ok()) {
        return r.error();
    }
    const auto kdf = static_cast<u32>(be(&f[40], 4));
    const auto iterations = static_cast<u32>(be(&f[48], 4));
    const auto salt_bytes = static_cast<usize>(be(&f[52], 4));
    const auto kek_bits = static_cast<u32>(be(&f[32], 4));
    const auto block_bits = static_cast<u32>(be(&f[100], 4));
    const auto dek_bytes = static_cast<usize>(be(&f[136], 4));
    const auto mac_bytes = static_cast<usize>(be(&f[436], 4));
    if (kdf != kAlgPbkdf2 || kek_bits != 192 || salt_bytes > 32 || dek_bytes > 256 || mac_bytes > 256 ||
        (block_bits != 128 && block_bits != 256)) {
        return fail(ErrorCode::unsupported, "The encrypted disk image uses a key protector that Dub does not know");
    }
    const auto kek = pbkdf2(password, std::span<const u8>(&f[56], salt_bytes), iterations, 24);
    auto dek = unwrap_v1(kek, std::span<const u8>(&f[140], dek_bytes));
    auto mac = unwrap_v1(kek, std::span<const u8>(&f[440], mac_bytes));
    if (!dek || !mac || dek->size() < block_bits / 8 || mac->size() < 20) {
        return fail(ErrorCode::invalid_argument, "The password of the disk image is wrong");
    }
    Keys k;
    k.aes.assign(dek->begin(), dek->begin() + static_cast<std::ptrdiff_t>(block_bits / 8));
    k.hmac.assign(mac->begin(), mac->begin() + 20);
    k.block_bytes = static_cast<u32>(be(&f[16], 4));
    k.data_offset = be(&f[1256], 4);
    k.data_size = be(&f[1260], 4);
    if (k.data_size == 0) {
        k.data_size = store.size() - kV1FooterBytes;
    }
    return k;
}

/// Reads the keys of a version 2 container from its header and its password key protector.
Result<Keys> unlock_v2(ByteStore& store, std::string_view password) {
    std::array<u8, 76> h{};
    if (auto r = store.read(0, h); !r.ok()) {
        return r.error();
    }
    const auto block_alg = static_cast<u32>(be(&h[20], 4));
    const auto block_bits = static_cast<u32>(be(&h[24], 4));
    const auto mac_bits = static_cast<u32>(be(&h[32], 4));
    const auto count = static_cast<u32>(be(&h[72], 4));
    if (block_alg != kAlgAes || (block_bits != 128 && block_bits != 256) || count > 64) {
        return fail(ErrorCode::unsupported, "The encrypted disk image uses a cipher that Dub does not know");
    }
    std::vector<u8> list(usize{count} * 20);
    if (auto r = store.read(76, list); !r.ok()) {
        return r.error();
    }
    bool has_password = false;
    for (u32 i = 0; i < count; ++i) {
        const u8* d = &list[usize{i} * 20];
        if (be(d, 4) != kUnlockPassword) {
            continue;
        }
        has_password = true;
        std::array<u8, 168> p{};
        if (be(d + 12, 8) < p.size() || be(d + 4, 8) + p.size() > store.size()) {
            return fail(ErrorCode::parse, "The key protector of the encrypted disk image is damaged");
        }
        if (auto r = store.read(be(d + 4, 8), p); !r.ok()) {
            return r.error();
        }
        const auto kdf = static_cast<u32>(be(&p[0], 4));
        const auto iterations = static_cast<u32>(be(&p[4], 8) & 0xFFFFFFFFU);
        const auto salt_bytes = static_cast<usize>(be(&p[12], 4));
        const auto iv_bytes = static_cast<usize>(be(&p[48], 4));
        const auto kek_bits = static_cast<u32>(be(&p[84], 4));
        const auto kek_alg = static_cast<u32>(be(&p[88], 4));
        const auto wrapped_bytes = static_cast<usize>(be(&p[100], 4));
        const EVP_CIPHER* kek_cipher = cbc_cipher(kek_alg, kek_bits);
        if (kdf != kAlgPbkdf2 || kek_cipher == nullptr || salt_bytes > 32 || iv_bytes > 32 || wrapped_bytes > 64) {
            return fail(ErrorCode::unsupported, "The encrypted disk image uses a key protector that Dub does not know");
        }
        const auto kek = pbkdf2(password, std::span<const u8>(&p[16], salt_bytes), iterations, kek_bits / 8);
        const auto keys = run_cbc(kek_cipher, kek, std::span<const u8>(&p[52], iv_bytes),
                                  std::span<const u8>(&p[104], wrapped_bytes), false, true);
        const usize need = block_bits / 8 + mac_bits / 8;
        if (!keys || keys->size() < need + 4 || std::memcmp(keys->data() + need, "CKIE", 4) != 0) {
            return fail(ErrorCode::invalid_argument, "The password of the disk image is wrong");
        }
        Keys k;
        k.aes.assign(keys->begin(), keys->begin() + static_cast<std::ptrdiff_t>(block_bits / 8));
        k.hmac.assign(keys->begin() + static_cast<std::ptrdiff_t>(block_bits / 8),
                      keys->begin() + static_cast<std::ptrdiff_t>(need));
        k.block_bytes = static_cast<u32>(be(&h[52], 4));
        k.data_size = be(&h[56], 8);
        k.data_offset = be(&h[64], 8);
#ifndef _WIN32
        if (std::getenv("DC_DMG_DEBUG_KEYS") != nullptr) {  // TEMP: the hdiutil check finds the IV numbers.
            std::fprintf(stderr, "hmac=");
            for (const u8 b : k.hmac) {
                std::fprintf(stderr, "%02x", b);
            }
            std::fprintf(stderr, "\n");
        }
#endif
        return k;
    }
    return fail(ErrorCode::unsupported, has_password ? "The key protector of the disk image is damaged"
                                                     : "The encrypted disk image has no password key protector");
}

#endif

/// Reads the keys of an encrypted container with a password.
Result<Keys> unlock(ByteStore& store, std::string_view password) {
#if DC_FS_HAVE_OPENSSL
    if (password.empty()) {
        return fail(ErrorCode::invalid_argument, "The disk image is encrypted: give its password");
    }
    const Encryption e = encryption_of(store);
    auto keys = e == Encryption::v1   ? unlock_v1(store, password)
                : e == Encryption::v2 ? unlock_v2(store, password)
                                      : Result<Keys>(fail(ErrorCode::parse, "The data is not an encrypted container"));
    if (keys.ok() && (keys.value().block_bytes == 0 || keys.value().block_bytes % 16 != 0 ||
                      keys.value().block_bytes > (1U << 20))) {
        return fail(ErrorCode::parse, "The encrypted disk image has a damaged block size");
    }
    return keys;
#else
    (void)store;
    (void)password;
    return fail(ErrorCode::unsupported, "This build has no OpenSSL for encrypted disk images");
#endif
}

/// The media of a sparse image: band i of the media is at the file index that holds band number i + 1.
class SparseImageStore final : public ByteStore {
public:
    /// Keeps the store, the band size, the first data byte and the file index of each media band (or -1).
    SparseImageStore(std::shared_ptr<ByteStore> store, u64 band_bytes, u64 data_start, u64 size, std::vector<s64> index)
        : store_(std::move(store)),
          band_bytes_(band_bytes),
          data_start_(data_start),
          size_(size),
          index_(std::move(index)) {}

    /// Gives the media size.
    [[nodiscard]] u64 size() const noexcept override { return size_; }

    /// Reads each band that the range touches; a band that the file does not hold is zeros.
    Result<void> read(u64 offset, std::span<u8> out) override {
        if (offset > size_ || out.size() > size_ - offset) {
            return fail(ErrorCode::invalid_argument, "The read is past the end of the sparse image");
        }
        usize done = 0;
        while (done < out.size()) {
            const u64 at = offset + done;
            const u64 band = at / band_bytes_;
            const u64 inside = at % band_bytes_;
            const auto n = static_cast<usize>(std::min<u64>(out.size() - done, band_bytes_ - inside));
            const auto part = out.subspan(done, n);
            const s64 i = band < index_.size() ? index_[static_cast<usize>(band)] : -1;
            const u64 from = data_start_ + static_cast<u64>(i) * band_bytes_ + inside;
            if (i < 0 || from >= store_->size()) {
                std::fill(part.begin(), part.end(), u8{0});
            } else {
                const auto have = static_cast<usize>(std::min<u64>(n, store_->size() - from));
                if (auto r = store_->read(from, part.first(have)); !r.ok()) {
                    return r;
                }
                std::fill(part.begin() + static_cast<std::ptrdiff_t>(have), part.end(), u8{0});
            }
            done += n;
        }
        return {};
    }

private:
    std::shared_ptr<ByteStore> store_;
    u64 band_bytes_;
    u64 data_start_;
    u64 size_;
    std::vector<s64> index_;
};

/// The bands of a sparse bundle one after the other. A band file that is missing or short gives zeros.
class BundleStore final : public ByteStore {
public:
    /// Keeps the bands folder, the band size and the size.
    BundleStore(std::filesystem::path bands, u64 band_bytes, u64 size)
        : bands_(std::move(bands)), band_bytes_(band_bytes), size_(size) {}

    /// Gives the bundle size.
    [[nodiscard]] u64 size() const noexcept override { return size_; }

    /// Reads each band file that the range touches.
    Result<void> read(u64 offset, std::span<u8> out) override {
        if (offset > size_ || out.size() > size_ - offset) {
            return fail(ErrorCode::invalid_argument, "The read is past the end of the sparse bundle");
        }
        const std::lock_guard lock(mutex_);
        usize done = 0;
        while (done < out.size()) {
            const u64 at = offset + done;
            const u64 band = at / band_bytes_;
            const u64 inside = at % band_bytes_;
            const auto n = static_cast<usize>(std::min<u64>(out.size() - done, band_bytes_ - inside));
            auto part = out.subspan(done, n);
            std::fill(part.begin(), part.end(), u8{0});
            if (band != open_band_) {
                char name[24];
                std::snprintf(name, sizeof name, "%llx", static_cast<unsigned long long>(band));
                file_ = std::ifstream(bands_ / name, std::ios::binary);
                open_band_ = band;
            }
            if (file_.is_open()) {
                file_.clear();
                file_.seekg(static_cast<std::streamoff>(inside));
                file_.read(reinterpret_cast<char*>(part.data()), static_cast<std::streamsize>(n));
                file_.clear();
            }
            done += n;
        }
        return {};
    }

private:
    std::filesystem::path bands_;
    u64 band_bytes_;
    u64 size_;
    std::mutex mutex_;
    std::ifstream file_;
    u64 open_band_{std::numeric_limits<u64>::max()};
};

/// Gives the integer of a key in a simple XML property list, or nullopt.
std::optional<u64> plist_integer(std::string_view xml, std::string_view key) {
    const std::string tag = "<key>" + std::string(key) + "</key>";
    const usize k = xml.find(tag);
    if (k == std::string_view::npos) {
        return std::nullopt;
    }
    const usize open = xml.find("<integer>", k + tag.size());
    const usize close = xml.find("</integer>", k + tag.size());
    if (open == std::string_view::npos || close == std::string_view::npos || close < open) {
        return std::nullopt;
    }
    u64 v = 0;
    for (usize i = open + 9; i < close; ++i) {
        if (xml[i] < '0' || xml[i] > '9') {
            return std::nullopt;
        }
        v = v * 10 + static_cast<u64>(xml[i] - '0');
    }
    return v;
}

}  // namespace

/// Opens the file and finds its size.
Result<std::shared_ptr<ByteStore>> open_file_store(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open " + path_to_utf8(file));
    }
    in.seekg(0, std::ios::end);
    const auto size = static_cast<u64>(in.tellg());
    return std::shared_ptr<ByteStore>(std::make_shared<FileStore>(std::move(in), size, file));
}

/// Wraps the bytes.
std::shared_ptr<ByteStore> memory_store(std::vector<u8> bytes) {
    return std::make_shared<MemoryStore>(std::move(bytes));
}

/// Wraps the part, cut at the end of the store.
std::shared_ptr<ByteStore> slice_store(std::shared_ptr<ByteStore> store, u64 offset, u64 size) {
    const u64 total = store->size();
    offset = std::min(offset, total);
    size = std::min(size, total - offset);
    return std::make_shared<SliceStore>(std::move(store), offset, size);
}

/// Wraps the parts.
std::shared_ptr<ByteStore> concat_store(std::vector<std::shared_ptr<ByteStore>> parts) {
    return std::make_shared<ConcatStore>(std::move(parts));
}

/// "encrcdsa" at the start, or "cdsaencr" at the end.
Encryption encryption_of(ByteStore& store) {
    std::array<u8, 8> tag{};
    if (store.size() >= 76 && store.read(0, tag).ok() && std::memcmp(tag.data(), "encrcdsa", 8) == 0) {
        return Encryption::v2;
    }
    if (store.size() >= kV1FooterBytes && store.read(store.size() - 8, tag).ok() &&
        std::memcmp(tag.data(), "cdsaencr", 8) == 0) {
        return Encryption::v1;
    }
    return Encryption::none;
}

/// True when the build links OpenSSL.
bool encryption_available() noexcept {
    return DC_FS_HAVE_OPENSSL != 0;
}

/// Unlocks the keys, then decrypts the data blocks on demand.
Result<std::shared_ptr<ByteStore>> open_encrypted(std::shared_ptr<ByteStore> store, std::string_view password) {
    auto keys = unlock(*store, password);
    if (!keys.ok()) {
        return keys.error();
    }
#if DC_FS_HAVE_OPENSSL
    return std::shared_ptr<ByteStore>(
        std::make_shared<EncryptedStore>(std::move(store), std::move(keys).value(), true));
#else
    return fail(ErrorCode::unsupported, "This build has no OpenSSL for encrypted disk images");
#endif
}

/// Writes the header and the password key protector (version 2) or the footer (version 1) around the encrypted
/// blocks. The keys are random. The key protector of version 2 wraps them with AES-192 and a PBKDF2 key of the
/// password, as current hdiutil does (it refuses 3DES). The footer of version 1 wraps them with 3DES.
Result<void> encrypt_store(ByteStore& plain, const std::filesystem::path& file, const EncryptOptions& options) {
#if DC_FS_HAVE_OPENSSL
    if (options.password.empty()) {
        return fail(ErrorCode::invalid_argument, "The password of an encrypted disk image must not be empty");
    }
    if (options.key_bits != 128 && options.key_bits != 256) {
        return fail(ErrorCode::invalid_argument, "The key of an encrypted disk image has 128 or 256 bits");
    }
    const usize key_bytes = options.key_bits / 8;
    std::vector<u8> aes(key_bytes);
    std::vector<u8> hmac(20);
    std::array<u8, 20> salt{};
    std::array<u8, 8> iv{};
    std::array<u8, 16> uuid{};
    if (RAND_bytes(aes.data(), static_cast<int>(aes.size())) != 1 ||
        RAND_bytes(hmac.data(), static_cast<int>(hmac.size())) != 1 || RAND_bytes(salt.data(), 20) != 1 ||
        RAND_bytes(iv.data(), 8) != 1 || RAND_bytes(uuid.data(), 16) != 1) {
        return fail(ErrorCode::internal, "Cannot make random keys");
    }
    const auto kek = pbkdf2(options.password, salt, options.iterations, 24);
    std::vector<u8> head;
    u64 data_offset = 0;
    if (options.version == Encryption::v2) {
        std::vector<u8> keys = aes;
        keys.insert(keys.end(), hmac.begin(), hmac.end());
        keys.insert(keys.end(), {'C', 'K', 'I', 'E', 0});
        const auto wrapped = run_cbc(EVP_aes_192_cbc(), kek, iv, keys, true, true);
        if (!wrapped || wrapped->size() > 64) {
            return fail(ErrorCode::internal, "Cannot wrap the keys of the disk image");
        }
        head.assign(kV2DataOffset, 0);
        u8* h = head.data();
        std::memcpy(h, "encrcdsa", 8);
        put(h + 8, 2, 4);
        put(h + 12, 16, 4);  // The IV size of a block.
        put(h + 16, 5, 4);   // CBC with an IV.
        put(h + 20, kAlgAes, 4);
        put(h + 24, options.key_bits, 4);
        put(h + 28, 0x5b, 4);  // The value that hdiutil writes for HMAC-SHA1 IVs.
        put(h + 32, 160, 4);
        std::memcpy(h + 36, uuid.data(), 16);
        put(h + 52, kWriteBlockBytes, 4);
        put(h + 56, plain.size(), 8);
        put(h + 64, kV2DataOffset, 8);
        put(h + 72, 1, 4);
        constexpr u64 protector = 96;
        put(h + 76, kUnlockPassword, 4);
        put(h + 80, protector, 8);
        put(h + 88, 616, 8);
        u8* p = h + protector;
        put(p + 0, kAlgPbkdf2, 4);
        put(p + 4, options.iterations, 8);
        put(p + 12, salt.size(), 4);
        std::memcpy(p + 16, salt.data(), salt.size());
        put(p + 48, iv.size(), 4);
        std::memcpy(p + 52, iv.data(), iv.size());
        put(p + 84, 192, 4);
        put(p + 88, kAlgAes, 4);
        put(p + 92, 7, 4);  // PKCS #7 padding.
        put(p + 96, 6, 4);  // CBC with an 8-byte IV and padding.
        put(p + 100, wrapped->size(), 4);
        std::memcpy(p + 104, wrapped->data(), wrapped->size());
        data_offset = kV2DataOffset;
    }
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) {
        return fail(ErrorCode::io, "Cannot write " + path_to_utf8(file));
    }
    out.write(reinterpret_cast<const char*>(head.data()), static_cast<std::streamsize>(head.size()));
    const auto cipher = options.key_bits == 128 ? EVP_aes_128_cbc() : EVP_aes_256_cbc();
    std::vector<u8> block(kWriteBlockBytes);
    const u64 blocks = (plain.size() + kWriteBlockBytes - 1) / kWriteBlockBytes;
    for (u64 b = 0; b < blocks; ++b) {
        std::fill(block.begin(), block.end(), u8{0});
        const u64 at = b * kWriteBlockBytes;
        const auto n = static_cast<usize>(std::min<u64>(kWriteBlockBytes, plain.size() - at));
        if (auto r = plain.read(at, std::span<u8>(block).first(n)); !r.ok()) {
            return r;
        }
        std::array<u8, 4> number{};
        put(number.data(), options.band_blocks != 0 ? b % options.band_blocks : b, 4);
        std::array<u8, EVP_MAX_MD_SIZE> mac{};
        unsigned mac_bytes = 0;
        HMAC(EVP_sha1(), hmac.data(), static_cast<int>(hmac.size()), number.data(), number.size(), mac.data(),
             &mac_bytes);
        const auto sealed = run_cbc(cipher, aes, std::span<const u8>(mac.data(), 16), block, true, false);
        if (!sealed) {
            return fail(ErrorCode::internal, "Cannot encrypt the disk image");
        }
        out.write(reinterpret_cast<const char*>(sealed->data()), static_cast<std::streamsize>(sealed->size()));
    }
    if (options.version == Encryption::v1) {
        // The footer: the two keys wrapped as RFC 3217 does (version 1 has 4 bytes before each key).
        auto wrap = [&](const std::vector<u8>& key) -> std::optional<std::vector<u8>> {
            std::vector<u8> data(4, 0);
            data.insert(data.end(), key.begin(), key.end());
            auto inner = run_cbc(EVP_des_ede3_cbc(), kek, iv, data, true, true);
            if (!inner) {
                return std::nullopt;
            }
            std::vector<u8> both(iv.begin(), iv.end());
            both.insert(both.end(), inner->begin(), inner->end());
            std::reverse(both.begin(), both.end());
            return run_cbc(EVP_des_ede3_cbc(), kek, kUnwrapIv, both, true, true);
        };
        const auto dek = wrap(aes);
        const auto mac = wrap(hmac);
        if (!dek || !mac || dek->size() > 256 || mac->size() > 256) {
            return fail(ErrorCode::internal, "Cannot wrap the keys of the disk image");
        }
        std::array<u8, kV1FooterBytes> f{};
        std::memcpy(&f[0], uuid.data(), 16);
        put(&f[16], kWriteBlockBytes, 4);
        put(&f[20], kAlg3des, 4);
        put(&f[24], 7, 4);
        put(&f[28], 6, 4);
        put(&f[32], 192, 4);
        put(&f[36], 8, 4);
        put(&f[40], kAlgPbkdf2, 4);
        put(&f[48], options.iterations, 4);
        put(&f[52], salt.size(), 4);
        std::memcpy(&f[56], salt.data(), salt.size());
        put(&f[88], 16, 4);
        put(&f[92], 5, 4);
        put(&f[96], kAlgAes, 4);
        put(&f[100], options.key_bits, 4);
        put(&f[136], dek->size(), 4);
        std::memcpy(&f[140], dek->data(), dek->size());
        put(&f[396], 7, 4);
        put(&f[400], 160, 4);
        put(&f[436], mac->size(), 4);
        std::memcpy(&f[440], mac->data(), mac->size());
        put(&f[1256], data_offset, 4);
        put(&f[1260], plain.size(), 4);
        put(&f[1264], 1, 4);
        std::memcpy(&f[1268], "cdsaencr", 8);
        out.write(reinterpret_cast<const char*>(f.data()), static_cast<std::streamsize>(f.size()));
    }
    out.close();
    if (!out) {
        return fail(ErrorCode::io, "Cannot write " + path_to_utf8(file));
    }
    return {};
#else
    (void)plain;
    (void)file;
    (void)options;
    return fail(ErrorCode::unsupported, "This build has no OpenSSL for encrypted disk images");
#endif
}

/// "sprs" at byte 0.
bool is_sparse_image(ByteStore& store) {
    std::array<u8, 4> tag{};
    return store.size() >= 64 && store.read(0, tag).ok() && std::memcmp(tag.data(), "sprs", 4) == 0;
}

/// Reads the header: the sectors of a band, the media sectors and the band numbers after the 64-byte header.
Result<std::shared_ptr<ByteStore>> open_sparse_image(std::shared_ptr<ByteStore> store) {
    std::array<u8, 64> h{};
    if (auto r = store->read(0, h); !r.ok()) {
        return r.error();
    }
    const u64 band_sectors = be(&h[8], 4);
    const u64 sectors = be(&h[16], 4);
    if (std::memcmp(h.data(), "sprs", 4) != 0 || band_sectors == 0 || band_sectors > (u64{1} << 24)) {
        return fail(ErrorCode::parse, "The sparse image has a damaged header");
    }
    const u64 band_bytes = band_sectors * 512;
    const u64 bands = (sectors + band_sectors - 1) / band_sectors;
    // The 4096-byte header holds the band number of each band slot in the file, in the order of the slots.
    constexpr u64 header = 4096;
    constexpr u64 slots = (header - 64) / 4;
    if (header > store->size() || bands > (u64{1} << 26)) {
        return fail(ErrorCode::parse, "The sparse image has a damaged band table");
    }
    std::array<u8, header - 64> table{};
    if (auto r = store->read(64, table); !r.ok()) {
        return r.error();
    }
    std::vector<s64> index(static_cast<usize>(bands), -1);
    for (u64 i = 0; i < slots; ++i) {
        const u64 number = be(&table[static_cast<usize>(i * 4)], 4);
        if (number != 0 && number <= bands) {
            index[static_cast<usize>(number - 1)] = static_cast<s64>(i);
        }
    }
    return std::shared_ptr<ByteStore>(
        std::make_shared<SparseImageStore>(std::move(store), band_bytes, header, sectors * 512, std::move(index)));
}

/// Info.plist and the bands folder.
bool is_sparse_bundle(const std::filesystem::path& folder) {
    std::error_code ec;
    return std::filesystem::is_directory(folder, ec) && std::filesystem::is_regular_file(folder / "Info.plist", ec) &&
           std::filesystem::is_directory(folder / "bands", ec);
}

/// A token file that holds an encrypted container.
bool sparse_bundle_encrypted(const std::filesystem::path& folder) {
    auto token = open_file_store(folder / "token");
    return token.ok() && token.value()->size() > 0 && encryption_of(*token.value()) != Encryption::none;
}

/// Reads the band size and the size from Info.plist, then the keys from the token file when it is encrypted.
Result<std::shared_ptr<ByteStore>> open_sparse_bundle(const std::filesystem::path& folder, std::string_view password) {
    std::ifstream in(folder / "Info.plist", std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open " + path_to_utf8(folder / "Info.plist"));
    }
    std::string xml((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto band = plist_integer(xml, "band-size");
    const auto size = plist_integer(xml, "size");
    if (!band || !size || *band == 0 || *band % 512 != 0) {
        return fail(ErrorCode::parse, path_to_utf8(folder) + " has a damaged Info.plist");
    }
    std::shared_ptr<ByteStore> bands = std::make_shared<BundleStore>(folder / "bands", *band, *size);
    if (!sparse_bundle_encrypted(folder)) {
        return bands;
    }
    auto token = open_file_store(folder / "token");
    if (!token.ok()) {
        return token.error();
    }
    auto keys = unlock(*token.value(), password);
    if (!keys.ok()) {
        return keys.error();
    }
#if DC_FS_HAVE_OPENSSL
    Keys k = std::move(keys).value();
    k.data_offset = 0;
    k.data_size = std::min(k.data_size == 0 ? *size : k.data_size, *size);
    k.band_blocks = *band / k.block_bytes;  // hdiutil numbers the IVs of each band file from 0.
    return std::shared_ptr<ByteStore>(std::make_shared<EncryptedStore>(std::move(bands), std::move(k), true));
#else
    return fail(ErrorCode::unsupported, "This build has no OpenSSL for encrypted disk images");
#endif
}

/// The magic word, a name of at most 63 bytes, and data of whole 512-byte sectors inside the file.
bool is_diskcopy42(ByteStore& store) {
    std::array<u8, 84> h{};
    if (store.size() < 84 || !store.read(0, h).ok()) {
        return false;
    }
    const u64 data = be(&h[64], 4);
    const u64 tags = be(&h[68], 4);
    return be(&h[82], 2) == 0x0100 && h[0] <= 63 && data > 0 && data % 512 == 0 && 84 + data + tags <= store.size();
}

/// The data block after the header.
Result<std::shared_ptr<ByteStore>> open_diskcopy42(std::shared_ptr<ByteStore> store) {
    if (!is_diskcopy42(*store)) {
        return fail(ErrorCode::parse, "The data is not a Disk Copy 4.2 image");
    }
    std::array<u8, 4> size{};
    if (auto r = store->read(64, size); !r.ok()) {
        return r.error();
    }
    return slice_store(std::move(store), 84, be(size.data(), 4));
}

/// The resource map: the type list, then the reference list of type "blkx", then the data of each resource.
Result<std::vector<std::vector<u8>>> resource_fork_blkx(std::span<const u8> fork) {
    auto damaged = [] { return fail(ErrorCode::parse, "The resource fork of the DMG image is damaged"); };
    if (fork.size() < 16) {
        return damaged();
    }
    const u64 data = be(&fork[0], 4);
    const u64 map = be(&fork[4], 4);
    if (map + 28 > fork.size() || data > fork.size()) {
        return damaged();
    }
    const u64 types = map + be(&fork[static_cast<usize>(map + 24)], 2);
    if (types + 2 > fork.size()) {
        return damaged();
    }
    const u64 type_count = be(&fork[static_cast<usize>(types)], 2) + 1;
    std::vector<std::vector<u8>> out;
    for (u64 t = 0; t < type_count; ++t) {
        const u64 entry = types + 2 + t * 8;
        if (entry + 8 > fork.size()) {
            return damaged();
        }
        if (std::memcmp(&fork[static_cast<usize>(entry)], "blkx", 4) != 0) {
            continue;
        }
        const u64 count = be(&fork[static_cast<usize>(entry + 4)], 2) + 1;
        const u64 refs = types + be(&fork[static_cast<usize>(entry + 6)], 2);
        for (u64 i = 0; i < count; ++i) {
            const u64 ref = refs + i * 12;
            if (ref + 12 > fork.size()) {
                return damaged();
            }
            const u64 at = data + be(&fork[static_cast<usize>(ref + 5)], 3);
            if (at + 4 > fork.size()) {
                return damaged();
            }
            const u64 length = be(&fork[static_cast<usize>(at)], 4);
            if (at + 4 + length > fork.size()) {
                return damaged();
            }
            out.emplace_back(fork.begin() + static_cast<std::ptrdiff_t>(at + 4),
                             fork.begin() + static_cast<std::ptrdiff_t>(at + 4 + length));
        }
    }
    return out;
}

}  // namespace dc::fs::dmg
