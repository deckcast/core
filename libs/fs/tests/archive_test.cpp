// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "archive_internal.hpp"

#include <deckcast/fs/archive.hpp>

#include <gtest/gtest.h>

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

}  // namespace
}  // namespace dc::fs
