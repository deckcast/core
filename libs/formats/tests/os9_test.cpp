// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/formats/os9_module.hpp>

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace dc::formats {
namespace {

/// moveq #0,d1 ; trap #0 ; dc.w F$Exit. The bytes were checked with a 68000 assembler.
const std::vector<u8> exit_code{0x72, 0x00, 0x4E, 0x40, 0x00, 0x06};

/// Gives the bytes as lower-case hex.
std::string hex(std::span<const u8> b) {
    static const char* digits = "0123456789abcdef";
    std::string s;
    for (const u8 v : b) {
        s.push_back(digits[v >> 4]);
        s.push_back(digits[v & 15]);
    }
    return s;
}

/// Checks the CRC against the check value of the CRC catalogue.
TEST(Os9Module, CrcMatchesTheCatalogueCheckValue) {
    const std::string text = "123456789";
    const std::vector<u8> bytes(text.begin(), text.end());
    EXPECT_EQ(os9_crc(bytes) ^ 0xFFFFFFU, 0x200FA5U);
}

/// Checks a program module against the bytes of the Python test vector.
TEST(Os9Module, ProgramMatchesTheTestVector) {
    Os9ProgramSpec spec;
    spec.name = "cdi_demo";
    spec.code = exit_code;
    auto m = make_os9_program(spec);
    ASSERT_TRUE(m.ok()) << m.error().message;
    // From dub/clean-room/cdi-vectors/os9_module.py.
    EXPECT_EQ(hex(m.value()),
              "4afc000100000068000000000000005a05550101800100010000000000000000000000000000000000000000000031"
              "64000000480000000000000000000004000000004e0000005672004e400006000000000000000000000000636469"
              "5f64656d6f000000f70dbf");
    EXPECT_EQ(os9_crc(m.value()), os9_crc_residue);

    auto info = read_os9_module(m.value());
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_EQ(info.value().name, "cdi_demo");
    EXPECT_EQ(info.value().type, Os9ModuleType::program);
    EXPECT_EQ(info.value().language, Os9Language::object);
    EXPECT_EQ(info.value().attributes, 0x80);
    EXPECT_EQ(info.value().entry, os9_program_header_size);
    EXPECT_EQ(info.value().stack_size, 1024U);
    EXPECT_EQ(info.value().size, 104U);
}

/// Checks that the reader finds a bad body, header, sync or size.
TEST(Os9Module, ReaderFindsDamage) {
    Os9ProgramSpec spec;
    spec.name = "cdi_demo";
    spec.code = exit_code;
    const auto good = make_os9_program(spec).value();

    auto body = good;
    body[0x49] ^= 1;
    EXPECT_FALSE(read_os9_module(body).ok());

    auto header = good;
    header[0x15] ^= 1;
    auto r = read_os9_module(header);
    ASSERT_FALSE(r.ok());
    EXPECT_NE(r.error().message.find("parity"), std::string::npos);

    auto sync = good;
    sync[0] = 0;
    EXPECT_FALSE(read_os9_module(sync).ok());

    EXPECT_FALSE(read_os9_module(std::span<const u8>(good).first(40)).ok());

    // seal repairs a changed module.
    ASSERT_TRUE(os9_seal_module(header).ok());
    EXPECT_TRUE(read_os9_module(header).ok());
}

/// Checks a data module round trip.
TEST(Os9Module, DataModule) {
    const std::vector<u8> payload{1, 2, 3, 4, 5};
    auto m = make_os9_data_module("scene_table", payload);
    ASSERT_TRUE(m.ok());
    auto info = read_os9_module(m.value());
    ASSERT_TRUE(info.ok());
    EXPECT_EQ(info.value().type, Os9ModuleType::data);
    EXPECT_EQ(info.value().name, "scene_table");
    EXPECT_EQ(m.value()[os9_common_header_size], 1);
    EXPECT_EQ(m.value().size() % 2, 0U);
}

/// Checks that bad names, code and entry offsets are refused.
TEST(Os9Module, RejectsBadValues) {
    Os9ProgramSpec spec;
    spec.name = "bad/name";
    spec.code = exit_code;
    EXPECT_FALSE(make_os9_program(spec).ok());
    spec.name = "ok";
    spec.code = {0x4E};
    EXPECT_FALSE(make_os9_program(spec).ok());
    spec.code = exit_code;
    spec.entry = 1;
    EXPECT_FALSE(make_os9_program(spec).ok());
    spec.entry = 6;
    EXPECT_FALSE(make_os9_program(spec).ok());
    EXPECT_FALSE(valid_os9_name(""));
    EXPECT_FALSE(valid_os9_name("has space"));
    EXPECT_FALSE(valid_os9_name(std::string(29, 'a')));
    EXPECT_TRUE(valid_os9_name("cdi_app"));
}

}  // namespace
}  // namespace dc::formats
