// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/station_control.hpp>

#include <utility>

namespace dc::broadcast {

namespace {

/// Gives the error for a part that the program does not have.
Error no_support() {
    return fail(ErrorCode::unsupported, "This program does not support the command.");
}

}  // namespace

/// Has no parts of its own.
StationControl::~StationControl() = default;

/// Selects the part of the program.
Result<void> StationControl::run(const Command& command, std::string_view person, s64 now_ms) {
    if (auto valid = check(command); !valid) {
        return valid;
    }
    switch (command.kind) {
        case CommandKind::next:
        case CommandKind::play_media:
        case CommandKind::play_source:
        case CommandKind::show_graphic: return run_item(command, person, now_ms);
        case CommandKind::start_delay:
        case CommandKind::dump_delay:
        case CommandKind::leave_delay: return run_delay(command.kind, now_ms);
        case CommandKind::guest_on_air:
        case CommandKind::guest_off_air: return run_guest(command, now_ms);
        case CommandKind::break_start:
        case CommandKind::break_end: return send_marker(command, now_ms);
        case CommandKind::custom: return run_custom(command, person, now_ms);
    }
    return no_support();
}

/// A program without a delay.
void StationControl::drop_delayed(s64 /*removed_ms*/) {}

/// A program without markers.
Result<void> StationControl::send_marker(const Command& /*command*/, s64 /*now_ms*/) {
    return no_support();
}

/// A program without its own actions.
Result<void> StationControl::run_custom(const Command& /*command*/, std::string_view /*person*/, s64 /*now_ms*/) {
    return no_support();
}

/// An item that is not in the rundown has the planned start 0. Then the items that wait keep their places.
Result<void> StationControl::run_item(const Command& command, std::string_view person, s64 now_ms) {
    if (parts_.runner == nullptr) {
        return no_support();
    }
    RundownRunner& runner = *parts_.runner;
    RundownItem item;
    item.ends_ms = command.length_ms;
    item.title = command.name;
    item.source = command.name;
    if (command.kind == CommandKind::show_graphic) {
        item.kind = ItemKind::graphic;
        return runner.show_graphic(std::move(item), now_ms, person);
    }
    if (command.kind == CommandKind::next) {
        if (runner.waiting().empty()) {
            return fail(ErrorCode::conflict, "No item waits.");
        }
    } else {
        item.kind = ItemKind::live;
        if (command.kind == CommandKind::play_media) {
            auto media = find_media(command.media);
            if (!media) {
                return media.error();
            }
            MediaItem& found = media.value();
            item = {};
            item.kind = found.kind;
            item.media = found.id;
            item.ends_ms = found.length_ms;
            item.title = std::move(found.title);
            item.artist = std::move(found.artist);
            item.album = std::move(found.album);
        }
        runner.insert(0, std::move(item));
    }
    runner.play_next(now_ms, person);
    return runner.current() != nullptr ? Result<void>() : fail(ErrorCode::io, "The item did not start.");
}

/// The player removes the audio at once, before it goes on air.
Result<void> StationControl::run_delay(CommandKind kind, s64 now_ms) {
    if (parts_.delay == nullptr) {
        return no_support();
    }
    if (kind == CommandKind::start_delay) {
        parts_.delay->start(now_ms);
    } else if (kind == CommandKind::leave_delay) {
        parts_.delay->leave(now_ms);
    } else {
        const auto removed = parts_.delay->dump(now_ms);
        if (!removed) {
            return removed.error();
        }
        drop_delayed(removed.value());
    }
    return {};
}

/// Finds the guest by the line, because a button belongs to a line.
Result<void> StationControl::run_guest(const Command& command, s64 now_ms) {
    if (parts_.guests == nullptr) {
        return no_support();
    }
    const Guest* const guest = parts_.guests->find_line(command.name);
    if (guest == nullptr) {
        return fail(ErrorCode::not_found, "No guest uses this line.");
    }
    if (command.kind == CommandKind::guest_off_air) {
        return parts_.guests->take_off_air(guest->id, now_ms);
    }
    const bool safe = parts_.delay != nullptr && parts_.delay->safe(now_ms);
    return parts_.guests->put_on_air(guest->id, now_ms, safe);
}

}  // namespace dc::broadcast
