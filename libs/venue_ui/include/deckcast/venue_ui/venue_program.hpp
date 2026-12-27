// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The frame that Floor and Vox share: the program, which starts the service for the screens, and its window.

#include <deckcast/app/application.hpp>
#include <deckcast/app/main_window.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/venue_screens/screen_service.hpp>
#include <deckcast/venue_ui/screens_page.hpp>

#include <filesystem>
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
};

/// The main window of a program of a venue. A program derives its window to add its own pages.
class VenueWindow : public app::MainWindow {
public:
    /// Builds the window. A null service shows the problem in place of the page of the screens. The service must live
    /// longer than the window.
    VenueWindow(ui::Root& root, app::Post post, const VenueProgramInfo& info, venue_screens::ScreenService* service,
                const std::string& problem);

    /// Gives the page of the screens, or nullptr when the service did not start.
    [[nodiscard]] ScreensPage* screens_page() const noexcept { return screens_.get(); }

protected:
    /// Reads the state of the screens.
    void on_tick() override;

private:
    app::PageStack* stack_{nullptr};
    std::unique_ptr<ScreensPage> screens_;
};

/// A program of a venue. It reads the option "--port N", which replaces the port for the screens.
class VenueProgram : public app::Application {
public:
    /// Keeps the fixed data.
    explicit VenueProgram(VenueProgramInfo info);

    /// Gives the folder for the database and the certificate of the screens. Tests can override it.
    [[nodiscard]] virtual std::filesystem::path screens_folder() const;

    /// Gives the window, or nullptr before the start.
    [[nodiscard]] VenueWindow* window() const noexcept { return window_.get(); }

protected:
    /// Reads "--port N".
    bool on_option(const std::string& option, app::Arguments& rest) override;
    /// Starts the service and opens the window. A service that cannot start does not stop the program.
    Result<void> start(ui::Window& window) override;
    /// Shows the window with no screens and no network.
    Result<void> start_screenshot(ui::Root& root) override;
    /// Closes the window, then the port.
    void stop() override;

    /// Gives the service, so that a derived program can send its songs to the screens. It is null when the service did
    /// not start.
    [[nodiscard]] venue_screens::ScreenService* service() const noexcept { return service_.get(); }

private:
    /// Keeps the service or its problem, and makes the window.
    VenueWindow& open_window(ui::Root& root, Result<std::unique_ptr<venue_screens::ScreenService>> service);

    VenueProgramInfo info_;
    std::unique_ptr<venue_screens::ScreenService> service_;
    std::unique_ptr<VenueWindow> window_;  ///< It uses the service, so it comes after it.
};

}  // namespace dc::venue_ui
