// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/file_bytes.hpp>
#include <deckcast/client/program_search.hpp>
#include <deckcast/client/screen_link.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <future>
#include <string>

namespace dc::client {
namespace {

/// Gives a folder for the files of the test that runs. ctest can run more than one test at the same time.
std::filesystem::path test_folder() {
    const std::string name = ::testing::UnitTest::GetInstance()->current_test_info()->name();
    return std::filesystem::temp_directory_path() / ("dc_" + name);
}

using std::chrono::milliseconds;

/// A file for the memory of a screen that does not exist yet.
class ScreenLinkFile : public ::testing::Test {
protected:
    /// Removes the file of an earlier run.
    void SetUp() override { std::filesystem::remove_all(folder_); }

    /// Removes the file.
    void TearDown() override {
        std::error_code ignored;
        std::filesystem::remove_all(folder_, ignored);
    }

    /// Makes settings that stay inside this computer.
    [[nodiscard]] ScreenLinkSettings settings(u16 port) const {
        ScreenLinkSettings s;
        s.memory = folder_ / "program.json";
        s.search_time = milliseconds(50);
        s.lost_after = milliseconds(50);
        s.network = {port, true};
        return s;
    }

    std::filesystem::path folder_{test_folder()};
};

/// A new screen shows a code also with no program, keeps its ID, and stops at once.
TEST_F(ScreenLinkFile, NewScreen) {
    std::promise<std::string> shown;
    ScreenLink link(settings(39601), {.on_code = [&shown](const std::string& code) { shown.set_value(code); }});
    link.start();
    EXPECT_TRUE(read_pairing_code(shown.get_future().get()).has_value());
    EXPECT_FALSE(link.program().has_value());
    link.report({});
    const auto begin = std::chrono::steady_clock::now();
    link.stop();
    EXPECT_LT(std::chrono::steady_clock::now() - begin, std::chrono::seconds(2));

    const std::string memory = read_text_file(folder_ / "program.json").value();
    EXPECT_NE(memory.find("device"), std::string::npos);
    std::promise<void> again;
    ScreenLink second(settings(39601), {.on_code = [&again](const std::string&) { again.set_value(); }});
    second.start();
    again.get_future().get();
    second.stop();
    EXPECT_EQ(read_text_file(folder_ / "program.json").value(), memory);
}

/// A screen with a program shows no code when the program is away. It finds the new address of the program by its key.
TEST_F(ScreenLinkFile, FindsTheNewAddress) {
    const std::string key(64, 'b');
    ASSERT_TRUE(
        write_file_atomic(folder_ / "program.json",
                          std::string_view(R"({"device":"d","url":"https://127.0.0.1:1","token":"t","server_key":")" +
                                           key + R"(","name":"Bar","server":"Vox"})"),
                          true)
            .ok());
    const auto other =
        net::LocalAnnouncer::start(to_service({"Other", "vox", std::string(64, 'c'), ""}, 3), {39602, true});
    const auto moved = net::LocalAnnouncer::start(to_service({"Vox", "vox", key, ""}, 2), {39602, true});
    ASSERT_TRUE(other.ok() && moved.ok());
    std::promise<std::string> first;
    std::promise<std::string> second;
    std::atomic<int> codes{0};
    std::atomic<int> programs{0};
    ScreenLinkSettings s = settings(39602);
    s.search_time = milliseconds(500);
    ScreenLink link(s, {.on_code = [&codes](const std::string&) { ++codes; },
                        .on_program =
                            [&](const PairedServer& program) {
                                const int count = ++programs;
                                if (count <= 2) {
                                    (count == 1 ? first : second).set_value(program.url);
                                }
                            }});
    link.start();
    EXPECT_EQ(first.get_future().get(), "https://127.0.0.1:1");
    auto found = second.get_future();
    ASSERT_EQ(found.wait_for(std::chrono::seconds(20)), std::future_status::ready);
    EXPECT_EQ(found.get(), "https://127.0.0.1:2");
    link.stop();
    EXPECT_EQ(codes, 0);
    EXPECT_NE(read_text_file(folder_ / "program.json").value().find("127.0.0.1:2"), std::string::npos);
}

}  // namespace
}  // namespace dc::client
