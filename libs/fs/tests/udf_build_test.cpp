// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/iso_builder.hpp>

#include <gtest/gtest.h>

#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {
namespace {

/// The size of a UDF block.
constexpr usize kBlock = 2048;

/// Reads a little-endian 16-bit value.
u32 le16(const u8* p) {
    return p[0] | (static_cast<u32>(p[1]) << 8U);
}

/// Reads a little-endian 32-bit value.
u32 le32(const u8* p) {
    return le16(p) | (le16(p + 2) << 16U);
}

/// Reads a little-endian 64-bit value.
u64 le64(const u8* p) {
    return le32(p) | (static_cast<u64>(le32(p + 4)) << 32U);
}

/// Computes CRC-16 with the polynomial 0x1021 and start value 0, as ECMA-167 7.2.6 gives it.
u16 crc_itu(const u8* p, usize n) {
    u16 crc = 0;
    for (usize i = 0; i < n; ++i) {
        for (int bit = 7; bit >= 0; --bit) {
            const bool top = ((crc >> 15U) & 1U) != ((p[i] >> static_cast<unsigned>(bit)) & 1U);
            crc = static_cast<u16>(crc << 1U);
            if (top) {
                crc ^= 0x1021;
            }
        }
    }
    return crc;
}

/// Gives n bytes that count up from a start value.
std::vector<u8> counting(usize n, u8 start = 0) {
    std::vector<u8> v(n);
    for (usize i = 0; i < n; ++i) {
        v[i] = static_cast<u8>(start + i);
    }
    return v;
}

/// Decodes OSTA compressed Unicode to UTF-8, for the names of the tests.
std::string decode(const u8* p, usize n) {
    if (n == 0) {
        return {};
    }
    std::u16string units;
    if (p[0] == 8) {
        for (usize i = 1; i < n; ++i) {
            units.push_back(p[i]);
        }
    } else {
        for (usize i = 1; i + 1 < n; i += 2) {
            units.push_back(static_cast<char16_t>((p[i] << 8U) | p[i + 1]));
        }
    }
    std::string out;
    for (usize i = 0; i < units.size(); ++i) {
        u32 c = units[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < units.size()) {
            c = 0x10000 + ((c - 0xD800) << 10U) + (units[++i] - 0xDC00U);
        }
        if (c < 0x80) {
            out += static_cast<char>(c);
        } else if (c < 0x800) {
            out += static_cast<char>(0xC0 | (c >> 6U));
            out += static_cast<char>(0x80 | (c & 0x3FU));
        } else if (c < 0x10000) {
            out += static_cast<char>(0xE0 | (c >> 12U));
            out += static_cast<char>(0x80 | ((c >> 6U) & 0x3FU));
            out += static_cast<char>(0x80 | (c & 0x3FU));
        } else {
            out += static_cast<char>(0xF0 | (c >> 18U));
            out += static_cast<char>(0x80 | ((c >> 12U) & 0x3FU));
            out += static_cast<char>(0x80 | ((c >> 6U) & 0x3FU));
            out += static_cast<char>(0x80 | (c & 0x3FU));
        }
    }
    return out;
}

/// Decodes a d-string field of n bytes: the length is in the last byte.
std::string dstring(const u8* p, usize n) {
    return decode(p, p[n - 1]);
}

/// A file or folder that the test reader found.
struct UdfFile {
    bool folder{false};              ///< True for a folder.
    bool hidden{false};              ///< The hidden bit of the file identifier.
    u64 size{0};                     ///< The information length.
    u64 unique_id{0};                ///< The unique ID of the file entry.
    u16 links{0};                    ///< The link count of the file entry.
    std::vector<u8> data;            ///< The data of a file.
    std::vector<std::string> names;  ///< The names in a folder, in order.
};

/// A small UDF reader of the tests. It checks the tag of each descriptor that it reads.
class UdfReader {
public:
    /// Keeps the image and the first block of the session.
    explicit UdfReader(const std::vector<u8>& image, u64 session_start = 0) : image_(image), session_(session_start) {}

    /// Gives block b of the image (absolute).
    [[nodiscard]] const u8* block(u64 b) const { return image_.data() + (b - session_) * kBlock; }

    /// Checks the tag of a descriptor: the identifier, the version, the checksum, the CRC and the location.
    void check_tag(const u8* d, u16 id, u32 location) const {
        EXPECT_EQ(le16(d), id);
        EXPECT_EQ(le16(d + 2), version);
        u8 sum = 0;
        for (usize i = 0; i < 16; ++i) {
            if (i != 4) {
                sum = static_cast<u8>(sum + d[i]);
            }
        }
        EXPECT_EQ(d[4], sum) << "tag " << id;
        EXPECT_EQ(le16(d + 8), crc_itu(d + 16, le16(d + 10))) << "tag " << id;
        EXPECT_EQ(le32(d + 12), location) << "tag " << id;
    }

    /// Reads the anchor, the volume descriptor sequence, the file set and the root folder.
    void open() {
        const u8* anchor = block(session_ + 256);
        version = static_cast<u16>(le16(anchor + 2));
        check_tag(anchor, 2, static_cast<u32>(session_ + 256));
        const u64 last = session_ + image_.size() / kBlock - 1;
        check_tag(block(last), 2, static_cast<u32>(last));
        const u32 vds = le32(anchor + 20);
        EXPECT_EQ(le32(anchor + 16), 16 * kBlock);
        const u32 reserve = le32(anchor + 28);
        for (u32 b = vds;; ++b) {
            const u8* d = block(b);
            const u32 id = le16(d);
            check_tag(d, static_cast<u16>(id), b);
            // The reserve sequence is the same, except the locations.
            EXPECT_EQ(std::memcmp(d + 16, block(reserve + b - vds) + 16, 496), 0);
            if (id == 1) {
                volume_id = dstring(d + 24, 32);
                volume_set = dstring(d + 72, 128);
            } else if (id == 5) {
                partition_start = le32(d + 188);
                partition_length = le32(d + 192);
                contents = std::string(reinterpret_cast<const char*>(d + 25), 6);
                EXPECT_EQ(le32(d + 184), 1U);  // Read only.
            } else if (id == 6) {
                logical_id = dstring(d + 84, 128);
                EXPECT_EQ(le32(d + 212), kBlock);
                domain = std::string(reinterpret_cast<const char*>(d + 217), 19);
                domain_revision = le16(d + 216 + 24);
                file_set = le32(d + 248 + 4);
                file_set_partition = le16(d + 248 + 8);
                integrity = le32(d + 436);
                maps = le32(d + 268);
                EXPECT_EQ(d[440], 1);
                if (maps == 2) {
                    // The type 2 map of the metadata partition.
                    const u8* m = d + 446;
                    EXPECT_EQ(m[0], 2);
                    EXPECT_EQ(m[1], 64);
                    EXPECT_EQ(std::string(reinterpret_cast<const char*>(m + 5), 23), "*UDF Metadata Partition");
                    metadata_file = le32(m + 40);
                    metadata_mirror = le32(m + 44);
                    EXPECT_EQ(le32(m + 48), 0xFFFFFFFFU);
                    EXPECT_EQ(m[58] & 1U, 1U);  // The mirror is a duplicate.
                }
            } else if (id == 8) {
                break;
            }
        }
        const u8* lvid = block(integrity);
        check_tag(lvid, 9, integrity);
        EXPECT_EQ(le32(lvid + 28), 1U);  // Closed.
        next_unique_id = le64(lvid + 40);
        EXPECT_EQ(le32(lvid + 84), partition_length);
        files = le32(lvid + 88 + 32);
        folders = le32(lvid + 88 + 36);
        min_read = le16(lvid + 88 + 40);

        if (maps == 2) {
            // The metadata file and its mirror: one extent each, with the same bytes.
            const u8* fe = part(metadata_file);
            check_tag(fe, 261, metadata_file);
            EXPECT_EQ(fe[16 + 11], 250);
            const u8* mirror = part(metadata_mirror);
            check_tag(mirror, 261, metadata_mirror);
            EXPECT_EQ(mirror[16 + 11], 251);
            EXPECT_EQ(le32(fe + 172), 8U);
            metadata_start = le32(fe + 176 + 4);
            const u32 bytes = le32(fe + 176);
            EXPECT_EQ(metadata_start % 32, 0U);
            EXPECT_EQ(bytes % (32 * kBlock), 0U);
            EXPECT_EQ(std::memcmp(part(metadata_start), part(le32(mirror + 176 + 4)), bytes), 0);
        }
        EXPECT_EQ(file_set_partition, maps == 2 ? 1U : 0U);
        const u8* fsd = meta(file_set);
        check_tag(fsd, 256, file_set);
        file_set_id = dstring(fsd + 304, 32);
        root = le32(fsd + 400 + 4);
        EXPECT_EQ(le32(fsd + 400), kBlock);
    }

    /// Gives block b of the partition.
    [[nodiscard]] const u8* part(u32 b) const { return block(partition_start + b); }

    /// Gives block b of the partition of the file entries: the metadata partition when there is one.
    [[nodiscard]] const u8* meta(u32 b) const { return maps == 2 ? part(metadata_start + b) : part(b); }

    /// Reads the file entry at block b of the partition of the entries, with its data.
    [[nodiscard]] UdfFile entry(u32 b) const {
        const u8* fe = meta(b);
        check_tag(fe, 261, b);
        UdfFile f;
        f.folder = fe[16 + 11] == 4;
        f.links = static_cast<u16>(le16(fe + 48));
        f.size = le64(fe + 56);
        f.unique_id = le64(fe + 160);
        // Short allocation descriptors are in the partition of the entry. Long ones name their partition: file data
        // next to a metadata partition is in partition 0.
        const u32 kind = le16(fe + 16 + 18) & 7U;
        EXPECT_EQ(kind, !f.folder && maps == 2 ? 1U : 0U);
        const u32 ea = le32(fe + 168);
        const u32 ads = le32(fe + 172);
        for (u32 i = 0; i < ads; i += kind == 1 ? 16 : 8) {
            const u8* ad = fe + 176 + ea + i;
            const u32 bytes = le32(ad) & 0x3FFFFFFFU;
            const u8* data = kind == 1 && le16(ad + 8) == 0 ? part(le32(ad + 4)) : meta(le32(ad + 4));
            f.data.insert(f.data.end(), data, data + bytes);
        }
        EXPECT_EQ(f.data.size(), f.size);
        return f;
    }

    /// Finds a path from the root, such as "/Docs/a.txt", and gives its entry. A folder gets the names of its
    /// entries.
    [[nodiscard]] std::optional<UdfFile> find(std::string_view path) const {
        u32 at = root;
        bool hidden = false;
        std::string_view rest = path.substr(1);
        for (;;) {
            UdfFile f = entry(at);
            f.hidden = hidden;
            std::map<std::string, std::pair<u32, bool>> names;
            if (f.folder) {
                usize pos = 0;
                const u8* fe = meta(at);
                const u32 dir_block = le32(fe + 176 + le32(fe + 168) + 4);
                bool first_fid = true;
                while (pos < f.data.size()) {
                    const u8* fid = f.data.data() + pos;
                    check_tag(fid, 257, static_cast<u32>(dir_block + pos / kBlock));
                    const u8 bits = fid[18];
                    const u8 len = fid[19];
                    const u32 icb = le32(fid + 24);
                    EXPECT_EQ(le16(fid + 28), maps == 2 ? 1U : 0U);
                    const u32 iu = le16(fid + 36);
                    if (first_fid) {
                        EXPECT_EQ(bits & 0x08U, 0x08U);  // The parent comes first.
                        first_fid = false;
                    } else {
                        const std::string name = decode(fid + 38 + iu, len);
                        f.names.push_back(name);
                        names[name] = {icb, (bits & 1U) != 0};
                    }
                    pos += (38 + iu + len + 3) & ~usize{3};
                }
            }
            if (rest.empty()) {
                return f;
            }
            const usize slash = rest.find('/');
            const std::string name(rest.substr(0, slash));
            rest = slash == std::string_view::npos ? std::string_view() : rest.substr(slash + 1);
            const auto it = names.find(name);
            if (it == names.end()) {
                return std::nullopt;
            }
            at = it->second.first;
            hidden = it->second.second;
        }
    }

    u16 version{0};             ///< The descriptor version of the tags.
    std::string volume_id;      ///< The volume identifier of the primary volume descriptor.
    std::string volume_set;     ///< The volume set identifier.
    std::string logical_id;     ///< The logical volume identifier.
    std::string file_set_id;    ///< The file set identifier.
    std::string contents;       ///< The partition contents: "+NSR02" or "+NSR03".
    std::string domain;         ///< The domain identifier.
    u32 domain_revision{0};     ///< The revision of the domain identifier.
    u32 partition_start{0};     ///< The first block of the partition.
    u32 partition_length{0};    ///< The number of blocks of the partition.
    u32 file_set{0};            ///< The block of the file set descriptor in the partition.
    u32 file_set_partition{0};  ///< The partition reference of the file set descriptor.
    u32 maps{0};                ///< The number of partition maps: 2 with a metadata partition.
    u32 metadata_file{0};       ///< The block of the metadata file entry in partition 0.
    u32 metadata_mirror{0};     ///< The block of the metadata mirror file entry in partition 0.
    u32 metadata_start{0};      ///< The first block of the metadata partition in partition 0.
    u32 integrity{0};           ///< The block of the integrity descriptor.
    u32 root{0};                ///< The block of the root file entry in the partition.
    u64 next_unique_id{0};      ///< The next unique ID of the integrity descriptor.
    u32 files{0};               ///< The number of files of the integrity descriptor.
    u32 folders{0};             ///< The number of folders of the integrity descriptor.
    u32 min_read{0};            ///< The least UDF revision that reads the volume.

private:
    const std::vector<u8>& image_;
    u64 session_;
};

/// Gives a builder with folders, a Unicode name, an empty hidden file and a file of 3 blocks.
IsoBuilder sample_builder() {
    IsoBuilder b;
    const DateTime d{2026, 12, 13, 4, 30, 0, 60};
    EXPECT_TRUE(b.add_folder("/Docs", d).ok());
    EXPECT_TRUE(b.add_file("/Docs/thesis final version.docx", 5000, d, bytes_reader(counting(5000, 7))).ok());
    EXPECT_TRUE(b.add_file("/Photos/2026/写真 ünïcode.jpg", 4096, d, bytes_reader(counting(4096))).ok());
    EXPECT_TRUE(b.add_file("/secret.txt", 0, d, bytes_reader({}), true).ok());
    return b;
}

/// Gives the build options of the tests with a UDF revision.
IsoBuildOptions udf_options(UdfRevision revision) {
    IsoBuildOptions o;
    o.header = default_header("DeckCast Dub 0.2.0", "Backup 2026", DateTime{2026, 12, 13, 4, 30, 0, 60});
    o.udf = revision;
    return o;
}

/// Builds the volume into memory and gives the bytes.
std::vector<u8> build(IsoBuilder& b, const IsoBuildOptions& o) {
    MemorySink sink(2048);
    auto r = b.build(sink, o);
    EXPECT_TRUE(r.ok()) << (r.ok() ? "" : r.error().message);
    if (r.ok()) {
        EXPECT_EQ(sink.bytes().size(), r.value().blocks * kBlock);
    }
    return sink.take();
}

/// Checks the CRC of the test reader with the check value of CRC-16/XMODEM.
TEST(UdfBuild, CrcCheckValue) {
    const std::string_view check = "123456789";
    EXPECT_EQ(crc_itu(reinterpret_cast<const u8*>(check.data()), check.size()), 0x31C3);
}

/// Writes an ISO 9660 and UDF 1.02 bridge volume: both file systems give the same files.
TEST(UdfBuild, BridgeVolume) {
    IsoBuilder b = sample_builder();
    const std::vector<u8> image = build(b, udf_options(UdfRevision::r1_02));
    ASSERT_GT(image.size(), 258 * kBlock);

    // The ISO 9660 descriptors, then the recognition sequence.
    EXPECT_EQ(std::memcmp(image.data() + 16 * kBlock + 1, "CD001", 5), 0);
    EXPECT_EQ(std::memcmp(image.data() + 19 * kBlock + 1, "BEA01", 5), 0);
    EXPECT_EQ(std::memcmp(image.data() + 20 * kBlock + 1, "NSR02", 5), 0);
    EXPECT_EQ(std::memcmp(image.data() + 21 * kBlock + 1, "TEA01", 5), 0);

    UdfReader udf(image);
    udf.open();
    EXPECT_EQ(udf.version, 2);
    EXPECT_EQ(udf.contents, "+NSR02");
    EXPECT_EQ(udf.domain, "*OSTA UDF Compliant");
    EXPECT_EQ(udf.domain_revision, 0x0102U);
    EXPECT_EQ(udf.min_read, 0x0102U);
    EXPECT_EQ(udf.volume_id, "Backup 2026");
    EXPECT_EQ(udf.logical_id, "Backup 2026");
    EXPECT_EQ(udf.file_set_id, "Backup 2026");
    EXPECT_EQ(udf.volume_set.size(), 16U + 11U);
    EXPECT_EQ(udf.volume_set.substr(16), "Backup 2026");
    EXPECT_EQ(udf.partition_start, 257U);
    EXPECT_EQ(udf.partition_start + udf.partition_length, image.size() / kBlock - 1);
    EXPECT_EQ(udf.files, 3U);
    EXPECT_EQ(udf.folders, 4U);
    EXPECT_EQ(udf.next_unique_id, 16U + 6U);

    const auto rootdir = udf.find("/");
    ASSERT_TRUE(rootdir.has_value());
    EXPECT_EQ(rootdir->unique_id, 0U);
    EXPECT_EQ(rootdir->links, 3);  // The root, and the parent entries of Docs and Photos.
    EXPECT_EQ(rootdir->names, (std::vector<std::string>{"Docs", "Photos", "secret.txt"}));
    const auto thesis = udf.find("/Docs/thesis final version.docx");
    ASSERT_TRUE(thesis.has_value());
    EXPECT_EQ(thesis->data, counting(5000, 7));
    EXPECT_GE(thesis->unique_id, 16U);
    const auto photo = udf.find("/Photos/2026/写真 ünïcode.jpg");
    ASSERT_TRUE(photo.has_value());
    EXPECT_EQ(photo->data, counting(4096));
    const auto secret = udf.find("/secret.txt");
    ASSERT_TRUE(secret.has_value());
    EXPECT_TRUE(secret->hidden);
    EXPECT_EQ(secret->size, 0U);

    // The ISO 9660 tree points to the same file data.
    MemorySource source(image, 2048);
    auto iso = open_iso9660(source);
    ASSERT_TRUE(iso.ok()) << iso.error().message;
    EXPECT_EQ(iso.value().info().block_count, image.size() / kBlock);
    auto e = iso.value().find("/Docs/thesis final version.docx");
    ASSERT_TRUE(e.ok());
    std::vector<u8> data(5000);
    ASSERT_TRUE(iso.value().read(e.value(), 0, data).ok());
    EXPECT_EQ(data, counting(5000, 7));
}

/// Writes a UDF 2.01 volume without ISO 9660: the recognition sequence starts at block 16.
TEST(UdfBuild, UdfAlone) {
    IsoBuilder b = sample_builder();
    IsoBuildOptions o = udf_options(UdfRevision::r2_01);
    o.iso9660 = false;
    const std::vector<u8> image = build(b, o);
    EXPECT_EQ(std::memcmp(image.data() + 16 * kBlock + 1, "BEA01", 5), 0);
    EXPECT_EQ(std::memcmp(image.data() + 17 * kBlock + 1, "NSR03", 5), 0);
    UdfReader udf(image);
    udf.open();
    EXPECT_EQ(udf.version, 3);
    EXPECT_EQ(udf.contents, "+NSR03");
    EXPECT_EQ(udf.domain_revision, 0x0201U);
    const auto thesis = udf.find("/Docs/thesis final version.docx");
    ASSERT_TRUE(thesis.has_value());
    EXPECT_EQ(thesis->data, counting(5000, 7));
    MemorySource source(image, 2048);
    EXPECT_FALSE(open_iso9660(source).ok());
}

/// Writes each revision, and a session that starts after block 0: the locations are absolute.
TEST(UdfBuild, RevisionsAndSessionStart) {
    for (const auto& [revision, version] :
         {std::pair{UdfRevision::r1_50, 2}, std::pair{UdfRevision::r2_00, 3}, std::pair{UdfRevision::r2_01, 3},
          std::pair{UdfRevision::r2_50, 3}, std::pair{UdfRevision::r2_60, 3}}) {
        IsoBuilder b = sample_builder();
        IsoBuildOptions o = udf_options(revision);
        o.session_start = 11400;
        const std::vector<u8> image = build(b, o);
        UdfReader udf(image, 11400);
        udf.open();
        EXPECT_EQ(udf.version, version);
        EXPECT_EQ(udf.domain_revision, static_cast<u32>(revision));
        EXPECT_EQ(udf.partition_start, 11400U + 257U);
        EXPECT_EQ(udf.maps, static_cast<u16>(revision) >= 0x0250 ? 2U : 1U);
        EXPECT_EQ(udf.min_read, static_cast<u32>(revision));
        const auto photo = udf.find("/Photos/2026/写真 ünïcode.jpg");
        ASSERT_TRUE(photo.has_value());
        EXPECT_EQ(photo->data, counting(4096));
    }
}

/// Writes a UDF 2.50 bridge volume: the entries and folders are in the metadata partition, the file data in
/// partition 0, and the ISO 9660 tree reads the same data.
TEST(UdfBuild, MetadataPartition) {
    IsoBuilder b = sample_builder();
    const std::vector<u8> image = build(b, udf_options(UdfRevision::r2_50));
    UdfReader udf(image);
    udf.open();
    EXPECT_EQ(udf.maps, 2U);
    EXPECT_EQ(udf.metadata_file, 0U);
    EXPECT_EQ(udf.metadata_mirror, 1U);
    EXPECT_EQ(udf.metadata_start, 32U);
    EXPECT_EQ(udf.contents, "+NSR03");
    const auto rootdir = udf.find("/");
    ASSERT_TRUE(rootdir.has_value());
    EXPECT_EQ(rootdir->names, (std::vector<std::string>{"Docs", "Photos", "secret.txt"}));
    const auto thesis = udf.find("/Docs/thesis final version.docx");
    ASSERT_TRUE(thesis.has_value());
    EXPECT_EQ(thesis->data, counting(5000, 7));
    const auto secret = udf.find("/secret.txt");
    ASSERT_TRUE(secret.has_value());
    EXPECT_TRUE(secret->hidden);

    MemorySource source(image, 2048);
    auto iso = open_iso9660(source);
    ASSERT_TRUE(iso.ok());
    auto e = iso.value().find("/Docs/thesis final version.docx");
    ASSERT_TRUE(e.ok());
    std::vector<u8> data(5000);
    ASSERT_TRUE(iso.value().read(e.value(), 0, data).ok());
    EXPECT_EQ(data, counting(5000, 7));
}

/// Refuses options that cannot be written, and names that UDF cannot hold.
TEST(UdfBuild, Errors) {
    IsoBuilder b = sample_builder();
    IsoBuildOptions o = udf_options(UdfRevision::none);
    o.iso9660 = false;
    MemorySink sink(2048);
    EXPECT_EQ(b.build(sink, o).error().code, ErrorCode::invalid_argument);
    o = udf_options(UdfRevision::r1_02);
    o.xa = true;
    EXPECT_EQ(b.build(sink, o).error().code, ErrorCode::unsupported);
    o = udf_options(static_cast<UdfRevision>(0x0300));
    EXPECT_EQ(b.build(sink, o).error().code, ErrorCode::unsupported);

    IsoBuilder longer;
    ASSERT_TRUE(longer.add_file("/" + std::string(255, 'a'), 1, {}, bytes_reader({1})).ok());
    EXPECT_EQ(longer.build(sink, udf_options(UdfRevision::r1_02)).error().code, ErrorCode::invalid_argument);
    IsoBuilder fits;
    ASSERT_TRUE(fits.add_file("/" + std::string(254, 'a'), 1, {}, bytes_reader({1})).ok());
    EXPECT_TRUE(fits.plan(udf_options(UdfRevision::r1_02)).ok());
}

}  // namespace
}  // namespace dc::fs
