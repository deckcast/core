// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The page on which the staff controls the guest page of the phones: what guests can do, the address, the messages
/// that wait for approval, and the limits. Floor and Vox show the same page.

#include <deckcast/app/page.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/db/store_link.hpp>
#include <deckcast/library/song_requests.hpp>
#include <deckcast/ui/ui.hpp>
#include <deckcast/venue/guest_desk.hpp>
#include <deckcast/venue/guest_store.hpp>
#include <deckcast/venue_ui/night_text.hpp>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace dc::venue_ui {

namespace detail {
class IdTable;
}  // namespace detail

/// The stores that the page uses on its worker thread. No other part of the program can use them.
struct GuestStores {
    std::unique_ptr<venue::GuestStore> guests;        ///< The phones and the messages.
    std::unique_ptr<library::RequestStore> requests;  ///< The requests. A block of a phone removes its requests.
};

/// The messages that the page shows.
struct GuestInbox {
    venue::NightId night{0};  ///< The night, or 0 for no night.
    std::vector<venue::GuestMessage>
        messages;  ///< The messages that wait, then those on the screens. The oldest first.
};

/// Reads the messages of one night, and does the changes of the staff in the order of the calls.
class GuestLink final : public db::StoreLink<GuestStores, venue::NightId, GuestInbox> {
    using Base = db::StoreLink<GuestStores, venue::NightId, GuestInbox>;

public:
    /// Uses the stores. now gives the present time in milliseconds since 1970. Any thread can call it.
    GuestLink(GuestStores stores, app::Post post, std::function<s64()> now);
    /// Waits for the worker thread.
    ~GuestLink();

    /// Shows the messages of a night. 0 shows none.
    void show(venue::NightId night);
    /// Approves or declines a message. A message that a second person changed first gives ErrorCode::conflict.
    void answer(const venue::GuestMessage& message, venue::TextState state);
    /// Blocks the phone of a message.
    void block(const venue::GuestMessage& message) { block(message.night, message.phone); }
    /// Blocks a phone in a night, for example the phone of a player of the quiz.
    void block(venue::NightId night, venue::PhoneId phone);

protected:
    /// Gives the connection of the messages.
    [[nodiscard]] db::Connection& connection_of(GuestStores& stores) override { return stores.guests->connection(); }
    /// Gives true for a change of the phones or the messages.
    [[nodiscard]] bool concerns(const db::Change& change) const override;
    /// Reads the messages.
    [[nodiscard]] Result<GuestInbox> read(GuestStores& stores, venue::NightId& night, s64 now_ms) override;

private:
    std::function<s64()> clock_;
};

/// The page of the staff for the phones of the guests.
///
/// The program calls tick() each second, and show_night() when the night changes. In save() it applies the settings to
/// its GuestDesk, for example with GuestSite::change().
class GuestPage final : public app::Page {
public:
    /// What the program gives to the page.
    struct Options {
        VenueClock clock{};                                     ///< The clock of the venue.
        std::function<s64()> now;                               ///< Gives the time in ms since 1970, on any thread.
        venue::GuestSettings settings;                          ///< The present settings.
        std::function<void(const venue::GuestSettings&)> save;  ///< Uses and saves the new settings.
        bool has_songs{true};          ///< Guests can request songs. Without them, the page has no fields for them.
        bool has_songs_to_sing{true};  ///< Guests can select a song to sing.
        bool has_quiz{true};           ///< The program shows the quiz on the phones.
    };

    /// Builds the page in a column.
    GuestPage(ui::Root& root, ui::Stack& column, app::Post post, GuestStores stores, Options options);

    /// Looks for new messages.
    void tick() { link_.poll(); }
    /// Shows the messages of a night. 0 is for no night.
    void show_night(venue::NightId night) { link_.show(night); }
    /// Shows the address as text and as a QR code. Use the IP address of the computer, because many phones do not find
    /// a computer by its name. An empty address tells that the page is off.
    void show_address(const std::string& address);
    /// Shows the number of phones that have the page open.
    void show_phones(usize phones);

    /// Gives the settings on the page.
    [[nodiscard]] const venue::GuestSettings& settings() const noexcept { return options_.settings; }
    /// Gives the link, for the tests.
    [[nodiscard]] GuestLink& link() noexcept { return link_; }

private:
    /// Builds the panel with the switches.
    void build_switches(ui::Stack& column);
    /// Builds the panel with the QR code.
    void build_address(ui::Stack& column);
    /// Builds the panel with the messages.
    void build_messages(ui::Stack& column);
    /// Builds the panel with the limits.
    void build_limits(ui::Stack& column);

    /// Shows new messages, and keeps the selected one.
    void show_inbox(const GuestInbox& inbox);
    /// Fills the table. A text with a problem is hidden until the staff reads it.
    void show_rows();
    /// Shows the full text of the selected message, and turns the buttons on or off.
    void selection_changed();
    /// Gives the selected message, or nullptr.
    [[nodiscard]] const venue::GuestMessage* selected() const;
    /// Tells if the text of a message is hidden.
    [[nodiscard]] bool hidden(const venue::GuestMessage& message) const;
    /// Asks before a block, because the page cannot bring the requests back.
    void ask_block();
    /// Opens the dialog with the blocked words.
    void edit_words();
    /// Shows the number of blocked words on the button.
    void show_word_count();

    Options options_;
    GuestInbox inbox_;
    std::vector<venue::GuestMessageId> read_;  ///< The messages with a problem that the staff read.
    bool on_{false};                           ///< The page has an address.

    ui::QrView* code_{nullptr};
    ui::Label* address_{nullptr};
    ui::Label* phones_{nullptr};
    detail::IdTable* table_{nullptr};
    ui::Label* text_{nullptr};
    ui::Button* show_button_{nullptr};
    ui::Button* read_button_{nullptr};
    ui::Button* decline_button_{nullptr};
    ui::Button* block_button_{nullptr};
    ui::Button* words_button_{nullptr};

    GuestLink link_;  ///< The last member, so that it stops first.
};

}  // namespace dc::venue_ui
