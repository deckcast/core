// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/cd_sector.hpp>

#include "le_bytes.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>

namespace dc::fs {

using detail::put_le32;

namespace {

/// The EDC polynomial x^32 + x^31 + x^16 + x^15 + x^4 + x^3 + x + 1 without x^32, with the bits
/// in reverse order (bit 0 is x^31), because the CRC takes the least significant bit first.
constexpr u32 kEdcPolynomial = 0xD8018001U;

/// The GF(2^8) field polynomial x^8 + x^4 + x^3 + x^2 + 1 of ECMA-130 Annex A.
constexpr u32 kFieldPolynomial = 0x11DU;

/// The number of 16-bit words that the P parity covers: 24 rows of 43 columns.
constexpr usize kPDataWords = 24 * 43;
/// The number of 16-bit words that the Q parity covers: 26 rows of 43 columns.
constexpr usize kQDataWords = 26 * 43;

/// The tables of the EDC and of the parity.
struct Tables {
    std::array<u32, 256> edc{};     ///< The CRC of each byte value.
    std::array<u8, 256> times_a{};  ///< x * alpha in GF(2^8).
    std::array<u8, 256> over_a1{};  ///< x / (alpha + 1) in GF(2^8).
};

/// Makes the tables at compile time.
constexpr Tables make_tables() noexcept {
    Tables t;
    for (u32 i = 0; i < 256; ++i) {
        u32 c = i;
        for (int k = 0; k < 8; ++k) {
            c = (c & 1U) != 0 ? (c >> 1) ^ kEdcPolynomial : c >> 1;
        }
        t.edc[i] = c;
        u32 x = i << 1;
        if ((x & 0x100U) != 0) {
            x ^= kFieldPolynomial;
        }
        t.times_a[i] = static_cast<u8>(x);
    }
    // y = x / (alpha + 1) is the value with y * (alpha + 1) = x, and y * (alpha + 1) = y * alpha + y.
    for (u32 y = 0; y < 256; ++y) {
        t.over_a1[t.times_a[y] ^ y] = static_cast<u8>(y);
    }
    return t;
}

constexpr Tables kTables = make_tables();

/// The slices of the EDC table for eight bytes at a time: slice k gives the CRC of a byte followed by k zero bytes.
using EdcSlices = std::array<std::array<u32, 256>, 8>;

/// Makes the slices at compile time from the table of one byte.
constexpr EdcSlices make_edc_slices() noexcept {
    EdcSlices s{};
    s[0] = kTables.edc;
    for (usize k = 1; k < s.size(); ++k) {
        for (usize i = 0; i < 256; ++i) {
            s[k][i] = (s[k - 1][i] >> 8) ^ s[0][s[k - 1][i] & 0xFFU];
        }
    }
    return s;
}

constexpr EdcSlices kEdcSlices = make_edc_slices();

/// Makes the scrambler sequence of a sector at compile time: a 15-bit shift register with the polynomial
/// x^15 + x + 1 that starts at 1, least significant bit first. The 12 bytes of the sync get zeros.
constexpr std::array<u8, kRawSectorBytes> make_scrambler() noexcept {
    std::array<u8, kRawSectorBytes> s{};
    u32 state = 1;
    for (usize i = 12; i < s.size(); ++i) {
        s[i] = static_cast<u8>(state & 0xFFU);
        for (int bit = 0; bit < 8; ++bit) {
            state = (state >> 1U) | (((state ^ (state >> 1U)) & 1U) << 14U);
        }
    }
    return s;
}

constexpr std::array<u8, kRawSectorBytes> kScrambler = make_scrambler();

/// Gives the two parity symbols of a Reed-Solomon vector whose check equations are: the sum of all
/// symbols is 0, and the sum of symbol k times alpha^(n-1-k) is 0. s0 is the sum of the data
/// symbols and s1 the weighted sum of the data symbols, with the weights of their places.
constexpr std::pair<u8, u8> solve_parity(u8 s0, u8 s1) noexcept {
    // a has weight alpha and b has weight 1: a + b = s0 and alpha * a + b = s1.
    const u8 a = kTables.over_a1[s0 ^ s1];
    return {a, static_cast<u8>(s0 ^ a)};
}

/// Writes the sync pattern and the address of a logical sector in BCD minutes, seconds and frames.
void put_sync_and_address(std::span<u8, kRawSectorBytes> out, u32 sector, u8 mode) noexcept {
    out[0] = 0;
    std::fill_n(out.begin() + 1, 10, u8{0xFF});
    out[11] = 0;
    const BcdAddress address = bcd_address(sector + kSectorAddressOffset);
    out[12] = address.minute;
    out[13] = address.second;
    out[14] = address.frame;
    out[15] = mode;
}

/// Writes the subheader two times, after the header.
void put_subheader(std::span<u8, kRawSectorBytes> out, const XaSubheader& subheader) noexcept {
    const std::array<u8, 4> sub{subheader.file, subheader.channel, subheader.submode, subheader.coding};
    std::memcpy(out.data() + 16, sub.data(), 4);
    std::memcpy(out.data() + 20, sub.data(), 4);
}

/// The place of the EDC of a Form 2 sector, and the number of bytes that it covers: the subheader and the user data.
constexpr usize kForm2Edc = 2348;
constexpr usize kForm2Covered = 8 + kForm2SectorBytes;

}  // namespace

/// Takes the CRC from 0 with the slices, eight bytes at a time (the bytes are read in order, so the result does not
/// depend on the byte order of the machine), then one byte at a time for the rest.
u32 cd_edc(std::span<const u8> bytes) noexcept {
    u32 crc = 0;
    const u8* p = bytes.data();
    usize n = bytes.size();
    const auto& t = kEdcSlices;
    for (; n >= 8; n -= 8, p += 8) {
        const u32 lo = crc ^ (u32{p[0]} | (u32{p[1]} << 8U) | (u32{p[2]} << 16U) | (u32{p[3]} << 24U));
        crc = t[7][lo & 0xFFU] ^ t[6][(lo >> 8U) & 0xFFU] ^ t[5][(lo >> 16U) & 0xFFU] ^ t[4][lo >> 24U] ^ t[3][p[4]] ^
              t[2][p[5]] ^ t[1][p[6]] ^ t[0][p[7]];
    }
    for (; n > 0; --n, ++p) {
        crc = (crc >> 8) ^ kTables.edc[(crc ^ *p) & 0xFFU];
    }
    return crc;
}

/// Computes the 86 P vectors, then the 52 Q vectors, which also cover the P parity. Word w of byte
/// plane b is byte 12 + 2w + b of the sector.
void put_cd_parity(std::span<u8, kRawSectorBytes> sector, bool mode2) noexcept {
    std::array<u8, 4> header{};
    u8* base = sector.data() + 12;
    if (mode2) {
        std::memcpy(header.data(), base, 4);
        std::memset(base, 0, 4);
    }
    for (usize plane = 0; plane < 2; ++plane) {
        // P: column n holds words n + 43k for k = 0 to 25. Words 1032 to 1117 are the parity.
        for (usize n = 0; n < 43; ++n) {
            u8 s0 = 0;
            u8 acc = 0;
            for (usize w = n; w < kPDataWords; w += 43) {
                const u8 v = base[2 * w + plane];
                s0 ^= v;
                acc = static_cast<u8>(kTables.times_a[acc] ^ v);
            }
            const auto [a, b] = solve_parity(s0, kTables.times_a[kTables.times_a[acc]]);
            base[2 * (kPDataWords + n) + plane] = a;
            base[2 * (kPDataWords + 43 + n) + plane] = b;
        }
        // Q: diagonal n holds words (44m + 43n) mod 1118 for m = 0 to 42, then the parity words
        // 1118 + n and 1144 + n.
        for (usize n = 0; n < 26; ++n) {
            u8 s0 = 0;
            u8 acc = 0;
            usize w = 43 * n;
            for (usize m = 0; m < 43; ++m) {
                const u8 v = base[2 * w + plane];
                s0 ^= v;
                acc = static_cast<u8>(kTables.times_a[acc] ^ v);
                w += 44;
                if (w >= kQDataWords) {
                    w -= kQDataWords;
                }
            }
            const auto [a, b] = solve_parity(s0, kTables.times_a[kTables.times_a[acc]]);
            base[2 * (kQDataWords + n) + plane] = a;
            base[2 * (kQDataWords + 26 + n) + plane] = b;
        }
    }
    if (mode2) {
        std::memcpy(base, header.data(), 4);
    }
}

/// Mode 1: the EDC covers bytes 0 to 2063, and bytes 2068 to 2075 are zero.
void encode_mode1_sector(u32 sector, std::span<const u8, kUserSectorBytes> user,
                         std::span<u8, kRawSectorBytes> out) noexcept {
    put_sync_and_address(out, sector, 1);
    std::memcpy(out.data() + 16, user.data(), kUserSectorBytes);
    put_le32(out.data() + 2064, cd_edc(std::span<const u8>(out.data(), 2064)));
    std::memset(out.data() + 2068, 0, 8);
    put_cd_parity(out, false);
}

/// Mode 2 Form 1: the EDC covers the subheader and the user data, bytes 16 to 2071.
void encode_mode2_form1_sector(u32 sector, const XaSubheader& subheader, std::span<const u8, kUserSectorBytes> user,
                               std::span<u8, kRawSectorBytes> out) noexcept {
    put_sync_and_address(out, sector, 2);
    put_subheader(out, subheader);
    std::memcpy(out.data() + 24, user.data(), kUserSectorBytes);
    put_le32(out.data() + 2072, cd_edc(std::span<const u8>(out.data() + 16, 2056)));
    put_cd_parity(out, true);
}

/// Mode 2 Form 2: the EDC covers the subheader and the user data, bytes 16 to 2347.
void encode_mode2_form2_sector(u32 sector, const XaSubheader& subheader, std::span<const u8, kForm2SectorBytes> user,
                               std::span<u8, kRawSectorBytes> out) noexcept {
    put_sync_and_address(out, sector, 2);
    XaSubheader form2 = subheader;
    form2.submode |= kXaForm2;
    put_subheader(out, form2);
    std::memcpy(out.data() + 24, user.data(), kForm2SectorBytes);
    put_le32(out.data() + kForm2Edc, cd_edc(std::span<const u8>(out.data() + 16, kForm2Covered)));
}

/// Makes the EDC and the parity again from the sector and compares them with the sector.
bool check_cd_sector(std::span<const u8, kRawSectorBytes> sector) noexcept {
    static constexpr std::array<u8, 12> kSync{0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0};
    if (std::memcmp(sector.data(), kSync.data(), kSync.size()) != 0) {
        return false;
    }
    const u8 mode = sector[15];
    if (mode == 2 && (sector[18] & kXaForm2) != 0 && sector[18] == sector[22]) {
        std::array<u8, 4> edc{};
        put_le32(edc.data(), cd_edc(std::span<const u8>(sector.data() + 16, kForm2Covered)));
        static constexpr std::array<u8, 4> kNoEdc{};
        return std::memcmp(sector.data() + kForm2Edc, edc.data(), edc.size()) == 0 ||
               std::memcmp(sector.data() + kForm2Edc, kNoEdc.data(), kNoEdc.size()) == 0;
    }
    std::array<u8, kRawSectorBytes> copy{};
    std::memcpy(copy.data(), sector.data(), kRawSectorBytes);
    if (mode == 1) {
        put_le32(copy.data() + 2064, cd_edc(std::span<const u8>(copy.data(), 2064)));
        std::memset(copy.data() + 2068, 0, 8);
    } else if (mode == 2 && (sector[18] & kXaForm2) == 0 && sector[18] == sector[22]) {
        put_le32(copy.data() + 2072, cd_edc(std::span<const u8>(copy.data() + 16, 2056)));
    } else {
        return false;
    }
    put_cd_parity(copy, mode == 2);
    return std::memcmp(copy.data(), sector.data(), kRawSectorBytes) == 0;
}

/// Keeps the parent, the first sector and the record ends.
Mode2Form1Sink::Mode2Form1Sink(BlockSink& parent, u32 first_sector, std::vector<u64> record_ends) noexcept
    : parent_(parent), first_sector_(first_sector), record_ends_(std::move(record_ends)) {}

/// Encodes each block with its submode, then writes all sectors of the call to the parent.
Result<void> Mode2Form1Sink::write(u64 first, std::span<const u8> data) {
    if (parent_.block_size() != kRawSectorBytes) {
        return Error{ErrorCode::invalid_argument, "A Mode 2 sink needs a parent with 2352-byte blocks."};
    }
    if (data.size() % kUserSectorBytes != 0) {
        return Error{ErrorCode::invalid_argument, "The data is not a whole number of 2048-byte blocks."};
    }
    const usize count = data.size() / kUserSectorBytes;
    if (first + count + first_sector_ > 0xFFFFFFFFULL) {
        return Error{ErrorCode::invalid_argument, "The sector is past the end of the disc addresses."};
    }
    buffer_.resize(count * kRawSectorBytes);
    for (usize i = 0; i < count; ++i) {
        const u64 block = first + i;
        XaSubheader sub;
        if (std::binary_search(record_ends_.begin(), record_ends_.end(), block)) {
            sub.submode = kXaEndOfRecord | kXaData | kXaEndOfFile;
        }
        encode_mode2_form1_sector(
            static_cast<u32>(first_sector_ + block), sub,
            std::span<const u8, kUserSectorBytes>(data.data() + i * kUserSectorBytes, kUserSectorBytes),
            std::span<u8, kRawSectorBytes>(buffer_.data() + i * kRawSectorBytes, kRawSectorBytes));
    }
    return parent_.write(first, buffer_);
}

/// An exclusive-or with the sequence. The compiler makes vector code of the loop.
void scramble_cd_sector(std::span<u8, kRawSectorBytes> sector) noexcept {
    for (usize i = 0; i < kScrambler.size(); ++i) {
        sector[i] = static_cast<u8>(sector[i] ^ kScrambler[i]);
    }
}

}  // namespace dc::fs
