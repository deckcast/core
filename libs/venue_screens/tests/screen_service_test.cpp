// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_screens/screen_service.hpp>

#include <deckcast/base/file_bytes.hpp>
#include <deckcast/client/screen_link.hpp>
#include <deckcast/net/http.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>

#include "live_api.hpp"

namespace dc::venue_screens {
namespace {

/// Gives the title of a picture that has one text, or an empty text.
std::string title_of(const client::ScreenLayout& layout) {
    const auto* text = layout.zones.size() == 1 ? std::get_if<client::TextContent>(&layout.zones[0].content) : nullptr;
    return text != nullptr ? text->title : "";
}

/// The name on the network has the program and the computer.
TEST(ScreenService, HasAName) {
    EXPECT_TRUE(service_name("Vox").starts_with("Vox on "));
    EXPECT_GT(service_name("Vox").size(), std::string("Vox on ").size());
}

/// A folder that cannot exist gives an error and no service.
TEST(ScreenService, NeedsAFolder) {
    const auto file = std::filesystem::temp_directory_path() / "dc_screen_service_file";
    ASSERT_TRUE(write_file_atomic(file, std::string_view("x")).ok());
    EXPECT_FALSE(ScreenService::start({file / "folder", "Vox", "vox", 0, {}, {39612, true}}).ok());
    std::filesystem::remove(file);
}

/// The service in memory has all the functions, but no port.
TEST(ScreenService, WorksWithoutANetwork) {
    const auto service = ScreenService::offline({ScreenShow::video, {}});
    ASSERT_TRUE(service.ok()) << service.error().message;
    EXPECT_EQ(service.value()->port(), 0);
    ASSERT_TRUE(service.value()->screens().set_room({"The Blue Note", "", ""}).ok());
    EXPECT_EQ(service.value()->screens().view(0).value().room.name, "The Blue Note");
}

/// The complete way over an encrypted connection: a screen finds the program, a person types its code, and the screen
/// shows the choice. A route of a different part works on the same server, and on a port with no certificate.
TEST(ScreenService, ControlsAScreen) {
    const auto folder = std::filesystem::temp_directory_path() / "dc_screen_service";
    std::filesystem::remove_all(folder);
    const net::LocalNetwork network{39612, true};
    bool routes_added = false;
    auto started = ScreenService::start(
        {folder / "server", "Vox on BAR-PC", "vox", 0, {ScreenShow::name, {}}, network, {"/open", 0}},
        [&routes_added](server::Api& api) {
            routes_added = true;
            server::Route route;
            route.pattern = "/open";
            route.access = server::Access::open;
            route.handler = [](const server::Caller&, const server::HttpRequest&) {
                return server::HttpReply::json("{}");
            };
            api.router.add(std::move(route));
        });
    if (!started) {
        // Some packages of Drogon have no TLS, and some builds have no web server.
        GTEST_SKIP() << started.error().message;
    }
    EXPECT_TRUE(routes_added);
    const auto service = std::move(started).value();
    EXPECT_NE(service->port(), 0);
    net::HttpRequest page;
    page.url = "http://127.0.0.1:" + std::to_string(service->plain_port()) + "/open";
    const auto reply = net::make_curl_client({})->send(page);
    ASSERT_TRUE(reply.ok()) << reply.error().message;
    EXPECT_EQ(reply.value().status, 200);
    ASSERT_TRUE(service->screens().set_room({"The Blue Note", "", ""}).ok());

    client::ScreenLinkSettings settings;
    settings.memory = folder / "screen" / "program.json";
    settings.search_time = std::chrono::milliseconds(200);
    settings.search_every = std::chrono::milliseconds(500);
    settings.waits = {std::chrono::milliseconds(20), std::chrono::milliseconds(100)};
    settings.network = network;
    server::test::Lines codes;
    server::test::Lines titles;
    client::ScreenLinkEvents events;
    events.on_code = [&codes](const std::string& code) { codes.add(code); };
    events.on_layout = [&titles](const client::ScreenLayout& layout) { titles.add(title_of(layout)); };
    client::ScreenLink screen(settings, events);
    screen.start();
    const auto shown = codes.wait(1);
    ASSERT_EQ(shown.size(), 1U);
    for (int i = 0; i < 1000 && service->screens().view(0).value().waiting == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    const auto paired = service->screens().pair(shown[0], "Bar");
    ASSERT_TRUE(paired.ok()) << paired.error().message;
    EXPECT_EQ(titles.wait(1).at(0), "The Blue Note");
    service->screens().send({"Last orders", ""}, "", 0);
    EXPECT_EQ(titles.wait(2).back(), "Last orders");
    screen.stop();
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}

}  // namespace
}  // namespace dc::venue_screens
