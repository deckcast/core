// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/formats/synth_sysex.hpp>

#include <gtest/gtest.h>

#include <algorithm>

#include <cmath>
#include <string>
#include <vector>

namespace dc::formats {
namespace {

/// Makes a Yamaha bulk dump of a format with the data and a good (or bad) checksum.
std::vector<u8> yamaha_dump(u8 format, const std::vector<u8>& data, bool good = true) {
    std::vector<u8> m{
        0xF0, 0x43, 0x00, format, static_cast<u8>(data.size() >> 7U), static_cast<u8>(data.size() & 0x7FU)};
    u32 sum = 0;
    for (const u8 b : data) {
        m.push_back(b);
        sum += b;
    }
    m.push_back(static_cast<u8>(((0x80U - (sum & 0x7FU)) & 0x7FU) ^ (good ? 0U : 1U)));
    m.push_back(0xF7);
    return m;
}

/// Writes a name of 10 characters at an offset.
void put_name(std::vector<u8>& data, usize at, const std::string& name) {
    for (usize i = 0; i < 10; ++i) {
        data[at + i] = static_cast<u8>(i < name.size() ? name[i] : ' ');
    }
}

/// Reads the voice names of DX7 and 4-operator bulk dumps, single and banks, and finds a bad checksum.
TEST(SynthSysex, ReadsYamahaVoices) {
    std::vector<u8> bank(4096, 0x11);
    for (usize n = 0; n < 32; ++n) {
        put_name(bank, n * 128 + 118, "VOICE " + std::to_string(n));
    }
    std::vector<u8> one(155, 0x05);
    put_name(one, 145, "E.PIANO 1");
    std::vector<u8> four(4096, 0x22);
    for (usize n = 0; n < 32; ++n) {
        put_name(four, n * 128 + 57, "TX " + std::to_string(n));
    }
    std::vector<u8> vced(93, 0x01);
    put_name(vced, 77, "LATELY BAS");
    std::vector<u8> file = yamaha_dump(0x09, bank);
    for (const auto& part : {yamaha_dump(0x00, one), yamaha_dump(0x04, four), yamaha_dump(0x03, vced, false),
                             yamaha_dump(0x7E, std::vector<u8>(20, 0x30))}) {
        file.insert(file.end(), part.begin(), part.end());
    }
    auto items = read_sysex_items(file);
    ASSERT_TRUE(items.ok()) << items.error().message;
    ASSERT_EQ(items.value().size(), 32U + 1 + 32 + 1 + 1);
    const auto& v = items.value();
    EXPECT_EQ(v[0].maker, "Yamaha");
    EXPECT_EQ(v[0].model, "DX7");
    EXPECT_EQ(v[0].kind, "voice");
    EXPECT_EQ(v[0].name, "VOICE 0");
    EXPECT_EQ(v[31].name, "VOICE 31");
    EXPECT_EQ(v[31].number, 31U);
    EXPECT_TRUE(v[31].checksum_ok);
    EXPECT_EQ(v[32].name, "E.PIANO 1");
    EXPECT_EQ(v[32].message, 1U);
    EXPECT_EQ(v[33].model, "DX21, DX27, DX100, TX81Z or DX11");
    EXPECT_EQ(v[33].name, "TX 0");
    EXPECT_EQ(v[64].name, "TX 31");
    EXPECT_EQ(v[65].name, "LATELY BAS");
    EXPECT_FALSE(v[65].checksum_ok);
    EXPECT_EQ(v[66].model, "format 7Eh");
    EXPECT_EQ(v[66].kind, "bulk dump");
}

/// Reads Roland data set messages (the GS reset of the GS standard), Korg and other makers.
TEST(SynthSysex, ReadsRolandKorgAndOthers) {
    const std::vector<u8> file{
        0xF0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x00, 0x7F, 0x00, 0x41, 0xF7,        // GS reset, checksum 41h.
        0xF0, 0x41, 0x10, 0x16, 0x12, 0x08, 0x00, 0x00, 0x41, 0x42, 0x00, 0xF7,  // A bad checksum.
        0xF0, 0x42, 0x30, 0x19, 0x4C, 0x01, 0x02, 0xF7,                          // Korg.
        0xF0, 0x47, 0x00, 0xF7,                                                  // Akai.
        0xF0, 0x00, 0x20, 0x29, 0x01, 0xF7,                                      // Novation.
        0xF0, 0x55, 0xF7,                                                        // An unknown maker.
    };
    auto items = read_sysex_items(file);
    ASSERT_TRUE(items.ok()) << items.error().message;
    const auto& v = items.value();
    ASSERT_EQ(v.size(), 6U);
    EXPECT_EQ(v[0].maker, "Roland");
    EXPECT_EQ(v[0].model, "GS");
    EXPECT_EQ(v[0].kind, "data set");
    EXPECT_EQ(v[0].address, (0x40U << 14U) | 0x7FU);
    EXPECT_TRUE(v[0].checksum_ok);
    EXPECT_EQ(v[1].model, "MT-32 or LA synthesizer");
    EXPECT_FALSE(v[1].checksum_ok);
    EXPECT_EQ(v[2].maker, "Korg");
    EXPECT_EQ(v[2].model, "model 19h");
    EXPECT_EQ(v[2].kind, "function 4Ch");
    EXPECT_EQ(v[3].maker, "Akai");
    EXPECT_EQ(v[4].maker, "Novation");
    EXPECT_EQ(v[5].maker, "Maker 55h");
}

/// Adds a Roland checksum and F7h to a data set message that ends with its data.
void end_roland(std::vector<u8>& m, usize body) {
    u32 sum = 0;
    for (usize i = body; i < m.size(); ++i) {
        sum += m[i];
    }
    m.push_back(static_cast<u8>((128 - (sum & 0x7FU)) & 0x7FU));
    m.push_back(0xF7);
}

/// Reads the name of a Roland patch common block and of a Korg program dump, and no name from other data.
TEST(SynthSysex, ReadsRolandAndKorgNames) {
    // A JUNO-D data set (model ID 00h 64h) of user patch 002 (30 01 00 00): the name and 2 parameters.
    std::vector<u8> file{0xF0, 0x41, 0x10, 0x00, 0x64, 0x12, 0x30, 0x01, 0x00, 0x00};
    for (const char c : std::string{"Warm Pad    "}) {
        file.push_back(static_cast<u8>(c));
    }
    file.push_back(0x05);
    file.push_back(0x00);
    end_roland(file, 6);
    // The same bytes at an address that is not the start of a block (30 01 00 10).
    const usize second = file.size();
    file.insert(file.end(), file.begin(), file.begin() + static_cast<std::ptrdiff_t>(second));
    file[second + 9] = 0x10;
    file.pop_back();
    file.pop_back();
    end_roland(file, second + 6);
    // A Korg program dump (model 19h, function 40h): "Piano 1" and spaces, in groups of 8 MIDI bytes.
    const std::vector<u8> korg{0xF0, 0x42, 0x30, 0x19, 0x40, 0x00, 'P',  'i',  'a',  'n',  'o',
                               ' ',  '1',  0x00, ' ',  ' ',  ' ',  0x01, 0x02, 0x03, 0x04, 0xF7};
    file.insert(file.end(), korg.begin(), korg.end());
    auto items = read_sysex_items(file);
    ASSERT_TRUE(items.ok()) << items.error().message;
    const auto& v = items.value();
    ASSERT_EQ(v.size(), 3U);
    EXPECT_EQ(v[0].model, "JUNO-D");
    EXPECT_TRUE(v[0].checksum_ok);
    EXPECT_EQ(v[0].address, (0x30U << 21U) | (0x01U << 14U));
    EXPECT_EQ(v[0].name, "Warm Pad");
    EXPECT_TRUE(v[1].checksum_ok);
    EXPECT_EQ(v[1].name, "");
    EXPECT_EQ(v[2].maker, "Korg");
    EXPECT_EQ(v[2].kind, "function 40h");
    EXPECT_EQ(v[2].name, "Piano 1");
}

/// Reads a 4-operator bank whose byte count is written as an 8-bit value ("10 00"), as the TX81Z manual shows it,
/// and a JV-1080 user patch name (model 6Ah, address 11 05 00 00), as the JV-1080 manual shows it.
TEST(SynthSysex, ReadsTx81zCountsAndJv1080Names) {
    std::vector<u8> four(4096, 0x22);
    for (usize n = 0; n < 32; ++n) {
        put_name(four, n * 128 + 57, "TX " + std::to_string(n));
    }
    std::vector<u8> file = yamaha_dump(0x04, four);
    file[4] = 0x10;
    file[5] = 0x00;
    const usize jv = file.size();
    const std::vector<u8> head{0xF0, 0x41, 0x10, 0x6A, 0x12, 0x11, 0x05, 0x00, 0x00};
    file.insert(file.end(), head.begin(), head.end());
    for (const char c : std::string{"JV Strings  "}) {
        file.push_back(static_cast<u8>(c));
    }
    end_roland(file, jv + 5);
    auto items = read_sysex_items(file);
    ASSERT_TRUE(items.ok()) << items.error().message;
    const auto& v = items.value();
    ASSERT_EQ(v.size(), 33U);
    EXPECT_EQ(v[0].name, "TX 0");
    EXPECT_TRUE(v[0].checksum_ok);
    EXPECT_EQ(v[31].name, "TX 31");
    EXPECT_EQ(v[32].model, "JV-1080 or JV-2080");
    EXPECT_TRUE(v[32].checksum_ok);
    EXPECT_EQ(v[32].name, "JV Strings");
}

/// Converts bytes to Korg MIDI data: each group of 7 bytes becomes 8 MIDI bytes, the first with bit 7 of the others.
std::vector<u8> korg_pack(const std::vector<u8>& data) {
    std::vector<u8> out;
    for (usize g = 0; g < data.size(); g += 7) {
        const usize n = std::min<usize>(7, data.size() - g);
        u8 high = 0;
        for (usize i = 0; i < n; ++i) {
            high = static_cast<u8>(high | (((data[g + i] >> 7U) & 1U) << i));
        }
        out.push_back(high);
        for (usize i = 0; i < n; ++i) {
            out.push_back(data[g + i] & 0x7FU);
        }
    }
    return out;
}

/// Gives a Korg program of a size with a name of a length at its start and bytes with bit 7 set after it.
std::vector<u8> korg_program(usize size, const std::string& name, usize name_bytes) {
    std::vector<u8> p(size, 0x85);
    for (usize i = 0; i < name_bytes; ++i) {
        p[i] = static_cast<u8>(i < name.size() ? name[i] : ' ');
    }
    return p;
}

/// Reads the program names of a TRITON bank dump and an MS2000 current program dump.
TEST(SynthSysex, ReadsKorgBankDumps) {
    std::vector<u8> bank = korg_program(540, "Noisy Stabber", 16);
    const auto second = korg_program(540, "Acoustic Piano", 16);
    bank.insert(bank.end(), second.begin(), second.end());
    std::vector<u8> file{0xF0, 0x42, 0x30, 0x50, 0x4C, 0x00, 0x10, 0x00};  // Bank A.
    const auto packed = korg_pack(bank);
    file.insert(file.end(), packed.begin(), packed.end());
    file.push_back(0xF7);
    const auto ms = korg_pack(korg_program(254, "Mod Bass", 12));
    file.insert(file.end(), {0xF0, 0x42, 0x30, 0x58, 0x40});
    file.insert(file.end(), ms.begin(), ms.end());
    file.push_back(0xF7);
    auto items = read_sysex_items(file);
    ASSERT_TRUE(items.ok()) << items.error().message;
    const auto& v = items.value();
    ASSERT_EQ(v.size(), 3U);
    EXPECT_EQ(v[0].model, "TRITON");
    EXPECT_EQ(v[0].kind, "program");
    EXPECT_EQ(v[0].name, "Noisy Stabber");
    EXPECT_EQ(v[1].number, 1U);
    EXPECT_EQ(v[1].name, "Acoustic Piano");
    EXPECT_EQ(v[2].model, "MS2000 or microKORG");
    EXPECT_EQ(v[2].name, "Mod Bass");
}

/// Writes a sine as Sample Dump Standard dumps of 8, 16 and 24 bits and reads it back.
TEST(SynthSysex, RoundTripsSampleDumps) {
    PcmAudio audio;
    audio.sample_rate = 31250;
    audio.channels = 1;
    for (usize i = 0; i < 1000; ++i) {
        audio.samples.push_back(static_cast<f32>(0.8 * std::sin(static_cast<double>(i) * 0.05)));
    }
    for (const u32 bits : {8U, 16U, 24U}) {
        auto dump = write_sds_sample(audio, bits, 5, 1);
        ASSERT_TRUE(dump.ok()) << dump.error().message;
        auto items = read_sysex_items(dump.value());
        ASSERT_TRUE(items.ok());
        ASSERT_EQ(items.value().size(), 1U);
        EXPECT_EQ(items.value()[0].maker, "MIDI");
        EXPECT_EQ(items.value()[0].model, "Sample Dump Standard");
        EXPECT_EQ(items.value()[0].number, 5U);
        auto samples = read_sds_samples(dump.value());
        ASSERT_TRUE(samples.ok()) << samples.error().message;
        ASSERT_EQ(samples.value().size(), 1U);
        const auto& s = samples.value()[0];
        EXPECT_EQ(s.bits, bits);
        EXPECT_EQ(s.frames, 1000U);
        EXPECT_EQ(s.sample_rate(), 31250U);
        EXPECT_EQ(s.bad_packets, 0U);
        ASSERT_EQ(s.audio.samples.size(), 1000U);
        const double step = 2.0 / std::ldexp(1.0, static_cast<int>(bits));
        for (usize i = 0; i < 1000; ++i) {
            EXPECT_NEAR(s.audio.samples[i], audio.samples[i], step) << bits << " " << i;
        }
    }
    auto dump = write_sds_sample(audio, 16, 0).value();
    dump[21 + 10] ^= 0x01;  // A data byte of the first packet.
    auto bad = read_sds_samples(dump);
    ASSERT_TRUE(bad.ok());
    EXPECT_EQ(bad.value()[0].bad_packets, 1U);
    EXPECT_FALSE(write_sds_sample(audio, 7, 0).ok());
}

}  // namespace
}  // namespace dc::formats
