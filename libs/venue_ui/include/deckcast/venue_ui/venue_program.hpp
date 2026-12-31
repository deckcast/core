// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The frame that Floor and Vox share: the program, which starts the services for the screens and the phones, and its
/// window with the pages of the night, the guests, the quiz and the screens.

#include <deckcast/app/application.hpp>
#include <deckcast/app/main_window.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/db/connection.hpp>
#include <deckcast/venue/guest_desk.hpp>
#include <deckcast/venue/night_store.hpp>
#include <deckcast/venue/quiz_store.hpp>
#include <deckcast/venue_screens/screen_service.hpp>
#include <deckcast/venue_ui/guest_page.hpp>
#include <deckcast/venue_ui/message_rota.hpp>
#include <deckcast/venue_ui/night_page.hpp>
#include <deckcast/venue_ui/quiz_page.hpp>
#include <deckcast/venue_ui/quiz_screen.hpp>
#include <deckcast/venue_ui/screens_page.hpp>
#include <deckcast/venue_web/guest_service.hpp>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace dc::venue_ui {

/// What is different between the programs of a venue.
struct VenueProgramInfo {
    app::ApplicationInfo application;              ///< The data of each window program.
    std::string name;                              ///< The short name, for example "Vox".
    u16 port{0};                                   ///< The port for the screens. It is different in each program.
    std::vector<venue_screens::ScreenShow> shows;  ///< What a screen can show. A new screen shows the first one.
    u16 guest_port{0};                             ///< The port for the phones of the guests, with no certificate.
};

/// What the window shows and controls. A part that is null did not start, and the window shows the reason.
struct VenueServices {
    std::unique_ptr<venue_web::GuestService> guests;        ///< The guest page. The server of the screens uses it.
    std::unique_ptr<venue_screens::ScreenService> screens;  ///< The screens and the web server.
    std::string screens_problem;                            ///< Why there are no screens.
    std::unique_ptr<venue::NightStore> nights;              ///< The nights, for the window only.
    GuestStores phones;                                     ///< The messages of the guests, for the window only.
    std::unique_ptr<venue::QuizStore> quiz;                 ///< The quiz, for the window only.
    std::string database_problem;                           ///< Why there are no nights and no messages.
    venue::GuestSettings guest_settings;                    ///< The settings of the guest page.
    std::function<void(const venue::GuestSettings&)> save_guests;  ///< Saves new settings.
};

/// The main window of a program of a venue. A program derives its window to add its own pages.
class VenueWindow : public app::MainWindow {
public:
    /// Builds the window. It takes the stores of the services. The services must live longer than the window.
    VenueWindow(ui::Root& root, app::Post post, const VenueProgramInfo& info, VenueServices& services);

    /// Gives the page of the night, or nullptr with no database.
    [[nodiscard]] NightPage* night_page() const noexcept { return night_.get(); }
    /// Gives the page of the phones, or nullptr with no database.
    [[nodiscard]] GuestPage* guest_page() const noexcept { return guests_.get(); }
    /// Gives the page of the quiz, or nullptr with no database.
    [[nodiscard]] QuizPage* quiz_page() const noexcept { return quiz_.get(); }
    /// Gives the page of the screens, or nullptr when the service did not start.
    [[nodiscard]] ScreensPage* screens_page() const noexcept { return screens_.get(); }

protected:
    /// Reads the changes of the other programs, gives the present night to the pages, and runs the quiz. It runs 10
    /// times in a second while the quiz is on the screens, and each second at other times.
    void on_tick() override;

private:
    /// Adds the pages that use the database: the night, the phones and the quiz.
    void add_night_pages(const VenueProgramInfo& info, ui::Stack& night, ui::Stack& guests, ui::Stack& quiz);
    /// Adds the page of the quiz. The page of the phones must exist.
    void add_quiz_page(ui::Stack& column);
    /// Shows the quiz on the screens, and keeps the messages of the guests back during that time.
    void show_quiz(s64 now);
    /// Uses the present night for the phones.
    void follow_night(s64 now);
    /// Shows the address and the number of the phones when they are different.
    void show_guest_state();

    VenueServices& services_;
    std::unique_ptr<NightPage> night_;
    std::unique_ptr<GuestPage> guests_;
    std::unique_ptr<QuizPage> quiz_;
    std::unique_ptr<ScreensPage> screens_;
    std::optional<QuizScreen> quiz_screen_;  ///< The quiz on the screens, when there are screens.
    std::optional<MessageRota> rota_;        ///< The approved messages, when there are screens.

    s64 ticked_ms_{0};           ///< The last tick of the pages that need one each second.
    venue::NightId tonight_{0};  ///< The night of the phones.
    std::string venue_;          ///< The venue of this night.
    std::string address_;        ///< The address on the page.
    usize phones_{0};            ///< The number on the page.
};

/// A program of a venue. It reads the options "--port N" and "--guest-port N", which replace the port for the screens
/// and the port for the phones.
class VenueProgram : public app::Application {
public:
    /// Keeps the fixed data.
    explicit VenueProgram(VenueProgramInfo info);

    /// Gives the folder for the database and the certificate of the screens. Tests can override it.
    [[nodiscard]] virtual std::filesystem::path screens_folder() const;

    /// Finds the shared database of the user, and makes its folder. Tests must override it.
    [[nodiscard]] virtual Result<db::Config> database() const;

    /// Gives the window, or nullptr before the start.
    [[nodiscard]] VenueWindow* window() const noexcept { return window_.get(); }

protected:
    /// Reads "--port N" and "--guest-port N".
    bool on_option(const std::string& option, app::Arguments& rest) override;
    /// Starts the services and opens the window. A service that cannot start does not stop the program.
    Result<void> start(ui::Window& window) override;
    /// Shows the window with no screens and no network.
    Result<void> start_screenshot(ui::Root& root) override;
    /// Closes the window, then the port.
    void stop() override;

    /// Gives the services, so that a derived program can send its songs to the screens and to the phones.
    [[nodiscard]] VenueServices& services() noexcept { return services_; }

private:
    /// Opens the stores of the window.
    [[nodiscard]] Result<void> open_stores(const db::Config& database);
    /// Reads the settings of the guest page, and prepares their save.
    void load_guest_settings();
    /// Keeps the service of the screens or its problem, and makes the window.
    VenueWindow& open_window(ui::Root& root, Result<std::unique_ptr<venue_screens::ScreenService>> screens);
    /// Gives the file with the settings of the guest page.
    [[nodiscard]] std::filesystem::path guest_file() const { return settings_folder() / "guests.json"; }

    VenueProgramInfo info_;
    VenueServices services_;
    std::unique_ptr<VenueWindow> window_;  ///< It uses the services, so it comes after them.
};

}  // namespace dc::venue_ui
