// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/rundown.hpp>

#include <deckcast/base/civil.hpp>
#include <deckcast/base/time_zone.hpp>

#include <algorithm>
#include <optional>
#include <string_view>
#include <utility>

namespace dc::broadcast {

namespace {

constexpr s64 hour_s = 3600;
constexpr s64 hour_ms = hour_s * 1000;
constexpr s64 day_ms = 24 * hour_ms;

/// The rotation does not use shorter items, because they cannot fill an open time.
constexpr s64 min_rotated_ms = 100;

/// Gives the categories that have a song, each with weight 1. When there is none, gives a list that plays nothing.
std::vector<CategoryWeight> song_categories(const std::vector<MediaItem>& library) {
    std::vector<CategoryWeight> out;
    for (const MediaItem& item : library) {
        const auto same = [&item](const CategoryWeight& w) { return w.category == item.category; };
        if (item.kind == ItemKind::song && !item.category.empty() && std::none_of(out.begin(), out.end(), same)) {
            out.push_back({item.category, 1});
        }
    }
    if (out.empty()) {
        out.push_back({"", 0});
    }
    return out;
}

}  // namespace

/// Adds the items of the parts to a rundown. It lives during one call of make().
class RundownMaker::Builder {
public:
    /// Refers to the maker and to the rundown.
    Builder(RundownMaker& maker, Rundown& out) : maker_(maker), rate_(maker.plan_.rules.rate), out_(out) {}

    /// Adds the items of one part.
    void add(const Part& part) {
        show_started_ = starts_show(part);
        if (show_started_) {
            cut(align(part.from_ms));
            hard_next_ = true;
        }
        maker_.free_ms_ = std::max(maker_.free_ms_, align(part.from_ms));

        const std::vector<const ClockSlot*> slots = slots_of(part);
        for (usize i = 0; i < slots.size(); ++i) {
            if (is_hard(*slots[i])) {
                const s64 at = hard_time(part, *slots[i]);
                fill_until(at);
                cut(at);
                hard_next_ = true;
            }
            add_slot(slots, i, part);
        }
        fill_until(align(part.to_ms));
    }

    /// Tells if the last part started a show, which cuts the items before it.
    [[nodiscard]] bool show_started() const noexcept { return show_started_; }

private:
    /// The end of the time of a slot.
    struct Limit {
        s64 at_ms;    ///< The next hard start, or the end of the part.
        bool hard;    ///< An item cannot start after the limit.
        s64 need_ms;  ///< The time of the slots before the limit that are not songs.
    };

    /// Gives the first tick at or after a time, as a time.
    [[nodiscard]] s64 align(s64 ms) const { return rate_.to_ms(rate_.to_tick(ms)); }

    /// Tells if a slot starts at its time. A graphic has no time of its own.
    [[nodiscard]] static bool is_hard(const ClockSlot& slot) {
        return slot.start == StartMode::hard && !slot.secondary();
    }

    /// Gives the time of a hard slot.
    [[nodiscard]] s64 hard_time(const Part& part, const ClockSlot& slot) const {
        return align(part.from_ms - part.into_hour_ms + slot.offset_ms);
    }

    /// Tells if the show of the part is not the show of the part before it, and keeps the show.
    [[nodiscard]] bool starts_show(const Part& part) {
        const ShowTimeId time = part.show != nullptr ? part.show->show_time : 0;
        const s64 original = part.show != nullptr ? part.show->original_local_s : 0;
        const bool starts = time != 0 && (time != maker_.last_show_time_ || original != maker_.last_original_s_);
        maker_.last_show_time_ = time;
        maker_.last_original_s_ = original;
        show_ = part.show;
        return starts;
    }

    /// Gives the slots whose nominal start is in the part. At the full hour, the last slots stay when they are late.
    [[nodiscard]] std::vector<const ClockSlot*> slots_of(const Part& part) const {
        std::vector<const ClockSlot*> out;
        const Clockwheel* wheel = maker_.wheel_of(part.show);
        if (wheel == nullptr) {
            return out;
        }
        const std::vector<s64> offsets = nominal_offsets(*wheel);
        const s64 end = part.into_hour_ms + part.to_ms - part.from_ms;
        for (usize i = 0; i < offsets.size(); ++i) {
            const bool in_time = offsets[i] < end || (part.ends_hour && !is_hard(wheel->slots[i]));
            if (offsets[i] >= part.into_hour_ms && in_time) {
                out.push_back(&wheel->slots[i]);
            }
        }
        return out;
    }

    /// Gives the time that a slot must have. A song has no such time, because the rundown can leave it out.
    [[nodiscard]] s64 need_of(const ClockSlot& slot) const {
        if (slot.kind == SlotKind::category || slot.secondary()) {
            return 0;
        }
        if (slot.kind == SlotKind::item) {
            const MediaItem* item = find(slot.media);
            return item != nullptr ? item->length_ms : 0;
        }
        return slot.length_ms;
    }

    /// Finds the next hard start after a slot, and adds the times of the slots before it.
    [[nodiscard]] Limit limit_after(const std::vector<const ClockSlot*>& slots, usize i, const Part& part) const {
        s64 need = 0;
        for (usize next = i + 1; next < slots.size(); ++next) {
            if (is_hard(*slots[next])) {
                return {hard_time(part, *slots[next]), true, need};
            }
            need += need_of(*slots[next]);
        }
        return {align(part.to_ms), part.ends_hard, need};
    }

    /// Adds the items of one slot.
    void add_slot(const std::vector<const ClockSlot*>& slots, usize i, const Part& part) {
        const ClockSlot& slot = *slots[i];
        if (slot.secondary()) {
            add_graphic(slot);
            return;
        }
        const Limit limit = limit_after(slots, i, part);
        primary_placed_ = false;
        if (slot.kind == SlotKind::category) {
            add_song(slot.category, limit);
            return;
        }
        if (limit.hard && maker_.free_ms_ >= limit.at_ms) {
            problem(RundownProblemKind::no_time, maker_.free_ms_, maker_.free_ms_, name_of(slot));
            return;
        }
        switch (slot.kind) {
            case SlotKind::fill: add_fill(slot, limit); break;
            case SlotKind::item: add_item(slot); break;
            default: add_source(slot); break;
        }
    }

    /// Adds a song when it and the needed slots after it have time. A category with no item uses the other categories.
    void add_song(const std::string& category, const Limit& limit) {
        if (maker_.free_ms_ >= limit.at_ms) {
            return;
        }
        auto pick = pick_from(category);
        if (!pick) {
            problem(RundownProblemKind::no_media, maker_.free_ms_, maker_.free_ms_, category);
            pick = pick_any();
        }
        if (!pick) {
            return;
        }
        const s64 end = rate_.end_of(maker_.free_ms_, item_of(*pick).length_ms);
        if (limit.need_ms > 0 && end + limit.need_ms > limit.at_ms) {
            return;
        }
        play(*pick);
    }

    /// Adds the adverts of the campaigns that are due and have time. A hard start does not cut them. Tells if there is
    /// one.
    bool add_spots(const std::string& category, s64 end_ms) {
        bool added = false;
        while (maker_.spots_ != nullptr && category == maker_.spot_category_ && maker_.free_ms_ < end_ms) {
            const auto media = maker_.spots_->pick(maker_.free_ms_, end_ms - maker_.free_ms_);
            const MediaItem* item = media ? find(*media) : nullptr;
            if (item == nullptr) {
                break;
            }
            play(*item);
            added = true;
        }
        return added;
    }

    /// Adds items of a category until the length is full. The first item always has a place.
    void add_fill(const ClockSlot& slot, const Limit& limit) {
        const s64 end = rate_.end_of(maker_.free_ms_, slot.length_ms);
        bool first = !add_spots(slot.category, limit.hard ? std::min(end, limit.at_ms) : end);
        while (maker_.free_ms_ < end && !(limit.hard && maker_.free_ms_ >= limit.at_ms)) {
            const auto pick = pick_from(slot.category);
            if (!pick) {
                // A break with only the adverts of campaigns can be short.
                if (first) {
                    problem(RundownProblemKind::no_media, maker_.free_ms_, maker_.free_ms_, slot.category);
                }
                return;
            }
            if (!first && rate_.end_of(maker_.free_ms_, item_of(*pick).length_ms) > end) {
                return;
            }
            play(*pick);
            first = false;
        }
    }

    /// Adds the item that the slot names.
    void add_item(const ClockSlot& slot) {
        const MediaItem* item = find(slot.media);
        if (item == nullptr || item->length_ms <= 0) {
            problem(RundownProblemKind::no_media, maker_.free_ms_, maker_.free_ms_, std::to_string(slot.media));
            return;
        }
        play(*item);
    }

    /// Adds a live source.
    void add_source(const ClockSlot& slot) {
        RundownItem item;
        item.kind = slot.item;
        item.title = slot.title;
        item.source = slot.source;
        append(std::move(item), slot.length_ms);
    }

    /// Adds a graphic over the last item, when the slot before it has an item.
    void add_graphic(const ClockSlot& slot) {
        if (!primary_placed_) {
            return;
        }
        const RundownItem under = out_.items[primary_];
        RundownItem item;
        item.kind = slot.item;
        item.starts_ms = rate_.end_of(under.starts_ms, slot.offset_ms);
        item.ends_ms =
            slot.length_ms > 0 ? std::min(rate_.end_of(item.starts_ms, slot.length_ms), under.ends_ms) : under.ends_ms;
        item.show = under.show;
        item.show_time = under.show_time;
        item.title = slot.title;
        item.source = slot.source;
        if (item.starts_ms < item.ends_ms) {
            out_.items.push_back(std::move(item));
        }
    }

    /// Adds songs of the weighted categories until a time.
    void fill_until(s64 at_ms) {
        while (maker_.free_ms_ < at_ms) {
            const auto pick = pick_any();
            if (!pick) {
                problem(RundownProblemKind::gap, maker_.free_ms_, at_ms, {});
                maker_.free_ms_ = at_ms;
                return;
            }
            play(*pick);
        }
    }

    /// Ends the items at a time. An item that starts later has no place.
    void cut(s64 at_ms) {
        maker_.free_ms_ = at_ms;
        while (!out_.items.empty() && out_.items.back().starts_ms >= at_ms) {
            const RundownItem& item = out_.items.back();
            if (item.kind != ItemKind::song && !item.secondary()) {
                problem(RundownProblemKind::no_time, item.starts_ms, item.starts_ms,
                        item.title.empty() ? item.source : item.title);
            }
            out_.items.pop_back();
        }
        // Only the last item and its graphics can end later.
        for (auto item = out_.items.rbegin(); item != out_.items.rend(); ++item) {
            item->ends_ms = std::min(item->ends_ms, at_ms);
            if (!item->secondary()) {
                break;
            }
        }
        primary_placed_ = false;
    }

    /// Picks from one category. The time of the item gives the random numbers, so that each item can be made again.
    [[nodiscard]] std::optional<RotationPick> pick_from(std::string_view category) {
        return maker_.rotation_.pick_from(category, maker_.free_ms_);
    }

    /// Picks from the weighted categories.
    [[nodiscard]] std::optional<RotationPick> pick_any() {
        maker_.rotation_.reseed(static_cast<u64>(maker_.free_ms_));
        return maker_.rotation_.pick(maker_.free_ms_);
    }

    /// Gives the library item of a pick.
    [[nodiscard]] const MediaItem& item_of(const RotationPick& pick) const {
        return maker_.library_[maker_.rotated_[pick.index]];
    }

    /// Finds a library item by its key, or gives null.
    [[nodiscard]] const MediaItem* find(MediaId media) const {
        const auto found = maker_.media_index_.find(media);
        return found != maker_.media_index_.end() ? &maker_.library_[found->second] : nullptr;
    }

    /// Adds the item of a pick. Only a song that comes back too soon is a problem: a station has few jingles.
    void play(const RotationPick& pick) {
        const MediaItem& item = item_of(pick);
        if (pick.relaxed && item.kind == ItemKind::song) {
            problem(RundownProblemKind::repeat, maker_.free_ms_, maker_.free_ms_, item.title);
        }
        play(item);
    }

    /// Adds a library item and records its play.
    void play(const MediaItem& media) {
        maker_.rotation_.record(rotation_item(media), maker_.free_ms_);
        RundownItem item;
        item.kind = media.kind;
        item.media = media.id;
        item.title = media.title;
        item.artist = media.artist;
        item.album = media.album;
        append(std::move(item), media.length_ms);
    }

    /// Gives an item its time and its show, and adds it. An item is at least one tick long.
    void append(RundownItem item, s64 length_ms) {
        const s64 tick = rate_.to_tick(maker_.free_ms_);
        item.start = std::exchange(hard_next_, false) ? StartMode::hard : StartMode::soft;
        item.starts_ms = maker_.free_ms_;
        item.ends_ms = rate_.to_ms(tick + std::max<s64>(1, rate_.ticks(length_ms)));
        item.show = show_ != nullptr ? show_->show : 0;
        item.show_time = show_ != nullptr ? show_->show_time : 0;
        maker_.free_ms_ = item.ends_ms;
        primary_ = out_.items.size();
        primary_placed_ = true;
        out_.items.push_back(std::move(item));
    }

    /// Adds a problem.
    void problem(RundownProblemKind kind, s64 from_ms, s64 to_ms, std::string detail) {
        out_.problems.push_back({kind, from_ms, to_ms, std::move(detail)});
    }

    /// Gives a name of a slot for a problem.
    [[nodiscard]] std::string name_of(const ClockSlot& slot) const {
        switch (slot.kind) {
            case SlotKind::item: {
                const MediaItem* item = find(slot.media);
                return item != nullptr ? item->title : std::to_string(slot.media);
            }
            case SlotKind::source: return slot.title.empty() ? slot.source : slot.title;
            default: return slot.category;
        }
    }

    RundownMaker& maker_;
    TickRate rate_;
    Rundown& out_;
    const ShowInstance* show_{nullptr};
    bool show_started_{false};    ///< See show_started().
    bool hard_next_{false};       ///< The next item starts at its time.
    usize primary_{0};            ///< The last item that is not a graphic.
    bool primary_placed_{false};  ///< The last slot has an item.
};

/// Makes the index of the library and the rotation. An item without a category is not in the rotation.
RundownMaker::RundownMaker(ChannelPlan plan, std::vector<MediaItem> library)
    : plan_(std::move(plan)), library_(std::move(library)) {
    std::vector<RotationItem> items;
    for (usize i = 0; i < library_.size(); ++i) {
        const MediaItem& item = library_[i];
        media_index_.emplace(item.id, i);
        if (!item.category.empty() && item.length_ms >= min_rotated_ms) {
            items.push_back(rotation_item(item));
            rotated_.push_back(i);
        }
    }
    rotation_.set_library(items);
    rotation_.set_rules(plan_.rules.separation);
    rotation_.set_weights(plan_.rules.weights.empty() ? song_categories(library_) : plan_.rules.weights);
}

/// Keeps the pointer.
void RundownMaker::set_spots(SpotPicker* picker, std::string category) {
    spots_ = picker;
    spot_category_ = std::move(category);
}

/// An item that is no longer in the library has no texts, so the rules cannot use it.
void RundownMaker::record(MediaId media, s64 played_at_ms) {
    if (const auto found = media_index_.find(media); found != media_index_.end()) {
        rotation_.record(rotation_item(library_[found->second]), played_at_ms);
    }
}

/// Records each item that comes from the library.
void RundownMaker::record(std::span<const RundownItem> items) {
    for (const RundownItem& item : items) {
        if (item.media != 0) {
            record(item.media, item.starts_ms);
        }
        if (!item.secondary()) {
            free_ms_ = std::max(free_ms_, item.ends_ms);
        }
    }
}

/// The clockwheel of the show has priority.
const Clockwheel* RundownMaker::wheel_of(const ShowInstance* show) const {
    ClockwheelId id = 0;
    if (show != nullptr) {
        const auto found =
            std::find_if(plan_.shows.begin(), plan_.shows.end(), [show](const Show& s) { return s.id == show->show; });
        id = found != plan_.shows.end() ? found->clockwheel : 0;
    }
    id = id != 0 ? id : plan_.rules.clockwheel;
    const auto wheel = std::find_if(plan_.clockwheels.begin(), plan_.clockwheels.end(),
                                    [id](const Clockwheel& w) { return w.id == id; });
    return id != 0 && wheel != plan_.clockwheels.end() ? &*wheel : nullptr;
}

/// Refers to the texts of the item.
RotationItem RundownMaker::rotation_item(const MediaItem& item) {
    return {item.id, item.artist, item.title, item.album, item.category};
}

/// Goes through the local hours. A part ends at the full hour, or where a different show is on air.
Result<Rundown> RundownMaker::make(s64 from_ms, s64 to_ms) {
    if (to_ms <= from_ms || to_ms - from_ms > max_rundown_days * day_ms) {
        return fail(ErrorCode::invalid_argument, "A rundown must have from 1 millisecond to 31 days.");
    }
    if (!plan_.rules.rate.valid()) {
        return fail(ErrorCode::invalid_argument, "The frame rate of the channel is not valid.");
    }
    const auto zone = TimeZone::find(plan_.channel.time_zone);
    if (!zone) {
        return zone.error();
    }
    /// Gives the time after the full local hour, in milliseconds.
    const auto into_hour = [&zone](s64 ms) {
        const s64 local_s = zone.value().to_local_s(civil::floor_div(ms, 1000));
        return (local_s - civil::floor_div(local_s, hour_s) * hour_s) * 1000 + ms - civil::floor_div(ms, 1000) * 1000;
    };
    Rundown out;
    out.from_ms = from_ms - into_hour(from_ms);
    const s64 rest = into_hour(to_ms);
    out.to_ms = rest == 0 ? to_ms : to_ms + hour_ms - rest;

    // One hour more, to know if a show starts at the end.
    const auto shows = plan_.instances(out.from_ms, out.to_ms + hour_ms);
    if (!shows) {
        return shows.error();
    }
    std::vector<s64> borders;
    for (const ShowInstance& show : shows.value()) {
        borders.push_back(show.starts_ms);
        borders.push_back(show.ends_ms);
    }
    std::sort(borders.begin(), borders.end());

    Builder builder(*this, out);
    const s64 first_ms = out.from_ms;
    for (s64 at = first_ms; at < out.to_ms;) {
        const ShowInstance* show = on_air(shows.value(), at);
        const s64 into = into_hour(at);
        const s64 full_hour = at + hour_ms - into;
        s64 end = full_hour;
        for (auto b = std::upper_bound(borders.begin(), borders.end(), at); b != borders.end() && *b < full_hour; ++b) {
            if (on_air(shows.value(), *b) != show) {
                end = *b;
                break;
            }
        }
        const ShowInstance* next = on_air(shows.value(), end);
        const s64 free_ms = free_ms_;
        builder.add({show, at, end, into, end == full_hour, next != nullptr && next != show});
        if (at == first_ms && !builder.show_started()) {
            out.from_ms = std::max(first_ms, free_ms);
        }
        at = end;
    }
    std::stable_sort(out.problems.begin(), out.problems.end(),
                     [](const RundownProblem& a, const RundownProblem& b) { return a.from_ms < b.from_ms; });
    return out;
}

}  // namespace dc::broadcast
