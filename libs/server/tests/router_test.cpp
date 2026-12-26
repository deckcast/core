// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/server/router.hpp>

#include <gtest/gtest.h>

#include <string>
#include <utility>

namespace dc::server {
namespace {

/// Makes a route whose handler does nothing.
Route route(std::string method, std::string pattern) {
    return Route{std::move(method), std::move(pattern), "",
                 [](const Caller&, const HttpRequest&) { return HttpReply::empty(); }};
}

/// Makes a router with the forms of paths that Keep has.
Router sample() {
    Router router;
    router.add(route("GET", "/api/v1/files"))
        .add(route("POST", "/api/v1/files"))
        .add(route("GET", "/api/v1/files/{id}"))
        .add(route("DELETE", "/api/v1/files/{file}"))
        .add(route("GET", "/api/v1/files/{id}/content"))
        .add(route("GET", "/api/v1/files/new"))
        .add(route("PUT", "/api/v1/hosts/{host}/mounts/{storage}"));
    return router;
}

/// Gives the pattern that a path finds, or an empty text.
std::string found(const Router& router, std::string_view method, std::string_view path) {
    const auto match = router.find(method, path);
    return match.route != nullptr ? match.route->pattern : std::string();
}

/// Text has priority over a name, and the search goes back when the text has no route below it.
TEST(Router, FindsRoutes) {
    const Router router = sample();
    ASSERT_TRUE(router.check().ok());
    EXPECT_EQ(found(router, "GET", "/api/v1/files"), "/api/v1/files");
    EXPECT_EQ(found(router, "GET", "/api/v1/files/7"), "/api/v1/files/{id}");
    EXPECT_EQ(found(router, "GET", "/api/v1/files/new"), "/api/v1/files/new");
    EXPECT_EQ(found(router, "GET", "/api/v1/files/new/content"), "/api/v1/files/{id}/content");
    EXPECT_EQ(router.find("GET", "/api/v1/files/new/content").params, (net::Fields{{"id", "new"}}));
}

/// Each route of one path gives its own names, without the % codes.
TEST(Router, GivesParameters) {
    const Router router = sample();
    EXPECT_EQ(router.find("DELETE", "/api/v1/files/a%2Fb").params, (net::Fields{{"file", "a/b"}}));
    EXPECT_EQ(router.find("PUT", "/api/v1/hosts/3/mounts/9").params, (net::Fields{{"host", "3"}, {"storage", "9"}}));
}

/// A path that is not exact has no route.
TEST(Router, RefusesOtherPaths) {
    const Router router = sample();
    for (const char* path : {"", "/", "api", "/api/v1", "/api/v1/files/", "/api/v1/files//content", "/api/v1/files/%zz",
                             "/API/v1/files", "/api/v1/files/7/content/x", "//api/v1/files"}) {
        const auto match = router.find("GET", path);
        EXPECT_EQ(match.route, nullptr) << path;
        EXPECT_EQ(match.allow, "") << path;
    }
}

/// HEAD uses the GET route, and a wrong method gives the methods of the path.
TEST(Router, Methods) {
    const Router router = sample();
    EXPECT_EQ(found(router, "HEAD", "/api/v1/files"), "/api/v1/files");
    const auto match = router.find("PATCH", "/api/v1/files");
    EXPECT_EQ(match.route, nullptr);
    EXPECT_EQ(match.allow, "GET, POST, HEAD");
    EXPECT_EQ(router.find("HEAD", "/api/v1/hosts/3/mounts/9").allow, "PUT");
}

/// check() finds a route that is there two times and a route that is not complete.
TEST(Router, FindsMistakes) {
    Router twice = sample();
    twice.add(route("GET", "/api/v1/files/{other}"));
    EXPECT_EQ(twice.check().error().message, "The route \"GET /api/v1/files/{other}\" is there two times.");
    Router no_slash;
    no_slash.add(route("GET", "files"));
    EXPECT_FALSE(no_slash.check().ok());
    Router no_handler;
    no_handler.add(Route{"GET", "/files", "", {}});
    EXPECT_FALSE(no_handler.check().ok());
    Route no_channel{"GET", "/items/{id}", "", [](const Caller&, const HttpRequest&) { return HttpReply::empty(); }};
    no_channel.channel = "channel";
    Router wrong_channel;
    wrong_channel.add(std::move(no_channel));
    EXPECT_FALSE(wrong_channel.check().ok());
}

/// The server needs the largest limit of the routes.
TEST(Router, LargestBody) {
    Router router = sample();
    EXPECT_EQ(router.max_body(), 0U);
    Route upload = route("PATCH", "/api/v1/uploads/{id}");
    upload.max_body = 1000;
    router.add(std::move(upload));
    EXPECT_EQ(router.max_body(), 1000U);
}

}  // namespace
}  // namespace dc::server
