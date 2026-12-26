// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
// Pocket Reference's own control types, which its theme package
// (themes/pocket_reference) names: the page, the map and the map's fan-out.
// A program compiling the package at run time passes their anatomies with
// the stock ones (ApplicationThemeConfig::controls); a program that bakes the
// package at build time (the malkuthsoft.com site, gui_forms_add_theme BASE)
// passes their declarations, themes/pocket_reference/controls.decl, which
// --declarations writes and the native build's test compares.
#include <gui_forms/anatomy/types/anatomy_types.hpp>

#include <span>
#include <string>

namespace pocket_reference {

// The three anatomies, static storage.
[[nodiscard]] std::span<const gui_forms::ControlAnatomy> control_anatomies();
// Their control declarations text (gui_forms::write_control_declarations),
// the page's without the scroll bars' parts, which its package never styles:
// a declarations file holds at most 32 parts a control.
[[nodiscard]] std::string control_declarations();

} // namespace pocket_reference
