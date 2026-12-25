// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/night_text.hpp>

#include <algorithm>
#include <cctype>

namespace dc::venue_ui {

namespace {

constexpr s64 minute_ms = 60'000;

}  // namespace

/// Writes the first letter as a capital, so that a program that the kit does not know has a name too.
std::string program_name(std::string_view app) {
    if (app.empty()) {
        return "Any program";
    }
    std::string name(app);
    name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
    return name;
}

/// Gives the text of the kind.
const char* name_of(venue::BlockKind kind) noexcept {
    using enum venue::BlockKind;
    switch (kind) {
        case other: return "Other";
        case doors: return "Doors";
        case karaoke: return "Karaoke";
        case quiz: return "Quiz";
        case dj_set: return "DJ set";
        case jukebox: return "Jukebox";
        case pause: return "Break";
    }
    return "Other";
}

/// Gives the text of the kind.
const char* name_of(venue::MomentKind kind) noexcept {
    using enum venue::MomentKind;
    switch (kind) {
        case note: return "Note";
        case message: return "Message";
        case sign_up_open: return "Sign-up opens";
        case sign_up_close: return "Sign-up closes";
        case requests_open: return "Requests open";
        case requests_close: return "Requests close";
        case house_lights: return "House lights";
    }
    return "Note";
}

/// Gives the text of the state.
const char* name_of(venue::MomentState state) noexcept {
    using enum venue::MomentState;
    switch (state) {
        case waiting: return "waiting";
        case done: return "done";
        case skipped: return "skipped";
    }
    return "waiting";
}

/// Uses the title that the person gave.
std::string title_of(const venue::NightBlock& block) {
    return block.title.empty() ? name_of(block.kind) : block.title;
}

/// Tells first if the night is late, then what comes next.
std::string status_text(const venue::NightPlan& plan, s64 now_ms, const VenueClock& clock) {
    if (now_ms >= plan.night.ends_ms && plan.current_block(now_ms) == nullptr) {
        return "The night is over.";
    }
    if (now_ms < plan.night.starts_ms) {
        return "The night starts on " + clock.date(plan.night.starts_ms) + " at " + clock.time(plan.night.starts_ms) +
               ".";
    }
    const s64 late = plan.late_ms(now_ms);
    std::string text = late >= minute_ms ? duration_text(late) + " late." : "On time.";
    if (const venue::NightBlock* next = plan.next_block(now_ms)) {
        text += " " + title_of(*next) +
                (next->starts_ms > now_ms ? " starts in " + duration_text(next->starts_ms - now_ms) : " waits") + ".";
    } else if (const venue::NightBlock* current = plan.current_block(now_ms)) {
        text += " " + title_of(*current) + " ends in " + duration_text(current->ends_ms - now_ms) + ".";
    }
    return text;
}

/// Finds the row of the problem, because a problem has only its ID.
std::string problem_text(const venue::NightPlan& plan, const VenueClock& clock) {
    using enum venue::PlanProblem::Kind;
    const auto problems = plan.problems();
    if (problems.empty()) {
        return {};
    }
    const venue::PlanProblem& p = problems.front();
    if (p.kind == moment_outside) {
        const auto moment = std::ranges::find(plan.moments, p.row, &venue::NightMoment::id);
        return moment == plan.moments.end() ? std::string()
                                            : "The moment at " + clock.time(moment->at_ms) + " is outside the night.";
    }
    const auto block = std::ranges::find(plan.blocks, p.row, &venue::NightBlock::id);
    if (block == plan.blocks.end()) {
        return {};
    }
    const std::string title = title_of(*block);
    const std::string size = duration_text(p.size_ms);
    switch (p.kind) {
        case empty_block: return title + " has no length.";
        case overlap: return title + " starts " + size + " before the block before it ends.";
        case gap: return "Nothing is planned for " + size + " before " + title + ".";
        case outside_night: return size + " of " + title + " is outside the night.";
        case moment_outside: break;
    }
    return {};
}

}  // namespace dc::venue_ui
