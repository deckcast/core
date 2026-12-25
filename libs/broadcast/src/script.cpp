// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/script.hpp>

#include <deckcast/base/text.hpp>

#include <unordered_map>

namespace dc::broadcast {

namespace {

/// The parts of a word that have different speeds. Each unit is half a word.
enum class Unit : u8 { none, letters, half };

/// Tells if a code point is a Chinese, Japanese or Korean character, which has no spaces around its word.
bool is_wide(u32 cp) noexcept {
    return (cp >= 0x3040 && cp <= 0x30FF) || (cp >= 0x3400 && cp <= 0x9FFF) || (cp >= 0x20000 && cp <= 0x3FFFF);
}

/// Gives the kind of a code point. Punctuation ends a word, but an apostrophe does not.
Unit unit_of(u32 cp) noexcept {
    if ((cp >= '0' && cp <= '9') || is_wide(cp)) {
        return Unit::half;
    }
    const bool ascii_letter = (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') || cp == '\'';
    const bool mark =
        (cp >= 0x80 && cp < 0xC0) || (cp >= 0x2000 && cp <= 0x206F && cp != 0x2019) || (cp >= 0x3000 && cp <= 0x303F);
    return ascii_letter || (cp >= 0x80 && !mark) ? Unit::letters : Unit::none;
}

/// Reads the time at the end of a note, for example 35,000 for "Clip 0:35". Gives 0 when there is no time.
s64 note_time_ms(std::string_view note) noexcept {
    while (!note.empty() && note.back() == ' ') {
        note.remove_suffix(1);
    }
    const auto space = note.rfind(' ');
    const std::string_view time = space == std::string_view::npos ? note : note.substr(space + 1);
    const auto colon = time.find(':');
    if (colon == 0 || colon == std::string_view::npos || colon > 3 || time.size() != colon + 3) {
        return 0;
    }
    s64 minutes = 0;
    s64 seconds = 0;
    for (usize i = 0; i < time.size(); ++i) {
        if (i == colon) {
            continue;
        }
        if (time[i] < '0' || time[i] > '9') {
            return 0;
        }
        s64& part = i < colon ? minutes : seconds;
        part = part * 10 + (time[i] - '0');
    }
    return seconds < 60 ? (minutes * 60 + seconds) * 1000 : 0;
}

}  // namespace

/// Goes through the text one time. A bracket without its end is a usual character.
ReadingSize reading_size(std::string_view text) noexcept {
    ReadingSize size;
    s64 halves = 0;
    s64 run = 0;  // The digits or characters that are one after the other.
    Unit last = Unit::none;
    const auto end_run = [&halves, &run] {
        halves += run + run % 2;
        run = 0;
    };
    for (usize i = 0; i < text.size();) {
        if (text[i] == '[') {
            if (const auto end = text.find(']', i); end != std::string_view::npos) {
                size.inserts_ms += note_time_ms(text.substr(i + 1, end - i - 1));
                end_run();
                last = Unit::none;
                i = end + 1;
                continue;
            }
        }
        const Unit unit = unit_of(text::next_code_point(text, i));
        if (unit == Unit::half) {
            ++run;
        } else {
            end_run();
            halves += unit == Unit::letters && last != Unit::letters ? 2 : 0;
        }
        last = unit;
    }
    end_run();
    size.words = halves / 2;
    return size;
}

/// Rounds up.
s64 read_time_ms(std::string_view text, s64 words_per_minute) noexcept {
    const ReadingSize size = reading_size(text);
    const s64 speed = words_per_minute > 0 ? words_per_minute : usual_words_per_minute;
    return (size.words * 60'000 + speed - 1) / speed + size.inserts_ms;
}

/// Makes an index of the stories first, because the list can have all the stories of a day.
ScriptTimes script_times(const Script& script, std::span<const Story> stories) {
    std::unordered_map<StoryId, const Story*> index;
    index.reserve(stories.size());
    for (const Story& story : stories) {
        index.emplace(story.id, &story);
    }
    ScriptTimes times;
    for (const StoryId id : script.stories) {
        times.offsets_ms.push_back(times.total_ms);
        const auto found = index.find(id);
        const Story* story = found != index.end() ? found->second : nullptr;
        times.total_ms += story != nullptr ? read_time_ms(story->text, script.words_per_minute) : 0;
        times.not_approved += story != nullptr && story->state == StoryState::approved ? 0U : 1U;
    }
    times.over_ms = script.length_ms > 0 ? times.total_ms - script.length_ms : 0;
    return times;
}

}  // namespace dc::broadcast
