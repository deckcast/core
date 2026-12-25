// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/runner.hpp>

#include <algorithm>
#include <array>
#include <iterator>
#include <utility>

namespace dc::broadcast {

/// Uses the state as the index.
std::string_view name_of(AsRunState state) noexcept {
    constexpr std::array<std::string_view, 4> names = {"played", "cut", "skipped", "failed"};
    return names[static_cast<usize>(state) % names.size()];
}

/// Has no player.
RundownRunner::~RundownRunner() = default;

/// A program without Auto DJ.
std::optional<RundownItem> RundownRunner::fill(s64 /*from_ms*/, std::optional<s64> /*until_ms*/) {
    return std::nullopt;
}

/// Compares the planned starts, because the keys of a new rundown can be different.
void RundownRunner::load(std::vector<RundownItem> items) {
    const auto first = std::find_if(items.begin(), items.end(), [this](const RundownItem& item) {
        return !item.secondary() && item.starts_ms > done_ms_;
    });
    std::deque<RundownItem> waiting(std::make_move_iterator(first), std::make_move_iterator(items.end()));
    prepared_ = prepared_ && !waiting.empty() && !waiting_.empty() && waiting.front() == waiting_.front();
    waiting_ = std::move(waiting);
}

/// A hard item that is due has priority. Then the item on air continues, or the next item starts.
void RundownRunner::advance(s64 now_ms) {
    // Each turn removes a waiting item, or ends the item on air, or stops the loop.
    for (;;) {
        // An item that ended before the hard start played to its end.
        const usize hard = next_hard();
        const s64 hard_ms = hard < waiting_.size() ? waiting_[hard].starts_ms : std::numeric_limits<s64>::max();
        if (current_ && !current_->open_end && current_->item.ends_ms <= std::min(now_ms, hard_ms)) {
            advance_graphics(current_->item.ends_ms);
            finish(current_->item.ends_ms, false);
        }
        if (start_due_hard(now_ms)) {
            continue;
        }
        if (current_ || !start_after_end(now_ms)) {
            break;
        }
    }
    advance_graphics(now_ms);
    prepare_next(now_ms);
}

/// The next call of advance() starts the next item at this time.
void RundownRunner::ended(s64 at_ms) {
    if (current_) {
        finish(std::max(at_ms, current_->item.starts_ms), false);
    }
}

/// The next item can be hard or soft: the person decides.
void RundownRunner::play_next(s64 now_ms, std::string_view person) {
    if (waiting_.empty()) {
        return;
    }
    const bool cuts = current_.has_value();
    if (cuts) {
        finish(now_ms, true, person);
    }
    if (!start_first(now_ms, 0, cuts, person)) {
        free_ms_ = now_ms;
    }
    prepare_next(now_ms);
}

/// Puts the item before the graphics of no item: an index in the middle of a group moves to its end.
void RundownRunner::insert(usize index, RundownItem item) {
    index = std::min(index, waiting_.size());
    while (index < waiting_.size() && waiting_[index].secondary()) {
        ++index;
    }
    prepared_ = prepared_ && index != 0;
    waiting_.insert(waiting_.begin() + static_cast<std::ptrdiff_t>(index), std::move(item));
}

/// Removes the item and the graphics after it.
void RundownRunner::remove(usize index, s64 now_ms, std::string_view person) {
    if (index >= waiting_.size()) {
        return;
    }
    usize end = index + 1;
    while (!waiting_[index].secondary() && end < waiting_.size() && waiting_[end].secondary()) {
        ++end;
    }
    for (usize i = index; i < end; ++i) {
        log(entry_of(waiting_[i], AsRunState::skipped, waiting_[i].starts_ms, now_ms, now_ms, person));
    }
    waiting_.erase(waiting_.begin() + static_cast<std::ptrdiff_t>(index),
                   waiting_.begin() + static_cast<std::ptrdiff_t>(end));
    prepared_ = prepared_ && index != 0;
}

/// The graphic has no planned start, because it is not in the rundown.
Result<void> RundownRunner::show_graphic(RundownItem graphic, s64 now_ms, std::string_view person) {
    constexpr s64 day_ms = 24 * 3'600'000;
    if (!graphic.secondary()) {
        return fail(ErrorCode::invalid_argument, "The item is not a graphic.");
    }
    if (!current_) {
        return fail(ErrorCode::conflict, "Nothing is on air under the graphic.");
    }
    const s64 length_ms = graphic.ends_ms - graphic.starts_ms;
    graphic.starts_ms = 0;
    graphic.ends_ms = length_ms > 0 ? length_ms : day_ms;
    Playing playing = playing_of(std::move(graphic), now_ms, 0, person);
    prepare(playing.item);
    if (auto started = start(playing.item, {now_ms, 0, false}); !started) {
        log(entry_of(playing.item, AsRunState::failed, 0, now_ms, now_ms, person));
        return started;
    }
    shown_.push_back(std::move(playing));
    return {};
}

/// Follows the rules of advance() without a change.
std::vector<RundownItem> RundownRunner::forecast(s64 now_ms) const {
    std::vector<RundownItem> out;
    const TickRate& rate = settings_.rate;
    std::optional<s64> next = free_ms_;
    if (current_) {
        next = current_->open_end ? now_ms : std::max(now_ms, current_->item.ends_ms);
    }
    s64 moved_ticks = 0;  // The change of the last item, for its graphics.
    bool has_item = false;
    for (usize i = 0; i < waiting_.size(); ++i) {
        RundownItem item = waiting_[i];
        if (item.secondary()) {
            if (has_item) {
                item.starts_ms = rate.to_ms(rate.to_tick(item.starts_ms) + moved_ticks);
                item.ends_ms = rate.to_ms(rate.to_tick(item.ends_ms) + moved_ticks);
                out.push_back(std::move(item));
            }
            continue;
        }
        const s64 planned = item.starts_ms;
        const s64 start = item.start == StartMode::hard ? std::max(planned, now_ms) : next.value_or(planned);
        if (item.start == StartMode::hard) {
            while (!out.empty() && out.back().starts_ms >= start) {
                out.pop_back();
            }
            for (RundownItem& before : out) {
                before.ends_ms = std::min(before.ends_ms, start);
            }
        }
        has_item = true;
        moved_ticks = rate.to_tick(start) - rate.to_tick(planned);
        item.starts_ms = start;
        item.ends_ms = rate.to_ms(rate.to_tick(item.ends_ms) + moved_ticks);
        next = item.ends_ms;
        out.push_back(std::move(item));
    }
    return out;
}

/// Adds the lengths of the soft items before the hard item.
std::optional<s64> RundownRunner::spare_ms(s64 now_ms) const {
    const usize hard = next_hard();
    if (hard == waiting_.size()) {
        return std::nullopt;
    }
    const TickRate& rate = settings_.rate;
    s64 end = rate.to_tick(now_ms);
    if (current_ && !current_->open_end) {
        end = std::max(end, rate.to_tick(current_->planned_end_ms));
    }
    for (usize i = 0; i < hard; ++i) {
        if (!waiting_[i].secondary()) {
            end += rate.to_tick(waiting_[i].ends_ms) - rate.to_tick(waiting_[i].starts_ms);
        }
    }
    return waiting_[hard].starts_ms - rate.to_ms(end);
}

/// Copies the texts.
AsRunEntry RundownRunner::entry_of(const RundownItem& item, AsRunState state, s64 planned_ms, s64 starts_ms,
                                   s64 ends_ms, std::string_view person) {
    AsRunEntry entry;
    entry.kind = item.kind;
    entry.state = state;
    entry.planned_ms = planned_ms;
    entry.starts_ms = starts_ms;
    entry.ends_ms = ends_ms;
    entry.show = item.show;
    entry.show_time = item.show_time;
    entry.media = item.media;
    entry.title = item.title;
    entry.artist = item.artist;
    entry.album = item.album;
    entry.source = item.source;
    entry.person = person;
    return entry;
}

/// Looks at the items that are not graphics.
usize RundownRunner::next_hard() const noexcept {
    const auto at = std::find_if(waiting_.begin(), waiting_.end(), [](const RundownItem& item) {
        return item.start == StartMode::hard && !item.secondary();
    });
    return static_cast<usize>(at - waiting_.begin());
}

/// The graphics keep their distance from the start of the item.
bool RundownRunner::start_first(s64 at_ms, s64 skip_ms, bool cuts, std::string_view person) {
    RundownItem item = std::move(waiting_.front());
    waiting_.pop_front();
    std::vector<RundownItem> graphics;
    while (!waiting_.empty() && waiting_.front().secondary()) {
        graphics.push_back(std::move(waiting_.front()));
        waiting_.pop_front();
    }
    done_ms_ = std::max(done_ms_, item.starts_ms);
    if (!prepared_) {
        prepare(item);
    }
    prepared_ = false;
    const s64 planned_ms = item.starts_ms;
    if (!start_item(std::move(item), at_ms, skip_ms, cuts, person)) {
        return false;
    }
    const TickRate& rate = settings_.rate;
    const s64 moved = rate.to_tick(at_ms) - rate.ticks(skip_ms) - rate.to_tick(planned_ms);
    for (RundownItem& graphic : graphics) {
        const s64 graphic_ms = rate.to_ms(rate.to_tick(graphic.starts_ms) + moved);
        graphics_.push_back(playing_of(std::move(graphic), graphic_ms, 0, {}));
    }
    return true;
}

/// Counts the end in ticks, so that a long sequence does not drift.
RundownRunner::Playing RundownRunner::playing_of(RundownItem item, s64 at_ms, s64 skip_ms,
                                                 std::string_view person) const {
    const TickRate& rate = settings_.rate;
    Playing playing;
    playing.planned_ms = item.starts_ms;
    playing.open_end = item.ends_ms <= item.starts_ms;
    playing.person = person;
    const s64 length = rate.to_tick(item.ends_ms) - rate.to_tick(item.starts_ms) - rate.ticks(skip_ms);
    item.starts_ms = at_ms;
    item.ends_ms = playing.open_end ? at_ms : rate.to_ms(rate.to_tick(at_ms) + length);
    playing.planned_end_ms = item.ends_ms;
    playing.item = std::move(item);
    return playing;
}

/// The derived class gets the item with its real times.
bool RundownRunner::start_item(RundownItem item, s64 at_ms, s64 skip_ms, bool cuts, std::string_view person) {
    Playing playing = playing_of(std::move(item), at_ms, skip_ms, person);
    if (!start(playing.item, {at_ms, skip_ms, cuts})) {
        log(entry_of(playing.item, AsRunState::failed, playing.planned_ms, at_ms, at_ms, person));
        return false;
    }
    current_ = std::move(playing);
    free_ms_.reset();
    return true;
}

/// The graphics end with their item. The person who cuts an item is in the log, else the person who started it.
void RundownRunner::finish(s64 at_ms, bool cut, std::string_view person) {
    for (const Playing& graphic : shown_) {
        stop(graphic.item, at_ms, cut);
        log(entry_of(graphic.item, cut ? AsRunState::cut : AsRunState::played, graphic.planned_ms,
                     graphic.item.starts_ms, at_ms, graphic.person));
    }
    shown_.clear();
    for (const Playing& graphic : graphics_) {
        log(entry_of(graphic.item, AsRunState::skipped, graphic.planned_ms, at_ms, at_ms, {}));
    }
    graphics_.clear();
    stop(current_->item, at_ms, cut);
    log(entry_of(current_->item, cut ? AsRunState::cut : AsRunState::played, current_->planned_ms,
                 current_->item.starts_ms, at_ms, person.empty() ? std::string_view(current_->person) : person));
    current_.reset();
    free_ms_ = at_ms;
}

/// Logs the items in their order.
void RundownRunner::skip(usize count, s64 now_ms, std::string_view person) {
    for (usize i = 0; i < count; ++i) {
        const RundownItem& item = waiting_.front();
        if (!item.secondary()) {
            done_ms_ = std::max(done_ms_, item.starts_ms);
        }
        log(entry_of(item, AsRunState::skipped, item.starts_ms, now_ms, now_ms, person));
        waiting_.pop_front();
    }
    prepared_ = prepared_ && count == 0;
}

/// Uses the exact times, so that a frame of delay in the call is not in the log.
void RundownRunner::advance_graphics(s64 now_ms) {
    for (usize i = 0; i < shown_.size();) {
        if (shown_[i].item.ends_ms <= now_ms) {
            const Playing done = std::move(shown_[i]);
            shown_.erase(shown_.begin() + static_cast<std::ptrdiff_t>(i));
            stop(done.item, done.item.ends_ms, false);
            log(entry_of(done.item, AsRunState::played, done.planned_ms, done.item.starts_ms, done.item.ends_ms,
                         done.person));
        } else {
            ++i;
        }
    }
    while (!graphics_.empty() && graphics_.front().item.starts_ms <= now_ms) {
        Playing graphic = std::move(graphics_.front());
        graphics_.erase(graphics_.begin());
        const RundownItem& item = graphic.item;
        if (item.ends_ms <= now_ms) {
            log(entry_of(item, AsRunState::skipped, graphic.planned_ms, now_ms, now_ms, {}));
            continue;
        }
        prepare(item);
        if (!start(item, {item.starts_ms, 0, false})) {
            log(entry_of(item, AsRunState::failed, graphic.planned_ms, now_ms, now_ms, {}));
            continue;
        }
        shown_.push_back(std::move(graphic));
    }
}

/// Takes the last hard item that is due, when a long stop of the program made more than one late.
bool RundownRunner::start_due_hard(s64 now_ms) {
    usize due = waiting_.size();
    for (usize i = 0; i < waiting_.size(); ++i) {
        const RundownItem& item = waiting_[i];
        if (item.start == StartMode::hard && !item.secondary()) {
            if (item.starts_ms > now_ms) {
                break;
            }
            due = i;
        }
    }
    if (due == waiting_.size()) {
        return false;
    }
    const s64 at_ms = waiting_[due].starts_ms;
    const bool cuts = current_.has_value();
    if (cuts) {
        advance_graphics(std::max(at_ms, current_->item.starts_ms));
        finish(std::max(at_ms, current_->item.starts_ms), !current_->open_end);
    }
    skip(due, now_ms, {});
    if (now_ms - at_ms <= settings_.late_ms) {
        if (!start_first(at_ms, 0, cuts, {})) {
            free_ms_ = at_ms;
        }
        return true;
    }
    free_ms_.reset();  // The program was away: join the item that is due now.
    const bool open_end = waiting_.front().ends_ms <= waiting_.front().starts_ms;
    if (!open_end && waiting_.front().ends_ms <= now_ms) {
        const usize count = 1 + static_cast<usize>(std::find_if(waiting_.begin() + 1, waiting_.end(),
                                                                [](const RundownItem& i) { return !i.secondary(); }) -
                                                   (waiting_.begin() + 1));
        skip(count, now_ms, {});
        return true;
    }
    if (!start_first(now_ms, open_end ? 0 : now_ms - at_ms, cuts, {})) {
        free_ms_ = now_ms;
    }
    return true;
}

/// A soft item follows the item before it. Without one, it starts at its planned time.
bool RundownRunner::start_after_end(s64 now_ms) {
    const bool follows = free_ms_ && now_ms - *free_ms_ <= settings_.late_ms;
    const s64 from_ms = follows ? *free_ms_ : now_ms;
    if (from_ms > now_ms) {
        return false;
    }
    if (!waiting_.empty() && waiting_.front().secondary()) {
        skip(1, now_ms, {});  // A graphic without an item.
        return true;
    }
    if (!waiting_.empty() && waiting_.front().start == StartMode::soft) {
        const RundownItem& next = waiting_.front();
        if (follows) {
            if (!start_first(from_ms, 0, false, {})) {
                free_ms_ = from_ms;
            }
            return true;
        }
        if (next.ends_ms > next.starts_ms && next.ends_ms <= now_ms) {
            skip(1, now_ms, {});
            return true;
        }
        if (next.starts_ms <= now_ms) {
            const s64 late = now_ms - next.starts_ms;
            const bool join = late > settings_.late_ms && next.ends_ms > next.starts_ms;
            if (!start_first(join ? now_ms : next.starts_ms, join ? late : 0, false, {})) {
                free_ms_ = now_ms;
            }
            return true;
        }
    }
    const std::optional<s64> until = waiting_.empty() ? std::nullopt : std::optional(waiting_.front().starts_ms);
    auto extra = fill(from_ms, until);
    if (!extra) {
        return false;
    }
    // The item is not in the rundown, so it has no planned start.
    prepare(*extra);
    if (!start_item(std::move(*extra), from_ms, 0, false, {})) {
        return false;
    }
    current_->planned_ms = 0;
    return true;
}

/// The next item can be soft or hard.
void RundownRunner::prepare_next(s64 now_ms) {
    if (prepared_ || waiting_.empty() || waiting_.front().secondary()) {
        return;
    }
    s64 due = waiting_.front().starts_ms;
    if (waiting_.front().start == StartMode::soft && current_ && !current_->open_end) {
        due = current_->item.ends_ms;
    }
    if (due - now_ms <= settings_.prepare_ms) {
        prepare(waiting_.front());
        prepared_ = true;
    }
}

}  // namespace dc::broadcast
