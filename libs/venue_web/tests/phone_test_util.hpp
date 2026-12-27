// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A synthetic phone for the tests of dc_venue_web.

#include <nlohmann/json.hpp>

#include <functional>
#include <string>
#include <utility>

namespace dc::venue_web::test {

using Json = nlohmann::json;

/// One phone with its cookie. The function sends a request to a server and gives the JSON answer.
class Phone {
public:
    using Send = std::function<Json(const std::string& method, const std::string& path, const std::string& cookie,
                                    const std::string& body, std::string& new_cookie)>;

    /// Opens the page.
    explicit Phone(Send send) : send_(std::move(send)) { (void)state(); }

    /// Reads the state.
    Json state() {
        std::string fresh;
        Json out = send_("GET", "/state", cookie_, {}, fresh);
        if (!fresh.empty()) {
            cookie_ = fresh;
        }
        return out;
    }

    /// Does an action and gives the answer word.
    std::string act(const std::string& path, const Json& body, const std::string& method = "POST") {
        std::string fresh;
        return send_(method, path, cookie_, body.dump(), fresh).value("answer", "error");
    }

    /// Gives the cookie.
    [[nodiscard]] const std::string& cookie() const { return cookie_; }

private:
    Send send_;
    std::string cookie_;
};

}  // namespace dc::venue_web::test
