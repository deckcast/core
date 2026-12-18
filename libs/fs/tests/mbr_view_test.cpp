// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/mbr_view.hpp>
#include <deckcast/fs/partition.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// Gives the value of an environment variable, or nothing when it is not set.
std::optional<std::string> env(const char* name) {
#if defined(_MSC_VER)
    char* buffer = nullptr;
    usize size = 0;
    if (_dupenv_s(&buffer, &size, name) != 0 || buffer == nullptr) {
        return std::nullopt;
    }
    std::string value(buffer);
    std::free(buffer);
    return value;
#else
    const char* value = std::getenv(name);  // NOLINT(concurrency-mt-unsafe): read by one test thread.
    return value == nullptr ? std::nullopt : std::optional<std::string>(value);
#endif
}

/// Makes an MBR with DeckCast boot code and one FAT32 partition that is active.
std::array<u8, 512> sample_mbr(std::span<const u8> code) {
    const MbrPartition part{0x0C, true, 2048, 204800};
    auto mbr = make_mbr(std::span<const MbrPartition>(&part, 1), code, 0x1234ABCD);
    EXPECT_TRUE(mbr.ok());
    return mbr.ok() ? mbr.value() : std::array<u8, 512>{};
}

/// Each row of the table has a SHA-256 of 64 lower case digits, compares at most 440 bytes and has masks in the
/// compared bytes. Names are not repeated.
TEST(MbrView, TableRowsAreValid) {
    const auto rows = known_boot_codes();
    ASSERT_GE(rows.size(), 20U);
    for (const auto& row : rows) {
        SCOPED_TRACE(std::string(row.name));
        EXPECT_FALSE(row.name.empty());
        EXPECT_GT(row.bytes, 0U);
        EXPECT_LE(row.bytes, kMbrCodeBytes);
        for (const auto digest : {row.sha256, row.full_sha256}) {
            if (digest.empty() && !row.sha256.empty()) {
                continue;  // Only the full_sha256 can be empty.
            }
            ASSERT_EQ(digest.size(), 64U);
            EXPECT_TRUE(std::all_of(digest.begin(), digest.end(),
                                    [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }));
        }
        for (const auto& m : row.masks) {
            EXPECT_LE(m.first, m.end);
            EXPECT_LE(m.end, row.bytes);
        }
        EXPECT_EQ(std::count_if(rows.begin(), rows.end(), [&](const KnownBootCode& r) { return r.name == row.name; }),
                  1);
    }
}

/// Zeros, the DeckCast boot code and the DeckCast no-boot code are known exactly.
TEST(MbrView, IdentifiesDeckCastCodeAndZeros) {
    const std::array<u8, kMbrCodeBytes> zeros{};
    const auto none = identify_boot_code(zeros);
    EXPECT_EQ(none.family, BootCodeFamily::none);
    EXPECT_EQ(none.name, "None");

    const auto bios = identify_boot_code(bios_mbr_code());
    EXPECT_EQ(bios.family, BootCodeFamily::deckcast);
    EXPECT_EQ(bios.match, BootCodeMatch::exact);
    EXPECT_EQ(bios.name, "DeckCast BIOS boot code");

    const auto no_boot = identify_boot_code(no_bios_boot_code());
    EXPECT_EQ(no_boot.family, BootCodeFamily::deckcast);
    EXPECT_EQ(no_boot.name, "DeckCast no-boot code (INT 18h)");

    std::array<u8, kMbrCodeBytes> changed{};
    std::copy(bios_mbr_code().begin(), bios_mbr_code().end(), changed.begin());
    changed[2] ^= 0xFFU;
    const auto other = identify_boot_code(changed);
    EXPECT_EQ(other.family, BootCodeFamily::unknown);
    EXPECT_EQ(other.match, BootCodeMatch::none);
}

/// Boot code that the table does not know gets its family from its messages.
TEST(MbrView, GuessesTheFamilyFromText) {
    std::array<u8, kMbrCodeBytes> code{};
    code[0] = 0xEB;
    const auto put = [&](usize at, const char* text) { std::memcpy(&code[at], text, std::strlen(text)); };
    put(0x180, "GRUB ");
    put(0x186, "Geom");
    put(0x18B, "Hard Disk");
    auto id = identify_boot_code(code);
    EXPECT_EQ(id.family, BootCodeFamily::grub);
    EXPECT_EQ(id.match, BootCodeMatch::text);

    code = {};
    code[0] = 0x33;
    put(0x163, "Invalid partition table");
    id = identify_boot_code(code);
    EXPECT_EQ(id.family, BootCodeFamily::windows);
    EXPECT_EQ(id.match, BootCodeMatch::text);

    const auto text = boot_code_text(code);
    ASSERT_EQ(text.size(), 1U);
    EXPECT_EQ(text[0].offset, 0x163U);
    EXPECT_EQ(text[0].text, "Invalid partition table");
}

/// The view decodes all fields of an MBR and writes them as text and JSON.
TEST(MbrView, DecodesTheFields) {
    auto sector = sample_mbr(bios_mbr_code());
    sector[444] = 0x5A;
    sector[445] = 0x5A;
    const auto v = view_mbr(sector);
    EXPECT_TRUE(v.facts.signature);
    EXPECT_EQ(v.facts.disk_signature, 0x1234ABCDU);
    EXPECT_EQ(v.facts.reserved, 0x5A5AU);
    EXPECT_EQ(v.facts.boot_code_name, "DeckCast BIOS boot code");
    EXPECT_EQ(v.slots[0].status, 0x80U);
    EXPECT_EQ(v.slots[0].type, 0x0CU);
    EXPECT_EQ(v.slots[0].first_lba, 2048U);
    EXPECT_EQ(v.slots[0].sectors, 204800U);
    EXPECT_TRUE(v.slots[0].chs_agrees);
    EXPECT_EQ(v.slots[1].type, 0U);
    EXPECT_EQ(v.slots[3].slot, 3U);

    const auto text = mbr_view_text(v);
    EXPECT_NE(text.find("Disk signature (bytes 440-443): 1234ABCD"), std::string::npos);
    EXPECT_NE(text.find("(copy-protected)"), std::string::npos);
    EXPECT_NE(text.find("Boot code: DeckCast BIOS boot code (exact, 440 bytes)"), std::string::npos);
    EXPECT_NE(text.find("0C"), std::string::npos);
    EXPECT_NE(text.find("01F0  "), std::string::npos);
    EXPECT_NE(text.find("55 AA |"), std::string::npos);

    const auto json = mbr_view_json(v);
    EXPECT_NE(json.find("\"disk_signature\":\"1234ABCD\""), std::string::npos);
    EXPECT_NE(json.find("\"family\":\"deckcast\""), std::string::npos);
    EXPECT_NE(json.find("\"first_lba\":2048"), std::string::npos);
    EXPECT_NE(json.find("\"type_name\":\"Empty\""), std::string::npos);
    EXPECT_EQ(std::count(json.begin(), json.end(), '{'), std::count(json.begin(), json.end(), '}'));
}

/// A dump has 16 bytes on each line, a gap after eight bytes, and the ASCII between bars.
TEST(MbrView, DumpsBytes) {
    std::vector<u8> bytes(20);
    for (usize i = 0; i < bytes.size(); ++i) {
        bytes[i] = static_cast<u8>('A' + i);
    }
    const auto dump = hex_dump(bytes, 0x100);
    EXPECT_EQ(dump.substr(0, 6), "0100  ");
    EXPECT_NE(dump.find("41 42 43 44 45 46 47 48  49 4A"), std::string::npos);
    EXPECT_NE(dump.find("|ABCDEFGHIJKLMNOP|\n0110  51 52 53 54"), std::string::npos);
    EXPECT_NE(dump.find("|QRST|\n"), std::string::npos);
}

/// read_mbr_view() reads the first sector of a disk image, and the forensic report names the boot code.
TEST(MbrView, ReadsADisk) {
    std::vector<u8> disk(1U << 20U);
    const auto sector = sample_mbr(no_bios_boot_code());
    std::copy(sector.begin(), sector.end(), disk.begin());
    MemorySource source(disk, 512);
    auto v = read_mbr_view(source);
    ASSERT_TRUE(v.ok());
    EXPECT_EQ(v.value().boot_code.name, "DeckCast no-boot code (INT 18h)");

    std::vector<u8> tiny(100);
    MemorySource small(tiny, 100);
    EXPECT_FALSE(read_mbr_view(small).ok());

    const auto facts = read_mbr_facts(sector, 0, true);
    EXPECT_EQ(facts.boot_code_name, "DeckCast no-boot code (INT 18h)");
    EXPECT_EQ(facts.entries.size(), 1U);
}

/// Checks real boot code from other systems. DC_MBR_SAMPLES names a file with one line for each sample: the path of
/// a file of boot code, a tab, the name that identify_boot_code() must give, a tab and the match. The samples are
/// not in the repository, because the boot code of other systems has other licenses. Without the variable, the test
/// is skipped.
TEST(MbrView, IdentifiesSamples) {
    const auto list = env("DC_MBR_SAMPLES");
    if (!list) {
        GTEST_SKIP() << "DC_MBR_SAMPLES is not set";
    }
    std::ifstream in(*list);
    ASSERT_TRUE(in.good());
    std::string line;
    usize count = 0;
    while (std::getline(in, line)) {
        std::istringstream fields(line);
        std::string path;
        std::string name;
        std::string match;
        std::getline(fields, path, '\t');
        std::getline(fields, name, '\t');
        std::getline(fields, match, '\t');
        SCOPED_TRACE(path);
        std::ifstream file(path, std::ios::binary);
        const std::vector<u8> code((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        const auto id = identify_boot_code(std::span<const u8>(code).first(std::min(code.size(), kMbrCodeBytes)));
        EXPECT_EQ(id.name, name);
        EXPECT_STREQ(to_string(id.match), match.c_str());
        ++count;
    }
    EXPECT_GT(count, 0U);
}

}  // namespace
}  // namespace dc::fs
