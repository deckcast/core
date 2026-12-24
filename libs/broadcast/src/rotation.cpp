// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/rotation.hpp>

#include <deckcast/base/text.hpp>

#include <algorithm>
#include <map>
#include <tuple>

namespace dc::broadcast {

namespace {

/// The number of plays between two removals of the old plays.
constexpr usize plays_between_removals = 256;

/// Hashes text with the case of ASCII letters ignored (FNV-1a). Text with no characters gives 0. Two different texts
/// with the same hash are possible but very rare, and then only one song waits longer than it must.
u64 fold_hash(std::string_view text) noexcept {
    if (text.empty()) {
        return 0;
    }
    u64 h = 0xcbf29ce484222325ULL;
    for (const char c : text) {
        h = (h ^ static_cast<unsigned char>(text::ascii_lower(c))) * 0x100000001b3ULL;
    }
    return h | 1U;
}

/// Keeps the latest play of a key. The key 0 is no key.
void keep_latest(std::unordered_map<u64, s64>& plays, u64 key, s64 at_ms) {
    if (key != 0) {
        const auto [entry, added] = plays.try_emplace(key, at_ms);
        if (!added) {
            entry->second = std::max(entry->second, at_ms);
        }
    }
}

/// Tells if the last play of a key is too near.
bool too_near(const std::unordered_map<u64, s64>& plays, u64 key, s64 rule_ms, s64 now_ms) {
    if (rule_ms <= 0 || key == 0) {
        return false;
    }
    const auto play = plays.find(key);
    return play != plays.end() && now_ms - play->second < rule_ms;
}

}  // namespace

/// Compares the four rules.
s64 SeparationRules::longest_ms() const noexcept {
    return std::max({artist_ms, title_ms, album_ms, track_ms});
}

/// An item without a key gets a key from its texts. The highest bit keeps it apart from the keys of the library.
Rotation::Keys Rotation::keys_of(const RotationItem& item) noexcept {
    Keys keys{static_cast<u64>(item.id), fold_hash(item.artist), fold_hash(item.title), fold_hash(item.album)};
    if (item.id == 0) {
        keys.item = mix_random(keys.artist ^ mix_random(keys.title)) | (u64{1} << 63U);
    }
    return keys;
}

/// Sorts the fresh items by a random number that comes from the seed and the item, not from the order of the library.
void Rotation::set_library(std::span<const RotationItem> library) {
    const auto count = static_cast<u32>(library.size());
    keys_.resize(count);
    last_.assign(count, never);
    category_of_.resize(count);
    by_key_.resize(count);
    categories_.clear();

    std::map<std::string_view, u32> names;
    for (const RotationItem& item : library) {
        names.try_emplace(item.category, 0U);
    }
    for (auto& [name, number] : names) {
        number = static_cast<u32>(categories_.size());
        categories_.push_back(Category{std::string(name), {}, 0, {}});
    }

    struct Fresh {
        u32 category;
        u64 random;
        u64 key;
        u32 index;
    };
    std::vector<Fresh> fresh;
    fresh.reserve(count);
    for (u32 i = 0; i < count; ++i) {
        keys_[i] = keys_of(library[i]);
        const u64 key = keys_[i].item;
        by_key_[i] = {key, i};
        category_of_[i] = names.find(library[i].category)->second;
        if (const auto play = item_plays_.find(key); play != item_plays_.end()) {
            last_[i] = play->second;
            categories_[category_of_[i]].played.emplace(play->second, i);
        } else {
            fresh.push_back({category_of_[i], mix_random(seed_ ^ key), key, i});
        }
    }
    std::sort(by_key_.begin(), by_key_.end());
    std::sort(fresh.begin(), fresh.end(), [](const Fresh& a, const Fresh& b) {
        return std::tie(a.category, a.random, a.key, a.index) < std::tie(b.category, b.random, b.key, b.index);
    });
    for (const Fresh& f : fresh) {
        categories_[f.category].fresh.push_back(f.index);
    }
}

/// Mixes the seed into the value.
void Rotation::reseed(u64 value) noexcept {
    rng_ = mix_random(seed_ ^ value);
}

/// Moves the item to its new place in its category. Sometimes it removes the texts that no rule can use any more.
void Rotation::record(const RotationItem& item, s64 played_at_ms) {
    const Keys keys = keys_of(item);
    keep_latest(item_plays_, keys.item, played_at_ms);
    keep_latest(artist_plays_, keys.artist, played_at_ms);
    keep_latest(title_plays_, keys.title, played_at_ms);
    keep_latest(album_plays_, keys.album, played_at_ms);

    const s64 last = item_plays_.find(keys.item)->second;
    for (auto at = std::lower_bound(by_key_.begin(), by_key_.end(), std::pair{keys.item, u32{0}});
         at != by_key_.end() && at->first == keys.item; ++at) {
        const u32 i = at->second;
        auto& played = categories_[category_of_[i]].played;
        if (last_[i] != never) {
            played.erase({last_[i], i});
        }
        last_[i] = last;
        played.emplace(last, i);
    }

    if (++records_ % plays_between_removals == 0) {
        const auto old = [&](const auto& play) { return played_at_ms - play.second > rules_.longest_ms(); };
        std::erase_if(artist_plays_, old);
        std::erase_if(title_plays_, old);
        std::erase_if(album_plays_, old);
    }
}

/// Finds the hashes first.
bool Rotation::allowed(const RotationItem& item, s64 now_ms) const {
    return allowed(keys_of(item), now_ms);
}

/// Checks the item, then its three texts.
bool Rotation::allowed(const Keys& keys, s64 now_ms) const {
    return !too_near(item_plays_, keys.item, rules_.track_ms, now_ms) &&
           !too_near(artist_plays_, keys.artist, rules_.artist_ms, now_ms) &&
           !too_near(title_plays_, keys.title, rules_.title_ms, now_ms) &&
           !too_near(album_plays_, keys.album, rules_.album_ms, now_ms);
}

/// An item that played stays in the list, because a removal from the middle is slow.
void Rotation::skip_played(Category& category) const {
    while (category.first < category.fresh.size() && last_[category.fresh[category.first]] != never) {
        ++category.first;
    }
}

/// Looks at the fresh items, then at the played items from the oldest play. The loop usually stops after a few items.
std::optional<u32> Rotation::find_allowed(Category& category, s64 now_ms) const {
    skip_played(category);
    for (usize i = category.first; i < category.fresh.size(); ++i) {
        const u32 item = category.fresh[i];
        if (last_[item] == never && allowed(keys_[item], now_ms)) {
            return item;
        }
    }
    for (const auto& [at_ms, item] : category.played) {
        if (rules_.track_ms > 0 && now_ms - at_ms < rules_.track_ms) {
            break;  // All the items after this one played later.
        }
        if (allowed(keys_[item], now_ms)) {
            return item;
        }
    }
    return std::nullopt;
}

/// The first fresh item, or the oldest play.
std::optional<u32> Rotation::find_oldest(Category& category) const {
    skip_played(category);
    if (category.first < category.fresh.size()) {
        return category.fresh[category.first];
    }
    if (!category.played.empty()) {
        return category.played.begin()->second;
    }
    return std::nullopt;
}

/// Searches the sorted names.
Rotation::Category* Rotation::find_category(std::string_view name) noexcept {
    const auto at = std::lower_bound(categories_.begin(), categories_.end(), name,
                                     [](const Category& c, std::string_view n) { return c.name < n; });
    return at != categories_.end() && at->name == name ? &*at : nullptr;
}

/// A category that is not in the list has weight 1 when the list is empty, else 0.
u32 Rotation::weight_of(std::string_view category) const noexcept {
    if (weights_.empty()) {
        return 1;
    }
    const auto at = std::find_if(weights_.begin(), weights_.end(),
                                 [category](const CategoryWeight& w) { return w.category == category; });
    return at != weights_.end() ? at->weight : 0;
}

/// Draws a category, and draws again without it when it has no allowed item. This gives the same shares as a check of
/// all the categories before the draw, but it usually looks at one category only.
std::optional<RotationPick> Rotation::pick(s64 now_ms) {
    std::vector<std::pair<Category*, u64>> choices;
    u64 total = 0;
    for (Category& category : categories_) {
        if (const u32 weight = weight_of(category.name); weight > 0) {
            choices.emplace_back(&category, weight);
            total += weight;
        }
    }
    const auto all = choices;
    while (total > 0) {
        rng_ += 0x9e3779b97f4a7c15ULL;
        u64 r = mix_random(rng_) % total;
        auto at = choices.begin();
        for (; r >= at->second; ++at) {
            r -= at->second;
        }
        if (const auto item = find_allowed(*at->first, now_ms)) {
            return RotationPick{*item, false};
        }
        total -= at->second;
        choices.erase(at);
    }

    std::optional<u32> oldest;
    for (const auto& [category, weight] : all) {
        const auto item = find_oldest(*category);
        if (item && (!oldest || last_[*item] < last_[*oldest])) {
            oldest = item;
        }
    }
    return oldest ? std::optional(RotationPick{*oldest, true}) : std::nullopt;
}

/// Uses the rules, then the oldest play.
std::optional<RotationPick> Rotation::pick_from(std::string_view category, s64 now_ms) {
    Category* found = find_category(category);
    if (found == nullptr) {
        return std::nullopt;
    }
    if (const auto item = find_allowed(*found, now_ms)) {
        return RotationPick{*item, false};
    }
    const auto item = find_oldest(*found);
    return item ? std::optional(RotationPick{*item, true}) : std::nullopt;
}

}  // namespace dc::broadcast
