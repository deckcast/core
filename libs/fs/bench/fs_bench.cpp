// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/cdi.hpp>
#include <deckcast/fs/cdi_plan.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/iso_builder.hpp>
#include <deckcast/fs/sacd.hpp>

#include <deckcast/base/types.hpp>

#include <benchmark/benchmark.h>

#include <array>
#include <string>
#include <vector>

#include "../tests/iso_builder.hpp"
#include "../tests/sacd_image.hpp"

using dc::s64;
using dc::u64;
using dc::u8;

namespace {

/// Gives an image with 40 folders of 40 files each, like a disc of photos.
std::vector<u8> photo_disc() {
    std::vector<dc::fs::test::TestFolder> folders;
    std::vector<dc::fs::test::TestFile> files;
    for (int f = 0; f < 40; ++f) {
        const std::string name = "DIR" + std::to_string(f);
        folders.push_back({name, std::u16string(name.begin(), name.end())});
        for (int i = 0; i < 40; ++i) {
            const std::string file = "IMG" + std::to_string(i) + ".JPG";
            files.push_back(
                {name, file + ";1", std::u16string(file.begin(), file.end()), std::vector<u8>(64, 1), 0, false});
        }
    }
    return dc::fs::test::build_iso(folders, files);
}

/// Opens the volume and walks all folders. Explore and the image browser do this for each disc.
void BM_IsoWalk(benchmark::State& state) {
    dc::fs::MemorySource source(photo_disc(), 2048);
    s64 entries = 0;
    for (auto _ : state) {
        auto volume = dc::fs::open_iso9660(source);
        (void)volume.value().walk([&](const std::string&, const dc::fs::Entry&) {
            ++entries;
            return true;
        });
    }
    state.SetItemsProcessed(entries);
}
BENCHMARK(BM_IsoWalk);

/// Reads a file of 8 MiB in 64 KiB parts, as an extract does.
void BM_IsoRead(benchmark::State& state) {
    std::vector<dc::fs::test::TestFile> files;
    files.push_back({"", "BIG.BIN;1", u"big.bin", std::vector<u8>(8u << 20, 7), 0, false});
    dc::fs::MemorySource source(dc::fs::test::build_iso({}, files), 2048);
    auto volume = dc::fs::open_iso9660(source).value();
    const auto big = volume.find("/big.bin").value();
    std::vector<u8> buffer(64 << 10);
    for (auto _ : state) {
        for (u64 at = 0; at < big.size; at += buffer.size()) {
            benchmark::DoNotOptimize(volume.read(big, at, buffer).value());
        }
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(big.size));
}
BENCHMARK(BM_IsoRead);

/// Builds a volume with 1600 small files in 40 folders and both trees, as Create › Data disc does for a disc of
/// photos. The time is mostly the names, the sort and the folder records.
void BM_IsoBuildManyFiles(benchmark::State& state) {
    const dc::fs::DateTime when{2026, 12, 12, 3, 20, 0, 0};
    const auto reader = dc::fs::bytes_reader(std::vector<dc::u8>(64, 1));
    for (auto _ : state) {
        dc::fs::IsoBuilder b;
        for (int f = 0; f < 40; ++f) {
            for (int i = 0; i < 40; ++i) {
                (void)b.add_file("/Folder " + std::to_string(f) + "/Photo " + std::to_string(i) + ".jpg", 64, when,
                                 reader);
            }
        }
        dc::fs::MemorySink sink(2048);
        benchmark::DoNotOptimize(b.build(sink, {}).value().blocks);
    }
    state.SetItemsProcessed(state.iterations() * 1600);
}
BENCHMARK(BM_IsoBuildManyFiles);

/// Builds a volume with one file of 8 MiB, to measure the copy of file data into the sink.
void BM_IsoBuildData(benchmark::State& state) {
    const auto reader = dc::fs::bytes_reader(std::vector<dc::u8>(8U << 20, 7));
    for (auto _ : state) {
        dc::fs::IsoBuilder b;
        (void)b.add_file("/big.bin", 8U << 20, {}, reader);
        dc::fs::MemorySink sink(2048);
        benchmark::DoNotOptimize(b.build(sink, {}).value().blocks);
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(8U << 20));
}
BENCHMARK(BM_IsoBuildData);

/// Reads a stereo SACD track of 10 seconds (750 frames, 6.7 MiB of DSD) from an image in memory. Copy and Explore do
/// this for each track of an SACD image.
void BM_SacdReadTrack(benchmark::State& state) {
    dc::fs::test::SacdTestDisc d;
    d.tracks = {dc::fs::test::SacdTestTrack{750, "Ten seconds", "", ""}};
    dc::fs::MemorySource src(dc::fs::test::build_sacd(d), 2048);
    const dc::fs::SacdDisc disc = dc::fs::read_sacd(src).value();
    const dc::fs::SacdArea& area = *disc.stereo;
    for (auto _ : state) {
        auto audio = dc::fs::read_sacd_track(src, disc, area, area.tracks[0]);
        benchmark::DoNotOptimize(audio.value().samples);
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(750U * 2U * dc::fs::kSacdFrameBytes));
}
BENCHMARK(BM_SacdReadTrack);

}  // namespace

/// Computes the EDC of one Form 2 sector. The builder and the sector check do this for each sector.
void BM_CdiEdc(benchmark::State& state) {
    std::vector<u8> bytes(2332, 0x5A);
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::fs::cdi_edc(bytes));
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(bytes.size()));
}
BENCHMARK(BM_CdiEdc);

/// Writes one complete Form 1 sector with its EDC and its P and Q parity.
void BM_CdiEncodeForm1(benchmark::State& state) {
    std::vector<u8> data(2048);
    for (dc::usize i = 0; i < data.size(); ++i) {
        data[i] = static_cast<u8>(i * 7);
    }
    std::array<u8, dc::fs::kCdiRawSector> out{};
    dc::u32 lbn = 0;
    for (auto _ : state) {
        dc::fs::cdi_encode_sector(lbn++, dc::fs::CdiSubheader{0, 0, dc::fs::cdi_submode::data, 0}, data, out);
        benchmark::DoNotOptimize(out.data());
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_CdiEncodeForm1);

/// Checks one Form 1 sector, as Copy and Explore do for each sector of a CD-i image.
void BM_CdiCheckForm1(benchmark::State& state) {
    std::array<u8, dc::fs::kCdiRawSector> s{};
    dc::fs::cdi_encode_sector(500, dc::fs::CdiSubheader{0, 0, dc::fs::cdi_submode::data, 0}, std::vector<u8>(2048, 3),
                              s);
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::fs::cdi_check_sector(500, s));
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_CdiCheckForm1);

/// Builds a title with 20 files of 64 KiB and a real-time file of 4500 sectors (one minute).
void BM_CdiBuild(benchmark::State& state) {
    for (auto _ : state) {
        dc::fs::CdiBuilder b;
        for (int i = 0; i < 20; ++i) {
            (void)b.add_file("/DATA/file" + std::to_string(i), 65536, {},
                             dc::fs::bytes_reader(std::vector<u8>(65536, 1)));
        }
        dc::fs::CdiRealtimeFile rt;
        for (int i = 0; i < 4500; ++i) {
            rt.subheaders.push_back(dc::fs::CdiSubheader{0, 0, 0x62, 0x05});
            rt.data.emplace_back(2324, static_cast<u8>(i));
        }
        (void)b.add_realtime_file("/DATA/movie.rtf", std::move(rt), 1, {});
        dc::fs::MemorySink sink(dc::fs::kCdiRawSector);
        auto r = b.build(sink, dc::fs::CdiBuildOptions{});
        benchmark::DoNotOptimize(r.ok());
        state.SetItemsProcessed(state.items_processed() + r.value().blocks);
    }
}
BENCHMARK(BM_CdiBuild)->Unit(benchmark::kMillisecond);

/// Plans one minute of level B stereo audio (one sector in 4) with a DYUV picture every second.
void BM_CdiPlanRecord(benchmark::State& state) {
    dc::fs::CdiAudioStream a;
    a.coding = 0x01;
    a.interleave = 4;
    a.sectors.assign(4500 / 4, std::vector<u8>(2304, 1));
    const std::vector<dc::fs::CdiAudioStream> audio{a};
    std::vector<dc::fs::CdiPayload> pictures(60);
    for (dc::u32 i = 0; i < pictures.size(); ++i) {
        pictures[i].kind = dc::fs::CdiPayloadKind::video;
        pictures[i].form2 = true;
        pictures[i].deadline = (i + 1) * 75;
        pictures[i].bytes.assign(384 * 280, static_cast<u8>(i));
    }
    for (auto _ : state) {
        auto plan = dc::fs::plan_cdi_record(audio, pictures);
        benchmark::DoNotOptimize(plan.ok());
        state.SetItemsProcessed(state.items_processed() + static_cast<s64>(plan.value().record.subheaders.size()));
    }
}
BENCHMARK(BM_CdiPlanRecord)->Unit(benchmark::kMillisecond);
