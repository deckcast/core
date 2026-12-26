// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/guest_page.hpp>

#include "id_table.hpp"
#include "setting_fields.hpp"

#include <deckcast/app/form.hpp>
#include <deckcast/base/text.hpp>

#include <algorithm>
#include <iterator>
#include <utility>

namespace dc::venue_ui {

namespace {

using detail::minute_ms;
using venue::GuestMessage;
using venue::TextProblem;
using venue::TextState;

/// The time after which the messages are read again without a change.
constexpr s64 refresh_ms = 600'000;

/// Gives the state of a message in one or two words.
const char* state_text(const GuestMessage& message) noexcept {
    if (message.can_show()) {
        return "On the screens";
    }
    switch (message.problem) {
        case TextProblem::blocked_word: return "Blocked word";
        case TextProblem::link: return "Has a link";
        case TextProblem::none: break;
    }
    return "New";
}

/// Gives a number and a word, for example "1 song" or "3 songs".
std::string count_text(s64 count, const std::string& word) {
    return std::to_string(count) + " " + word + (count == 1 ? "" : "s");
}

/// Gives the words as a text with one word on each line.
std::string lines_of(const std::vector<std::string>& words) {
    std::string text;
    for (const std::string& word : words) {
        text += word + "\n";
    }
    return text;
}

/// Reads the lines of a text, without the empty ones.
std::vector<std::string> words_of(std::string_view text) {
    std::vector<std::string> words;
    while (!text.empty()) {
        const usize end = std::min(text.find('\n'), text.size());
        if (const auto word = text::trim(text.substr(0, end)); !word.empty()) {
            words.emplace_back(word);
        }
        text.remove_prefix(std::min(end + 1, text.size()));
    }
    return words;
}

}  // namespace

/// Keeps the clock for the time of an answer.
GuestLink::GuestLink(GuestStores stores, app::Post post, std::function<s64()> now)
    : Base(std::make_unique<GuestStores>(std::move(stores)), std::move(post), now, refresh_ms),
      clock_(std::move(now)) {}

/// Waits here, because the work uses the virtual functions.
GuestLink::~GuestLink() {
    stop_worker();
}

/// The selection of this link is the night.
void GuestLink::show(venue::NightId night) {
    edit([night](GuestStores&, venue::NightId& shown) -> Result<void> {
        shown = night;
        return {};
    });
}

/// Gives the state on the screen to the store, which refuses the change when the state is different now.
void GuestLink::answer(const GuestMessage& message, TextState state) {
    edit([id = message.id, night = message.night, seen = message.state, state, now = clock_()](
             GuestStores& stores, venue::NightId&) { return stores.guests->set_state(night, id, state, now, seen); });
}

/// Uses the night of the message, because the page can show a different night when the work runs.
void GuestLink::block(const GuestMessage& message) {
    edit([phone = message.phone, night = message.night, now = clock_()](GuestStores& stores, venue::NightId&) {
        return venue::block_phone(*stores.guests, *stores.requests, night, phone, now);
    });
}

/// Compares the name of the entity.
bool GuestLink::concerns(const db::Change& change) const {
    return change.module == venue::module && change.entity == "guests";
}

/// Puts the messages that wait first, because they need an answer.
Result<GuestInbox> GuestLink::read(GuestStores& stores, venue::NightId& night, s64) {
    GuestInbox inbox;
    inbox.night = night;
    if (night == 0) {
        return inbox;
    }
    for (const TextState state : {TextState::waiting, TextState::shown}) {
        auto found = stores.guests->messages(night, state);
        if (!found) {
            return found.error();
        }
        std::ranges::move(found.value(), std::back_inserter(inbox.messages));
    }
    return inbox;
}

/// Builds the four panels. The link calls the page on the UI thread only.
GuestPage::GuestPage(ui::Root& root, ui::Stack& column, app::Post post, GuestStores stores, Options options)
    : Page(root, post), options_(std::move(options)), link_(std::move(stores), std::move(post), options_.now) {
    column.set_gap(12);
    add_notices(column);
    auto& row = column.emplace<ui::Stack>(ui::Axis::horizontal, 12.0F);
    row.set_flex(1);
    auto& left = row.emplace<ui::Stack>(ui::Axis::vertical, 12.0F);
    left.set_flex(2);
    build_switches(left);
    build_address(left);
    auto& right = row.emplace<ui::Stack>(ui::Axis::vertical, 12.0F);
    right.set_flex(3);
    build_messages(right);
    build_limits(right);
    show_address({});
    show_phones(0);
    show_inbox({});

    link_.on_view([this](const GuestInbox& inbox) { show_inbox(inbox); });
    link_.on_error([this](const Error& error) {
        show_notice(ui::NoticeKind::warning, "The message did not change",
                    error.code == ErrorCode::conflict ? "A different person answered it first." : error.message);
    });
    link_.on_connection([this](const std::string& problem) {
        show_notice(ui::NoticeKind::warning, problem.empty() ? "" : "No connection to the database", problem);
    });
}

/// Each switch saves at once.
void GuestPage::build_switches(ui::Stack& column) {
    auto form = std::make_unique<app::Form>();
    detail::SettingFields fields(*form, [this] { options_.save(options_.settings); });
    fields.check("Ask the DJ for a song, and vote", options_.settings.songs_on);
    fields.check("Sign up to sing", options_.settings.singing_on);
    fields.check("Send a message to the screens", options_.settings.messages_on);
    form->add_note("A message waits here until you approve it.");
    column.emplace<ui::Panel>("What guests can do").set_body(std::move(form));
}

/// Puts the code above the address, so that a long address has all the width.
void GuestPage::build_address(ui::Stack& column) {
    auto body = std::make_unique<ui::Stack>(ui::Axis::vertical, 10.0F);
    body->set_align(ui::Align::center);
    code_ = &body->emplace<ui::QrView>(200.0F);
    code_->set_accessible_name("QR code of the address");
    address_ = &body->emplace<ui::Label>("", ui::TextRole::heading);
    phones_ = &body->emplace<ui::Label>("", ui::TextRole::caption);
    auto& panel = column.emplace<ui::Panel>("Address");
    panel.set_body(std::move(body));
    panel.set_flex(1);
}

/// Shows the full text below the table, because a cell is too short for it.
void GuestPage::build_messages(ui::Stack& column) {
    auto body = std::make_unique<ui::Stack>(ui::Axis::vertical, 10.0F);
    // The order of the rows is the order of the answers, so the columns do not sort.
    table_ =
        &body->emplace<detail::IdTable>(std::vector<ui::Column>{{"Time", 76, 0, ui::TextAlign::left, true, false},
                                                                {"From", 110, 0, ui::TextAlign::left, false, false},
                                                                {"Message", 160, 1, ui::TextAlign::left, false, false},
                                                                {"State", 116, 0, ui::TextAlign::left, false, false}});
    table_->set_accessible_name("Messages of the guests");
    table_->set_flex(1);
    table_->on_selection_change([this] { selection_changed(); });
    text_ = &body->emplace<ui::Label>("");
    text_->set_wrap(true);
    auto& buttons = body->emplace<ui::Stack>(ui::Axis::horizontal, 8.0F);
    const auto button = [&](const char* text, ui::ButtonKind kind, void (*action)(GuestPage&, const GuestMessage&)) {
        ui::Button& added = buttons.emplace<ui::Button>(text, kind);
        added.on_click([this, action] {
            if (const GuestMessage* message = selected()) {
                action(*this, *message);
            }
        });
        return &added;
    };
    show_button_ = button("Show", ui::ButtonKind::primary,
                          [](GuestPage& page, const GuestMessage& m) { page.link_.answer(m, TextState::shown); });
    decline_button_ = button("Decline", ui::ButtonKind::secondary,
                             [](GuestPage& page, const GuestMessage& m) { page.link_.answer(m, TextState::declined); });
    read_button_ = button("Read it", ui::ButtonKind::secondary, [](GuestPage& page, const GuestMessage& m) {
        page.read_.push_back(m.id);
        page.show_rows();
    });
    buttons.emplace<ui::Spacer>();
    block_button_ = button("Block phone", ui::ButtonKind::secondary,
                           [](GuestPage& page, const GuestMessage&) { page.ask_block(); });
    auto& panel = column.emplace<ui::Panel>("Messages");
    panel.set_body(std::move(body));
    panel.set_flex(1);
}

/// Each field saves at once.
void GuestPage::build_limits(ui::Stack& column) {
    auto form = std::make_unique<app::Form>(170.0F);
    detail::SettingFields fields(*form, [this] { options_.save(options_.settings); });
    venue::GuestSettings& s = options_.settings;
    fields.choice<s64>("Song requests", s.songs.songs,
                       {{1, "1 song"}, {2, "2 songs"}, {3, "3 songs"}, {5, "5 songs"}, {0, "No limit"}},
                       [](s64 count) { return count_text(count, "song"); });
    fields.choice<s64>("In this time", s.songs.window_ms,
                       {{15 * minute_ms, "15 minutes"}, {30 * minute_ms, "30 minutes"}, {60 * minute_ms, "1 hour"}},
                       duration_text);
    fields.choice<s64>("A song can come back", s.songs.again_ms,
                       {{60 * minute_ms, "After 1 hour"},
                        {120 * minute_ms, "After 2 hours"},
                        {240 * minute_ms, "After 4 hours"},
                        {720 * minute_ms, "On a different night"}},
                       [](s64 ms) { return "After " + duration_text(ms); });
    fields.choice<s64>("Songs to sing", s.most_waiting,
                       {{1, "1 at one time"}, {2, "2 at one time"}, {3, "3 at one time"}, {5, "5 at one time"}},
                       [](s64 count) { return std::to_string(count) + " at one time"; });
    fields.choice<s64>("Messages in " + duration_text(s.messages.window_ms), s.messages.messages,
                       {{1, "1 message"}, {3, "3 messages"}, {5, "5 messages"}, {10, "10 messages"}, {0, "No limit"}},
                       [](s64 count) { return count_text(count, "message"); });
    fields.check("Ask for a name before the first request", s.rules.ask_name);
    fields.check("Use the word filter on names and messages", s.rules.filter_words);
    words_button_ = &form->emplace<ui::Stack>(ui::Axis::horizontal, 8.0F).emplace<ui::Button>("");
    words_button_->on_click([this] { edit_words(); });
    show_word_count();
    column.emplace<ui::Panel>("Limits").set_body(std::move(form));
}

/// Shows the address without the protocol, because it is easier to type.
void GuestPage::show_address(const std::string& address) {
    on_ = code_->set_text(address);
    constexpr std::string_view http = "http://";
    address_->set_text(!on_                        ? "The guest page is off"
                       : address.starts_with(http) ? address.substr(http.size())
                                                   : address);
    phones_->set_visible(on_);
    relayout();
}

/// Uses words that also fit no phones.
void GuestPage::show_phones(usize phones) {
    phones_->set_text(count_text(static_cast<s64>(phones), "phone") + " on the page now");
    relayout();
}

/// Forgets the messages that are gone, so that the list does not grow.
void GuestPage::show_inbox(const GuestInbox& inbox) {
    inbox_ = inbox;
    std::erase_if(read_, [this](venue::GuestMessageId id) {
        return std::ranges::find(inbox_.messages, id, &GuestMessage::id) == inbox_.messages.end();
    });
    show_rows();
}

/// Hides the name too, because the blocked word can be in it.
void GuestPage::show_rows() {
    std::vector<s64> ids;
    std::vector<std::vector<std::string>> rows;
    for (const GuestMessage& m : inbox_.messages) {
        const bool hide = hidden(m);
        ids.push_back(m.id);
        rows.push_back({options_.clock.time(m.at_ms),
                        hide             ? "Hidden"
                        : m.name.empty() ? "No name"
                                         : m.name,
                        hide ? "Hidden" : m.text, state_text(m)});
    }
    table_->set_rows(root_.context(), std::move(ids), std::move(rows));
    selection_changed();
}

/// The staff must read a hidden text before it can go on the screens.
void GuestPage::selection_changed() {
    const GuestMessage* message = selected();
    const bool hide = message != nullptr && hidden(*message);
    const bool on_screen = message != nullptr && message->can_show();
    if (message == nullptr) {
        text_->set_text(inbox_.night == 0         ? "There is no night now."
                        : inbox_.messages.empty() ? "No message waits."
                                                  : "Select a message to answer it.");
    } else {
        text_->set_text(!hide ? "“" + message->text + "”"
                        : message->problem == TextProblem::link
                            ? "This message has a link. Read it before you show it."
                            : "This message has a blocked word. Read it before you show it.");
    }
    show_button_->set_enabled(message != nullptr && !hide && !on_screen);
    decline_button_->set_enabled(message != nullptr);
    decline_button_->set_text(on_screen ? "Take off the screens" : "Decline");
    read_button_->set_visible(hide);
    block_button_->set_enabled(message != nullptr);
    relayout();
}

/// Finds the message by its ID.
const GuestMessage* GuestPage::selected() const {
    const auto id = table_->selected_id();
    const auto found = id ? std::ranges::find(inbox_.messages, *id, &GuestMessage::id) : inbox_.messages.end();
    return found == inbox_.messages.end() ? nullptr : &*found;
}

/// A message on the screens is not hidden, because a person approved it.
bool GuestPage::hidden(const GuestMessage& message) const {
    return !message.can_show() && message.problem != TextProblem::none &&
           std::ranges::find(read_, message.id) == read_.end();
}

/// Keeps a copy of the message, because the list can change while the dialog is open.
void GuestPage::ask_block() {
    const GuestMessage* message = selected();
    if (message == nullptr) {
        return;
    }
    auto dialog = std::make_unique<app::FormDialog>("Block this phone?", 460.0F, "Block");
    dialog->form()
        .add_note(
            "The messages and the song requests of this phone go away, and it can send no more tonight. "
            "Its songs to sing stay in the rotation.")
        .set_wrap(true);
    dialog->on_save([this, copy = *message]() -> std::string {
        link_.block(copy);
        return {};
    });
    open_dialog(std::move(dialog));
}

/// Shows the words only in the dialog, because guests can see the screen of the program.
void GuestPage::edit_words() {
    auto dialog = std::make_unique<app::FormDialog>("Blocked words", 460.0F);
    dialog->form()
        .add_note("Type one word on each line. The filter ignores accents and capital letters.")
        .set_wrap(true);
    auto& field = dialog->form().emplace<ui::TextArea>(lines_of(options_.settings.rules.blocked_words));
    field.set_accessible_name("Blocked words");
    field.set_rows(8);
    dialog->on_save([this, &field]() -> std::string {
        options_.settings.rules.blocked_words = words_of(field.text());
        options_.save(options_.settings);
        show_word_count();
        return {};
    });
    open_dialog(std::move(dialog));
}

/// Tells also that the list is empty, because the filter does nothing then.
void GuestPage::show_word_count() {
    const auto count = static_cast<s64>(options_.settings.rules.blocked_words.size());
    words_button_->set_text(count == 0 ? "Add blocked words" : "Edit " + count_text(count, "blocked word"));
    relayout();
}

}  // namespace dc::venue_ui
