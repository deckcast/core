// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/app/view_layout.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <utility>

namespace dc::app {

namespace {

/// The text after the numbers of a hidden panel in the settings.
constexpr std::string_view kHidden = " hidden";

/// Writes a place as "x y width height", with " hidden" at the end for a hidden panel.
std::string place_text(const PanelPlace& place) {
    const PanelRect& r = place.rect;
    std::string text = std::to_string(r.x) + " " + std::to_string(r.y) + " " + std::to_string(r.width) + " " +
                       std::to_string(r.height);
    if (!place.shown) {
        text += kHidden;
    }
    return text;
}

/// Reads the text of place_text into a place. Gives false when the text is damaged.
bool read_place(std::string_view text, PanelPlace& place) {
    place.shown = !text.ends_with(kHidden);
    if (!place.shown) {
        text.remove_suffix(kHidden.size());
    }
    std::array<int, 4> values{};
    const char* at = text.data();
    const char* const end = at + text.size();
    for (int& value : values) {
        while (at != end && *at == ' ') {
            ++at;
        }
        const auto [next, error] = std::from_chars(at, end, value);
        if (error != std::errc{}) {
            return false;
        }
        at = next;
    }
    place.rect = {values[0], values[1], values[2], values[3]};
    return at == end && place.rect.valid();
}

}  // namespace

/// Checks each limit without an overflow.
bool PanelRect::valid() const noexcept {
    const auto fits = [](int from, int size) {
        return from >= 0 && size >= kMinPanelUnits && size <= kLayoutUnits && from <= kLayoutUnits - size;
    };
    return fits(x, width) && fits(y, height);
}

/// Hides the panels that cannot be on the screen.
ViewLayout::ViewLayout(std::string id, std::vector<PanelPlace> places) : id_(std::move(id)) {
    places_.reserve(places.size());
    for (PanelPlace& place : places) {
        place.shown = place.shown && place.rect.valid() && is_free(place.rect, nullptr);
        places_.push_back(std::move(place));
    }
}

/// A view has few panels, so a search from the start is fast.
const PanelPlace* ViewLayout::find(std::string_view panel) const noexcept {
    const auto it = std::ranges::find(places_, panel, &PanelPlace::panel);
    return it == places_.end() ? nullptr : &*it;
}

/// Uses find.
PanelPlace* ViewLayout::edit(std::string_view panel) noexcept {
    return const_cast<PanelPlace*>(std::as_const(*this).find(panel));
}

/// A panel that the view does not have is not on the screen.
bool ViewLayout::shows(std::string_view panel) const noexcept {
    const PanelPlace* place = find(panel);
    return place != nullptr && place->shown;
}

/// Looks only at the panels on the screen.
const PanelPlace* ViewLayout::at(int x, int y) const noexcept {
    const auto it =
        std::ranges::find_if(places_, [&](const PanelPlace& p) { return p.shown && p.rect.contains(x, y); });
    return it == places_.end() ? nullptr : &*it;
}

/// Looks only at the panels on the screen.
bool ViewLayout::is_free(const PanelRect& rect, const PanelPlace* except) const noexcept {
    return std::ranges::none_of(places_,
                                [&](const PanelPlace& p) { return &p != except && p.shown && p.rect.overlaps(rect); });
}

/// Changes the places of two panels, or cuts the wanted place until it fits in the free space.
bool ViewLayout::drop(std::string_view panel, int x, int y, int px, int py) {
    PanelPlace* moved = edit(panel);
    if (moved == nullptr || !moved->shown) {
        return false;
    }
    px = std::clamp(px, 0, kLayoutUnits - 1);
    py = std::clamp(py, 0, kLayoutUnits - 1);
    const PanelPlace* const under = at(px, py);
    if (under != nullptr && under != moved) {
        std::swap(moved->rect, edit(under->panel)->rect);
        return true;
    }
    PanelRect target = moved->rect;
    target.x = std::clamp(x, 0, kLayoutUnits - target.width);
    target.y = std::clamp(y, 0, kLayoutUnits - target.height);
    if (under == moved && !is_free(target, moved)) {
        // A small move against a different panel must not make this panel smaller. Slide along the other panel.
        PanelRect across = target;
        across.y = moved->rect.y;
        PanelRect down = target;
        down.x = moved->rect.x;
        target = is_free(across, moved) ? across : is_free(down, moved) ? down : moved->rect;
    }
    for (const PanelPlace& p : places_) {
        if (&p == moved || !p.shown || !p.rect.overlaps(target)) {
            continue;
        }
        // Cut on the side that keeps the most space. The pointer must stay in the rectangle.
        PanelRect best{0, 0, 0, 0};
        for (const auto& [axis, pointer] : {std::pair{LayoutAxis::x, px}, std::pair{LayoutAxis::y, py}}) {
            PanelRect cut = target;
            if (pointer < p.rect.start(axis)) {
                cut.set(axis, target.start(axis), p.rect.start(axis));
            } else if (pointer >= p.rect.end(axis)) {
                cut.set(axis, p.rect.end(axis), target.end(axis));
            } else {
                continue;
            }
            if (cut.width * cut.height > best.width * best.height) {
                best = cut;
            }
        }
        target = best;
    }
    if (!target.valid() || target == moved->rect) {
        return false;
    }
    moved->rect = target;
    return true;
}

/// Finds the panels on the two sides of the edge, limits the distance, then moves the edges.
bool ViewLayout::move_edge(std::string_view panel, LayoutAxis axis, bool end, int delta) {
    PanelPlace* const first = edit(panel);
    if (first == nullptr || !first->shown || delta == 0) {
        return false;
    }
    const LayoutAxis cross = axis == LayoutAxis::x ? LayoutAxis::y : LayoutAxis::x;
    const int line = end ? first->rect.end(axis) : first->rect.start(axis);

    std::vector<PanelPlace*> before;  // The panels that end at the line.
    std::vector<PanelPlace*> after;   // The panels that start at the line.
    (end ? before : after).push_back(first);
    // Panels on opposite sides that meet share the edge. Add panels until no side grows.
    const auto grow = [&](std::vector<PanelPlace*>& side, const std::vector<PanelPlace*>& opposite, bool ends) {
        bool added = false;
        for (PanelPlace& p : places_) {
            if (!p.shown || (ends ? p.rect.end(axis) : p.rect.start(axis)) != line ||
                std::ranges::find(side, &p) != side.end()) {
                continue;
            }
            if (std::ranges::any_of(opposite, [&](const PanelPlace* o) { return o->rect.meets(p.rect, cross); })) {
                side.push_back(&p);
                added = true;
            }
        }
        return added;
    };
    while (grow(before, after, true) || grow(after, before, false)) {
    }

    int low = -line;
    int high = kLayoutUnits - line;
    for (const PanelPlace* p : before) {
        low = std::max(low, kMinPanelUnits - p->rect.length(axis));
        for (const PanelPlace& q : places_) {
            if (q.shown && q.rect.start(axis) >= line && q.rect.meets(p->rect, cross) &&
                std::ranges::find(after, &q) == after.end()) {
                high = std::min(high, q.rect.start(axis) - line);
            }
        }
    }
    for (const PanelPlace* p : after) {
        high = std::min(high, p->rect.length(axis) - kMinPanelUnits);
        for (const PanelPlace& q : places_) {
            if (q.shown && q.rect.end(axis) <= line && q.rect.meets(p->rect, cross) &&
                std::ranges::find(before, &q) == before.end()) {
                low = std::max(low, q.rect.end(axis) - line);
            }
        }
    }
    delta = std::clamp(delta, std::min(low, 0), std::max(high, 0));
    if (delta == 0) {
        return false;
    }
    for (PanelPlace* p : before) {
        p->rect.set(axis, p->rect.start(axis), line + delta);
    }
    for (PanelPlace* p : after) {
        p->rect.set(axis, line + delta, p->rect.end(axis));
    }
    return true;
}

/// The place is the full view, so show finds a free place for it.
void ViewLayout::add_hidden(std::string panel) {
    if (find(panel) == nullptr) {
        places_.push_back({.panel = std::move(panel), .rect = {}, .shown = false});
    }
}

/// Changes only the id.
ViewLayout ViewLayout::with_id(std::string id) const {
    ViewLayout out = *this;
    out.id_ = std::move(id);
    return out;
}

/// Keeps the place for the next show.
bool ViewLayout::hide(std::string_view panel) {
    PanelPlace* place = edit(panel);
    if (place == nullptr || !place->shown) {
        return false;
    }
    place->shown = false;
    return true;
}

/// Tries the last place, then the free space, then the largest panel.
bool ViewLayout::show(std::string_view panel) {
    PanelPlace* place = edit(panel);
    if (place == nullptr || place->shown) {
        return false;
    }
    if (!place->rect.valid() || !is_free(place->rect, nullptr)) {
        if (const auto space = largest_free()) {
            place->rect = *space;
        } else {
            PanelPlace* largest = nullptr;
            for (PanelPlace& p : places_) {
                if (p.shown &&
                    (largest == nullptr || p.rect.width * p.rect.height > largest->rect.width * largest->rect.height)) {
                    largest = &p;
                }
            }
            if (largest == nullptr) {
                return false;
            }
            const LayoutAxis axis = largest->rect.width >= largest->rect.height ? LayoutAxis::x : LayoutAxis::y;
            const int middle = largest->rect.start(axis) + largest->rect.length(axis) / 2;
            PanelRect half = largest->rect;
            half.set(axis, middle, largest->rect.end(axis));
            PanelRect rest = largest->rect;
            rest.set(axis, rest.start(axis), middle);
            if (!half.valid() || !rest.valid()) {
                return false;
            }
            largest->rect = rest;
            place->rect = half;
        }
    }
    place->shown = true;
    return true;
}

/// Each side of the largest free rectangle is on a panel or on the border of the view. For each pair of left and right
/// sides, a walk down the panels between them finds the highest gap.
std::optional<PanelRect> ViewLayout::largest_free() const {
    std::vector<int> sides{0, kLayoutUnits};
    std::vector<PanelRect> shown;
    for (const PanelPlace& p : places_) {
        if (p.shown) {
            shown.push_back(p.rect);
            sides.push_back(p.rect.x);
            sides.push_back(p.rect.end(LayoutAxis::x));
        }
    }
    std::ranges::sort(sides);
    sides.erase(std::ranges::unique(sides).begin(), sides.end());
    std::ranges::sort(shown, {}, &PanelRect::y);

    PanelRect best{0, 0, 0, 0};
    for (usize i = 0; i < sides.size(); ++i) {
        for (usize k = i + 1; k < sides.size(); ++k) {
            const PanelRect column{sides[i], 0, sides[k] - sides[i], kLayoutUnits};
            int top = 0;
            const auto use_gap = [&](int bottom) {
                const PanelRect gap{column.x, top, column.width, bottom - top};
                if (gap.valid() && gap.width * gap.height > best.width * best.height) {
                    best = gap;
                }
            };
            for (const PanelRect& r : shown) {
                if (r.overlaps(column)) {
                    use_gap(r.y);
                    top = std::max(top, r.end(LayoutAxis::y));
                }
            }
            use_gap(kLayoutUnits);
        }
    }
    return best.valid() ? std::optional(best) : std::nullopt;
}

/// Writes one text for each panel.
void ViewLayout::save(Settings& to) const {
    for (const PanelPlace& p : places_) {
        to.set("views." + id_ + "." + p.panel, place_text(p));
    }
}

/// Reads into a copy, so that a damaged file changes nothing.
bool ViewLayout::load(const Settings& from) {
    const std::string key = "views." + id_;
    if (!from.contains(key)) {
        return false;
    }
    std::vector<PanelPlace> loaded = places_;
    std::vector<std::string> added;
    for (PanelPlace& p : loaded) {
        const std::string text = from.get_string(key + "." + p.panel, {});
        if (text.empty()) {
            if (p.shown) {
                added.push_back(p.panel);
            }
            p.shown = false;
        } else if (!read_place(text, p)) {
            return false;
        }
    }
    ViewLayout next(id_, loaded);
    if (next.places_ != loaded) {
        return false;  // The constructor found panels that overlap.
    }
    for (const std::string& panel : added) {
        (void)next.show(panel);
    }
    *this = std::move(next);
    return true;
}

}  // namespace dc::app
