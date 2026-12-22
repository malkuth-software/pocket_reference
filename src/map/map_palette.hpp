// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
// The map's cartography: the colours of the land, lakes, borders,
// graticule, the regions' markers, the clusters and the fan's dial. They
// are the map's content, as a picture's pixels are: the program chooses
// them (MapView::set_palette) and they are drawn as given in ordinary and
// high-contrast presentation alike. The chrome around them (the ocean, the
// cards and their text) is the theme's, through MapView's and FanOut's
// anatomies.

#include "map/capitals.hpp"

#include <gui_forms/types/paint_types/paint_types.hpp>

#include <array>
#include <cstddef>

namespace pocket_reference::map {

struct MapPalette final {
    gui_forms::Color land{};
    gui_forms::Color land_edge{};
    gui_forms::Color lake{};
    gui_forms::Color lake_edge{};
    gui_forms::Color border{};
    gui_forms::Color graticule{};
    std::array<gui_forms::Color, region_count> regions{};
    gui_forms::Color marker_edge{};
    gui_forms::Color cluster{};
    gui_forms::Color cluster_edge{};
    gui_forms::Color cluster_text{};
    gui_forms::Color track{};
    gui_forms::Color thumb{};

    friend bool operator==(const MapPalette &left, const MapPalette &right) noexcept {
        if (!(left.land == right.land) || !(left.land_edge == right.land_edge) || !(left.lake == right.lake) ||
            !(left.lake_edge == right.lake_edge) || !(left.border == right.border) ||
            !(left.graticule == right.graticule) || !(left.marker_edge == right.marker_edge) ||
            !(left.cluster == right.cluster) || !(left.cluster_edge == right.cluster_edge) ||
            !(left.cluster_text == right.cluster_text) || !(left.track == right.track) ||
            !(left.thumb == right.thumb)) {
            return false;
        }
        for (std::size_t index = 0U; index < region_count; ++index) {
            if (!(left.regions[index] == right.regions[index]))
                return false;
        }
        return true;
    }
};

// The paper map Pocket Reference draws: pale land on a pale sea, dark
// marks on light grounds.
[[nodiscard]] inline MapPalette paper_palette() noexcept {
    MapPalette palette{};
    palette.land = gui_forms::Color::rgba(0xf7, 0xf5, 0xee, 255);
    palette.land_edge = gui_forms::Color::rgba(0x8f, 0x9c, 0x94, 255);
    palette.lake = gui_forms::Color::rgba(0xe3, 0xec, 0xf1, 255);
    palette.lake_edge = gui_forms::Color::rgba(0x9f, 0xb2, 0xbc, 255);
    palette.border = gui_forms::Color::rgba(0xa9, 0xa3, 0x96, 255);
    palette.graticule = gui_forms::Color::rgba(0x7d, 0x93, 0xa2, 40);
    palette.regions = {{
        gui_forms::Color::rgba(0xb8, 0x62, 0x1e, 255), // Africa
        gui_forms::Color::rgba(0x2e, 0x7a, 0x4b, 255), // the Americas
        gui_forms::Color::rgba(0xb0, 0x33, 0x44, 255), // Asia
        gui_forms::Color::rgba(0x2b, 0x5c, 0x9e, 255), // Europe
        gui_forms::Color::rgba(0x76, 0x4a, 0x9c, 255), // Oceania
    }};
    palette.marker_edge = gui_forms::Color::rgba(0xff, 0xff, 0xff, 230);
    palette.cluster = gui_forms::Color::rgba(0xff, 0xff, 0xff, 255);
    palette.cluster_edge = gui_forms::Color::rgba(0x3c, 0x4a, 0x55, 255);
    palette.cluster_text = gui_forms::Color::rgba(0x1f, 0x1f, 0x1d, 255);
    palette.track = gui_forms::Color::rgba(0x5c, 0x6b, 0x77, 90);
    palette.thumb = gui_forms::Color::rgba(0x2f, 0x6d, 0xb6, 230);
    return palette;
}

// `color` with its alpha multiplied by `opacity` (clamped to 0..1).
[[nodiscard]] inline gui_forms::Color faded(gui_forms::Color color, double opacity) noexcept {
    const double share = opacity < 0.0 ? 0.0 : (opacity > 1.0 ? 1.0 : opacity);
    const double alpha = static_cast<double>(color.alpha) * share + 0.5;
    gui_forms::Color result = color;
    result.alpha = static_cast<std::uint8_t>(alpha);
    return result;
}

} // namespace pocket_reference::map
