// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
// MapCamera: where the map view looks. One record holds the view's size,
// the world point at its centre and its scale (view units per world); every
// position the view draws or hit-tests comes from its two mappings, and the
// tiles' drawing transforms (tile_map) are built from the same numbers, so
// a place, its icon and the land under it cannot drift apart as the view
// pans and zooms. No GUI.Forms; map_tests checks the mappings against each
// other.
//
// The world wraps east and west: the centre's x is kept in [0, 1), and a
// view wider than the world shows several copies (copies()). It does not
// wrap north and south: the centre's y is clamped so the view never shows
// past the Mercator square's edges, and the scale is clamped so the world
// is at least as tall as the view.

#include "map/map_plane.hpp"

#include <array>
#include <cstddef>

namespace pocket_reference::map {

// An affine map with no turn: (x, y) goes to (xx * x + dx, yy * y + dy).
struct AxisMap final {
    double xx{1.0};
    double dx{0.0};
    double yy{1.0};
    double dy{0.0};
};

// The world copies a view shows: offsets (whole worlds) to add to world x.
inline constexpr std::size_t maximum_world_copies = 8U;
struct WorldCopies final {
    std::array<int, maximum_world_copies> offsets{};
    std::size_t count{};
};

class MapCamera final {
public:
    MapCamera() noexcept;

    // The view's size in view units; keeps the centre and clamps the scale
    // and the centre to it. A size below 1 is taken as 1.
    void set_size(double width, double height) noexcept;
    [[nodiscard]] double width() const noexcept { return width_; }
    [[nodiscard]] double height() const noexcept { return height_; }

    [[nodiscard]] double centre_x() const noexcept { return centre_x_; }
    [[nodiscard]] double centre_y() const noexcept { return centre_y_; }
    [[nodiscard]] double scale() const noexcept { return scale_; }
    [[nodiscard]] double zoom() const noexcept;
    [[nodiscard]] double minimum_scale() const noexcept;
    [[nodiscard]] double maximum_scale() const noexcept;
    // How far the view has travelled east and south since it was made, in
    // view units at the current scale: the centre's x before wrapping and
    // its y, times the scale. A touch fling reads it to see the view move
    // (TouchDeclaration::pan_position) and stops where it no longer does.
    [[nodiscard]] PlanePoint travel() const noexcept;

    // A world point (x not wrapped: add a copy's offset first) to the view.
    [[nodiscard]] PlanePoint world_to_view(PlanePoint world) const noexcept;
    // A view point to the world, x in the centre's copy (not wrapped).
    [[nodiscard]] PlanePoint view_to_world(PlanePoint view) const noexcept;

    // Looks at `world` (x wrapped, y clamped) at `scale` (clamped).
    void look_at(PlanePoint world, double scale) noexcept;
    // Moves the view so that everything drawn moves by (dx, dy) view units,
    // as far as the clamp allows.
    void pan_by(double dx, double dy) noexcept;
    // Sets the scale (clamped), keeping the world point under `view` where
    // it is, as far as the clamp allows.
    void zoom_about(PlanePoint view, double scale) noexcept;

    // The copies whose square meets the view.
    [[nodiscard]] WorldCopies copies() const noexcept;
    // The drawing map of content laid out in `units` per world from world
    // point `origin`, in copy `offset`: content point p is drawn at
    // world_to_view(origin + p / units + (offset, 0)).
    [[nodiscard]] AxisMap tile_map(PlanePoint origin, double units, int offset) const noexcept;

    // The camera's state, for a test or a capture to compare.
    friend bool operator==(const MapCamera &left, const MapCamera &right) noexcept {
        return left.width_ == right.width_ && left.height_ == right.height_ && left.centre_x_ == right.centre_x_ &&
               left.centre_y_ == right.centre_y_ && left.scale_ == right.scale_;
    }

private:
    void clamp() noexcept;

    double width_{1.0};
    double height_{1.0};
    double centre_x_{0.5};
    double centre_y_{0.5};
    double scale_{tuning::world_units_at_zoom_zero};
    // The centre's x before wrapping (travel()).
    double unwrapped_x_{0.5};
};

} // namespace pocket_reference::map
