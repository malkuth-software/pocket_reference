// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// The map view in a window off screen, stepped by hand (external frames).
//
// The checks hunt three classes:
// - no repaint without a change: after the view settles, every input that
//   changes nothing (a move over open sea, a layout to the same size, a
//   wheel of no travel, the palette or the table already in force, a pan
//   of nothing) asks for no repaint, runs no layout and starts no timer;
//   a real change asks, then rests again;
// - pan and zoom keep data positions consistent: after a pan every icon
//   of the same cut stands exactly the pan away (modulo whole worlds), and
//   the camera's data under a zoom's anchor stays under it; the touch
//   declaration reports the pan's travel;
// - the map lays out at every text scale from 100% to 200%: the view keeps
//   its size, the cluster numbers fit their discs, and the fan's cards
//   hold their fitted text.
#include "map/capitals.hpp"
#include "map/fan_out.hpp"
#include "map/map_view.hpp"

#include <gui_forms/application.hpp>
#include <gui_forms/window.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace gf = gui_forms;
namespace map = pocket_reference::map;

namespace {

int failures = 0;

void check(bool condition, std::string_view what) {
    if (condition)
        return;
    ++failures;
    std::fprintf(stderr, "FAILED: %.*s\n", static_cast<int>(what.size()), what.data());
}

bool near_modulo(double a, double b, double world, double tolerance) noexcept {
    const double turns = (a - b) / world;
    const double off = std::fabs(turns - std::round(turns)) * world;
    return off <= tolerance;
}

// Steps the view and its fan until both rest (at most ten seconds of
// frames).
void settle(map::MapView &view, gf::FrameTime &now) {
    for (int frame = 0; frame < 600; ++frame) {
        now += std::chrono::milliseconds(16);
        const bool view_moving = view.advance(now);
        const bool fan_moving = view.fan().advance(now);
        if (!view_moving && !fan_moving)
            return;
    }
    check(false, "the view comes to rest");
}

// A point of the view at least 40 units from every icon.
std::optional<gf::Point> open_sea(const map::MapView &view) {
    for (double y = 20.0; y < view.camera().height(); y += 23.0) {
        for (double x = 20.0; x < view.camera().width(); x += 29.0) {
            bool clear = true;
            for (const map::PlacedIcon &icon : view.placed_icons()) {
                const double dx = icon.x - x;
                const double dy = icon.y - y;
                if (dx * dx + dy * dy < 1600.0)
                    clear = false;
            }
            if (clear)
                return gf::Point{x, y};
        }
    }
    return std::nullopt;
}

struct Counters final {
    std::uint64_t view_repaints{};
    std::uint64_t layouts{};
    std::uint64_t fan_repaints{};
};

Counters counters_of(const map::MapView &view) {
    return Counters{view.repaint_requests(), view.layouts(), view.fan().repaint_requests()};
}

bool same(const Counters &a, const Counters &b) noexcept {
    return a.view_repaints == b.view_repaints && a.layouts == b.layouts && a.fan_repaints == b.fan_repaints;
}

void no_change_checks(gf::Window &window, map::MapView &view, gf::FrameTime &now) {
    settle(view, now);
    const Counters before = counters_of(view);
    window.perform_layout();
    check(same(before, counters_of(view)), "a layout to the same size repaints nothing");
    const std::optional<gf::Point> sea = open_sea(view);
    check(sea.has_value(), "the view shows open sea");
    if (sea.has_value()) {
        gf::PointerEvent move{};
        move.action = gf::PointerAction::move;
        move.position = *sea;
        static_cast<void>(window.dispatch_pointer(move));
        move.position = gf::Point{(*sea).x + 3.0, (*sea).y + 2.0};
        static_cast<void>(window.dispatch_pointer(move));
        check(same(before, counters_of(view)), "a move over open sea repaints nothing");
        gf::PointerEvent wheel{};
        wheel.action = gf::PointerAction::wheel;
        wheel.position = *sea;
        wheel.wheel_unit = gf::WheelDeltaUnit::lines;
        static_cast<void>(window.dispatch_pointer(wheel));
        check(same(before, counters_of(view)), "a wheel of no travel repaints nothing");
    }
    view.set_palette(view.palette());
    view.set_capitals(map::capitals());
    view.pan_by(0.0, 0.0);
    check(same(before, counters_of(view)), "the palette, the table and a pan already in force repaint nothing");
    check(!view.animating() && !view.fan().animating(), "a resting view runs no timer");

    view.pan_by(25.0, 0.0);
    const Counters panned = counters_of(view);
    check(panned.view_repaints > before.view_repaints, "a pan repaints");
    check(!view.animating(), "a pan at the same scale starts no animation");
    window.perform_layout();
    check(same(panned, counters_of(view)), "a layout after a pan repaints nothing more");
}

void consistency_checks(map::MapView &view, gf::FrameTime &now) {
    settle(view, now);
    struct Seen final {
        std::uint32_t entry{};
        double x{};
        double y{};
    };
    std::vector<Seen> before;
    for (const map::PlacedIcon &icon : view.placed_icons()) {
        if (icon.live)
            before.push_back(Seen{icon.entry, icon.x, icon.y});
    }
    const double dx = 61.5;
    const double dy = 0.0;
    const gf::TouchDeclaration touch_before = view.touch_declaration(gf::Point{});
    view.pan_by(dx, dy);
    const gf::TouchDeclaration touch_after = view.touch_declaration(gf::Point{});
    check(std::fabs(touch_after.pan_position.x - touch_before.pan_position.x + dx) < 1e-6,
          "the touch declaration's pan position follows the pan");
    check(gf::has_touch_action(touch_after.allows,
                               gf::TouchAction::pan_x | gf::TouchAction::pan_y | gf::TouchAction::pinch_zoom),
          "the map lets a finger pan both ways and pinch");
    const double world = view.camera().scale();
    const double margin = 50.0;
    for (const Seen &seen : before) {
        const double x = seen.x + dx;
        const double y = seen.y + dy;
        if (x < margin || x > view.camera().width() - margin)
            continue;
        bool found = false;
        for (const map::PlacedIcon &icon : view.placed_icons()) {
            if (icon.entry == seen.entry && near_modulo(icon.x, x, world, 1e-6) && std::fabs(icon.y - y) < 1e-6)
                found = true;
        }
        check(found, "after a pan every icon stands the pan away");
    }
    // A zoom about a point keeps the data there under it.
    const gf::Point anchor{view.camera().width() * 0.3, view.camera().height() * 0.6};
    const map::PlanePoint data = view.camera().view_to_world(map::PlanePoint{anchor.x, anchor.y});
    view.ease_zoom_about(anchor, view.camera().scale() * 3.0);
    settle(view, now);
    const map::PlanePoint after = view.camera().world_to_view(data);
    check(near_modulo(after.x, anchor.x, view.camera().scale(), 1e-3) && std::fabs(after.y - anchor.y) < 1e-3,
          "an eased zoom keeps the anchor's data under the anchor");
}

void text_scale_checks(gf::Window &window, map::MapView &view, gf::FrameTime &now) {
    view.reset_view();
    const std::array<double, 5> scales{{1.0, 1.25, 1.5, 1.75, 2.0}};
    double last_digit = 0.0;
    for (const double scale : scales) {
        window.set_text_scale(scale);
        window.perform_layout();
        settle(view, now);
        check(view.camera().width() > 100.0 && view.camera().height() > 100.0, "the map keeps its size");
        check(view.icon_metrics().digit_width >= last_digit, "the cluster digits grow with the text scale");
        last_digit = view.icon_metrics().digit_width;
        for (const map::PlacedIcon &icon : view.placed_icons()) {
            if (icon.number == 0U)
                continue;
            const double half_width = icon.number_width / 2.0;
            const double half_height = view.icon_metrics().glyph_height / 2.0;
            check(std::sqrt(half_width * half_width + half_height * half_height) <= icon.radius + 0.5,
                  "a cluster's number fits its disc");
        }
        const std::optional<gf::Point> busiest = view.busiest_icon();
        check(busiest.has_value(), "the view shows a cluster");
        if (!busiest.has_value())
            continue;
        gf::PointerEvent press{};
        press.action = gf::PointerAction::down;
        press.button = gf::PointerButton::primary;
        press.position = *busiest;
        static_cast<void>(window.dispatch_pointer(press));
        press.action = gf::PointerAction::up;
        static_cast<void>(window.dispatch_pointer(press));
        check(view.fan().is_open(), "a click on a cluster opens its fan");
        settle(view, now);
        check(view.fan().text_fits(), "the fan's cards hold their text");
        view.fan().close();
        settle(view, now);
    }
    window.set_text_scale(1.0);
    window.perform_layout();
}

} // namespace

int main() {
    gf::ApplicationConfig config{};
    config.theme.base = gf::ThemeBase::windows_professional;
    const std::array<gf::ControlAnatomy, 2> controls{{map::MapView::map_anatomy(), map::FanOut::fan_anatomy()}};
    config.theme.controls = std::span<const gf::ControlAnatomy>(controls);
    gf::ApplicationCreateResult created = gf::Application::create(std::move(config));
    if (!created) {
        std::fputs("cannot create the application\n", stderr);
        return EXIT_FAILURE;
    }
    {
        std::shared_ptr<map::MapView> view = gf::make_control<map::MapView>(gf::StableId("map.view"));
        (*view).set_external_frames(true);
        gf::Window window(*created.application, view, gf::Size{900.0, 600.0});
        window.perform_layout();
        check((*view).loaded(), "the map loads");
        check((*view).drawn_tiles() > 0U, "the map draws tiles");
        gf::FrameTime now = gf::FrameClock::now();
        no_change_checks(window, *view, now);
        consistency_checks(*view, now);
        text_scale_checks(window, *view, now);
    }
    static_cast<void>(gf::Application::shutdown());
    if (failures != 0) {
        std::fprintf(stderr, "%d map view checks failed\n", failures);
        return EXIT_FAILURE;
    }
    std::puts("map view checks passed");
    return EXIT_SUCCESS;
}
