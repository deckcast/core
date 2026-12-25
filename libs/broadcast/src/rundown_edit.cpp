// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/rundown_edit.hpp>

#include <algorithm>
#include <cstddef>
#include <string>
#include <unordered_map>
#include <utility>

namespace dc::broadcast {

namespace {

/// Gives a name for a message.
std::string name_of(const RundownItem& item) {
    return !item.title.empty() ? item.title : !item.source.empty() ? item.source : std::string(info_of(item.kind).name);
}

/// Puts the groups of a rundown one after the other. A group is an item with its graphics. It lives during one call of
/// retime().
class Retimer {
public:
    /// Keeps the items before an index. A first item that is soft starts at from_ms. The library can be much larger
    /// than the rundown, so only the lengths of the other items go into the map.
    Retimer(std::span<const RundownItem> items, usize first, s64 from_ms, const TickRate& rate,
            std::span<const MediaItem> library)
        : rate_(rate), from_ms_(from_ms) {
        const auto kept = items.first(first);
        out_.items.reserve(items.size());
        out_.items.assign(kept.begin(), kept.end());
        find_last();
        for (const RundownItem& item : items.subspan(first)) {
            if (item.media != 0) {
                lengths_.emplace(item.media, 0);
            }
        }
        for (const MediaItem& item : library) {
            if (const auto found = lengths_.find(item.id); found != lengths_.end()) {
                found->second = item.length_ms;
            }
        }
    }

    /// Adds one item with its graphics.
    [[nodiscard]] Result<void> add(std::span<const RundownItem> group) {
        const RundownItem& item = group.front();
        if (item.start == StartMode::hard) {
            if (auto done = cut(item.starts_ms, name_of(item)); !done) {
                return done;
            }
        }
        place(group, item.start == StartMode::hard ? item.starts_ms : free_ms_);
        return {};
    }

    /// Leaves out the songs that start at a time or after it. next is the name of the item that needs the time.
    [[nodiscard]] Result<void> leave_out(s64 at_ms, const std::string& next) {
        while (last_ != none && out_.items[last_].starts_ms >= at_ms) {
            const RundownItem& item = out_.items[last_];
            if (item.kind != ItemKind::song) {
                return fail(ErrorCode::conflict, "\"" + name_of(item) + "\" has no time before " + next + ".");
            }
            out_.left_out.push_back(item);
            out_.items.resize(last_);
            find_last();
        }
        return {};
    }

    /// Ends the items at a time.
    [[nodiscard]] Result<void> cut(s64 at_ms, const std::string& next) {
        if (auto done = leave_out(at_ms, next); !done || last_ == none) {
            return done;
        }
        const auto last = out_.items.begin() + static_cast<std::ptrdiff_t>(last_);
        out_.items.erase(
            std::remove_if(last, out_.items.end(), [at_ms](const RundownItem& i) { return i.starts_ms >= at_ms; }),
            out_.items.end());
        for (usize i = last_; i < out_.items.size(); ++i) {
            out_.items[i].ends_ms = std::min(out_.items[i].ends_ms, at_ms);
        }
        return {};
    }

    /// Gives the result.
    [[nodiscard]] Retimed take() && { return std::move(out_); }

private:
    static constexpr usize none = static_cast<usize>(-1);

    /// Finds the last item that is not a graphic.
    void find_last() {
        const auto found =
            std::find_if(out_.items.rbegin(), out_.items.rend(), [](const RundownItem& i) { return !i.secondary(); });
        last_ = found == out_.items.rend() ? none : static_cast<usize>(out_.items.rend() - found) - 1;
        free_ms_ = last_ == none ? from_ms_ : found->ends_ms;
    }

    /// Gives the length of an item. The planned time can be shorter, because a hard start cut the item.
    [[nodiscard]] s64 length_of(const RundownItem& item) const {
        const s64 planned = item.ends_ms - item.starts_ms;
        const auto found = item.media != 0 ? lengths_.find(item.media) : lengths_.end();
        return found != lengths_.end() ? std::max(planned, found->second) : planned;
    }

    /// Adds a group at a time.
    void place(std::span<const RundownItem> group, s64 at_ms) {
        const RundownItem& old = group.front();
        const s64 start = rate_.to_ms(rate_.to_tick(at_ms));
        const s64 end = rate_.end_of(start, length_of(old));
        for (const RundownItem& item : group) {
            RundownItem placed = item;
            const bool to_the_end = item.ends_ms >= old.ends_ms;
            placed.starts_ms = rate_.end_of(start, item.starts_ms - old.starts_ms);
            placed.ends_ms =
                to_the_end ? end : std::min(end, rate_.end_of(placed.starts_ms, item.ends_ms - item.starts_ms));
            out_.items.push_back(std::move(placed));
        }
        last_ = out_.items.size() - group.size();
        free_ms_ = end;
    }

    TickRate rate_;
    s64 from_ms_;
    std::unordered_map<MediaId, s64> lengths_;
    Retimed out_;
    usize last_{none};  ///< The last item that is not a graphic.
    s64 free_ms_{0};    ///< The end of the last item, or the start of the rundown.
};

/// Gives an iterator to an index.
auto at(std::vector<RundownItem>& items, usize index) {
    return items.begin() + static_cast<std::ptrdiff_t>(index);
}

/// Gives the index of the first item that starts at a time or after it. A graphic is never the result.
usize place_of(const std::vector<RundownItem>& items, s64 at_ms) {
    const auto found =
        std::ranges::find_if(items, [at_ms](const RundownItem& i) { return !i.secondary() && i.starts_ms >= at_ms; });
    return static_cast<usize>(found - items.begin());
}

}  // namespace

/// A graphic at the start has no item, so it stays where it is.
Result<Retimed> retime(std::vector<RundownItem> items, usize first, const TickRate& rate,
                       std::span<const MediaItem> library, const RundownSpan& span) {
    first = std::min(first, items.size());
    while (first < items.size() && items[first].secondary()) {
        ++first;
    }
    const std::span<const RundownItem> all(items);
    Retimer retimer(all, first, span.from_ms, rate, library);
    for (usize i = first; i < items.size();) {
        const usize next = end_of_group(all, i);
        if (auto done = retimer.add(all.subspan(i, next - i)); !done) {
            return done.error();
        }
        i = next;
    }
    if (auto done = span.hard_end ? retimer.cut(span.to_ms, "the next rundown")
                                  : retimer.leave_out(span.to_ms, "the end of the rundown");
        !done) {
        return done.error();
    }
    return std::move(retimer).take();
}

/// The graphics are after their item.
usize end_of_group(std::span<const RundownItem> items, usize index) noexcept {
    do {
        ++index;
    } while (index < items.size() && items[index].secondary());
    return std::min(index, items.size());
}

/// Goes past the graphics.
usize start_of_group_before(std::span<const RundownItem> items, usize index) noexcept {
    while (index > 0) {
        --index;
        if (!items[index].secondary()) {
            break;
        }
    }
    return index;
}

/// A graphic does not move the other items.
usize insert_item(std::vector<RundownItem>& items, RundownItem item, usize index) {
    index = std::min(index, items.size());
    if (item.secondary() && index > 0) {
        const usize main = start_of_group_before(items, index);
        const s64 length_ms = item.ends_ms - item.starts_ms;
        item.show = items[main].show;
        item.show_time = items[main].show_time;
        item.starts_ms = items[main].starts_ms;
        item.ends_ms = std::min(items[main].ends_ms, item.starts_ms + length_ms);
        items.insert(at(items, index), std::move(item));
        return end_of_group(items, main);
    }
    if (item.start == StartMode::hard) {
        index = place_of(items, item.starts_ms);
    }
    items.insert(at(items, index), std::move(item));
    return index;
}

/// Moves the graphics with the start. A graphic that ended with the item gets the new end.
usize replace_item(std::vector<RundownItem>& items, RundownItem item, usize index) {
    const RundownItem old = std::exchange(items[index], item);
    if (item.secondary()) {
        return start_of_group_before(items, index);
    }
    const usize end = end_of_group(items, index);
    for (usize i = index + 1; i < end; ++i) {
        RundownItem& graphic = items[i];
        const bool to_the_end = graphic.ends_ms >= old.ends_ms;
        graphic.starts_ms += item.starts_ms - old.starts_ms;
        graphic.ends_ms =
            to_the_end ? item.ends_ms : std::min(item.ends_ms, graphic.ends_ms + item.starts_ms - old.starts_ms);
    }
    if (item.start == StartMode::soft || item.starts_ms == old.starts_ms) {
        return index;
    }
    const std::vector<RundownItem> group(at(items, index), at(items, end));
    items.erase(at(items, index), at(items, end));
    const usize place = place_of(items, item.starts_ms);
    items.insert(at(items, place), group.begin(), group.end());
    return std::min(index, place);
}

/// Removes the graphics too.
usize remove_item(std::vector<RundownItem>& items, usize index) {
    const usize end = items[index].secondary() ? index + 1 : end_of_group(items, index);
    items.erase(at(items, index), at(items, end));
    return index;
}

/// Exchanges two groups. The first and the last item have no such neighbor.
Result<usize> move_item(std::vector<RundownItem>& items, usize index, bool earlier) {
    const usize from = earlier ? start_of_group_before(items, index) : index;
    const usize middle = earlier ? index : end_of_group(items, index);
    if (from < middle && middle < items.size()) {
        const RundownItem& first = items[from];
        const s64 free_ms = from == 0 ? first.starts_ms : items[start_of_group_before(items, from)].ends_ms;
        if (first.start == StartMode::hard && free_ms >= first.starts_ms) {
            return fail(ErrorCode::conflict, "\"" + name_of(first) + "\" has a hard start and no free time before it.");
        }
        std::rotate(at(items, from), at(items, middle), at(items, end_of_group(items, middle)));
    }
    return from;
}

/// Compares each item with the latest end before it.
std::vector<RundownProblem> find_gaps(std::span<const RundownItem> items) {
    std::vector<RundownProblem> gaps;
    const RundownItem* before = nullptr;
    for (const RundownItem& item : items) {
        if (item.secondary()) {
            continue;
        }
        if (before != nullptr && item.starts_ms > before->ends_ms) {
            gaps.push_back({RundownProblemKind::gap, before->ends_ms, item.starts_ms, {}});
        }
        before = &item;
    }
    return gaps;
}

}  // namespace dc::broadcast
