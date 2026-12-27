// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The usual layouts of a video and the lyrics on one screen. They are made of zones, so a screen needs no code for
/// them.

#include <deckcast/base/types.hpp>
#include <deckcast/client/screen_message.hpp>

#include <optional>
#include <string_view>

namespace dc::client {

/// How the video and the lyrics share the screen while somebody sings.
enum class KaraokeLayout : u8 {
    lyrics_window,  ///< The video fills the screen, and the lyrics are in a small window.
    video_window,   ///< The lyrics fill the screen, and the video is in a small window.
    lyrics_band,    ///< The video fills the screen, and the lyrics are in a band at the bottom.
    side_by_side,   ///< The video is at the left and the lyrics are at the right.
};

/// The smallest width of the small window, as a part of the screen width.
inline constexpr f64 min_window_width = 0.25;
/// The largest width of the small window, as a part of the screen width.
inline constexpr f64 max_window_width = 0.50;

/// The settings of a layout. Values outside their limits get the nearest limit.
struct KaraokeSettings {
    KaraokeLayout layout{KaraokeLayout::lyrics_window};  ///< How the video and the lyrics share the screen.
    ZoneAnchor corner{ZoneAnchor::bottom_right};         ///< The corner of the small window.
    f64 window_width{0.35};  ///< The width of the small window, from min_window_width to max_window_width.
    f64 margin{0.03};        ///< The space at the edges that a TV can hide, as a part of the screen height.

    /// Compares all members.
    [[nodiscard]] bool operator==(const KaraokeSettings&) const = default;
};

/// The places of the two zones.
struct KaraokePlaces {
    ZonePlace video;           ///< The video.
    ZonePlace lyrics;          ///< The lyrics, the CD+G graphics or the karaoke video.
    bool lyrics_on_top{true};  ///< The lyrics cover the video, or the video covers the lyrics.
};

/// Calculates the places. While one of the two has no picture, the other one fills the screen.
[[nodiscard]] KaraokePlaces karaoke_places(const KaraokeSettings& settings);

/// Makes the zones for the two contents, from the bottom to the top. A content with no value makes no zone.
[[nodiscard]] std::vector<ScreenZone> karaoke_zones(const KaraokeSettings& settings, std::optional<ZoneContent> video,
                                                    std::optional<ZoneContent> lyrics);

/// Gives the name of a layout for options and settings files, for example "lyrics-window".
[[nodiscard]] std::string_view to_string(KaraokeLayout layout) noexcept;
/// Gives the name of an anchor for options and settings files, for example "top-left".
[[nodiscard]] std::string_view to_string(ZoneAnchor anchor) noexcept;
/// Finds a layout by its name.
[[nodiscard]] std::optional<KaraokeLayout> karaoke_layout_from(std::string_view name) noexcept;
/// Finds an anchor by its name.
[[nodiscard]] std::optional<ZoneAnchor> zone_anchor_from(std::string_view name) noexcept;

}  // namespace dc::client
