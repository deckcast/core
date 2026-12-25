// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Plays a rundown. The base class has the rules for the time: hard and soft starts, late starts, skips and the log. A
/// program derives a class that plays the items, for example on the decks of Air or on the layers of Roll.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/as_run.hpp>
#include <deckcast/broadcast/rundown.hpp>
#include <deckcast/broadcast/tick_rate.hpp>

#include <deque>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::broadcast {

/// The settings of a runner.
struct RunnerSettings {
    TickRate rate;           ///< The rate of the channel (see ChannelRules).
    s64 prepare_ms{10'000};  ///< The time between prepare() and the start of an item.
    /// The largest delay of a call of advance() that does not move a start. An item that is later than this starts in
    /// its middle when it was due at a time, and starts now when it follows another item.
    s64 late_ms{1'000};
};

/// How an item starts.
struct ItemStart {
    s64 at_ms{0};      ///< The start on the clock, UTC. It can be some milliseconds in the past.
    s64 skip_ms{0};    ///< The time from the start of the item that is already past, after a restart of the program.
    bool cuts{false};  ///< The item before it did not play to its end.
};

/// Plays the items of a rundown in their order. Call all the functions from one control thread, not from the audio
/// thread. The derived class must not call them from its own virtual functions.
class RundownRunner {
public:
    RundownRunner(const RundownRunner&) = delete;
    RundownRunner& operator=(const RundownRunner&) = delete;

    /// Stops nothing: the derived class stops its players.
    virtual ~RundownRunner();

    /// Replaces the items that wait. The item on air continues, and the items before it do not come back. The items
    /// must be in the order of a Rundown.
    void load(std::vector<RundownItem> items);

    /// Moves the rundown to the time now. Call it often, for example 50 times in one second, and one time after each
    /// of the other functions that change the rundown.
    void advance(s64 now_ms);

    /// Ends the item on air. A program calls it when a file is shorter than its planned length.
    void ended(s64 at_ms);

    /// Cuts the item on air and starts the next one, because a person asks for it.
    void play_next(s64 now_ms, std::string_view person);

    /// Adds an item before the waiting item with this index, with its graphics after it. An index after the end adds
    /// it at the end. The item starts soft when the item is soft: its planned start has no effect.
    void insert(usize index, RundownItem item);

    /// Removes a waiting item with its graphics, and logs it as skipped. An index that does not exist does nothing.
    void remove(usize index, s64 now_ms, std::string_view person);

    /// Shows a graphic over the item on air now, because a person asks for it. The rundown does not change.
    /// @param graphic  An item of a secondary kind. The time from its start to its end is its length. Without a
    ///                 length, it stays until the item on air ends, but at most for 24 hours.
    /// @param now_ms   The time, UTC.
    /// @param person   The person, for the log.
    /// @return ErrorCode::conflict when nothing is on air, or the error of start().
    [[nodiscard]] Result<void> show_graphic(RundownItem graphic, s64 now_ms, std::string_view person);

    /// Gives the item on air with its real start and its expected end, or null.
    [[nodiscard]] const RundownItem* current() const noexcept { return current_ ? &current_->item : nullptr; }

    /// Gives the items that wait, with their planned times.
    [[nodiscard]] const std::deque<RundownItem>& waiting() const noexcept { return waiting_; }

    /// Gives the waiting items with the times that they will have now, when nothing changes. An item that has no time
    /// before a hard start is not in the list.
    [[nodiscard]] std::vector<RundownItem> forecast(s64 now_ms) const;

    /// Gives the time that is left between the end of the soft items and the next hard start. A negative value is the
    /// time that the hard start will cut. Gives no value when no hard item waits.
    [[nodiscard]] std::optional<s64> spare_ms(s64 now_ms) const;

protected:
    /// Makes a runner with no items.
    explicit RundownRunner(const RunnerSettings& settings) noexcept : settings_(settings) {}

    /// Gets an item ready, for example loads a file. The runner calls it one time for the next item. When no time is
    /// left, start() comes at once after it.
    virtual void prepare(const RundownItem& item) = 0;

    /// Starts an item. An error logs the item as failed, and the next item starts.
    [[nodiscard]] virtual Result<void> start(const RundownItem& item, const ItemStart& how) = 0;

    /// Stops an item at a time. For an item that is before another one, it comes before start() of the next item, so
    /// that the program can fade it out or keep it for a crossfade.
    virtual void stop(const RundownItem& item, s64 at_ms, bool cut) = 0;

    /// Gives an item for a time without an item, for example from Auto DJ. The base class gives none.
    [[nodiscard]] virtual std::optional<RundownItem> fill(s64 from_ms, std::optional<s64> until_ms);

    /// Keeps an entry of the as-run log. The runner calls it when an item ends or is skipped.
    virtual void log(const AsRunEntry& entry) = 0;

private:
    /// An item on air.
    struct Playing {
        RundownItem item;       ///< With the real start and the expected end.
        s64 planned_ms{0};      ///< The planned start.
        s64 planned_end_ms{0};  ///< The end without a cut.
        bool open_end{false};   ///< The item plays until the next item starts.
        std::string person;     ///< The person who started it.
    };

    /// Makes the entry of an item.
    [[nodiscard]] static AsRunEntry entry_of(const RundownItem& item, AsRunState state, s64 planned_ms, s64 starts_ms,
                                             s64 ends_ms, std::string_view person);

    /// Gives the index of the first waiting item that starts hard, or the number of waiting items.
    [[nodiscard]] usize next_hard() const noexcept;

    /// Makes the state of an item that starts at a time.
    [[nodiscard]] Playing playing_of(RundownItem item, s64 at_ms, s64 skip_ms, std::string_view person) const;

    /// Takes the first waiting item and its graphics, and starts them. Gives false when the item failed.
    bool start_first(s64 at_ms, s64 skip_ms, bool cuts, std::string_view person);

    /// Starts an item and keeps it as the item on air.
    bool start_item(RundownItem item, s64 at_ms, s64 skip_ms, bool cuts, std::string_view person);

    /// Stops the item on air and its graphics, and logs them.
    void finish(s64 at_ms, bool cut, std::string_view person = {});

    /// Logs the first waiting items as skipped.
    void skip(usize count, s64 now_ms, std::string_view person);

    /// Starts and stops the graphics of the item on air.
    void advance_graphics(s64 now_ms);

    /// Starts the hard item that is due. Gives false when none is due.
    bool start_due_hard(s64 now_ms);

    /// Starts the next item when nothing is on air. Gives false when nothing can start now.
    bool start_after_end(s64 now_ms);

    /// Gives the next item to the program when its start is near.
    void prepare_next(s64 now_ms);

    RunnerSettings settings_;
    std::deque<RundownItem> waiting_;
    std::optional<Playing> current_;
    std::vector<Playing> graphics_;                 ///< The graphics of the item on air that did not start.
    std::vector<Playing> shown_;                    ///< The graphics on air.
    std::optional<s64> free_ms_;                    ///< The end of the last item, when the next item can follow it.
    s64 done_ms_{std::numeric_limits<s64>::min()};  ///< The planned start of the last item that is complete.
    bool prepared_{false};                          ///< The first waiting item got prepare().
};

}  // namespace dc::broadcast
