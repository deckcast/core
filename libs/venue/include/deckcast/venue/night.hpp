// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The plan of one night in a venue: the blocks (for example karaoke, then a DJ set), the fixed moments and the
/// handover from one program to the other. The types hold data only, and the functions do not read a clock or a
/// database. Thus Floor and Vox get the same answer from the same plan.
///
/// All times are in milliseconds since 1970-01-01 00:00 UTC. A night that goes past midnight, or past a daylight
/// saving change, needs no special rule. The program changes the times to local time when it shows them.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::venue {

/// The ID of a night, a block, a moment or a handover. 0 is no row.
using NightId = s64;
using BlockId = s64;
using MomentId = s64;
using HandoverId = s64;

/// What happens in a block. The numbers are in the database: do not change them.
enum class BlockKind : u8 {
    other = 0,    ///< All that has no kind of its own.
    doors = 1,    ///< The room is open and background music plays.
    karaoke = 2,  ///< Singers from the rotation.
    quiz = 3,     ///< A quiz with the guests.
    dj_set = 4,   ///< A DJ plays.
    jukebox = 5,  ///< The guests select the songs.
    pause = 6,    ///< A break.
};

/// What a fixed moment does. The numbers are in the database: do not change them.
enum class MomentKind : u8 {
    note = 0,            ///< A note for the staff. No program does an action.
    message = 1,         ///< A message on the crowd screens. The text is the title.
    sign_up_open = 2,    ///< The guests can sign up to sing.
    sign_up_close = 3,   ///< The guests can no longer sign up to sing.
    requests_open = 4,   ///< The guests can ask for songs.
    requests_close = 5,  ///< The guests can no longer ask for songs.
    house_lights = 6,    ///< Send the house light level one time. A switch of the venue can override it.
};

/// Gives the constant text key of a kind, for example "dj_set". Use it for files and logs, not for people.
[[nodiscard]] std::string_view key_of(BlockKind kind) noexcept;

/// Gives the constant text key of a kind, for example "sign_up_open".
[[nodiscard]] std::string_view key_of(MomentKind kind) noexcept;

/// Gives the kind of a text key, or nothing for a different text.
[[nodiscard]] std::optional<BlockKind> block_kind_of(std::string_view key) noexcept;

/// Gives the kind of a text key, or nothing for a different text.
[[nodiscard]] std::optional<MomentKind> moment_kind_of(std::string_view key) noexcept;

/// One night.
struct Night {
    NightId id{0};      ///< The ID. 0 for a night that is not in the store.
    std::string title;  ///< The name, for example "Friday Night Karaoke".
    std::string venue;  ///< The place, for example "The Anchor".
    s64 starts_ms{0};   ///< When the doors open.
    s64 ends_ms{0};     ///< When the venue closes.
};

/// A part of the night that one program plays.
struct NightBlock {
    BlockId id{0};                     ///< The ID.
    NightId night{0};                  ///< The night of the block.
    BlockKind kind{BlockKind::other};  ///< What happens.
    std::string app;                   ///< The program that plays, for example "vox". Empty: no program in particular.
    std::string title;                 ///< The name for people.
    std::string person;                ///< The host or the DJ.
    s64 starts_ms{0};                  ///< The start.
    s64 ends_ms{0};                    ///< The end. The block does not include this time.
};

/// The state of a fixed moment. The numbers are in the database: do not change them.
enum class MomentState : u8 {
    waiting = 0,  ///< Not done yet.
    done = 1,     ///< A program did it.
    skipped = 2,  ///< A person removed it from this night.
};

/// Something that happens at a fixed time.
struct NightMoment {
    MomentId id{0};                           ///< The ID.
    NightId night{0};                         ///< The night of the moment.
    MomentKind kind{MomentKind::note};        ///< What happens.
    std::string app;                          ///< The program that does it. Empty: the first program that claims it.
    std::string title;                        ///< The name, or the text of a message.
    s64 at_ms{0};                             ///< The time.
    MomentState state{MomentState::waiting};  ///< The state.
};

/// When the program that stops gives the room away. The numbers are in the database: do not change them.
enum class HandoverStart : u8 {
    after_current = 0,  ///< When the current singer or track ends.
    at_time = 1,        ///< At the start of the next block.
    now = 2,            ///< Immediately, with a fade.
};

/// The state of a handover. The numbers are in the database: do not change them.
enum class HandoverState : u8 {
    requested = 0,  ///< The program that stops finishes its song and fades.
    released = 1,   ///< The program that stops is silent. The next program can start.
    done = 2,       ///< The next program plays.
    cancelled = 3,  ///< A person stopped the handover. The first program keeps the room.
};

/// What a program or a person does with a handover.
enum class HandoverEvent : u8 {
    release,    ///< The program that stops is silent.
    start,      ///< The next program starts to play.
    take_over,  ///< The next program takes the room without a wait, for example when the first one does not answer.
    cancel,     ///< A person stops the handover.
};

/// The change from one block to a block of a different program.
struct Handover {
    HandoverId id{0};                                   ///< The ID.
    NightId night{0};                                   ///< The night of the handover.
    BlockId from{0};                                    ///< The block that stops.
    BlockId to{0};                                      ///< The block that starts.
    HandoverStart start{HandoverStart::after_current};  ///< When the first program stops.
    s64 fade_ms{8000};                                  ///< The length of the fade of the first program.
    std::string first_item;                             ///< The first song of the next program, for people.
    HandoverState state{HandoverState::requested};      ///< The state.
    s64 changed_ms{0};                                  ///< When the state changed.
};

/// Tells if the handover is not complete: requested or released.
[[nodiscard]] constexpr bool is_open(HandoverState state) noexcept {
    return state == HandoverState::requested || state == HandoverState::released;
}

/// Gives the state after an event, or nothing when the event is not permitted in the state.
[[nodiscard]] std::optional<HandoverState> next_state(HandoverState state, HandoverEvent event) noexcept;

/// A problem in a plan. A plan with problems still works: show them to the person that makes the plan.
struct PlanProblem {
    /// The kinds of problem.
    enum class Kind : u8 {
        empty_block,     ///< The block ends at or before its start. The other checks ignore it.
        overlap,         ///< The block starts before the block before it ends.
        gap,             ///< No block is planned before this block.
        outside_night,   ///< The block starts before the night or ends after it.
        moment_outside,  ///< The moment is before the night or after it.
    };
    Kind kind;    ///< The kind.
    s64 row;      ///< The block or the moment with the problem.
    s64 size_ms;  ///< The length of the overlap, the gap or the part that is outside. 0 for an empty block.
};

/// A night with all its rows, and the rules that Floor and Vox must obey in the same way.
struct NightPlan {
    Night night;                       ///< The night.
    std::vector<NightBlock> blocks;    ///< The blocks, in the order of their start.
    std::vector<NightMoment> moments;  ///< The moments, in the order of their time.
    std::vector<Handover> handovers;   ///< The handovers, in the order of their IDs.

    /// Puts the rows in the order that the other functions need. The store gives plans that are in order.
    void sort();

    /// Gives the block that has the room at a time. A block of a different program gets the room only after its
    /// handover is done, so a late singer keeps the room past the planned end. A block of the same program, or a
    /// block with no program, starts at its time. Gives nullptr before the first block and after the last one.
    ///
    /// The program of this block also controls the lights.
    [[nodiscard]] const NightBlock* current_block(s64 now_ms) const noexcept;

    /// Gives the first block after the current block, or the first block of the night before the start.
    [[nodiscard]] const NightBlock* next_block(s64 now_ms) const noexcept;

    /// Gives how late the night is: the time since the next block of a different program should have the room.
    /// Gives 0 when the night is on time.
    [[nodiscard]] s64 late_ms(s64 now_ms) const noexcept;

    /// Gives the open handover, or nullptr.
    [[nodiscard]] const Handover* open_handover() const noexcept;

    /// Gives the waiting moments that a program must do now. The program must claim each one in the store before it
    /// does the action, because a second program can see the same moment.
    [[nodiscard]] std::vector<const NightMoment*> due_moments(s64 now_ms, std::string_view app) const;

    /// Finds the problems of the plan, the blocks first.
    [[nodiscard]] std::vector<PlanProblem> problems() const;

private:
    /// Gives the index of the block that has the room, or nothing. It does not check the end of the last block.
    [[nodiscard]] std::optional<usize> room_index(s64 now_ms) const noexcept;

    /// Tells if the handover to a block is done.
    [[nodiscard]] bool handed_over_to(BlockId block) const noexcept;
};

}  // namespace dc::venue
