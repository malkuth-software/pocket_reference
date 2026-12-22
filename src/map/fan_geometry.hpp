// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
// The fan's dial geometry, without drawing or input, so that its rules are
// tested on their own. FanOut (fan_out.hpp) holds one FanGeometry while
// open and moves its pivot's height as the slot follows the pointer.
//
// The dial: the cards lie along an arc, each along its spoke, the same way
// round (text reading outward), tuning::fan_card_spacing apart along the
// arc. The arc runs through the reading slot, east of the pivot, where the
// card is level: card i sits (i - focus) spacings along the arc from the
// slot. tuning::fan_curvature takes the arc from straight (0) to a full
// radial about the pivot (1).
//
// The band: the reading slot's height follows the pointer through a band
// that starts at the click and runs south; the band's height u in -1..1
// picks the focus s = (N - 1) / 2 * (1 + sign(u) |u|^gamma), so the middle
// is calm and a move near either end turns the dial further. Card k is
// level under the pointer at y_k = centre + half * sign(t) |t|^(1 / gamma),
// t = 2k / (N - 1) - 1. The band's half height is
// fan_card_travel * gamma * (N - 1) / 2 (at least fan_band_min_half).
// The island is the generous hit area round the band and the cards.

#include "map/map_plane.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace pocket_reference::map {

// A card's size before its scale: its width is fixed, its height follows
// its text (FanOut lays it out when its fonts change).
struct CardSize final {
    double width{tuning::card_width};
    double height{64.0};
};

struct FanBand final {
    double centre{};
    double half{};
};

struct FanGeometry final {
    std::size_t count{};
    CardSize card{};
    // The pivot; its y follows the slot's goal while the fan is open.
    PlanePoint pivot{};
    // Pivot to the reading card's centre.
    double slot_radius{};
    PlaneRect island{};
    FanBand band{};
};

// A card's place: its centre, its turn (radians, clockwise on the y-down
// surface), its scale and its opacity.
struct CardPlace final {
    double x{};
    double y{};
    double rotation{};
    double scale{};
    double alpha{};
};

// A point on the arc and the spoke's direction there (radians).
struct ArcPoint final {
    double x{};
    double y{};
    double angle{};
};

// The thumb's middle and half length along the arc.
struct FanThumb final {
    double middle{};
    double half{};
};

// The pivot, the band and the island for `count` cards of `card` size
// opened at `anchor` within `visible`: the fan reads to the anchor's right;
// the pivot moves left only as far as the reading card needs; the band
// starts at the anchor's height and runs south, moved only as far as the
// view needs.
[[nodiscard]] FanGeometry fan_layout(std::size_t count, CardSize card, PlanePoint anchor, PlaneRect visible) noexcept;

// The focus (a fractional card index) for a slot height in the band.
[[nodiscard]] double fan_focus_at(const FanGeometry &geometry, double y) noexcept;
// The pointer height at which card `k` is level under the pointer.
[[nodiscard]] double fan_height_of(const FanGeometry &geometry, double k) noexcept;
// The window along the arc (units each side of the reading slot) cards
// show in.
[[nodiscard]] double fan_window_half(const FanGeometry &geometry) noexcept;
// The point at arc length `s` from the reading slot (south positive),
// `inset` units toward the pivot.
[[nodiscard]] ArcPoint fan_on_arc(const FanGeometry &geometry, double s, double inset) noexcept;
// Card `index`'s place for `focus`.
[[nodiscard]] CardPlace fan_target_of(const FanGeometry &geometry, double focus, std::size_t index) noexcept;
[[nodiscard]] FanThumb fan_thumb(const FanGeometry &geometry, double focus) noexcept;
[[nodiscard]] bool fan_island_contains(const FanGeometry &geometry, PlanePoint point) noexcept;
// Whether `point` is inside the card drawn at `place` (its rectangle,
// turned and scaled).
[[nodiscard]] bool card_contains(const FanGeometry &geometry, const CardPlace &place, PlanePoint point) noexcept;
// Card indices, farthest from the reading slot first (the reading card
// last); ties put the later card under. `order` is refilled.
void fan_draw_order(std::size_t count, double focus, std::vector<std::uint32_t> &order);

} // namespace pocket_reference::map
