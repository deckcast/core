// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_web/guest_service.hpp>

#include "phone_test_util.hpp"
#include "site_test_util.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>

namespace {

using namespace dc::venue_web;
using dc::venue_web::test::at;
using dc::venue_web::test::Json;
using dc::venue_web::test::Phone;

/// A service on a new database that has one night, with a server that has no network.
class GuestServiceTest : public ::testing::Test {
protected:
    /// Opens the service.
    void SetUp() override {
        config_.file = file_.path();
        night_ =
            dc::venue::NightStore::open(config_, "vox").value()->add_night(dc::venue::test::sample_night()).value();
    }

    /// Starts the service with some songs that a guest can request.
    void start(dc::venue::SongPool songs = {}) {
        GuestService::Options options;
        options.app = "vox";
        options.site.now = [] { return at(0); };
        options.songs = std::move(songs);
        service_ = GuestService::open(config_, std::move(options)).value();
        dc::server::Api api;
        service_->add_routes(api.router);
        server_ = std::make_unique<dc::server::LocalServer>(std::move(api));
        ASSERT_TRUE(server_->start().ok());
    }

    /// Opens the page on a phone.
    Phone phone() {
        return Phone([this](const std::string& method, const std::string& path, const std::string& cookie,
                            const std::string& body, std::string& fresh) {
            auto request = test::request(method, path, cookie);
            request.body = body;
            const auto reply = server_->send(request);
            fresh = test::cookie_of(reply.headers);
            return Json::parse(reply.body, nullptr, false);
        });
    }

    dc::db::test::DatabaseFile file_{"guest_service"};
    dc::db::Config config_;
    dc::venue::NightId night_{0};
    std::unique_ptr<GuestService> service_;
    std::unique_ptr<dc::server::LocalServer> server_;
};

/// A program with no song library has only the messages, also when the staff turns the other parts on.
TEST_F(GuestServiceTest, HidesThePartsWithNoSong) {
    start();
    Phone p = phone();
    EXPECT_EQ(p.act("/messages", {{"text", "Hello"}}), "closed");
    service_->site().set_night(night_, "The Anchor");
    service_->apply({});
    const Json parts = p.state()["parts"];
    EXPECT_EQ(parts["songs"]["on"], false);
    EXPECT_EQ(parts["singing"]["on"], false);
    EXPECT_EQ(parts["messages"]["open"], true);
    EXPECT_EQ(service_->site().phones_now(), 1U);
}

/// The settings of the staff turn a part off and on.
TEST_F(GuestServiceTest, UsesTheSettings) {
    start(dc::venue::SongPool(dc::venue::test::random_songs(10)));
    service_->site().set_night(night_, "");
    Phone p = phone();
    EXPECT_EQ(p.state()["parts"]["songs"]["open"], true);
    dc::venue::GuestSettings settings;
    settings.songs_on = false;
    settings.rules.ask_name = false;
    service_->apply(settings);
    EXPECT_EQ(p.state()["parts"]["songs"]["on"], false);
    EXPECT_EQ(p.act("/messages", {{"text", "Hello"}}), "done");
}

/// A database that cannot open gives an error.
TEST(GuestServiceOpen, NeedsADatabase) {
    dc::db::Config config;
    config.file = "/no/such/folder/deckcast.sqlite";
    EXPECT_FALSE(GuestService::open(config, {.app = "vox", .site = {}, .songs = {}, .songs_to_sing = {}}).ok());
}

/// The address has the port and the path.
TEST(GuestAddress, IsForAPhone) {
    EXPECT_EQ(guest_address("192.168.1.20", 8660), "http://192.168.1.20:8660/tonight");
    EXPECT_EQ(guest_address("192.168.1.20", 0), "");
    EXPECT_EQ(guest_address("", 8660), "");
}

}  // namespace
