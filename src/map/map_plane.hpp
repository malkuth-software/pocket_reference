// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
// The map page's plane geometry and its numbers, without GUI.Forms, so the
// model (world_map, capitals, clusters, fan_geometry, map_camera) is tested
// on its own.
//
// World units run 0 to 1 across the Web Mercator square: x from 180 degrees
// west eastward, y from the top (north) down, as stx_map::project gives.
// Lengths are GUI.Forms logical units; the map page's lengths live here, as
// the reference page's typography lives in reference_page.cpp (the theme
// sets colours, never lengths). Times are in milliseconds, rates per second.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace pocket_reference::map {

namespace tuning {

// -- the view ---------------------------------------------------------------
inline constexpr double start_longitude = 10.0;
inline constexpr double start_latitude = 30.0;
inline constexpr double start_zoom = 1.6;
inline constexpr double max_zoom = 11.0;
// The world is this many units wide at zoom 0.
inline constexpr double world_units_at_zoom_zero = 256.0;
// Zoom levels per 100 units of wheel travel; Ctrl with the wheel (a
// touchpad's pinch on a host that sends it so) zooms at the pinch rate.
inline constexpr double wheel_zoom_per_100 = 0.55;
inline constexpr double pinch_wheel_zoom_per_100 = 2.2;
// One wheel notch reported in lines counts as this many units.
inline constexpr double units_per_wheel_line = 100.0;
// The share of the remaining way an ease covers in one 60 Hz frame.
inline constexpr double zoom_ease = 0.22;
inline constexpr double double_click_zoom = 1.0;
inline constexpr double key_pan_units = 80.0;
inline constexpr double drag_threshold_squared = 16.0;
inline constexpr double frame_ms_60hz = 1000.0 / 60.0;
// The longest step one frame advances (a stalled frame does not jump).
inline constexpr double longest_step_ms = 64.0;

// -- the map ----------------------------------------------------------------
inline constexpr double max_latitude = 85.05112878;
inline constexpr double graticule_step_degrees = 15.0;
inline constexpr double coast_width = 0.8;
inline constexpr double border_width = 0.6;
inline constexpr double graticule_width = 1.0;
// The level of detail shown is the coarsest whose tolerance is at most this
// many units at the current scale.
inline constexpr double simplify_units = 0.8;

// -- the icons ----------------------------------------------------------------
// An icon's footprint is this share of the view's shorter side.
inline constexpr double footprint_ratio = 0.012;
inline constexpr double marker_share = 0.62;
inline constexpr double minimum_marker_radius = 3.5;
inline constexpr double marker_edge_width = 1.25;
inline constexpr double cluster_growth = 0.18;
inline constexpr double cluster_max_share = 1.6;
inline constexpr double cluster_text_pad = 2.0;
inline constexpr double icon_gap = 2.0;
inline constexpr double icon_transition_rate = 14.0;
// A pointer within max(radius, minimum) + slack of an icon's centre picks it.
inline constexpr double pick_minimum = 6.0;
inline constexpr double pick_slack = 2.0;
inline constexpr double hover_scale = 1.25;

// -- the fan ------------------------------------------------------------------
inline constexpr double fan_curvature = 1.0;
inline constexpr double fan_inner_radius = 72.0;
inline constexpr double fan_card_spacing = 34.0;
inline constexpr double fan_window_degrees = 170.0;
inline constexpr double fan_band_gamma = 1.6;
inline constexpr double fan_card_travel = 3.0;
inline constexpr double fan_band_min_half = 36.0;
inline constexpr double fan_island_pad = 48.0;
inline constexpr double fan_follow_rate = 9.0;
inline constexpr double fan_track_gap = 14.0;
inline constexpr double fan_margin = 8.0;
inline constexpr double fan_track_width = 2.0;
inline constexpr double fan_thumb_width = 5.0;

// -- the cards ----------------------------------------------------------------
// A card's width; its height follows its text (fan_out.cpp, card_size), so
// it holds its lines at every text scale.
inline constexpr double card_width = 220.0;
inline constexpr double card_radius = 8.0;
inline constexpr double card_rest_scale = 0.94;
inline constexpr double card_ease = 0.24;
inline constexpr double card_open_from = 0.25;
inline constexpr double card_strip = 5.0;
inline constexpr double card_text_inset = 14.0;
inline constexpr double card_pad_y = 8.0;
inline constexpr double card_title_size = 13.0;
inline constexpr double card_text_size = 11.0;
inline constexpr double cluster_text_size = 11.0;
inline constexpr std::size_t card_detail_lines = 3U;

} // namespace tuning

struct PlanePoint final {
    double x{};
    double y{};
};

struct PlaneRect final {
    double x{};
    double y{};
    double width{};
    double height{};
};

[[nodiscard]] inline double project_x(double longitude) noexcept {
    const double x = (longitude + 180.0) / 360.0;
    return x;
}

[[nodiscard]] inline double project_y(double latitude) noexcept {
    const double clamped = std::clamp(latitude, -tuning::max_latitude, tuning::max_latitude);
    const double radians = clamped * std::numbers::pi / 180.0;
    const double y = 0.5 - std::log(std::tan(std::numbers::pi / 4.0 + radians / 2.0)) / (2.0 * std::numbers::pi);
    return y;
}

[[nodiscard]] inline double unproject_latitude(double y) noexcept {
    const double n = std::numbers::pi - 2.0 * std::numbers::pi * y;
    const double latitude = 180.0 / std::numbers::pi * std::atan(std::sinh(n));
    return latitude;
}

[[nodiscard]] inline double unproject_longitude(double x) noexcept {
    const double wrapped = x - std::floor(x);
    const double longitude = wrapped * 360.0 - 180.0;
    return longitude;
}

// The x difference a - b the shorter way round the world (halves round
// up, as floor(dx + 0.5) does).
[[nodiscard]] inline double wrapped_dx(double a_x, double b_x) noexcept {
    const double dx = a_x - b_x;
    const double wrapped = dx - std::floor(dx + 0.5);
    return wrapped;
}

} // namespace pocket_reference::map
