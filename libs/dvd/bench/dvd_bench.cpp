// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dvd/audio_ts.hpp>
#include <deckcast/dvd/check.hpp>
#include <deckcast/dvd/ifo.hpp>
#include <deckcast/dvd/navigation.hpp>
#include <deckcast/dvd/program_stream.hpp>
#include <deckcast/dvd/project_file.hpp>
#include <deckcast/dvd/script_text.hpp>
#include <deckcast/dvd/subpicture.hpp>
#include <deckcast/dvd/vob.hpp>

#include "../tests/synthetic_stream.hpp"

#include <benchmark/benchmark.h>

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace dvd = dc::dvd;

namespace {

/// Makes a large project: 99 titles with 99 chapters, and 20 menus of 36 buttons.
dvd::Project large_project() {
    auto p = dvd::new_project("Bench", dvd::VideoStandard::ntsc, dvd::Aspect::standard);
    for (int t = 0; t < 99; ++t) {
        const auto id = dvd::add_video_title(p, "Title " + std::to_string(t), "clip.mp4");
        for (int c = 1; c < 99; ++c) {
            dvd::add_chapter(p, id, c * 2 * dvd::kTicksPerSecond);
        }
    }
    for (int m = 0; m < 20; ++m) {
        dvd::Menu menu;
        menu.id = p.new_id();
        menu.name = "Menu " + std::to_string(m);
        for (int b = 0; b < 36; ++b) {
            const double x = 0.1 + 0.13 * (b % 6);
            const double y = 0.1 + 0.13 * (b / 6);
            menu.pages[0].items.push_back(
                {p.new_id(),
                 {x, y, x + 0.1, y + 0.1},
                 dvd::ButtonItem{
                     "B", {}, {}, {dvd::LinkKind::title, p.titles[static_cast<dc::usize>(b)].id, 0, 0}, {}}});
        }
        p.menus.push_back(menu);
    }
    return p;
}

/// Measures the rules check of a large project (the editor runs it after each change).
void BM_CheckProject(benchmark::State& state) {
    const auto p = large_project();
    for (auto _ : state) {
        benchmark::DoNotOptimize(dvd::check_project(p));
    }
}
BENCHMARK(BM_CheckProject);

/// Measures the JSON write and read of a large project (each save and open).
void BM_ProjectJsonRoundTrip(benchmark::State& state) {
    const auto p = large_project();
    for (auto _ : state) {
        auto back = dvd::project_from_json(dvd::project_to_json(p));
        benchmark::DoNotOptimize(back);
    }
}
BENCHMARK(BM_ProjectJsonRoundTrip);

/// Gives the text of a script with the most commands: assignments and conditional jumps in turn.
std::string long_script_text() {
    std::string text;
    for (dc::usize i = 0; i < dvd::kMaxScriptCommands / 2; ++i) {
        text += "r" + std::to_string(i % 14) + " += " + std::to_string(i) + "\n";
        text += "if r" + std::to_string(i % 14) + " == 65535 go title 1\n";
    }
    return text;
}

/// Measures the parse of the longest script (the text view parses it after each key).
void BM_ParseScript(benchmark::State& state) {
    const auto text = long_script_text();
    for (auto _ : state) {
        auto commands = dvd::parse_script(text);
        benchmark::DoNotOptimize(commands);
    }
}
BENCHMARK(BM_ParseScript);

/// Measures the preview player as it runs the longest script from a button.
void BM_RunScript(benchmark::State& state) {
    auto p = dvd::new_project("Bench", dvd::VideoStandard::ntsc, dvd::Aspect::standard);
    dvd::add_video_title(p, "Film", "film.mp4");
    const auto id = dvd::add_script(p, "Long");
    p.find_script(id)->commands = dvd::parse_script(long_script_text()).value();
    dvd::Player player(p);
    player.start();
    for (auto _ : state) {
        player.follow({dvd::LinkKind::script, id, 0, 0});
        auto registers = player.registers();
        benchmark::DoNotOptimize(registers);
    }
}
BENCHMARK(BM_RunScript);

/// Measures the scan of a program stream of 2000 VOBUs (about 33 minutes of NTSC video in 34000 sectors). The
/// authoring scans each title once before it writes the disc.
void BM_ScanProgramStream(benchmark::State& state) {
    const auto bytes = dvd::synthetic::make_stream(2000, 15, 3003);
    for (auto _ : state) {
        auto scan = dvd::scan_program_stream(bytes, 3003);
        benchmark::DoNotOptimize(scan);
    }
    state.SetBytesProcessed(static_cast<int64_t>(state.iterations()) * static_cast<int64_t>(bytes.size()));
}
BENCHMARK(BM_ScanProgramStream);

/// Measures the search pointers and the PCI and DSI of each NAV pack of a 2000-VOBU title (the write of a title).
void BM_FillNavPacks(benchmark::State& state) {
    const auto bytes = dvd::synthetic::make_stream(2000, 15, 3003);
    const auto scan = dvd::scan_program_stream(bytes, 3003);
    const auto& units = scan.value().units;
    std::vector<dc::u32> starts;
    for (const auto& u : units) {
        starts.push_back(static_cast<dc::u32>(u.first_sector));
    }
    std::vector<dc::u8> packs(units.size() * dvd::kSectorSize);
    for (dc::usize i = 0; i < units.size(); ++i) {
        std::memcpy(packs.data() + i * dvd::kSectorSize, bytes.data() + units[i].first_sector * dvd::kSectorSize,
                    dvd::kSectorSize);
    }
    for (auto _ : state) {
        for (dc::usize i = 0; i < units.size(); ++i) {
            dvd::NavPackData data;
            data.lbn = starts[i];
            data.unit = &units[i];
            data.vob_end_pts = units.back().end_pts;
            data.vob_start_pts = units.front().start_pts;
            data.last_in_stream = i + 1 == units.size();
            data.search = dvd::vobu_search_pointers(units, starts, i, 0, units.size() - 1);
            auto ok = dvd::fill_nav_pack(packs.data() + i * dvd::kSectorSize, data);
            benchmark::DoNotOptimize(ok);
        }
    }
    state.SetItemsProcessed(static_cast<int64_t>(state.iterations()) * static_cast<int64_t>(units.size()));
}
BENCHMARK(BM_FillNavPacks);

/// Measures the run-length code of a full-frame menu highlight with 36 framed buttons.
void BM_EncodeSubpicture(benchmark::State& state) {
    dvd::SubpictureImage image(720, 480);
    for (dc::u32 b = 0; b < 36; ++b) {
        const dc::u32 x = 72 + 96 * (b % 6);
        const dc::u32 y = 48 + 64 * (b / 6);
        image.fill(x, y, x + 80, y + 48, 1);
        image.frame(x, y, x + 80, y + 48, 2, 2);
    }
    const dvd::SubpictureColors colors{{0, 1, 2, 3}, {0, 15, 15, 15}};
    for (auto _ : state) {
        auto unit = dvd::encode_subpicture(image, colors);
        benchmark::DoNotOptimize(unit);
    }
}
BENCHMARK(BM_EncodeSubpicture);

/// Reads a title set IFO with 99 titles of 99 chapters and their cells (the import of a large disc).
void BM_ReadTitleSetIfo(benchmark::State& state) {
    dvd::TitleSetIfo vts;
    for (dc::u16 t = 1; t <= 99; ++t) {
        dvd::IfoPgc pgc;
        pgc.category = (0x80U | t) << 24;
        std::vector<std::array<dc::u16, 2>> chapters;
        for (dc::u16 c = 1; c <= 99; ++c) {
            pgc.programs.push_back(static_cast<dc::u8>(c > 255 ? 255 : c));
            dvd::IfoCell cell;
            cell.frames = 300;
            cell.first_sector = 1000U * c;
            cell.last_sector = 1000U * c + 999;
            cell.cell_id = static_cast<dc::u8>(c);
            pgc.cells.push_back(cell);
            chapters.push_back({t, c});
            vts.title_cells.push_back({1, static_cast<dc::u8>(c), 1000U * c, 1000U * c + 999});
        }
        vts.title_pgcs.push_back(pgc);
        vts.chapters.push_back(chapters);
    }
    const auto bytes = dvd::write_title_set_ifo(vts);
    for (auto _ : state) {
        auto read = dvd::read_title_set_ifo(bytes);
        benchmark::DoNotOptimize(read);
    }
}
BENCHMARK(BM_ReadTitleSetIfo);

/// Measures the packs of 1 MB of audio in private stream 1 with a 4-byte sub-stream header.
void BM_PrivateStreamPacks(benchmark::State& state) {
    const std::vector<std::uint8_t> payload(1 << 20, 0x5a);
    dvd::PrivatePackOptions options;
    options.substream_header = {0xa0, 0, 0, 0};
    options.pts = 0;
    options.mux_rate = 25200;
    for (auto _ : state) {
        auto packs = dvd::private_stream_packs(payload, options);
        benchmark::DoNotOptimize(packs.data());
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * static_cast<std::int64_t>(payload.size()));
}
BENCHMARK(BM_PrivateStreamPacks);

/// Measures the AUDIO_TS writer with 10 s of 24-bit stereo audio at 96 kHz in two tracks: the sample packing, the
/// packs and the IFO files.
void BM_WriteAudioTs(benchmark::State& state) {
    const auto dir = std::filesystem::temp_directory_path() / "dc_dvd_bench_audio_ts";
    const std::vector<dvd::DvdAudioGroup> groups{{{96'000, 24, 2}, {{480'000, "a"}, {480'000, "b"}}}};
    /// Fills the samples with a ramp.
    const dvd::DvdAudioReadFn read = [](dc::usize, dc::usize, std::span<dc::s32> out) -> dc::Result<void> {
        for (dc::usize i = 0; i < out.size(); ++i) {
            out[i] = static_cast<dc::s32>(i * 4099 % 16'777'216) - 8'388'608;
        }
        return {};
    };
    for (auto _ : state) {
        auto report = dvd::write_audio_ts(dir, groups, read);
        benchmark::DoNotOptimize(report);
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * 960'000 * 6);
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}
BENCHMARK(BM_WriteAudioTs);

/// Measures the AUDIO_TS writer with 10 s of 5.1 audio (L R C at 96 kHz 24 bits, LFE Ls Rs at 48 kHz 16 bits): the
/// packing of the two channel groups.
void BM_WriteAudioTsSurround(benchmark::State& state) {
    const auto dir = std::filesystem::temp_directory_path() / "dc_dvd_bench_audio_ts_surround";
    dvd::DvdAudioFormat format{96'000, 24, 6, 17, 48'000, 16};
    const std::vector<dvd::DvdAudioGroup> groups{{format, {{480'000, "a"}, {480'000, "b"}}}};
    /// Fills the samples with a ramp in the 16-bit range.
    const dvd::DvdAudioReadFn read = [](dc::usize, dc::usize, std::span<dc::s32> out) -> dc::Result<void> {
        for (dc::usize i = 0; i < out.size(); ++i) {
            out[i] = static_cast<dc::s32>(i * 4099 % 65'536) - 32'768;
        }
        return {};
    };
    for (auto _ : state) {
        auto report = dvd::write_audio_ts(dir, groups, read);
        benchmark::DoNotOptimize(report);
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * 9'216'000 / 8 * 10);
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}
BENCHMARK(BM_WriteAudioTsSurround);

}  // namespace
