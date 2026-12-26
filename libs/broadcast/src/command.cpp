// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/command.hpp>

#include <array>

namespace dc::broadcast {

/// The order is the order of the enum.
const CommandKindInfo& info_of(CommandKind kind) noexcept {
    static constexpr std::array<CommandKindInfo, command_kind_count> infos{{{"next item", false},
                                                                            {"play an item", false},
                                                                            {"play a live source", true},
                                                                            {"show a graphic", true},
                                                                            {"start the delay", false},
                                                                            {"dump the delay", false},
                                                                            {"leave the delay", false},
                                                                            {"guest on air", true},
                                                                            {"guest off air", true},
                                                                            {"start of an advert break", false},
                                                                            {"end of an advert break", false},
                                                                            {"custom action", true}}};
    static constexpr CommandKindInfo unknown{"unknown", false};
    const auto index = static_cast<usize>(kind);
    return index < infos.size() ? infos[index] : unknown;
}

/// Looks only at the command. The library can lose the item later.
Result<void> check(const Command& command) {
    if (static_cast<usize>(command.kind) >= command_kind_count) {
        return fail(ErrorCode::invalid_argument, "The kind of the command is not known.");
    }
    if (command.kind == CommandKind::play_media && command.media == 0) {
        return fail(ErrorCode::invalid_argument, "The command needs an item of the library.");
    }
    if (info_of(command.kind).needs_name && command.name.empty()) {
        return fail(ErrorCode::invalid_argument, "The command needs a name.");
    }
    if (command.name.size() > max_command_name) {
        return fail(ErrorCode::invalid_argument, "The name of the command is too long.");
    }
    if (command.length_ms < 0) {
        return fail(ErrorCode::invalid_argument, "The length of a command must not be negative.");
    }
    return {};
}

}  // namespace dc::broadcast
