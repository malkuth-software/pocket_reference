// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "map/map_camera.hpp"

#include <algorithm>
#include <cmath>

namespace pocket_reference::map {

MapCamera::MapCamera() noexcept {
    const PlanePoint start{project_x(tuning::start_longitude), project_y(tuning::start_latitude)};
    look_at(start, tuning::world_units_at_zoom_zero * std::exp2(tuning::start_zoom));
}

double MapCamera::zoom() const noexcept {
    const double level = std::log2(scale_ / tuning::world_units_at_zoom_zero);
    return level;
}

double MapCamera::minimum_scale() const noexcept {
    const double minimum = std::max({height_, width_ / 2.5, 128.0});
    return minimum;
}

double MapCamera::maximum_scale() const noexcept {
    const double maximum = std::max(minimum_scale(), tuning::world_units_at_zoom_zero * std::exp2(tuning::max_zoom));
    return maximum;
}

PlanePoint MapCamera::travel() const noexcept {
    const PlanePoint travelled{unwrapped_x_ * scale_, centre_y_ * scale_};
    return travelled;
}

void MapCamera::clamp() noexcept {
    scale_ = std::clamp(scale_, minimum_scale(), maximum_scale());
    centre_x_ -= std::floor(centre_x_);
    const double half_height = height_ / 2.0 / scale_;
    if (half_height >= 0.5)
        centre_y_ = 0.5;
    else
        centre_y_ = std::clamp(centre_y_, half_height, 1.0 - half_height);
}

void MapCamera::set_size(double width, double height) noexcept {
    width_ = std::max(1.0, width);
    height_ = std::max(1.0, height);
    clamp();
}

PlanePoint MapCamera::world_to_view(PlanePoint world) const noexcept {
    const PlanePoint view{(world.x - centre_x_) * scale_ + width_ / 2.0, (world.y - centre_y_) * scale_ + height_ / 2.0};
    return view;
}

PlanePoint MapCamera::view_to_world(PlanePoint view) const noexcept {
    const PlanePoint world{(view.x - width_ / 2.0) / scale_ + centre_x_, (view.y - height_ / 2.0) / scale_ + centre_y_};
    return world;
}

void MapCamera::look_at(PlanePoint world, double scale) noexcept {
    unwrapped_x_ += wrapped_dx(world.x, centre_x_);
    centre_x_ = world.x;
    centre_y_ = world.y;
    scale_ = scale;
    clamp();
}

void MapCamera::pan_by(double dx, double dy) noexcept {
    const double step_x = dx / scale_;
    centre_x_ -= step_x;
    unwrapped_x_ -= step_x;
    centre_y_ -= dy / scale_;
    clamp();
}

void MapCamera::zoom_about(PlanePoint view, double scale) noexcept {
    const PlanePoint world = view_to_world(view);
    const double before_x = centre_x_;
    scale_ = std::clamp(scale, minimum_scale(), maximum_scale());
    centre_x_ = world.x - (view.x - width_ / 2.0) / scale_;
    centre_y_ = world.y - (view.y - height_ / 2.0) / scale_;
    unwrapped_x_ += centre_x_ - before_x;
    clamp();
}

WorldCopies MapCamera::copies() const noexcept {
    WorldCopies copies{};
    const PlanePoint left = view_to_world(PlanePoint{0.0, 0.0});
    const PlanePoint right = view_to_world(PlanePoint{width_, height_});
    const int first = static_cast<int>(std::floor(left.x));
    const int last = static_cast<int>(std::floor(right.x));
    for (int offset = first; offset <= last && copies.count < maximum_world_copies; ++offset) {
        copies.offsets[copies.count] = offset;
        ++copies.count;
    }
    return copies;
}

AxisMap MapCamera::tile_map(PlanePoint origin, double units, int offset) const noexcept {
    AxisMap mapped{};
    mapped.xx = scale_ / units;
    mapped.yy = scale_ / units;
    mapped.dx = (origin.x + static_cast<double>(offset) - centre_x_) * scale_ + width_ / 2.0;
    mapped.dy = (origin.y - centre_y_) * scale_ + height_ / 2.0;
    return mapped;
}

} // namespace pocket_reference::map
