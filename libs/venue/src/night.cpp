// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/night.hpp>

#include <algorithm>
#include <span>
#include <tuple>

namespace dc::venue {

namespace {

/// The text key of one kind.
template <class Kind>
struct KindKey {
    Kind kind;             ///< The kind.
    std::string_view key;  ///< Its text key.
};

constexpr KindKey<BlockKind> block_keys[] = {
    {BlockKind::other, "other"}, {BlockKind::doors, "doors"},   {BlockKind::karaoke, "karaoke"},
    {BlockKind::quiz, "quiz"},   {BlockKind::dj_set, "dj_set"}, {BlockKind::jukebox, "jukebox"},
    {BlockKind::pause, "pause"},
};

constexpr KindKey<MomentKind> moment_keys[] = {
    {MomentKind::note, "note"},
    {MomentKind::message, "message"},
    {MomentKind::sign_up_open, "sign_up_open"},
    {MomentKind::sign_up_close, "sign_up_close"},
    {MomentKind::requests_open, "requests_open"},
    {MomentKind::requests_close, "requests_close"},
    {MomentKind::house_lights, "house_lights"},
};

/// Finds the key of a kind. A kind that a newer program wrote gives the key of the first row.
template <class Kind>
std::string_view find_key(std::span<const KindKey<Kind>> table, Kind kind) noexcept {
    const auto it = std::find_if(table.begin(), table.end(), [&](const auto& row) { return row.kind == kind; });
    return it != table.end() ? it->key : table.front().key;
}

/// Finds the kind of a key.
template <class Kind>
std::optional<Kind> find_kind(std::span<const KindKey<Kind>> table, std::string_view key) noexcept {
    const auto it = std::find_if(table.begin(), table.end(), [&](const auto& row) { return row.key == key; });
    return it != table.end() ? std::optional<Kind>(it->kind) : std::nullopt;
}

/// Tells if the room goes to a different program between two blocks.
bool changes_program(const NightBlock& from, const NightBlock& to) noexcept {
    return !from.app.empty() && !to.app.empty() && from.app != to.app;
}

}  // namespace

/// Looks in the table of the blocks.
std::string_view key_of(BlockKind kind) noexcept {
    return find_key<BlockKind>(block_keys, kind);
}

/// Looks in the table of the moments.
std::string_view key_of(MomentKind kind) noexcept {
    return find_key<MomentKind>(moment_keys, kind);
}

/// Looks in the table of the blocks.
std::optional<BlockKind> block_kind_of(std::string_view key) noexcept {
    return find_kind<BlockKind>(block_keys, key);
}

/// Looks in the table of the moments.
std::optional<MomentKind> moment_kind_of(std::string_view key) noexcept {
    return find_kind<MomentKind>(moment_keys, key);
}

/// The states done and cancelled permit no event.
std::optional<HandoverState> next_state(HandoverState state, HandoverEvent event) noexcept {
    if (!is_open(state)) {
        return std::nullopt;
    }
    switch (event) {
        case HandoverEvent::release:
            return state == HandoverState::requested ? std::optional(HandoverState::released) : std::nullopt;
        case HandoverEvent::start:
            return state == HandoverState::released ? std::optional(HandoverState::done) : std::nullopt;
        case HandoverEvent::take_over: return HandoverState::done;
        case HandoverEvent::cancel: return HandoverState::cancelled;
    }
    return std::nullopt;
}

/// Uses the ID as the second key, so that two programs get the same order.
void NightPlan::sort() {
    std::sort(blocks.begin(), blocks.end(), [](const NightBlock& a, const NightBlock& b) {
        return std::tie(a.starts_ms, a.id) < std::tie(b.starts_ms, b.id);
    });
    std::sort(moments.begin(), moments.end(), [](const NightMoment& a, const NightMoment& b) {
        return std::tie(a.at_ms, a.id) < std::tie(b.at_ms, b.id);
    });
    std::sort(handovers.begin(), handovers.end(), [](const Handover& a, const Handover& b) { return a.id < b.id; });
}

/// A night has only a few handovers, so a search from the start is fast.
bool NightPlan::handed_over_to(BlockId block) const noexcept {
    return std::any_of(handovers.begin(), handovers.end(),
                       [&](const Handover& h) { return h.to == block && h.state == HandoverState::done; });
}

/// A block with a done handover had the room for certain, so the search starts at the last such block. From there it
/// goes through the blocks that should have started, and stops at a block that waits for its handover. A block with no
/// program between two programs does not hide the change: the search keeps the last program that had the room.
std::optional<usize> NightPlan::room_index(s64 now_ms) const noexcept {
    const auto later = std::find_if(blocks.begin(), blocks.end(), [&](const auto& b) { return b.starts_ms > now_ms; });
    const auto started = static_cast<usize>(later - blocks.begin());
    if (started == 0) {
        return std::nullopt;
    }
    usize room = started - 1;
    while (room > 0 && !handed_over_to(blocks[room].id)) {
        --room;
    }
    usize holder = room;  // The last block with a program.
    for (usize i = room + 1; i < started && !changes_program(blocks[holder], blocks[i]); ++i) {
        room = i;
        holder = blocks[i].app.empty() ? holder : i;
    }
    return room;
}

/// Only the last block ends by time. Each other block keeps the room until the next block has it.
const NightBlock* NightPlan::current_block(s64 now_ms) const noexcept {
    const auto room = room_index(now_ms);
    if (!room || (*room + 1 == blocks.size() && now_ms >= blocks[*room].ends_ms)) {
        return nullptr;
    }
    return &blocks[*room];
}

/// Gives the block at the next index.
const NightBlock* NightPlan::next_block(s64 now_ms) const noexcept {
    const auto room = room_index(now_ms);
    const usize next = room ? *room + 1 : 0;
    return next < blocks.size() ? &blocks[next] : nullptr;
}

/// The next block is late only when it waits for its handover: all other blocks start at their time.
s64 NightPlan::late_ms(s64 now_ms) const noexcept {
    const NightBlock* next = next_block(now_ms);
    return next != nullptr && next->starts_ms < now_ms ? now_ms - next->starts_ms : 0;
}

/// The store permits one open handover for each night.
const Handover* NightPlan::open_handover() const noexcept {
    const auto it =
        std::find_if(handovers.begin(), handovers.end(), [](const Handover& h) { return is_open(h.state); });
    return it != handovers.end() ? &*it : nullptr;
}

/// The moments are in the order of their time, so the search stops at the first later one.
std::vector<const NightMoment*> NightPlan::due_moments(s64 now_ms, std::string_view app) const {
    std::vector<const NightMoment*> due;
    for (const NightMoment& m : moments) {
        if (m.at_ms > now_ms) {
            break;
        }
        if (m.state == MomentState::waiting && (m.app.empty() || m.app == app)) {
            due.push_back(&m);
        }
    }
    return due;
}

/// Compares each block with the latest end before it, so that a short block in a long block does not hide an overlap.
std::vector<PlanProblem> NightPlan::problems() const {
    using Kind = PlanProblem::Kind;
    std::vector<PlanProblem> found;
    std::optional<s64> end;
    for (const NightBlock& b : blocks) {
        if (b.ends_ms <= b.starts_ms) {
            found.push_back({Kind::empty_block, b.id, 0});
            continue;
        }
        if (end && b.starts_ms != *end) {
            const bool overlap = b.starts_ms < *end;
            const s64 size = overlap ? std::min(*end, b.ends_ms) - b.starts_ms : b.starts_ms - *end;
            found.push_back({overlap ? Kind::overlap : Kind::gap, b.id, size});
        }
        const s64 outside =
            std::max<s64>(night.starts_ms - b.starts_ms, 0) + std::max<s64>(b.ends_ms - night.ends_ms, 0);
        if (outside > 0) {
            found.push_back({Kind::outside_night, b.id, outside});
        }
        end = std::max(end.value_or(b.ends_ms), b.ends_ms);
    }
    for (const NightMoment& m : moments) {
        const s64 outside = std::max(night.starts_ms - m.at_ms, m.at_ms - night.ends_ms);
        if (outside > 0) {
            found.push_back({Kind::moment_outside, m.id, outside});
        }
    }
    return found;
}

}  // namespace dc::venue
