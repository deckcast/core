// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/crypto.hpp>
#include <deckcast/base/hash.hpp>

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace dc {
namespace {

/// Gives n bytes of the pattern of the test vectors: byte i is ((i * 2654435761) >> 8) & FFh.
std::vector<u8> pattern(usize n) {
    std::vector<u8> v(n);
    for (usize i = 0; i < n; ++i) {
        v[i] = static_cast<u8>((static_cast<u64>(i) * 2654435761ULL) >> 8U);
    }
    return v;
}

/// Gives the bytes of a text.
std::vector<u8> text(std::string_view s) {
    return {s.begin(), s.end()};
}

/// Gives the digest of a hash class in parts of a size, as hexadecimal digits.
template <typename H>
std::string hex_in_parts(const std::vector<u8>& data, usize part) {
    H h;
    for (usize at = 0; at < data.size(); at += part) {
        h.update(std::span<const u8>(data).subspan(at, std::min(part, data.size() - at)));
    }
    const auto d = h.finish();
    return to_hex(d);
}

/// Checks a hash class against a digest for each part size: the digest must not change with the parts.
template <typename H>
void expect_digest(const std::vector<u8>& data, const std::string& digest) {
    for (const usize part :
         {usize{1}, usize{7}, usize{64}, usize{128}, usize{1000}, usize{1024}, usize{4096}, data.size() + 1}) {
        EXPECT_EQ(hex_in_parts<H>(data, std::max<usize>(part, 1)), digest)
            << "part " << part << ", " << data.size() << " bytes";
    }
}

/// CRC-16/ARC and CRC-64/XZ give their check values and the values of the reference program.
TEST(Hash, Crcs) {
    const auto check = text("123456789");
    Crc16 c16;
    c16.update(check);
    EXPECT_EQ(c16.value(), 0xBB3DU);
    Crc64 c64;
    c64.update(check);
    EXPECT_EQ(c64.value(), 0x995DC9BBDF1939FAULL);
    Crc16 empty16;
    EXPECT_EQ(empty16.value(), 0U);
    Crc64 empty64;
    EXPECT_EQ(empty64.value(), 0U);
    const auto p = pattern(5000);
    Crc16 a;
    Crc64 b;
    a.update(std::span<const u8>(p).first(1234));
    a.update(std::span<const u8>(p).subspan(1234));
    b.update(std::span<const u8>(p).first(1));
    b.update(std::span<const u8>(p).subspan(1));
    EXPECT_EQ(a.value(), 0x5286U);
    EXPECT_EQ(b.value(), 0x8D2CE35069A8F57FULL);
}

/// SHA-512 gives the digests of FIPS 180-4 and of the reference program, in parts of each size.
TEST(Hash, Sha512) {
    expect_digest<Sha512>({},
                          "cf83e1357eefb8bdf1542850d66d8007d620e4050b5715dc83f4a921d36ce9ce"
                          "47d0d13c5d85f2b0ff8318d2877eec2f63b931bd47417a81a538327af927da3e");
    expect_digest<Sha512>(text("abc"),
                          "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
                          "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f");
    expect_digest<Sha512>(pattern(1025),
                          "c4e206a264ef79795bec8d0fe826c1930e5fa62c7512609c1027d76aa04311e0"
                          "0bf1755f6003fcac150f89ea06c1738fee12f978ba91ac26236309aa9de13f6c");
    expect_digest<Sha512>(pattern(100000),
                          "15cbb3a33cc2b7797017f931e2839744a6ed3954f086a227a27578dd9c9a0297"
                          "16c8eefc7e5b278261076e8478d6a12ac7669d91f9a9d7b4074411b0df01a5ad");
}

/// SHA3-256 gives the digests of FIPS 202 and of the reference program, in parts of each size.
TEST(Hash, Sha3_256) {
    expect_digest<Sha3_256>({}, "a7ffc6f8bf1ed76651c14756a061d662f580ff4de43b49fa82d80a4b80f8434a");
    expect_digest<Sha3_256>(text("abc"), "3a985da74fe225b2045c172d6bd390bd855f086e3e9d525b46bfe24511431532");
    expect_digest<Sha3_256>(pattern(1025), "571b77578246894df12348c37f29846b6d84a06df29bce8c8bc83a5746ecba63");
    expect_digest<Sha3_256>(pattern(5000), "b718f0885353ede42bd271add21d50aa5f6be71f37903b6c554eda6968433076");
    expect_digest<Sha3_256>(pattern(100000), "111b5aec81ad5fd293857aa0f3e2da764c653645794d1a6fd680704a936c20df");
}

/// BLAKE2b-512 gives the digests of RFC 7693 and of b2sum, in parts of each size.
TEST(Hash, Blake2b) {
    expect_digest<Blake2b>({},
                           "786a02f742015903c6c6fd852552d272912f4740e15847618a86e217f71f5419"
                           "d25e1031afee585313896444934eb04b903a685b1448b755d56f701afe9be2ce");
    expect_digest<Blake2b>(text("abc"),
                           "ba80a53f981c4d0d6a2797b69f12f6e94c212f14685ac4b74b12bb6fdbffa2d1"
                           "7d87c5392aab792dc252d5de4533cc9518d38aa8dbf1925ab92386edd4009923");
    expect_digest<Blake2b>(pattern(5000),
                           "f9b9b285d4ad1d9d789a70e71243502b9608ec0b66181748defaed3171187ab7"
                           "24257c5e9ac031664f92463ef38869bc037d2f52502b4bd163814d9484dc9be3");
    expect_digest<Blake2b>(pattern(100000),
                           "078ba775c89eaffec85218506c245bd652b29e8992d4078a1207e514dc7dbf33"
                           "71333fee1da385e5998c203a02144566f80a3b18b4f6df791d44b517728e6610");
}

/// BLAKE3 gives the digests of b3sum, in parts of each size, also for more than one chunk and an odd tree.
TEST(Hash, Blake3) {
    expect_digest<Blake3>({}, "af1349b9f5f9a1a6a0404dea36dcc9499bcb25c9adc112b7cc9a93cae41f3262");
    expect_digest<Blake3>(text("abc"), "6437b3ac38465133ffb63b75273a8db548c558465d79db03fd359c6cd5bd9d85");
    expect_digest<Blake3>(pattern(1025), "eaa091b963ff865803c07c395d25ce7b3519e576f73c96d7f325a96623b8f16b");
    expect_digest<Blake3>(pattern(5000), "99500f77450f83c5affe36db5990aa8fc9bc4ffeb1b73868793698920d3ab7c4");
    expect_digest<Blake3>(pattern(100000), "6f5dee31b3e58dd4bc721afc66c71d1166724eefee6fb933f0a3bf639f49ad3d");
}

}  // namespace
}  // namespace dc
