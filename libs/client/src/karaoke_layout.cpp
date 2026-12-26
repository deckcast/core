// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/client/karaoke_layout.hpp>

#include <algorithm>
#include <array>
#include <utility>

namespace dc::client {

namespace {

/// The shape of a small window for a picture that can have any shape: the two lines of lyrics and the dots fit well.
constexpr f64 text_window_shape = 2.4;
/// The highest small window. A tall picture, for example a phone video, must also fit.
constexpr f64 window_height = 0.5;
/// The height of the band.
constexpr f64 band_height = 0.24;
/// The width of the video next to the lyrics.
constexpr f64 side_video_width = 0.6;

/// The names of the layouts, in the order of KaraokeLayout.
constexpr std::array<std::string_view, 4> layout_names{"lyrics-window", "video-window", "lyrics-band", "side-by-side"};
/// The names of the anchors, in the order of ZoneAnchor.
constexpr std::array<std::string_view, 5> anchor_names{"center", "top-left", "top-right", "bottom-left",
                                                       "bottom-right"};

/// Finds a name in a table and gives its enum value.
template <class Enum, usize N>
std::optional<Enum> find_name(const std::array<std::string_view, N>& names, std::string_view name) noexcept {
    const auto it = std::ranges::find(names, name);
    return it == names.end() ? std::nullopt : std::optional(static_cast<Enum>(it - names.begin()));
}

/// Makes the place of the small window: an area at its corner.
ZonePlace window_place(const KaraokeSettings& s) {
    const f64 width = std::clamp(s.window_width, min_window_width, max_window_width);
    const bool left = s.corner == ZoneAnchor::top_left || s.corner == ZoneAnchor::bottom_left;
    const bool top = s.corner == ZoneAnchor::top_left || s.corner == ZoneAnchor::top_right;
    ZonePlace place;
    place.area = {left ? 0.0 : 1.0 - width, top ? 0.0 : 1.0 - window_height, width, window_height};
    place.anchor = s.corner == ZoneAnchor::center ? ZoneAnchor::bottom_right : s.corner;
    place.margin = std::clamp(s.margin, 0.0, 0.1);
    place.shape = text_window_shape;
    place.grow = true;
    return place;
}

/// Makes a place that fills an area.
ZonePlace area_place(const ZoneArea& area) {
    ZonePlace place;
    place.area = area;
    place.grow = true;
    return place;
}

}  // namespace

/// Calculates the places of each layout.
KaraokePlaces karaoke_places(const KaraokeSettings& settings) {
    const ZonePlace full = area_place({});
    switch (settings.layout) {
        case KaraokeLayout::video_window: return {window_place(settings), full, false};
        case KaraokeLayout::lyrics_band: return {full, area_place({0.0, 1.0 - band_height, 1.0, band_height}), true};
        case KaraokeLayout::side_by_side:
            return {area_place({0.0, 0.0, side_video_width, 1.0}),
                    area_place({side_video_width, 0.0, 1.0 - side_video_width, 1.0}), true};
        case KaraokeLayout::lyrics_window: break;
    }
    return {full, window_place(settings), true};
}

/// Puts the zones in their order.
std::vector<ScreenZone> karaoke_zones(const KaraokeSettings& settings, std::optional<ZoneContent> video,
                                      std::optional<ZoneContent> lyrics) {
    const KaraokePlaces places = karaoke_places(settings);
    std::vector<ScreenZone> zones;
    if (video) {
        zones.push_back({places.video, std::move(*video)});
    }
    if (lyrics) {
        zones.push_back({places.lyrics, std::move(*lyrics)});
    }
    if (!places.lyrics_on_top) {
        std::ranges::reverse(zones);
    }
    return zones;
}

/// Reads the name from the table.
std::string_view to_string(KaraokeLayout layout) noexcept {
    return layout_names[static_cast<usize>(layout)];
}

/// Reads the name from the table.
std::string_view to_string(ZoneAnchor anchor) noexcept {
    return anchor_names[static_cast<usize>(anchor)];
}

/// Finds the name in the table.
std::optional<KaraokeLayout> karaoke_layout_from(std::string_view name) noexcept {
    return find_name<KaraokeLayout>(layout_names, name);
}

/// Finds the name in the table.
std::optional<ZoneAnchor> zone_anchor_from(std::string_view name) noexcept {
    return find_name<ZoneAnchor>(anchor_names, name);
}

}  // namespace dc::client
