// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "map/map_tiles.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace gf = gui_forms;

namespace pocket_reference::map {
namespace {

// A line's bounding box in world units.
struct LineBox final {
    double min_x{};
    double min_y{};
    double max_x{};
    double max_y{};
};

LineBox box_of(const MapLayerLevel &layer, std::size_t line) noexcept {
    LineBox box{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity(),
                -std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()};
    for (std::uint32_t vertex = layer.starts[line]; vertex < layer.starts[line + 1U]; ++vertex) {
        box.min_x = std::min(box.min_x, layer.world_x[vertex]);
        box.min_y = std::min(box.min_y, layer.world_y[vertex]);
        box.max_x = std::max(box.max_x, layer.world_x[vertex]);
        box.max_y = std::max(box.max_y, layer.world_y[vertex]);
    }
    return box;
}

bool box_inside(const LineBox &inner, const LineBox &outer) noexcept {
    const bool inside = inner.min_x >= outer.min_x && inner.max_x <= outer.max_x && inner.min_y >= outer.min_y &&
                        inner.max_y <= outer.max_y;
    return inside;
}

std::size_t cell_of(double value, std::size_t side) noexcept {
    const double cell = std::floor(value * static_cast<double>(side));
    const double clamped = std::clamp(cell, 0.0, static_cast<double>(side - 1U));
    return static_cast<std::size_t>(clamped);
}

// The lines of one layer at one level, sorted into a side x side grid.
void build_layer(const MapLayerLevel &level, std::size_t side, TileLayer &out) {
    out.tiles.clear();
    if (!level.present || level.line_count() == 0U)
        return;
    const bool rings = level.kind == stx_map::LayerKind::rings;
    std::vector<std::vector<std::uint32_t>> cells(side * side);
    std::vector<LineBox> boxes(level.line_count());
    LineBox group{};
    std::size_t group_cell = 0U;
    bool grouped = false;
    for (std::size_t line = 0U; line < level.line_count(); ++line) {
        if (level.starts[line + 1U] <= level.starts[line])
            continue;
        const LineBox box = box_of(level, line);
        boxes[line] = box;
        std::size_t cell = cell_of(box.min_y, side) * side + cell_of(box.min_x, side);
        if (rings && grouped && box_inside(box, group)) {
            cell = group_cell;
        } else {
            group = box;
            group_cell = cell;
            grouped = true;
        }
        cells[cell].push_back(static_cast<std::uint32_t>(line));
    }
    const double units = static_cast<double>(side);
    for (std::size_t cell = 0U; cell < cells.size(); ++cell) {
        if (cells[cell].empty())
            continue;
        MapTile tile{};
        tile.units = units;
        tile.origin = PlanePoint{static_cast<double>(cell % side) / units, static_cast<double>(cell / side) / units};
        std::shared_ptr<gf::PaintPath> path = std::make_shared<gf::PaintPath>();
        std::size_t points = 0U;
        for (const std::uint32_t line : cells[cell])
            points += level.starts[line + 1U] - level.starts[line];
        (*path).reserve(points + cells[cell].size() * 2U, points);
        double reach_left = std::numeric_limits<double>::infinity();
        double reach_top = std::numeric_limits<double>::infinity();
        double reach_right = -std::numeric_limits<double>::infinity();
        double reach_bottom = -std::numeric_limits<double>::infinity();
        for (const std::uint32_t line : cells[cell]) {
            const std::uint32_t first = level.starts[line];
            const std::uint32_t end = level.starts[line + 1U];
            (*path).move_to(gf::Point{(level.world_x[first] - tile.origin.x) * units,
                                      (level.world_y[first] - tile.origin.y) * units});
            for (std::uint32_t vertex = first + 1U; vertex < end; ++vertex) {
                (*path).line_to(gf::Point{(level.world_x[vertex] - tile.origin.x) * units,
                                          (level.world_y[vertex] - tile.origin.y) * units});
            }
            if (rings)
                (*path).close();
            const LineBox &box = boxes[line];
            reach_left = std::min(reach_left, (box.min_x - tile.origin.x) * units);
            reach_top = std::min(reach_top, (box.min_y - tile.origin.y) * units);
            reach_right = std::max(reach_right, (box.max_x - tile.origin.x) * units);
            reach_bottom = std::max(reach_bottom, (box.max_y - tile.origin.y) * units);
        }
        tile.reach = PlaneRect{reach_left, reach_top, reach_right - reach_left, reach_bottom - reach_top};
        tile.points = points;
        tile.path = std::move(path);
        out.tiles.push_back(std::move(tile));
    }
}

} // namespace

gf::SharedPaintPath MapTile::shared() const {
    gf::SharedPaintPath shared_path{};
    shared_path.owner = path;
    if (path != nullptr)
        shared_path.path = (*path).view();
    return shared_path;
}

void MapTiles::build(const WorldMap &world) {
    built_ = false;
    for (std::size_t level = 0U; level < map_level_count; ++level) {
        for (std::size_t layer = 0U; layer < map_layer_count; ++layer)
            build_layer(world.levels()[level].layers[layer], tile_grid_sides[level], levels_[level][layer]);
    }
    built_ = world.loaded();
}

} // namespace pocket_reference::map
