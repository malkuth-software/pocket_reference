// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
// MapTiles: the world map's lines as GUI.Forms shared paths, made once when
// the map loads and never again. Each level of detail is cut into a square
// grid of tiles (one tile at the coarsest level, 8 x 8 at the finest);
// each tile holds, per layer, the lines whose bounding box starts in it, as
// one SharedPaintPath in tile units (0 to 1 across the tile, so the floats
// a painter keeps stay exact to well under a device pixel at the deepest
// zoom). The view draws a tile under its camera's tile_map inside a
// Painter transform group: panning and zooming change the transform only,
// so a recording keeps the paths' owners and no vertex is touched per frame.
//
// A ring that lies inside the box of the ring before it (a hole following
// its outer ring, as a polygon's rings come) goes into the same tile, so
// an even-odd fill of one tile keeps its holes.

#include "map/world_map.hpp"

#include <gui_forms/types/paint_path/paint_path.hpp>
#include <gui_forms/types/painter/painter.hpp>

#include <array>
#include <cstddef>
#include <memory>
#include <vector>

namespace pocket_reference::map {

// One tile of one layer: where it starts in the world, how many tile units
// make a world, the box its lines reach in tile units (a line may run past
// the tile's square), and the lines as one path.
struct MapTile final {
    PlanePoint origin{};
    double units{1.0};
    PlaneRect reach{};
    std::shared_ptr<const gui_forms::PaintPath> path{};
    std::size_t points{};

    [[nodiscard]] gui_forms::SharedPaintPath shared() const;
};

struct TileLayer final {
    // Only the tiles that hold lines.
    std::vector<MapTile> tiles{};
};

// The grid side of each level, coarsest first.
inline constexpr std::array<std::size_t, map_level_count> tile_grid_sides{{1U, 2U, 4U, 8U}};

class MapTiles final {
public:
    // Makes every level's tiles from `world` (which must be loaded);
    // replaces any made before.
    void build(const WorldMap &world);
    [[nodiscard]] bool built() const noexcept { return built_; }
    [[nodiscard]] const TileLayer &layer(std::size_t level, MapLayer layer) const & noexcept {
        return levels_[level][static_cast<std::size_t>(layer)];
    }
    const TileLayer &layer(std::size_t level, MapLayer layer) const && = delete;

private:
    std::array<std::array<TileLayer, map_layer_count>, map_level_count> levels_{};
    bool built_{};
};

} // namespace pocket_reference::map
