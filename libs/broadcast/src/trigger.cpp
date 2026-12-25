// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/trigger.hpp>

#include <array>
#include <utility>

namespace dc::broadcast {

/// The order is the order of the enum.
std::string_view name_of(TriggerSource source) noexcept {
    static constexpr std::array<std::string_view, trigger_source_count> names{"contact", "control", "key", "cue tone",
                                                                              "network"};
    const auto index = static_cast<usize>(source);
    return index < names.size() ? names[index] : "unknown";
}

/// Also checks the command.
Result<void> check(const Trigger& trigger) {
    if (static_cast<usize>(trigger.source) >= trigger_source_count) {
        return fail(ErrorCode::invalid_argument, "The source of the trigger is not known.");
    }
    if (trigger.input.empty() || trigger.input.size() > max_command_name) {
        return fail(ErrorCode::invalid_argument, "The trigger needs an input of at most 200 bytes.");
    }
    if (trigger.on_release && !has_level(trigger.source)) {
        return fail(ErrorCode::invalid_argument, "This source has no release.");
    }
    if (trigger.guard_ms < 0) {
        return fail(ErrorCode::invalid_argument, "The guard time must not be negative.");
    }
    return check(trigger.command);
}

/// Uses the same code as a later change.
TriggerMap::TriggerMap(std::vector<Trigger> triggers) {
    load(std::move(triggers));
}

/// Puts the triggers of one input together.
void TriggerMap::load(std::vector<Trigger> triggers) {
    entries_.clear();
    for (Trigger& trigger : triggers) {
        if (trigger.enabled) {
            std::string key = key_of(trigger.source, trigger.input);
            entries_[std::move(key)].push_back({std::move(trigger), std::nullopt});
        }
    }
}

/// The next update() with the same state is not a change.
void TriggerMap::set_level(TriggerSource source, std::string_view input, bool on) {
    levels_.insert_or_assign(key_of(source, input), on);
}

/// An input that is not known was off. A clock that goes back ends the guard time.
std::vector<Command> TriggerMap::update(TriggerSource source, std::string_view input, bool on, s64 now_ms) {
    const std::string key = key_of(source, input);
    if (!has_level(source)) {
        on = true;
    } else if (std::exchange(levels_[key], on) == on) {
        return {};
    }
    const auto found = entries_.find(key);
    if (found == entries_.end()) {
        return {};
    }
    std::vector<Command> commands;
    for (Entry& entry : found->second) {
        const bool guarded =
            entry.last_ms && now_ms >= *entry.last_ms && now_ms - *entry.last_ms < entry.trigger.guard_ms;
        if (entry.trigger.on_release != on && !guarded) {
            entry.last_ms = now_ms;
            commands.push_back(entry.trigger.command);
        }
    }
    return commands;
}

/// The first character is the source, so that two sources can have inputs with the same name.
std::string TriggerMap::key_of(TriggerSource source, std::string_view input) {
    std::string key(1, static_cast<char>('0' + static_cast<int>(source)));
    key += input;
    return key;
}

}  // namespace dc::broadcast
