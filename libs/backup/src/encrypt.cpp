// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/backup/encrypt.hpp>
#include <deckcast/base/crypto.hpp>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <memory>
#include <system_error>
#include <vector>

#if !defined(_WIN32)
#include <fcntl.h>
#include <unistd.h>
#endif

namespace dc::backup {

namespace {

constexpr std::array<char, 8> magic = {'D', 'C', 'B', 'A', 'K', 'E', 'N', 'C'};
constexpr std::uint8_t format_version = 1;
constexpr std::size_t header_bytes = 32;
constexpr std::size_t key_id_at = 12;
constexpr std::size_t key_id_bytes = 8;
constexpr std::size_t prefix_at = 20;
constexpr std::size_t prefix_bytes = 7;
constexpr std::size_t nonce_bytes = 12;
constexpr std::size_t tag_bytes = 16;

using Header = std::array<std::uint8_t, header_bytes>;

/// Frees an OpenSSL cipher context.
struct ContextFree {
    /// Frees the context.
    void operator()(EVP_CIPHER_CTX* context) const noexcept { EVP_CIPHER_CTX_free(context); }
};

using Context = std::unique_ptr<EVP_CIPHER_CTX, ContextFree>;

/// Gives the nonce of a chunk: the prefix of the file, the chunk number (big-endian) and the last flag.
std::array<std::uint8_t, nonce_bytes> nonce_of(const Header& header, std::uint32_t chunk, bool last) noexcept {
    std::array<std::uint8_t, nonce_bytes> nonce{};
    std::memcpy(nonce.data(), header.data() + prefix_at, prefix_bytes);
    nonce[7] = static_cast<std::uint8_t>(chunk >> 24U);
    nonce[8] = static_cast<std::uint8_t>(chunk >> 16U);
    nonce[9] = static_cast<std::uint8_t>(chunk >> 8U);
    nonce[10] = static_cast<std::uint8_t>(chunk);
    nonce[11] = last ? 1 : 0;
    return nonce;
}

/// Encrypts or decrypts one chunk with AES-256-GCM. The header is the associated data. For a
/// decryption, tag is the tag to check; for an encryption, it receives the tag. Gives false when
/// the tag of a decryption is not correct.
bool run_chunk(bool encrypt, const BackupKey& key, const Header& header, std::uint32_t chunk, bool last,
               const std::uint8_t* in, std::size_t size, std::uint8_t* out, std::uint8_t* tag) {
    Context context(EVP_CIPHER_CTX_new());
    if (!context) {
        return false;
    }
    const auto nonce = nonce_of(header, chunk, last);
    auto* c = context.get();
    const int mode = encrypt ? 1 : 0;
    int length = 0;
    bool ok = EVP_CipherInit_ex(c, EVP_aes_256_gcm(), nullptr, nullptr, nullptr, mode) == 1 &&
              EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_IVLEN, static_cast<int>(nonce_bytes), nullptr) == 1 &&
              EVP_CipherInit_ex(c, nullptr, nullptr, key.bytes().data(), nonce.data(), mode) == 1 &&
              EVP_CipherUpdate(c, nullptr, &length, header.data(), static_cast<int>(header.size())) == 1;
    if (ok && size > 0) {
        ok = EVP_CipherUpdate(c, out, &length, in, static_cast<int>(size)) == 1;
    }
    if (ok && !encrypt) {
        ok = EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_TAG, static_cast<int>(tag_bytes), tag) == 1;
    }
    std::uint8_t end[16];
    ok = ok && EVP_CipherFinal_ex(c, end, &length) == 1;
    if (ok && encrypt) {
        ok = EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_GET_TAG, static_cast<int>(tag_bytes), tag) == 1;
    }
    return ok;
}

/// Removes a file on all paths, unless release() was called.
class PartFile {
public:
    /// Keeps the path.
    explicit PartFile(std::filesystem::path path) : path_(std::move(path)) {}

    /// Removes the file when it was not released.
    ~PartFile() {
        if (!released_) {
            std::error_code ec;
            std::filesystem::remove(path_, ec);
        }
    }

    PartFile(const PartFile&) = delete;
    PartFile& operator=(const PartFile&) = delete;

    /// Gives the path.
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

    /// Renames the file to its final name, and keeps it.
    Result<void> rename_to(const std::filesystem::path& to) {
        std::error_code ec;
        std::filesystem::rename(path_, to, ec);
        if (ec) {
            return fail(ErrorCode::io, "Cannot rename " + path_.string() + " to " + to.string() + ": " + ec.message());
        }
        released_ = true;
        return {};
    }

private:
    std::filesystem::path path_;
    bool released_{false};
};

/// Gives the path with ".part" at the end.
std::filesystem::path part_of(const std::filesystem::path& path) {
    auto part = path;
    part += ".part";
    return part;
}

/// Reads the header of an encrypted file, and checks the magic and the version.
Result<Header> read_header(std::ifstream& in) {
    Header header{};
    in.read(reinterpret_cast<char*>(header.data()), static_cast<std::streamsize>(header.size()));
    if (in.gcount() != static_cast<std::streamsize>(header.size()) ||
        std::memcmp(header.data(), magic.data(), magic.size()) != 0) {
        return fail(ErrorCode::parse, "The file is not an encrypted DeckCast backup.");
    }
    if (header[8] != format_version) {
        return fail(ErrorCode::unsupported,
                    "The encrypted backup has format " + std::to_string(header[8]) + ". This program reads format 1.");
    }
    if (header[9] < 10 || header[9] > 24) {
        return fail(ErrorCode::parse, "The encrypted backup has an invalid chunk size.");
    }
    return header;
}

/// Reads up to size bytes. Gives the number of bytes.
std::size_t read_some(std::ifstream& in, std::uint8_t* data, std::size_t size) {
    in.read(reinterpret_cast<char*>(data), static_cast<std::streamsize>(size));
    return static_cast<std::size_t>(in.gcount());
}

}  // namespace

/// Clears the key bytes, so that they do not stay in memory.
BackupKey::~BackupKey() {
    OPENSSL_cleanse(bytes_.data(), bytes_.size());
}

/// Gives the first 8 bytes of SHA-256 of the key as hexadecimal digits.
std::string BackupKey::id() const {
    const auto digest = sha256(std::string_view(reinterpret_cast<const char*>(bytes_.data()), bytes_.size()));
    return to_hex(std::span<const std::uint8_t>(digest.data(), key_id_bytes));
}

/// Makes a new key file with random bytes. It never replaces a file.
Result<BackupKey> make_key_file(const std::filesystem::path& file) {
    std::array<std::uint8_t, key_bytes> bytes{};
    if (RAND_bytes(bytes.data(), static_cast<int>(bytes.size())) != 1) {
        return fail(ErrorCode::internal, "The random generator did not give a key.");
    }
    BackupKey key(bytes);
    OPENSSL_cleanse(bytes.data(), bytes.size());
#if defined(_WIN32)
    std::error_code ec;
    if (std::filesystem::exists(file, ec)) {
        return fail(ErrorCode::conflict, "The key file " + file.string() + " exists. A key is never replaced.");
    }
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char*>(key.bytes().data()), static_cast<std::streamsize>(key_bytes));
    out.close();
    if (!out) {
        return fail(ErrorCode::io, "Cannot write the key file " + file.string() + ".");
    }
#else
    // O_EXCL fails when the file exists, also when a different program makes it at the same time.
    const int fd = ::open(file.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) {
        if (errno == EEXIST) {
            return fail(ErrorCode::conflict, "The key file " + file.string() + " exists. A key is never replaced.");
        }
        return fail(ErrorCode::io, "Cannot make the key file " + file.string() + ".");
    }
    const auto written = ::write(fd, key.bytes().data(), key_bytes);
    const bool closed = ::close(fd) == 0;
    if (written != static_cast<ssize_t>(key_bytes) || !closed) {
        std::error_code ec;
        std::filesystem::remove(file, ec);
        return fail(ErrorCode::io, "Cannot write the key file " + file.string() + ".");
    }
#endif
    return key;
}

/// Reads exactly 32 bytes, and checks the permissions on POSIX systems.
Result<BackupKey> read_key_file(const std::filesystem::path& file) {
    std::error_code ec;
    const auto status = std::filesystem::status(file, ec);
    if (ec || !std::filesystem::is_regular_file(status)) {
        return fail(ErrorCode::not_found, "The key file " + file.string() + " does not exist.");
    }
#if !defined(_WIN32)
    using std::filesystem::perms;
    const auto others = perms::group_read | perms::group_write | perms::others_read | perms::others_write;
    if ((status.permissions() & others) != perms::none) {
        return fail(ErrorCode::invalid_argument,
                    "Other users can read or write the key file " + file.string() + ". Use chmod 600 on it.");
    }
#endif
    std::ifstream in(file, std::ios::binary);
    std::array<std::uint8_t, key_bytes + 1> buffer{};
    const auto got = read_some(in, buffer.data(), buffer.size());
    if (got != key_bytes) {
        OPENSSL_cleanse(buffer.data(), buffer.size());
        return fail(ErrorCode::parse, "A key file has exactly 32 bytes.");
    }
    std::array<std::uint8_t, key_bytes> bytes{};
    std::memcpy(bytes.data(), buffer.data(), key_bytes);
    OPENSSL_cleanse(buffer.data(), buffer.size());
    BackupKey key(bytes);
    OPENSSL_cleanse(bytes.data(), bytes.size());
    return key;
}

/// Writes the header, then each chunk with its tag.
Result<void> encrypt_file(const std::filesystem::path& from, const std::filesystem::path& to, const BackupKey& key,
                          const EncryptOptions& options) {
    if (options.chunk_log2 < 10 || options.chunk_log2 > 24) {
        return fail(ErrorCode::invalid_argument, "The chunk size must be from 2^10 to 2^24 bytes.");
    }
    std::ifstream in(from, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot read the file " + from.string() + ".");
    }
    Header header{};
    std::memcpy(header.data(), magic.data(), magic.size());
    header[8] = format_version;
    header[9] = static_cast<std::uint8_t>(options.chunk_log2);
    const std::string id = key.id();
    for (std::size_t i = 0; i < key_id_bytes; ++i) {
        header[key_id_at + i] = static_cast<std::uint8_t>(std::stoi(id.substr(i * 2, 2), nullptr, 16));
    }
    if (RAND_bytes(header.data() + prefix_at, static_cast<int>(prefix_bytes)) != 1) {
        return fail(ErrorCode::internal, "The random generator did not give a nonce.");
    }
    PartFile part(part_of(to));
    std::ofstream out(part.path(), std::ios::binary | std::ios::trunc);
    if (!out) {
        return fail(ErrorCode::io, "Cannot write the file " + part.path().string() + ".");
    }
    out.write(reinterpret_cast<const char*>(header.data()), static_cast<std::streamsize>(header.size()));
    const std::size_t chunk_size = std::size_t{1} << static_cast<unsigned>(options.chunk_log2);
    std::vector<std::uint8_t> plain(chunk_size);
    std::vector<std::uint8_t> next(chunk_size);
    std::vector<std::uint8_t> cipher(chunk_size + tag_bytes);
    // Read one chunk ahead, so that the last chunk is known before it is encrypted.
    std::size_t have = read_some(in, plain.data(), chunk_size);
    for (std::uint32_t chunk = 0;; ++chunk) {
        if (chunk == 0xffffffffU) {
            return fail(ErrorCode::unsupported, "The file is too large to encrypt.");
        }
        std::size_t following = 0;
        if (have == chunk_size) {
            following = read_some(in, next.data(), chunk_size);
        }
        const bool last = following == 0;
        if (!run_chunk(true, key, header, chunk, last, plain.data(), have, cipher.data(), cipher.data() + have)) {
            return fail(ErrorCode::internal, "The encryption failed.");
        }
        out.write(reinterpret_cast<const char*>(cipher.data()), static_cast<std::streamsize>(have + tag_bytes));
        if (last) {
            break;
        }
        std::swap(plain, next);
        have = following;
    }
    OPENSSL_cleanse(plain.data(), plain.size());
    OPENSSL_cleanse(next.data(), next.size());
    if (in.bad()) {
        return fail(ErrorCode::io, "Cannot read the file " + from.string() + ".");
    }
    out.close();
    if (!out) {
        return fail(ErrorCode::io, "Cannot write the file " + part.path().string() + ".");
    }
    return part.rename_to(to);
}

/// Reads the header, then checks and decrypts each chunk.
Result<void> decrypt_file(const std::filesystem::path& from, const std::filesystem::path& to, const BackupKey& key) {
    std::ifstream in(from, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot read the file " + from.string() + ".");
    }
    auto header = read_header(in);
    if (!header) {
        return header.error();
    }
    const Header& h = header.value();
    const std::string id = to_hex(std::span<const std::uint8_t>(h.data() + key_id_at, key_id_bytes));
    if (id != key.id()) {
        return fail(ErrorCode::invalid_argument,
                    "The key is not the key of this backup (the backup has key " + id + ").");
    }
    const std::size_t chunk_size = std::size_t{1} << h[9];
    PartFile part(part_of(to));
    std::ofstream out(part.path(), std::ios::binary | std::ios::trunc);
    if (!out) {
        return fail(ErrorCode::io, "Cannot write the file " + part.path().string() + ".");
    }
    std::vector<std::uint8_t> cipher(chunk_size + tag_bytes);
    std::vector<std::uint8_t> plain(chunk_size);
    for (std::uint32_t chunk = 0;; ++chunk) {
        const std::size_t got = read_some(in, cipher.data(), cipher.size());
        if (got < tag_bytes) {
            return fail(ErrorCode::parse, "The encrypted backup ends too early.");
        }
        // A full chunk with more data after it is not the last chunk.
        const bool last = got < cipher.size() || in.peek() == std::char_traits<char>::eof();
        const std::size_t size = got - tag_bytes;
        if (!run_chunk(false, key, h, chunk, last, cipher.data(), size, plain.data(), cipher.data() + size)) {
            OPENSSL_cleanse(plain.data(), plain.size());
            return fail(ErrorCode::parse, "Chunk " + std::to_string(chunk) +
                                              " of the encrypted backup is damaged, or the backup ends too early.");
        }
        out.write(reinterpret_cast<const char*>(plain.data()), static_cast<std::streamsize>(size));
        if (last) {
            break;
        }
        if (chunk == 0xfffffffeU) {
            return fail(ErrorCode::parse, "The encrypted backup has too many chunks.");
        }
    }
    OPENSSL_cleanse(plain.data(), plain.size());
    out.close();
    if (!out) {
        return fail(ErrorCode::io, "Cannot write the file " + part.path().string() + ".");
    }
    return part.rename_to(to);
}

/// Reads the key ID from the header.
Result<std::string> encrypted_key_id(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot read the file " + file.string() + ".");
    }
    auto header = read_header(in);
    if (!header) {
        return header.error();
    }
    return to_hex(std::span<const std::uint8_t>(header.value().data() + key_id_at, key_id_bytes));
}

}  // namespace dc::backup
