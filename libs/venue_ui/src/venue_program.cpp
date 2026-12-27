// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/venue_program.hpp>

#include <deckcast/base/folders.hpp>
#include <deckcast/base/process.hpp>

#include <charconv>
#include <chrono>
#include <utility>

namespace dc::venue_ui {

namespace {

/// Gives the present time in milliseconds since 1970.
s64 now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

/// Gives the choice of a new screen.
venue_screens::ScreenChoice first_choice(const VenueProgramInfo& info) {
    return {info.shows.empty() ? venue_screens::ScreenShow::name : info.shows.front(), {}};
}

}  // namespace

/// The status bar has the address, because a person must type it on a screen when the network blocks the search.
VenueWindow::VenueWindow(ui::Root& root, app::Post post, const VenueProgramInfo& info,
                         venue_screens::ScreenService* service, const std::string& problem)
    : MainWindow(root, std::move(post)) {
    add_command({.id = "view.screens", .label = "Screens", .hot_key = "Ctrl+1", .action = [this] { show_page(0); }});
    add_app_commands("Exit", info.application.title);
    add_lock_commands();
    add_menus({{"File", {"app.settings", "-", "app.lock", "-", "app.exit"}},
               {"View", {"view.screens", "-", "app.full_screen", mode_menu()}},
               {"Help", {"app.about"}}});
    stack_ = &add_body<app::PageStack>();
    stack_->set_padding(ui::Insets::all(12));
    use_pages(*stack_);
    ui::Stack& page = stack_->add_page();
    if (service != nullptr) {
        screens_ = std::make_unique<ScreensPage>(root_, page, post_, service->screens(),
                                                 ScreensPage::Options{info.shows, now_ms});
    } else {
        app::fill_plan_page(page, "The screens do not work now", problem,
                            "Correct the problem, then start " + info.name + " again.");
    }
    const bool open = service != nullptr && service->port() != 0;
    add_status_bar(open ? "Ready" : "No connection for the screens",
                   open ? "Address for the screens: " + computer_name() + ":" + std::to_string(service->port()) : "");
    start_ticks(1.0);
}

/// Works on each page, because it also ends the messages on the screens.
void VenueWindow::on_tick() {
    if (screens_) {
        screens_->tick();
    }
}

/// Keeps a copy, because the base class has only its own part.
VenueProgram::VenueProgram(VenueProgramInfo info) : Application(info.application), info_(std::move(info)) {}

/// Uses the data folder of the suite and the name of the program file.
std::filesystem::path VenueProgram::screens_folder() const {
    return user_data_folder() / info_.application.program / "screens";
}

/// A text that is not a port keeps the usual port.
bool VenueProgram::on_option(const std::string& option, app::Arguments& rest) {
    if (option != "--port") {
        return false;
    }
    const std::string text = rest.next().value_or("");
    (void)std::from_chars(text.data(), text.data() + text.size(), info_.port);
    return true;
}

/// A failure of the service goes to the window, because the other parts of the program still work.
Result<void> VenueProgram::start(ui::Window& window) {
    venue_screens::ScreenServiceSettings settings;
    settings.folder = screens_folder();
    settings.name = venue_screens::service_name(info_.name);
    settings.product = ui::to_string(info_.application.product);
    settings.port = info_.port;
    settings.first = first_choice(info_);
    attach(open_window(window.root(), venue_screens::ScreenService::start(settings)));
    return {};
}

/// The status bar shows that no screen can connect.
Result<void> VenueProgram::start_screenshot(ui::Root& root) {
    open_window(root, venue_screens::ScreenService::offline(first_choice(info_)));
    return {};
}

/// The page waits for its worker thread, which uses the service.
void VenueProgram::stop() {
    window_.reset();
    service_.reset();
}

/// The window shows the problem.
VenueWindow& VenueProgram::open_window(ui::Root& root, Result<std::unique_ptr<venue_screens::ScreenService>> service) {
    const std::string problem = service ? "" : service.error().message;
    service_ = service ? std::move(service).value() : nullptr;
    window_ = std::make_unique<VenueWindow>(
        root, [this](std::function<void()> task) { post(std::move(task)); }, info_, service_.get(), problem);
    return *window_;
}

}  // namespace dc::venue_ui
