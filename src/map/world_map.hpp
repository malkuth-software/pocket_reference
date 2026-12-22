// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
// The world map: stx_map's built-in file decoded once (land, lakes and the
// Natural Earth default borders), its coarser levels derived at load with
// stx_map's simplify_layer (0.6, 0.2 and 0.07 degrees, then the file's own),
// and each level's positions projected to world units (map_plane.hpp).
// No GUI.Forms: the view turns the levels into its tiles (map_tiles.hpp).

#include "map/map_plane.hpp"

#include <stx_map/map.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pocket_reference::map {

enum class MapLayer : std::uint8_t { land = 0, lakes = 1, borders = 2 };

inline constexpr std::size_t map_layer_count = 3U;
inline constexpr std::array<double, 3> derived_level_degrees{{0.6, 0.2, 0.07}};
inline constexpr std::size_t map_level_count = derived_level_degrees.size() + 1U;

// One layer at one level: its lines' world positions.
struct MapLayerLevel final {
    bool present{};
    stx_map::LayerKind kind{stx_map::LayerKind::rings};
    // World units, one pair per vertex.
    std::vector<double> world_x{};
    std::vector<double> world_y{};
    // Line k is vertices starts[k] .. starts[k + 1] - 1.
    std::vector<std::uint32_t> starts{};

    [[nodiscard]] std::size_t line_count() const noexcept { return starts.empty() ? 0U : starts.size() - 1U; }
};

struct MapLevel final {
    double tolerance_degrees{};
    std::array<MapLayerLevel, map_layer_count> layers{};
};

class WorldMap final {
public:
    // Decodes the built-in map and derives the levels. False, with a note,
    // when stx_map refuses the file; the map then draws no layers.
    bool load();

    [[nodiscard]] bool loaded() const noexcept { return loaded_; }
    [[nodiscard]] const std::string& note() const& noexcept { return note_; }
    const std::string& note() const&& = delete;
    // The coarsest level whose tolerance is at most `simplify_units` at
    // `scale` units per world, else the finest; its index into levels().
    [[nodiscard]] std::size_t choose_level(double scale, double simplify_units) const noexcept;
    [[nodiscard]] const std::array<MapLevel, map_level_count>& levels() const& noexcept { return levels_; }
    const std::array<MapLevel, map_level_count>& levels() const&& = delete;

private:
    std::array<MapLevel, map_level_count> levels_{};
    std::string note_{};
    bool loaded_{};
};

} // namespace pocket_reference::map
