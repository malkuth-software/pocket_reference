// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// The map's model without a window: the camera, the tiles and the cut.
//
// Each check sweeps a family of inputs, so a mistake in a class of cases
// (one clamp, one world copy, one level, one text scale) fails here:
// - the camera's view and world maps are inverse, a pan moves every data
//   point by the pan exactly, a zoom keeps the anchor's data point fixed,
//   and the tile transforms agree with the camera, in every world copy;
// - the tiles of every level hold every line of the level once, and each
//   tile's lines lie within the box it reports (the view culls by it);
// - at every zoom and every text scale the cut has no two icons
//   overlapping and holds every capital once.
#include "map/capitals.hpp"
#include "map/clusters.hpp"
#include "map/fan_geometry.hpp"
#include "map/map_camera.hpp"
#include "map/map_tiles.hpp"
#include "map/world_map.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <vector>

namespace map = pocket_reference::map;

namespace {

int failures = 0;

void check(bool condition, std::string_view what) {
    if (condition)
        return;
    ++failures;
    std::fprintf(stderr, "FAILED: %.*s\n", static_cast<int>(what.size()), what.data());
}

bool near(double a, double b, double tolerance) noexcept { return std::fabs(a - b) <= tolerance; }

// Whether `a` and `b` differ by whole worlds of `world` view units, to
// `tolerance`.
bool near_modulo(double a, double b, double world, double tolerance) noexcept {
    const double turns = (a - b) / world;
    const double off = std::fabs(turns - std::round(turns)) * world;
    return off <= tolerance;
}

struct Pair final {
    double first{};
    double second{};
};

struct ViewCase final {
    double width{};
    double height{};
    double zoom{};
    double longitude{};
    double latitude{};
};

std::vector<ViewCase> view_cases() {
    std::vector<ViewCase> cases;
    const std::array<Pair, 4> sizes{{{320.0, 240.0}, {900.0, 600.0}, {1600.0, 400.0}, {300.0, 1200.0}}};
    const std::array<double, 5> zooms{{0.0, 1.6, 3.0, 6.5, 11.0}};
    const std::array<Pair, 5> places{{{0.0, 0.0}, {179.9, 60.0}, {-179.9, -60.0}, {10.0, 84.0}, {-75.0, -84.0}}};
    for (const Pair &size : sizes) {
        for (const double zoom : zooms) {
            for (const Pair &place : places)
                cases.push_back(ViewCase{size.first, size.second, zoom, place.first, place.second});
        }
    }
    return cases;
}

map::MapCamera camera_of(const ViewCase &view) {
    map::MapCamera camera;
    camera.set_size(view.width, view.height);
    camera.look_at(map::PlanePoint{map::project_x(view.longitude), map::project_y(view.latitude)},
                   map::tuning::world_units_at_zoom_zero * std::exp2(view.zoom));
    return camera;
}

void camera_checks() {
    const std::vector<ViewCase> cases = view_cases();
    const std::array<Pair, 4> pans{{{37.0, 0.0}, {0.0, -41.0}, {-250.5, 120.25}, {5000.0, 0.0}}};
    for (const ViewCase &view : cases) {
        const map::MapCamera start = camera_of(view);
        // The two maps are inverse at every view point.
        for (double x = 0.0; x <= view.width; x += view.width / 4.0) {
            for (double y = 0.0; y <= view.height; y += view.height / 4.0) {
                const map::PlanePoint back = start.world_to_view(start.view_to_world(map::PlanePoint{x, y}));
                check(near(back.x, x, 1e-6) && near(back.y, y, 1e-6), "view_to_world then world_to_view is identity");
            }
        }
        // A pan moves every data point by the pan where the clamp allows:
        // x always (the world wraps), y by what the camera's centre moved.
        for (const Pair &pan : pans) {
            map::MapCamera moved = start;
            const map::PlanePoint data = start.view_to_world(map::PlanePoint{view.width / 3.0, view.height / 3.0});
            const map::PlanePoint before = start.world_to_view(data);
            moved.pan_by(pan.first, pan.second);
            const map::PlanePoint after = moved.world_to_view(data);
            const double world = moved.scale();
            check(near_modulo(after.x, before.x + pan.first, world, 1e-6), "a pan moves data by the pan in x");
            const double allowed = (start.centre_y() - moved.centre_y()) * moved.scale();
            check(near(after.y, before.y + allowed, 1e-6), "a pan moves data by the camera's own move in y");
            const map::PlanePoint travel_before = start.travel();
            const map::PlanePoint travel_after = moved.travel();
            check(near(travel_after.x - travel_before.x, -pan.first, 1e-6), "travel follows a pan east and west");
        }
        // A zoom keeps the anchor's data point under the anchor when the
        // clamp leaves the centre free.
        const map::PlanePoint anchor{view.width * 0.7, view.height * 0.4};
        const map::PlanePoint data = start.view_to_world(anchor);
        map::MapCamera zoomed = start;
        zoomed.zoom_about(anchor, start.scale() * 1.7);
        const double half_height = zoomed.height() / 2.0 / zoomed.scale();
        const bool free_y = zoomed.centre_y() > half_height + 1e-9 && zoomed.centre_y() < 1.0 - half_height - 1e-9;
        const map::PlanePoint after = zoomed.world_to_view(data);
        check(near_modulo(after.x, anchor.x, zoomed.scale(), 1e-6), "a zoom keeps the anchor's data in x");
        if (free_y)
            check(near(after.y, anchor.y, 1e-6), "a zoom keeps the anchor's data in y");
        // The tile transforms agree with the camera in every copy.
        const map::WorldCopies copies = start.copies();
        check(copies.count >= 1U, "a view shows at least one world copy");
        for (std::size_t copy = 0U; copy < copies.count; ++copy) {
            const int offset = copies.offsets[copy];
            const map::PlanePoint origin{0.375, 0.625};
            const double units = 8.0;
            const map::AxisMap axis = start.tile_map(origin, units, offset);
            const map::PlanePoint content{0.3, 0.9};
            const map::PlanePoint expected = start.world_to_view(map::PlanePoint{
                origin.x + content.x / units + static_cast<double>(offset), origin.y + content.y / units});
            check(near(axis.xx * content.x + axis.dx, expected.x, 1e-6) &&
                      near(axis.yy * content.y + axis.dy, expected.y, 1e-6),
                  "a tile transform agrees with world_to_view");
        }
    }
}

void tile_checks() {
    map::WorldMap world;
    check(world.load(), "the built-in map loads");
    if (!world.loaded())
        return;
    map::MapTiles tiles;
    tiles.build(world);
    check(tiles.built(), "the tiles are built");
    for (std::size_t level = 0U; level < map::map_level_count; ++level) {
        for (std::size_t layer = 0U; layer < map::map_layer_count; ++layer) {
            const map::MapLayerLevel &lines = world.levels()[level].layers[layer];
            if (!lines.present)
                continue;
            std::size_t total = 0U;
            for (std::size_t line = 0U; line < lines.line_count(); ++line)
                total += lines.starts[line + 1U] - lines.starts[line];
            std::size_t tiled = 0U;
            for (const map::MapTile &tile : tiles.layer(level, static_cast<map::MapLayer>(layer)).tiles) {
                tiled += tile.points;
                check(tile.path != nullptr, "a tile holds a path");
                if (tile.path == nullptr)
                    continue;
                const double slack = 1e-9;
                for (const gui_forms::Point &point : (*tile.path).view().points) {
                    const bool inside = point.x >= tile.reach.x - slack && point.y >= tile.reach.y - slack &&
                                        point.x <= tile.reach.x + tile.reach.width + slack &&
                                        point.y <= tile.reach.y + tile.reach.height + slack;
                    if (!inside) {
                        check(false, "a tile's points lie within its reach");
                        break;
                    }
                }
            }
            check(tiled == total, "a level's tiles hold every point of the level once");
        }
    }
}

void cut_checks() {
    std::vector<map::MapPlace> places;
    for (const map::Capital &capital : map::capitals())
        places.push_back(map::MapPlace{map::project_x(capital.longitude), map::project_y(capital.latitude),
                                       capital.region});
    map::ClusterTree tree;
    map::build_cluster_tree(places, tree);
    map::ClusterCut cut;
    const std::array<double, 4> text_scales{{1.0, 1.25, 1.5, 2.0}};
    for (const double text_scale : text_scales) {
        map::IconMetrics metrics{};
        metrics.digit_width *= text_scale;
        metrics.glyph_height *= text_scale;
        for (double zoom = 0.0; zoom <= map::tuning::max_zoom; zoom += 0.25) {
            const double scale = map::tuning::world_units_at_zoom_zero * std::exp2(zoom);
            const double footprint = map::tuning::footprint_ratio * 600.0;
            map::cut_icons(tree, scale, footprint, metrics, cut);
            std::uint32_t held = 0U;
            for (std::size_t first = 0U; first < cut.icons.size(); ++first) {
                held += cut.icons[first].summary.count;
                for (std::size_t second = first + 1U; second < cut.icons.size(); ++second) {
                    if (map::icons_overlap(cut.icons[first].summary, cut.icons[second].summary, scale, footprint,
                                           metrics)) {
                        check(false, "no two icons of a cut overlap");
                    }
                }
            }
            check(held == places.size(), "a cut holds every capital once");
        }
    }
}

void fan_checks() {
    const map::PlaneRect visible{0.0, 0.0, 900.0, 600.0};
    const std::array<double, 4> heights{{50.0, 72.0, 96.0, 130.0}};
    for (const double height : heights) {
        for (std::size_t count = 1U; count <= 60U; count += 7U) {
            const map::CardSize card{map::tuning::card_width, height};
            const map::FanGeometry geometry = map::fan_layout(count, card, map::PlanePoint{450.0, 300.0}, visible);
            for (std::size_t index = 0U; index < count; ++index) {
                const map::CardPlace place = map::fan_target_of(geometry, static_cast<double>(index), index);
                check(map::card_contains(geometry, place, map::PlanePoint{place.x, place.y}),
                      "the reading card contains its own centre");
            }
        }
    }
}

} // namespace

int main() {
    camera_checks();
    tile_checks();
    cut_checks();
    fan_checks();
    if (failures != 0) {
        std::fprintf(stderr, "%d map model checks failed\n", failures);
        return EXIT_FAILURE;
    }
    std::puts("map model checks passed");
    return EXIT_SUCCESS;
}
