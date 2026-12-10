// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include "deckcast/cd/ctdb.hpp"

#include <algorithm>
#include <array>
#include <random>
#include <string>

namespace dc::cd {
namespace {

/// The seeded random generator of the .NET Framework (the subtractive generator of Knuth). The test
/// audio of the CUETools tests comes from it, so its expected syndromes can be checked here.
class NetRandom {
public:
    /// Fills the state from the seed.
    explicit NetRandom(std::int32_t seed) {
        constexpr std::int32_t kSeed = 161803398;
        std::int32_t mj = kSeed - (seed < 0 ? -seed : seed);
        state_[55] = mj;
        std::int32_t mk = 1;
        for (int i = 1; i < 55; ++i) {
            const int ii = (21 * i) % 55;
            state_[static_cast<std::size_t>(ii)] = mk;
            mk = mj - mk;
            if (mk < 0) {
                mk += kBig;
            }
            mj = state_[static_cast<std::size_t>(ii)];
        }
        for (int k = 1; k < 5; ++k) {
            for (int i = 1; i < 56; ++i) {
                auto& v = state_[static_cast<std::size_t>(i)];
                v -= state_[static_cast<std::size_t>(1 + (i + 30) % 55)];
                if (v < 0) {
                    v += kBig;
                }
            }
        }
    }

    /// Gives the next byte, as NextBytes does.
    std::uint8_t next_byte() { return static_cast<std::uint8_t>(sample() & 0xFF); }

private:
    /// Gives the next value from 0 to 2^31 - 2.
    std::int32_t sample() {
        if (++next_ >= 56) {
            next_ = 1;
        }
        if (++nextp_ >= 56) {
            nextp_ = 1;
        }
        std::int32_t v = state_[static_cast<std::size_t>(next_)] - state_[static_cast<std::size_t>(nextp_)];
        if (v == kBig) {
            --v;
        }
        if (v < 0) {
            v += kBig;
        }
        state_[static_cast<std::size_t>(next_)] = v;
        return v;
    }

    static constexpr std::int32_t kBig = 2147483647;
    std::array<std::int32_t, 56> state_{};
    int next_{0};
    int nextp_{21};
};

/// Decodes Base64 text with padding.
std::vector<std::uint8_t> base64(std::string_view text) {
    constexpr std::string_view kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::vector<std::uint8_t> out;
    std::uint32_t acc = 0;
    int bits = 0;
    for (const char c : text) {
        if (c == '=') {
            break;
        }
        acc = (acc << 6U) | static_cast<std::uint32_t>(kAlphabet.find(c));
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<std::uint8_t>((acc >> static_cast<unsigned>(bits)) & 0xFFU));
        }
    }
    return out;
}

/// Makes a TOC with tracks at the starts and a lead-out.
Toc make_toc(const std::vector<std::int32_t>& starts, std::int32_t leadout) {
    Toc toc;
    int number = 1;
    for (const auto lba : starts) {
        TocTrack t;
        t.number = number++;
        t.lba = lba;
        toc.tracks.push_back(t);
    }
    toc.leadout = leadout;
    return toc;
}

/// Adds the audio to an accumulator in parts of different sizes, some of them odd.
void feed(CtdbAccumulator& acc, const std::vector<std::uint8_t>& audio) {
    std::size_t at = 0;
    for (std::size_t step = 1; at < audio.size(); step = step * 7 + 3) {
        const std::size_t n = std::min(step % 70001 + 1, audio.size() - at);
        acc.add(std::span<const std::uint8_t>(audio).subspan(at, n));
        at += n;
    }
}

/// Makes the entry and the repair data of a reference rip, as CTDB keeps them.
struct Reference {
    CtdbEntry entry;
    std::vector<std::uint8_t> parity;
};

/// Calculates the entry and the repair data of the audio.
Reference make_reference(const Toc& toc, const std::vector<std::uint8_t>& audio) {
    CtdbAccumulator acc(toc, true);
    feed(acc, audio);
    Reference r;
    r.entry.id = 1;
    r.entry.confidence = 3;
    r.entry.toc = ctdb_toc(toc);
    r.entry.crc32 = acc.disc_crc(0);
    r.entry.stride = ctdb_window_samples;
    r.entry.npar = ctdb_max_parity;
    const auto first = acc.syndrome_bytes(ctdb_max_parity, 1, 0);
    for (std::size_t i = 0; i + 1 < first.size(); i += 2) {
        r.entry.syndrome.push_back(static_cast<std::uint16_t>(first[i] | (first[i + 1] << 8U)));
    }
    r.parity = acc.syndrome_bytes(ctdb_max_parity, ctdb_stride_words, 0);
    return r;
}

/// Gives the first rows of the repair data.
std::span<const std::uint8_t> rows(const Reference& r, int n) {
    return std::span<const std::uint8_t>(r.parity).first(static_cast<std::size_t>(ctdb_parity_bytes(n)));
}

/// A disc of two tracks and 700 sectors: 68 rows of repair data.
class CtdbRepairTest : public ::testing::Test {
protected:
    /// Makes noise with 6000 extra samples at each end, so that shifted rips can be cut from it.
    void SetUp() override {
        std::mt19937 random(11);
        noise_.resize(static_cast<std::size_t>((kSamples + 2 * kMargin) * 4));
        for (auto& b : noise_) {
            b = static_cast<std::uint8_t>(random());
        }
        reference_ = rip(0);
    }

    /// Gives the rip of a drive whose audio is `shift` samples early: rip[j + shift] = reference[j].
    [[nodiscard]] std::vector<std::uint8_t> rip(std::int32_t shift) const {
        const auto first = static_cast<std::size_t>((kMargin - shift) * 4);
        return {noise_.begin() + static_cast<std::ptrdiff_t>(first),
                noise_.begin() + static_cast<std::ptrdiff_t>(first + kSamples * 4)};
    }

    /// Gives the accumulator of a rip.
    [[nodiscard]] CtdbAccumulator accumulate(const std::vector<std::uint8_t>& audio) const {
        CtdbAccumulator acc(toc_, true);
        feed(acc, audio);
        return acc;
    }

    static constexpr std::int64_t kSamples = 700LL * 588;
    static constexpr std::int64_t kMargin = 6000;
    Toc toc_ = make_toc({0, 300}, 700);
    std::vector<std::uint8_t> noise_;
    std::vector<std::uint8_t> reference_;
};

/// Checks the syndromes, the parity and the checksum against the expected values of the CUETools
/// tests: noise from the .NET generator with seed 2423, one track of 9801 sectors, starting at
/// sample 32 * 588 of the noise, and shifts of 0, 48 and -48 samples.
TEST(CtdbRepairFormat, MatchesTheCuetoolsTestVectors) {
    NetRandom random(2423);
    for (int i = 0; i < 32 * 588 * 4; ++i) {
        (void)random.next_byte();
    }
    std::vector<std::uint8_t> audio(9801U * 2352U);
    for (auto& b : audio) {
        b = random.next_byte();
    }
    const auto toc = make_toc({0}, 9801);
    CtdbAccumulator acc(toc, true);
    feed(acc, audio);
    ASSERT_TRUE(acc.complete());
    ASSERT_TRUE(acc.has_syndromes());
    EXPECT_EQ(acc.disc_crc(0), 377539636U);

    const std::pair<std::int32_t, const char*> vectors[] = {
        {0,
         "DP5e7sS+kHjtAEb/o599As2tA3puoW+wuWA5hT1cZxCBRs0bU7Ow3jyLb97/"
         "pW1Yjt6H3pph7zKa+hFsT6Wct1r7IciaQ8QUhvzxCof3sJEnJZERL/"
         "LnLGrfbjkmdw6wZ0PJjSD5cmwGKFvLpslT/OYwc5M3fbmmFmVDJWRvQdE="},
        {48,
         "x5gK5qlKM0HjrEEWOVHQX5VRqD0FtDWGqO/JP2ArcdR0yxE04pdR6B06J3iXbKv9CghrqvNiq+AlMAVWr/"
         "pm7bp5s3s+v5Bo3oYpQymmtd0FDKaZ4GQhi9yDu0Vm22j0Cllf5fLPFixhRMCBN/"
         "3S3t8IeHtVfmo5Vw0icN7OTHo="},
        {-48,
         "wDLTEG5XPVhGlH8fuucGl8St2G/jGLyN3dByVGzOWeZ0CzI1M9jJq4DLj8A3XsMh8u80yvCq36SHXU+iO5cpVcfyiu08pqO1PjPUynqQa/"
         "aOcjbFhwjaEZePD42rQCBVdhViBeBEYzMhCTKroorw/Tt0AFC+NlRCMOsUmzSlsRU="},
    };
    for (const auto& [shift, text] : vectors) {
        const auto expected = base64(text);
        for (const int n : {4, 8, 16}) {
            const auto got = acc.syndrome_bytes(n, 4, shift);
            ASSERT_EQ(got.size(), static_cast<std::size_t>(n * 2 * 4));
            EXPECT_TRUE(std::equal(got.begin(), got.end(), expected.begin())) << shift << " " << n;
        }
    }

    // The parity of the first column (8 symbols) in the submission.
    const auto parity =
        base64("jvR9QJ1cSWpqbyP0I0tBrBkQRjCDTDDQkttZGj14ROvsXyg+AnnxVKxL7gwLZbrQmTw5ZPps1Q3744g94qaOOQ==");
    auto sub = acc.submission({}, {});
    ASSERT_TRUE(sub.ok());
    const auto field = std::find_if(sub.value().fields.begin(), sub.value().fields.end(),
                                    [](const auto& f) { return f.first == "parity"; });
    ASSERT_NE(field, sub.value().fields.end());
    const auto got = base64(field->second);
    ASSERT_EQ(got.size(), 16U);
    EXPECT_TRUE(std::equal(got.begin(), got.end(), parity.begin()));

    // An answer with the old parity attribute gives the syndromes of the first column.
    const std::string xml =
        "<ctdb><entry id=\"5\" toc=\"0:9801\" crc32=\"16809e34\" parity=\"" + field->second + "\"/></ctdb>";
    const auto data = parse_ctdb_response(xml);
    ASSERT_TRUE(data.ok());
    const auto& e = data.value().entries.at(0);
    const auto first = acc.syndrome_bytes(8, 1, 0);
    ASSERT_EQ(e.syndrome.size(), 8U);
    EXPECT_EQ(e.npar, 8);
    for (std::size_t i = 0; i < 8; ++i) {
        EXPECT_EQ(e.syndrome[i], first[2 * i] | (first[2 * i + 1] << 8U)) << i;
    }
}

/// Checks the new attributes of the lookup answer.
TEST(CtdbRepairFormat, ReadsTheRepairAttributes) {
    const auto data = parse_ctdb_response(
        R"(<ctdb><entry confidence="1" crc32="b5c5fa8d" hasparity="http://p.cuetools.net/2939607" id="2939607" npar="8" stride="5880" syndrome="nfsnd6O58mHhWGIV4e34Hw==" toc="0:15213"/></ctdb>)");
    ASSERT_TRUE(data.ok());
    const auto& e = data.value().entries.at(0);
    EXPECT_TRUE(e.has_parity);
    EXPECT_EQ(e.parity_url, "http://p.cuetools.net/2939607");
    EXPECT_EQ(e.npar, 8);
    EXPECT_EQ(e.stride, 5880);
    ASSERT_EQ(e.syndrome.size(), 8U);
    EXPECT_EQ(e.syndrome[0], 0xFB9DU);
    EXPECT_EQ(e.syndrome[7], 0x1FF8U);
    EXPECT_EQ(ctdb_parity_bytes(4), 4 * 23520);
    EXPECT_EQ(ctdb_parity_bytes(16), 16 * 23520);
}

/// A rip that is the same as the reference matches at shift 0 with no errors.
TEST_F(CtdbRepairTest, AccurateRip) {
    const auto ref = make_reference(toc_, reference_);
    const auto acc = accumulate(reference_);
    const auto check = acc.check(ref.entry);
    ASSERT_TRUE(check.ok());
    EXPECT_TRUE(check.value().found);
    EXPECT_EQ(check.value().shift, 0);
    EXPECT_FALSE(check.value().has_errors);
    const auto repair = acc.repair(ref.entry, 0, rows(ref, 4));
    ASSERT_TRUE(repair.ok());
    EXPECT_TRUE(repair.value().can_recover);
    EXPECT_TRUE(repair.value().fixes.empty());
    EXPECT_TRUE(repair.value().crc_ok);
}

/// Errors in a rip with no shift: a burst over one sector and single words. The repair restores the
/// reference.
TEST_F(CtdbRepairTest, RepairsErrors) {
    const auto ref = make_reference(toc_, reference_);
    auto bad = reference_;
    for (std::size_t i = 0; i < 2352; ++i) {
        bad[100U * 2352U + i] ^= 0x5A;
    }
    for (const std::size_t at : {50000U, 50000U + 23520U, 50000U + 2U * 23520U, 600001U, 1500000U}) {
        bad[at] ^= 0x81;
    }
    const auto acc = accumulate(bad);
    const auto check = acc.check(ref.entry);
    ASSERT_TRUE(check.ok());
    EXPECT_TRUE(check.value().found);
    EXPECT_EQ(check.value().shift, 0);
    EXPECT_TRUE(check.value().has_errors);

    // Column 50000 / 2 has three errors: 4 rows are not sufficient, 8 rows are.
    const auto four = acc.repair(ref.entry, 0, rows(ref, 4));
    ASSERT_TRUE(four.ok());
    EXPECT_FALSE(four.value().can_recover);
    EXPECT_TRUE(four.value().fixes.empty());
    const auto eight = acc.repair(ref.entry, 0, rows(ref, 8));
    ASSERT_TRUE(eight.ok());
    ASSERT_TRUE(eight.value().can_recover);
    EXPECT_TRUE(eight.value().crc_ok);
    EXPECT_EQ(eight.value().fixes.size(), 1176U + 5U);
    const auto sectors = eight.value().sectors();
    EXPECT_TRUE(std::find(sectors.begin(), sectors.end(), 100) != sectors.end());

    // Apply the fixes in two parts.
    const std::size_t half = 777777;
    eight.value().apply(std::span<std::uint8_t>(bad).first(half), 0);
    eight.value().apply(std::span<std::uint8_t>(bad).subspan(half), static_cast<std::int64_t>(half));
    EXPECT_EQ(bad, reference_);
}

/// Rips from drives with other offsets match at their shift, also near the largest shift, and the
/// repair works at the shift.
TEST_F(CtdbRepairTest, FindsTheShift) {
    const auto ref = make_reference(toc_, reference_);
    for (const std::int32_t shift : {37, -1, -2999, 5000, -5879}) {
        auto audio = rip(shift);
        {
            const auto acc = accumulate(audio);
            const auto check = acc.check(ref.entry);
            ASSERT_TRUE(check.ok());
            EXPECT_TRUE(check.value().found) << shift;
            EXPECT_EQ(check.value().shift, shift);
            EXPECT_FALSE(check.value().has_errors) << shift;
        }
        const std::int64_t first_word = 2 * (ctdb_window_samples + 1000 + shift);
        audio[static_cast<std::size_t>(2 * first_word)] ^= 0x10;
        audio[static_cast<std::size_t>(2 * (first_word + 3 * ctdb_stride_words))] ^= 0x20;
        const auto acc = accumulate(audio);
        const auto check = acc.check(ref.entry);
        ASSERT_TRUE(check.ok());
        EXPECT_TRUE(check.value().has_errors);
        EXPECT_EQ(check.value().shift, shift);
        const auto repair = acc.repair(ref.entry, shift, rows(ref, 8));
        ASSERT_TRUE(repair.ok());
        ASSERT_TRUE(repair.value().can_recover) << shift;
        EXPECT_TRUE(repair.value().crc_ok) << shift;
        EXPECT_EQ(repair.value().fixes.size(), 2U);
        repair.value().apply(audio, 0);
        EXPECT_EQ(audio, rip(shift)) << shift;
    }
}

/// Too many errors in one column cannot be repaired, and a rip of other audio has no match.
TEST_F(CtdbRepairTest, TooManyErrors) {
    const auto ref = make_reference(toc_, reference_);
    auto bad = reference_;
    for (int row = 2; row < 11; ++row) {
        bad[static_cast<std::size_t>(2 * (row * ctdb_stride_words + 77))] ^= 1;
    }
    const auto acc = accumulate(bad);
    const auto repair = acc.repair(ref.entry, 0, rows(ref, 16));
    ASSERT_TRUE(repair.ok());
    EXPECT_FALSE(repair.value().can_recover);

    std::vector<std::uint8_t> other(reference_.size(), 3);
    const auto other_acc = accumulate(other);
    const auto check = other_acc.check(ref.entry);
    ASSERT_TRUE(check.ok());
    EXPECT_FALSE(check.value().found);
}

/// Checks the refusals of check() and repair().
TEST_F(CtdbRepairTest, Refusals) {
    const auto ref = make_reference(toc_, reference_);
    const auto acc = accumulate(reference_);
    CtdbAccumulator plain(toc_);
    feed(plain, reference_);
    EXPECT_FALSE(plain.has_syndromes());
    EXPECT_EQ(plain.check(ref.entry).error().code, ErrorCode::invalid_argument);
    EXPECT_TRUE(plain.syndrome_bytes(8, 1, 0).empty());

    auto other_toc = ref.entry;
    other_toc.toc = "0:300:701";
    EXPECT_EQ(acc.check(other_toc).error().code, ErrorCode::unsupported);
    auto other_stride = ref.entry;
    other_stride.stride = 2940;
    EXPECT_EQ(acc.repair(other_stride, 0, rows(ref, 4)).error().code, ErrorCode::unsupported);
    auto no_syndrome = ref.entry;
    no_syndrome.syndrome.clear();
    EXPECT_EQ(acc.check(no_syndrome).error().code, ErrorCode::unsupported);

    EXPECT_EQ(acc.repair(ref.entry, 0, std::span<const std::uint8_t>(ref.parity).first(100)).error().code,
              ErrorCode::invalid_argument);
    EXPECT_EQ(acc.repair(ref.entry, 5880, rows(ref, 4)).error().code, ErrorCode::invalid_argument);
    auto wrong = ref.parity;
    wrong[0] ^= 1;
    EXPECT_EQ(acc.repair(ref.entry, 0, std::span<const std::uint8_t>(wrong).first(wrong.size() / 2)).error().code,
              ErrorCode::conflict);
}

/// Checks the fields and the body of a submission, and the answer.
TEST_F(CtdbRepairTest, Submission) {
    const auto acc = accumulate(reference_);
    CtdbData lookup;
    CtdbEntry e;
    e.id = 41;
    lookup.entries = {e};
    e.id = 7;
    lookup.entries.push_back(e);
    CtdbSubmitInfo info;
    info.user_id = "abc";
    info.artist = "Artist";
    info.confirm_id = 41;
    info.parity_file = true;
    const auto sub = acc.submission(lookup, info);
    ASSERT_TRUE(sub.ok());
    const auto& f = sub.value().fields;
    std::vector<std::string> names;
    for (const auto& [name, value] : f) {
        names.push_back(name);
    }
    const std::vector<std::string> expected = {"parityfile", "parity", "syndrome", "confirmid", "ctdb",
                                               "npar",       "maxid",  "toc",      "crc32",     "trackcrcs",
                                               "confidence", "userid", "quality",  "artist"};
    EXPECT_EQ(names, expected);
    const auto value = [&f](std::string_view name) {
        return std::find_if(f.begin(), f.end(), [&](const auto& p) { return p.first == name; })->second;
    };
    EXPECT_EQ(value("maxid"), "41");
    EXPECT_EQ(value("toc"), "0:300:700");
    EXPECT_EQ(value("npar"), "16");
    EXPECT_EQ(value("crc32"), std::to_string(static_cast<std::int32_t>(acc.disc_crc(0))));
    const auto crcs = acc.track_crcs(0);
    std::array<char, 32> text{};
    (void)std::snprintf(text.data(), text.size(), "%08x %08x", crcs[0], crcs[1]);
    EXPECT_EQ(value("trackcrcs"), text.data());
    EXPECT_EQ(base64(value("syndrome")), acc.syndrome_bytes(16, 1, 0));
    EXPECT_EQ(sub.value().parity_file.size(), static_cast<std::size_t>(ctdb_parity_bytes(16)));

    const auto body = ctdb_submit_body(sub.value(), "XyZ0123456789boundary");
    const std::string text_body(body.begin(), body.end());
    EXPECT_EQ(
        text_body.find("--XyZ0123456789boundary\r\nContent-Disposition: form-data; name=\"parityfile\"\r\n\r\n1\r\n"),
        0U);
    EXPECT_NE(
        text_body.find("name=\"parityfile\"; filename=\"data.bin\"\r\nContent-Type: application/octet-stream\r\n\r\n"),
        std::string::npos);
    EXPECT_NE(text_body.find("name=\"artist\"\r\n\r\nArtist\r\n"), std::string::npos);
    EXPECT_EQ(text_body.substr(text_body.size() - 27), "--XyZ0123456789boundary--\r\n");
    EXPECT_EQ(body.size(), text_body.size());

    EXPECT_EQ(ctdb_submit_url(), "https://db.cue.tools/submit2.php");
    const auto answer = parse_ctdb_submit_response(
        R"(<?xml version="1.0"?><ctdb xmlns="http://db.cuetools.net/ns/mmd-1.0#" status="parity needed" npar="16" message="parity needed"/>)");
    ASSERT_TRUE(answer.ok());
    EXPECT_TRUE(answer.value().parity_needed());
    EXPECT_EQ(answer.value().npar, 16);
    EXPECT_EQ(parse_ctdb_submit_response("<html>").error().code, ErrorCode::parse);

    // A smaller submission from the full one: the same as a submission made with that npar.
    info.npar = 4;
    info.parity_file = false;
    const auto four = acc.submission(lookup, info);
    ASSERT_TRUE(four.ok());
    const auto reduced = ctdb_reduce_submission(sub.value(), 4, false);
    ASSERT_TRUE(reduced.ok());
    EXPECT_EQ(reduced.value().fields, four.value().fields);
    EXPECT_TRUE(reduced.value().parity_file.empty());
    info.parity_file = true;
    const auto four_file = acc.submission(lookup, info);
    const auto reduced_file = ctdb_reduce_submission(sub.value(), 4, true);
    ASSERT_TRUE(reduced_file.ok());
    EXPECT_EQ(reduced_file.value().fields, four_file.value().fields);
    EXPECT_EQ(reduced_file.value().parity_file, four_file.value().parity_file);
    EXPECT_EQ(ctdb_reduce_submission(sub.value(), 17, true).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(ctdb_reduce_submission(four.value(), 1, false).error().code, ErrorCode::invalid_argument);

    // A track under 20 sectors has no checksum, so the rip cannot be sent.
    CtdbAccumulator short_track(make_toc({0, 300, 310}, 700), true);
    feed(short_track, reference_);
    EXPECT_EQ(short_track.submission({}, {}).error().code, ErrorCode::unsupported);
}

}  // namespace
}  // namespace dc::cd
