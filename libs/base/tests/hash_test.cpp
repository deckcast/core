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

/// Gives a checksum with value() in parts of a size.
template <typename H>
auto value_in_parts(const std::vector<u8>& data, usize part) {
    H h;
    for (usize at = 0; at < data.size(); at += part) {
        h.update(std::span<const u8>(data).subspan(at, std::min(part, data.size() - at)));
    }
    return h.value();
}

/// Adler-32 and CRC-32C give their check values and the values of zlib and a bit-at-a-time CRC, in each part size.
TEST(Hash, Adler32AndCrc32c) {
    struct Case {
        std::vector<u8> data;
        u32 adler;
        u32 crc32c;
    };
    const std::vector<Case> cases{{{}, 0x00000001U, 0x00000000U},
                                  {text("123456789"), 0x091E01DEU, 0xE3069283U},
                                  {text("abc"), 0x024D0127U, 0x364B3FB7U},
                                  {pattern(1025), 0xE045FF74U, 0xE940126FU},
                                  {pattern(5000), 0xA375BB9BU, 0x8BA519DFU},
                                  {pattern(100000), 0x9073984AU, 0xA5A0B3EAU}};
    for (const auto& c : cases) {
        for (const usize part : {usize{1}, usize{3}, usize{8}, usize{1000}, usize{5553}, c.data.size() + 1}) {
            EXPECT_EQ(value_in_parts<Adler32>(c.data, part), c.adler) << c.data.size() << " bytes, part " << part;
            EXPECT_EQ(value_in_parts<Crc32c>(c.data, part), c.crc32c) << c.data.size() << " bytes, part " << part;
        }
    }
}

/// SHA-224, SHA-384 and SHA-512/256 give the digests of FIPS 180-4 and of Python hashlib.
TEST(Hash, Sha2Sizes) {
    expect_digest<Sha224>({}, "d14a028c2a3a2bc9476102bb288234c415a2b01f828ea62ac5b3e42f");
    expect_digest<Sha224>(text("abc"), "23097d223405d8228642a477bda255b32aadbce4bda0b3f7e36c9da7");
    expect_digest<Sha224>(pattern(5000), "20cf409cb3cd478ebde9c4c6126ade675e7f9ce93e4dcf3010d8157d");
    expect_digest<Sha384>(
        {}, "38b060a751ac96384cd9327eb1b1e36a21fdb71114be07434c0cc7bf63f6e1da274edebfe76f65fbd51ad2f14898b95b");
    expect_digest<Sha384>(
        text("abc"),
        "cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed8086072ba1e7cc2358baeca134c825a7");
    expect_digest<Sha384>(
        pattern(1025),
        "53e754508d355aaf86cf67117bcd6b2b51a52f98635927d7819431de5479de90e4648ccba55ceabb774870cd5f8c6301");
    expect_digest<Sha512_256>({}, "c672b8d1ef56ed28ab87c3622c5114069bdd3ad7b8f9737498d0c01ecef0967a");
    expect_digest<Sha512_256>(text("abc"), "53048e2681941ef99b2e29b76b4c7dabe4c2d0c634fc6d46e0e2f13107e7af23");
    expect_digest<Sha512_256>(pattern(5000), "8713527b91cfdeb439a5d9e0615ac1351ca668d62984f4b006218947e4db6692");
}

/// SHA3-512 and BLAKE2s give the digests of FIPS 202, RFC 7693 and Python hashlib.
TEST(Hash, Sha3_512AndBlake2s) {
    expect_digest<Sha3_512>({},
                            "a69f73cca23a9ac5c8b567dc185a756e97c982164fe25859e0d1dcc1475c80a615b2123af1f5f94c11e3e9402c"
                            "3ac558f500199d95b6d3e301758586281dcd26");
    expect_digest<Sha3_512>(text("abc"),
                            "b751850b1a57168a5693cd924b6b096e08f621827444f70d884f5d0240d2712e10e116e9192af3c91a7ec57647"
                            "e3934057340b4cf408d5a56592f8274eec53f0");
    expect_digest<Sha3_512>(pattern(1025),
                            "fc66e3d930ce9e1cab8808df8c185caf3109ef8bbd489ef59cd9ed50b575114fd9166e585b58d31900659abb97"
                            "3b41ffe33338de75dd0479f410ca0f178030fa");
    expect_digest<Blake2s>({}, "69217a3079908094e11121d042354a7c1f55b6482ca1a51e1b250dfd1ed0eef9");
    expect_digest<Blake2s>(text("abc"), "508c5e8c327c14e2e1a72ba34eeb452f37458b209ed63a294d999b4c86675982");
    expect_digest<Blake2s>(pattern(1025), "0a1dd9193e7365a9f51f774092dcbd8b1bcc400fbca518627e9fc0cc382da05d");
    expect_digest<Blake2s>(pattern(5000), "7726743b8ee720531eab5a474931f1b244bf625a36f59032fac0f9d9de38c5de");
}

/// MD4 gives the digests of RFC 1320, appendix A.5, and of PyCryptodome.
TEST(Hash, Md4) {
    expect_digest<Md4>({}, "31d6cfe0d16ae931b73c59d7e0c089c0");
    expect_digest<Md4>(text("abc"), "a448017aaf21d8525fc10ae87aa6729d");
    expect_digest<Md4>(text("message digest"), "d9130a8164549fe818874806e1c7014b");
    expect_digest<Md4>(pattern(1025), "8728e89cea154c5adf907318b8eaa458");
    expect_digest<Md4>(pattern(5000), "68b150b8d63fc1c4d07e1f0139a1cdf0");
}

/// MD5 gives the digests of RFC 1321, appendix A.5, and of Python hashlib, and finish_hex() gives the same digits.
TEST(Hash, Md5) {
    expect_digest<Md5>({}, "d41d8cd98f00b204e9800998ecf8427e");
    expect_digest<Md5>(text("abc"), "900150983cd24fb0d6963f7d28e17f72");
    expect_digest<Md5>(text("message digest"), "f96b697d7cb7938d525a2f31aaf161d0");
    expect_digest<Md5>(pattern(1025), "57cc4c72e31c409fb4b4e03234a352c5");
    expect_digest<Md5>(pattern(5000), "b99b845e0b725ee1922e350d02526580");
    Md5 md5;
    md5.update(std::string_view("abc"));
    EXPECT_EQ(md5.finish_hex(), "900150983cd24fb0d6963f7d28e17f72");
}

/// CRC-32 gives its check value and the values of zlib in each part size, and continues from an earlier value.
/// CRC-16/XMODEM and CRC-16/CCITT-FALSE give their check values.
TEST(Hash, Crc32AndCrc16Ccitt) {
    struct Case {
        std::vector<u8> data;
        u32 crc32;
    };
    const std::vector<Case> cases{{{}, 0x00000000U},
                                  {text("123456789"), 0xCBF43926U},
                                  {pattern(1025), 0x3ADD1A75U},
                                  {pattern(5000), 0xDB1D87CAU},
                                  {pattern(100000), 0x2F398DCEU}};
    for (const auto& c : cases) {
        for (const usize part : {usize{1}, usize{3}, usize{8}, usize{1000}, c.data.size() + 1}) {
            EXPECT_EQ(value_in_parts<Crc32>(c.data, part), c.crc32) << c.data.size() << " bytes, part " << part;
        }
    }
    const auto p = pattern(5000);
    Crc32 first;
    first.update(std::span<const u8>(p).first(777));
    Crc32 rest(first.value());
    rest.update(std::span<const u8>(p).subspan(777));
    EXPECT_EQ(rest.value(), 0xDB1D87CAU);
    EXPECT_EQ(crc16_ccitt(text("123456789")), 0x31C3U);
    EXPECT_EQ(crc16_ccitt(text("123456789"), 0xFFFFU), 0x29B1U);
    EXPECT_EQ(crc16_ccitt(std::span<const u8>(p).subspan(100), crc16_ccitt(std::span<const u8>(p).first(100))),
              0x838FU);
}

/// The ED2K hash is the MD4 of a small file, and the MD4 of the part digests of a large file.
TEST(Hash, Ed2k) {
    const auto hash = [](const std::vector<u8>& data, usize part) {
        Ed2k h;
        for (usize at = 0; at < data.size(); at += part) {
            h.update(std::span<const u8>(data).subspan(at, std::min(part, data.size() - at)));
        }
        return to_hex(h.finish());
    };
    EXPECT_EQ(hash({}, 1), "31d6cfe0d16ae931b73c59d7e0c089c0");
    EXPECT_EQ(hash(pattern(5000), 7), "68b150b8d63fc1c4d07e1f0139a1cdf0");
    const auto one = pattern(Ed2k::kPartBytes);
    const auto two = pattern(Ed2k::kPartBytes * 2);
    const auto big = pattern(Ed2k::kPartBytes * 2 + 12345);
    for (const usize part : {usize{65536}, usize{1000003}, big.size()}) {
        EXPECT_EQ(hash(one, part), "89b43c7e4710c076a826d57887f725c5");
        EXPECT_EQ(hash(two, part), "1c01530923769ffbcaa6d077e85370f9");
        EXPECT_EQ(hash(big, part), "7f6b424b97bc54401657f5513c8c392c");
    }
}

/// XXH3 gives the 64-bit and the 128-bit values of xxhsum, from one state, in each part size.
TEST(Hash, Xxh3) {
    struct Case {
        std::vector<u8> data;
        u64 h64;
        std::string h128;
    };
    const std::vector<Case> cases{{{}, 0x2d06800538d394c2ULL, "99aa06d3014798d86001c324468d497f"},
                                  {text("abc"), 0x78af5f94892f3950ULL, "06b05ab6733a618578af5f94892f3950"},
                                  {text("123456789"), 0x72dcb18b67a17dffULL, "33119477ede5dcd5e9716427681d5860"},
                                  {pattern(1025), 0xa27116bebf6da875ULL, "39da99ae778ea864a27116bebf6da875"},
                                  {pattern(5000), 0x60e0d148668e8e5fULL, "516bb20f333cebfc60e0d148668e8e5f"}};
    for (const auto& c : cases) {
        for (const usize part : {usize{1}, usize{7}, usize{240}, usize{1024}, c.data.size() + 1}) {
            Xxh3 h;
            for (usize at = 0; at < c.data.size(); at += part) {
                h.update(std::span<const u8>(c.data).subspan(at, std::min(part, c.data.size() - at)));
            }
            EXPECT_EQ(h.value64(), c.h64) << c.data.size() << " bytes, part " << part;
            EXPECT_EQ(to_hex(h.value128()), c.h128) << c.data.size() << " bytes, part " << part;
        }
    }
}

}  // namespace
}  // namespace dc
