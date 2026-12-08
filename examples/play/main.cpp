// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// dc_play: plays an audio file on the default playback device, or lists the playback devices.
//   dc_play <file> [device-id]
//   dc_play --list

#include <deckcast/audio/file_reader.hpp>
#include <deckcast/audio/output.hpp>
#include <deckcast/audio/player.hpp>

#include <chrono>
#include <cstdio>
#include <string>
#include <string_view>
#include <thread>

namespace {

/// Writes the usage text to stderr and gives the exit code for a usage error.
int usage() {
    std::fputs("usage: dc_play <file> [device-id]\n       dc_play --list\n", stderr);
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
std::string format_time(std::int64_t frames, std::uint32_t rate) {
    const auto seconds = frames / static_cast<std::int64_t>(rate);
    char text[32];
    std::snprintf(text, sizeof(text), "%lld:%02lld", static_cast<long long>(seconds / 60),
                  static_cast<long long>(seconds % 60));
    return text;
}

}  // namespace

/// Plays the file that the first argument names, to its end.
int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--list") {
        return list_devices();
    }
    if (argc < 2 || argc > 3) {
        return usage();
    }

    // Open the file at its own rate. The output converts the rate for the device when necessary.
    auto reader = dc::audio::open_file_reader(argv[1], 0, 2);
    if (!reader) {
        std::fprintf(stderr, "dc_play: %s\n", reader.error().message.c_str());
        return 1;
    }
    const std::uint32_t rate = reader.value()->sample_rate();

    dc::audio::Player player(dc::audio::PlayerConfig{rate, 2, rate * 2U});
    if (auto loaded = player.load(std::move(reader).value()); !loaded) {
        std::fprintf(stderr, "dc_play: %s\n", loaded.error().message.c_str());
        return 1;
    }

    dc::audio::OutputConfig config;
    config.sample_rate = rate;
    config.channels = 2;
    if (argc == 3) {
        config.device_id = argv[2];
    }
    auto output = dc::audio::AudioOutput::open(config, player);
    if (!output) {
        std::fprintf(stderr, "dc_play: %s\n", output.error().message.c_str());
        return 1;
    }
    std::printf("Playing on %s (%s), %u Hz, period %u frames\n", output.value()->device_name().c_str(),
                output.value()->backend_name().c_str(), static_cast<unsigned>(rate),
                static_cast<unsigned>(output.value()->period_frames()));

    (void)player.wait_until_buffered(std::chrono::seconds(2));
    player.play();
    if (auto started = output.value()->start(); !started) {
        std::fprintf(stderr, "dc_play: %s\n", started.error().message.c_str());
        return 1;
    }

    const std::string total = player.length() ? format_time(*player.length(), rate) : "?";
    while (!player.ended()) {
        std::printf("\r%s / %s", format_time(player.position(), rate).c_str(), total.c_str());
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
