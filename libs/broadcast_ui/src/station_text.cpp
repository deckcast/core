// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast_ui/station_text.hpp>

#include <array>

namespace dc::broadcast_ui {

using broadcast::RundownProblemKind;

/// The names of the kit are in ASCII.
std::string capitalized(std::string_view text) {
    std::string out(text);
    if (!out.empty() && out[0] >= 'a' && out[0] <= 'z') {
        out[0] = static_cast<char>(out[0] - 'a' + 'A');
    }
    return out;
}

/// Uses the names of the kit.
std::string kind_name(broadcast::ItemKind kind) {
    return capitalized(broadcast::info_of(kind).name);
}

/// Has two values.
const char* name_of(broadcast::StartMode mode) noexcept {
    return mode == broadcast::StartMode::hard ? "Hard" : "Soft";
}

/// Uses the value as the index.
const char* name_of(broadcast::SlotKind kind) noexcept {
    constexpr std::array<const char*, 4> names{"One item", "Fill", "Fixed item", "Live or graphic"};
    return names[static_cast<usize>(kind) % names.size()];
}

/// Puts a dot between the title and the artist.
std::string title_text(const std::string& title, const std::string& artist, const std::string& source) {
    if (title.empty()) {
        return artist.empty() ? source : artist;
    }
    return artist.empty() ? title : title + " · " + artist;
}

/// Adds an "s" for all the numbers but 1.
std::string count_text(usize count, std::string_view noun) {
    return std::to_string(count) + " " + std::string(noun) + (count == 1 ? "" : "s");
}

/// Starts with the time, so that a person can find the place.
std::string problem_text(const broadcast::RundownProblem& problem, const ChannelClock& clock) {
    const std::string at = clock.start(problem.from_ms) + ": ";
    switch (problem.kind) {
        case RundownProblemKind::no_media: return at + "the library has no item for \"" + problem.detail + "\".";
        case RundownProblemKind::no_time: return at + "\"" + problem.detail + "\" has no time and is left out.";
        case RundownProblemKind::repeat: return at + "\"" + problem.detail + "\" plays again too soon.";
        case RundownProblemKind::gap: break;
    }
    return at + "nothing is planned for " + clock.length(problem.to_ms - problem.from_ms) + ".";
}

/// Shows only one problem, because a notice has little space.
std::string problems_text(const std::vector<broadcast::RundownProblem>& problems, const ChannelClock& clock) {
    if (problems.empty()) {
        return {};
    }
    std::string text = problem_text(problems.front(), clock);
    return problems.size() == 1 ? text : text + " And " + count_text(problems.size() - 1, "more problem") + ".";
}

}  // namespace dc::broadcast_ui
