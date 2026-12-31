// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/venue_program.hpp>

#include <deckcast/base/folders.hpp>
#include <deckcast/base/log.hpp>
#include <deckcast/base/process.hpp>
#include <deckcast/base/settings.hpp>
#include <deckcast/base/time_zone.hpp>
#include <deckcast/db/profile.hpp>
#include <deckcast/library/song_requests.hpp>
#include <deckcast/net/local_service.hpp>
#include <deckcast/server/live.hpp>

#include <charconv>
#include <chrono>
#include <system_error>
#include <utility>

namespace dc::venue_ui {

namespace {

/// The seconds between two ticks: while the quiz runs, and at other times.
constexpr f64 quiz_tick_s = 0.1;
constexpr f64 quiet_tick_s = 1.0;

/// The start of the keys in the settings file.
constexpr const char* guest_prefix = "guests";

/// Gives the present time in milliseconds since 1970.
s64 now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

/// Gives the choice of a new screen.
venue_screens::ScreenChoice first_choice(const VenueProgramInfo& info) {
    return {info.shows.empty() ? venue_screens::ScreenShow::name : info.shows.front(), {}};
}

/// Gives the color of a product as 0xRRGGBB. White text is easy to read on the colors of the light mode.
u32 color_of(ui::Product product) {
    const ui::Color color = ui::product_color(product, ui::Mode::light);
    return (u32{color.r} << 16U) | (u32{color.g} << 8U) | color.b;
}

}  // namespace

/// The status bar has the address, because a person must type it on a screen when the network blocks the search.
VenueWindow::VenueWindow(ui::Root& root, app::Post post, const VenueProgramInfo& info, VenueServices& services)
    : MainWindow(root, std::move(post)), services_(services) {
    const std::vector<std::pair<const char*, const char*>> pages{
        {"view.night", "Night"}, {"view.guests", "Guests"}, {"view.quiz", "Quiz"}, {"view.screens", "Screens"}};
    std::vector<std::string> ids;
    for (const auto& [id, label] : pages) {
        add_command({.id = id,
                     .label = label,
                     .hot_key = "Ctrl+" + std::to_string(ids.size() + 1),
                     .action = [this, page = ids.size()] { show_page(page); }});
        ids.emplace_back(id);
    }
    add_app_commands("Exit", info.application.title);
    add_lock_commands();
    add_menus(
        {{"File", {"app.settings", "-", "app.lock", "-", "app.exit"}},
         {"View", {"view.night", "view.guests", "view.quiz", "view.screens", "-", "app.full_screen", mode_menu()}},
         {"Help", {"app.about"}}});
    auto& tabs = add_header().emplace<app::PageTabs>(commands(), ids);
    use_navigation(tabs);
    auto& stack = add_body<app::PageStack>();
    stack.set_padding(ui::Insets::all(12));
    use_pages(stack);
    ui::Stack& night = stack.add_page();
    ui::Stack& guests = stack.add_page();
    ui::Stack& quiz = stack.add_page();
    ui::Stack& screens = stack.add_page();
    add_night_pages(info, night, guests, quiz);

    venue_screens::ScreenService* service = services_.screens.get();
    if (service != nullptr) {
        screens_ = std::make_unique<ScreensPage>(root_, screens, post_, service->screens(),
                                                 ScreensPage::Options{info.shows, now_ms});
    } else {
        app::fill_plan_page(screens, "The screens do not work now", services_.screens_problem,
                            "Correct the problem, then start " + info.name + " again.");
    }
    const bool open = service != nullptr && service->port() != 0;
    add_status_bar(open ? "Ready" : "No connection for the screens",
                   open ? "Address for the screens: " + computer_name() + ":" + std::to_string(service->port()) : "");
    show_page(0);
    show_guest_state();
    start_ticks(quiet_tick_s);
}

/// All the pages use the database, so one problem closes them. A new message goes to the screens at once.
void VenueWindow::add_night_pages(const VenueProgramInfo& info, ui::Stack& night, ui::Stack& guests, ui::Stack& quiz) {
    if (services_.nights == nullptr || services_.phones.guests == nullptr || services_.phones.requests == nullptr ||
        services_.quiz == nullptr) {
        for (ui::Stack* page : {&night, &guests, &quiz}) {
            app::fill_plan_page(*page, "The database does not open", services_.database_problem,
                                "Correct the problem, then start " + info.name + " again.");
        }
        return;
    }
    const VenueClock clock(TimeZone::local());
    night_ = std::make_unique<NightPage>(
        root_, night, post_, std::move(services_.nights),
        NightPage::Options{.app = ui::to_string(info.application.product), .clock = clock, .now = now_ms});
    guests_ = std::make_unique<GuestPage>(
        root_, guests, post_, std::move(services_.phones),
        GuestPage::Options{.clock = clock,
                           .now = now_ms,
                           .settings = services_.guest_settings,
                           .save =
                               [this](const venue::GuestSettings& settings) {
                                   if (services_.guests) {
                                       services_.guests->apply(settings);
                                   }
                                   if (services_.save_guests) {
                                       services_.save_guests(settings);
                                   }
                               },
                           .has_songs = services_.guests && services_.guests->has_songs(),
                           .has_songs_to_sing = services_.guests && services_.guests->has_songs_to_sing()});
    if (services_.screens) {
        venue_screens::RoomScreens& screens = services_.screens->screens();
        rota_.emplace([&screens](const venue::GuestMessage& message,
                                 s64 ends_ms) { screens.send({message.text, message.name}, {}, ends_ms); },
                      [&screens] { screens.end_messages(); });
        guests_->link().on_view([this](const GuestInbox& inbox) { rota_->update(inbox, now_ms()); });
        quiz_screen_.emplace(
            [&screens](std::optional<client::ZoneContent> content) { screens.set_quiz(std::move(content)); });
    }
    add_quiz_page(quiz);
}

/// The programs have no player yet, so the questions have no sound. A new view shows on the screens at once.
void VenueWindow::add_quiz_page(ui::Stack& column) {
    QuizPage::Options options;
    options.now = now_ms;
    options.phones_on = [this] { return guests_->settings().quiz_on; };
    options.block = [this](venue::NightId night, venue::PhoneId phone) { guests_->link().block(night, phone); };
    quiz_ = std::make_unique<QuizPage>(root_, column, post_, std::move(services_.quiz), std::move(options));
    quiz_->link().on_view([this](const QuizView& /*view*/) { show_quiz(now_ms()); });
}

/// The page made the picture before this call.
void VenueWindow::show_quiz(s64 now) {
    const bool active = quiz_->picture().has_value();
    if (quiz_screen_) {
        quiz_screen_->update(quiz_->picture(), now, server::live_time_ns());
    }
    if (rota_) {
        rota_->set_held(active, now);
    }
    start_ticks(active || quiz_->view().hosting ? quiz_tick_s : quiet_tick_s);
}

/// Works on each page, because it also ends the messages on the screens. The other pages keep their one second while
/// the quiz needs more ticks.
void VenueWindow::on_tick() {
    const s64 now = now_ms();
    if (quiz_) {
        const bool fast = quiz_->picture().has_value() || quiz_->view().hosting;
        quiz_->tick();
        show_quiz(now);
        if (fast && now >= ticked_ms_ && now - ticked_ms_ < 1000) {
            return;
        }
    }
    ticked_ms_ = now;
    if (night_ && guests_) {
        night_->tick();
        follow_night(now);
        guests_->tick();
        show_guest_state();
    }
    if (rota_) {
        rota_->tick(now);
    }
    if (screens_) {
        screens_->tick();
    }
}

/// The night on the page can be a different one, because the staff also plans the next nights there.
void VenueWindow::follow_night(s64 now) {
    const venue::Night* tonight = night_->view().tonight(now);
    const venue::NightId id = tonight != nullptr ? tonight->id : 0;
    const std::string venue = tonight != nullptr ? tonight->venue : "";
    if (id == tonight_ && venue == venue_) {
        return;
    }
    if (id != tonight_) {
        guests_->show_night(id);
        quiz_->show_night(id);
    }
    tonight_ = id;
    venue_ = venue;
    if (services_.guests) {
        services_.guests->site().set_night(id, venue);
    }
}

/// Reads the address again and again, because a computer can change its network while the program runs.
void VenueWindow::show_guest_state() {
    if (!guests_ || !services_.guests || !services_.screens) {
        return;
    }
    const u16 port = services_.screens->plain_port();
    const std::string address = port == 0 ? "" : venue_web::guest_address(net::local_address(), port);
    if (address != address_) {
        address_ = address;
        guests_->show_address(address);
    }
    if (const usize phones = services_.guests->site().phones_now(); phones != phones_) {
        phones_ = phones;
        guests_->show_phones(phones);
    }
}

/// Keeps a copy, because the base class has only its own part.
VenueProgram::VenueProgram(VenueProgramInfo info) : Application(info.application), info_(std::move(info)) {}

/// Uses the data folder of the suite and the name of the program file.
std::filesystem::path VenueProgram::screens_folder() const {
    return user_data_folder() / info_.application.program / "screens";
}

/// The first connection also makes the folder of an SQLite file.
Result<db::Config> VenueProgram::database() const {
    const auto profile = db::find_profile();
    if (!profile) {
        return profile.error();
    }
    if (const auto opened = db::open_profile(profile.value()); !opened) {
        return opened.error();
    }
    return db::resolve(profile.value());
}

/// A text that is not a port keeps the usual port.
bool VenueProgram::on_option(const std::string& option, app::Arguments& rest) {
    if (option != "--port" && option != "--guest-port") {
        return false;
    }
    u16& port = option == "--port" ? info_.port : info_.guest_port;
    const std::string text = rest.next().value_or("");
    (void)std::from_chars(text.data(), text.data() + text.size(), port);
    return true;
}

/// The page of the night, the messages, the requests and the quiz each have a connection, because each has a worker
/// thread.
Result<void> VenueProgram::open_stores(const db::Config& database) {
    const std::string app = ui::to_string(info_.application.product);
    auto nights = venue::NightStore::open(database, app);
    if (!nights) {
        return nights.error();
    }
    auto guests = venue::GuestStore::open(database, app);
    if (!guests) {
        return guests.error();
    }
    auto requests = library::RequestStore::open(database, "floor", app);
    if (!requests) {
        return requests.error();
    }
    auto quiz = venue::QuizStore::open(database, app);
    if (!quiz) {
        return quiz.error();
    }
    services_.nights = std::move(nights).value();
    services_.quiz = std::move(quiz).value();
    services_.phones = {std::move(guests).value(), std::move(requests).value()};
    return {};
}

/// A missing file gives the defaults. A failure to save goes to the log, as for the other settings.
void VenueProgram::load_guest_settings() {
    if (const auto file = Settings::load(guest_file())) {
        services_.guest_settings = venue::GuestSettings::read(file.value(), guest_prefix);
    }
    services_.save_guests = [file = guest_file()](const venue::GuestSettings& settings) {
        Settings out;
        settings.write(out, guest_prefix);
        std::error_code failed;
        std::filesystem::create_directories(file.parent_path(), failed);  // save() tells a failure.
        if (const auto saved = out.save(file); !saved) {
            log::warning("Cannot save the settings of the guest page: " + saved.error().message);
        }
    };
}

/// A failure goes to the window, because the other parts of the program still work.
Result<void> VenueProgram::start(ui::Window& window) {
    load_guest_settings();
    auto config = database();
    auto opened = config ? open_stores(config.value()) : Result<void>(config.error());
    if (opened) {
        venue_web::GuestService::Options options;
        options.app = ui::to_string(info_.application.product);
        options.site.accent = color_of(info_.application.product);
        auto guests = venue_web::GuestService::open(config.value(), std::move(options));
        if (guests) {
            services_.guests = std::move(guests).value();
            services_.guests->apply(services_.guest_settings);
        } else {
            opened = guests.error();
        }
    }
    services_.database_problem = opened ? "" : opened.error().message;

    venue_screens::ScreenServiceSettings settings;
    settings.folder = screens_folder();
    settings.name = venue_screens::service_name(info_.name);
    settings.product = ui::to_string(info_.application.product);
    settings.port = info_.port;
    settings.first = first_choice(info_);
    if (services_.guests) {
        settings.plain = {std::string(venue_web::guest_path), info_.guest_port};
    }
    attach(open_window(window.root(), venue_screens::ScreenService::start(settings, [this](server::Api& api) {
                           if (services_.guests) {
                               services_.guests->add_routes(api.router);
                           }
                       })));
    return {};
}

/// The status bar shows that no screen can connect. The stores are in memory.
Result<void> VenueProgram::start_screenshot(ui::Root& root) {
    if (const auto opened = open_stores({}); !opened) {
        services_.database_problem = opened.error().message;
    }
    open_window(root, venue_screens::ScreenService::offline(first_choice(info_)));
    return {};
}

/// The pages wait for their worker threads, which use the services. The server uses the guest page, so it ends first.
void VenueProgram::stop() {
    window_.reset();
    services_.screens.reset();
    services_.guests.reset();
}

/// The window shows the problem.
VenueWindow& VenueProgram::open_window(ui::Root& root, Result<std::unique_ptr<venue_screens::ScreenService>> screens) {
    services_.screens_problem = screens ? "" : screens.error().message;
    services_.screens = screens ? std::move(screens).value() : nullptr;
    window_ = std::make_unique<VenueWindow>(
        root, [this](std::function<void()> task) { post(std::move(task)); }, info_, services_);
    return *window_;
}

}  // namespace dc::venue_ui
