// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "map/world_map.hpp"

#include <stx_map/levels.hpp>
#include <stx_map/projection.hpp>

#include <cmath>
#include <span>
#include <string_view>

namespace pocket_reference::map {
namespace {

constexpr std::array<std::string_view, map_layer_count> layer_names{{"land", "lakes", "borders_admin0_ne_default"}};

// One layer's integer lines, as decoded or simplified.
struct IntegerLines final {
    std::vector<std::int32_t> x{};
    std::vector<std::int32_t> y{};
    std::vector<std::uint32_t> starts{};
};

// Projects `lines` into `layer` (Web Mercator, world units).
void project_layer(const IntegerLines& lines, stx_map::LayerKind kind, MapLayerLevel& layer) {
    const std::size_t vertices = lines.x.size();
    layer.kind = kind;
    layer.world_x.resize(vertices);
    layer.world_y.resize(vertices);
    for (std::size_t index = 0U; index < vertices; ++index) {
        const stx_map::WorldPoint point =
            stx_map::project(stx_map::Projection::web_mercator, lines.x[index], lines.y[index]);
        layer.world_x[index] = point.x;
        layer.world_y[index] = point.y;
    }
    layer.starts.assign(lines.starts.begin(), lines.starts.end());
    layer.present = true;
}

// The index of the one layer `named` selects.
std::size_t layer_index_of(stx_map::LayerMask named) noexcept {
    std::size_t index = 0U;
    while (index < stx_map::max_layers && (named >> index) != 1U)
        ++index;
    return index;
}

} // namespace

bool WorldMap::load() {
    loaded_ = false;
    const std::span<const std::byte> file = stx_map::embedded_world_map();
    const stx_map::DecodeLimits limits{};
    stx_map::MapInfo info{};
    if (stx_map::inspect_map(file, limits, info) != stx_map::Status::ok) {
        note_.assign("The built-in map could not be read (stx_map refused it).");
        return false;
    }
    stx_map::LayerMask mask = stx_map::default_layers(info);
    mask = static_cast<stx_map::LayerMask>(mask | stx_map::layer_named(info, layer_names[2]));
    mask = stx_map::with_dependencies(info, mask);
    // Decoded storage for every layer in the mask (the borders' ties need
    // the layers they name).
    std::vector<IntegerLines> decoded(info.layer_count);
    std::vector<stx_map::LayerStorage> storage(info.layer_count);
    for (std::size_t index = 0U; index < info.layer_count; ++index) {
        if ((mask & (1U << index)) == 0U)
            continue;
        const stx_map::LayerInfo &layer = info.layers[index];
        decoded[index].x.resize(layer.vertices);
        decoded[index].y.resize(layer.vertices);
        decoded[index].starts.resize(static_cast<std::size_t>(layer.lines) + 1U);
        storage[index] = stx_map::LayerStorage{decoded[index].x, decoded[index].y, decoded[index].starts};
    }
    if (stx_map::decode_map(file, info, limits, mask, storage) != stx_map::Status::ok) {
        note_.assign("The built-in map could not be decoded (stx_map refused it).");
        return false;
    }
    const std::size_t finest = map_level_count - 1U;
    for (std::size_t level = 0U; level < derived_level_degrees.size(); ++level)
        levels_[level].tolerance_degrees = derived_level_degrees[level];
    levels_[finest].tolerance_degrees =
        static_cast<double>(info.tolerance_units) / static_cast<double>(info.units_per_degree);
    std::vector<std::uint8_t> keep{};
    std::vector<std::uint32_t> stack{};
    IntegerLines derived{};
    for (std::size_t drawn = 0U; drawn < map_layer_count; ++drawn) {
        const stx_map::LayerMask named = stx_map::layer_named(info, layer_names[drawn]);
        if (named == 0U || (mask & named) == 0U)
            continue;
        const std::size_t source = layer_index_of(named);
        if (source >= info.layer_count)
            continue;
        const stx_map::LayerView view = stx_map::view_of(info.layers[source], storage[source]);
        // The finest level is the file's own.
        project_layer(decoded[source], view.kind, levels_[finest].layers[drawn]);
        keep.resize(view.x.size());
        stack.resize(2U * stx_map::simplify_stack_entries(view));
        for (std::size_t level = 0U; level < derived_level_degrees.size(); ++level) {
            derived.x.resize(view.x.size());
            derived.y.resize(view.y.size());
            derived.starts.resize(view.starts.size());
            const std::uint32_t tolerance = static_cast<std::uint32_t>(
                std::lround(derived_level_degrees[level] * static_cast<double>(info.units_per_degree)));
            stx_map::SimplifiedCounts counts{};
            const stx_map::SimplifyScratch scratch{keep, stack};
            const stx_map::LayerStorage output{derived.x, derived.y, derived.starts};
            if (stx_map::simplify_layer(view, tolerance, scratch, output, counts) != stx_map::Status::ok) {
                note_.assign("A coarser level of the built-in map could not be derived.");
                return false;
            }
            derived.x.resize(counts.vertices);
            derived.y.resize(counts.vertices);
            derived.starts.resize(static_cast<std::size_t>(counts.lines) + 1U);
            project_layer(derived, view.kind, levels_[level].layers[drawn]);
        }
    }
    note_.clear();
    loaded_ = true;
    return true;
}

std::size_t WorldMap::choose_level(double scale, double simplify_units) const noexcept {
    // Tolerance in degrees to units: the world is 360 degrees wide.
    for (std::size_t level = 0U; level < map_level_count; ++level) {
        const double tolerance = levels_[level].tolerance_degrees / 360.0 * scale;
        if (tolerance <= simplify_units)
            return level;
    }
    return map_level_count - 1U;
}

} // namespace pocket_reference::map
