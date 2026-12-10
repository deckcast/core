// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/ddp.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <system_error>
#include <vector>

namespace dc::cd {
namespace {

/// A repeatable random sequence (xorshift64*), so that a failure repeats with the same seed.
class Random {
public:
    /// Starts the sequence from a seed that is not 0.
    explicit Random(std::uint64_t seed) : state_(seed == 0 ? 1 : seed) {}

    /// Gives the next number.
    std::uint64_t next() {
        state_ ^= state_ >> 12U;
        state_ ^= state_ << 25U;
        state_ ^= state_ >> 27U;
        return state_ * 2685821657736338717ULL;
    }

    /// Gives a number from 0 to n - 1. n must not be 0.
    std::size_t below(std::size_t n) { return static_cast<std::size_t>(next() % n); }

private:
    std::uint64_t state_;
};

/// Changes data in one of the ways that a damaged or a strange file shows: a changed byte, a byte
/// from the set of the format (digits, spaces, letters), a cut, an added byte, or a copied part.
void mutate(std::vector<std::uint8_t>& data, Random& random) {
    static constexpr char format_bytes[] = "0123456789 AASDVMCDTPQ\t\r\n";
    const std::size_t changes = 1 + random.below(4);
    for (std::size_t c = 0; c < changes; ++c) {
        const std::size_t kind = random.below(6);
        if (data.empty() && kind != 3) {
            data.push_back(static_cast<std::uint8_t>(random.next()));
            continue;
        }
        const std::size_t at = data.empty() ? 0 : random.below(data.size());
        switch (kind) {
            case 0: data[at] = static_cast<std::uint8_t>(random.next()); break;
            case 1: data[at] = static_cast<std::uint8_t>(format_bytes[random.below(sizeof(format_bytes) - 1)]); break;
            case 2: data.resize(at); break;
            case 3:
                data.insert(data.begin() + static_cast<std::ptrdiff_t>(at),
                            static_cast<std::uint8_t>(format_bytes[random.below(sizeof(format_bytes) - 1)]));
                break;
            case 4: {
                const std::size_t from = random.below(data.size());
                const std::size_t length = std::min<std::size_t>(1 + random.below(64), data.size() - from);
                const std::vector<std::uint8_t> part(data.begin() + static_cast<std::ptrdiff_t>(from),
                                                     data.begin() + static_cast<std::ptrdiff_t>(from + length));
                data.insert(data.begin() + static_cast<std::ptrdiff_t>(at), part.begin(), part.end());
                break;
            }
            default: data[at] ^= static_cast<std::uint8_t>(1U << random.below(8)); break;
        }
    }
}

/// Gives a layout with three tracks, indexes, ISRCs, flags, a UPC/EAN and CD-TEXT.
DiscLayout three_tracks() {
    DiscLayout layout;
    BurnTrack a;
    a.sectors = 320;
    a.isrc = "USABC2600001";
    BurnTrack b;
    b.sectors = 310;
    b.pregap = 75;
    b.indexes = {100, 200};
    b.copy_permitted = true;
    BurnTrack c;
    c.sectors = 300;
    c.pre_emphasis = true;
    layout.tracks = {a, b, c};
    layout.mcn = "0123456789012";
    CdTextBlock block;
    block.language = 0x09;
    block.album.title = "Album";
    block.tracks.resize(3);
    block.tracks[0].title = "One";
    layout.cd_text = CdText{{block}, 0};
    return layout;
}

/// Gives the bytes of a file.
std::vector<std::uint8_t> read_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// Writes bytes to a file.
void write_file(const std::filesystem::path& file, const std::vector<std::uint8_t>& data) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}

/// The PQ reader gives a result or an error for each damaged PQ file. It never crashes, and a
/// result with a layout that breaks a rule of a disc has a warning. AddressSanitizer runs this test
/// in CI.
TEST(DdpFuzz, PqReader) {
    const auto good = make_ddp_pq(three_tracks());
    ASSERT_TRUE(parse_ddp_pq(good).ok());
    Random random(20261210);
    int accepted = 0;
    for (int i = 0; i < 20000; ++i) {
        auto data = good;
        mutate(data, random);
        auto parsed = parse_ddp_pq(data);
        if (parsed) {
            ++accepted;
            // A reader keeps a bad value and tells the user, so a layout that breaks a rule has a warning.
            const auto valid = validate_layout(parsed.value().layout);
            EXPECT_TRUE(valid.ok() || !parsed.value().warnings.empty()) << "iteration " << i;
        }
    }
    // Many changes hit spaces or fields that a reader ignores, and many break a rule.
    EXPECT_GT(accepted, 0);
    EXPECT_LT(accepted, 20000);
}

/// The fileset reader and the checksum check give a result or an error for each damaged DDPID,
/// DDPMS, PQ, CD-TEXT or checksum file, and never crash or throw. A damaged file name, for example
/// with bytes that are not UTF-8, once threw on Windows.
TEST(DdpFuzz, FilesetReader) {
    const auto dir = std::filesystem::temp_directory_path() / "dc_cd_ddp_fuzz_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    const auto layout = three_tracks();
    auto silence = [](std::span<std::uint8_t> part) -> Result<void> {
        std::fill(part.begin(), part.end(), std::uint8_t{0});
        return {};
    };
    ASSERT_TRUE(write_ddp(dir, layout, silence).ok());
    ASSERT_TRUE(read_ddp(dir).ok());
    const std::vector<std::string> names{std::string(ddp_id_name),  std::string(ddp_map_name),
                                         std::string(ddp_pq_name),  std::string(ddp_cd_text_name),
                                         std::string(ddp_md5_name), std::string(ddp_crc32_name)};
    std::vector<std::vector<std::uint8_t>> originals;
    for (const auto& name : names) {
        originals.push_back(read_file(dir / name));
        ASSERT_FALSE(originals.back().empty()) << name;
    }
    Random random(7);
    for (int i = 0; i < 300; ++i) {
        const std::size_t which = random.below(names.size());
        auto data = originals[which];
        mutate(data, random);
        write_file(dir / names[which], data);
        auto image = read_ddp(dir);
        if (image) {
            auto source = ddp_audio_source(image.value());
            EXPECT_TRUE(source.ok()) << names[which] << " iteration " << i;
        }
        if (which >= 4) {
            // The check reads all of the main data, so do it only for a damaged checksum file.
            (void)verify_ddp_checksums(dir);
        }
        write_file(dir / names[which], originals[which]);
    }
    std::filesystem::remove_all(dir, ec);
}

/// A checksum file that names a file outside the directory, or a name that is not UTF-8, gives a
/// failed check and reads no file.
TEST(DdpFuzz, ChecksumFileNames) {
    const auto dir = std::filesystem::temp_directory_path() / "dc_cd_ddp_names_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    auto silence = [](std::span<std::uint8_t> part) -> Result<void> {
        std::fill(part.begin(), part.end(), std::uint8_t{0});
        return {};
    };
    ASSERT_TRUE(write_ddp(dir, three_tracks(), silence).ok());
    const std::string zero(32, '0');
    const std::string text = zero + " *../" + std::string(ddp_id_name) + "\n" + zero + " *\xff\xfe.DAT\n" + zero +
                             " *sub/" + std::string(ddp_id_name) + "\n";
    write_file(dir / ddp_md5_name, std::vector<std::uint8_t>(text.begin(), text.end()));
    auto checks = verify_ddp_checksums(dir);
    ASSERT_TRUE(checks.ok()) << checks.error().message;
    int named = 0;
    for (const auto& check : checks.value()) {
        if (check.checksum_file == ddp_md5_name) {
            ++named;
            EXPECT_FALSE(check.ok) << check.file;
            EXPECT_TRUE(check.actual.empty()) << check.file;
        }
    }
    EXPECT_EQ(named, 3);
    std::filesystem::remove_all(dir, ec);
}

}  // namespace
}  // namespace dc::cd
