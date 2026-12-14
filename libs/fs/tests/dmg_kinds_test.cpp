// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/dmg.hpp>

#include "dmg_store.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// A folder for the files of one test, removed at the end.
class Folder {
public:
    /// Makes an empty folder with a name.
    explicit Folder(const std::string& name) : path_(std::filesystem::temp_directory_path() / name) {
        std::filesystem::remove_all(path_);
        std::filesystem::create_directories(path_);
    }
    /// Removes the folder.
    ~Folder() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }
    Folder(const Folder&) = delete;
    Folder& operator=(const Folder&) = delete;

    /// Gives the path of a file in the folder.
    [[nodiscard]] std::filesystem::path operator/(const std::string& name) const { return path_ / name; }

private:
    std::filesystem::path path_;
};

/// Writes bytes to a file.
void write_file(const std::filesystem::path& file, const std::vector<u8>& bytes) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

/// Reads a whole file.
std::vector<u8> read_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return std::vector<u8>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

/// Writes a big-endian value of n bytes.
void put_be(u8* p, u64 v, usize n) {
    for (usize i = 0; i < n; ++i) {
        p[n - 1 - i] = static_cast<u8>(v >> (8 * i));
    }
}

/// Reads a big-endian value of n bytes.
u64 get_be(const u8* p, usize n) {
    u64 v = 0;
    for (usize i = 0; i < n; ++i) {
        v = (v << 8U) | p[i];
    }
    return v;
}

/// Gives sectors of a pattern, with a run of zeros in the middle.
std::vector<u8> media(usize sectors) {
    std::vector<u8> m(sectors * 512);
    u32 x = 777;
    for (usize i = 0; i < m.size(); ++i) {
        if (i / 512 >= sectors / 3 && i / 512 < sectors / 2) {
            continue;
        }
        x = x * 1103515245U + 12345U;
        m[i] = static_cast<u8>(x >> 24U);
    }
    return m;
}

/// Reads all sectors of a source.
std::vector<u8> all_of(BlockSource& source) {
    std::vector<u8> out(static_cast<usize>(source.block_count() * source.block_size()));
    EXPECT_TRUE(source.read(0, static_cast<u32>(source.block_count()), out).ok());
    return out;
}

/// Writes media as a DMG file with options.
void write_media(const std::filesystem::path& file, const std::vector<u8>& bytes, const DmgOptions& options) {
    MemorySource source(bytes, 512);
    auto r = write_dmg(file, source, options);
    ASSERT_TRUE(r.ok()) << r.error().message;
}

/// An encrypted DMG file (version 2) opens with its password, and with no other.
TEST(DmgKinds, EncryptedImages) {
    if (!dmg_encryption_available()) {
        GTEST_SKIP() << "This build has no OpenSSL";
    }
    const Folder folder("dc_dmg_encrypted");
    const auto bytes = media(3000);
    for (const u32 bits : {128U, 256U}) {
        DmgOptions options;
        options.compression = DmgCompression::raw;
        options.password = "secret words";
        options.key_bits = bits;
        const auto file = folder / ("enc" + std::to_string(bits) + ".dmg");
        write_media(file, bytes, options);
        const auto raw = read_file(file);
        ASSERT_GE(raw.size(), 122368U);
        EXPECT_EQ(std::memcmp(raw.data(), "encrcdsa", 8), 0);
        EXPECT_EQ(get_be(&raw[24], 4), bits);
        EXPECT_TRUE(dmg_needs_password(file));

        auto none = open_dmg_source(file);
        ASSERT_FALSE(none.ok());
        EXPECT_EQ(none.error().code, ErrorCode::invalid_argument);
        auto wrong = open_dmg_source(file, {"other words"});
        ASSERT_FALSE(wrong.ok());
        EXPECT_EQ(wrong.error().code, ErrorCode::invalid_argument);

        auto opened = open_dmg_source(file, {"secret words"});
        ASSERT_TRUE(opened.ok()) << opened.error().message;
        ASSERT_EQ(opened.value()->block_count(), 3000U);
        EXPECT_EQ(all_of(*opened.value()), bytes);
        auto disc = open_dmg(file, {"secret words"});
        ASSERT_TRUE(disc.ok()) << disc.error().message;
    }
    EXPECT_FALSE(dmg_needs_password(folder / "missing.dmg"));
}

/// A version 1 container (the footer at the end) holds raw sectors, as an encrypted CD master does.
TEST(DmgKinds, EncryptedVersion1) {
    if (!dmg_encryption_available()) {
        GTEST_SKIP() << "This build has no OpenSSL";
    }
    const Folder folder("dc_dmg_encrypted1");
    const auto bytes = media(700);
    auto plain = dmg::memory_store(bytes);
    dmg::EncryptOptions options;
    options.password = "pw";
    options.key_bits = 128;
    options.version = dmg::Encryption::v1;
    const auto file = folder / "old.dmg";
    ASSERT_TRUE(dmg::encrypt_store(*plain, file, options).ok());
    const auto raw = read_file(file);
    EXPECT_EQ(std::memcmp(raw.data() + raw.size() - 8, "cdsaencr", 8), 0);
    auto opened = open_dmg_source(file, {"pw"});
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    EXPECT_EQ(all_of(*opened.value()), bytes);
    EXPECT_FALSE(open_dmg_source(file, {"wrong"}).ok());
}

/// Builds a sparse image: the header, the band numbers in a shuffled order, then the bands that are not zeros.
std::vector<u8> sparse_image(const std::vector<u8>& bytes, u32 band_sectors) {
    const u64 band_bytes = u64{band_sectors} * 512;
    const u64 bands = (bytes.size() + band_bytes - 1) / band_bytes;
    std::vector<u8> out(4096, 0);
    std::memcpy(out.data(), "sprs", 4);
    put_be(&out[4], 3, 4);
    put_be(&out[8], band_sectors, 4);
    put_be(&out[12], 1, 4);
    put_be(&out[16], bytes.size() / 512, 4);
    u64 slot = 0;
    for (u64 k = 0; k < bands; ++k) {
        const u64 band = bands - 1 - k;  // The last band first, as a disk image fills in any order.
        const u64 at = band * band_bytes;
        const u64 n = std::min<u64>(band_bytes, bytes.size() - at);
        const bool zeros =
            std::all_of(bytes.begin() + static_cast<std::ptrdiff_t>(at),
                        bytes.begin() + static_cast<std::ptrdiff_t>(at + n), [](u8 b) { return b == 0; });
        if (zeros) {
            continue;
        }
        put_be(&out[static_cast<usize>(64 + slot * 4)], band + 1, 4);
        out.insert(out.end(), bytes.begin() + static_cast<std::ptrdiff_t>(at),
                   bytes.begin() + static_cast<std::ptrdiff_t>(at + n));
        out.resize(static_cast<usize>(4096 + (slot + 1) * band_bytes), 0);
        ++slot;
    }
    return out;
}

/// A sparse image gives its bands in media order, and zeros for the bands it does not hold.
TEST(DmgKinds, SparseImage) {
    const Folder folder("dc_dmg_sparse");
    const auto bytes = media(1000);
    write_file(folder / "disk.sparseimage", sparse_image(bytes, 64));
    auto opened = open_dmg_source(folder / "disk.sparseimage");
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    ASSERT_EQ(opened.value()->block_count(), 1000U);
    EXPECT_EQ(all_of(*opened.value()), bytes);
    EXPECT_FALSE(dmg_needs_password(folder / "disk.sparseimage"));

    auto damaged = sparse_image(bytes, 64);
    put_be(&damaged[8], 0, 4);
    write_file(folder / "bad.sparseimage", damaged);
    EXPECT_FALSE(open_dmg_source(folder / "bad.sparseimage").ok());
}

/// An encrypted sparse image: a container around the sparse image.
TEST(DmgKinds, EncryptedSparseImage) {
    if (!dmg_encryption_available()) {
        GTEST_SKIP() << "This build has no OpenSSL";
    }
    const Folder folder("dc_dmg_sparse_enc");
    const auto bytes = media(900);
    auto plain = dmg::memory_store(sparse_image(bytes, 128));
    ASSERT_TRUE(dmg::encrypt_store(*plain, folder / "e.sparseimage", {"pw", 256, 1000, dmg::Encryption::v2}).ok());
    auto opened = open_dmg_source(folder / "e.sparseimage", {"pw"});
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    EXPECT_EQ(all_of(*opened.value()), bytes);
}

/// Writes a sparse bundle: Info.plist, an empty token and band files. Bands of zeros are left out.
void write_bundle(const std::filesystem::path& bundle, const std::vector<u8>& bytes, u64 band_bytes,
                  const std::vector<u8>& token) {
    std::filesystem::create_directories(bundle / "bands");
    const std::string plist =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<plist version=\"1.0\">\n<dict>\n"
        "\t<key>band-size</key>\n\t<integer>" +
        std::to_string(band_bytes) +
        "</integer>\n\t<key>diskimage-bundle-type</key>\n"
        "\t<string>com.apple.diskimage.sparsebundle</string>\n\t<key>size</key>\n\t<integer>" +
        std::to_string(bytes.size()) + "</integer>\n</dict>\n</plist>\n";
    write_file(bundle / "Info.plist", std::vector<u8>(plist.begin(), plist.end()));
    write_file(bundle / "token", token);
    for (u64 at = 0, band = 0; at < bytes.size(); at += band_bytes, ++band) {
        const u64 n = std::min<u64>(band_bytes, bytes.size() - at);
        std::vector<u8> data(bytes.begin() + static_cast<std::ptrdiff_t>(at),
                             bytes.begin() + static_cast<std::ptrdiff_t>(at + n));
        if (std::all_of(data.begin(), data.end(), [](u8 b) { return b == 0; })) {
            continue;
        }
        while (!data.empty() && data.back() == 0 && band % 2 == 1) {
            data.pop_back();  // A short band file: the rest is zeros.
        }
        char name[24];
        std::snprintf(name, sizeof name, "%llx", static_cast<unsigned long long>(band));
        write_file(bundle / "bands" / name, data);
    }
}

/// A sparse bundle gives its band files in order; missing and short bands are zeros.
TEST(DmgKinds, SparseBundle) {
    const Folder folder("dc_dmg_bundle");
    auto bytes = media(2000);
    std::fill(bytes.begin() + 70 * 512, bytes.begin() + 128 * 512, u8{0});
    write_bundle(folder / "disk.sparsebundle", bytes, 64 * 512, {});
    auto opened = open_dmg_source(folder / "disk.sparsebundle");
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    ASSERT_EQ(opened.value()->block_count(), 2000U);
    EXPECT_EQ(all_of(*opened.value()), bytes);
    EXPECT_FALSE(dmg_needs_password(folder / "disk.sparsebundle"));
}

/// An encrypted sparse bundle: the token file holds the container header, and the bands hold the encrypted blocks.
TEST(DmgKinds, EncryptedSparseBundle) {
    if (!dmg_encryption_available()) {
        GTEST_SKIP() << "This build has no OpenSSL";
    }
    const Folder folder("dc_dmg_bundle_enc");
    const auto bytes = media(1024);
    auto plain = dmg::memory_store(bytes);
    // hdiutil numbers the IVs of each band from 0.
    ASSERT_TRUE(dmg::encrypt_store(*plain, folder / "c", {"pw", 128, 1000, dmg::Encryption::v2, 128}).ok());
    const auto container = read_file(folder / "c");
    const std::vector<u8> token(container.begin(), container.begin() + 122368);
    const std::vector<u8> sealed(container.begin() + 122368, container.end());
    const auto bundle = folder / "e.sparsebundle";
    write_bundle(bundle, sealed, 128 * 512, token);
    EXPECT_TRUE(dmg_needs_password(bundle));
    EXPECT_FALSE(open_dmg_source(bundle).ok());
    auto opened = open_dmg_source(bundle, {"pw"});
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    EXPECT_EQ(all_of(*opened.value()), bytes);
}

/// Cuts a UDIF file in two segments: the first keeps the start of the data fork, the tables and a new trailer; the
/// second has the rest of the data fork and its own trailer.
TEST(DmgKinds, SegmentedImage) {
    const Folder folder("dc_dmg_segments");
    const auto bytes = media(3000);
    DmgOptions options;
    options.compression = DmgCompression::raw;
    options.chunk_sectors = 256;
    write_media(folder / "whole.dmg", bytes, options);
    const auto whole = read_file(folder / "whole.dmg");
    const u8* koly = whole.data() + whole.size() - 512;
    const u64 fork = get_be(koly + 32, 8);
    const u64 xml_offset = get_be(koly + 216, 8);
    const u64 xml_length = get_be(koly + 224, 8);
    const u64 cut = fork / 3 + 7;  // Inside a chunk: a chunk can go on in the next segment.

    std::vector<u8> first(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(cut));
    const u64 new_xml = first.size();
    first.insert(first.end(), whole.begin() + static_cast<std::ptrdiff_t>(xml_offset),
                 whole.begin() + static_cast<std::ptrdiff_t>(xml_offset + xml_length));
    std::vector<u8> k1(koly, koly + 512);
    put_be(&k1[32], cut, 8);
    put_be(&k1[56], 1, 4);
    put_be(&k1[60], 2, 4);
    put_be(&k1[216], new_xml, 8);
    first.insert(first.end(), k1.begin(), k1.end());
    write_file(folder / "split.dmg", first);

    std::vector<u8> second(whole.begin() + static_cast<std::ptrdiff_t>(cut),
                           whole.begin() + static_cast<std::ptrdiff_t>(fork));
    std::vector<u8> k2(512, 0);
    std::memcpy(k2.data(), "koly", 4);
    put_be(&k2[4], 4, 4);
    put_be(&k2[8], 512, 4);
    put_be(&k2[32], second.size(), 8);
    put_be(&k2[56], 2, 4);
    put_be(&k2[60], 2, 4);
    second.insert(second.end(), k2.begin(), k2.end());

    // Without the second segment the image does not open.
    EXPECT_EQ(open_dmg_source(folder / "split.dmg").error().code, ErrorCode::not_found);
    write_file(folder / "split.002.dmgpart", second);
    auto opened = open_dmg_source(folder / "split.dmg");
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    EXPECT_EQ(all_of(*opened.value()), bytes);
}

/// Gives a resource fork with one "blkx" resource for each table, and one "plst" resource.
std::vector<u8> resource_fork(const std::vector<std::vector<u8>>& tables) {
    std::vector<u8> data;
    std::vector<u32> offsets;
    for (const auto& t : tables) {
        offsets.push_back(static_cast<u32>(data.size()));
        std::vector<u8> length(4);
        put_be(length.data(), t.size(), 4);
        data.insert(data.end(), length.begin(), length.end());
        data.insert(data.end(), t.begin(), t.end());
    }
    const usize plst = data.size();
    data.insert(data.end(), {0, 0, 0, 2, 0xAB, 0xCD});
    // The map: 28 bytes, the type list (2 types), then the reference lists.
    std::vector<u8> map(28 + 2 + 16, 0);
    put_be(&map[24], 28, 2);
    put_be(&map[26], static_cast<u64>(map.size() + (tables.size() + 1) * 12), 2);
    put_be(&map[28], 1, 2);  // Two types.
    std::memcpy(&map[30], "plst", 4);
    put_be(&map[34], 0, 2);
    put_be(&map[36], 18, 2);
    std::memcpy(&map[38], "blkx", 4);
    put_be(&map[42], tables.size() - 1, 2);
    put_be(&map[44], 18 + 12, 2);
    auto ref = [&map](u16 id, u32 offset) {
        std::vector<u8> r(12, 0);
        put_be(r.data(), id, 2);
        put_be(&r[2], 0xFFFF, 2);
        put_be(&r[5], offset, 3);
        map.insert(map.end(), r.begin(), r.end());
    };
    ref(0, static_cast<u32>(plst));
    for (usize i = 0; i < tables.size(); ++i) {
        ref(static_cast<u16>(i), offsets[i]);
    }
    std::vector<u8> fork(256, 0);
    put_be(&fork[0], 256, 4);
    put_be(&fork[4], 256 + data.size(), 4);
    put_be(&fork[8], data.size(), 4);
    put_be(&fork[12], map.size(), 4);
    fork.insert(fork.end(), data.begin(), data.end());
    fork.insert(fork.end(), map.begin(), map.end());
    return fork;
}

/// Gives the tables of the XML property list of a UDIF file.
std::vector<std::vector<u8>> tables_of(const std::vector<u8>& whole) {
    auto decode = [](const std::string& text) {
        std::vector<u8> out;
        u32 acc = 0;
        int bits = 0;
        for (const char c : text) {
            const char* digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            const char* p = std::strchr(digits, c);
            if (c == '\0' || p == nullptr) {
                continue;
            }
            acc = (acc << 6U) | static_cast<u32>(p - digits);
            bits += 6;
            if (bits >= 8) {
                bits -= 8;
                out.push_back(static_cast<u8>(acc >> static_cast<u32>(bits)));
            }
        }
        return out;
    };
    const u8* koly = whole.data() + whole.size() - 512;
    const std::string xml(whole.begin() + static_cast<std::ptrdiff_t>(get_be(koly + 216, 8)),
                          whole.begin() + static_cast<std::ptrdiff_t>(get_be(koly + 216, 8) + get_be(koly + 224, 8)));
    std::vector<std::vector<u8>> tables;
    for (usize at = xml.find("<key>blkx</key>"); (at = xml.find("<data>", at)) != std::string::npos;) {
        const usize end = xml.find("</data>", at);
        tables.push_back(decode(xml.substr(at + 6, end - at - 6)));
        at = end;
    }
    return tables;
}

/// An older UDIF image keeps its tables in a resource fork: in the file (flattened), or beside it in an AppleDouble
/// file.
TEST(DmgKinds, ResourceForkTables) {
    const Folder folder("dc_dmg_rsrc");
    const auto bytes = media(1200);
    DmgOptions options;
    options.compression = DmgCompression::raw;
    write_media(folder / "new.dmg", bytes, options);
    const auto whole = read_file(folder / "new.dmg");
    const u8* koly = whole.data() + whole.size() - 512;
    const u64 fork_end = get_be(koly + 32, 8);
    const auto rsrc = resource_fork(tables_of(whole));

    std::vector<u8> flat(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(fork_end));
    std::vector<u8> k(koly, koly + 512);
    put_be(&k[40], flat.size(), 8);
    put_be(&k[48], rsrc.size(), 8);
    put_be(&k[216], 0, 8);
    put_be(&k[224], 0, 8);
    flat.insert(flat.end(), rsrc.begin(), rsrc.end());
    flat.insert(flat.end(), k.begin(), k.end());
    write_file(folder / "flat.dmg", flat);
    auto opened = open_dmg_source(folder / "flat.dmg");
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    EXPECT_EQ(all_of(*opened.value()), bytes);

    // Unflattened: no fork in the file, an AppleDouble file "._NAME" with entry 2.
    std::vector<u8> bare(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(fork_end));
    put_be(&k[40], 0, 8);
    put_be(&k[48], 0, 8);
    bare.insert(bare.end(), k.begin(), k.end());
    write_file(folder / "bare.dmg", bare);
    EXPECT_FALSE(open_dmg_source(folder / "bare.dmg").ok());
    std::vector<u8> apple(26 + 12, 0);
    put_be(&apple[0], 0x00051607, 4);
    put_be(&apple[4], 0x00020000, 4);
    put_be(&apple[24], 1, 2);
    put_be(&apple[26], 2, 4);
    put_be(&apple[30], apple.size(), 4);
    put_be(&apple[34], rsrc.size(), 4);
    apple.insert(apple.end(), rsrc.begin(), rsrc.end());
    write_file(folder / "._bare.dmg", apple);
    auto beside = open_dmg_source(folder / "bare.dmg");
    ASSERT_TRUE(beside.ok()) << beside.error().message;
    EXPECT_EQ(all_of(*beside.value()), bytes);

    EXPECT_FALSE(dmg::resource_fork_blkx(std::vector<u8>(10, 0)).ok());
}

/// A Disk Copy 4.2 image: the checksum of the header, and the data after it, also through open_disc_image().
TEST(DmgKinds, DiskCopy42) {
    const Folder folder("dc_dmg_dc42");
    // The checksum adds each 16-bit word and rotates right: 0001h gives 80000000h, then 0002h gives 40000001h.
    EXPECT_EQ(diskcopy42_checksum(std::vector<u8>{0x00, 0x01}), 0x80000000U);
    EXPECT_EQ(diskcopy42_checksum(std::vector<u8>{0x00, 0x01, 0x00, 0x02}), 0x40000001U);
    const auto bytes = media(1600);  // 800K
    MemorySource source(bytes, 512);
    ASSERT_TRUE(write_diskcopy42(folder / "disk.image", source, "Sample Disk").ok());
    const auto raw = read_file(folder / "disk.image");
    ASSERT_EQ(raw.size(), 84 + bytes.size());
    EXPECT_EQ(raw[0], 11);
    EXPECT_EQ(std::string(raw.begin() + 1, raw.begin() + 12), "Sample Disk");
    EXPECT_EQ(get_be(&raw[64], 4), bytes.size());
    EXPECT_EQ(get_be(&raw[72], 4), diskcopy42_checksum(bytes));
    EXPECT_EQ(raw[80], 1);  // GCR 800K
    EXPECT_EQ(raw[81], 0x22);
    EXPECT_EQ(get_be(&raw[82], 2), 0x0100U);
    auto opened = open_dmg_source(folder / "disk.image");
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    EXPECT_EQ(all_of(*opened.value()), bytes);
    // Without the extension, the header tells the format.
    std::filesystem::copy_file(folder / "disk.image", folder / "disk.bin");
    EXPECT_EQ(detect_image_format(folder / "disk.bin"), ImageFormat::dmg);
    auto disc = open_disc_image(folder / "disk.bin");
    ASSERT_TRUE(disc.ok()) << disc.error().message;
    MemorySource odd(std::vector<u8>(300, 0), 100);
    EXPECT_FALSE(write_diskcopy42(folder / "odd.image", odd, "x").ok());
}

/// open_disc_image() finds the new kinds by their content and gives the password to the reader.
TEST(DmgKinds, DiscImagesWithPasswords) {
    const Folder folder("dc_dmg_detect");
    const auto bytes = media(800);
    write_file(folder / "disk.sparseimage", sparse_image(bytes, 64));
    std::filesystem::copy_file(folder / "disk.sparseimage", folder / "disk.raw");
    EXPECT_EQ(detect_image_format(folder / "disk.raw"), ImageFormat::dmg);
    EXPECT_FALSE(image_needs_password(folder / "disk.raw"));
    write_bundle(folder / "b.sparsebundle", bytes, 32 * 512, {});
    EXPECT_EQ(detect_image_format(folder / "b.sparsebundle"), ImageFormat::dmg);
    EXPECT_TRUE(open_disc_image(folder / "b.sparsebundle").ok());
    if (!dmg_encryption_available()) {
        return;
    }
    DmgOptions options;
    options.compression = DmgCompression::raw;
    options.password = "pw";
    write_media(folder / "secret.bin", bytes, options);
    EXPECT_EQ(detect_image_format(folder / "secret.bin"), ImageFormat::dmg);
    EXPECT_TRUE(image_needs_password(folder / "secret.bin"));
    EXPECT_EQ(open_disc_image(folder / "secret.bin").error().code, ErrorCode::invalid_argument);
    auto disc = open_disc_image(folder / "secret.bin", {"pw"});
    ASSERT_TRUE(disc.ok()) << disc.error().message;
}

}  // namespace
}  // namespace dc::fs
