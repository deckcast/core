// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/hash.hpp>

#include <algorithm>
#include <bit>
#include <cstring>

// The xxHash library, as a header only. Its code is not DeckCast code: do not show its warnings.
#if defined(_MSC_VER)
#pragma warning(push, 0)
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wpedantic"
#endif
#define XXH_INLINE_ALL
#include <xxhash.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace dc {

namespace {

/// Makes the table of a reflected CRC for one byte at a time.
template <typename T>
constexpr std::array<T, 256> make_reflected_table(T polynomial) noexcept {
    std::array<T, 256> table{};
    for (unsigned i = 0; i < 256; ++i) {
        T c = static_cast<T>(i);
        for (int k = 0; k < 8; ++k) {
            c = (c & 1U) != 0 ? static_cast<T>((c >> 1U) ^ polynomial) : static_cast<T>(c >> 1U);
        }
        table[i] = c;
    }
    return table;
}

/// The table of CRC-16/ARC: polynomial 8005h reflected.
constexpr auto kCrc16Table = make_reflected_table<u16>(0xA001U);

/// The table of CRC-64/XZ: polynomial 42F0E1EBA9EA3693h reflected.
constexpr auto kCrc64Table = make_reflected_table<u64>(0xC96C5795D7870F42ULL);

/// The SHA-512 constants: the first 64 bits of the fractional parts of the cube roots of the first 80 primes.
constexpr std::array<u64, 80> kSha512K{
    0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL, 0x3956c25bf348b538ULL,
    0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL, 0xd807aa98a3030242ULL, 0x12835b0145706fbeULL,
    0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL, 0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL,
    0xc19bf174cf692694ULL, 0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL, 0x983e5152ee66dfabULL,
    0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL, 0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL,
    0x06ca6351e003826fULL, 0x142929670a0e6e70ULL, 0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL,
    0x53380d139d95b3dfULL, 0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL, 0xd192e819d6ef5218ULL,
    0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL, 0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL,
    0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL, 0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL,
    0x682e6ff3d6b2b8a3ULL, 0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL, 0xca273eceea26619cULL,
    0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL, 0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL,
    0x113f9804bef90daeULL, 0x1b710b35131c471bULL, 0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL,
    0x431d67c49c100d4cULL, 0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL};

/// The SHA-512 initial value, also the BLAKE2b IV: the first 64 bits of the fractional parts of the square roots of
/// the first 8 primes.
constexpr std::array<u64, 8> kSha512Iv{0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL,
                                       0xa54ff53a5f1d36f1ULL, 0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL,
                                       0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL};

/// The Keccak-f[1600] round constants (FIPS 202, algorithm 5).
constexpr std::array<u64, 24> kKeccakRc{
    0x0000000000000001ULL, 0x0000000000008082ULL, 0x800000000000808aULL, 0x8000000080008000ULL, 0x000000000000808bULL,
    0x0000000080000001ULL, 0x8000000080008081ULL, 0x8000000000008009ULL, 0x000000000000008aULL, 0x0000000000000088ULL,
    0x0000000080008009ULL, 0x000000008000000aULL, 0x000000008000808bULL, 0x800000000000008bULL, 0x8000000000008089ULL,
    0x8000000000008003ULL, 0x8000000000008002ULL, 0x8000000000000080ULL, 0x000000000000800aULL, 0x800000008000000aULL,
    0x8000000080008081ULL, 0x8000000000008080ULL, 0x0000000080000001ULL, 0x8000000080008008ULL};

/// The Keccak rotation offsets of the lanes, at index x + 5y (FIPS 202, the rho step).
constexpr std::array<int, 25> kKeccakRho{0,  1,  62, 28, 27, 36, 44, 6,  55, 20, 3,  10, 43,
                                         25, 39, 41, 45, 15, 21, 8,  18, 2,  61, 56, 14};

/// The BLAKE2b message schedule (RFC 7693, section 2.7).
constexpr std::array<std::array<u8, 16>, 10> kBlake2Sigma{{
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15},
    {14, 10, 4, 8, 9, 15, 13, 6, 1, 12, 0, 2, 11, 7, 5, 3},
    {11, 8, 12, 0, 5, 2, 15, 13, 10, 14, 3, 6, 7, 1, 9, 4},
    {7, 9, 3, 1, 13, 12, 11, 14, 2, 6, 5, 10, 4, 0, 15, 8},
    {9, 0, 5, 7, 2, 4, 10, 15, 14, 1, 11, 12, 6, 8, 3, 13},
    {2, 12, 6, 10, 0, 11, 8, 3, 4, 13, 7, 5, 15, 14, 1, 9},
    {12, 5, 1, 15, 14, 13, 4, 10, 0, 7, 6, 3, 9, 2, 8, 11},
    {13, 11, 7, 14, 12, 1, 3, 9, 5, 0, 15, 4, 8, 6, 2, 10},
    {6, 15, 14, 9, 11, 3, 0, 8, 12, 2, 13, 7, 1, 4, 10, 5},
    {10, 2, 8, 4, 7, 6, 1, 5, 15, 11, 9, 14, 3, 12, 13, 0},
}};

/// The BLAKE3 IV: the SHA-256 initial value.
constexpr std::array<u32, 8> kBlake3Iv{0x6A09E667U, 0xBB67AE85U, 0x3C6EF372U, 0xA54FF53AU,
                                       0x510E527FU, 0x9B05688CU, 0x1F83D9ABU, 0x5BE0CD19U};

/// The BLAKE3 message permutation between rounds.
constexpr std::array<u8, 16> kBlake3Permutation{2, 6, 3, 10, 7, 0, 4, 13, 1, 11, 12, 5, 9, 14, 15, 8};

/// The BLAKE3 domain flags.
enum : u32 { kChunkStart = 1, kChunkEnd = 2, kParent = 4, kRoot = 8 };

/// The bytes of a BLAKE3 chunk.
constexpr usize kChunkBytes = 1024;

/// Reads a big-endian 64-bit word.
u64 load_be64(const u8* p) noexcept {
    u64 v = 0;
    for (int i = 0; i < 8; ++i) {
        v = (v << 8U) | p[i];
    }
    return v;
}

/// Reads a little-endian 64-bit word.
u64 load_le64(const u8* p) noexcept {
    u64 v = 0;
    for (int i = 7; i >= 0; --i) {
        v = (v << 8U) | p[i];
    }
    return v;
}

/// Reads a little-endian 32-bit word.
u32 load_le32(const u8* p) noexcept {
    return u32{p[0]} | (u32{p[1]} << 8U) | (u32{p[2]} << 16U) | (u32{p[3]} << 24U);
}

/// Writes a little-endian 32-bit word.
void store_le32(u8* p, u32 v) noexcept {
    for (int i = 0; i < 4; ++i) {
        p[i] = static_cast<u8>(v >> (8U * static_cast<unsigned>(i)));
    }
}

/// Gives the bytes of text as a span.
std::span<const u8> bytes_of(std::string_view text) noexcept {
    return {reinterpret_cast<const u8*>(text.data()), text.size()};
}

/// The BLAKE3 G function: mixes two message words into four state words.
inline void blake3_g(std::array<u32, 16>& v, usize a, usize b, usize c, usize d, u32 x, u32 y) noexcept {
    v[a] = v[a] + v[b] + x;
    v[d] = std::rotr(v[d] ^ v[a], 16);
    v[c] = v[c] + v[d];
    v[b] = std::rotr(v[b] ^ v[c], 12);
    v[a] = v[a] + v[b] + y;
    v[d] = std::rotr(v[d] ^ v[a], 8);
    v[c] = v[c] + v[d];
    v[b] = std::rotr(v[b] ^ v[c], 7);
}

/// The BLAKE3 compression function. Gives the first 8 words of the output: the next chaining value.
std::array<u32, 8> blake3_compress(const std::array<u32, 8>& cv, const u8* block, u32 block_len, u64 counter,
                                   u32 flags) noexcept {
    std::array<u32, 16> m{};
    for (usize i = 0; i < 16; ++i) {
        m[i] = load_le32(block + 4 * i);
    }
    std::array<u32, 16> v{cv[0],
                          cv[1],
                          cv[2],
                          cv[3],
                          cv[4],
                          cv[5],
                          cv[6],
                          cv[7],
                          kBlake3Iv[0],
                          kBlake3Iv[1],
                          kBlake3Iv[2],
                          kBlake3Iv[3],
                          static_cast<u32>(counter),
                          static_cast<u32>(counter >> 32U),
                          block_len,
                          flags};
    for (int round = 0; round < 7; ++round) {
        blake3_g(v, 0, 4, 8, 12, m[0], m[1]);
        blake3_g(v, 1, 5, 9, 13, m[2], m[3]);
        blake3_g(v, 2, 6, 10, 14, m[4], m[5]);
        blake3_g(v, 3, 7, 11, 15, m[6], m[7]);
        blake3_g(v, 0, 5, 10, 15, m[8], m[9]);
        blake3_g(v, 1, 6, 11, 12, m[10], m[11]);
        blake3_g(v, 2, 7, 8, 13, m[12], m[13]);
        blake3_g(v, 3, 4, 9, 14, m[14], m[15]);
        if (round < 6) {
            std::array<u32, 16> p{};
            for (usize i = 0; i < 16; ++i) {
                p[i] = m[kBlake3Permutation[i]];
            }
            m = p;
        }
    }
    std::array<u32, 8> out{};
    for (usize i = 0; i < 8; ++i) {
        out[i] = v[i] ^ v[i + 8];
    }
    return out;
}

/// Gives the chaining value of a BLAKE3 parent node from its two children.
std::array<u32, 8> blake3_parent(const std::array<u32, 8>& left, const std::array<u32, 8>& right, u32 flags) noexcept {
    std::array<u8, 64> block{};
    for (usize i = 0; i < 8; ++i) {
        store_le32(block.data() + 4 * i, left[i]);
        store_le32(block.data() + 32 + 4 * i, right[i]);
    }
    return blake3_compress(kBlake3Iv, block.data(), 64, 0, kParent | flags);
}

}  // namespace

/// Uses the byte table.
void Crc16::update(std::span<const u8> data) noexcept {
    u16 c = state_;
    for (const u8 b : data) {
        c = static_cast<u16>(kCrc16Table[(c ^ b) & 0xFFU] ^ (c >> 8U));
    }
    state_ = c;
}

/// Uses the byte table.
void Crc64::update(std::span<const u8> data) noexcept {
    u64 c = state_;
    for (const u8 b : data) {
        c = kCrc64Table[(c ^ b) & 0xFFU] ^ (c >> 8U);
    }
    state_ = c;
}

/// Starts with the SHA-512 initial value.
Sha512::Sha512() noexcept : state_(kSha512Iv) {}

/// Fills the buffer, and processes each full block.
void Sha512::update(std::span<const u8> data) noexcept {
    usize used = static_cast<usize>(length_ % 128);
    length_ += data.size();
    usize at = 0;
    if (used > 0) {
        const usize n = std::min(data.size(), 128 - used);
        std::memcpy(buffer_.data() + used, data.data(), n);
        used += n;
        at = n;
        if (used < 128) {
            return;
        }
        block(buffer_.data());
    }
    for (; at + 128 <= data.size(); at += 128) {
        block(data.data() + at);
    }
    if (at < data.size()) {
        std::memcpy(buffer_.data(), data.data() + at, data.size() - at);
    }
}

/// Adds the bytes of the text.
void Sha512::update(std::string_view data) noexcept {
    update(bytes_of(data));
}

/// Adds the 80h byte, the zero bytes and the 128-bit length in bits, then gives the state big-endian.
Sha512Digest Sha512::finish() noexcept {
    const u64 bits = length_ * 8;
    const usize used = static_cast<usize>(length_ % 128);
    std::array<u8, 256> pad{};
    pad[0] = 0x80;
    const usize pad_len = (used < 112 ? 112 - used : 240 - used);
    for (int i = 0; i < 8; ++i) {
        pad[pad_len + 8 + static_cast<usize>(i)] = static_cast<u8>(bits >> (56U - 8U * static_cast<unsigned>(i)));
    }
    pad[pad_len + 7] = static_cast<u8>(length_ >> 61U);
    const u64 saved = length_;
    update(std::span<const u8>(pad.data(), pad_len + 16));
    length_ = saved;
    Sha512Digest out{};
    for (usize i = 0; i < 8; ++i) {
        for (usize k = 0; k < 8; ++k) {
            out[i * 8 + k] = static_cast<u8>(state_[i] >> (56U - 8U * k));
        }
    }
    return out;
}

/// The SHA-512 compression of FIPS 180-4, section 6.4.2.
void Sha512::block(const u8* data) noexcept {
    std::array<u64, 80> w{};
    for (usize t = 0; t < 16; ++t) {
        w[t] = load_be64(data + 8 * t);
    }
    for (usize t = 16; t < 80; ++t) {
        const u64 s0 = std::rotr(w[t - 15], 1) ^ std::rotr(w[t - 15], 8) ^ (w[t - 15] >> 7U);
        const u64 s1 = std::rotr(w[t - 2], 19) ^ std::rotr(w[t - 2], 61) ^ (w[t - 2] >> 6U);
        w[t] = w[t - 16] + s0 + w[t - 7] + s1;
    }
    u64 a = state_[0], b = state_[1], c = state_[2], d = state_[3];
    u64 e = state_[4], f = state_[5], g = state_[6], h = state_[7];
    for (usize t = 0; t < 80; ++t) {
        const u64 s1 = std::rotr(e, 14) ^ std::rotr(e, 18) ^ std::rotr(e, 41);
        const u64 ch = (e & f) ^ (~e & g);
        const u64 t1 = h + s1 + ch + kSha512K[t] + w[t];
        const u64 s0 = std::rotr(a, 28) ^ std::rotr(a, 34) ^ std::rotr(a, 39);
        const u64 maj = (a & b) ^ (a & c) ^ (b & c);
        const u64 t2 = s0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    state_[0] += a;
    state_[1] += b;
    state_[2] += c;
    state_[3] += d;
    state_[4] += e;
    state_[5] += f;
    state_[6] += g;
    state_[7] += h;
}

/// Fills the buffer, and absorbs each full block.
template <usize Bytes>
void Sha3<Bytes>::update(std::span<const u8> data) noexcept {
    for (usize at = 0; at < data.size();) {
        const usize n = std::min(data.size() - at, buffer_.size() - used_);
        std::memcpy(buffer_.data() + used_, data.data() + at, n);
        used_ += n;
        at += n;
        if (used_ == buffer_.size()) {
            absorb();
        }
    }
}

/// Adds the bytes of the text.
template <usize Bytes>
void Sha3<Bytes>::update(std::string_view data) noexcept {
    update(bytes_of(data));
}

/// Pads with the SHA-3 domain bits 06h and the final 80h bit, absorbs, and gives the first Bytes bytes of the state.
template <usize Bytes>
typename Sha3<Bytes>::Digest Sha3<Bytes>::finish() noexcept {
    std::fill(buffer_.begin() + static_cast<std::ptrdiff_t>(used_), buffer_.end(), u8{0});
    buffer_[used_] ^= 0x06;
    buffer_[buffer_.size() - 1] ^= 0x80;
    absorb();
    Digest out{};
    for (usize i = 0; i < out.size(); ++i) {
        out[i] = static_cast<u8>(state_[i / 8] >> (8U * (i % 8)));
    }
    return out;
}

/// XORs the block into the lanes, then runs the 24 rounds of Keccak-f[1600] (FIPS 202, section 3.3).
template <usize Bytes>
void Sha3<Bytes>::absorb() noexcept {
    for (usize i = 0; i < buffer_.size() / 8; ++i) {
        state_[i] ^= load_le64(buffer_.data() + 8 * i);
    }
    used_ = 0;
    auto& a = state_;
    for (const u64 rc : kKeccakRc) {
        // Theta.
        std::array<u64, 5> c{};
        for (usize x = 0; x < 5; ++x) {
            c[x] = a[x] ^ a[x + 5] ^ a[x + 10] ^ a[x + 15] ^ a[x + 20];
        }
        for (usize x = 0; x < 5; ++x) {
            const u64 d = c[(x + 4) % 5] ^ std::rotl(c[(x + 1) % 5], 1);
            for (usize y = 0; y < 25; y += 5) {
                a[x + y] ^= d;
            }
        }
        // Rho and pi: lane (x, y) goes to (y, 2x + 3y).
        std::array<u64, 25> b{};
        for (usize x = 0; x < 5; ++x) {
            for (usize y = 0; y < 5; ++y) {
                b[y + 5 * ((2 * x + 3 * y) % 5)] = std::rotl(a[x + 5 * y], kKeccakRho[x + 5 * y]);
            }
        }
        // Chi.
        for (usize y = 0; y < 25; y += 5) {
            for (usize x = 0; x < 5; ++x) {
                a[x + y] = b[x + y] ^ (~b[(x + 1) % 5 + y] & b[(x + 2) % 5 + y]);
            }
        }
        // Iota.
        a[0] ^= rc;
    }
}

template class Sha3<32>;
template class Sha3<64>;

/// Sets h to the IV with the parameter block: 64 bytes of output, no key, fanout and depth 1.
Blake2b::Blake2b() noexcept : h_(kSha512Iv) {
    h_[0] ^= 0x01010000ULL ^ 64ULL;
}

/// Keeps the last block in the buffer, so that finish() can compress it with the final flag.
void Blake2b::update(std::span<const u8> data) noexcept {
    for (usize at = 0; at < data.size();) {
        if (used_ == buffer_.size()) {
            count_ += buffer_.size();
            compress(false);
            used_ = 0;
        }
        const usize n = std::min(data.size() - at, buffer_.size() - used_);
        std::memcpy(buffer_.data() + used_, data.data() + at, n);
        used_ += n;
        at += n;
    }
}

/// Adds the bytes of the text.
void Blake2b::update(std::string_view data) noexcept {
    update(bytes_of(data));
}

/// Compresses the last block, padded with zeros, with the final flag, and gives h little-endian.
Blake2bDigest Blake2b::finish() noexcept {
    count_ += used_;
    std::fill(buffer_.begin() + static_cast<std::ptrdiff_t>(used_), buffer_.end(), u8{0});
    compress(true);
    Blake2bDigest out{};
    for (usize i = 0; i < out.size(); ++i) {
        out[i] = static_cast<u8>(h_[i / 8] >> (8U * (i % 8)));
    }
    return out;
}

/// The function F of RFC 7693, section 3.2, with 12 rounds.
void Blake2b::compress(bool last) noexcept {
    std::array<u64, 16> m{};
    for (usize i = 0; i < 16; ++i) {
        m[i] = load_le64(buffer_.data() + 8 * i);
    }
    std::array<u64, 16> v{};
    for (usize i = 0; i < 8; ++i) {
        v[i] = h_[i];
        v[i + 8] = kSha512Iv[i];
    }
    v[12] ^= count_;
    if (last) {
        v[14] = ~v[14];
    }
    auto g = [&v](usize a, usize b, usize c, usize d, u64 x, u64 y) {
        v[a] = v[a] + v[b] + x;
        v[d] = std::rotr(v[d] ^ v[a], 32);
        v[c] = v[c] + v[d];
        v[b] = std::rotr(v[b] ^ v[c], 24);
        v[a] = v[a] + v[b] + y;
        v[d] = std::rotr(v[d] ^ v[a], 16);
        v[c] = v[c] + v[d];
        v[b] = std::rotr(v[b] ^ v[c], 63);
    };
    for (usize r = 0; r < 12; ++r) {
        const auto& s = kBlake2Sigma[r % 10];
        g(0, 4, 8, 12, m[s[0]], m[s[1]]);
        g(1, 5, 9, 13, m[s[2]], m[s[3]]);
        g(2, 6, 10, 14, m[s[4]], m[s[5]]);
        g(3, 7, 11, 15, m[s[6]], m[s[7]]);
        g(0, 5, 10, 15, m[s[8]], m[s[9]]);
        g(1, 6, 11, 12, m[s[10]], m[s[11]]);
        g(2, 7, 8, 13, m[s[12]], m[s[13]]);
        g(3, 4, 9, 14, m[s[14]], m[s[15]]);
    }
    for (usize i = 0; i < 8; ++i) {
        h_[i] ^= v[i] ^ v[i + 8];
    }
}

/// Compresses each full block when more bytes follow, and ends each full chunk when more bytes follow. The last block
/// of the input stays in the buffer for finish().
void Blake3::update(std::span<const u8> data) noexcept {
    if (!started_) {
        chunk_cv_ = kBlake3Iv;
        started_ = true;
    }
    for (usize at = 0; at < data.size();) {
        if (block_used_ == block_.size()) {
            if (blocks_done_ == kChunkBytes / 64 - 1) {
                end_chunk();
            } else {
                const u32 flags = blocks_done_ == 0 ? u32{kChunkStart} : 0U;
                chunk_cv_ = blake3_compress(chunk_cv_, block_.data(), 64, chunk_, flags);
                ++blocks_done_;
                block_used_ = 0;
            }
        }
        const usize n = std::min(data.size() - at, block_.size() - block_used_);
        std::memcpy(block_.data() + block_used_, data.data() + at, n);
        block_used_ += n;
        at += n;
    }
}

/// Adds the bytes of the text.
void Blake3::update(std::string_view data) noexcept {
    update(bytes_of(data));
}

/// Compresses the last block of the chunk with the chunk end flag, merges the complete subtrees, and starts the next
/// chunk.
void Blake3::end_chunk() noexcept {
    const u32 flags = (blocks_done_ == 0 ? u32{kChunkStart} : 0U) | kChunkEnd;
    auto cv = blake3_compress(chunk_cv_, block_.data(), 64, chunk_, flags);
    ++chunk_;
    // Each trailing zero bit of the chunk count is a pair of subtrees of the same size to merge.
    for (u64 total = chunk_; (total & 1U) == 0; total >>= 1U) {
        cv = blake3_parent(stack_[--stack_used_], cv, 0);
    }
    stack_[stack_used_++] = cv;
    chunk_cv_ = kBlake3Iv;
    blocks_done_ = 0;
    block_used_ = 0;
}

/// Compresses the last block of the last chunk, then the parents from the top of the stack; the last compression has
/// the root flag.
Blake3Digest Blake3::finish() noexcept {
    if (!started_) {
        chunk_cv_ = kBlake3Iv;
        started_ = true;
    }
    std::fill(block_.begin() + static_cast<std::ptrdiff_t>(block_used_), block_.end(), u8{0});
    const u32 chunk_flags = (blocks_done_ == 0 ? u32{kChunkStart} : 0U) | kChunkEnd;
    std::array<u32, 8> out{};
    if (stack_used_ == 0) {
        out = blake3_compress(chunk_cv_, block_.data(), static_cast<u32>(block_used_), chunk_, chunk_flags | kRoot);
    } else {
        auto cv = blake3_compress(chunk_cv_, block_.data(), static_cast<u32>(block_used_), chunk_, chunk_flags);
        for (usize i = stack_used_; i-- > 0;) {
            cv = blake3_parent(stack_[i], cv, i == 0 ? u32{kRoot} : 0U);
        }
        out = cv;
    }
    Blake3Digest digest{};
    for (usize i = 0; i < 8; ++i) {
        store_le32(digest.data() + 4 * i, out[i]);
    }
    return digest;
}

namespace {

/// The CRC-32C tables for eight bytes at a time: table 0 is the table for one byte, and table k gives the effect of a
/// byte that is k bytes before the end of the group.
constexpr std::array<std::array<u32, 256>, 8> make_crc32c_tables() noexcept {
    std::array<std::array<u32, 256>, 8> t{};
    t[0] = make_reflected_table<u32>(0x82F63B78U);
    for (usize k = 1; k < 8; ++k) {
        for (usize i = 0; i < 256; ++i) {
            t[k][i] = (t[k - 1][i] >> 8U) ^ t[0][t[k - 1][i] & 0xFFU];
        }
    }
    return t;
}

/// The CRC-32C tables.
constexpr auto kCrc32cTables = make_crc32c_tables();

/// The SHA-224 initial value (FIPS 180-4, section 5.3.2).
constexpr std::array<u32, 8> kSha224Iv{0xc1059ed8U, 0x367cd507U, 0x3070dd17U, 0xf70e5939U,
                                       0xffc00b31U, 0x68581511U, 0x64f98fa7U, 0xbefa4fa4U};

/// The SHA-384 initial value (FIPS 180-4, section 5.3.4).
constexpr std::array<u64, 8> kSha384Iv{0xcbbb9d5dc1059ed8ULL, 0x629a292a367cd507ULL, 0x9159015a3070dd17ULL,
                                       0x152fecd8f70e5939ULL, 0x67332667ffc00b31ULL, 0x8eb44a8768581511ULL,
                                       0xdb0c2e0d64f98fa7ULL, 0x47b5481dbefa4fa4ULL};

/// The SHA-512/256 initial value (FIPS 180-4, section 5.3.6.2).
constexpr std::array<u64, 8> kSha512_256Iv{0x22312194fc2bf72cULL, 0x9f555fa3c84c64c2ULL, 0x2393b86b6f53b151ULL,
                                           0x963877195940eabdULL, 0x96283ee2a88effe3ULL, 0xbe5e1e2553863992ULL,
                                           0x2b0199fc2c85b8aaULL, 0x0eb72ddc81c52ca2ULL};

/// The BLAKE2s IV, the same as the SHA-256 initial value.
constexpr std::array<u32, 8> kBlake2sIv{0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
                                        0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U};

/// The largest count of bytes that Adler-32 can add before the sums must be reduced (RFC 1950, NMAX).
constexpr usize kAdlerBlock = 5552;

/// The Adler-32 modulus: the largest prime below 65536.
constexpr u32 kAdlerMod = 65521;

}  // namespace

/// Adds the bytes to the two sums, and reduces them after each 5552 bytes.
void Adler32::update(std::span<const u8> data) noexcept {
    u32 a = a_;
    u32 b = b_;
    for (usize at = 0; at < data.size();) {
        const usize n = std::min(kAdlerBlock, data.size() - at);
        for (usize i = 0; i < n; ++i) {
            a += data[at + i];
            b += a;
        }
        a %= kAdlerMod;
        b %= kAdlerMod;
        at += n;
    }
    a_ = a;
    b_ = b;
}

/// Adds eight bytes at a time with the eight tables, then the last bytes one at a time.
void Crc32c::update(std::span<const u8> data) noexcept {
    u32 c = state_;
    usize at = 0;
    const auto& t = kCrc32cTables;
    for (; at + 8 <= data.size(); at += 8) {
        const u8* p = data.data() + at;
        const u32 lo = c ^ load_le32(p);
        const u32 hi = load_le32(p + 4);
        c = t[7][lo & 0xFFU] ^ t[6][(lo >> 8U) & 0xFFU] ^ t[5][(lo >> 16U) & 0xFFU] ^ t[4][lo >> 24U] ^
            t[3][hi & 0xFFU] ^ t[2][(hi >> 8U) & 0xFFU] ^ t[1][(hi >> 16U) & 0xFFU] ^ t[0][hi >> 24U];
    }
    for (; at < data.size(); ++at) {
        c = t[0][(c ^ data[at]) & 0xFFU] ^ (c >> 8U);
    }
    state_ = c;
}

/// Starts SHA-256 with the SHA-224 initial value.
Sha224::Sha224() noexcept : core_(kSha224Iv) {}

/// Gives the first 28 bytes of the SHA-256 result.
Sha224Digest Sha224::finish() noexcept {
    const auto full = core_.finish();
    Sha224Digest out{};
    std::copy_n(full.begin(), out.size(), out.begin());
    return out;
}

/// Starts SHA-512 with the SHA-384 initial value.
Sha384::Sha384() noexcept : core_(kSha384Iv) {}

/// Gives the first 48 bytes of the SHA-512 result.
Sha384Digest Sha384::finish() noexcept {
    const auto full = core_.finish();
    Sha384Digest out{};
    std::copy_n(full.begin(), out.size(), out.begin());
    return out;
}

/// Starts SHA-512 with the SHA-512/256 initial value.
Sha512_256::Sha512_256() noexcept : core_(kSha512_256Iv) {}

/// Gives the first 32 bytes of the SHA-512 result.
Sha512_256Digest Sha512_256::finish() noexcept {
    const auto full = core_.finish();
    Sha512_256Digest out{};
    std::copy_n(full.begin(), out.size(), out.begin());
    return out;
}

/// Sets h to the IV with the parameter block: 32 bytes of output, no key, fanout and depth 1.
Blake2s::Blake2s() noexcept : h_(kBlake2sIv) {
    h_[0] ^= 0x01010000U ^ 32U;
}

/// Keeps the last block in the buffer, so that finish() can compress it with the final flag.
void Blake2s::update(std::span<const u8> data) noexcept {
    for (usize at = 0; at < data.size();) {
        if (used_ == buffer_.size()) {
            count_ += buffer_.size();
            compress(false);
            used_ = 0;
        }
        const usize n = std::min(data.size() - at, buffer_.size() - used_);
        std::memcpy(buffer_.data() + used_, data.data() + at, n);
        used_ += n;
        at += n;
    }
}

/// Compresses the last block, padded with zeros, with the final flag, and gives h little-endian.
Blake2sDigest Blake2s::finish() noexcept {
    count_ += used_;
    std::fill(buffer_.begin() + static_cast<std::ptrdiff_t>(used_), buffer_.end(), u8{0});
    compress(true);
    Blake2sDigest out{};
    for (usize i = 0; i < out.size(); ++i) {
        out[i] = static_cast<u8>(h_[i / 4] >> (8U * (i % 4)));
    }
    return out;
}

/// The function F of RFC 7693, section 3.2, for BLAKE2s: 32-bit words, 10 rounds, rotations 16, 12, 8 and 7.
void Blake2s::compress(bool last) noexcept {
    std::array<u32, 16> m{};
    for (usize i = 0; i < 16; ++i) {
        m[i] = load_le32(buffer_.data() + 4 * i);
    }
    std::array<u32, 16> v{};
    for (usize i = 0; i < 8; ++i) {
        v[i] = h_[i];
        v[i + 8] = kBlake2sIv[i];
    }
    v[12] ^= static_cast<u32>(count_);
    v[13] ^= static_cast<u32>(count_ >> 32U);
    if (last) {
        v[14] = ~v[14];
    }
    auto g = [&v](usize a, usize b, usize c, usize d, u32 x, u32 y) {
        v[a] = v[a] + v[b] + x;
        v[d] = std::rotr(v[d] ^ v[a], 16);
        v[c] = v[c] + v[d];
        v[b] = std::rotr(v[b] ^ v[c], 12);
        v[a] = v[a] + v[b] + y;
        v[d] = std::rotr(v[d] ^ v[a], 8);
        v[c] = v[c] + v[d];
        v[b] = std::rotr(v[b] ^ v[c], 7);
    };
    for (usize r = 0; r < 10; ++r) {
        const auto& s = kBlake2Sigma[r];
        g(0, 4, 8, 12, m[s[0]], m[s[1]]);
        g(1, 5, 9, 13, m[s[2]], m[s[3]]);
        g(2, 6, 10, 14, m[s[4]], m[s[5]]);
        g(3, 7, 11, 15, m[s[6]], m[s[7]]);
        g(0, 5, 10, 15, m[s[8]], m[s[9]]);
        g(1, 6, 11, 12, m[s[10]], m[s[11]]);
        g(2, 7, 8, 13, m[s[12]], m[s[13]]);
        g(3, 4, 9, 14, m[s[14]], m[s[15]]);
    }
    for (usize i = 0; i < 8; ++i) {
        h_[i] ^= v[i] ^ v[i + 8];
    }
}

/// Fills the buffer, and processes each full block.
void Md4::update(std::span<const u8> data) noexcept {
    usize used = static_cast<usize>(length_ % 64);
    length_ += data.size();
    usize at = 0;
    if (used > 0) {
        const usize n = std::min(data.size(), 64 - used);
        std::memcpy(buffer_.data() + used, data.data(), n);
        used += n;
        at = n;
        if (used < 64) {
            return;
        }
        block(buffer_.data());
    }
    for (; at + 64 <= data.size(); at += 64) {
        block(data.data() + at);
    }
    if (at < data.size()) {
        std::memcpy(buffer_.data(), data.data() + at, data.size() - at);
    }
}

/// Adds the 80h byte, the zero bytes and the 64-bit length in bits (little-endian), then gives the state
/// little-endian (RFC 1320, sections 3.1 to 3.5).
Md4Digest Md4::finish() noexcept {
    const u64 bits = length_ * 8;
    const usize used = static_cast<usize>(length_ % 64);
    std::array<u8, 128> pad{};
    pad[0] = 0x80;
    const usize pad_len = used < 56 ? 56 - used : 120 - used;
    for (usize i = 0; i < 8; ++i) {
        pad[pad_len + i] = static_cast<u8>(bits >> (8U * i));
    }
    update(std::span<const u8>(pad.data(), pad_len + 8));
    Md4Digest out{};
    for (usize i = 0; i < 4; ++i) {
        store_le32(out.data() + 4 * i, state_[i]);
    }
    return out;
}

/// The three rounds of RFC 1320, section 3.4.
void Md4::block(const u8* data) noexcept {
    std::array<u32, 16> x{};
    for (usize i = 0; i < 16; ++i) {
        x[i] = load_le32(data + 4 * i);
    }
    u32 a = state_[0];
    u32 b = state_[1];
    u32 c = state_[2];
    u32 d = state_[3];
    const auto step = [](u32& w, u32 f, u32 k, int s) { w = std::rotl(w + f + k, s); };
    constexpr std::array<int, 4> s1{3, 7, 11, 19};
    for (usize i = 0; i < 16; i += 4) {
        step(a, (b & c) | (~b & d), x[i], s1[0]);
        step(d, (a & b) | (~a & c), x[i + 1], s1[1]);
        step(c, (d & a) | (~d & b), x[i + 2], s1[2]);
        step(b, (c & d) | (~c & a), x[i + 3], s1[3]);
    }
    constexpr u32 k2 = 0x5A827999U;
    constexpr std::array<int, 4> s2{3, 5, 9, 13};
    const auto g = [](u32 p, u32 q, u32 r) { return (p & q) | (p & r) | (q & r); };
    for (usize i = 0; i < 4; ++i) {
        step(a, g(b, c, d), x[i] + k2, s2[0]);
        step(d, g(a, b, c), x[i + 4] + k2, s2[1]);
        step(c, g(d, a, b), x[i + 8] + k2, s2[2]);
        step(b, g(c, d, a), x[i + 12] + k2, s2[3]);
    }
    constexpr u32 k3 = 0x6ED9EBA1U;
    constexpr std::array<int, 4> s3{3, 9, 11, 15};
    constexpr std::array<usize, 4> order{0, 2, 1, 3};
    for (const usize i : order) {
        step(a, b ^ c ^ d, x[i] + k3, s3[0]);
        step(d, a ^ b ^ c, x[i + 8] + k3, s3[1]);
        step(c, d ^ a ^ b, x[i + 4] + k3, s3[2]);
        step(b, c ^ d ^ a, x[i + 12] + k3, s3[3]);
    }
    state_[0] += a;
    state_[1] += b;
    state_[2] += c;
    state_[3] += d;
}

/// Adds the bytes to the part, and ends each part that becomes full.
void Ed2k::update(std::span<const u8> data) noexcept {
    for (usize at = 0; at < data.size();) {
        const usize n = static_cast<usize>(std::min<u64>(data.size() - at, kPartBytes - part_used_));
        part_.update(data.subspan(at, n));
        part_used_ += n;
        at += n;
        if (part_used_ == kPartBytes) {
            const auto digest = part_.finish();
            if (parts_ == 0) {
                first_ = digest;
            }
            list_.update(digest);
            ++parts_;
            part_ = Md4{};
            part_used_ = 0;
        }
    }
}

/// Gives the MD4 of a file of one part, else the MD4 of the list of the part digests.
Md4Digest Ed2k::finish() noexcept {
    if (parts_ == 0) {
        return part_.finish();
    }
    if (part_used_ == 0) {
        return parts_ == 1 ? first_ : list_.finish();
    }
    list_.update(part_.finish());
    return list_.finish();
}

namespace {

static_assert(sizeof(XXH3_state_t) <= 640 && alignof(XXH3_state_t) <= 64, "The XXH3 state does not fit in Xxh3");

/// Gives the XXH3 state in the storage of an Xxh3.
XXH3_state_t* xxh3_state(std::array<std::byte, 640>& storage) noexcept {
    return reinterpret_cast<XXH3_state_t*>(storage.data());
}

/// Gives the XXH3 state in the storage of an Xxh3.
const XXH3_state_t* xxh3_state(const std::array<std::byte, 640>& storage) noexcept {
    return reinterpret_cast<const XXH3_state_t*>(storage.data());
}

}  // namespace

/// Starts the state with seed 0 and the default secret. The 64-bit and the 128-bit digests use the same state.
Xxh3::Xxh3() noexcept {
    XXH3_INITSTATE(xxh3_state(state_));
    (void)XXH3_64bits_reset(xxh3_state(state_));
}

/// Adds the bytes to the state.
void Xxh3::update(std::span<const u8> data) noexcept {
    (void)XXH3_64bits_update(xxh3_state(state_), data.data(), data.size());
}

/// Gives the 64-bit digest of the bytes so far.
u64 Xxh3::value64() const noexcept {
    return XXH3_64bits_digest(xxh3_state(state_));
}

/// Gives the 128-bit digest of the bytes so far, high 64 bits first.
Xxh3_128Digest Xxh3::value128() const noexcept {
    const XXH128_hash_t h = XXH3_128bits_digest(xxh3_state(state_));
    Xxh3_128Digest out{};
    for (usize i = 0; i < 8; ++i) {
        out[i] = static_cast<u8>(h.high64 >> (56U - 8U * i));
        out[i + 8] = static_cast<u8>(h.low64 >> (56U - 8U * i));
    }
    return out;
}

}  // namespace dc
