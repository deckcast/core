// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/drives.hpp>
#include <deckcast/base/types.hpp>

#include <benchmark/benchmark.h>

#include <string>
#include <vector>

using dc::s64;

namespace {

/// Gives the text of a mountinfo file with 60 mounts: system mounts, snaps and four USB drives.
std::string busy_mountinfo() {
    std::string text;
    for (int i = 0; i < 40; ++i) {
        text += std::to_string(100 + i) + " 22 0:" + std::to_string(i) + " / /sys/fs/x" + std::to_string(i) +
                " rw shared:1 - tmpfs tmpfs rw\n";
    }
    for (int i = 0; i < 16; ++i) {
        text += std::to_string(200 + i) + " 22 7:" + std::to_string(i) + " / /snap/app/" + std::to_string(i) +
                " ro shared:2 - squashfs /dev/loop" + std::to_string(i) + " ro\n";
    }
    for (int i = 0; i < 4; ++i) {
        text += std::to_string(300 + i) + " 22 8:" + std::to_string(17 + 16 * i) + " / /media/dj/DJ\\040STICK" +
                std::to_string(i) + " rw,nosuid shared:3 - exfat /dev/sd" + std::string(1, static_cast<char>('b' + i)) +
                "1 rw\n";
    }
    return text;
}

}  // namespace

/// Parses a mount table. The drive watcher does this each second on Linux.
void BM_ParseMountinfo(benchmark::State& state) {
    const std::string text = busy_mountinfo();
    for (auto _ : state) {
        auto drives = dc::parse_mountinfo(text);
        benchmark::DoNotOptimize(drives);
    }
    state.SetBytesProcessed(static_cast<s64>(state.iterations()) * static_cast<s64>(text.size()));
}
BENCHMARK(BM_ParseMountinfo);

/// Compares two lists of 26 drives with one change. The drive watcher does this at each read.
void BM_DiffDrives(benchmark::State& state) {
    std::vector<dc::Drive> before;
    for (int i = 0; i < 26; ++i) {
        dc::Drive d;
        d.root = std::string(1, static_cast<char>('A' + i)) + ":\\";
        d.device = "\\\\?\\Volume{" + std::to_string(i) + "}\\";
        d.volume_id = "ABCD-" + std::to_string(1000 + i);
        before.push_back(d);
    }
    auto after = before;
    after[5].volume_id = "FFFF-0000";
    for (auto _ : state) {
        auto changes = dc::diff_drives(before, after);
        benchmark::DoNotOptimize(changes);
    }
}
BENCHMARK(BM_DiffDrives);
