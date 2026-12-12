// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/photo_cd.hpp>

#include <deckcast/base/crypto.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#ifdef DC_PHOTO_CD_VECTORS
#include <zlib.h>
#endif

using dc::u32;
using dc::u8;
using dc::usize;
using dc::fs::PcdLevel;

namespace {

#ifdef DC_PHOTO_CD_VECTORS

/// Gives the path of a vector file.
std::filesystem::path vector_path(const std::string& name) {
    return std::filesystem::path(DC_PHOTO_CD_VECTORS) / name;
}

/// Reads a whole vector file, and gunzips it when its name ends with ".gz".
std::vector<u8> load(const std::string& name) {
    std::vector<u8> out;
    if (name.ends_with(".gz")) {
        gzFile file = gzopen(vector_path(name).string().c_str(), "rb");
        if (file == nullptr) {
            return out;
        }
        std::vector<u8> part(1U << 16U);
        for (;;) {
            const int got = gzread(file, part.data(), static_cast<unsigned>(part.size()));
            if (got <= 0) {
                break;
            }
            out.insert(out.end(), part.begin(), part.begin() + got);
        }
        gzclose(file);
        return out;
    }
    std::ifstream in(vector_path(name), std::ios::binary);
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return out;
}

/// Gives the SHA-256 of bytes as hexadecimal text.
std::string hash(std::span<const u8> bytes) {
    dc::Sha256 digest;
    digest.update(bytes);
    const auto sum = digest.finish();
    return dc::to_hex(sum);
}

/// Image A: Base only, rotation code 1.
const std::vector<u8>& image_a() {
    static const std::vector<u8> bytes = load("IMG_A_BASE.PCD.gz");
    return bytes;
}

/// Image B: up to 16Base, rotation code 0.
const std::vector<u8>& image_b() {
    static const std::vector<u8> bytes = load("IMG_B_16BASE.PCD.gz");
    return bytes;
}

/// The expected hashes of one decoded level.
struct Expect {
    const char* y;   ///< The luma hash.
    const char* c1;  ///< The C1 hash.
    const char* c2;  ///< The C2 hash.
};

/// Decodes a level and compares the three planes with the hashes.
void check_level(const std::vector<u8>& pac, PcdLevel level, const Expect& expect) {
    auto planes = dc::fs::decode_image_pac(pac, level);
    ASSERT_TRUE(planes.ok()) << planes.error().message;
    EXPECT_EQ(planes.value().width, dc::fs::pcd_width(level));
    EXPECT_EQ(planes.value().height, dc::fs::pcd_height(level));
    EXPECT_EQ(planes.value().bad_rows, 0U);
    EXPECT_EQ(hash(planes.value().y), expect.y) << dc::fs::to_string(level);
    EXPECT_EQ(hash(planes.value().c1), expect.c1) << dc::fs::to_string(level);
    EXPECT_EQ(hash(planes.value().c2), expect.c2) << dc::fs::to_string(level);
}

/// The vectors are the files of the clean-room set.
TEST(PhotoCd, VectorFilesAreComplete) {
    EXPECT_EQ(hash(image_a()), "1548c39d5abdd62329b4381ee263806ad76231a3da658ba59e72034078b16c43");
    EXPECT_EQ(hash(image_b()), "0cda7c038ec464a079339b75af8828db14bea6e5c34519fd1f42ee5fdd158696");
}

/// The information block and the attribute block give the levels and the rotation.
TEST(PhotoCd, ReadsImagePacInfo) {
    auto a = dc::fs::read_image_pac_info(image_a());
    ASSERT_TRUE(a.ok()) << a.error().message;
    EXPECT_EQ(a.value().top, PcdLevel::base);
    EXPECT_EQ(a.value().rotation, 1U);
    EXPECT_EQ(a.value().interleave, 1U);

    auto b = dc::fs::read_image_pac_info(image_b());
    ASSERT_TRUE(b.ok()) << b.error().message;
    EXPECT_EQ(b.value().top, PcdLevel::sixteen_base);
    EXPECT_EQ(b.value().rotation, 0U);
    EXPECT_GT(b.value().sixteen_base_end, b.value().four_base_end);
    EXPECT_EQ(b.value().sixteen_base_end, 1758U);

    const std::vector<u8> junk(4096, 0);
    EXPECT_FALSE(dc::fs::read_image_pac_info(junk).ok());
}

/// All levels of image B decode to the planes of the writer.
TEST(PhotoCd, DecodesEveryLevelOfImageB) {
    check_level(image_b(), PcdLevel::base16,
                {"84c52c8aa85d90b178fdd8ee35cbff090352cd873705c2ea36f7d06faec4fa9a",
                 "8c7456fae96ceb0063aa736f1c2eca1ca5877db43ae50dfe1672444009dcc0f0",
                 "582c2c634694b078fc319d6004d80af73bf92a2695b6917a1a17e17c785ddc79"});
    check_level(image_b(), PcdLevel::base4,
                {"6ebb1e5e1ae05f64f31ed215510a45db888a0a27da6a42d91dfeee872bfa6ea3",
                 "0b0762259c98d7c39017ac7d97a89b7e2234e0c5e226fbabb17405e0849e240d",
                 "953d1de26f8031fdb0e4cc2ea3860e2c9dab9c7a9eae320ca63c98064dcd6d8f"});
    check_level(image_b(), PcdLevel::base,
                {"53b3658eb8340adb069289d8976e39ba510901e28e6fd73639abff9f2dfc70b1",
                 "e31884ee5515554a978abb7a0c0012ea0cdd77353fb9019f84856e62b00acd04",
                 "21cc4b8271c4464ce6c4b2477a8f7aa23503ed87a8bf9b7a92d5d0978e796b31"});
    check_level(image_b(), PcdLevel::four_base,
                {"5a9958e1aa93889054ca2ea58ed8cb7dafecc7a8d09780f5654601fe730f3cca",
                 "e31884ee5515554a978abb7a0c0012ea0cdd77353fb9019f84856e62b00acd04",
                 "21cc4b8271c4464ce6c4b2477a8f7aa23503ed87a8bf9b7a92d5d0978e796b31"});
    check_level(image_b(), PcdLevel::sixteen_base,
                {"9d597b8b72147909e54d7638fae3d59de95c5ddd579b68f9cfd05daadac9749e",
                 "d463598effb81ca45e68ed9f544e63bf944c6f6af449af9c8ab344a0c4417c7e",
                 "e59303005a5ee8e5dd1429df52ff7a70c05e4a7bcb679a24f42f979b86e16bfe"});
}

/// The plain levels of image A decode, and the higher levels are not in the file.
TEST(PhotoCd, DecodesThePlainLevelsOfImageA) {
    check_level(image_a(), PcdLevel::base16,
                {"3d1821cacb78fd9bf8629718c4977908c5c68e2524fdad32a720867260bf49d0",
                 "8c7456fae96ceb0063aa736f1c2eca1ca5877db43ae50dfe1672444009dcc0f0",
                 "da29ffbd59c9243c322408eebaefbd81243395f5942a1e7627714e0666cb55a6"});
    check_level(image_a(), PcdLevel::base4,
                {"f4759b9f0db37c30b1d75419c860511ddda0531e19d325a43d86b54c365f89ea",
                 "0b0762259c98d7c39017ac7d97a89b7e2234e0c5e226fbabb17405e0849e240d",
                 "89c1c96d28d9ec91166141146eb827e6dac0e4a77ed1ec076207948b05529da1"});
    check_level(image_a(), PcdLevel::base,
                {"efb340240e3438568e996e80cfe5704ef2c8e5e4201382edb0cbed6a4d84218c",
                 "e31884ee5515554a978abb7a0c0012ea0cdd77353fb9019f84856e62b00acd04",
                 "e8785b9e29a9c32ba8315fb7c56fae45d5ce0db7d07b49e9d0949b158ee188f5"});
    auto four = dc::fs::decode_image_pac(image_a(), PcdLevel::four_base);
    ASSERT_FALSE(four.ok());
    EXPECT_EQ(four.error().code, dc::ErrorCode::unsupported);
}

/// The two colour conversions and the rotation give the expected RGB.
TEST(PhotoCd, ConvertsToRgb) {
    auto a = dc::fs::decode_image_pac(image_a(), PcdLevel::base);
    ASSERT_TRUE(a.ok());
    const auto kodak = dc::fs::pcd_to_rgb(a.value(), dc::fs::PcdColor::kodak);
    EXPECT_EQ(kodak.width, 768U);
    EXPECT_EQ(kodak.height, 512U);
    EXPECT_EQ(hash(kodak.rgb), "6448787ec627ea4e1904575cfbdbf8ed6a93245f0d8f2a92290c27eed374511b");
    const auto upright = dc::fs::rotate_rgb(kodak, 1);
    EXPECT_EQ(upright.width, 512U);
    EXPECT_EQ(upright.height, 768U);
    EXPECT_EQ(hash(upright.rgb), "329c843b2cfd8f5d3b78ffcede1eba987f5ce82cca704ebcf7e190275dbfe446");
    EXPECT_EQ(hash(dc::fs::pcd_to_rgb(a.value(), dc::fs::PcdColor::srgb).rgb),
              "c194a43f30991b44f77d5e01739d9fbb70ed7c2b9294108e0729a8bbb37b7bfc");

    auto b = dc::fs::decode_image_pac(image_b(), PcdLevel::base);
    ASSERT_TRUE(b.ok());
    EXPECT_EQ(hash(dc::fs::pcd_to_rgb(b.value()).rgb),
              "64d2db36b4c15e003a911aaa41b5943c6b500e61f8fddb262dce48ad0889e14a");
    EXPECT_EQ(hash(dc::fs::pcd_to_rgb(b.value(), dc::fs::PcdColor::srgb).rgb),
              "3b3cb61fd9f0c9002845bcf309ac6763520f618e97b97c19504969e1a6014112");

    auto small = dc::fs::decode_image_pac(image_b(), PcdLevel::base16);
    ASSERT_TRUE(small.ok());
    EXPECT_EQ(hash(dc::fs::pcd_to_rgb(small.value()).rgb),
              "6953d18fa581486ff0455d34698d8c62d340ef2d0192d3c04cf14b5db335a127");
}

/// Four turns give the same picture, and two turns of 1 equal one turn of 2.
TEST(PhotoCd, RotationsCompose) {
    dc::fs::PcdRgb picture{3, 2, {}};
    for (u8 i = 0; i < 18; ++i) {
        picture.rgb.push_back(i);
    }
    auto turned = picture;
    for (int i = 0; i < 4; ++i) {
        turned = dc::fs::rotate_rgb(turned, 1);
    }
    EXPECT_EQ(turned.rgb, picture.rgb);
    EXPECT_EQ(dc::fs::rotate_rgb(dc::fs::rotate_rgb(picture, 1), 1).rgb, dc::fs::rotate_rgb(picture, 2).rgb);
    EXPECT_EQ(dc::fs::rotate_rgb(dc::fs::rotate_rgb(picture, 3), 1).rgb, picture.rgb);
}

/// A damaged coded row keeps the prediction and is counted.
TEST(PhotoCd, DamagedRowsKeepThePrediction) {
    auto info = dc::fs::read_image_pac_info(image_b());
    ASSERT_TRUE(info.ok());
    auto pac = image_b();
    // Clears 2 sectors in the middle of the 16Base data.
    const usize at = (static_cast<usize>(info.value().four_base_end) + 600U) * dc::fs::kPcdSectorBytes;
    std::fill(pac.begin() + static_cast<std::ptrdiff_t>(at),
              pac.begin() + static_cast<std::ptrdiff_t>(at + 2 * dc::fs::kPcdSectorBytes), u8{0});
    auto planes = dc::fs::decode_image_pac(pac, PcdLevel::sixteen_base);
    ASSERT_TRUE(planes.ok()) << planes.error().message;
    EXPECT_GT(planes.value().bad_rows, 0U);
    EXPECT_EQ(planes.value().y.size(), usize{3072} * 2048U);
}

/// A cut file fails, it does not read past the end.
TEST(PhotoCd, ShortFilesFail) {
    const auto& b = image_b();
    const std::vector<u8> head(b.begin(), b.begin() + 100 * 2048);
    EXPECT_FALSE(dc::fs::decode_image_pac(head, PcdLevel::base).ok());
    const std::vector<u8> no_end(b.begin(), b.end() - 300 * 2048);
    auto cut = dc::fs::decode_image_pac(no_end, PcdLevel::sixteen_base);
    if (cut.ok()) {
        EXPECT_GT(cut.value().bad_rows, 0U);
    }
}

/// INFO.PCD gives the serial and the start sectors of the pictures.
TEST(PhotoCd, ParsesInfoPcd) {
    const auto bytes = load("INFO.PCD");
    ASSERT_EQ(hash(bytes), "f80a4d692b82ac326f468be1102d6c207407bc7168bf8ddc4270b0ca26300e97");
    auto info = dc::fs::parse_info_pcd(bytes);
    ASSERT_TRUE(info.ok()) << info.error().message;
    ASSERT_EQ(info.value().images.size(), 2U);
    EXPECT_EQ(info.value().images[0].sector, 68U);
    EXPECT_EQ(info.value().images[1].sector, 452U);
    EXPECT_EQ(info.value().serial.size(), 12U);
    EXPECT_FALSE(dc::fs::parse_info_pcd(std::span<const u8>(bytes).first(20)).ok());
}

/// OVERVIEW.PCD gives a rotation and a thumbnail for each picture.
TEST(PhotoCd, ParsesOverviewPcd) {
    const auto bytes = load("OVERVIEW.PCD");
    ASSERT_EQ(hash(bytes), "13d3a541058a91a3271d59e269fd0a6ddf63de89f5dea80f7ed436c7c272d6b0");
    auto overview = dc::fs::parse_overview_pcd(bytes);
    ASSERT_TRUE(overview.ok()) << overview.error().message;
    ASSERT_EQ(overview.value().rotations.size(), 2U);
    EXPECT_EQ(overview.value().rotations[0], 1U);
    EXPECT_EQ(overview.value().rotations[1], 0U);

    auto a = dc::fs::overview_thumbnail(bytes, 0);
    ASSERT_TRUE(a.ok()) << a.error().message;
    EXPECT_EQ(a.value().width, 192U);
    EXPECT_EQ(hash(a.value().y), "3d1821cacb78fd9bf8629718c4977908c5c68e2524fdad32a720867260bf49d0");
    auto b = dc::fs::overview_thumbnail(bytes, 1);
    ASSERT_TRUE(b.ok());
    EXPECT_EQ(hash(b.value().y), "84c52c8aa85d90b178fdd8ee35cbff090352cd873705c2ea36f7d06faec4fa9a");
    EXPECT_FALSE(dc::fs::overview_thumbnail(bytes, 2).ok());
}

/// The raw disc image opens as ISO 9660 and gives the Photo CD files at their sectors.
TEST(PhotoCd, FindsThePhotoCdOnARawDisc) {
    const auto bin = load("DISC.BIN.gz");
    ASSERT_EQ(hash(bin), "288f6916ef1df9dcfb9748d2dc43dd2e63e6d8810b4909877016352ca3ebe4b2");
    dc::fs::MemorySource raw(bin, 2352);
    dc::fs::RawSectorSource source(raw);
    EXPECT_EQ(source.block_count(), 2210U);
    auto volume = dc::fs::open_iso9660(source);
    ASSERT_TRUE(volume.ok()) << volume.error().message;
    auto disc = dc::fs::find_photo_cd(volume.value());
    ASSERT_TRUE(disc.ok()) << disc.error().message;
    ASSERT_TRUE(disc.value().info.has_value());
    ASSERT_TRUE(disc.value().overview.has_value());
    EXPECT_EQ(disc.value().overview.value().extents[0].block, 27U);
    ASSERT_EQ(disc.value().images.size(), 2U);
    EXPECT_EQ(disc.value().images[0].extents[0].block, 68U);
    EXPECT_EQ(disc.value().images[1].extents[0].block, 452U);
    EXPECT_EQ(disc.value().info.value().images[0].sector, disc.value().images[0].extents[0].block);
    EXPECT_EQ(disc.value().info.value().images[1].sector, disc.value().images[1].extents[0].block);

    auto img = dc::fs::read_iso_file(volume.value(), disc.value().images[1]);
    ASSERT_TRUE(img.ok()) << img.error().message;
    EXPECT_EQ(hash(img.value()), "0cda7c038ec464a079339b75af8828db14bea6e5c34519fd1f42ee5fdd158696");
}

#else

/// The vectors need zlib; this build has no zlib.
TEST(PhotoCd, VectorsNeedZlib) {
    GTEST_SKIP() << "zlib is not in this build";
}

#endif

/// The level sizes double from Base/16 to 16Base.
TEST(PhotoCd, LevelSizes) {
    EXPECT_EQ(dc::fs::pcd_width(PcdLevel::base16), 192U);
    EXPECT_EQ(dc::fs::pcd_height(PcdLevel::base16), 128U);
    EXPECT_EQ(dc::fs::pcd_width(PcdLevel::sixteen_base), 3072U);
    EXPECT_EQ(dc::fs::pcd_height(PcdLevel::sixteen_base), 2048U);
    EXPECT_STREQ(dc::fs::to_string(PcdLevel::four_base), "4Base");
}

/// The interpolation copies the even samples and averages the others.
TEST(PhotoCd, UpsampleInterpolates) {
    const std::vector<u8> plane{0, 10, 20, 31};
    const auto big = dc::fs::pcd_upsample(plane, 2, 2);
    ASSERT_EQ(big.size(), 16U);
    EXPECT_EQ(big[0], 0U);
    EXPECT_EQ(big[1], 5U);
    EXPECT_EQ(big[2], 10U);
    EXPECT_EQ(big[3], 10U);
    EXPECT_EQ(big[8], 20U);
    EXPECT_EQ(big[4], 10U);
}

}  // namespace
