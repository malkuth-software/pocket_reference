// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "reference_controls.hpp"

#include "map/fan_out.hpp"
#include "map/map_view.hpp"
#include "reference_page.hpp"

#include <gui_forms/engine/control_declarations/control_declarations.hpp>

#include <array>

namespace pocket_reference {

std::span<const gui_forms::ControlAnatomy> control_anatomies() {
    static const std::array<gui_forms::ControlAnatomy, 3> anatomies{
        {ReferencePage::page_anatomy(), map::MapView::map_anatomy(), map::FanOut::fan_anatomy()}};
    return std::span<const gui_forms::ControlAnatomy>(anatomies);
}

std::string control_declarations() {
    return gui_forms::write_control_declarations(control_anatomies(), nullptr);
}

} // namespace pocket_reference
