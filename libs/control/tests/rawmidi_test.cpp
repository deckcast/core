// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>

#include "platform/linux/rawmidi.hpp"

#include <gtest/gtest.h>

#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

using dc::u8;

namespace {

using dc::control::MidiPort;
using dc::control::PortDirection;

/// A temporary folder with a device folder and a card information folder.
class RawMidiTest : public ::testing::Test {
protected:
    /// Makes the folders.
    void SetUp() override {
        root_ =
            std::filesystem::temp_directory_path() / ("dc_rawmidi_" + std::to_string(::getpid()) + "_" +
                                                      ::testing::UnitTest::GetInstance()->current_test_info()->name());
        std::filesystem::remove_all(root_);
        std::filesystem::create_directories(root_ / "dev");
        std::filesystem::create_directories(root_ / "proc" / "card1");
    }

    /// Removes the folders.
    void TearDown() override { std::filesystem::remove_all(root_); }

    /// Writes a text file.
    static void write(const std::filesystem::path& path, const std::string& text) { std::ofstream(path) << text; }

    std::filesystem::path root_;
};

/// The back end lists the device files with the names and the directions of the card
/// information, in the order of the cards.
TEST_F(RawMidiTest, Ports) {
    write(root_ / "dev" / "midiC1D0", "");
    write(root_ / "dev" / "midiC0D0", "");
    write(root_ / "dev" / "pcmC0D0p", "");
    write(root_ / "proc" / "card1" / "midi0", "Example DJ\n\nInput 0\n  Rx bytes     : 0\n");
    auto backend = dc::control::detail::make_rawmidi_backend(root_ / "dev", root_ / "proc");
    auto ports = backend->ports();
    ASSERT_TRUE(ports.ok());
    const std::vector<MidiPort> expected = {{"rawmidi:midiC0D0", "MIDI 0-0", PortDirection::input},
                                            {"rawmidi:midiC0D0", "MIDI 0-0", PortDirection::output},
                                            {"rawmidi:midiC1D0", "Example DJ", PortDirection::input}};
    EXPECT_EQ(ports.value(), expected);
    write(root_ / "proc" / "card1" / "midi0", "");
    write(root_ / "proc" / "card1" / "id", "ExampleDJ\n");
    EXPECT_EQ(backend->ports().value()[2].name, "ExampleDJ");
    auto none = dc::control::detail::make_rawmidi_backend(root_ / "missing", root_ / "proc");
    EXPECT_TRUE(none->ports().value().empty());
    EXPECT_EQ(backend->open_input({"rawmidi:../x", "x", PortDirection::input}, nullptr).error().code,
              dc::ErrorCode::invalid_argument);
    EXPECT_EQ(backend->open_output({"rawmidi:midiC9D9", "x", PortDirection::output}).error().code,
              dc::ErrorCode::not_found);
}

/// Bytes written to the output come to the receiver of the input. A FIFO stands in for the
/// device file.
TEST_F(RawMidiTest, ReadAndWrite) {
    const auto fifo = root_ / "dev" / "midiC0D0";
    ASSERT_EQ(::mkfifo(fifo.c_str(), 0600), 0);
    auto backend = dc::control::detail::make_rawmidi_backend(root_ / "dev", root_ / "proc");
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<u8> received;
    const MidiPort in{"rawmidi:midiC0D0", "MIDI 0-0", PortDirection::input};
    const MidiPort out{"rawmidi:midiC0D0", "MIDI 0-0", PortDirection::output};
    auto input = backend->open_input(in, [&](std::span<const u8> bytes) {
        std::lock_guard lock(mutex);
        received.insert(received.end(), bytes.begin(), bytes.end());
        changed.notify_all();
    });
    ASSERT_TRUE(input.ok()) << input.error().message;
    auto output = backend->open_output(out);
    ASSERT_TRUE(output.ok()) << output.error().message;
    const std::vector<u8> bytes = {0x90, 60, 100, 0xF0, 1, 2, 0xF7};
    ASSERT_TRUE(output.value()->send(bytes).ok());
    {
        std::unique_lock lock(mutex);
        changed.wait_for(lock, std::chrono::seconds(5), [&] { return received.size() >= bytes.size(); });
    }
    EXPECT_EQ(received, bytes);
    EXPECT_TRUE(input.value()->alive());
    EXPECT_EQ(input.value()->send(bytes).error().code, dc::ErrorCode::unsupported);
    // Closing the only writer ends the input, as the removal of a device does.
    output.value().reset();
    for (int i = 0; i < 500 && input.value()->alive(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    EXPECT_FALSE(input.value()->alive());
    input.value().reset();
}

}  // namespace
