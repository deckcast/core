// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/guest_desk.hpp>

#include "checks.hpp"

#include <deckcast/base/text.hpp>

#include <algorithm>
#include <utility>

namespace dc::venue {

namespace {

/// The longest name of a guest, in bytes. The request list has the smallest column for it.
constexpr usize max_name = 100;

/// Gives the answer of the request list as an answer of the page.
GuestAnswer answer_of(library::RequestAnswer answer) noexcept {
    switch (answer) {
        case library::RequestAnswer::added: return GuestAnswer::done;
        case library::RequestAnswer::voted: return GuestAnswer::voted;
        case library::RequestAnswer::already: return GuestAnswer::already;
        case library::RequestAnswer::closed: return GuestAnswer::closed;
        case library::RequestAnswer::too_many: return GuestAnswer::too_many;
        case library::RequestAnswer::played_recently: return GuestAnswer::played_recently;
        case library::RequestAnswer::declined: return GuestAnswer::declined;
    }
    return GuestAnswer::closed;
}

}  // namespace

/// The names of the settings are the names of the fields.
void GuestRules::bind(SettingsMap& map, std::string_view prefix) {
    const std::string start = std::string(prefix) + ".";
    map.bind(start + "ask_name", ask_name).bind(start + "filter_words", filter_words);
}

/// Tests the hours first, because all the guests get this answer.
GuestAnswer GuestPart::admits(const GuestPhone& phone, s64 now_ms) const noexcept {
    if (!hours_.open_at(now_ms)) {
        return GuestAnswer::closed;
    }
    if (phone.blocked) {
        return GuestAnswer::blocked;
    }
    return rules_.ask_name && phone.name.empty() ? GuestAnswer::name_needed : GuestAnswer::done;
}

/// The request list tests the limits, so that they are the same for each program.
Result<GuestReply> GuestSongs::ask(const GuestPhone& phone, s64 track, s64 now_ms) {
    if (const GuestAnswer answer = admits(phone, now_ms); answer != GuestAnswer::done) {
        return GuestReply{answer};
    }
    const PoolSong* song = pool_->find(track);
    if (song == nullptr) {
        return GuestReply{GuestAnswer::not_in_list};
    }
    library::SongRequest request;
    request.track = song->track;
    request.title = song->title;
    request.artist = song->artist;
    request.guest = phone.key;
    request.name = phone.name;
    request.at_ms = now_ms;
    auto reply = requests_.request(request, limits);
    if (!reply) {
        return reply.error();
    }
    return GuestReply{answer_of(reply.value().answer), reply.value().id, reply.value().wait_ms};
}

/// A request that played or that was declined a moment ago is not an error for the guest.
Result<GuestReply> GuestSongs::vote(const GuestPhone& phone, library::RequestId request, s64 now_ms) {
    if (const GuestAnswer answer = admits(phone, now_ms);
        answer != GuestAnswer::done && answer != GuestAnswer::name_needed) {
        return GuestReply{answer};
    }
    auto voted = requests_.vote(request, phone.key);
    if (voted) {
        return GuestReply{voted.value() ? GuestAnswer::voted : GuestAnswer::already, request};
    }
    const ErrorCode code = voted.error().code;
    if (code == ErrorCode::not_found || code == ErrorCode::conflict) {
        return GuestReply{GuestAnswer::not_in_list};
    }
    return voted.error();
}

/// When the song does not go into the list, the new singer goes away again.
Result<GuestReply> GuestSinging::sign_up(const GuestPhone& phone, s64 track, s64 now_ms) {
    if (const GuestAnswer answer = admits(phone, now_ms); answer != GuestAnswer::done) {
        return GuestReply{answer};
    }
    const PoolSong* song = pool_->find(track);
    if (song == nullptr) {
        return GuestReply{GuestAnswer::not_in_list};
    }
    auto list = singers_.list(phone.night);
    if (!list) {
        return list.error();
    }
    SingerId singer = list.value().singer(phone.singer) != nullptr ? phone.singer : 0;
    if (singer != 0) {
        s64 waiting = 0;
        for (const SingerSong& s : list.value().songs) {
            if (s.singer != singer || s.state != SongState::waiting) {
                continue;
            }
            if (s.track == track) {
                return GuestReply{GuestAnswer::already, s.id};
            }
            ++waiting;
        }
        if (waiting >= most_waiting) {
            return GuestReply{GuestAnswer::too_many};
        }
    }
    const bool is_new = singer == 0;
    if (is_new) {
        Singer added;
        added.night = phone.night;
        added.name = phone.name.empty() ? "Guest " + std::to_string(phone.id) : phone.name;
        auto id = singers_.add_singer(added);
        if (!id) {
            return id.error();
        }
        singer = id.value();
    }
    SingerSong wish;
    wish.night = phone.night;
    wish.singer = singer;
    wish.track = song->track;
    wish.title = song->title;
    wish.artist = song->artist;
    wish.length_ms = song->length_ms;
    wish.queued_ms = now_ms;
    auto id = singers_.add_song(wish);
    if (id && is_new) {
        if (auto connected = guests_.set_singer(phone.night, phone.id, singer); !connected) {
            id = connected.error();
        }
    }
    if (!id) {
        if (is_new) {
            (void)singers_.remove_singer(phone.night, singer);
        }
        return id.error();
    }
    return GuestReply{GuestAnswer::done, id.value()};
}

/// Tests the singer of the song, because a guest can send each number.
Result<GuestReply> GuestSinging::withdraw(const GuestPhone& phone, SongId song) {
    auto list = singers_.list(phone.night);
    if (!list) {
        return list.error();
    }
    const SingerSong* found = list.value().song(song);
    if (found == nullptr || phone.singer == 0 || found->singer != phone.singer || found->state != SongState::waiting) {
        return GuestReply{GuestAnswer::not_in_list};
    }
    auto removed = singers_.remove_song(phone.night, song);
    if (!removed) {
        return removed.error();
    }
    return GuestReply{GuestAnswer::done, song};
}

/// Uses the rule of the night, so that the guest sees the same order as the host.
std::vector<GuestTurn> GuestSinging::turns_of(const SingerList& list, SingerId singer, s64 now_ms) {
    std::vector<GuestTurn> found;
    s64 place = 0;
    for (const Turn& turn : TurnRule::of(list.settings.kind).turns(list, now_ms)) {
        ++place;
        if (turn.singer->id == singer) {
            found.push_back(
                {turn.song->id, place, std::max<s64>(0, turn.starts_ms - now_ms), turn.song->title, turn.in_time});
        }
    }
    return found;
}

/// The staff sees the problem, and the guest does not.
Result<GuestReply> GuestMessages::send(const GuestPhone& phone, std::string_view text, s64 now_ms) {
    if (const GuestAnswer answer = admits(phone, now_ms); answer != GuestAnswer::done) {
        return GuestReply{answer};
    }
    GuestMessage message;
    message.text = text::trim(text);
    if (message.text.empty() || message.text.size() > detail::max_text) {
        return GuestReply{GuestAnswer::bad_text};
    }
    if (limits.messages > 0) {
        auto sent = guests_.messages_since(phone.id, now_ms - limits.window_ms);
        if (!sent) {
            return sent.error();
        }
        if (sent.value() >= limits.messages) {
            return GuestReply{GuestAnswer::too_many};
        }
    }
    message.night = phone.night;
    message.phone = phone.id;
    message.name = phone.name;
    message.at_ms = now_ms;
    if (filter_.finds(message.text) || filter_.finds(message.name)) {
        message.problem = TextProblem::blocked_word;
    } else if (text::has_link(message.text)) {
        message.problem = TextProblem::link;
    }
    auto id = guests_.add_message(message);
    if (!id) {
        return id.error();
    }
    return GuestReply{GuestAnswer::done, id.value()};
}

/// The store tests the time and the first answer. A wrong number comes only from a changed page.
Result<GuestReply> GuestQuiz::answer(const GuestPhone& phone, QuizQuestionId question, s64 choice, s64 now_ms) {
    if (const GuestAnswer answer = admits(phone, now_ms); answer != GuestAnswer::done) {
        return GuestReply{answer};
    }
    const auto answered = quiz_.answer(phone.night, {question, phone.id, choice, now_ms});
    if (!answered) {
        const ErrorCode code = answered.error().code;
        return code == ErrorCode::not_found || code == ErrorCode::invalid_argument
                   ? Result<GuestReply>(GuestReply{GuestAnswer::not_in_list})
                   : answered.error();
    }
    switch (answered.value()) {
        case QuizAnswered::counted: return GuestReply{GuestAnswer::done, question};
        case QuizAnswered::already: return GuestReply{GuestAnswer::already, question};
        case QuizAnswered::closed: break;
    }
    return GuestReply{GuestAnswer::closed};
}

/// The parts keep references to the rules and the filter of this object.
GuestDesk::GuestDesk(NightId night, const Sources& sources, GuestRules rules)
    : night_(night),
      guests_(sources.guests),
      requests_(sources.requests),
      songs(rules_, sources.requests, sources.songs),
      singing(rules_, sources.guests, sources.singers, sources.songs_to_sing),
      messages(rules_, sources.guests, filter_),
      quiz(rules_, sources.quiz) {
    set_rules(std::move(rules));
}

/// Makes the filter one time for each change.
void GuestDesk::set_rules(GuestRules rules) {
    rules_ = std::move(rules);
    filter_ = rules_.filter_words ? text::WordFilter(rules_.blocked_words) : text::WordFilter();
}

/// A name is on the screens at the turn of a singer with no approval, so a name with a problem is refused.
Result<GuestReply> GuestDesk::set_name(const GuestPhone& phone, std::string_view name) {
    if (phone.blocked) {
        return GuestReply{GuestAnswer::blocked};
    }
    const std::string text(text::trim(name));
    if (text.empty() || text.size() > max_name || filter_.finds(text) || text::has_link(text)) {
        return GuestReply{GuestAnswer::bad_name};
    }
    auto changed = guests_.set_name(night_, phone.id, text);
    if (!changed) {
        return changed.error();
    }
    return GuestReply{};
}

/// Blocks first, so that the phone adds nothing after its requests are gone.
Result<void> block_phone(GuestStore& guests, library::RequestStore& requests, NightId night, PhoneId phone,
                         s64 now_ms) {
    auto found = guests.phone(night, phone);
    if (!found) {
        return found.error();
    }
    if (auto blocked = guests.set_blocked(night, phone, true, now_ms); !blocked) {
        return blocked;
    }
    auto removed = requests.remove_guest(found.value().key);
    return removed ? Result<void>{} : Result<void>{removed.error()};
}

/// A value outside the range gives the default.
void GuestSettings::bind(SettingsMap& map, std::string_view prefix) {
    const std::string start = std::string(prefix) + ".";
    rules.bind(map, prefix);
    songs.bind(map, start + "requests");
    map.bind(start + "songs_on", songs_on)
        .bind(start + "singing_on", singing_on)
        .bind(start + "messages_on", messages_on)
        .bind(start + "quiz_on", quiz_on)
        .bind(start + "most_waiting", most_waiting, {1, 100})
        .bind(start + "messages.count", messages.messages, {0, 1000})
        .bind(start + "messages.window_ms", messages.window_ms, {0, 86'400'000});
}

/// Changes only the switch of the hours.
void GuestSettings::apply(GuestDesk& desk) const {
    desk.set_rules(rules);
    desk.songs.hours().on = songs_on;
    desk.singing.hours().on = singing_on;
    desk.messages.hours().on = messages_on;
    desk.quiz.hours().on = quiz_on;
    desk.songs.limits = songs;
    desk.singing.most_waiting = most_waiting;
    desk.messages.limits = messages;
}

/// The map binds the members of the new object only while it reads.
GuestSettings GuestSettings::read(const Settings& from, std::string_view prefix) {
    GuestSettings settings;
    SettingsMap map;
    settings.bind(map, prefix);
    map.load(from);
    settings.rules.blocked_words = words_of(from.get_string(std::string(prefix) + ".blocked_words", ""));
    return settings;
}

/// The map binds variables, so it gets a copy.
void GuestSettings::write(Settings& to, std::string_view prefix) const {
    GuestSettings copy = *this;
    SettingsMap map;
    copy.bind(map, prefix);
    map.save(to);
    to.set(std::string(prefix) + ".blocked_words", lines_of(rules.blocked_words));
}

/// Ends each line, so that a new word can follow.
std::string lines_of(const std::vector<std::string>& words) {
    std::string text;
    for (const std::string& word : words) {
        text += word + "\n";
    }
    return text;
}

/// Splits at the line feed. The trim also removes the carriage return of Windows.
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

}  // namespace dc::venue
