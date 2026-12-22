// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "map/fan_geometry.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace pocket_reference::map {
namespace {

double sign_of(double value) noexcept {
    if (value > 0.0)
        return 1.0;
    if (value < 0.0)
        return -1.0;
    return 0.0;
}

double band_gamma() noexcept {
    const double gamma = std::max(1.0, tuning::fan_band_gamma);
    return gamma;
}

// Farther from the focus first; at equal distance the later card first.
struct FartherFirst final {
    double focus{};
    [[nodiscard]] bool operator()(std::uint32_t left, std::uint32_t right) const noexcept {
        const double distance_left = std::fabs(static_cast<double>(left) - focus);
        const double distance_right = std::fabs(static_cast<double>(right) - focus);
        if (distance_left != distance_right)
            return distance_left > distance_right;
        return left > right;
    }
};

} // namespace

FanGeometry fan_layout(std::size_t count, CardSize card, PlanePoint anchor, PlaneRect visible) noexcept {
    const double margin = tuning::fan_margin;
    const double width = card.width;
    const double card_half = card.height / 2.0;
    FanGeometry geometry{};
    geometry.count = count;
    geometry.card = card;
    geometry.slot_radius = tuning::fan_inner_radius + width / 2.0;
    double x = anchor.x;
    const double reach_right = geometry.slot_radius + width / 2.0 + margin;
    if (x + reach_right > visible.x + visible.width)
        x = visible.x + visible.width - reach_right;
    if (x < visible.x + margin)
        x = visible.x + margin;
    const double gamma = band_gamma();
    double half = 0.0;
    if (count > 1U)
        half = std::max(tuning::fan_band_min_half, tuning::fan_card_travel * gamma * static_cast<double>(count - 1U) / 2.0);
    const double room = visible.height - 2.0 * (card_half + margin);
    double centre = anchor.y + half;
    if (2.0 * half > room) {
        half = std::max(0.0, room / 2.0);
        centre = visible.y + visible.height / 2.0;
    } else {
        if (centre + half + card_half + margin > visible.y + visible.height)
            centre = visible.y + visible.height - margin - card_half - half;
        if (centre - half - card_half - margin < visible.y)
            centre = visible.y + margin + card_half + half;
    }
    geometry.band = FanBand{centre, half};
    geometry.pivot = PlanePoint{x, centre - half};
    const double island_left = x + tuning::fan_inner_radius - tuning::fan_island_pad;
    const double island_top = std::max(visible.y, centre - half - card_half - tuning::fan_island_pad);
    const double island_bottom = std::min(visible.y + visible.height, centre + half + card_half + tuning::fan_island_pad);
    geometry.island.x = island_left;
    geometry.island.y = island_top;
    geometry.island.width =
        std::max(0.0, std::min(width + 2.0 * tuning::fan_island_pad, visible.x + visible.width - island_left));
    geometry.island.height = std::max(0.0, island_bottom - island_top);
    return geometry;
}

double fan_focus_at(const FanGeometry &geometry, double y) noexcept {
    if (geometry.count < 2U || geometry.band.half <= 0.0)
        return 0.0;
    const double u = std::clamp((y - geometry.band.centre) / geometry.band.half, -1.0, 1.0);
    const double curved = sign_of(u) * std::pow(std::fabs(u), band_gamma());
    const double focus = static_cast<double>(geometry.count - 1U) / 2.0 * (1.0 + curved);
    return focus;
}

double fan_height_of(const FanGeometry &geometry, double k) noexcept {
    if (geometry.count < 2U)
        return geometry.band.centre;
    const double t = 2.0 * k / static_cast<double>(geometry.count - 1U) - 1.0;
    const double u = sign_of(t) * std::pow(std::fabs(t), 1.0 / band_gamma());
    const double y = geometry.band.centre + geometry.band.half * u;
    return y;
}

double fan_window_half(const FanGeometry &geometry) noexcept {
    const double half = std::max(30.0, tuning::fan_window_degrees) * std::numbers::pi / 360.0 * geometry.slot_radius;
    return half;
}

ArcPoint fan_on_arc(const FanGeometry &geometry, double s, double inset) noexcept {
    const double curvature = std::clamp(tuning::fan_curvature, 0.0, 1.0);
    const double slot_x = geometry.pivot.x + geometry.slot_radius;
    const double slot_y = geometry.pivot.y;
    if (curvature < 1e-3)
        return ArcPoint{slot_x - inset, slot_y + s, 0.0};
    const double bent = geometry.slot_radius / curvature;
    const double middle_x = slot_x - bent;
    const double angle = s / bent;
    const double distance = bent - inset;
    const ArcPoint point{middle_x + std::cos(angle) * distance, slot_y + std::sin(angle) * distance, angle};
    return point;
}

CardPlace fan_target_of(const FanGeometry &geometry, double focus, std::size_t index) noexcept {
    const double offset = static_cast<double>(index) - focus;
    const double s = offset * tuning::fan_card_spacing;
    const ArcPoint point = fan_on_arc(geometry, s, 0.0);
    const double half = fan_window_half(geometry);
    const double fade = std::clamp((half - std::fabs(s)) / tuning::fan_card_spacing, 0.0, 1.0);
    const double near = std::max(0.0, 1.0 - std::fabs(offset));
    CardPlace place{};
    place.x = point.x;
    place.y = point.y;
    place.rotation = point.angle;
    place.scale = tuning::card_rest_scale + (1.0 - tuning::card_rest_scale) * near;
    place.alpha = fade;
    return place;
}

FanThumb fan_thumb(const FanGeometry &geometry, double focus) noexcept {
    const double half = fan_window_half(geometry);
    const std::size_t count = geometry.count;
    const std::size_t steps = count > 1U ? count - 1U : 1U;
    const double span = static_cast<double>(steps) * tuning::fan_card_spacing;
    const double thumb_half = half * (2.0 * half) / (2.0 * half + span);
    const double share = count > 1U ? focus / static_cast<double>(count - 1U) : 0.0;
    const double middle = -half + thumb_half + share * (2.0 * half - 2.0 * thumb_half);
    const FanThumb thumb{middle, thumb_half};
    return thumb;
}

bool fan_island_contains(const FanGeometry &geometry, PlanePoint point) noexcept {
    const PlaneRect &island = geometry.island;
    const bool inside = point.x >= island.x && point.x <= island.x + island.width && point.y >= island.y &&
                        point.y <= island.y + island.height;
    return inside;
}

bool card_contains(const FanGeometry &geometry, const CardPlace &place, PlanePoint point) noexcept {
    if (place.scale <= 0.0)
        return false;
    const double dx = point.x - place.x;
    const double dy = point.y - place.y;
    const double cosine = std::cos(-place.rotation);
    const double sine = std::sin(-place.rotation);
    const double local_x = (dx * cosine - dy * sine) / place.scale;
    const double local_y = (dx * sine + dy * cosine) / place.scale;
    const bool inside =
        std::fabs(local_x) <= geometry.card.width / 2.0 && std::fabs(local_y) <= geometry.card.height / 2.0;
    return inside;
}

void fan_draw_order(std::size_t count, double focus, std::vector<std::uint32_t> &order) {
    order.resize(count);
    for (std::size_t index = 0U; index < count; ++index)
        order[index] = static_cast<std::uint32_t>(index);
    const FartherFirst farther_first{focus};
    std::sort(order.begin(), order.end(), farther_first);
}

} // namespace pocket_reference::map
