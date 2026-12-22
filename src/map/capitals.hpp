// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
// The capitals the map page shows: the seat of government of each United
// Nations member state and of the Holy See, by the United Nations
// geoscheme's region (Cyprus and Turkey in Asia, as it places them).
// Positions are rounded to a hundredth of a degree; the table is the
// demonstrator's data, compiled into the program, not a gazetteer.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace pocket_reference::map {

// The regions, each with its own marker on the map.
enum class Region : std::uint8_t { africa = 0, americas = 1, asia = 2, europe = 3, oceania = 4 };

inline constexpr std::size_t region_count = 5U;

[[nodiscard]] constexpr std::size_t region_index(Region region) noexcept { return static_cast<std::size_t>(region); }

// The region's name, as the cards and the status line show it.
[[nodiscard]] std::string_view region_name(Region region) noexcept;

struct Capital final {
    std::string_view name;
    std::string_view country;
    double latitude{};
    double longitude{};
    Region region{Region::africa};
};

// The table, in no particular order beyond its regions; static storage.
[[nodiscard]] std::span<const Capital> capitals() noexcept;

} // namespace pocket_reference::map
