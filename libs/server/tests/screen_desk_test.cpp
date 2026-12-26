// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/file_bytes.hpp>
#include <deckcast/client/karaoke_layout.hpp>
#include <deckcast/client/screen_link.hpp>
#include <deckcast/net/http.hpp>
#include <deckcast/server/certificate.hpp>
#include <deckcast/server/screen_desk.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "live_api.hpp"

namespace dc::server {
namespace {

/// Gives a folder for the files of the test that runs. ctest can run more than one test at the same time.
std::filesystem::path test_folder() {
    const std::string name = ::testing::UnitTest::GetInstance()->current_test_info()->name();
    return std::filesystem::temp_directory_path() / ("dc_screens_" + name);
}

/// Makes a layout with one text.
client::ScreenLayout text_layout(const std::string& title) {
    return {0, {{{}, client::TextContent{title, ""}}}};
}

/// Gives the title of a layout from text_layout().
std::string title_of(const client::ScreenLayout& layout) {
    return layout.zones.size() == 1 ? std::get<client::TextContent>(layout.zones[0].content).title : "";
}

/// Waits up to 10 seconds for a condition.
bool wait_until(const std::function<bool()>& condition) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!condition()) {
        if (std::chrono::steady_clock::now() > end) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
}

/// A desk with its database and a folder.
class Screens : public ::testing::Test {
protected:
    /// Makes an empty folder.
    void SetUp() override {
        std::filesystem::remove_all(folder_);
        std::filesystem::create_directories(folder_);
    }

    /// Removes the folder.
    void TearDown() override {
        std::error_code ignored;
        std::filesystem::remove_all(folder_, ignored);
    }

    std::filesystem::path folder_{test_folder()};
    test::TestTokens tokens_;  ///< The database.
};

/// The tests with no network. The desk has the key "key".
class ScreensLocal : public Screens {
protected:
    /// Starts the server.
    void SetUp() override {
        Screens::SetUp();
        // The program has tokens of its own, which must not get in the way of the screens.
        Api api = test::sample_api(tokens_);
        desk_.add_to(api);
        server_ = std::make_unique<LocalServer>(std::move(api));
        ASSERT_TRUE(server_->start().ok());
    }

    /// Connects to a live route.
    std::shared_ptr<LiveSession> connect(std::string_view path, const std::shared_ptr<test::FakeTransport>& transport,
                                         const std::string& token = {}) {
        return server_->live_opened(test::request("GET", std::string(path), token), transport);
    }

    /// Pairs a screen and gives its token and its ID.
    std::pair<std::string, s64> pair(const std::string& name) {
        const auto transport = std::make_shared<test::FakeTransport>();
        const auto session = connect("/api/v1/pair", transport);
        client::PairingHello hello{"device", "New", "nonce", ""};
        hello.proof = client::PairingKey::make("AAAA2222", hello.nonce).value().proof(hello, "key");
        server_->live_message(session, client::to_message(hello));
        EXPECT_TRUE(wait_until([&] { return !desk_.waiting().empty(); }));
        const auto id = desk_.pair("aaaa-2222", name);
        EXPECT_TRUE(id.ok()) << id.error().message;
        const auto reply = client::read_pairing_reply(transport->sent.wait(1).at(0));
        server_->live_ended(session);
        return {reply.value().token, id.value_or(0)};
    }

    /// Reads a layout that the desk sent.
    static std::string title_in(const std::string& message) {
        const auto read = client::read_screen_message(message);
        const auto* layout = read ? std::get_if<client::ScreenLayout>(&read.value()) : nullptr;
        return layout != nullptr ? title_of(*layout) : "no layout";
    }

    ScreenDesk desk_{{"Vox on BAR-PC", "vox", "key"}, connections_of(*tokens_.pool)};
    std::unique_ptr<LocalServer> server_;
};

/// A screen gets the newest layout and the song when it connects, and each change after it.
TEST_F(ScreensLocal, ShowsTheNewestLayout) {
    const auto [token, id] = pair("Bar");
    EXPECT_TRUE(token.starts_with("vox-screen_"));
    desk_.show_all(text_layout("All"));
    desk_.set_song({1.5, 100, 1.0});
    const auto bar = std::make_shared<test::FakeTransport>();
    const auto session = connect(client::screen_live_path, bar, token);
    EXPECT_EQ(title_in(bar->sent.wait(2).at(0)), "All");
    EXPECT_EQ(client::read_screen_message(bar->sent.wait(2).at(1)).value(),
              client::ScreenMessage(client::SongTime{1.5, 100, 1.0}));

    const u64 number = desk_.show(id, text_layout("Bar only"));
    EXPECT_EQ(title_in(bar->sent.wait(3).at(2)), "Bar only");
    auto screens = desk_.screens().value();
    ASSERT_EQ(screens.size(), 1U);
    EXPECT_TRUE(screens[0].online);
    EXPECT_FALSE(screens[0].current);
    client::ScreenState state;
    state.layout = number;
    state.temperature = 61.0;
    server_->live_message(session, "not a state");
    server_->live_message(session, client::to_message(state));
    ASSERT_TRUE(wait_until([&] { return desk_.screens().value().at(0).current; }));
    EXPECT_EQ(desk_.screens().value().at(0).state->temperature, 61.0);

    // A second connection of the same screen replaces the first one, and the end of the first one changes nothing.
    const auto again = std::make_shared<test::FakeTransport>();
    const auto second = connect(client::screen_live_path, again, token);
    EXPECT_EQ(title_in(again->sent.wait(2).at(0)), "Bar only");
    EXPECT_EQ(bar->closed.wait(1).size(), 1U);
    server_->live_ended(session);
    EXPECT_TRUE(desk_.screens().value().at(0).online);
    server_->live_ended(second);
    EXPECT_TRUE(wait_until([&] { return !desk_.screens().value().at(0).online; }));
}

/// A screen that is removed must pair again. A new screen with a known name takes the place and the layout of the old
/// one.
TEST_F(ScreensLocal, RemovesAndReplaces) {
    const auto [old_token, old_id] = pair("Bar");
    desk_.show(old_id, text_layout("Bar only"));
    const auto old_screen = std::make_shared<test::FakeTransport>();
    const auto old_session = connect(client::screen_live_path, old_screen, old_token);
    (void)old_screen->sent.wait(1);
    const auto [token, id] = pair("Bar");
    EXPECT_NE(id, old_id);
    EXPECT_EQ(old_screen->closed.wait(1), std::vector<std::string>{"4401"});
    ASSERT_EQ(desk_.screens().value().size(), 1U);
    const auto screen = std::make_shared<test::FakeTransport>();
    const auto session = connect(client::screen_live_path, screen, token);
    EXPECT_EQ(title_in(screen->sent.wait(1).at(0)), "Bar only");

    ASSERT_TRUE(desk_.remove(id).ok());
    EXPECT_EQ(screen->closed.wait(1), std::vector<std::string>{"4401"});
    EXPECT_TRUE(desk_.screens().value().empty());
    EXPECT_FALSE(desk_.remove(999).ok());
    const auto refused = std::make_shared<test::FakeTransport>();
    const auto last = connect(client::screen_live_path, refused, token);
    EXPECT_EQ(refused->closed.wait(1), std::vector<std::string>{"4401"});
    EXPECT_EQ(desk_.pair("AAAA-2222", "").error().code, ErrorCode::invalid_argument);
}

/// Only a paired screen reads a file, and only a file that the program shares and that did not change.
TEST_F(ScreensLocal, SharesFiles) {
    const auto file = folder_ / "Song one.cdg";
    ASSERT_TRUE(write_file_atomic(file, std::string_view("graphics")).ok());
    const auto media = desk_.share_file(file);
    ASSERT_TRUE(media.ok()) << media.error().message;
    EXPECT_TRUE(client::is_permitted(media.value()));
    EXPECT_TRUE(media.value().value.ends_with(".cdg"));
    EXPECT_EQ(desk_.share_file(file).value(), media.value());
    EXPECT_FALSE(desk_.share_file(folder_ / "none.mp4").ok());

    const auto [token, id] = pair("Bar");
    const std::string path = std::string(client::screen_files_path) + media.value().value;
    const HttpReply reply = server_->send(test::request("GET", path, token));
    EXPECT_EQ(reply.status, 200);
    EXPECT_EQ(reply.file->path, file);
    EXPECT_EQ(server_->send(test::request("GET", path)).status, 401);
    EXPECT_EQ(server_->send(test::request("GET", path, tokens_.admin)).status, 403);
    EXPECT_EQ(
        server_->send(test::request("GET", std::string(client::screen_files_path) + "Song%20one.cdg", token)).status,
        404);
    ASSERT_TRUE(write_file_atomic(file, std::string_view("changed graphics")).ok());
    EXPECT_EQ(server_->send(test::request("GET", path, token)).status, 404);
}

/// The complete way over an encrypted connection: the screen finds the program, a person types the code, the screen
/// shows the layouts and copies a file, and it shows a new code after its removal.
TEST_F(Screens, OverTheNetwork) {
    if (!has_web_server()) {
        GTEST_SKIP() << "This build has no web server.";
    }
    ServerOptions options;
    ASSERT_TRUE(use_own_certificate(options.settings, folder_ / "server", "Vox").ok());
    const std::string key = key_fingerprint(options.settings.tls_cert).value();
    ScreenDesk desk({"Vox on BAR-PC", "vox", key}, connections_of(*tokens_.pool));
    Api api;
    desk.add_to(api);
    auto made = make_web_server(std::move(api), std::move(options));
    if (!made && made.error().code == ErrorCode::unsupported) {
        GTEST_SKIP() << made.error().message;  // The Drogon package of Debian and Ubuntu has no TLS.
    }
    ASSERT_TRUE(made.ok()) << made.error().message;
    HttpServer& server = *made.value();
    if (const auto started = server.start(); !started) {
        GTEST_SKIP() << started.error().message;  // A process can have only one web server.
    }
    const net::LocalNetwork network{39611, true};
    ASSERT_TRUE(desk.announce(server.port(), network).ok());
    desk.show_all(text_layout("Welcome"));

    client::ScreenLinkSettings settings;
    settings.memory = folder_ / "screen" / "program.json";
    settings.search_time = std::chrono::milliseconds(200);
    settings.search_every = std::chrono::milliseconds(500);
    settings.waits = {std::chrono::milliseconds(20), std::chrono::milliseconds(100)};
    settings.network = network;
    test::Lines codes;
    test::Lines layouts;
    test::Lines songs;
    client::ScreenLinkEvents events;
    events.on_code = [&codes](const std::string& code) { codes.add(code); };
    events.on_layout = [&layouts](const client::ScreenLayout& layout) { layouts.add(title_of(layout)); };
    events.on_song = [&songs](const client::SongTime& song) { songs.add(std::to_string(song.at_ns)); };
    auto screen = std::make_unique<client::ScreenLink>(settings, events);
    client::ScreenState state;
    state.layout = 1;
    screen->report(state);
    screen->start();
    const std::string code = codes.wait(1).at(0);
    ASSERT_TRUE(wait_until([&] { return desk.waiting().size() == 1; }));
    const auto id = desk.pair(code, "Bar");
    ASSERT_TRUE(id.ok()) << id.error().message;
    ASSERT_EQ(layouts.wait(1), std::vector<std::string>{"Welcome"});
    // The report from before the connection arrives after it.
    ASSERT_TRUE(wait_until([&] { return desk.screens().value().at(0).current; }));

    const s64 now = live_time_ns();
    desk.set_song({0.0, now, 1.0});
    EXPECT_EQ(songs.wait(1).at(0), std::to_string(now));
    EXPECT_LT(std::abs(screen->clock() - live_time_ns()), 20'000'000);

    // The screen copies a file with the key and the token of the pairing.
    ASSERT_TRUE(write_file_atomic(folder_ / "loop.mp4", std::string_view("a small video")).ok());
    const auto media = desk.share_file(folder_ / "loop.mp4").value();
    const client::PairedServer program = screen->program().value();
    net::CurlClientOptions pinned;
    pinned.pinned_key = program.server_key;
    const net::HttpRequest request{"GET",
                                   program.url + std::string(client::screen_files_path) + media.value,
                                   {{"Authorization", "Bearer " + program.token}},
                                   {},
                                   std::chrono::seconds(10)};
    const auto copied = net::make_curl_client(pinned)->download(request, folder_ / "copy.mp4");
    ASSERT_TRUE(copied.ok()) << copied.error().message;
    EXPECT_EQ(read_text_file(folder_ / "copy.mp4").value(), "a small video");

    // After a restart the screen needs no code. After its removal it shows a new one.
    screen = std::make_unique<client::ScreenLink>(settings, events);
    screen->start();
    EXPECT_EQ(layouts.wait(2).size(), 2U);
    EXPECT_EQ(codes.wait(1).size(), 1U);
    ASSERT_TRUE(desk.remove(id.value()).ok());
    ASSERT_EQ(codes.wait(2).size(), 2U);
    EXPECT_FALSE(screen->program().has_value());
    const auto again = desk.pair("AAAA-2222", "Bar");
    EXPECT_EQ(again.error().code, ErrorCode::not_found);
    screen->stop();
    server.stop();
}

}  // namespace
}  // namespace dc::server
