// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/guests.hpp>

#include <algorithm>
#include <array>
#include <utility>

namespace dc::broadcast {

namespace {

/// Changes the state and its time.
void move_to(Guest& guest, GuestState state, s64 now_ms) {
    guest.state = state;
    guest.since_ms = now_ms;
    guest.lost_ms = 0;
}

}  // namespace

/// The order is the order of the enum.
std::string_view name_of(GuestState state) noexcept {
    constexpr std::array<std::string_view, 4> names{"invited", "waiting", "ready", "on air"};
    return names[static_cast<usize>(state) % names.size()];
}

/// A trigger finds a guest by the line, so the line must be unique.
Result<GuestId> GuestList::add(Guest guest, s64 now_ms) {
    if (guest.line.empty()) {
        return fail(ErrorCode::invalid_argument, "The guest needs a line.");
    }
    if (find_line(guest.line) != nullptr) {
        return fail(ErrorCode::conflict, "A different guest uses this line.");
    }
    guest.id = ++last_id_;
    guest.connected = false;
    move_to(guest, GuestState::invited, now_ms);
    guests_.push_back(std::move(guest));
    return last_id_;
}

/// The other guests keep their order.
void GuestList::remove(GuestId guest) {
    std::erase_if(guests_, [guest](const Guest& g) { return g.id == guest; });
}

/// Only a guest on air keeps the state without a connection.
Result<void> GuestList::set_connected(GuestId guest, bool connected, s64 now_ms) {
    const auto found = find(guest);
    if (!found) {
        return found.error();
    }
    Guest& g = *found.value();
    if (g.connected == connected) {
        return {};
    }
    g.connected = connected;
    if (g.state == GuestState::on_air) {
        g.lost_ms = connected ? 0 : now_ms;
    } else {
        move_to(g, connected ? GuestState::waiting : GuestState::invited, now_ms);
    }
    return {};
}

/// The producer spoke to the guest.
Result<void> GuestList::set_ready(GuestId guest, s64 now_ms) {
    const auto found = find(guest, GuestState::waiting);
    if (!found) {
        return found.error();
    }
    move_to(*found.value(), GuestState::ready, now_ms);
    return {};
}

/// Counts also the guests on air whose connection is down, because they can come back.
Result<void> GuestList::put_on_air(GuestId guest, s64 now_ms, bool delay_safe) {
    const auto found = find(guest, GuestState::ready);
    if (!found) {
        return found.error();
    }
    if (found.value()->kind == GuestKind::caller && rules_.callers_need_delay && !delay_safe) {
        return fail(ErrorCode::conflict, "A caller can go on air only when the broadcast delay is ready.");
    }
    const auto on_air =
        std::count_if(guests_.begin(), guests_.end(), [](const Guest& g) { return g.state == GuestState::on_air; });
    if (static_cast<usize>(on_air) >= rules_.max_on_air) {
        return fail(ErrorCode::conflict, "Too many guests are on air.");
    }
    move_to(*found.value(), GuestState::on_air, now_ms);
    return {};
}

/// The guest can go on air again without a new examination.
Result<void> GuestList::take_off_air(GuestId guest, s64 now_ms) {
    const auto found = find(guest, GuestState::on_air);
    if (!found) {
        return found.error();
    }
    move_to(*found.value(), found.value()->connected ? GuestState::ready : GuestState::invited, now_ms);
    return {};
}

/// A guest who comes later must wait for the producer again.
std::vector<GuestId> GuestList::advance(s64 now_ms) {
    std::vector<GuestId> changed;
    for (Guest& g : guests_) {
        if (g.state == GuestState::on_air && !g.connected && now_ms - g.lost_ms >= rules_.reconnect_ms) {
            move_to(g, GuestState::invited, now_ms);
            changed.push_back(g.id);
        }
    }
    return changed;
}

/// A list has only some guests, so an index is not necessary.
const Guest* GuestList::find_line(std::string_view line) const noexcept {
    const auto found = std::find_if(guests_.begin(), guests_.end(), [line](const Guest& g) { return g.line == line; });
    return found != guests_.end() ? &*found : nullptr;
}

/// Gives ErrorCode::not_found for the key, and ErrorCode::conflict for the state.
Result<Guest*> GuestList::find(GuestId guest, std::optional<GuestState> state) {
    const auto found = std::find_if(guests_.begin(), guests_.end(), [guest](const Guest& g) { return g.id == guest; });
    if (found == guests_.end()) {
        return fail(ErrorCode::not_found, "The guest does not exist.");
    }
    if (state && found->state != *state) {
        return fail(ErrorCode::conflict, "The guest is " + std::string(name_of(found->state)) + ", and must be " +
                                             std::string(name_of(*state)) + ".");
    }
    return &*found;
}

}  // namespace dc::broadcast
