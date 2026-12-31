// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/cd/accuraterip.hpp>
#include <deckcast/cd/cdg.hpp>
#include <deckcast/cd/crc.hpp>
#include <deckcast/cd/ctdb.hpp>
#include <deckcast/cd/data_burn.hpp>
#include <deckcast/cd/ddp.hpp>
#include <deckcast/cd/dpm.hpp>
#include <deckcast/cd/dvd_frame.hpp>
#include <deckcast/cd/image_burn.hpp>
#include <deckcast/cd/mmc.hpp>
#include <deckcast/cd/offset.hpp>
#include <deckcast/cd/ripper.hpp>
#include <deckcast/cd/subchannel.hpp>
#include <deckcast/cd/subcode_modes.hpp>
#include <deckcast/cd/verify.hpp>

#include "../tests/emulated_burner.hpp"
#include "../tests/emulated_disc.hpp"
#include "../tests/nintendo_frames.hpp"

#include <benchmark/benchmark.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <system_error>
#include <vector>

using dc::f64;
using dc::s32;
using dc::s64;
using dc::ssize;
using dc::u16;
using dc::u32;
using dc::u64;
using dc::u8;
using dc::usize;

namespace {

/// Makes one second of CD audio (75 sectors) with changing bytes.
std::vector<u8> one_second() {
    std::vector<u8> out(75 * dc::cd::sector_bytes);
    u32 x = 1;
    for (auto& b : out) {
        x = x * 1103515245U + 12345U;
        b = static_cast<u8>(x >> 16U);
    }
    return out;
}

/// The AccurateRip v1 and v2 checksums of one second of audio. Ripping needs much more than 1x speed.
void BM_AccurateRip(benchmark::State& state) {
    const auto audio = one_second();
    for (auto _ : state) {
        dc::cd::AccurateRipChecksum sum(audio.size() / 4, false, false);
        sum.update(audio);
        benchmark::DoNotOptimize(sum.v2());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(audio.size()));
}
BENCHMARK(BM_AccurateRip);

/// The CRC-32 of one second of audio.
void BM_Crc32(benchmark::State& state) {
    const auto audio = one_second();
    for (auto _ : state) {
        dc::cd::Crc32 crc;
        crc.update(audio);
        benchmark::DoNotOptimize(crc.value());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(audio.size()));
}
BENCHMARK(BM_Crc32);

/// The angle of each sector of a 74-minute CD from DPM data with 2000 entries: the work of a disc surface view that
/// draws the measured angles.
void BM_DpmTurns(benchmark::State& state) {
    dc::cd::DpmData dpm{0, 166, {}};
    for (u32 i = 1; i <= 2000; ++i) {
        dpm.entries.push_back(static_cast<u32>(256.0 * (std::sqrt(625.0 + i * 166.0 * 0.008225) - 25.0) / 0.0016));
    }
    for (auto _ : state) {
        f64 sum = 0;
        for (s32 lba = 0; lba < 333000; ++lba) {
            sum += *dpm.turns(lba);
        }
        benchmark::DoNotOptimize(sum);
    }
    state.SetItemsProcessed(state.iterations() * 333000);
}
BENCHMARK(BM_DpmTurns)->Unit(benchmark::kMillisecond);

/// Decodes the Q sub-channel of 75 sectors (one second) from raw P to W data.
void BM_DecodeQ(benchmark::State& state) {
    std::array<u8, 96> raw{};
    for (usize i = 0; i < raw.size(); ++i) {
        raw[i] = static_cast<u8>(i * 37U);
    }
    for (auto _ : state) {
        for (int s = 0; s < 75; ++s) {
            benchmark::DoNotOptimize(dc::cd::decode_q(dc::cd::q_from_raw(raw)));
        }
    }
}
BENCHMARK(BM_DecodeQ);

/// Rips 10 s (750 sectors) of a clean emulated disc: two reads of each sector, the comparisons,
/// the checksums and the offset correction. The emulated disc costs time too.
void BM_SecureRip(benchmark::State& state) {
    dc::cd::test::EmulatedDisc disc({0}, 750);
    dc::cd::test::EmulatedReader reader(disc, true);
    dc::cd::RipOptions options;
    options.read_offset = 6;
    u64 bytes = 0;
    for (auto _ : state) {
        const auto rip = dc::cd::rip_track(reader, disc.toc, 0, options, [&](std::span<const u8> part) {
            bytes += part.size();
            return dc::Result<void>{};
        });
        benchmark::DoNotOptimize(rip.ok());
    }
    state.SetBytesProcessed(static_cast<s64>(bytes));
}
BENCHMARK(BM_SecureRip)->Unit(benchmark::kMillisecond);

/// Verifies 10 s (750 sectors) of a clean emulated disc against its source, with a shift of 30
/// samples: the shift search, one read of each sector and the comparison. The emulated disc and
/// the source cost time too.
void BM_VerifyDisc(benchmark::State& state) {
    dc::cd::test::EmulatedDisc disc({0}, 750);
    dc::cd::test::EmulatedReader reader(disc, false);
    dc::cd::DiscLayout layout;
    dc::cd::BurnTrack track;
    track.sectors = 750;
    layout.tracks = {track};
    s64 bytes = 0;
    for (auto _ : state) {
        s64 position = 0;
        const dc::cd::BurnSource source = [&](std::span<u8> out) {
            for (auto& byte : out) {
                byte = disc.byte_at(position++ + 120);
            }
            return dc::Result<void>{};
        };
        const auto report = dc::cd::verify_disc(reader, layout, source);
        benchmark::DoNotOptimize(report.ok());
        bytes += 750 * static_cast<s64>(dc::cd::sector_bytes);
    }
    state.SetBytesProcessed(bytes);
}
BENCHMARK(BM_VerifyDisc)->Unit(benchmark::kMillisecond);

/// Decodes the interleaved R to W data of one minute of audio (4500 sectors) into CD+G packs: the
/// work of a CD+G rip for each minute of a track.
void BM_DecodeRwMinute(benchmark::State& state) {
    std::vector<u8> packs(4500 * dc::cd::subchannel_sector_bytes, 0);
    for (usize p = 0; p < packs.size(); p += dc::cd::cdg_pack_bytes) {
        packs[p] = dc::cd::cdg_command;
        packs[p + 1] = static_cast<u8>(p % 64);
        dc::cd::cdg_add_parity(std::span(packs).subspan(p, dc::cd::cdg_pack_bytes));
    }
    const auto raw = dc::cd::encode_rw(packs, dc::cd::RwLayout::swap_delay);
    for (auto _ : state) {
        auto out = dc::cd::decode_rw(raw, dc::cd::RwLayout::swap_delay);
        benchmark::DoNotOptimize(out.data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(raw.size()));
}
BENCHMARK(BM_DecodeRwMinute);

/// Finds the layout of 600 sectors (8 seconds) of R to W data: six decodes and parity checks.
void BM_DetectRwLayout(benchmark::State& state) {
    std::vector<u8> packs(600 * dc::cd::subchannel_sector_bytes, 0);
    for (usize p = 0; p < packs.size(); p += dc::cd::cdg_pack_bytes) {
        packs[p] = dc::cd::cdg_command;
        packs[p + 1] = static_cast<u8>(p % 64);
        dc::cd::cdg_add_parity(std::span(packs).subspan(p, dc::cd::cdg_pack_bytes));
    }
    const auto raw = dc::cd::encode_rw(packs, dc::cd::RwLayout::channel_delay_swap);
    for (auto _ : state) {
        auto found = dc::cd::detect_rw_layout(raw);
        benchmark::DoNotOptimize(found);
    }
}
BENCHMARK(BM_DetectRwLayout)->Unit(benchmark::kMillisecond);

/// Makes the packs of one minute of a CD+EG track (18 000 packs): the 1-plane state, a full
/// 256-colour table, and fonts in both memories, as a rip of a CD+EG disc sees them.
std::vector<u8> cdeg_minute() {
    constexpr usize count = 60 * dc::cd::subcode_packs_per_second;
    std::vector<u8> packs(count * dc::cd::cdg_pack_bytes, 0);
    for (usize p = 0; p < count; ++p) {
        auto pack = std::span(packs).subspan(p * dc::cd::cdg_pack_bytes, dc::cd::cdg_pack_bytes);
        const usize step = p % 64;
        if (step == 0) {
            pack[0] = dc::cd::cdeg_command;
            pack[1] = 3;  // Memory control: the 1-plane state.
            pack[4] = 0x03;
            pack[5] = 0x03;
        } else if (step < 33) {
            pack[0] = dc::cd::cdeg_command;
            pack[1] = static_cast<u8>(15 + step);  // Load CLUT 16 to 47.
        } else if (step % 2 == 0) {
            pack[0] = dc::cd::cdg_command;
            pack[1] = 38;  // XOR font into the primary memory.
        } else {
            pack[0] = dc::cd::cdeg_command;
            pack[1] = 14;  // XOR font into the secondary memory.
        }
        if (step >= 33) {
            pack[4] = static_cast<u8>(p % 16);
            pack[5] = static_cast<u8>((p / 16) % 16);
            pack[6] = static_cast<u8>(p % 18);
            pack[7] = static_cast<u8>(p % 50);
        }
        for (usize i = (step == 0 ? 6 : 8); i < 20 && step != 0; ++i) {
            pack[i] = static_cast<u8>((p * 7 + i) & 0x3FU);
        }
        dc::cd::cdg_add_parity(pack);
    }
    return packs;
}

/// Applies one minute of CD+EG packs to a screen, with the parity checks: the work of a CD+EG
/// player or a CD+EG preview for each minute of a track.
void BM_CdegScreenMinute(benchmark::State& state) {
    const auto packs = cdeg_minute();
    dc::cd::CdgScreen screen;
    for (auto _ : state) {
        screen.reset();
        benchmark::DoNotOptimize(screen.apply_all(packs));
    }
    state.SetItemsProcessed(state.iterations() * static_cast<s64>(packs.size() / dc::cd::cdg_pack_bytes));
}
BENCHMARK(BM_CdegScreenMinute)->Unit(benchmark::kMillisecond);

/// Draws one CD+EG frame as RGB (300 x 216 pixels) in the 1-plane state.
void BM_CdegRender(benchmark::State& state) {
    const auto packs = cdeg_minute();
    dc::cd::CdgScreen screen;
    screen.apply_all(packs);
    std::vector<u8> rgb(dc::cd::cdg_width * dc::cd::cdg_height * 3);
    for (auto _ : state) {
        screen.render(rgb);
        benchmark::DoNotOptimize(rgb.data());
    }
}
BENCHMARK(BM_CdegRender)->Unit(benchmark::kMicrosecond);

/// Scans one minute of packs for the kinds of data, then takes the MIDI bytes of a dense CD+MIDI
/// stream (110 bytes in each 12 packs) and makes a Standard MIDI File: the work of a CD+MIDI rip
/// for each minute of a track.
void BM_CdMidiMinute(benchmark::State& state) {
    constexpr u64 count = 60 * dc::cd::subcode_packs_per_second;
    std::vector<dc::cd::MidiByte> bytes;
    for (u64 p = 0; p < count; p += 2) {
        bytes.push_back({p, static_cast<u8>(0x90 | (p % 16))});
        bytes.push_back({p, static_cast<u8>(p % 128)});
        bytes.push_back({p, static_cast<u8>((p / 3) % 128)});
    }
    const auto packs = dc::cd::pack_midi(bytes, count);
    for (auto _ : state) {
        const auto scan = dc::cd::scan_subcode(packs);
        const auto midi = dc::cd::extract_midi(packs);
        const auto smf = dc::cd::midi_to_smf(midi, scan.packs);
        benchmark::DoNotOptimize(smf.data());
    }
    state.SetItemsProcessed(state.iterations() * static_cast<s64>(count));
}
BENCHMARK(BM_CdMidiMinute)->Unit(benchmark::kMillisecond);

/// Makes a TOC of one minute with three audio tracks, for the CTDB benchmarks.
dc::cd::Toc ctdb_minute_toc() {
    dc::cd::Toc toc;
    for (const s32 lba : {0, 1500, 3000}) {
        dc::cd::TocTrack t;
        t.number = static_cast<int>(toc.tracks.size()) + 1;
        t.lba = lba;
        toc.tracks.push_back(t);
    }
    toc.leadout = 4500;
    return toc;
}

/// Measures the CTDB checksums of one minute of audio, added in blocks of 26 sectors as a rip does.
void BM_CtdbAccumulateMinute(benchmark::State& state) {
    const auto toc = ctdb_minute_toc();
    std::vector<u8> block(26 * dc::cd::sector_bytes);
    for (usize i = 0; i < block.size(); ++i) {
        block[i] = static_cast<u8>(i * 7U);
    }
    for (auto _ : state) {
        dc::cd::CtdbAccumulator acc(toc);
        while (!acc.complete()) {
            acc.add(block);
        }
        benchmark::DoNotOptimize(acc.complete());
    }
    state.SetBytesProcessed(static_cast<s64>(state.iterations()) * 4500 * static_cast<s64>(dc::cd::sector_bytes));
}
BENCHMARK(BM_CtdbAccumulateMinute)->Unit(benchmark::kMillisecond);

/// Measures the CTDB check of three tracks: the checksum at each of the 11761 shifts of each track.
void BM_CtdbMatchThreeTracks(benchmark::State& state) {
    dc::cd::CtdbAccumulator acc(ctdb_minute_toc());
    std::vector<u8> block(26 * dc::cd::sector_bytes, 3);
    while (!acc.complete()) {
        acc.add(block);
    }
    dc::cd::CtdbData data;
    data.found = true;
    dc::cd::CtdbEntry entry;
    entry.toc = "x";
    entry.confidence = 1;
    entry.track_crcs = {1, 2, 3};
    data.entries = {entry};
    for (auto _ : state) {
        benchmark::DoNotOptimize(acc.match(data));
    }
}
BENCHMARK(BM_CtdbMatchThreeTracks)->Unit(benchmark::kMillisecond);

/// Measures the key disc search of the read offset over 12 tracks at all 6001 shifts.
void BM_FindReadOffsets(benchmark::State& state) {
    const s32 range = dc::cd::offset_search_range;
    const auto sectors = static_cast<usize>(2 * dc::cd::offset_margin_sectors(range) + 1);
    std::vector<std::vector<u8>> raw(12, std::vector<u8>(sectors * dc::cd::sector_bytes));
    for (usize t = 0; t < raw.size(); ++t) {
        for (usize i = 0; i < raw[t].size(); ++i) {
            raw[t][i] = static_cast<u8>(i * 31U + t);
        }
    }
    dc::cd::AccurateRipEntry entry;
    entry.tracks.assign(12, {5, 1, 0x12345678U});
    const std::vector<dc::cd::AccurateRipEntry> entries = {entry};
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::cd::find_read_offsets(entries, entry.id, raw, range));
    }
}
BENCHMARK(BM_FindReadOffsets)->Unit(benchmark::kMicrosecond);

/// Measures the CTDB checksums and the syndromes of the repair data of one minute of audio.
void BM_CtdbSyndromesMinute(benchmark::State& state) {
    const auto toc = ctdb_minute_toc();
    std::vector<u8> block(26 * dc::cd::sector_bytes);
    for (usize i = 0; i < block.size(); ++i) {
        block[i] = static_cast<u8>(i * 7U);
    }
    for (auto _ : state) {
        dc::cd::CtdbAccumulator acc(toc, true);
        while (!acc.complete()) {
            acc.add(block);
        }
        benchmark::DoNotOptimize(acc.complete());
    }
    state.SetBytesProcessed(static_cast<s64>(state.iterations()) * 4500 * static_cast<s64>(dc::cd::sector_bytes));
}
BENCHMARK(BM_CtdbSyndromesMinute)->Unit(benchmark::kMillisecond);

/// Measures the search for the shift of an entry over the 11759 shifts, and the repair of a minute
/// of audio with 16 rows of repair data and no errors.
void BM_CtdbCheckAndRepair(benchmark::State& state) {
    const auto toc = ctdb_minute_toc();
    std::vector<u8> block(26 * dc::cd::sector_bytes);
    for (usize i = 0; i < block.size(); ++i) {
        block[i] = static_cast<u8>(i * 13U + i / 4093U);
    }
    dc::cd::CtdbAccumulator acc(toc, true);
    while (!acc.complete()) {
        acc.add(block);
    }
    dc::cd::CtdbEntry entry;
    entry.toc = dc::cd::ctdb_toc(toc);
    entry.crc32 = acc.disc_crc(0);
    const auto first = acc.syndrome_bytes(16, 1, 0);
    for (usize i = 0; i + 1 < first.size(); i += 2) {
        entry.syndrome.push_back(static_cast<u16>(first[i] | (first[i + 1] << 8U)));
    }
    entry.syndrome[3] ^= 1;  // No shift has zero errors, so the search looks at all shifts.
    const auto parity = acc.syndrome_bytes(16, dc::cd::ctdb_stride_words, 0);
    for (auto _ : state) {
        benchmark::DoNotOptimize(acc.check(entry));
        benchmark::DoNotOptimize(acc.repair(entry, 0, parity));
    }
}
BENCHMARK(BM_CtdbCheckAndRepair)->Unit(benchmark::kMillisecond);

/// The MD5 digest of one second of audio, as the DDP checksum files need it.
void BM_Md5(benchmark::State& state) {
    const auto audio = one_second();
    for (auto _ : state) {
        dc::cd::Md5 md5;
        md5.update(audio);
        benchmark::DoNotOptimize(md5.finish());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(audio.size()));
}
BENCHMARK(BM_Md5);

/// Gives a layout with 99 tracks of 5 seconds, each with an ISRC and a pregap after track 1.
dc::cd::DiscLayout ninety_nine_tracks() {
    dc::cd::DiscLayout layout;
    for (int i = 0; i < 99; ++i) {
        dc::cd::BurnTrack track;
        track.sectors = 375;
        track.pregap = i == 0 ? 0 : 150;
        track.isrc = "USABC26" + std::to_string(10000 + i).substr(0, 5);
        layout.tracks.push_back(track);
    }
    layout.mcn = "0123456789012";
    return layout;
}

/// Makes the PQ file of a disc with 99 tracks.
void BM_DdpMakePq(benchmark::State& state) {
    const auto layout = ninety_nine_tracks();
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::cd::make_ddp_pq(layout));
    }
}
BENCHMARK(BM_DdpMakePq);

/// Reads the PQ file of a disc with 99 tracks.
void BM_DdpParsePq(benchmark::State& state) {
    const auto pq = dc::cd::make_ddp_pq(ninety_nine_tracks());
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::cd::parse_ddp_pq(pq));
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(pq.size()));
}
BENCHMARK(BM_DdpParsePq);

/// Writes a DDP fileset of one minute of audio with the checksum files to a temporary directory.
void BM_DdpWriteMinute(benchmark::State& state) {
    dc::cd::DiscLayout layout;
    dc::cd::BurnTrack track;
    track.sectors = 60 * 75;
    layout.tracks = {track};
    const auto audio = one_second();
    auto source = [&audio](std::span<u8> part) -> dc::Result<void> {
        for (usize i = 0; i < part.size(); i += audio.size()) {
            const usize n = std::min(audio.size(), part.size() - i);
            std::copy_n(audio.begin(), n, part.begin() + static_cast<ssize>(i));
        }
        return {};
    };
    const auto dir = std::filesystem::temp_directory_path() / "dc_cd_bench_ddp";
    for (auto _ : state) {
        if (!dc::cd::write_ddp(dir, layout, source).ok()) {
            state.SkipWithError("write_ddp failed");
            break;
        }
    }
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(60 * 75) * static_cast<s64>(dc::cd::sector_bytes));
}
BENCHMARK(BM_DdpWriteMinute)->Unit(benchmark::kMillisecond);

/// Writes 16 MiB of data to an emulated DVD+R: the WRITE commands of 32 KiB, the padding and the
/// closes. The emulated writer copies each sector, as a drive buffer does.
void BM_WriteDataDisc16MiB(benchmark::State& state) {
    constexpr dc::s64 sectors = 8192;
    std::vector<u8> block(dc::cd::data_sector_bytes * 16, 0x5A);
    for (auto _ : state) {
        auto burner = std::make_shared<dc::cd::test::BurnerState>();
        burner->profile = dc::cd::profile::dvd_plus_r;
        burner->last_lead_out = 2295104;
        auto drive = dc::cd::test::make_drive(burner);
        dc::cd::DataBurnOptions options;
        options.burn.poll_interval = std::chrono::milliseconds(0);
        auto source = [&block](std::span<u8> part) -> dc::Result<void> {
            std::copy_n(block.begin(), part.size(), part.begin());
            return {};
        };
        if (!dc::cd::write_data_disc(drive, sectors, source, options).ok()) {
            state.SkipWithError("write_data_disc failed");
            break;
        }
    }
    state.SetBytesProcessed(state.iterations() * sectors * static_cast<dc::s64>(dc::cd::data_sector_bytes));
}
BENCHMARK(BM_WriteDataDisc16MiB)->Unit(benchmark::kMillisecond);

/// Writes a two-session image of 7200 raw sectors (about 16 MiB) to an emulated CD-R: the cue sheets,
/// the WRITE commands of 26 sectors and the session closes. The emulated writer copies each sector.
void BM_WriteImageDisc(benchmark::State& state) {
    dc::cd::RawTrack audio;
    audio.end = 3600;
    dc::cd::RawTrack data;
    data.form = dc::cd::SectorForm::mode1;
    data.control = 0x04;
    data.pregap = data.start = 3600 + 11400;
    data.end = data.start + 3600;
    dc::cd::RawDiscLayout layout;
    layout.sessions.resize(2);
    layout.sessions[0].tracks = {audio};
    layout.sessions[1].tracks = {data};
    std::vector<u8> block(2352 * 26, 0x5A);
    for (auto _ : state) {
        auto burner = std::make_shared<dc::cd::test::BurnerState>();
        auto drive = dc::cd::test::make_drive(burner);
        dc::cd::ImageBurnOptions options;
        options.burn.poll_interval = std::chrono::milliseconds(0);
        auto source = [&block](dc::s32, std::span<u8> part) -> dc::Result<void> {
            std::copy_n(block.begin(), part.size(), part.begin());
            return {};
        };
        if (!dc::cd::write_image_disc(drive, layout, source, options).ok()) {
            state.SkipWithError("write_image_disc failed");
            break;
        }
    }
    state.SetBytesProcessed(state.iterations() * 7200 * 2352);
}
BENCHMARK(BM_WriteImageDisc)->Unit(benchmark::kMillisecond);

/// Finds the scramble value and decodes one block of a GameCube or Wii disc. An LG GDR drive gives about 20 MB/s.
void BM_DecodeNintendoBlock(benchmark::State& state) {
    const std::vector<u8> data(dc::cd::dvd_block_frames * 2048, 0x5A);
    const auto frames = dc::cd::test::nintendo_block(data, dc::cd::dvd_first_psn, false, 0x1234);
    std::vector<u8> out(data.size());
    for (auto _ : state) {
        if (!dc::cd::decode_nintendo_block(frames, out)) {
            state.SkipWithError("decode_nintendo_block failed");
            break;
        }
        benchmark::DoNotOptimize(out.data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(data.size()));
}
BENCHMARK(BM_DecodeNintendoBlock)->Unit(benchmark::kMicrosecond);

}  // namespace
