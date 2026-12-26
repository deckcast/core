// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/clock.hpp>
#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/log.hpp>
#include <deckcast/client/program_search.hpp>
#include <deckcast/client/screen_link.hpp>
#include <deckcast/client/slow_key.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <list>
#include <system_error>
#include <utility>

namespace dc::client {

namespace {

using nlohmann::json;
using Clock = std::chrono::steady_clock;

/// The close code of a token that the program does not know (dc_server: CloseCode::signed_out).
constexpr u16 signed_out = 4401;

/// The most programs that get an offer at the same time. Each one needs a thread.
constexpr usize max_offers = 8;

/// A program that is not in this number of searches gets no more offers.
constexpr int max_missed = 3;

/// The values of the file and their members.
constexpr std::pair<const char*, std::string PairedServer::*> program_values[] = {
    {"url", &PairedServer::url},   {"server_key", &PairedServer::server_key}, {"token", &PairedServer::token},
    {"name", &PairedServer::name}, {"server", &PairedServer::server},
};

/// Adds the protocol that a person can leave out.
std::string full_address(const std::string& address) {
    return address.empty() || address.find("://") != std::string::npos ? address : "https://" + address;
}

/// Offers the screen to many programs at the same time. The first one that knows the code ends all the offers.
class Offers {
public:
    /// Keeps the values of the screen. accepted is called on a thread of an offer.
    Offers(const std::string& device, const std::string& name, PairingCode& code, std::function<void()> accepted)
        : device_(device), name_(name), code_(code), accepted_(std::move(accepted)) {}

    /// Ends the offers.
    ~Offers() { end(); }

    Offers(const Offers&) = delete;
    Offers& operator=(const Offers&) = delete;

    /// Starts an offer for each new address, and ends the offers for the addresses that are missing for some time.
    void update(const std::vector<std::string>& urls) {
        for (Offer& offer : offers_) {
            offer.missed = std::ranges::find(urls, offer.url) == urls.end() ? offer.missed + 1 : 0;
            offer.stop = offer.stop || offer.missed >= max_missed;
        }
        std::erase_if(offers_, [](Offer& offer) {
            if (offer.stop) {
                offer.thread.join();
            }
            return offer.stop.load();
        });
        for (const std::string& url : urls) {
            if (offers_.size() < max_offers && std::ranges::find(offers_, url, &Offer::url) == offers_.end()) {
                Offer& offer = offers_.emplace_back(url);
                offer.thread = std::thread([this, &offer] { run(offer); });
            }
        }
    }

    /// Ends all the offers and gives the program that accepted, if one did.
    std::optional<PairedServer> end() {
        for (Offer& offer : offers_) {
            offer.stop = true;
        }
        for (Offer& offer : offers_) {
            offer.thread.join();
        }
        offers_.clear();
        return std::exchange(result_, std::nullopt);
    }

private:
    /// The offer to one program.
    struct Offer {
        /// Keeps the address.
        explicit Offer(std::string address) : url(std::move(address)) {}

        std::string url;
        int missed{0};
        std::atomic<bool> stop{false};
        std::thread thread;
    };

    /// Works on one offer. Only the first result counts.
    void run(const Offer& offer) {
        auto paired = pair_with_server(offer.url, device_, name_, code_, offer.stop);
        if (!paired) {
            if (paired.error().code != ErrorCode::conflict) {
                log::warning("Cannot pair with " + offer.url + ": " + paired.error().message);
            }
            return;
        }
        {
            const std::lock_guard lock(mutex_);
            if (!result_) {
                result_ = std::move(paired).value();
            }
        }
        accepted_();
    }

    std::string device_;
    std::string name_;
    PairingCode& code_;
    std::function<void()> accepted_;
    std::mutex mutex_;
    std::optional<PairedServer> result_;
    std::list<Offer> offers_;  ///< A list, because the threads keep the addresses of the entries.
};

}  // namespace

/// Keeps the values.
ScreenLink::ScreenLink(ScreenLinkSettings settings, ScreenLinkEvents events)
    : settings_(std::move(settings)), events_(std::move(events)) {
    settings_.address = full_address(settings_.address);
}

/// Waits for the threads.
ScreenLink::~ScreenLink() {
    stop();
}

/// The thread does all the work.
void ScreenLink::start() {
    thread_ = std::thread([this] { run(); });
}

/// Sets the mark under the lock, so that the thread cannot miss it before it waits.
void ScreenLink::stop() {
    {
        const std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    changed_.notify_all();
    if (thread_.joinable()) {
        thread_.join();
    }
}

/// Copies the pointer, so that no network function runs under the lock.
void ScreenLink::report(const ScreenState& state) {
    std::string message = to_message(state);
    std::shared_ptr<LiveLink> link;
    {
        const std::lock_guard lock(mutex_);
        report_ = message;
        link = link_;
    }
    if (link) {
        (void)link->send(std::move(message));  // An offline link gets the report when it is online again.
    }
}

/// Copies the values.
std::optional<PairedServer> ScreenLink::program() const {
    const std::lock_guard lock(mutex_);
    return program_;
}

/// Uses the clock of the link.
s64 ScreenLink::clock() const {
    const std::lock_guard lock(mutex_);
    return link_ ? link_->clock().now() : monotonic_ns();
}

/// All the values of the program must be there.
ScreenLink::Memory ScreenLink::read_memory() const {
    Memory memory;
    if (const auto text = read_text_file(settings_.memory)) {
        const json object = json::parse(text.value(), nullptr, false);
        const auto read = [&object](const char* name) {
            const auto found = object.is_object() ? object.find(name) : object.end();
            return found != object.end() && found->is_string() ? found->get<std::string>() : std::string();
        };
        memory.device = read("device");
        PairedServer program;
        for (const auto& [name, member] : program_values) {
            program.*member = read(name);
        }
        if (!program.url.empty() && !program.server_key.empty() && !program.token.empty()) {
            memory.program = std::move(program);
        }
    }
    if (memory.device.empty()) {
        memory.device = random_hex(16).value_or("screen");
        write_memory(memory);
    }
    return memory;
}

/// Lets only the user of the player read the file, because it has the token.
void ScreenLink::write_memory(const Memory& memory) const {
    if (settings_.memory.empty()) {
        return;
    }
    json object{{"device", memory.device}};
    if (memory.program) {
        for (const auto& [name, member] : program_values) {
            object[name] = (*memory.program).*member;
        }
    }
    const auto written = write_file_atomic(
        settings_.memory, std::string_view(object.dump(2, ' ', false, json::error_handler_t::replace)), true);
    if (!written) {
        log::error("The screen cannot remember its program: " + written.error().message);
        return;
    }
    std::error_code ignored;  // A file system with no permissions, for example FAT.
    std::filesystem::permissions(settings_.memory,
                                 std::filesystem::perms::owner_read | std::filesystem::perms::owner_write, ignored);
}

/// Each turn of the loop is one pairing.
void ScreenLink::run() {
    Memory memory = read_memory();
    while (!stopping_) {
        if (!memory.program) {
            memory.program = pair(memory.device);
            if (!memory.program) {
                return;
            }
            write_memory(memory);
        }
        work(memory);
    }
}

/// Searches again and again, because a person can start the program after the screen.
std::optional<PairedServer> ScreenLink::pair(const std::string& device) {
    PairingCode code([this](const std::string& text) {
        if (events_.on_code) {
            events_.on_code(text);
        }
    });
    bool accepted = false;
    Offers offers(device, settings_.name, code, [this, &accepted] {
        {
            const std::lock_guard lock(mutex_);
            accepted = true;
        }
        changed_.notify_all();
    });
    // A known address needs no search.
    const std::vector<std::string> fixed(settings_.address.empty() ? 0 : 1, settings_.address);
    offers.update(fixed);
    while (true) {
        (void)code.get();  // Shows the code also when there is no program.
        std::vector<std::string> urls = fixed;
        for (ProgramInfo& program : find_programs(settings_.search_time, &stopping_, settings_.network)) {
            urls.push_back(std::move(program.url));
        }
        offers.update(urls);
        std::unique_lock lock(mutex_);
        if (changed_.wait_for(lock, settings_.search_every, [&] { return stopping_ || accepted; })) {
            lock.unlock();
            return offers.end();
        }
    }
}

/// Watches the link. A lost program can have a new address, and its key tells which one it is.
void ScreenLink::work(Memory& memory) {
    PairedServer& program = *memory.program;
    if (!settings_.address.empty()) {
        program.url = settings_.address;
    }
    LiveSettings live;
    live.url = program.url;
    live.token = program.token;
    live.server_key = program.server_key;
    live.path = screen_live_path;
    live.waits = settings_.waits;
    const auto link = std::make_shared<LiveLink>(
        std::move(live), LiveEvents{[this](std::string_view message) { use_message(message); },
                                    [this](LinkState state, const std::string& why) { use_state(state, why); }});
    {
        const std::lock_guard lock(mutex_);
        link_ = link;
        refused_ = false;
        lost_since_ = Clock::now();
    }
    use_program(program);
    link->start();

    auto next_search = Clock::now();
    std::unique_lock lock(mutex_);
    while (!stopping_ && !refused_) {
        if (state_ == LinkState::online) {
            changed_.wait(lock);
            continue;
        }
        const auto search_at = (std::max)(next_search, lost_since_ + settings_.lost_after);
        if (Clock::now() < search_at) {
            changed_.wait_until(lock, search_at);
            continue;
        }
        lock.unlock();
        for (const ProgramInfo& found : find_programs(settings_.search_time, &stopping_, settings_.network)) {
            if (found.server_key == program.server_key && found.url != program.url) {
                program.url = found.url;
                link->move_to(found.url);
                write_memory(memory);
                use_program(program);
                break;
            }
        }
        next_search = Clock::now() + settings_.search_every;
        lock.lock();
    }
    const bool refused = refused_;
    lock.unlock();
    link->stop();
    lock.lock();
    link_.reset();
    lock.unlock();
    if (refused) {
        log::info("The program \"" + program.server + "\" removed this screen.");
        memory.program.reset();
        write_memory(memory);
        const std::lock_guard relock(mutex_);
        program_.reset();
    }
}

/// Calls the event outside the lock.
void ScreenLink::use_program(const PairedServer& program) {
    {
        const std::lock_guard lock(mutex_);
        program_ = program;
    }
    if (events_.on_program) {
        events_.on_program(program);
    }
}

/// A message that is not correct has no effect, so the picture stays.
void ScreenLink::use_message(std::string_view message) const {
    auto read = read_screen_message(message);
    if (!read) {
        log::warning(read.error().message);
        return;
    }
    if (auto* layout = std::get_if<ScreenLayout>(&read.value()); layout != nullptr && events_.on_layout) {
        events_.on_layout(std::move(*layout));
    } else if (const auto* song = std::get_if<SongTime>(&read.value()); song != nullptr && events_.on_song) {
        events_.on_song(*song);
    }
}

/// Sends the last report to a program that came back, because it can have started again.
void ScreenLink::use_state(LinkState state, const std::string& why) {
    std::shared_ptr<LiveLink> link;
    std::string message;
    {
        const std::lock_guard lock(mutex_);
        if (state_ == LinkState::online && state != LinkState::online) {
            lost_since_ = Clock::now();
        }
        state_ = state;
        link = link_;
        message = report_;
        refused_ = refused_ || (link && link->close_code() == signed_out);
    }
    changed_.notify_all();
    if (link && state == LinkState::online && !message.empty()) {
        (void)link->send(std::move(message));
    }
    if (events_.on_state) {
        events_.on_state(state, why);
    }
}

}  // namespace dc::client
