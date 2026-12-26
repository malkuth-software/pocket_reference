// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "reference_controls.hpp"

#include "map/fan_out.hpp"
#include "map/map_view.hpp"
#include "reference_page.hpp"

#include <gui_forms/engine/control_declarations/control_declarations.hpp>

#include <algorithm>
#include <array>
#include <string_view>
#include <vector>

namespace pocket_reference {

std::span<const gui_forms::ControlAnatomy> control_anatomies() {
    static const std::array<gui_forms::ControlAnatomy, 3> anatomies{
        {ReferencePage::page_anatomy(), map::MapView::map_anatomy(), map::FanOut::fan_anatomy()}};
    return std::span<const gui_forms::ControlAnatomy>(anatomies);
}

namespace {

// The scroll bars' parts, which ReferencePage takes from ScrollableControl
// and its package never styles (the base theme draws them, by role).
constexpr std::array<std::string_view, 9> scroll_bar_parts{
    {"horizontal_decrement_arrow", "horizontal_track", "horizontal_thumb", "horizontal_increment_arrow",
     "vertical_decrement_arrow", "vertical_track", "vertical_thumb", "vertical_increment_arrow", "scroll_corner"}};

bool is_scroll_bar_part(const gui_forms::PartDeclaration& part) {
    return std::find(scroll_bar_parts.begin(), scroll_bar_parts.end(), part.name) != scroll_bar_parts.end();
}

} // namespace

std::string control_declarations() {
    // A declarations file holds at most gui_forms::maximum_control_parts (32)
    // parts a control, and the page's anatomy has 39: its own and those it
    // takes from ScrollableControl, the scroll bars' 9 among them. The
    // declarations name every part the package may style: the page's
    // without the scroll bars'.
    const std::span<const gui_forms::ControlAnatomy> anatomies = control_anatomies();
    std::vector<gui_forms::PartDeclaration> page_parts{};
    for (const gui_forms::PartDeclaration& part : anatomies[0].parts) {
        if (!is_scroll_bar_part(part)) {
            page_parts.push_back(part);
        }
    }
    std::array<gui_forms::ControlAnatomy, 3> declared{{anatomies[0], anatomies[1], anatomies[2]}};
    declared[0].parts = std::span<const gui_forms::PartDeclaration>(page_parts);
    return gui_forms::write_control_declarations(std::span<const gui_forms::ControlAnatomy>(declared), nullptr);
}

} // namespace pocket_reference
