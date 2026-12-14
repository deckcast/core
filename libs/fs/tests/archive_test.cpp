// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "archive_internal.hpp"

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
        put_be(h, 124, detail::crc16_xmodem(std::span<const u8>(h).first(124)), 2);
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
    push_be(s, detail::crc16_xmodem(s), 2);
    s.insert(s.end(), data.begin(), data.end());
    push_be(s, static_cast<u16>(detail::crc16_xmodem(data) ^ (break_crc ? 1 : 0)), 2);
    s.insert(s.end(), resource.begin(), resource.end());
    push_be(s, detail::crc16_xmodem(resource), 2);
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

}  // namespace
}  // namespace dc::fs
