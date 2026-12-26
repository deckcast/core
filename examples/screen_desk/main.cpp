// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// dc_screen_desk: controls screens from the command line, as Floor and Vox do. docs/modules/server.md has the steps.
//   dc_screen_desk [--folder <folder>] [--name <name>] [--port <port>]

#include <deckcast/base/clock.hpp>
#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/client/karaoke_layout.hpp>
#include <deckcast/client/screen_lyrics.hpp>
#include <deckcast/db/pool.hpp>
#include <deckcast/server/certificate.hpp>
#include <deckcast/server/screen_desk.hpp>
#include <deckcast/server/server.hpp>
#include <deckcast/server/tokens.hpp>

#include <cstdio>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

namespace {

using namespace dc;

/// Writes an error and gives the exit code.
int failed(const Error& error) {
    std::fprintf(stderr, "dc_screen_desk: %s\n", error.message.c_str());
    return 1;
}

/// The options of the command line.
struct Options {
    std::string folder{"screen-desk"};  ///< Where the certificate and the list of the screens are.
    std::string name{"Screen desk"};    ///< The name on the network.
    u16 port{8650};                     ///< The TCP port.
};

/// Reads the options. Gives no value for a wrong one.
std::optional<Options> read_options(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; i += 2) {
        const std::string_view name = argv[i];
        if (i + 1 == argc) {
            return std::nullopt;
        }
        if (name == "--folder") {
            options.folder = argv[i + 1];
        } else if (name == "--name") {
            options.name = argv[i + 1];
        } else if (name == "--port") {
            options.port = static_cast<u16>(std::strtoul(argv[i + 1], nullptr, 10));
        } else {
            return std::nullopt;
        }
    }
    return options;
}

/// Runs the commands of a person.
class Desk {
public:
    /// Keeps the desk, which must live longer.
    explicit Desk(server::ScreenDesk& screens) : screens_(screens) {}

    /// Runs one line. Gives false for the end of the program.
    bool run(const std::string& line) {
        std::istringstream in(line);
        std::string name;
        in >> name;
        std::string rest;
        std::getline(in >> std::ws, rest);
        if (name == "quit") {
            return false;
        }
        const auto command = commands_.find(name);
        if (command == commands_.end()) {
            if (!name.empty()) {
                help();
            }
            return true;
        }
        if (const auto done = command->second(rest); !done) {
            (void)failed(done.error());
        }
        return true;
    }

    /// Writes the commands.
    static void help() {
        std::puts(
            "pair <code> <name>       pair the screen that shows the code\n"
            "screens                  list the screens\n"
            "remove <id>              remove a screen\n"
            "video <file or address>  show a video or a stream. With no value: no video\n"
            "backup <file or address> the video that plays while the first one is lost\n"
            "lyrics <file>            an .lrc file, a .cdg file or a karaoke video. With no value: no lyrics\n"
            "layout <name> [corner]   lyrics-window, video-window, lyrics-band or side-by-side\n"
            "text <text>              show a message in place of all. With no value: the video again\n"
            "play [seconds]           start the song at a position\n"
            "pause                    stop the song\n"
            "help                     write this list\n"
            "quit                     end the program");
    }

private:
    using Command = std::function<Result<void>(const std::string&)>;

    /// Pairs a screen.
    Result<void> pair(const std::string& value) {
        const usize space = value.find(' ');
        const auto id =
            screens_.pair(value.substr(0, space), space == std::string::npos ? "Screen" : value.substr(space + 1));
        if (!id) {
            return id.error();
        }
        std::printf("Screen %lld is paired.\n", static_cast<long long>(id.value()));
        return {};
    }

    /// Lists the screens that wait and the paired ones.
    Result<void> list() {
        for (const auto& screen : screens_.waiting()) {
            std::printf("     shows a code: \"%s\"\n", screen.name.c_str());
        }
        const auto all = screens_.screens();
        if (!all) {
            return all.error();
        }
        for (const auto& screen : all.value()) {
            std::printf("%4lld %s: %s\n", static_cast<long long>(screen.id), screen.name.c_str(),
                        !screen.online   ? "off"
                        : screen.current ? "shows the layout"
                                         : "on");
            if (screen.state) {
                const auto& s = *screen.state;
                std::printf("     %dx%d, %.1f frames in a second, %llu skipped", s.width, s.height, s.frames_per_second,
                            static_cast<unsigned long long>(s.frames_skipped));
                std::printf(s.temperature ? ", %.1f C\n" : "\n", s.temperature.value_or(0.0));
                for (const std::string& error : s.errors) {
                    std::printf("     problem: %s\n", error.c_str());
                }
            }
        }
        return {};
    }

    /// Makes the media of a text: a stream address, or a file that the desk shares.
    Result<std::optional<client::ScreenMedia>> media(const std::string& value) {
        if (value.empty()) {
            return std::optional<client::ScreenMedia>();
        }
        if (value.find("://") == std::string::npos) {
            const auto shared = screens_.share_file(path_from_utf8(value));
            return shared ? Result<std::optional<client::ScreenMedia>>(shared.value()) : shared.error();
        }
        auto stream = client::screen_media(value);
        return stream ? Result<std::optional<client::ScreenMedia>>(std::move(stream))
                      : fail(ErrorCode::invalid_argument, "A screen cannot open this address.");
    }

    /// Changes the video or the backup.
    Result<void> set_media(std::optional<client::ScreenMedia>& target, const std::string& value) {
        auto made = media(value);
        if (!made) {
            return made.error();
        }
        target = std::move(made).value();
        return show();
    }

    /// Changes the lyrics. An LRC file goes out as text, and the screen draws it.
    Result<void> set_lyrics(const std::string& value) {
        if (value.ends_with(".lrc")) {
            const auto text = read_text_file(path_from_utf8(value));
            if (!text) {
                return text.error();
            }
            lyrics_ = client::lyrics_from_lrc(text.value());
            return show();
        }
        auto made = media(value);
        if (!made) {
            return made.error();
        }
        lyrics_ =
            made.value() ? std::optional<client::ZoneContent>(client::SongFileContent{*made.value()}) : std::nullopt;
        return show();
    }

    /// Changes the layout.
    Result<void> set_layout(const std::string& value) {
        std::istringstream in(value);
        std::string name;
        std::string corner;
        in >> name >> corner;
        const auto layout = client::karaoke_layout_from(name);
        const auto anchor = corner.empty() ? settings_.corner : client::zone_anchor_from(corner);
        if (!layout || !anchor) {
            return fail(ErrorCode::invalid_argument, "The layout is not known.");
        }
        settings_.layout = *layout;
        settings_.corner = *anchor;
        return show();
    }

    /// Sends the picture to all the screens.
    Result<void> show() {
        client::ScreenLayout layout;
        if (!text_.empty()) {
            layout.zones = {{{}, client::TextContent{text_, ""}}};
        } else {
            std::optional<client::ZoneContent> video;
            if (video_) {
                video = client::VideoContent{*video_, backup_};
            }
            layout.zones = client::karaoke_zones(settings_, std::move(video), lyrics_);
        }
        screens_.show_all(std::move(layout));
        return {};
    }

    /// Starts or stops the song.
    Result<void> set_song(f64 position, f64 speed) {
        song_ = {position, server::live_time_ns(), speed};
        screens_.set_song(song_);
        return {};
    }

    server::ScreenDesk& screens_;
    client::KaraokeSettings settings_;
    std::optional<client::ScreenMedia> video_;
    std::optional<client::ScreenMedia> backup_;
    std::optional<client::ZoneContent> lyrics_;
    std::string text_;
    client::SongTime song_;
    std::map<std::string, Command> commands_{
        {"pair", [this](const std::string& v) { return pair(v); }},
        {"screens", [this](const std::string&) { return list(); }},
        {"remove", [this](const std::string& v) { return screens_.remove(std::strtoll(v.c_str(), nullptr, 10)); }},
        {"video", [this](const std::string& v) { return set_media(video_, v); }},
        {"backup", [this](const std::string& v) { return set_media(backup_, v); }},
        {"lyrics", [this](const std::string& v) { return set_lyrics(v); }},
        {"layout", [this](const std::string& v) { return set_layout(v); }},
        {"text",
         [this](const std::string& v) {
             text_ = v;
             return show();
         }},
        {"play",
         [this](const std::string& v) {
             return set_song(v.empty() ? song_.position_at(server::live_time_ns()) : std::strtod(v.c_str(), nullptr),
                             1.0);
         }},
        {"pause", [this](const std::string&) { return set_song(song_.position_at(server::live_time_ns()), 0.0); }},
    };
};

}  // namespace

/// Starts the server and reads the commands.
int main(int argc, char** argv) {
    const auto options = read_options(argc, argv);
    if (!options) {
        std::fputs("usage: dc_screen_desk [--folder <folder>] [--name <name>] [--port <port>]\n", stderr);
        return 2;
    }
    const std::filesystem::path folder = path_from_utf8(options->folder);
    server::ServerOptions server_options;
    server_options.settings.listen = "0.0.0.0";
    server_options.settings.port = options->port;
    if (const auto made = server::use_own_certificate(server_options.settings, folder, options->name); !made) {
        return failed(made.error());
    }
    const auto key = server::key_fingerprint(server_options.settings.tls_cert);
    if (!key) {
        return failed(key.error());
    }
    db::Config config;
    config.file = folder / "screens.db";
    auto pool = db::ConnectionPool::create(config, 4);
    if (!pool) {
        return failed(pool.error());
    }
    const server::UseConnection use = server::connections_of(*pool.value());
    if (const auto installed = use(server::install_server_schema); !installed) {
        return failed(installed.error());
    }
    server::ScreenDesk screens({options->name, "desk", key.value()}, use);
    server::Api api;
    screens.add_to(api);
    auto web = server::make_web_server(std::move(api), std::move(server_options));
    if (!web) {
        return failed(web.error());
    }
    if (const auto started = web.value()->start(); !started) {
        return failed(started.error());
    }
    if (const auto announced = screens.announce(web.value()->port()); !announced) {
        return failed(announced.error());
    }
    std::printf("The program waits for screens on port %u.\n", web.value()->port());
    Desk desk(screens);
    Desk::help();
    std::string line;
    while (std::getline(std::cin, line) && desk.run(line)) {
        std::fflush(stdout);
    }
    web.value()->stop();
    return 0;
}
