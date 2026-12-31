// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_web/guest_site.hpp>

#include <deckcast/net/http.hpp>

#include "phone_test_util.hpp"
#include "quiz_test_util.hpp"
#include "site_test_util.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using namespace dc::venue_web;
using dc::s64;
using dc::server::Api;
using dc::server::HttpReply;
using dc::server::LocalServer;
using dc::venue::TextState;
using dc::venue_web::test::at;
using dc::venue_web::test::cookie_of;
using dc::venue_web::test::Phone;
using dc::venue_web::test::request;
using dc::venue_web::test::SampleSite;
using Json = nlohmann::json;

/// Gives an API with the routes of a site.
Api api_of(GuestSite& site) {
    Api api;
    site.add_routes(api.router);
    return api;
}

/// A site with a server that has no network.
class GuestSiteTest : public ::testing::Test {
protected:
    /// Starts the server.
    void SetUp() override { ASSERT_TRUE(server_.start().ok()); }

    /// Sends a request.
    HttpReply send(dc::server::HttpRequest r, const std::string& body = {}) {
        r.body = body;
        return server_.send(std::move(r));
    }

    /// Gives a new phone.
    Phone phone() {
        return Phone([this](const std::string& method, const std::string& path, const std::string& cookie,
                            const std::string& body, std::string& fresh) {
            const HttpReply reply = send(request(method, path, cookie), body);
            EXPECT_EQ(reply.status, 200) << path << " " << reply.body;
            fresh = cookie_of(reply.headers);
            return Json::parse(reply.body);
        });
    }

    SampleSite sample_{"venue_web_site"};
    LocalServer server_{api_of(*sample_.site)};
};

/// Checks the files of the page and their headers.
TEST_F(GuestSiteTest, GivesThePage) {
    const HttpReply page = send(request("GET", ""));
    EXPECT_EQ(page.status, 200);
    EXPECT_EQ(page.content_type, "text/html; charset=utf-8");
    EXPECT_NE(page.body.find("/tonight/guest.js"), std::string::npos);
    EXPECT_FALSE(send(request("GET", "/guest.js")).body.empty());
    EXPECT_FALSE(send(request("GET", "/guest.css")).body.empty());
    EXPECT_EQ(send(request("GET", "/../settings")).status, 404);
    EXPECT_EQ(send(request("GET", "/other")).status, 404);
    bool safe = false;
    for (const auto& [name, value] : page.headers) {
        safe = safe || (name == "Content-Security-Policy" && value.starts_with("default-src 'none'"));
    }
    EXPECT_TRUE(safe);
}

/// Checks that a phone that only looks has no row, and that its key is a secret of the browser.
TEST_F(GuestSiteTest, LookingCostsNoRow) {
    const HttpReply first = send(request("GET", "/state"));
    std::string cookie;
    for (const auto& [name, value] : first.headers) {
        cookie = name == "Set-Cookie" ? value : cookie;
    }
    EXPECT_NE(cookie.find("HttpOnly; SameSite=Strict"), std::string::npos);
    EXPECT_EQ(cookie.find("Secure"), std::string::npos);
    const std::string mine = cookie_of(first.headers);
    EXPECT_TRUE(cookie_of(send(request("GET", "/state", "a=b; " + mine)).headers).empty());
    EXPECT_FALSE(cookie_of(send(request("GET", "/state", "dc_guest=../../x")).headers).empty());
    EXPECT_FALSE(sample_.guests->find(sample_.night, mine.substr(mine.find('=') + 1)).value().has_value());
    EXPECT_GE(sample_.site->phones_now(), 2U);
    sample_.now_ms += 31'000;
    EXPECT_EQ(sample_.site->phones_now(), 0U);
}

/// Checks the complete way of a request, a vote, a singer and a message.
TEST_F(GuestSiteTest, DoesTheActions) {
    Phone maya = phone();
    Phone jon = phone();
    EXPECT_EQ(maya.act("/songs", {{"track", 3}}), "name_needed");
    EXPECT_EQ(maya.act("/name", {{"name", "Darn"}}), "bad_name");
    EXPECT_EQ(maya.act("/name", {{"name", "Maya"}}), "done");
    EXPECT_EQ(maya.act("/songs", {{"track", 3}}), "done");
    EXPECT_EQ(maya.act("/songs", {{"track", 4}}), "too_many");
    const s64 id = jon.state()["requests"][0]["id"];
    EXPECT_EQ(jon.act("/votes", {{"request", id}}), "voted");
    EXPECT_EQ(jon.act("/votes", {{"request", "x"}}), "not_in_list");
    const Json seen = jon.state();
    EXPECT_EQ(seen["requests"][0]["votes"], 2);
    EXPECT_EQ(seen["requests"][0]["voted"], true);
    EXPECT_EQ(seen.dump().find("Maya"), std::string::npos) << "The name of a guest is not for other guests.";
    EXPECT_EQ(seen["venue"], "The Anchor");
    EXPECT_EQ(seen["accent"], "#0b7a57");

    EXPECT_EQ(maya.act("/singing", {{"track", 5}}), "done");
    const Json turns = maya.state()["turns"];
    ASSERT_EQ(turns.size(), 1U);
    EXPECT_EQ(turns[0]["place"], 1);
    const std::string song = "/singing/" + std::to_string(turns[0]["id"].get<s64>());
    EXPECT_EQ(jon.act(song, {}, "DELETE"), "not_in_list");
    EXPECT_EQ(maya.act(song, {}, "DELETE"), "done");
    EXPECT_TRUE(maya.state()["turns"].empty());

    EXPECT_EQ(maya.act("/messages", {{"text", "Happy 30th Rosa!"}}), "done");
    EXPECT_EQ(sample_.guests->messages(sample_.night, TextState::waiting).value().size(), 1U);
}

/// Checks the search in the two pools.
TEST_F(GuestSiteTest, FindsSongs) {
    const auto find = [&](const std::string& query) {
        return Json::parse(send(request("GET", "/songs?" + query)).body)["songs"];
    };
    EXPECT_EQ(find("").size(), 50U);
    EXPECT_EQ(find("find=99")[0]["track"], 99);
    EXPECT_EQ(find("part=singing&find=99%20artist").size(), 1U);
    EXPECT_TRUE(find("find=nothing").empty());
}

/// Checks the song that plays, and that the staff can close a part.
TEST_F(GuestSiteTest, FollowsTheProgram) {
    Phone p = phone();
    EXPECT_TRUE(p.state()["now"].is_null());
    sample_.site->song_started({"Night Ferry", "Lumen Coast", "DJ Sydney", at(1)});
    EXPECT_EQ(p.state()["now"]["title"], "Night Ferry");
    sample_.site->song_ended();
    EXPECT_TRUE(p.state()["now"].is_null());
    EXPECT_EQ(p.state()["played"].size(), 1U);
    EXPECT_EQ(p.state()["parts"]["songs"]["open"], true);
    sample_.site->change([](dc::venue::GuestDesk& desk) { desk.songs.hours().on = false; });
    EXPECT_EQ(p.state()["parts"]["songs"]["open"], false);
    EXPECT_EQ(p.act("/songs", {{"track", 1}}), "closed");
}

/// Checks that a new night starts with an empty page, and that a page with no night refuses all.
TEST_F(GuestSiteTest, FollowsTheNight) {
    Phone p = phone();
    ASSERT_EQ(p.act("/name", {{"name", "Maya"}}), "done");
    sample_.site->song_started({"Night Ferry", "Lumen Coast", "", at(1)});
    sample_.site->set_night(0, "");
    Json state = p.state();
    EXPECT_EQ(state["venue"], "The Anchor");
    EXPECT_EQ(state["name"], "");
    EXPECT_EQ(state["parts"]["messages"]["open"], false);
    EXPECT_EQ(state["parts"]["messages"]["on"], true);
    EXPECT_TRUE(state["played"].empty());
    EXPECT_EQ(p.act("/messages", {{"text", "Hello"}}), "closed");
    EXPECT_EQ(p.act("/name", {{"name", "Maya"}}), "closed");

    sample_.site->set_night(sample_.night, "The Harbour");
    state = p.state();
    EXPECT_EQ(state["venue"], "The Harbour");
    EXPECT_EQ(state["name"], "Maya");
    EXPECT_EQ(p.act("/messages", {{"text", "Hello"}}), "done");
}

/// Checks the requests that a page does not send.
TEST_F(GuestSiteTest, RefusesBadRequests) {
    const std::string cookie = cookie_of(send(request("GET", "/state")).headers);
    EXPECT_EQ(send(request("POST", "/songs"), "{}").status, 400);
    EXPECT_EQ(send(request("POST", "/songs", cookie), "[1]").status, 400);
    EXPECT_EQ(send(request("POST", "/songs", cookie), "{").status, 400);
    EXPECT_EQ(send(request("POST", "/messages", cookie), std::string(5000, 'x')).status, 413);
    EXPECT_EQ(send(request("DELETE", "/singing/x", cookie)).status, 400);
    auto form = request("POST", "/songs", cookie);
    form.headers[0].second = "application/x-www-form-urlencoded";
    EXPECT_EQ(send(form, "{}").status, 415);
}

/// Checks that a person who removes the cookie again and again must wait.
TEST(GuestSiteLimits, NewPhonesOfOneAddress) {
    SampleSite sample("venue_web_limits", 2);
    LocalServer server(api_of(*sample.site));
    ASSERT_TRUE(server.start().ok());
    const auto name = [&](const std::string& address) {
        auto r = request("POST", "/name", cookie_of(server.send(request("GET", "/state")).headers));
        r.address = address;
        r.body = R"({"name":"Maya"})";
        return Json::parse(server.send(r).body)["answer"].get<std::string>();
    };
    EXPECT_EQ(name("192.0.2.1"), "done");
    EXPECT_EQ(name("192.0.2.1"), "done");
    EXPECT_EQ(name("192.0.2.1"), "too_many");
    EXPECT_EQ(name("192.0.2.2"), "done");
    sample.now_ms += 900'000;
    EXPECT_EQ(name("192.0.2.1"), "done");
}

/// Uses the page as 200 phones do: a name, a request or a vote, a singer, a message, and the state after each step.
/// @param sample  The site.
/// @param phone   Makes a phone that is connected to the server of the site.
void use_200_phones(SampleSite& sample, const std::function<Phone()>& phone) {
    constexpr int phones = 200;
    constexpr int threads = 16;
    std::atomic<int> next{0};
    std::atomic<int> wrong{0};
    const auto guest = [&](int number) {
        Phone p = phone();
        const auto expect = [&](bool good) { wrong += good ? 0 : 1; };
        expect(p.act("/name", {{"name", "Guest " + std::to_string(number)}}) == "done");
        // Four guests want each song, so 50 songs are in the list at the end.
        const std::string answer = p.act("/songs", {{"track", number % 50 + 1}});
        expect(answer == "done" || answer == "voted");
        expect(p.act("/singing", {{"track", number % 100 + 1}}) == "done");
        expect(p.act("/messages", {{"text", "Message " + std::to_string(number)}}) == "done");
        const Json state = p.state();
        expect(state["turns"].size() == 1);
        expect(state["blocked"] == false);
    };
    std::vector<std::thread> workers;
    for (int i = 0; i < threads; ++i) {
        workers.emplace_back([&] {
            for (int number = next++; number < phones; number = next++) {
                guest(number);
            }
        });
    }
    for (std::thread& worker : workers) {
        worker.join();
    }
    EXPECT_EQ(wrong, 0);
    EXPECT_EQ(sample.site->phones_now(), 200U);
    s64 votes = 0;
    const auto open = sample.requests->open_requests().value();
    EXPECT_EQ(open.size(), 50U);
    for (const auto& r : open) {
        votes += r.votes;
    }
    EXPECT_EQ(votes, 200);
    EXPECT_EQ(sample.singers->list(sample.night).value().songs.size(), 200U);
    // No message shows before a person approves it.
    EXPECT_EQ(sample.guests->messages(sample.night, TextState::waiting).value().size(), 200U);
    EXPECT_TRUE(sample.guests->messages(sample.night, TextState::shown).value().empty());
}

/// Checks 200 phones at the same time, with no network.
TEST_F(GuestSiteTest, TwoHundredPhones) {
    use_200_phones(sample_, [this] { return phone(); });
}

/// Checks 200 phones at the same time over the network. A build with no web server skips it.
TEST(GuestSiteWeb, TwoHundredPhones) {
    if (!dc::server::has_web_server()) {
        GTEST_SKIP() << "This build has no web server.";
    }
    SampleSite sample("venue_web_network");
    auto made = dc::server::make_web_server(api_of(*sample.site), {});
    ASSERT_TRUE(made.ok()) << made.error().message;
    dc::server::HttpServer& server = *made.value();
    const auto started = server.start();
    if (!started && started.error().code == dc::ErrorCode::conflict) {
        GTEST_SKIP() << started.error().message;
    }
    ASSERT_TRUE(started.ok()) << started.error().message;
    const std::string base = "http://127.0.0.1:" + std::to_string(server.port()) + std::string(guest_path);
    use_200_phones(sample, [&base] {
        const std::shared_ptr<dc::net::HttpClient> client = dc::net::make_curl_client({});
        return Phone([client, base](const std::string& method, const std::string& path, const std::string& cookie,
                                    const std::string& body, std::string& fresh) {
            dc::net::HttpRequest r;
            r.method = method;
            r.url = base + path;
            r.body = body;
            r.headers.emplace_back("Content-Type", "application/json");
            if (!cookie.empty()) {
                r.headers.emplace_back("Cookie", cookie);
            }
            const auto reply = client->send(r);
            if (!reply) {
                return Json{{"answer", reply.error().message}};
            }
            const std::string set = reply.value().header("Set-Cookie");
            fresh = set.substr(0, set.find(';'));
            return Json::parse(reply.value().body);
        });
    });
    server.stop();
}

/// Checks one question on two phones from the start to the points. No phone gets the question or the answer too early.
TEST_F(GuestSiteTest, PlaysTheQuiz) {
    Phone maya = phone();
    Phone jon = phone();
    EXPECT_EQ(maya.act("/name", {{"name", "Maya"}}), "done");
    EXPECT_EQ(maya.state()["quiz"], nullptr);
    dc::venue::QuizStore& quiz = *sample_.quiz;
    ASSERT_TRUE(quiz.add_round({0, sample_.night, 0, "Round"},
                               std::vector{dc::venue::test::quiz_question("Q1"), dc::venue::test::quiz_question("Q2")})
                    .ok());
    const s64 id = quiz.plan(sample_.night).value().questions[0].id;
    ASSERT_TRUE(quiz.ask(sample_.night, id, at(0) + 8000).ok());

    sample_.now_ms += 2000;
    const Json soon = maya.state()["quiz"];
    EXPECT_EQ(soon["phase"], "ready");
    EXPECT_EQ(soon["starts_in_ms"], 6000);
    EXPECT_EQ(soon["number"], 1);
    EXPECT_EQ(soon["of"], 2);
    EXPECT_FALSE(soon.contains("text"));
    EXPECT_FALSE(soon.contains("choices"));
    const Json right{{"question", id}, {"choice", 1}};
    EXPECT_EQ(maya.act("/quiz", right), "closed");

    sample_.now_ms += 6000;
    const Json open = maya.state()["quiz"];
    EXPECT_EQ(open["phase"], "open");
    EXPECT_EQ(open["left_ms"], 10'000);
    EXPECT_EQ(open["choices"].size(), 4U);
    EXPECT_EQ(open["mine"], nullptr);
    EXPECT_FALSE(open.contains("right"));
    EXPECT_EQ(open.dump().find("Artist"), std::string::npos) << "The song tells the answer.";
    EXPECT_EQ(jon.act("/quiz", right), "name_needed");
    EXPECT_EQ(jon.act("/name", {{"name", "Jon"}}), "done");
    EXPECT_EQ(maya.act("/quiz", right), "done");
    EXPECT_EQ(maya.act("/quiz", {{"question", id}, {"choice", 0}}), "already");
    for (const Json& wrong : {Json{{"question", id}}, Json{{"question", id}, {"choice", 9}}, Json{{"choice", 1}}}) {
        EXPECT_EQ(jon.act("/quiz", wrong), "not_in_list");
    }
    EXPECT_EQ(jon.act("/quiz", {{"question", id}, {"choice", 0}}), "done");
    EXPECT_EQ(maya.state()["quiz"]["mine"], 1);

    sample_.now_ms += 10'000;
    const Json over = jon.state()["quiz"];
    EXPECT_EQ(over["phase"], "time_up");
    EXPECT_FALSE(over.contains("right"));
    EXPECT_EQ(over["points"], 0);
    ASSERT_TRUE(quiz.show_answer(sample_.night, id, sample_.now_ms).ok());
    sample_.now_ms += 1000;
    const Json shown = maya.state()["quiz"];
    EXPECT_EQ(shown["phase"], "shown");
    EXPECT_EQ(shown["right"], 1);
    EXPECT_EQ(shown["points"], 1000);
    EXPECT_EQ(shown["gained"], 1000);
    EXPECT_EQ(shown["place"], 1);
    EXPECT_EQ(shown["players"], 2);
    EXPECT_EQ(shown.dump().find("Jon"), std::string::npos) << "The name of a guest is not for other guests.";
    EXPECT_EQ(jon.state()["quiz"]["place"], 2);

    sample_.site->change([](dc::venue::GuestDesk& desk) { desk.quiz.hours().on = false; });
    EXPECT_EQ(maya.state()["quiz"], nullptr);
    sample_.site->change([](dc::venue::GuestDesk& desk) { desk.quiz.hours().on = true; });
    sample_.now_ms += dc::venue::quiz_stays_ms;
    EXPECT_EQ(maya.state()["quiz"], nullptr);
}

}  // namespace
