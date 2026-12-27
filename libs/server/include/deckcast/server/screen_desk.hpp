// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The screens of a program, for example of Floor or Vox: it finds, pairs and controls them. See dc_client for the
/// messages and for the other side.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/client/screen_message.hpp>
#include <deckcast/net/local_service.hpp>
#include <deckcast/server/live.hpp>
#include <deckcast/server/pairing.hpp>
#include <deckcast/server/server.hpp>
#include <deckcast/server/sign_in.hpp>
#include <deckcast/server/tokens.hpp>

#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace dc::server {

/// Who the program is for its screens.
struct ScreenDeskSettings {
    std::string name;        ///< The name for people, for example "Vox on BAR-PC". Each program needs a different name.
    std::string product;     ///< The product in lower-case letters, for example "vox".
    std::string server_key;  ///< The fingerprint of the key of the server (see key_fingerprint()).
};

/// A screen that belongs to the program.
struct ScreenInfo {
    s64 id{0};                                 ///< The ID. It stays the same until the screen is paired again.
    std::string name;                          ///< The name that a person gave it.
    bool online{false};                        ///< The screen has a connection now.
    bool current{false};                       ///< The screen shows its newest layout.
    s64 last_seen_ms{0};                       ///< The last connection, in ms since 1970. 0 for none.
    std::optional<client::ScreenState> state;  ///< The last state of a screen that is online.

    /// Compares all members.
    [[nodiscard]] bool operator==(const ScreenInfo&) const = default;
};

/// Pairs the screens, remembers them in the database, and sends each one its layout.
///
/// The desk keeps the newest layout of each screen and the song, so a screen that comes back shows them at once. It
/// does not keep the layouts after the end of the program: the program sends them again when it starts. All functions
/// are safe on each thread. The functions with a Result use the database, so do not call them on the UI thread.
class ScreenDesk {
public:
    /// Keeps the settings and the source of the connections. The database needs install_server_schema().
    ScreenDesk(ScreenDeskSettings settings, UseConnection use);

    /// Adds the routes, the role and the sign-in of the screens to an API. The desk must live longer than the server.
    void add_to(Api& api);

    /// Tells the local network about the program, so that the screens find it. Call it when the server has its port.
    [[nodiscard]] Result<void> announce(u16 port, const net::LocalNetwork& network = {});

    /// Gives the new screens that show a code. A computer on the network can send any name here.
    [[nodiscard]] std::vector<WaitingScreen> waiting() const { return pairing_.waiting(); }

    /// Pairs the screen that shows a code and gives its ID. A screen that had the name before is removed, because the
    /// new one takes its place and its layout. Gives ErrorCode::not_found when no screen shows the code.
    [[nodiscard]] Result<s64> pair(std::string_view code, const std::string& name);

    /// Removes a screen. It forgets the program and shows a new code.
    [[nodiscard]] Result<void> remove(s64 screen);

    /// Gives all the screens, also the ones that are off, in the order of their pairing.
    [[nodiscard]] Result<std::vector<ScreenInfo>> screens() const;

    /// Sends a layout to one screen and gives its number. The desk sets ScreenLayout::number.
    u64 show(s64 screen, client::ScreenLayout layout);

    /// Sends a layout to all the screens, also to those that come later. It replaces the layouts of single screens.
    u64 show_all(client::ScreenLayout layout);

    /// Tells all the screens that the song starts, stops or jumps. live_time_ns() gives SongTime::at_ns.
    void set_song(const client::SongTime& song);

    /// Lends a file to the screens. Only a paired screen can read it. The same file always has the same ID, so a screen
    /// copies it one time. A file that changes later is not sent: share it again.
    [[nodiscard]] Result<client::ScreenMedia> share_file(const std::filesystem::path& file);

private:
    /// A layout that is ready to go out.
    struct Picture {
        u64 number{0};
        std::string message;
    };

    /// A screen that is online.
    struct Online {
        LivePtr connection;
        std::optional<client::ScreenState> state;
    };

    /// Makes the token of a new screen, and removes the screen that had its name.
    [[nodiscard]] Result<std::string> issue(const std::string& name);

    /// Sends the picture and the song to a screen that connected.
    void open(const LivePtr& connection);

    /// Keeps the state of a screen.
    void use_state(const LivePtr& connection, std::string_view message);

    /// Forgets a connection.
    void close(const LivePtr& connection);

    /// Ends the connection of a removed screen.
    void sign_out(s64 screen);

    /// Sends a shared file.
    [[nodiscard]] HttpReply send_file(const HttpRequest& request) const;

    /// Finds the picture of a screen, or null. The caller has the lock.
    [[nodiscard]] const Picture* picture_of(s64 screen) const;

    ScreenDeskSettings settings_;
    TokenStore tokens_;
    UseConnection use_;
    PairingDesk pairing_;
    mutable std::mutex mutex_;  ///< Also held while a message goes out, so that a screen gets the newest one last.
    std::map<s64, Online> online_;
    std::set<s64> removed_;  ///< A screen can connect while it is removed.
    std::map<s64, Picture> pictures_;
    std::optional<Picture> for_all_;
    std::string song_;
    u64 last_number_{0};
    std::map<std::string, std::filesystem::path, std::less<>> files_;
    std::unique_ptr<net::LocalAnnouncer> announcer_;
};

}  // namespace dc::server
