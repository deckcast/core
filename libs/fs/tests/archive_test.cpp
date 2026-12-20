// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "archive_internal.hpp"
#include "arj_writer.hpp"
#include "checksum.hpp"
#include "chm_writer.hpp"
#include "squashfs_writer.hpp"
#include "stuffit_writer.hpp"

#include <deckcast/fs/archive.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <random>
#include <string>
#include <vector>

#if DC_FS_HAVE_LIBARCHIVE
#include <archive.h>
#include <archive_entry.h>
#endif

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

/// Gives bytes of a text.
std::vector<u8> bytes_of(std::string_view text) {
    return {text.begin(), text.end()};
}

/// Gives random bytes from a seed.
std::vector<u8> random_bytes(usize size, u32 seed) {
    std::mt19937 rng(seed);
    std::vector<u8> out(size);
    for (u8& b : out) {
        b = static_cast<u8>(rng() & 0x0F);  // Few values: the compressors make the data smaller.
    }
    return out;
}

/// Writes a big-endian value of n bytes.
void put_be(std::vector<u8>& out, usize at, u64 value, usize n) {
    for (usize i = 0; i < n; ++i) {
        out[at + i] = static_cast<u8>(value >> (8 * (n - 1 - i)));
    }
}

/// Appends a big-endian value of n bytes.
void push_be(std::vector<u8>& out, u64 value, usize n) {
    out.resize(out.size() + n);
    put_be(out, out.size() - n, value, n);
}

/// Reads all of a fork of an entry, in parts of a given size.
std::vector<u8> read_all(Archive& archive, usize index, ArchiveFork fork, usize part = 4096) {
    std::vector<u8> out;
    std::vector<u8> buffer(part);
    for (;;) {
        auto n = archive.read(index, out.size(), buffer, fork);
        EXPECT_TRUE(n) << (n ? "" : n.error().message);
        if (!n || n.value() == 0) {
            return out;
        }
        out.insert(out.end(), buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(n.value()));
    }
}

/// Makes a MacBinary file. version 1 writes no check value; 2 writes the CRC and the version bytes.
std::vector<u8> make_macbinary(int version, std::string_view name, const std::vector<u8>& data,
                               const std::vector<u8>& resource) {
    std::vector<u8> h(128, 0);
    h[1] = static_cast<u8>(name.size());
    std::memcpy(&h[2], name.data(), name.size());
    std::memcpy(&h[65], "TEXT", 4);
    std::memcpy(&h[69], "ttxt", 4);
    h[73] = 0x01;
    put_be(h, 83, data.size(), 4);
    put_be(h, 87, resource.size(), 4);
    put_be(h, 91, 3'900'000'000U, 4);
    put_be(h, 95, 3'900'000'000U, 4);
    if (version >= 2) {
        h[101] = 0x20;
        h[122] = 129;
        h[123] = 129;
        put_be(h, 124, detail::crc16_ccitt(std::span<const u8>(h).first(124)), 2);
    }
    std::vector<u8> out = h;
    out.insert(out.end(), data.begin(), data.end());
    out.resize((out.size() + 127) / 128 * 128);
    out.insert(out.end(), resource.begin(), resource.end());
    out.resize((out.size() + 127) / 128 * 128);
    return out;
}

/// Makes a BinHex 4.0 file: the stream, its runs and its 6-bit characters, in lines of 64 characters.
std::string make_binhex(std::string_view name, const std::vector<u8>& data, const std::vector<u8>& resource,
                        bool break_crc = false) {
    std::vector<u8> s(1, static_cast<u8>(name.size()));
    s.reserve(name.size() + data.size() + resource.size() + 32);
    s.insert(s.end(), name.begin(), name.end());
    s.push_back(0);
    s.insert(s.end(), {'T', 'E', 'X', 'T', 't', 't', 'x', 't', 0x01, 0x00});
    push_be(s, data.size(), 4);
    push_be(s, resource.size(), 4);
    push_be(s, detail::crc16_ccitt(s), 2);
    s.insert(s.end(), data.begin(), data.end());
    push_be(s, static_cast<u16>(detail::crc16_ccitt(data) ^ (break_crc ? 1 : 0)), 2);
    s.insert(s.end(), resource.begin(), resource.end());
    push_be(s, detail::crc16_ccitt(resource), 2);
    // Runs: a byte that comes 4 or more times becomes the byte, 0x90 and the count; 0x90 itself becomes 0x90 0x00.
    std::vector<u8> r;
    for (usize i = 0; i < s.size();) {
        usize n = 1;
        while (i + n < s.size() && s[i + n] == s[i] && n < 255) {
            ++n;
        }
        if (s[i] == 0x90) {
            r.push_back(0x90);
            r.push_back(0x00);
            n = 1;
        } else if (n >= 4) {
            r.push_back(s[i]);
            r.push_back(0x90);
            r.push_back(static_cast<u8>(n));
        } else {
            r.push_back(s[i]);
            n = 1;
        }
        i += n;
    }
    constexpr std::string_view kAlphabet = "!\"#$%&'()*+,-012345689@ABCDEFGHIJKLMNPQRSTUVXYZ[`abcdefhijklmpqr";
    std::string text = "(This file must be converted with BinHex 4.0)\r\n:";
    u32 bits = 0;
    int count = 0;
    usize column = 1;
    /// Adds one character and breaks the line after 64 characters.
    const auto put = [&](u32 v) {
        text += kAlphabet[v & 0x3F];
        if (++column == 64) {
            text += "\r\n";
            column = 0;
        }
    };
    for (const u8 b : r) {
        bits = (bits << 8) | b;
        count += 8;
        while (count >= 6) {
            count -= 6;
            put(bits >> count);
        }
    }
    if (count > 0) {
        put(bits << (6 - count));
    }
    text += ":\r\n";
    return text;
}

/// Checks the path cleaner and the format names.
TEST(Archive, CleansPaths) {
    EXPECT_EQ(clean_archive_path("/a//b/./c/"), "a/b/c");
    EXPECT_EQ(clean_archive_path("dir\\file.txt"), "dir/file.txt");
    EXPECT_EQ(clean_archive_path("./"), "");
    EXPECT_EQ(clean_archive_path("../x"), "../x");
    EXPECT_STREQ(to_string(ArchiveFormat::seven_zip), "7z");
    EXPECT_STREQ(to_string(ArchiveFormat::macbinary), "MacBinary");
}

/// Opens MacBinary I and II files and reads both forks and the Finder facts.
TEST(Archive, OpensMacBinary) {
    Folder folder("dc_archive_macbinary");
    const std::vector<u8> data = bytes_of("Hello from the data fork");
    const std::vector<u8> resource = random_bytes(300, 1);
    for (const int version : {1, 2}) {
        const auto file = folder / ("file" + std::to_string(version) + ".bin");
        write_file(file, make_macbinary(version, "Read Me/1", data, resource));
        ASSERT_TRUE(looks_like_archive(file));
        auto opened = open_archive(file);
        ASSERT_TRUE(opened) << opened.error().message;
        Archive& a = *opened.value();
        EXPECT_EQ(a.info().format, ArchiveFormat::macbinary);
        ASSERT_EQ(a.entries().size(), 1U);
        const ArchiveEntry& e = a.entries()[0];
        EXPECT_EQ(e.path, "Read Me:1");
        EXPECT_EQ(e.mac_type, "TEXT");
        EXPECT_EQ(e.mac_creator, "ttxt");
        EXPECT_EQ(e.finder_flags, version >= 2 ? 0x0120 : 0x0100);
        EXPECT_EQ(e.size, data.size());
        EXPECT_EQ(e.resource_size, resource.size());
        EXPECT_EQ(e.modified.year, 2027);
        EXPECT_EQ(read_all(a, 0, ArchiveFork::data, 7), data);
        EXPECT_EQ(read_all(a, 0, ArchiveFork::resource, 100), resource);
        EXPECT_EQ(a.info().files, 1U);
        EXPECT_EQ(a.info().bytes, data.size() + resource.size());
    }
}

/// Refuses a text file, a cut MacBinary file and a missing file.
TEST(Archive, RefusesFilesThatAreNotArchives) {
    Folder folder("dc_archive_refuses");
    const auto text = folder / "plain.txt";
    write_file(text, bytes_of(std::string(600, 'x')));
    EXPECT_FALSE(looks_like_archive(text));
    EXPECT_FALSE(open_archive(text));
    // A MacBinary header whose forks are larger than the file.
    std::vector<u8> cut = make_macbinary(2, "Cut", random_bytes(1000, 2), {});
    cut.resize(300);
    const auto cut_file = folder / "cut.bin";
    write_file(cut_file, cut);
    EXPECT_EQ(detail::sniff_mac_archive(cut, cut.size()), ArchiveFormat::unknown);
    EXPECT_FALSE(open_archive(folder / "missing.zip"));
}

/// Decodes a BinHex 4.0 file with runs, refuses a wrong CRC and keeps to the memory limit.
TEST(Archive, OpensBinHex) {
    Folder folder("dc_archive_binhex");
    std::vector<u8> data = bytes_of("BinHex text ");
    data.insert(data.end(), 40, 'A');             // A run.
    data.insert(data.end(), {0x90, 0x90, 0x01});  // The run marker as data.
    data.insert(data.end(), 300, 0x90);           // A run of the marker.
    const std::vector<u8> resource = random_bytes(2000, 3);
    const auto file = folder / "file.hqx";
    const std::string text = make_binhex("Notes", data, resource);
    write_file(file, bytes_of(text));
    ASSERT_TRUE(looks_like_archive(file));
    auto opened = open_archive(file);
    ASSERT_TRUE(opened) << opened.error().message;
    Archive& a = *opened.value();
    EXPECT_EQ(a.info().format, ArchiveFormat::binhex);
    ASSERT_EQ(a.entries().size(), 1U);
    EXPECT_EQ(a.entries()[0].path, "Notes");
    EXPECT_EQ(a.entries()[0].mac_type, "TEXT");
    EXPECT_EQ(a.entries()[0].finder_flags, 0x0100);
    EXPECT_EQ(read_all(a, 0, ArchiveFork::data), data);
    EXPECT_EQ(read_all(a, 0, ArchiveFork::resource, 333), resource);

    const auto broken = folder / "broken.hqx";
    write_file(broken, bytes_of(make_binhex("Notes", data, resource, true)));
    auto bad = open_archive(broken);
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code, ErrorCode::parse);

    // The memory limit stops a file that is too large.
    ArchiveOptions tight;
    tight.max_memory_bytes = 1000;
    EXPECT_FALSE(open_archive(file, tight));
}

/// Opens an AppleSingle file and an AppleDouble header file.
TEST(Archive, OpensAppleSingleAndAppleDouble) {
    Folder folder("dc_archive_applesingle");
    const std::vector<u8> data = bytes_of("AppleSingle data fork");
    const std::vector<u8> resource = random_bytes(500, 4);
    const std::string name = "Report";
    /// Makes the file: a header, the entry table, the name, the Finder info, the dates and the forks.
    const auto make = [&](u32 magic, bool with_data) {
        std::vector<u8> out(26, 0);
        put_be(out, 0, magic, 4);
        put_be(out, 4, 0x00020000, 4);
        const u16 count = with_data ? 5 : 4;
        put_be(out, 24, count, 2);
        u64 offset = 26 + u64{count} * 12;
        std::vector<std::pair<u32, std::vector<u8>>> parts;
        parts.emplace_back(3, bytes_of(name));
        std::vector<u8> finder(32, 0);
        std::memcpy(finder.data(), "APPLMACS", 8);
        finder[8] = 0x40;
        parts.emplace_back(9, finder);
        std::vector<u8> dates(16, 0);
        put_be(dates, 4, 86400 * 366, 4);  // 2001-01-01.
        parts.emplace_back(8, dates);
        parts.emplace_back(2, resource);
        if (with_data) {
            parts.emplace_back(1, data);
        }
        std::vector<u8> body;
        for (const auto& [id, bytes] : parts) {
            push_be(out, id, 4);
            push_be(out, offset + body.size(), 4);
            push_be(out, bytes.size(), 4);
            body.insert(body.end(), bytes.begin(), bytes.end());
        }
        out.insert(out.end(), body.begin(), body.end());
        return out;
    };
    const auto single = folder / "report.as";
    write_file(single, make(0x00051600, true));
    auto opened = open_archive(single);
    ASSERT_TRUE(opened) << opened.error().message;
    EXPECT_EQ(opened.value()->info().format, ArchiveFormat::applesingle);
    const ArchiveEntry& e = opened.value()->entries()[0];
    EXPECT_EQ(e.path, "Report");
    EXPECT_EQ(e.mac_type, "APPL");
    EXPECT_EQ(e.mac_creator, "MACS");
    EXPECT_EQ(e.finder_flags, 0x4000);
    EXPECT_EQ(e.modified.year, 2001);
    EXPECT_EQ(e.modified.month, 1);
    EXPECT_EQ(e.modified.day, 1);
    EXPECT_EQ(read_all(*opened.value(), 0, ArchiveFork::data), data);
    EXPECT_EQ(read_all(*opened.value(), 0, ArchiveFork::resource), resource);

    const auto twin = folder / "._report";
    write_file(twin, make(0x00051607, false));
    auto dbl = open_archive(twin);
    ASSERT_TRUE(dbl) << dbl.error().message;
    EXPECT_EQ(dbl.value()->info().format, ArchiveFormat::appledouble);
    EXPECT_EQ(dbl.value()->entries()[0].size, 0U);
    EXPECT_EQ(read_all(*dbl.value(), 0, ArchiveFork::resource), resource);
}

#if DC_FS_HAVE_LIBARCHIVE

/// One file of a test archive.
struct TestFile {
    std::string path;      ///< The path in the archive.
    std::vector<u8> data;  ///< The contents.
    std::string link;      ///< The target of a symbolic link, or empty.
};

/// Writes an archive with libarchive. It gives false when this libarchive cannot write the format.
bool write_archive(const std::filesystem::path& file, const std::string& format, const std::string& filter,
                   const std::vector<TestFile>& files, const std::string& password = {}) {
    archive* a = archive_write_new();
    bool ok = archive_write_set_format_by_name(a, format.c_str()) == ARCHIVE_OK;
    if (ok && !filter.empty()) {
        ok = archive_write_add_filter_by_name(a, filter.c_str()) == ARCHIVE_OK;
    }
    if (ok && !password.empty()) {
        ok = archive_write_set_options(a, "zip:encryption=aes256") == ARCHIVE_OK &&
             archive_write_set_passphrase(a, password.c_str()) == ARCHIVE_OK;
    }
    ok = ok && archive_write_open_filename(a, file.string().c_str()) == ARCHIVE_OK;
    for (const TestFile& f : files) {
        if (!ok) {
            break;
        }
        archive_entry* e = archive_entry_new();
        archive_entry_set_pathname(e, f.path.c_str());
        archive_entry_set_mtime(e, 1'800'000'000, 0);
        if (!f.link.empty()) {
            archive_entry_set_filetype(e, AE_IFLNK);
            archive_entry_set_symlink(e, f.link.c_str());
            archive_entry_set_perm(e, 0777);
        } else {
            archive_entry_set_filetype(e, AE_IFREG);
            archive_entry_set_perm(e, 0644);
            archive_entry_set_size(e, static_cast<la_int64_t>(f.data.size()));
        }
        ok = archive_write_header(a, e) == ARCHIVE_OK;
        if (ok && !f.data.empty()) {
            ok = archive_write_data(a, f.data.data(), f.data.size()) == static_cast<la_ssize_t>(f.data.size());
        }
        archive_entry_free(e);
    }
    ok = archive_write_close(a) == ARCHIVE_OK && ok;
    archive_write_free(a);
    return ok;
}

/// The files of the test archives.
std::vector<TestFile> test_files() {
    return {{"docs/a.txt", bytes_of("alpha"), {}},
            {"big.bin", random_bytes(300'000, 5), {}},
            {"docs/sub/c.txt", bytes_of("charlie"), {}},
            {"link", {}, "docs/a.txt"}};
}

/// Writes archives of each format with libarchive, then lists them and reads each file, forward and back.
TEST(Archive, OpensTheFormatsOfLibarchive) {
    Folder folder("dc_archive_libarchive");
    struct Case {
        const char* name;
        const char* format;
        const char* filter;
        ArchiveFormat expect;
        bool links;
    };
    const std::array<Case, 6> cases{{{"t.zip", "zip", "", ArchiveFormat::zip, false},
                                     {"t.7z", "7zip", "", ArchiveFormat::seven_zip, false},
                                     {"t.tar.gz", "pax", "gzip", ArchiveFormat::tar, true},
                                     {"t.tar.xz", "gnutar", "xz", ArchiveFormat::tar, true},
                                     {"t.cpio.bz2", "newc", "bzip2", ArchiveFormat::cpio, true},
                                     {"t.xar", "xar", "", ArchiveFormat::xar, true}}};
    const std::vector<TestFile> files = test_files();
    for (const Case& c : cases) {
        SCOPED_TRACE(c.name);
        const auto file = folder / c.name;
        std::vector<TestFile> put = files;
        if (!c.links) {
            put.pop_back();
        }
        if (!write_archive(file, c.format, c.filter, put)) {
            continue;  // This libarchive cannot write the format (for example XAR with no libxml2).
        }
        EXPECT_TRUE(looks_like_archive(file));
        auto opened = open_archive(file);
        ASSERT_TRUE(opened) << opened.error().message;
        Archive& a = *opened.value();
        EXPECT_EQ(a.info().format, c.expect);
        if (std::string_view(c.filter).size() > 0) {
            ASSERT_EQ(a.info().filters.size(), 1U);
            EXPECT_EQ(a.info().filters[0], c.filter);
        }
        auto docs = a.find("/docs");
        ASSERT_TRUE(docs);
        EXPECT_TRUE(a.entries()[docs.value()].folder);
        auto sub = a.find("docs/sub");
        ASSERT_TRUE(sub);
        EXPECT_TRUE(a.entries()[sub.value()].folder);
        EXPECT_EQ(a.info().files, put.size());
        for (const TestFile& f : put) {
            auto index = a.find(f.path);
            ASSERT_TRUE(index) << f.path;
            const ArchiveEntry& e = a.entries()[index.value()];
            EXPECT_EQ(e.link, f.link);
            if (f.link.empty()) {
                EXPECT_EQ(e.size, f.data.size());
                EXPECT_EQ(e.modified.year, 2027);
                EXPECT_EQ(read_all(a, index.value(), ArchiveFork::data, 50'000), f.data);
            }
        }
        // A read before the last read starts again; a read after it goes on.
        const usize big = a.find("big.bin").value();
        std::array<u8, 100> part{};
        ASSERT_TRUE(a.read(big, 250'000, part));
        EXPECT_EQ(std::memcmp(part.data(), files[1].data.data() + 250'000, part.size()), 0);
        ASSERT_TRUE(a.read(big, 10, part));
        EXPECT_EQ(std::memcmp(part.data(), files[1].data.data() + 10, part.size()), 0);
        ASSERT_TRUE(a.read(a.find("docs/a.txt").value(), 0, part));
        auto tail = a.read(big, 299'950, part);
        ASSERT_TRUE(tail);
        EXPECT_EQ(tail.value(), 50U);
    }
}

/// Opens a gzip file with no archive in it as one file.
TEST(Archive, OpensACompressedFile) {
    Folder folder("dc_archive_compressed");
    const std::vector<u8> data = random_bytes(100'000, 6);
    const auto file = folder / "notes.txt.gz";
    ASSERT_TRUE(write_archive(file, "raw", "gzip", {{"data", data, {}}}));
    auto opened = open_archive(file);
    ASSERT_TRUE(opened) << opened.error().message;
    Archive& a = *opened.value();
    EXPECT_EQ(a.info().format, ArchiveFormat::compressed);
    ASSERT_EQ(a.entries().size(), 1U);
    EXPECT_EQ(a.entries()[0].path, "notes.txt");
    EXPECT_EQ(a.entries()[0].size, data.size());
    EXPECT_EQ(read_all(a, 0, ArchiveFork::data), data);
}

/// Reads an AES ZIP file with no password, a wrong password and the right password.
TEST(Archive, ReadsAnEncryptedZip) {
    Folder folder("dc_archive_encrypted");
    const auto file = folder / "secret.zip";
    const std::vector<u8> data = bytes_of("the secret text");
    if (!write_archive(file, "zip", "", {{"secret.txt", data, {}}}, "pass word")) {
        GTEST_SKIP() << "This libarchive cannot write encrypted ZIP files";
    }
    auto locked = open_archive(file);
    ASSERT_TRUE(locked) << locked.error().message;
    EXPECT_TRUE(locked.value()->info().encrypted);
    EXPECT_TRUE(locked.value()->entries()[0].encrypted);
    std::array<u8, 64> out{};
    auto no_password = locked.value()->read(0, 0, out);
    ASSERT_FALSE(no_password);
    EXPECT_EQ(no_password.error().code, ErrorCode::invalid_argument);

    ArchiveOptions wrong;
    wrong.password = "wrong";
    auto bad = open_archive(file, wrong);
    ASSERT_TRUE(bad);
    auto wrong_read = bad.value()->read(0, 0, out);
    ASSERT_FALSE(wrong_read);
    EXPECT_EQ(wrong_read.error().code, ErrorCode::invalid_argument);

    ArchiveOptions right;
    right.password = "pass word";
    auto good = open_archive(file, right);
    ASSERT_TRUE(good);
    EXPECT_EQ(read_all(*good.value(), 0, ArchiveFork::data), data);
}

#endif

/// Writes a little-endian value of n bytes.
void put_le_n(std::vector<u8>& b, usize at, u64 v, usize n) {
    for (usize i = 0; i < n; ++i) {
        b[at + i] = static_cast<u8>(v >> (8 * i));
    }
}

/// Writes a directory entry of a compound file at a byte offset.
void put_cfb_entry(std::vector<u8>& b, usize at, const std::u16string& name, u8 type, u32 left, u32 right, u32 child,
                   u32 start, u64 size) {
    for (usize i = 0; i < name.size(); ++i) {
        put_le_n(b, at + 2 * i, name[i], 2);
    }
    put_le_n(b, at + 64, 2 * (name.size() + 1), 2);
    b[at + 66] = type;
    b[at + 67] = 1;
    put_le_n(b, at + 68, left, 4);
    put_le_n(b, at + 72, right, 4);
    put_le_n(b, at + 76, child, 4);
    put_le_n(b, at + 108, 133800000000000000ULL, 8);  // 2024-12-30, as a FILETIME.
    put_le_n(b, at + 116, start, 4);
    put_le_n(b, at + 120, size, 8);
}

/// The streams of the test compound file.
struct CfbStreams {
    std::vector<u8> mini_data = random_bytes(100, 31);  ///< "Docs/[5]small", in the mini stream.
    std::vector<u8> table = random_bytes(50, 32);       ///< "!Ab5", an MSI name, in the mini stream.
    std::vector<u8> big = random_bytes(10000, 33);      ///< "big.bin", in 20 sectors that are not all in order.
};

/// Makes a version 3 compound file ([MS-CFB]): sector 0 is the FAT, 1 and 2 the directory, 3 the mini FAT, 4 the
/// mini stream and 5 to 24 the big stream, in the order 5 to 14, 20 to 24, then 15 to 19.
std::vector<u8> make_cfb(const CfbStreams& s) {
    constexpr u32 kEnd = 0xFFFFFFFE;
    constexpr u32 kNone = 0xFFFFFFFF;
    std::vector<u8> b(512 * 26, 0);
    const std::array<u8, 8> sig{0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1};
    std::copy(sig.begin(), sig.end(), b.begin());
    put_le_n(b, 24, 0x3E, 2);
    put_le_n(b, 26, 3, 2);
    put_le_n(b, 28, 0xFFFE, 2);
    put_le_n(b, 30, 9, 2);
    put_le_n(b, 32, 6, 2);
    put_le_n(b, 44, 1, 4);
    put_le_n(b, 48, 1, 4);
    put_le_n(b, 56, 4096, 4);
    put_le_n(b, 60, 3, 4);
    put_le_n(b, 64, 1, 4);
    put_le_n(b, 68, kEnd, 4);
    for (usize i = 0; i < 109; ++i) {
        put_le_n(b, 76 + 4 * i, i == 0 ? 0 : kNone, 4);
    }
    /// Gives the byte offset of a sector.
    const auto sector = [](usize n) { return (n + 1) * 512; };
    std::vector<u32> fat(128, kNone);
    fat[0] = 0xFFFFFFFD;
    fat[1] = 2;
    fat[2] = kEnd;
    fat[3] = kEnd;
    fat[4] = kEnd;
    std::vector<u32> chain;
    for (u32 i = 5; i < 15; ++i) {
        chain.push_back(i);
    }
    for (u32 i = 20; i < 25; ++i) {
        chain.push_back(i);
    }
    for (u32 i = 15; i < 20; ++i) {
        chain.push_back(i);
    }
    for (usize i = 0; i < chain.size(); ++i) {
        fat[chain[i]] = i + 1 < chain.size() ? chain[i + 1] : kEnd;
        const usize from = i * 512;
        const usize n = std::min<usize>(512, s.big.size() - from);
        std::copy_n(s.big.begin() + static_cast<std::ptrdiff_t>(from), n,
                    b.begin() + static_cast<std::ptrdiff_t>(sector(chain[i])));
    }
    for (usize i = 0; i < fat.size(); ++i) {
        put_le_n(b, sector(0) + 4 * i, fat[i], 4);
    }
    put_cfb_entry(b, sector(1), u"Root Entry", 5, kNone, kNone, 1, 4, 192);
    put_cfb_entry(b, sector(1) + 128, u"Docs", 1, kNone, 3, 2, 0, 0);
    put_cfb_entry(b, sector(1) + 256, u"\x0005small", 2, kNone, kNone, kNone, 0, s.mini_data.size());
    put_cfb_entry(b, sector(1) + 384, u"big.bin", 2, kNone, 4, kNone, 5, s.big.size());
    put_cfb_entry(b, sector(2), std::u16string{0x4840, 0x414A, 0x4805}, 2, kNone, kNone, kNone, 2, s.table.size());
    const std::array<u32, 3> mini_fat{1, kEnd, kEnd};
    for (usize i = 0; i < 128; ++i) {
        put_le_n(b, sector(3) + 4 * i, i < mini_fat.size() ? mini_fat[i] : kNone, 4);
    }
    std::copy(s.mini_data.begin(), s.mini_data.end(), b.begin() + static_cast<std::ptrdiff_t>(sector(4)));
    std::copy(s.table.begin(), s.table.end(), b.begin() + static_cast<std::ptrdiff_t>(sector(4) + 128));
    return b;
}

/// Opens a compound file with a storage, mini streams, a fragmented stream and an MSI name, and refuses damage.
TEST(Archive, OpensACompoundFile) {
    Folder dir("dc_archive_cfb");
    const CfbStreams s;
    const auto bytes = make_cfb(s);
    write_file(dir / "test.msi", bytes);
    EXPECT_TRUE(looks_like_archive(dir / "test.msi"));
    auto opened = open_archive(dir / "test.msi");
    ASSERT_TRUE(opened) << opened.error().message;
    Archive& a = *opened.value();
    EXPECT_EQ(a.info().format, ArchiveFormat::msi);
    EXPECT_STREQ(to_string(a.info().format), "Windows Installer");
    EXPECT_EQ(a.info().files, 3U);
    EXPECT_EQ(a.info().bytes, 10150U);
    auto docs = a.find("Docs");
    ASSERT_TRUE(docs);
    EXPECT_TRUE(a.entries()[docs.value()].folder);
    auto tiny = a.find("Docs/[5]small");
    ASSERT_TRUE(tiny);
    EXPECT_EQ(a.entries()[tiny.value()].modified.year, 2024);
    EXPECT_EQ(read_all(a, tiny.value(), ArchiveFork::data, 7), s.mini_data);
    auto table = a.find("!Ab5");
    ASSERT_TRUE(table);
    EXPECT_EQ(read_all(a, table.value(), ArchiveFork::data), s.table);
    auto big = a.find("big.bin");
    ASSERT_TRUE(big);
    EXPECT_EQ(read_all(a, big.value(), ArchiveFork::data, 1000), s.big);
    EXPECT_EQ(read_all(a, big.value(), ArchiveFork::data, 65536), s.big);
    std::vector<u8> part(300);
    auto n = a.read(big.value(), 9900, part);
    ASSERT_TRUE(n);
    EXPECT_EQ(n.value(), 100U);
    EXPECT_TRUE(std::equal(part.begin(), part.begin() + 100, s.big.end() - 100));

    // A loop in the chain of the big stream.
    auto looped = bytes;
    put_le_n(looped, 512 + 4 * 14, 5, 4);
    write_file(dir / "loop.msi", looped);
    auto l = open_archive(dir / "loop.msi");
    ASSERT_TRUE(l) << l.error().message;
    auto lb = l.value()->find("big.bin");
    ASSERT_TRUE(lb);
    std::vector<u8> all(10000);
    auto r = l.value()->read(lb.value(), 0, all);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code, ErrorCode::parse);

    // A directory tree that points to itself, and a header with a wrong sector size.
    auto tree = bytes;
    put_le_n(tree, 1024 + 128 + 72, 1, 4);
    write_file(dir / "tree.msi", tree);
    EXPECT_FALSE(open_archive(dir / "tree.msi"));
    auto shift = bytes;
    put_le_n(shift, 30, 10, 2);
    write_file(dir / "shift.msi", shift);
    EXPECT_FALSE(open_archive(dir / "shift.msi"));

    // Each byte of the header changed in turn gives a result, not a crash.
    for (usize i = 0; i < 512; i += 3) {
        auto damaged = bytes;
        damaged[i] ^= 0x5A;
        write_file(dir / "damaged.msi", damaged);
        auto d = open_archive(dir / "damaged.msi");
        if (d) {
            for (usize k = 0; k < d.value()->entries().size(); ++k) {
                if (!d.value()->entries()[k].folder) {
                    std::vector<u8> buffer(4096);
                    (void)d.value()->read(k, 0, buffer);
                }
            }
        }
    }
}

/// Gives text with repeats, for the compressors.
std::vector<u8> sit_text(usize size, u32 seed) {
    static constexpr std::array<std::string_view, 8> kWords{"disc ",      "track ",  "sector ", "StuffIt ",
                                                            "Macintosh ", "folder ", "fork ",   "\r"};
    std::mt19937 rng(seed);
    std::vector<u8> out;
    while (out.size() < size) {
        if (rng() % 5 == 0) {
            out.push_back(static_cast<u8>(rng()));
            continue;
        }
        const auto w = kWords[rng() % kWords.size()];
        out.insert(out.end(), w.begin(), w.end());
    }
    out.resize(size);
    return out;
}

/// Opens an archive file and gives it, or fails the test.
std::unique_ptr<Archive> open_or_fail(const std::filesystem::path& file) {
    auto opened = open_archive(file);
    EXPECT_TRUE(opened) << (opened ? "" : opened.error().message);
    return opened ? std::move(opened.value()) : nullptr;
}

/// Gives the old-format test archive: a folder with a file of methods 1 and 3, and a file of methods 13 and 0.
std::vector<test::SitItem> classic_items() {
    std::vector<test::SitItem> items(4);
    items[0].name = "Docs";
    items[0].kind = 1;
    items[1].name = "Read Me";
    items[1].data.method = 1;
    items[1].data.plain = bytes_of(std::string(300, 'x') + "a\x90" + std::string(2, '\x90') + std::string(9, 'y'));
    items[1].data.packed = test::sit_rle90(items[1].data.plain);
    items[1].resource.method = 3;
    items[1].resource.plain = bytes_of("abacabbbcaaacb");
    items[1].resource.packed = test::sit_huffman_abc(items[1].resource.plain, 'a', 'b', 'c');
    items[2].kind = 2;
    items[3].name = "Big/File";
    items[3].type = "APPL";
    items[3].creator = "DcDc";
    items[3].data.method = 13;
    items[3].data.plain = sit_text(200000, 7);
    items[3].data.packed = test::sit_method13(items[3].data.plain);
    items[3].resource.plain = random_bytes(777, 3);
    return items;
}

/// Opens StuffIt archives of the old format, alone, in a MacBinary file and in a BinHex file, and reads each method.
TEST(Archive, OpensStuffIt) {
    Folder dir("dc_archive_stuffit");
    const auto items = classic_items();
    const auto sit = test::make_classic_sit(items);
    write_file(dir / "test.sit", sit);
    write_file(dir / "test.sit.bin", make_macbinary(1, "test.sit", sit, {}));
    write_file(dir / "test2.bin", make_macbinary(2, "test.sit", sit, {}));
    write_file(dir / "test.sit.hqx", bytes_of(make_binhex("test.sit", sit, {})));
    // An unpadded MacBinary file with other bytes in the unused part of the header, as on old FTP sites.
    auto loose = make_macbinary(1, "test.sit", sit, {});
    loose.resize(128 + sit.size());
    loose[110] = 0x18;
    write_file(dir / "loose.sit", loose);
    for (const char* name : {"test.sit", "test.sit.bin", "test2.bin", "test.sit.hqx", "loose.sit"}) {
        SCOPED_TRACE(name);
        EXPECT_TRUE(looks_like_archive(dir / name));
        auto a = open_or_fail(dir / name);
        ASSERT_TRUE(a);
        EXPECT_EQ(a->info().format, ArchiveFormat::stuffit);
        EXPECT_STREQ(to_string(a->info().format), "StuffIt");
        EXPECT_EQ(a->info().files, 2U);
        auto docs = a->find("Docs");
        ASSERT_TRUE(docs);
        EXPECT_TRUE(a->entries()[docs.value()].folder);
        auto readme = a->find("Docs/Read Me");
        ASSERT_TRUE(readme);
        EXPECT_EQ(read_all(*a, readme.value(), ArchiveFork::data, 7), items[1].data.plain);
        EXPECT_EQ(read_all(*a, readme.value(), ArchiveFork::resource), items[1].resource.plain);
        auto big = a->find("Big:File");
        ASSERT_TRUE(big);
        const ArchiveEntry& e = a->entries()[big.value()];
        EXPECT_EQ(e.mac_type, "APPL");
        EXPECT_EQ(e.mac_creator, "DcDc");
        EXPECT_EQ(e.size, 200000U);
        EXPECT_EQ(e.resource_size, 777U);
        EXPECT_EQ(read_all(*a, big.value(), ArchiveFork::data, 65536), items[3].data.plain);
        EXPECT_EQ(read_all(*a, big.value(), ArchiveFork::resource, 100), items[3].resource.plain);
        // Backward reads use the kept fork.
        std::vector<u8> part(1000);
        auto n = a->read(big.value(), 150000, part);
        ASSERT_TRUE(n);
        EXPECT_TRUE(std::equal(part.begin(), part.end(), items[3].data.plain.begin() + 150000));
    }
}

/// Reads each predefined code set of method 13.
TEST(Archive, ReadsEachStuffItCodeSet) {
    Folder dir("dc_archive_stuffit_sets");
    for (unsigned set = 1; set <= 5; ++set) {
        SCOPED_TRACE(set);
        std::vector<test::SitItem> items(1);
        items[0].name = "f";
        items[0].data.method = 13;
        items[0].data.plain = sit_text(30000, set);
        items[0].data.packed = test::sit_method13(items[0].data.plain, set, 4096);
        write_file(dir / "set.sit", test::make_classic_sit(items));
        auto a = open_or_fail(dir / "set.sit");
        ASSERT_TRUE(a);
        EXPECT_EQ(read_all(*a, 0, ArchiveFork::data), items[0].data.plain);
    }
}

/// Opens a StuffIt 5 archive with a folder, a UTF-8 name and forks of methods 0 and 13.
TEST(Archive, OpensStuffIt5) {
    Folder dir("dc_archive_stuffit5");
    std::vector<test::Sit5Item> items(3);
    items[0].item.name = "Folder";
    items[0].item.kind = 1;
    items[1].parent = 0;
    items[1].item.name = "Caf\xC3\xA9";
    items[1].item.data.plain = bytes_of("stored data");
    items[1].item.resource.method = 13;
    items[1].item.resource.plain = sit_text(5000, 11);
    items[1].item.resource.packed = test::sit_method13(items[1].item.resource.plain);
    items[2].item.name = "Top";
    items[2].item.data.method = 13;
    items[2].item.data.plain = sit_text(9000, 12);
    items[2].item.data.packed = test::sit_method13(items[2].item.data.plain);
    const auto bytes = test::make_sit5(items);
    write_file(dir / "test.sit", bytes);
    auto a = open_or_fail(dir / "test.sit");
    ASSERT_TRUE(a);
    EXPECT_EQ(a->info().format, ArchiveFormat::stuffit5);
    EXPECT_STREQ(to_string(a->info().format), "StuffIt 5");
    auto cafe = a->find("Folder/Caf\xC3\xA9");
    ASSERT_TRUE(cafe);
    EXPECT_EQ(read_all(*a, cafe.value(), ArchiveFork::data), items[1].item.data.plain);
    EXPECT_EQ(read_all(*a, cafe.value(), ArchiveFork::resource), items[1].item.resource.plain);
    auto top = a->find("Top");
    ASSERT_TRUE(top);
    EXPECT_EQ(read_all(*a, top.value(), ArchiveFork::data), items[2].item.data.plain);

    // A header with a wrong CRC-16 is refused.
    auto bad = bytes;
    bad[100 + 14] ^= 1;
    write_file(dir / "bad.sit", bad);
    EXPECT_FALSE(open_archive(dir / "bad.sit"));
}

/// Refuses damaged StuffIt archives with an error, and reads changed compressed data without a crash.
TEST(Archive, RefusesDamagedStuffIt) {
    Folder dir("dc_archive_stuffit_bad");
    auto items = classic_items();
    const auto sit = test::make_classic_sit(items);

    // A file header with a wrong CRC-16.
    auto header = sit;
    header[22 + 112 + 5] ^= 1;
    write_file(dir / "header.sit", header);
    EXPECT_FALSE(open_archive(dir / "header.sit"));

    // A changed byte of the compressed data: the CRC-16 of the fork is wrong, or the decoder stops.
    auto data = sit;
    data[data.size() - 5000] ^= 0x10;
    write_file(dir / "data.sit", data);
    auto a = open_or_fail(dir / "data.sit");
    ASSERT_TRUE(a);
    std::vector<u8> all(200000);
    auto r = a->read(a->find("Big:File").value(), 0, all);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code, ErrorCode::parse);

    // Encrypted forks and methods with no write-up give unsupported.
    items[3].data.method = 13 | 0x10;
    items[1].data.method = 5;
    write_file(dir / "other.sit", test::make_classic_sit(items));
    auto o = open_or_fail(dir / "other.sit");
    ASSERT_TRUE(o);
    EXPECT_TRUE(o->info().encrypted);
    for (const char* name : {"Big:File", "Docs/Read Me"}) {
        auto x = o->read(o->find(name).value(), 0, all);
        ASSERT_FALSE(x);
        EXPECT_EQ(x.error().code, ErrorCode::unsupported);
    }

    // Random compressed data for each method gives a result, not a crash.
    for (const u8 method : {u8{1}, u8{2}, u8{3}, u8{13}, u8{15}}) {
        for (u32 seed = 0; seed < 40; ++seed) {
            std::vector<test::SitItem> r1(1);
            r1[0].name = "r";
            r1[0].data.method = method;
            r1[0].data.plain = std::vector<u8>(5000, 0);
            std::mt19937 rng(seed);
            r1[0].data.packed.resize(64 + seed * 37);
            for (u8& b : r1[0].data.packed) {
                b = static_cast<u8>(rng());
            }
            if (method == 15) {
                r1[0].data.packed[0] = 'A';
                r1[0].data.packed[1] = 's';
            }
            if (method == 13) {
                r1[0].data.packed[0] = static_cast<u8>((seed % 6) << 4 | (seed & 0x0F));
            }
            write_file(dir / "random.sit", test::make_classic_sit(r1));
            auto x = open_archive(dir / "random.sit");
            ASSERT_TRUE(x);
            std::vector<u8> buffer(5000);
            (void)x.value()->read(0, 0, buffer);
        }
    }

    // Each changed byte of the method 13 data gives a result, not a crash.
    std::vector<test::SitItem> small13(1);
    small13[0].name = "s";
    small13[0].data.method = 13;
    small13[0].data.plain = sit_text(3000, 5);
    small13[0].data.packed = test::sit_method13(small13[0].data.plain);
    const auto base = test::make_classic_sit(small13);
    for (usize i = 22 + 112; i < base.size(); i += 7) {
        auto damaged = base;
        damaged[i] ^= 0xA5;
        write_file(dir / "damaged.sit", damaged);
        auto x = open_archive(dir / "damaged.sit");
        ASSERT_TRUE(x);
        std::vector<u8> buffer(3000);
        (void)x.value()->read(0, 0, buffer);
    }
}

/// Gives the items of the SquashFS test image: folders, files of many blocks with and without a tail end, a sparse
/// file, a symbolic link and a folder of 600 files (more than one folder header and metadata block).
std::vector<test::SquashItem> squash_items() {
    std::vector<test::SquashItem> items;
    items.push_back({"Docs", 1, {}});
    items.push_back({"Docs/report.txt", 0, sit_text(10000, 1)});
    items.push_back({"Docs/exact.bin", 0, random_bytes(8192, 2)});
    items.push_back({"Docs/no tail.bin", 0, sit_text(9000, 3), 1700000000, false});
    std::vector<u8> sparse(20000, 0);
    sparse[0] = 1;
    sparse[19999] = 2;
    items.push_back({"sparse.img", 0, sparse});
    items.push_back({"empty", 0, {}});
    items.push_back({"link", 2, bytes_of("Docs/report.txt")});
    items.push_back({"many", 1, {}});
    for (int i = 0; i < 600; ++i) {
        items.push_back({"many/file " + std::to_string(1000 + i), 0, random_bytes(static_cast<usize>(i % 50), 4)});
    }
    return items;
}

/// Opens a SquashFS image: folders, data blocks, fragments, a sparse file, a symbolic link and a large folder.
TEST(Archive, OpensSquashFs) {
    Folder dir("dc_archive_squashfs");
    const auto items = squash_items();
    write_file(dir / "test.sqfs", test::make_squashfs(items));
    EXPECT_TRUE(looks_like_archive(dir / "test.sqfs"));
    auto a = open_or_fail(dir / "test.sqfs");
    ASSERT_TRUE(a);
    EXPECT_EQ(a->info().format, ArchiveFormat::squashfs);
    EXPECT_STREQ(to_string(a->info().format), "SquashFS");
    ASSERT_EQ(a->info().filters.size(), 1U);
    EXPECT_EQ(a->info().filters[0], "LZ4");
    EXPECT_EQ(a->info().files, 606U);
    for (const auto& item : items) {
        SCOPED_TRACE(item.path);
        auto i = a->find(item.path);
        ASSERT_TRUE(i);
        const ArchiveEntry& e = a->entries()[i.value()];
        EXPECT_EQ(e.folder, item.kind == 1);
        EXPECT_EQ(e.modified.year, 2023);
        if (item.kind == 0) {
            EXPECT_EQ(e.size, item.data.size());
            EXPECT_EQ(e.mode, 0100644U);
            EXPECT_EQ(read_all(*a, i.value(), ArchiveFork::data, 1000), item.data);
        } else if (item.kind == 2) {
            EXPECT_EQ(e.link, "Docs/report.txt");
            EXPECT_EQ(e.mode, 0120644U);
        }
    }
    // A read across the end of a block and into the tail end.
    auto report = a->find("Docs/report.txt");
    std::vector<u8> part(5000);
    auto n = a->read(report.value(), 7000, part);
    ASSERT_TRUE(n);
    EXPECT_EQ(n.value(), 3000U);
    EXPECT_TRUE(std::equal(part.begin(), part.begin() + 3000, items[1].data.begin() + 7000));
}

/// Refuses damaged SquashFS images, and reads images with changed bytes without a crash.
TEST(Archive, RefusesDamagedSquashFs) {
    Folder dir("dc_archive_squashfs_bad");
    const auto image = test::make_squashfs(squash_items());
    // A wrong block size, a wrong version, and an unknown compressor.
    for (const auto& [at, value] : std::vector<std::pair<usize, u8>>{{22, 13}, {28, 3}, {20, 9}}) {
        auto bad = image;
        bad[at] = value;
        write_file(dir / "bad.sqfs", bad);
        EXPECT_FALSE(open_archive(dir / "bad.sqfs"));
    }
    // Changed bytes in the superblock and in the tables.
    const usize tables = static_cast<usize>(image[64] | image[65] << 8 | image[66] << 16);
    for (usize i = 0; i < image.size(); i += i < 96 ? 1 : (i < tables ? 997 : 61)) {
        auto damaged = image;
        damaged[i] ^= 0x5A;
        write_file(dir / "damaged.sqfs", damaged);
        auto d = open_archive(dir / "damaged.sqfs");
        if (d) {
            std::vector<u8> buffer(20000);
            for (usize k = 0; k < d.value()->entries().size(); k += 37) {
                if (!d.value()->entries()[k].folder) {
                    (void)d.value()->read(k, 0, buffer);
                }
            }
        }
    }
}

/// Gives bytes with x86 call instructions (E8 and a displacement) among text, for the E8 translation.
std::vector<u8> call_bytes(usize size) {
    std::vector<u8> out = sit_text(size, 9);
    for (usize i = 100; i + 5 < size; i += 333) {
        out[i] = 0xE8;
        const u32 d = static_cast<u32>(i * 7 % 50000) - 20000U;
        for (usize k = 0; k < 4; ++k) {
            out[i + 1 + k] = static_cast<u8>(d >> (8 * k));
        }
    }
    return out;
}

/// Gives the items of the CHM test file: uncompressed and compressed files, files of many frames and reset
/// intervals, an empty file, a folder and 300 small files (more than one directory chunk).
std::vector<test::ChmItem> chm_items() {
    std::vector<test::ChmItem> items;
    items.push_back({"index.html", bytes_of("<html><body>Start</body></html>\n")});
    items.push_back({"#SYSTEM", random_bytes(300, 1), false});
    items.push_back({"pages", {}, true, true});
    items.push_back({"pages/text.html", sit_text(200000, 2)});
    items.push_back({"pages/random.bin", random_bytes(70000, 3)});
    items.push_back({"pages/plain.txt", sit_text(5000, 4), false});
    items.push_back({"empty.txt", {}});
    items.push_back({"pages/more text.html", sit_text(150001, 5)});
    for (int i = 0; i < 300; ++i) {
        items.push_back({"many/page " + std::to_string(1000 + i) + ".html", sit_text(static_cast<usize>(i * 7), 6)});
    }
    return items;
}

/// Checks that each item of a CHM file reads back with its data, in parts of a size.
void expect_chm_items(Archive& a, const std::vector<test::ChmItem>& items, usize part) {
    for (const auto& item : items) {
        SCOPED_TRACE(item.path);
        auto i = a.find(item.path);
        ASSERT_TRUE(i);
        const ArchiveEntry& e = a.entries()[i.value()];
        EXPECT_EQ(e.folder, item.folder);
        if (!item.folder) {
            EXPECT_EQ(e.size, item.data.size());
            EXPECT_EQ(read_all(a, i.value(), ArchiveFork::data, part), item.data);
        }
    }
}

/// Opens a CHM file: the directory chunks, the uncompressed section, and the LZX section with verbatim, aligned offset
/// and uncompressed blocks, repeated offsets and reset intervals.
TEST(Archive, OpensChm) {
    Folder dir("dc_archive_chm");
    const auto items = chm_items();
    write_file(dir / "test.chm", test::make_chm(items));
    EXPECT_TRUE(looks_like_archive(dir / "test.chm"));
    auto a = open_or_fail(dir / "test.chm");
    ASSERT_TRUE(a);
    EXPECT_EQ(a->info().format, ArchiveFormat::chm);
    EXPECT_STREQ(to_string(a->info().format), "CHM");
    ASSERT_EQ(a->info().filters.size(), 1U);
    EXPECT_EQ(a->info().filters[0], "LZX");
    EXPECT_EQ(a->info().files, 307U);
    expect_chm_items(*a, items, 10000);
    // Reads from the end to the start start the decoder again at the reset points.
    auto text = a->find("pages/more text.html");
    ASSERT_TRUE(text);
    const auto& want = items[7].data;
    for (u64 at = want.size(); at > 0;) {
        const u64 from = at > 40000 ? at - 40000 : 0;
        std::vector<u8> part(static_cast<usize>(at - from));
        auto n = a->read(text.value(), from, part);
        ASSERT_TRUE(n);
        ASSERT_EQ(n.value(), part.size());
        EXPECT_TRUE(std::equal(part.begin(), part.end(), want.begin() + static_cast<std::ptrdiff_t>(from)));
        at = from;
    }
}

/// Reads CHM files with each LZX window size, with long reset intervals, and with E8 translation.
TEST(Archive, OpensChmLzxSettings) {
    Folder dir("dc_archive_chm_lzx");
    std::vector<test::ChmItem> items;
    items.push_back({"code.exe", call_bytes(300000)});
    items.push_back({"data.bin", random_bytes(40000, 7)});
    items.push_back({"text.txt", sit_text(100000, 8)});
    for (const test::ChmSettings settings :
         {test::ChmSettings{15, 1, 0}, test::ChmSettings{16, 4, 0}, test::ChmSettings{17, 3, 12000000},
          test::ChmSettings{21, 64, 0}, test::ChmSettings{18, 2, 0x7FFF0000}}) {
        SCOPED_TRACE(settings.window_bits);
        write_file(dir / "test.chm", test::make_chm(items, settings));
        auto a = open_or_fail(dir / "test.chm");
        ASSERT_TRUE(a);
        expect_chm_items(*a, items, 33333);
    }
}

/// Refuses damaged CHM files, and reads files with changed bytes without a crash.
TEST(Archive, RefusesDamagedChm) {
    Folder dir("dc_archive_chm_bad");
    std::vector<test::ChmItem> items;
    items.push_back({"a.html", sit_text(90000, 1)});
    items.push_back({"b.bin", random_bytes(40000, 2)});
    items.push_back({"c.txt", sit_text(3000, 3), false});
    const auto file = test::make_chm(items);
    // A wrong version, and a directory outside the file.
    for (const auto& [at, value] : std::vector<std::pair<usize, u8>>{{4, 4}, {0x4F, 0x40}}) {
        auto bad = file;
        bad[at] = value;
        write_file(dir / "bad.chm", bad);
        EXPECT_FALSE(open_archive(dir / "bad.chm"));
    }
    for (usize i = 0; i < file.size(); i += i < 0x200 ? 3 : 331) {
        auto damaged = file;
        damaged[i] ^= 0x5A;
        write_file(dir / "damaged.chm", damaged);
        auto d = open_archive(dir / "damaged.chm");
        if (d) {
            std::vector<u8> buffer(100000);
            for (usize k = 0; k < d.value()->entries().size(); ++k) {
                if (!d.value()->entries()[k].folder) {
                    (void)d.value()->read(k, 0, buffer);
                    (void)d.value()->read(k, 50000, buffer);
                }
            }
        }
    }
}

/// Gives the items of the ARJ test archive: stored files, method 1 and method 4 files, a DOS name with "\" and a code
/// page 437 byte, a folder and an empty file.
std::vector<test::ArjItem> arj_items() {
    std::vector<test::ArjItem> items;
    items.push_back({"readme.txt", bytes_of("ARJ test archive\n"), 0});
    items.push_back({"docs/text.txt", sit_text(200000, 1), 1});
    items.push_back({"docs/fast.txt", sit_text(70000, 2), 4});
    items.push_back({"random.bin", random_bytes(30000, 3), 1});
    items.push_back({"random4.bin", random_bytes(20000, 4), 4});
    items.push_back({"docs", {}, 0, 3});
    items.push_back({"empty", {}, 1});
    std::vector<u8> runs(100000, 'x');
    for (usize i = 0; i < runs.size(); i += 777) {
        runs[i] = static_cast<u8>(i);
    }
    items.push_back({"runs.bin", runs, 1});
    test::ArjItem dos{"DOS\\M\x81LLER.TXT", sit_text(5000, 5), 1, 0, 0};
    dos.stamp = (u32{(2001 - 1980) << 9 | 9 << 5 | 18} << 16) | (12U << 11) | (30U << 5) | 5U;
    items.push_back(dos);
    return items;
}

/// Opens an ARJ archive: stored files, methods 1 and 4, a folder, MS-DOS and UNIX names and dates.
TEST(Archive, OpensArj) {
    Folder dir("dc_archive_arj");
    const auto items = arj_items();
    write_file(dir / "test.arj", test::make_arj(items));
    EXPECT_TRUE(looks_like_archive(dir / "test.arj"));
    auto a = open_or_fail(dir / "test.arj");
    ASSERT_TRUE(a);
    EXPECT_EQ(a->info().format, ArchiveFormat::arj);
    EXPECT_STREQ(to_string(a->info().format), "ARJ");
    EXPECT_EQ(a->info().files, 8U);
    for (const auto& item : items) {
        const std::string path = item.host == 0 ? "DOS/M\xC3\xBCLLER.TXT" : item.name;
        SCOPED_TRACE(path);
        auto i = a->find(path);
        ASSERT_TRUE(i);
        const ArchiveEntry& e = a->entries()[i.value()];
        EXPECT_EQ(e.folder, item.type == 3);
        if (item.type != 3) {
            EXPECT_EQ(e.size, item.data.size());
            EXPECT_EQ(read_all(*a, i.value(), ArchiveFork::data, 7000), item.data);
        }
        if (item.host == 0) {
            EXPECT_EQ(e.modified.year, 2001);
            EXPECT_EQ(e.modified.month, 9);
            EXPECT_EQ(e.modified.day, 18);
            EXPECT_EQ(e.modified.hour, 12);
            EXPECT_EQ(e.modified.second, 10);
            EXPECT_EQ(e.mode, 0U);
        } else {
            EXPECT_EQ(e.modified.year, 2023);
            EXPECT_EQ(e.mode, item.type == 3 ? 040755U : 0100644U);
        }
    }
}

/// Opens a self-extracting ARJ archive, and refuses to read an encrypted file.
TEST(Archive, OpensArjSfxAndRefusesGarbled) {
    Folder dir("dc_archive_arj_sfx");
    std::vector<test::ArjItem> items = arj_items();
    items[1].flags = 0x11;
    std::vector<u8> sfx(5000, 0x90);
    sfx[0] = 'M';
    sfx[1] = 'Z';
    const std::string id = "aRJsfX";
    std::copy(id.begin(), id.end(), sfx.begin() + 40);
    sfx[1234] = 0x60;  // A false header id before the archive.
    sfx[1235] = 0xEA;
    const auto archive = test::make_arj(items);
    sfx.insert(sfx.end(), archive.begin(), archive.end());
    write_file(dir / "setup.exe", sfx);
    EXPECT_TRUE(looks_like_archive(dir / "setup.exe"));
    auto a = open_or_fail(dir / "setup.exe");
    ASSERT_TRUE(a);
    EXPECT_EQ(a->info().format, ArchiveFormat::arj);
    EXPECT_TRUE(a->info().encrypted);
    auto text = a->find("docs/text.txt");
    ASSERT_TRUE(text);
    EXPECT_TRUE(a->entries()[text.value()].encrypted);
    std::vector<u8> buffer(100);
    auto r = a->read(text.value(), 0, buffer);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code, ErrorCode::unsupported);
    auto fast = a->find("docs/fast.txt");
    ASSERT_TRUE(fast);
    EXPECT_EQ(read_all(*a, fast.value(), ArchiveFork::data), items[2].data);
}

/// Refuses damaged ARJ archives, and reads archives with changed bytes without a crash.
TEST(Archive, RefusesDamagedArj) {
    Folder dir("dc_archive_arj_bad");
    const auto archive = test::make_arj(arj_items());
    for (usize i = 0; i < archive.size(); i += i < 200 ? 2 : 997) {
        auto damaged = archive;
        damaged[i] ^= 0x5A;
        write_file(dir / "damaged.arj", damaged);
        auto d = open_archive(dir / "damaged.arj");
        if (d) {
            std::vector<u8> buffer(300000);
            for (usize k = 0; k < d.value()->entries().size(); ++k) {
                if (!d.value()->entries()[k].folder) {
                    (void)d.value()->read(k, 0, buffer);
                }
            }
        }
    }
    // A changed byte in the compressed data gives a damaged block or a wrong CRC.
    auto bad = archive;
    bad[bad.size() / 2] ^= 0x01;
    write_file(dir / "bad.arj", bad);
    auto b = open_or_fail(dir / "bad.arj");
    ASSERT_TRUE(b);
    auto text = b->find("docs/text.txt");
    ASSERT_TRUE(text);
    std::vector<u8> buffer(1000);
    EXPECT_FALSE(b->read(text.value(), 0, buffer));
}

}  // namespace
}  // namespace dc::fs
