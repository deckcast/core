// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// dc_play: plays an audio file on the default playback device, or lists the playback devices.
//   dc_play [--low-latency] [--period <frames>] <file> [device-id]
//   dc_play --list

#include <deckcast/audio/file_reader.hpp>
#include <deckcast/audio/output.hpp>
#include <deckcast/audio/player.hpp>
#include <deckcast/base/types.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using dc::s64;
using dc::u32;

namespace {

/// Writes the usage text to stderr and gives the exit code for a usage error.
int usage() {
    std::fputs(
        "usage: dc_play [--low-latency] [--period <frames>] <file> [device-id]\n"
        "       dc_play --list\n"
        "  --low-latency      use small device buffers, as a DJ deck does (default: safe buffers)\n"
        "  --period <frames>  ask for this period size (default: the audio API selects)\n",
        stderr);
    return 2;
}

/// Writes the playback devices to stdout.
int list_devices() {
    auto devices = dc::audio::list_playback_devices();
    if (!devices) {
        std::fprintf(stderr, "dc_play: %s\n", devices.error().message.c_str());
        return 1;
    }
    for (const auto& device : devices.value()) {
        std::printf("%s %s\n    id: %s\n", device.is_default ? "*" : " ", device.name.c_str(), device.id.c_str());
    }
    return 0;
}

/// Gives a frame count as minutes and seconds.
std::string format_time(s64 frames, u32 rate) {
    const auto seconds = frames / static_cast<s64>(rate);
    char text[32];
    std::snprintf(text, sizeof(text), "%lld:%02lld", static_cast<long long>(seconds / 60),
                  static_cast<long long>(seconds % 60));
    return text;
}

}  // namespace

/// Plays the file that the arguments name, to its end.
int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--list") {
        return list_devices();
    }

    dc::audio::OutputConfig config;
    config.latency = dc::audio::Latency::safe;
    config.period_frames = 0;
    std::vector<const char*> positional;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--low-latency") {
            config.latency = dc::audio::Latency::low;
        } else if (arg == "--period" && i + 1 < argc) {
            config.period_frames = static_cast<u32>(std::strtoul(argv[++i], nullptr, 10));
        } else if (arg.starts_with("--")) {
            return usage();
        } else {
            positional.push_back(argv[i]);
        }
    }
    if (positional.empty() || positional.size() > 2) {
        return usage();
    }
    const char* file = positional[0];

    // Open the file at its own rate. The output converts the rate for the device when necessary.
    auto reader = dc::audio::open_file_reader(file, 0, 2);
    if (!reader) {
        std::fprintf(stderr, "dc_play: %s\n", reader.error().message.c_str());
        return 1;
    }
    const u32 rate = reader.value()->sample_rate();

    dc::audio::Player player(dc::audio::PlayerConfig{rate, 2, rate * 2U});
    if (auto loaded = player.load(std::move(reader).value()); !loaded) {
        std::fprintf(stderr, "dc_play: %s\n", loaded.error().message.c_str());
        return 1;
    }

    config.sample_rate = rate;
    config.channels = 2;
    if (positional.size() == 2) {
        config.device_id = positional[1];
    }
    auto output = dc::audio::AudioOutput::open(config, player);
    if (!output) {
        std::fprintf(stderr, "dc_play: %s\n", output.error().message.c_str());
        return 1;
    }
    const auto& out = *output.value();
    std::printf("Playing on %s (%s), %u Hz, period %u frames x %u (%.1f ms)\n", out.device_name().c_str(),
                out.backend_name().c_str(), static_cast<unsigned>(out.sample_rate()),
                static_cast<unsigned>(out.period_frames()), static_cast<unsigned>(out.periods()),
                1000.0 * out.period_frames() * out.periods() / out.sample_rate());

    (void)player.wait_until_buffered(std::chrono::seconds(2));
    player.play();
    if (auto started = output.value()->start(); !started) {
        std::fprintf(stderr, "dc_play: %s\n", started.error().message.c_str());
        return 1;
    }

    const std::string total = player.length() ? format_time(*player.length(), rate) : "?";
    while (!player.ended()) {
        std::printf("\r%s / %s  underruns: %llu", format_time(player.position(), rate).c_str(), total.c_str(),
                    static_cast<unsigned long long>(player.underruns()));
        std::fflush(stdout);
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    std::printf("\n");
    (void)output.value()->stop();
    if (auto error = player.last_error()) {
        std::fprintf(stderr, "dc_play: %s\n", error->message.c_str());
        return 1;
    }
    return 0;
}
