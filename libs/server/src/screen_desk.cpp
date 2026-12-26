// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/crypto.hpp>
#include <deckcast/base/log.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/client/program_search.hpp>
#include <deckcast/server/screen_desk.hpp>

#include <algorithm>
#include <system_error>
#include <utility>

namespace dc::server {

namespace {

/// The role and the permission of the screens. A program can have roles with other names.
constexpr const char* screen_role = "screen";
constexpr const char* screen_permission = "screen.show";

/// Makes the ID of a file from its path, its size and its time, with the extension that tells the screen the format.
/// Gives an empty text for a file that cannot be read.
std::string file_id(const std::filesystem::path& file) {
    std::error_code failed;
    const auto size = std::filesystem::file_size(file, failed);
    if (failed) {
        return {};
    }
    const auto time = std::filesystem::last_write_time(file, failed);
    if (failed) {
        return {};
    }
    const std::string facts = path_to_utf8(file) + "\n" + std::to_string(size) + "\n" +
                              std::to_string(static_cast<s64>(time.time_since_epoch().count()));
    std::string extension = path_to_utf8(file.extension());
    const bool usable =
        extension.size() <= 8 && std::ranges::all_of(extension, [](char c) {
            return c == '.' || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        });
    return to_hex(sha256(facts)).substr(0, 32) + (usable ? extension : "");
}

}  // namespace

/// The screens have a token service of their own, so a token of a screen never works for a different part.
ScreenDesk::ScreenDesk(ScreenDeskSettings settings, UseConnection use)
    : settings_(std::move(settings)),
      tokens_(settings_.product + "-screen"),
      use_(std::move(use)),
      pairing_(settings_.name, settings_.server_key,
               [this](const std::string&, const std::string& name) { return issue(name); }) {}

/// The route for the files has the same permission as the live route.
void ScreenDesk::add_to(Api& api) {
    api.roles.add(screen_role, {screen_permission});
    api.sign_in.push_back(std::make_unique<TokenSignIn>(tokens_, use_));
    api.live.push_back(pairing_.route());
    LiveRoute route;
    route.path = client::screen_live_path;
    route.permission = screen_permission;
    route.on_open = [this](const LivePtr& connection) { open(connection); };
    route.on_message = [this](const LivePtr& connection, const std::string& message) {
        use_state(connection, message);
    };
    route.on_close = [this](const LivePtr& connection) { close(connection); };
    api.live.push_back(std::move(route));
    api.router.add({"GET", std::string(client::screen_files_path) + "{id}", screen_permission,
                    [this](const Caller&, const HttpRequest& request) { return send_file(request); }});
}

/// Ends an earlier announcement first, because it can have a different port.
Result<void> ScreenDesk::announce(u16 port, const net::LocalNetwork& network) {
    announcer_.reset();
    auto started = net::LocalAnnouncer::start(
        client::to_service({settings_.name, settings_.product, settings_.server_key, ""}, port), network);
    if (!started) {
        return started.error();
    }
    announcer_ = std::move(started).value();
    return {};
}

/// The name is unique after issue(), so it gives the ID.
Result<s64> ScreenDesk::pair(std::string_view code, const std::string& name) {
    if (name.empty()) {
        return fail(ErrorCode::invalid_argument, "The screen needs a name.");
    }
    if (const auto paired = pairing_.pair(code, name); !paired) {
        return paired.error();
    }
    const auto all = screens();
    if (!all) {
        return all.error();
    }
    const auto found = std::ranges::find(all.value(), name, &ScreenInfo::name);
    return found != all.value().end() ? Result<s64>(found->id)
                                      : fail(ErrorCode::not_found, "A different person removed the screen.");
}

/// Makes the new token first: when the database fails, the old screen continues to work.
Result<std::string> ScreenDesk::issue(const std::string& name) {
    std::string token;
    std::vector<s64> old;
    s64 id = 0;
    const auto used = use_([&](db::Connection& connection) -> Result<void> {
        auto made = tokens_.create(connection, name, screen_role);
        if (!made) {
            return made.error();
        }
        token = std::move(made).value();
        const auto info = tokens_.find(connection, token);
        const auto all = tokens_.list(connection);
        if (!info || !all) {
            return info ? all.error() : info.error();
        }
        id = info.value().id;
        for (const TokenInfo& t : all.value()) {
            if (t.name == name && !t.revoked && t.id != id) {
                if (auto revoked = tokens_.revoke(connection, t.id); !revoked) {
                    return revoked;
                }
                old.push_back(t.id);
            }
        }
        return {};
    });
    if (!used) {
        return used.error();
    }
    for (const s64 screen : old) {
        {
            const std::lock_guard lock(mutex_);
            if (auto picture = pictures_.extract(screen); !picture.empty()) {
                picture.key() = id;
                pictures_.insert(std::move(picture));
            }
        }
        sign_out(screen);
    }
    return token;
}

/// Revokes the token, then ends the connection.
Result<void> ScreenDesk::remove(s64 screen) {
    const auto used = use_([&](db::Connection& connection) { return tokens_.revoke(connection, screen); });
    if (used) {
        sign_out(screen);
    }
    return used;
}

/// Closes outside the lock, because the end of a connection calls close().
void ScreenDesk::sign_out(s64 screen) {
    LivePtr connection;
    {
        const std::lock_guard lock(mutex_);
        removed_.insert(screen);
        pictures_.erase(screen);
        if (auto online = online_.extract(screen); !online.empty()) {
            connection = std::move(online.mapped().connection);
        }
    }
    if (connection) {
        connection->close(CloseCode::signed_out, "The program removed the screen.");
    }
}

/// Joins the rows of the database with the connections.
Result<std::vector<ScreenInfo>> ScreenDesk::screens() const {
    std::vector<ScreenInfo> out;
    const auto used = use_([&](db::Connection& connection) -> Result<void> {
        const auto all = tokens_.list(connection);
        if (!all) {
            return all.error();
        }
        for (const TokenInfo& t : all.value()) {
            if (!t.revoked) {
                out.push_back({t.id, t.name, false, false, t.last_used_ms, std::nullopt});
            }
        }
        return {};
    });
    if (!used) {
        return used.error();
    }
    const std::lock_guard lock(mutex_);
    for (ScreenInfo& screen : out) {
        if (const auto it = online_.find(screen.id); it != online_.end()) {
            const Picture* picture = picture_of(screen.id);
            screen.online = true;
            screen.state = it->second.state;
            screen.current = screen.state && picture != nullptr && screen.state->layout == picture->number;
        }
    }
    return out;
}

/// Writes the message one time, also when the screen comes back later.
u64 ScreenDesk::show(s64 screen, client::ScreenLayout layout) {
    const std::lock_guard lock(mutex_);
    layout.number = ++last_number_;
    const Picture& picture = pictures_[screen] = {layout.number, client::to_message(layout)};
    if (const auto it = online_.find(screen); it != online_.end()) {
        it->second.connection->send(picture.message);
    }
    return picture.number;
}

/// Writes one message for all the screens.
u64 ScreenDesk::show_all(client::ScreenLayout layout) {
    const std::lock_guard lock(mutex_);
    layout.number = ++last_number_;
    for_all_ = {layout.number, client::to_message(layout)};
    pictures_.clear();
    for (const auto& [id, screen] : online_) {
        screen.connection->send(for_all_->message);
    }
    return for_all_->number;
}

/// Keeps the message for the screens that connect later.
void ScreenDesk::set_song(const client::SongTime& song) {
    const std::lock_guard lock(mutex_);
    song_ = client::to_message(song);
    for (const auto& [id, screen] : online_) {
        screen.connection->send(song_);
    }
}

/// Checks the file now, so that the person sees the mistake and not the screen.
Result<client::ScreenMedia> ScreenDesk::share_file(const std::filesystem::path& file) {
    std::string id = file_id(file);
    if (id.empty()) {
        return fail(ErrorCode::not_found, "Cannot read the file \"" + path_to_utf8(file) + "\".");
    }
    const std::lock_guard lock(mutex_);
    files_.insert_or_assign(id, file);
    return client::ScreenMedia{client::MediaPlace::program, std::move(id)};
}

/// A new connection replaces the old one of the same screen, which can stay open for some seconds after a cable was
/// pulled.
void ScreenDesk::open(const LivePtr& connection) {
    const s64 id = connection->caller().id;
    LivePtr old;
    bool removed = false;
    {
        const std::lock_guard lock(mutex_);
        removed = removed_.contains(id);
        if (!removed) {
            old = std::exchange(online_[id], Online{connection, std::nullopt}).connection;
            if (const Picture* picture = picture_of(id)) {
                connection->send(picture->message);
            }
            if (!song_.empty()) {
                connection->send(song_);
            }
        }
    }
    if (removed) {
        connection->close(CloseCode::signed_out, "The program removed the screen.");
    } else if (old) {
        old->close(CloseCode::normal, "The screen has a new connection.");
    }
}

/// Uses only the newest connection of a screen.
void ScreenDesk::use_state(const LivePtr& connection, std::string_view message) {
    auto state = client::read_screen_state(message);
    if (!state) {
        log::warning("Screen \"" + connection->caller().name + "\": " + state.error().message);
        return;
    }
    const std::lock_guard lock(mutex_);
    if (const auto it = online_.find(connection->caller().id);
        it != online_.end() && it->second.connection == connection) {
        it->second.state = std::move(state).value();
    }
}

/// The end of an old connection does not remove the new one.
void ScreenDesk::close(const LivePtr& connection) {
    const std::lock_guard lock(mutex_);
    if (const auto it = online_.find(connection->caller().id);
        it != online_.end() && it->second.connection == connection) {
        online_.erase(it);
    }
}

/// Compares the ID again, because a changed file would mix with the part that a screen has.
HttpReply ScreenDesk::send_file(const HttpRequest& request) const {
    std::filesystem::path file;
    {
        const std::lock_guard lock(mutex_);
        if (const auto it = files_.find(request.param("id")); it != files_.end()) {
            file = it->second;
        }
    }
    if (file.empty() || file_id(file) != request.param("id")) {
        return HttpReply::error(fail(ErrorCode::not_found, "The program does not share this file now."));
    }
    return HttpReply::of_file(request, file);
}

/// The picture for one screen has priority.
const ScreenDesk::Picture* ScreenDesk::picture_of(s64 screen) const {
    const auto it = pictures_.find(screen);
    return it != pictures_.end() ? &it->second : (for_all_ ? &*for_all_ : nullptr);
}

}  // namespace dc::server
