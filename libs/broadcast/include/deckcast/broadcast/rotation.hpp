// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The song choice of a station: it picks the next item of a category, or of all the categories with their weights, and
/// it obeys the separation rules.

#include <deckcast/base/types.hpp>

#include <limits>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace dc::broadcast {

using MediaId = s64;  ///< The key of an item in the library of the program. 0 for an item that is not in the library.

/// The weight of one category. A category with weight 4 plays about four times as often as one with 1.
struct CategoryWeight {
    std::string category;  ///< The name of the category.
    u32 weight{1};         ///< The relative weight. 0 never plays the category.

    friend bool operator==(const CategoryWeight&, const CategoryWeight&) = default;
};

/// The minimum times between two plays. 0 turns a rule off. The rules ignore the case of ASCII letters.
struct SeparationRules {
    s64 artist_ms{45LL * 60 * 1000};     ///< The same artist.
    s64 title_ms{3LL * 60 * 60 * 1000};  ///< The same title.
    s64 album_ms{0};                     ///< The same album.
    s64 track_ms{6LL * 60 * 60 * 1000};  ///< The same library item.

    /// Gives the longest rule.
    [[nodiscard]] s64 longest_ms() const noexcept;

    friend bool operator==(const SeparationRules&, const SeparationRules&) = default;
};

/// The parts of an item that the rotation uses. The texts must be valid only during the call.
struct RotationItem {
    MediaId id{0};              ///< The key.
    std::string_view artist;    ///< The artist.
    std::string_view title;     ///< The title.
    std::string_view album;     ///< The album.
    std::string_view category;  ///< The category, for example "Power" or "Recurrent".
};

/// The result of a pick.
struct RotationPick {
    usize index{0};       ///< The index of the item in the library.
    bool relaxed{false};  ///< No item obeyed all the rules, so the rotation ignored the separation rules.
};

/// Picks items from a library. For one thread at a time.
///
/// The same seed, library, rules and plays always give the same picks. The order of the library has no effect, so two
/// programs with the same data make the same choice.
class Rotation {
public:
    /// Makes a rotation with no library.
    explicit Rotation(u64 seed = 0x5eed'a1a1'0000'0001ULL) noexcept : seed_(seed), rng_(seed) {}

    /// Sets the weights of the categories. With no weights, all the categories have weight 1.
    void set_weights(std::vector<CategoryWeight> weights) { weights_ = std::move(weights); }

    /// Gives the weights of the categories.
    [[nodiscard]] const std::vector<CategoryWeight>& weights() const noexcept { return weights_; }

    /// Sets the separation rules.
    void set_rules(const SeparationRules& rules) noexcept { rules_ = rules; }

    /// Gives the separation rules.
    [[nodiscard]] const SeparationRules& rules() const noexcept { return rules_; }

    /// Sets the library, and makes the index for the picks. The plays stay. Call it again after a change of the
    /// library.
    void set_library(std::span<const RotationItem> library);

    /// Starts the random numbers again from a value, so that a pick does not depend on the picks before it.
    void reseed(u64 value) noexcept;

    /// Records a play.
    void record(const RotationItem& item, s64 played_at_ms);

    /// Tells if an item obeys all the separation rules at a time.
    [[nodiscard]] bool allowed(const RotationItem& item, s64 now_ms) const;

    /// Picks a weighted random category that has an allowed item, then the item in it that played least recently.
    /// When no item is allowed, picks the item that played least recently, so that the station does not go silent.
    /// Gives no value when no category has a weight and an item.
    [[nodiscard]] std::optional<RotationPick> pick(s64 now_ms);

    /// Picks from one category, in the same way. Gives no value when the category has no item.
    [[nodiscard]] std::optional<RotationPick> pick_from(std::string_view category, s64 now_ms);

private:
    static constexpr s64 never = std::numeric_limits<s64>::min();  ///< The time of an item that did not play.

    /// The last play of each text or item, by the hash of the text or by the key of the item.
    using LastPlays = std::unordered_map<u64, s64>;

    /// The hashes of an item. A text with no characters has the hash 0, and no rule applies to it.
    struct Keys {
        u64 item{0};
        u64 artist{0};
        u64 title{0};
        u64 album{0};
    };

    /// The items of one category. Items that did not play are in a random order, before all the others.
    struct Category {
        std::string name;
        std::vector<u32> fresh;                ///< The items that did not play when the index was made.
        usize first{0};                        ///< The items of fresh before this one all played.
        std::set<std::pair<s64, u32>> played;  ///< The items that played, the oldest play first.
    };

    /// Gives the hashes of an item.
    [[nodiscard]] static Keys keys_of(const RotationItem& item) noexcept;

    /// Tells if the hashes obey all the rules at a time.
    [[nodiscard]] bool allowed(const Keys& keys, s64 now_ms) const;

    /// Finds the allowed item that played least recently.
    [[nodiscard]] std::optional<u32> find_allowed(Category& category, s64 now_ms) const;

    /// Finds the item that played least recently, without the rules.
    [[nodiscard]] std::optional<u32> find_oldest(Category& category) const;

    /// Moves the start of the fresh items past the items that played.
    void skip_played(Category& category) const;

    /// Finds a category by its name, or gives null.
    [[nodiscard]] Category* find_category(std::string_view name) noexcept;

    /// Gives the weight of a category.
    [[nodiscard]] u32 weight_of(std::string_view category) const noexcept;

    u64 seed_;
    u64 rng_;
    std::vector<CategoryWeight> weights_;
    SeparationRules rules_;
    LastPlays item_plays_;  ///< All the items that played.
    LastPlays artist_plays_;
    LastPlays title_plays_;
    LastPlays album_plays_;
    usize records_{0};

    std::vector<Keys> keys_;                   ///< The hashes of each item of the library.
    std::vector<s64> last_;                    ///< The last play of each item of the library, or never.
    std::vector<u32> category_of_;             ///< The category of each item of the library.
    std::vector<std::pair<u64, u32>> by_key_;  ///< The items of the library in the order of their keys.
    std::vector<Category> categories_;         ///< In the order of their names.
};

/// Makes a random number from a value (one step of SplitMix64). It is the same on all the computers.
[[nodiscard]] constexpr u64 mix_random(u64 value) noexcept {
    u64 z = value + 0x9e3779b97f4a7c15ULL;
    z = (z ^ (z >> 30U)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27U)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31U);
}

}  // namespace dc::broadcast
