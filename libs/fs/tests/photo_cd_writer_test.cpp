// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/photo_cd_writer.hpp>

#include <deckcast/base/crypto.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/iso9660.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#ifdef DC_PHOTO_CD_VECTORS
#include <zlib.h>
#endif

using dc::s64;
using dc::u32;
using dc::u8;
using dc::usize;
using dc::fs::PcdLevel;

namespace {

/// Makes a test picture: a gradient with a texture and colour stripes.
dc::fs::PcdRgb test_picture(u32 width, u32 height) {
    dc::fs::PcdRgb p{width, height, {}};
    p.rgb.resize(usize{width} * height * 3);
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            u8* o = p.rgb.data() + (usize{y} * width + x) * 3;
            o[0] = static_cast<u8>((x * 255) / width);
            o[1] = static_cast<u8>((y * 255) / height);
            o[2] = static_cast<u8>(((x / 16 + y / 16) % 2) * 120 + ((x ^ y) & 15));
        }
    }
    return p;
}

/// Gives the largest difference of two byte planes.
int max_difference(const std::vector<u8>& a, const std::vector<u8>& b) {
    int worst = 0;
    for (usize i = 0; i < std::min(a.size(), b.size()); ++i) {
        worst = std::max(worst, std::abs(int{a[i]} - int{b[i]}));
    }
    return a.size() == b.size() ? worst : 999;
}

/// The default tables are valid, and the check refuses bad tables.
TEST(PhotoCdWriter, ChecksTables) {
    for (const auto& t : dc::fs::pcd_kodak_tables()) {
        EXPECT_TRUE(dc::fs::check_pcd_table(t).ok());
    }
    EXPECT_EQ(dc::fs::pcd_kodak_tables()[0].size(), 46U);
    EXPECT_EQ(dc::fs::pcd_kodak_tables()[1].size(), 26U);
    EXPECT_FALSE(dc::fs::check_pcd_table({}).ok());
    // "1" is all ones.
    EXPECT_FALSE(dc::fs::check_pcd_table({{1, 0x8000, 0}}).ok());
    // "0" is the start of "01".
    EXPECT_FALSE(dc::fs::check_pcd_table({{1, 0x0000, 0}, {2, 0x4000, 1}}).ok());
    // The same value two times.
    EXPECT_FALSE(dc::fs::check_pcd_table({{1, 0x0000, 0}, {2, 0x8000, 0}}).ok());
    // A bit after the length.
    EXPECT_FALSE(dc::fs::check_pcd_table({{1, 0x0001, 0}}).ok());
}

/// A picture at 16Base reads back through the reader at every level, within the residual steps.
TEST(PhotoCdWriter, SixteenBasePacReadsBack) {
    const auto picture = test_picture(3072, 2048);
    const auto planes = dc::fs::rgb_to_ycc(picture);
    auto pyramid = dc::fs::make_pcd_pyramid(planes);
    ASSERT_TRUE(pyramid.ok()) << pyramid.error().message;
    dc::fs::ImagePacOptions options;
    options.rotation = 2;
    options.scanned = 1'000'000'000;
    auto pac = dc::fs::encode_image_pac(pyramid.value(), options);
    ASSERT_TRUE(pac.ok()) << pac.error().message;
    EXPECT_EQ(pac.value().top, PcdLevel::sixteen_base);
    EXPECT_EQ(pac.value().attributes, 0x0AU);

    auto info = dc::fs::read_image_pac_info(pac.value().bytes);
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_EQ(info.value().rotation, 2U);
    EXPECT_EQ(info.value().top, PcdLevel::sixteen_base);
    EXPECT_EQ(info.value().product, "DECKCAST DUB");
    EXPECT_EQ(info.value().workstation, "DECKCAST");
    EXPECT_EQ(info.value().scanned, s64{1'000'000'000});
    EXPECT_FALSE(info.value().modified.has_value());
    EXPECT_EQ(usize{info.value().sixteen_base_end} * dc::fs::kPcdSectorBytes, pac.value().bytes.size());

    for (usize i = 0; i < 3; ++i) {
        auto level = dc::fs::decode_image_pac(pac.value().bytes, static_cast<PcdLevel>(i));
        ASSERT_TRUE(level.ok());
        EXPECT_EQ(level.value().y, pyramid.value().plain[i].y);
        EXPECT_EQ(level.value().c2, pyramid.value().plain[i].c2);
    }
    auto four = dc::fs::decode_image_pac(pac.value().bytes, PcdLevel::four_base);
    ASSERT_TRUE(four.ok());
    EXPECT_EQ(four.value().bad_rows, 0U);
    EXPECT_LE(max_difference(four.value().y, pyramid.value().four->y), 2);
    auto sixteen = dc::fs::decode_image_pac(pac.value().bytes, PcdLevel::sixteen_base);
    ASSERT_TRUE(sixteen.ok());
    EXPECT_EQ(sixteen.value().bad_rows, 0U);
    // The texture changes by up to 15 between neighbours; the Kodak tables code that within 2.
    EXPECT_LE(max_difference(sixteen.value().y, planes.y), 8);
    EXPECT_LE(max_difference(sixteen.value().c1, planes.c1), 8);
}

/// A Base-only and a 4Base pac have the end sectors of the clean-room note.
TEST(PhotoCdWriter, BaseAndFourBasePacs) {
    const auto base = dc::fs::make_image_pac(test_picture(400, 300), {}, PcdLevel::base);
    ASSERT_TRUE(base.ok()) << base.error().message;
    EXPECT_EQ(base.value().bytes.size(), dc::fs::kPcdBasePacBytes);
    auto info = dc::fs::read_image_pac_info(base.value().bytes);
    ASSERT_TRUE(info.ok());
    EXPECT_EQ(info.value().four_base_end, 384U);
    EXPECT_EQ(info.value().sixteen_base_end, 384U);
    EXPECT_EQ(info.value().top, PcdLevel::base);

    const auto four = dc::fs::make_image_pac(test_picture(1600, 1000), {}, PcdLevel::four_base);
    ASSERT_TRUE(four.ok());
    info = dc::fs::read_image_pac_info(four.value().bytes);
    ASSERT_TRUE(info.ok());
    EXPECT_EQ(info.value().top, PcdLevel::four_base);
    EXPECT_EQ(info.value().four_base_end, info.value().sixteen_base_end);
    EXPECT_EQ(usize{info.value().four_base_end} * dc::fs::kPcdSectorBytes, four.value().bytes.size());
    auto decoded = dc::fs::decode_image_pac(four.value().bytes, PcdLevel::four_base);
    ASSERT_TRUE(decoded.ok());
    EXPECT_EQ(decoded.value().bad_rows, 0U);
    EXPECT_FALSE(dc::fs::make_image_pac(test_picture(40, 30), {}, PcdLevel::base4).ok());
}

/// A portrait picture is stored turned, with rotation code 1, and turns back upright.
TEST(PhotoCdWriter, FitsPortraitPictures) {
    const auto upright = test_picture(200, 300);
    const auto fitted = dc::fs::fit_pcd_picture(upright, PcdLevel::base);
    EXPECT_EQ(fitted.rotation, 1U);
    EXPECT_EQ(fitted.picture.width, 768U);
    EXPECT_EQ(fitted.picture.height, 512U);
    // 300 x 200 scales to 768 x 512 exactly: no bars.
    const auto back = dc::fs::rotate_rgb(fitted.picture, fitted.rotation);
    EXPECT_EQ(back.width, 512U);
    EXPECT_EQ(back.height, 768U);
    // The red and green gradients come back after the scale up and down; the blue texture is finer
    // than the scale and is not checked.
    const auto small = dc::fs::resize_rgb(back, 200, 300);
    int worst = 0;
    for (usize i = 0; i < small.rgb.size(); ++i) {
        if (i % 3 != 2) {
            worst = std::max(worst, std::abs(int{small.rgb[i]} - int{upright.rgb[i]}));
        }
    }
    EXPECT_LE(worst, 3);

    // A square picture gets bars at the left and the right.
    const auto square = dc::fs::fit_pcd_picture(test_picture(100, 100), PcdLevel::base);
    EXPECT_EQ(square.rotation, 0U);
    EXPECT_EQ(square.picture.rgb[0], 0U);
    EXPECT_NEAR(square.picture.rgb[(256 * 768 + 384) * 3 + 1], 127, 2);
}

/// Kodak's formula and its inverse give a grey picture back.
TEST(PhotoCdWriter, ColourRoundTrip) {
    dc::fs::PcdRgb grey{2, 2, std::vector<u8>(12, 200)};
    const auto planes = dc::fs::rgb_to_ycc(grey);
    EXPECT_EQ(planes.c1[0], 156U);
    EXPECT_EQ(planes.c2[0], 137U);
    const auto back = dc::fs::pcd_to_rgb(planes);
    EXPECT_LE(max_difference(back.rgb, grey.rgb), 1);
    dc::fs::PcdRgb white{2, 2, std::vector<u8>(12, 255)};
    EXPECT_EQ(dc::fs::rgb_to_ycc(white, dc::fs::PcdColor::srgb).y[0], 182U);
}

/// Bad input fails.
TEST(PhotoCdWriter, RefusesBadInput) {
    dc::fs::PcdPlanes wrong;
    wrong.width = 100;
    wrong.height = 100;
    EXPECT_FALSE(dc::fs::make_pcd_pyramid(wrong).ok());
    auto pyramid = dc::fs::make_pcd_pyramid(dc::fs::rgb_to_ycc(test_picture(768, 512)));
    ASSERT_TRUE(pyramid.ok());
    dc::fs::ImagePacOptions options;
    options.rotation = 4;
    EXPECT_FALSE(dc::fs::encode_image_pac(pyramid.value(), options).ok());
    options.rotation = 0;
    options.tables = dc::fs::pcd_kodak_tables();
    (*options.tables)[0].push_back({1, 0x8000, 99});
    pyramid.value().four = dc::fs::PcdPlanes{1536, 1024, 0, 0, std::vector<u8>(1536 * 1024), {}, {}, 0};
    EXPECT_FALSE(dc::fs::encode_image_pac(pyramid.value(), options).ok());
}

#ifdef DC_PHOTO_CD_VECTORS

/// Reads a whole vector file, and gunzips it when its name ends with ".gz".
std::vector<u8> load(const std::string& name) {
    const std::string path = std::string(DC_PHOTO_CD_VECTORS) + "/" + name;
    std::vector<u8> out;
    if (name.ends_with(".gz")) {
        gzFile file = gzopen(path.c_str(), "rb");
        if (file == nullptr) {
            return out;
        }
        std::vector<u8> part(1U << 16U);
        for (int got = gzread(file, part.data(), 1U << 16U); got > 0; got = gzread(file, part.data(), 1U << 16U)) {
            out.insert(out.end(), part.begin(), part.begin() + got);
        }
        gzclose(file);
        return out;
    }
    std::ifstream in(path, std::ios::binary);
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return out;
}

/// Gives the pyramid of a vector pac, from the decode of each of its levels.
dc::fs::PcdPyramid pyramid_of(const std::vector<u8>& pac) {
    dc::fs::PcdPyramid p;
    for (usize i = 0; i < 3; ++i) {
        p.plain[i] = dc::fs::decode_image_pac(pac, static_cast<PcdLevel>(i)).value();
    }
    const auto info = dc::fs::read_image_pac_info(pac).value();
    if (info.top >= PcdLevel::four_base) {
        p.four = dc::fs::decode_image_pac(pac, PcdLevel::four_base).value();
    }
    if (info.top == PcdLevel::sixteen_base) {
        p.sixteen = dc::fs::decode_image_pac(pac, PcdLevel::sixteen_base).value();
    }
    return p;
}

/// Gives the options of the vector pacs: the texts and the times of their information blocks.
dc::fs::ImagePacOptions vector_options(u8 rotation) {
    dc::fs::ImagePacOptions o;
    o.rotation = rotation;
    o.scanned = 0x31A7D3C0;
    o.modified = 0x31A7D3C0;
    o.medium = 8;
    o.product = "DUB SYNTHETIC";
    o.scanner_vendor = "DUB";
    o.scanner_product = "NONE";
    o.workstation = "DUB CLEAN ROOM";
    return o;
}

/// Makes a table of unary codes (0, 10, 110, ...) for values in order.
dc::fs::PcdHuffmanTable unary(std::initializer_list<int> values) {
    dc::fs::PcdHuffmanTable t;
    u8 length = 1;
    for (const int v : values) {
        const u32 ones = (0xFFFFU << (17U - length)) & 0xFFFFU;
        t.push_back({length, static_cast<dc::u16>(ones), static_cast<dc::s8>(v)});
        ++length;
    }
    return t;
}

/// The Base-only vector pac is made again byte for byte from its levels and its facts.
TEST(PhotoCdWriter, RebuildsTheBaseVectorPac) {
    const auto pac = load("IMG_A_BASE.PCD.gz");
    ASSERT_EQ(pac.size(), dc::fs::kPcdBasePacBytes);
    auto out = dc::fs::encode_image_pac(pyramid_of(pac), vector_options(1));
    ASSERT_TRUE(out.ok()) << out.error().message;
    ASSERT_EQ(out.value().bytes.size(), pac.size());
    for (usize s = 0; s < pac.size() / dc::fs::kPcdSectorBytes; ++s) {
        ASSERT_TRUE(std::equal(pac.begin() + static_cast<std::ptrdiff_t>(s * 2048),
                               pac.begin() + static_cast<std::ptrdiff_t>(s * 2048 + 2048),
                               out.value().bytes.begin() + static_cast<std::ptrdiff_t>(s * 2048)))
            << "sector " << s;
    }
}

/// The 16Base vector pac is made again byte for byte with its own tables.
TEST(PhotoCdWriter, RebuildsTheSixteenBaseVectorPac) {
    const auto pac = load("IMG_B_16BASE.PCD.gz");
    auto options = vector_options(0);
    const auto luma = unary({0, 1, -1, 2, -2, 3, -3, 4, -4, 5, -5, 6, -6, 7, -7, 8});
    options.tables =
        dc::fs::PcdTableSet{luma, luma, unary({0, 1, -1, 2, -2, 3, -3, 4, -4}), unary({0, -1, 1, -2, 2, -3, 3})};
    auto out = dc::fs::encode_image_pac(pyramid_of(pac), options);
    ASSERT_TRUE(out.ok()) << out.error().message;
    ASSERT_EQ(out.value().bytes.size(), pac.size());
    for (usize s = 0; s < pac.size() / dc::fs::kPcdSectorBytes; ++s) {
        ASSERT_TRUE(std::equal(pac.begin() + static_cast<std::ptrdiff_t>(s * 2048),
                               pac.begin() + static_cast<std::ptrdiff_t>(s * 2048 + 2048),
                               out.value().bytes.begin() + static_cast<std::ptrdiff_t>(s * 2048)))
            << "sector " << s;
    }
}

/// INFO.PCD and OVERVIEW.PCD of the vector disc are made again byte for byte.
TEST(PhotoCdWriter, RebuildsInfoAndOverview) {
    const auto info = load("INFO.PCD");
    const std::vector<dc::fs::PcdInfoEntry> entries{{68, 0x01}, {452, 0x08}};
    EXPECT_EQ(dc::fs::make_info_pcd("DUB000000001", 0x31A7D3C0, 0x31A7D3C0, entries, 2210), info);

    const std::vector<std::vector<u8>> pacs{load("IMG_A_BASE.PCD.gz"), load("IMG_B_16BASE.PCD.gz")};
    auto overview = dc::fs::make_overview_pcd(pacs);
    ASSERT_TRUE(overview.ok()) << overview.error().message;
    EXPECT_EQ(overview.value(), load("OVERVIEW.PCD"));
    const std::vector<std::vector<u8>> junk{std::vector<u8>(4096, 0)};
    EXPECT_FALSE(dc::fs::make_overview_pcd(junk).ok());
}

/// The whole vector disc image is made again byte for byte from the two Image Pacs.
TEST(PhotoCdWriter, RebuildsTheVectorDisc) {
    const std::vector<std::vector<u8>> pacs{load("IMG_A_BASE.PCD.gz"), load("IMG_B_16BASE.PCD.gz")};
    std::vector<dc::fs::PcdDiscImage> images;
    for (const auto& pac : pacs) {
        images.push_back({pac.size(), dc::fs::bytes_reader(pac)});
    }
    dc::fs::PhotoCdDiscOptions options;
    options.serial = "DUB000000001";
    options.created = 0x31A7D3C0;
    options.date = dc::fs::DateTime{1996, 6, 1, 12, 0, 0, 0};
    dc::fs::MemorySink raw(dc::fs::kRawSectorBytes);
    auto disc = dc::fs::write_photo_cd_disc(images, options, raw);
    ASSERT_TRUE(disc.ok()) << disc.error().message;
    EXPECT_EQ(disc.value().sectors, 2210U);
    ASSERT_EQ(disc.value().images.size(), 2U);
    EXPECT_EQ(disc.value().images[0].sector, 68U);
    EXPECT_EQ(disc.value().images[1].sector, 452U);
    const auto expected = load("DISC.BIN.gz");
    ASSERT_EQ(raw.bytes().size(), expected.size());
    for (usize s = 0; s < expected.size() / dc::fs::kRawSectorBytes; ++s) {
        const auto at = static_cast<std::ptrdiff_t>(s * dc::fs::kRawSectorBytes);
        ASSERT_TRUE(std::equal(raw.bytes().begin() + at, raw.bytes().begin() + at + dc::fs::kRawSectorBytes,
                               expected.begin() + at))
            << "sector " << s;
    }

    // The disc reads back as a Photo CD.
    dc::fs::MemorySource source(raw.bytes(), dc::fs::kRawSectorBytes);
    dc::fs::RawSectorSource sectors(source);
    auto volume = dc::fs::open_iso9660(sectors);
    ASSERT_TRUE(volume.ok()) << volume.error().message;
    auto found = dc::fs::find_photo_cd(volume.value());
    ASSERT_TRUE(found.ok()) << found.error().message;
    EXPECT_EQ(found.value().images.size(), 2U);
}

/// The CDI files go in the CDI folder after the Image Pacs, and the application identifier names
/// the CD-i program.
TEST(PhotoCdWriter, DiscHoldsCdiFiles) {
    const std::vector<u8> pac = load("IMG_A_BASE.PCD.gz");
    const std::vector<dc::fs::PcdDiscImage> images{{pac.size(), dc::fs::bytes_reader(pac)}};
    std::vector<u8> program(5000);
    for (usize i = 0; i < program.size(); ++i) {
        program[i] = static_cast<u8>(i * 13);
    }
    dc::fs::PhotoCdDiscOptions options;
    options.application = "CDI/CDI_TEST.APP";
    options.cdi_files.push_back({"CDI_TEST.APP", program.size(), dc::fs::bytes_reader(program)});
    dc::fs::MemorySink raw(dc::fs::kRawSectorBytes);
    auto disc = dc::fs::write_photo_cd_disc(images, options, raw);
    ASSERT_TRUE(disc.ok()) << disc.error().message;

    dc::fs::MemorySource source(raw.bytes(), dc::fs::kRawSectorBytes);
    dc::fs::RawSectorSource sectors(source);
    auto volume = dc::fs::open_iso9660(sectors);
    ASSERT_TRUE(volume.ok()) << volume.error().message;
    EXPECT_EQ(volume.value().info().application, "CDI/CDI_TEST.APP");
    std::optional<dc::fs::Entry> app;
    auto walked = volume.value().walk([&](const std::string& path, const dc::fs::Entry& entry) {
        if (path.starts_with("/CDI/CDI_TEST.APP")) {
            app = entry;
        }
        return true;
    });
    ASSERT_TRUE(walked.ok());
    ASSERT_TRUE(app.has_value());
    std::vector<u8> back(program.size());
    auto got = volume.value().read(*app, 0, back);
    ASSERT_TRUE(got.ok());
    EXPECT_EQ(got.value(), program.size());
    EXPECT_EQ(back, program);
    ASSERT_EQ(disc.value().images.size(), 1U);
    EXPECT_LT(disc.value().images[0].sector, app->extents.front().block);

    options.cdi_files.front().name = "A/B.APP";
    EXPECT_FALSE(dc::fs::write_photo_cd_disc(images, options, raw).ok());
}

/// The disc writer refuses bad input.
TEST(PhotoCdWriter, DiscRefusesBadInput) {
    dc::fs::MemorySink raw(dc::fs::kRawSectorBytes);
    EXPECT_FALSE(dc::fs::write_photo_cd_disc({}, {}, raw).ok());
    const std::vector<dc::fs::PcdDiscImage> short_pac{{2048, dc::fs::bytes_reader(std::vector<u8>(2048))}};
    EXPECT_FALSE(dc::fs::write_photo_cd_disc(short_pac, {}, raw).ok());
    const std::vector<dc::fs::PcdDiscImage> junk{
        {dc::fs::kPcdBasePacBytes, dc::fs::bytes_reader(std::vector<u8>(dc::fs::kPcdBasePacBytes))}};
    EXPECT_FALSE(dc::fs::write_photo_cd_disc(junk, {}, raw).ok());
    dc::fs::MemorySink cooked(2048);
    const std::vector<u8> pac = load("IMG_A_BASE.PCD.gz");
    const std::vector<dc::fs::PcdDiscImage> one{{pac.size(), dc::fs::bytes_reader(pac)}};
    EXPECT_FALSE(dc::fs::write_photo_cd_disc(one, {}, cooked).ok());
}

#endif

/// The UTC date of a time.
TEST(PhotoCdWriter, UtcDate) {
    const auto d = dc::fs::utc_date(0x31A7D3C0);  // 1996-05-26 03:45:04
    EXPECT_EQ(d.year, 1996);
    EXPECT_EQ(d.month, 5);
    EXPECT_EQ(d.day, 26);
    EXPECT_EQ(d.hour, 3);
    EXPECT_EQ(d.minute, 45);
    EXPECT_EQ(d.second, 4);
    const auto leap = dc::fs::utc_date(951782400);  // 2000-02-29 00:00:00
    EXPECT_EQ(leap.year, 2000);
    EXPECT_EQ(leap.month, 2);
    EXPECT_EQ(leap.day, 29);
    const auto before = dc::fs::utc_date(-1);
    EXPECT_EQ(before.year, 1969);
    EXPECT_EQ(before.month, 12);
    EXPECT_EQ(before.day, 31);
    EXPECT_EQ(before.second, 59);
}

}  // namespace
