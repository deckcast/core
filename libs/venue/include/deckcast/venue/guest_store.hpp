// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The phones of the guests on the guest page of a night, and the messages that they send to the screens. Floor and
/// Vox open the same database, so the staff can answer a message in each program.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/venue/singers.hpp>
#include <deckcast/venue/venue_store.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::venue {

using PhoneId = s64;         ///< The ID of a phone in one night.
using GuestMessageId = s64;  ///< The ID of a message of a guest.

/// The state of a text of a guest. The numbers are in the database: do not change them.
enum class TextState : u8 {
    waiting = 0,   ///< No person examined it. It is not on a screen.
    shown = 1,     ///< A person approved it. The screens can show it.
    declined = 2,  ///< It must not be on a screen.
};

/// The problem that the word filter found. The numbers are in the database: do not change them.
enum class TextProblem : u8 {
    none = 0,          ///< No problem.
    blocked_word = 1,  ///< The text or the name has a blocked word.
    link = 2,          ///< The text has a web address.
};

/// Gives a text of a guest the approval of the staff. Each type with such a text derives from it, for example a message
/// and later a picture. A new text always waits, so no text is on a screen before a person approves it.
struct Moderated {
    TextState state{TextState::waiting};     ///< The state.
    TextProblem problem{TextProblem::none};  ///< The problem. The staff page then hides the text until a click.
    s64 changed_ms{0};                       ///< When a person changed the state last, or 0.

    /// Tells if the screens can show the text.
    [[nodiscard]] bool can_show() const noexcept { return state == TextState::shown; }
};

/// A phone that opened the guest page in a night.
struct GuestPhone {
    PhoneId id{0};        ///< The ID.
    NightId night{0};     ///< The night.
    std::string key;      ///< The secret key of the phone. Do not show it.
    std::string name;     ///< The name that the guest gave, or empty.
    SingerId singer{0};   ///< The singer with the songs of this phone, or 0.
    bool blocked{false};  ///< The staff blocked the phone. It can read the page, but it can do nothing.
};

/// A message of a guest to the screens.
struct GuestMessage : Moderated {
    GuestMessageId id{0};  ///< The ID.
    NightId night{0};      ///< The night.
    PhoneId phone{0};      ///< The phone.
    std::string name;      ///< The name of the guest at the time of the message.
    std::string text;      ///< The text. At most 200 bytes.
    s64 at_ms{0};          ///< When the guest sent it.
};

/// The phones and the messages of the guests in one database.
///
/// Each change records one change of the entity "guests" with the ID of the night. For one thread at a time.
class GuestStore : public OpenVenueStore<GuestStore> {
public:
    /// Finds the phone with a key in a night. Gives no value for a phone that did nothing yet.
    [[nodiscard]] Result<std::optional<GuestPhone>> find(NightId night, std::string_view key);

    /// Finds the phone with a key in a night, and adds it at its first visit.
    [[nodiscard]] Result<GuestPhone> visit(NightId night, std::string_view key);

    /// Gives one phone.
    [[nodiscard]] Result<GuestPhone> phone(NightId night, PhoneId phone);

    /// Changes the name of a phone.
    [[nodiscard]] Result<void> set_name(NightId night, PhoneId phone, std::string_view name);

    /// Connects a phone to its singer. 0 removes the connection.
    [[nodiscard]] Result<void> set_singer(NightId night, PhoneId phone, SingerId singer);

    /// Blocks a phone, or permits it again. A block also declines the messages of the phone that wait or that show.
    [[nodiscard]] Result<void> set_blocked(NightId night, PhoneId phone, bool blocked, s64 now_ms);

    /// Adds a message and gives its ID. The function uses the night, the phone, the name, the text, the problem and
    /// at_ms. The message always waits.
    [[nodiscard]] Result<GuestMessageId> add_message(const GuestMessage& message);

    /// Gives the messages of a night with a state, the oldest first.
    [[nodiscard]] Result<std::vector<GuestMessage>> messages(NightId night, TextState state);

    /// Gives the number of messages of a phone from a time.
    [[nodiscard]] Result<s64> messages_since(PhoneId phone, s64 at_ms);

    /// Approves or declines a message. A declined message can show later, and a message that shows can go away.
    /// @param seen  The state that the person sees. A different state in the database gives ErrorCode::conflict, so
    ///              that a message that a second person declined does not go on the screens. No value does no test.
    /// Gives ErrorCode::conflict when the message has the state already, or for TextState::waiting.
    [[nodiscard]] Result<void> set_state(NightId night, GuestMessageId message, TextState state, s64 now_ms,
                                         std::optional<TextState> seen = {});

    /// Removes the phones, the messages and the quiz answers of a night, because the names and the texts are personal
    /// data. Call it some time after the night.
    [[nodiscard]] Result<void> forget(NightId night);

private:
    friend class OpenVenueStore<GuestStore>;

    /// Takes the open connection and its change log. Use open().
    explicit GuestStore(Opened opened);
};

}  // namespace dc::venue
