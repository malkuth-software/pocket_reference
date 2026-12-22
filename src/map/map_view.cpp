// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "map/map_view.hpp"

#include <gui_forms/engine/part_painting/part_painting.hpp>
#include <gui_forms/theme/stock_anatomies/stock_anatomies.hpp>
#include <gui_forms/types/painter/painter.hpp>
#include <gui_forms/typography/types/typography_types.hpp>

#include <stxlib/optional.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <utility>

namespace gf = gui_forms;

namespace pocket_reference::map {
namespace {

constexpr std::string_view ocean_part = "ocean";
constexpr std::array<gf::MarkerShape, region_count> region_shapes{{
    gf::MarkerShape::triangle_up,   // Africa
    gf::MarkerShape::square,        // the Americas
    gf::MarkerShape::diamond,       // Asia
    gf::MarkerShape::circle,        // Europe
    gf::MarkerShape::triangle_down, // Oceania
}};

struct AnatomyStorage final {
    std::vector<gf::PartDeclaration> parts;
    gf::ControlAnatomy anatomy{};
};

// The panel's parts, then the ocean the map lies on.
AnatomyStorage make_anatomy() {
    AnatomyStorage storage;
    const gf::ControlAnatomy *base = nullptr;
    for (const gf::ControlAnatomy &stock : gf::stock_control_anatomies()) {
        if (stock.control_id == "panel")
            base = &stock;
    }
    if (base != nullptr)
        storage.parts.assign((*base).parts.begin(), (*base).parts.end());
    gf::PartDeclaration ocean{};
    ocean.name = ocean_part;
    ocean.role = gf::PartRole::face;
    storage.parts.push_back(ocean);
    storage.anatomy.control_id = "map_view";
    storage.anatomy.parts = std::span<const gf::PartDeclaration>(storage.parts.data(), storage.parts.size());
    if (base != nullptr)
        storage.anatomy.states = (*base).states;
    return storage;
}

double milliseconds_between(gf::FrameTime from, gf::FrameTime to) noexcept {
    const std::chrono::duration<double, std::milli> elapsed = to - from;
    return elapsed.count();
}

gf::FontSpec cluster_font_spec() noexcept {
    gf::FontSpec font{};
    font.role = gf::FontRole::control;
    font.size = tuning::cluster_text_size;
    font.weight = 600U;
    return font;
}

void append_count(std::string &out, std::uint32_t count) { out.append(std::to_string(count)); }

void append_degrees(std::string &out, double value, char positive, char negative) {
    std::array<char, 32> buffer{};
    const int written = std::snprintf(buffer.data(), buffer.size(), "%.2f\xc2\xb0 %c", std::fabs(value),
                                      value >= 0.0 ? positive : negative);
    if (written > 0)
        out.append(buffer.data(), static_cast<std::size_t>(written));
}

// Capitals by name, for a fan's cards.
struct ByName final {
    std::span<const Capital> capitals{};
    [[nodiscard]] bool operator()(std::uint32_t left, std::uint32_t right) const noexcept {
        return capitals[left].name < capitals[right].name;
    }
};

bool rects_meet(double left, double top, double right, double bottom, double width, double height) noexcept {
    const bool meet = right >= 0.0 && bottom >= 0.0 && left <= width && top <= height;
    return meet;
}

} // namespace

// --- Construction ------------------------------------------------------------

MapView::MapView(gf::StableId id) : gf::Control(std::move(id)) {
    // A finger pans the map both ways and pinches it; a fling glides on
    // through the precise scrolls the window sends after the finger lifts.
    set_touch_action(gf::TouchAction::pan_x | gf::TouchAction::pan_y | gf::TouchAction::pinch_zoom);
    set_gesture_input(true);
    focusable = true;
    capitals_ = capitals();
    rebuild_places();
    order_.reserve(256U);
    placed_.reserve(512U);
}

void MapView::initialize_control_tree() {
    fan_ = gf::make_control<FanOut>(gf::StableId(std::string(stable_id().value()) + ".fan"));
    (*fan_).dock = gf::DockStyle::fill;
    (*fan_).set_listener(this);
    (*fan_).set_palette(palette_);
    add_child(fan_);
}

MapView::~MapView() {
    timer_.stop();
    if (fan_)
        (*fan_).set_listener(nullptr);
}

const gf::ControlAnatomy &MapView::map_anatomy() noexcept {
    static const AnatomyStorage storage = make_anatomy();
    return storage.anatomy;
}

const gf::ControlAnatomy &MapView::anatomy() const noexcept { return map_anatomy(); }

void MapView::set_palette(const MapPalette &palette) {
    if (palette == palette_)
        return;
    palette_ = palette;
    (*fan_).set_palette(palette);
    repaint();
}

void MapView::set_capitals(std::span<const Capital> table) {
    if (table.data() == capitals_.data() && table.size() == capitals_.size())
        return;
    capitals_ = table;
    (*fan_).close();
    hovered_.reset();
    rebuild_places();
    if (tiles_.built())
        lay_out_view();
}

void MapView::rebuild_places() {
    places_.clear();
    places_.reserve(capitals_.size());
    for (const Capital &capital : capitals_)
        places_.push_back(MapPlace{project_x(capital.longitude), project_y(capital.latitude), capital.region});
    build_cluster_tree(places_, tree_);
    layer_.reset();
    cut_scale_ = 0.0;
    settle_icons_ = true;
}

void MapView::set_external_frames(bool external) noexcept {
    external_frames_ = external;
    (*fan_).set_external_frames(external);
    if (external)
        timer_.stop();
}

double MapView::footprint() const noexcept {
    const double side = std::min(camera_.width(), camera_.height());
    return tuning::footprint_ratio * side;
}

// --- Layout ------------------------------------------------------------------

gf::Size MapView::measure(gf::Size available) { return available; }

void MapView::ensure_loaded() {
    if (load_tried_)
        return;
    load_tried_ = true;
    if (world_.load())
        tiles_.build(world_);
    if (!tiles_.built() && listener_ != nullptr)
        (*listener_).map_status(world_.note());
}

bool MapView::refresh_metrics() {
    const gf::FontSpec font = effective_font(cluster_font_spec());
    const gf::TextExtent digit = measure_text_extent_utf8("0", font);
    IconMetrics metrics{};
    metrics.digit_width = digit.logical_size.width;
    metrics.glyph_height = digit.ascent + digit.descent;
    const bool changed = metrics.digit_width != metrics_.digit_width ||
                         metrics.glyph_height != metrics_.glyph_height || font.size != cluster_font_.size ||
                         font.weight != cluster_font_.weight;
    cluster_font_ = font;
    metrics_ = metrics;
    cluster_baseline_ = (digit.ascent - digit.descent) / 2.0;
    return changed;
}

// The view's layout runs here when its size or its text scale changed;
// an arrange to the same size at the same scale changes nothing.
void MapView::arrange(gf::Rect final_bounds) {
    gf::Control::arrange(final_bounds);
    const double width = std::max(1.0, std::round(final_bounds.width));
    const double height = std::max(1.0, std::round(final_bounds.height));
    const bool resized = width != camera_.width() || height != camera_.height();
    const bool metrics_changed = refresh_metrics();
    if (!resized && !metrics_changed && load_tried_)
        return;
    if (resized) {
        camera_.set_size(width, height);
        settle_icons_ = true;
        zoom_goal_.reset();
        (*fan_).close();
    }
    if (metrics_changed)
        cut_scale_ = 0.0;
    ensure_loaded();
    lay_out_view();
}

// The one layout of a change: the level of detail, the tiles that meet the
// view in each world copy and their transforms, the graticule, the cut
// (when the scale or the digits changed) and the icons' places.
void MapView::lay_out_view() {
    ++layouts_;
    const double scale = camera_.scale();
    const double width = camera_.width();
    const double height = camera_.height();
    level_ = world_.choose_level(scale, tuning::simplify_units);
    drawn_.clear();
    const WorldCopies copies = camera_.copies();
    if (tiles_.built()) {
        const std::array<MapLayer, map_layer_count> order{{MapLayer::land, MapLayer::lakes, MapLayer::borders}};
        for (const MapLayer kind : order) {
            const std::vector<MapTile> &tiles = tiles_.layer(level_, kind).tiles;
            for (std::size_t copy = 0U; copy < copies.count; ++copy) {
                const int offset = copies.offsets[copy];
                for (std::size_t index = 0U; index < tiles.size(); ++index) {
                    const MapTile &tile = tiles[index];
                    const AxisMap map = camera_.tile_map(tile.origin, tile.units, offset);
                    const double left = map.xx * tile.reach.x + map.dx;
                    const double top = map.yy * tile.reach.y + map.dy;
                    const double right = left + map.xx * tile.reach.width;
                    const double bottom = top + map.yy * tile.reach.height;
                    if (rects_meet(left, top, right, bottom, width, height))
                        drawn_.push_back(DrawnTile{kind, static_cast<std::uint32_t>(index), map});
                }
            }
        }
    }
    // The graticule: meridians and parallels every graticule step, in the
    // view's units.
    graticule_.clear();
    const PlanePoint north = camera_.world_to_view(PlanePoint{0.0, 0.0});
    const PlanePoint south = camera_.world_to_view(PlanePoint{0.0, 1.0});
    const double top = std::max(0.0, north.y);
    const double bottom = std::min(height, south.y);
    const double step = tuning::graticule_step_degrees;
    for (std::size_t copy = 0U; copy < copies.count; ++copy) {
        const double offset = static_cast<double>(copies.offsets[copy]);
        for (double longitude = -180.0; longitude < 180.0; longitude += step) {
            const PlanePoint at = camera_.world_to_view(PlanePoint{project_x(longitude) + offset, 0.0});
            if (at.x >= 0.0 && at.x <= width)
                graticule_.push_back(gf::PaintSegment{gf::Point{at.x, top}, gf::Point{at.x, bottom}});
        }
    }
    for (double latitude = -75.0; latitude <= 75.0; latitude += step) {
        const PlanePoint at = camera_.world_to_view(PlanePoint{0.0, project_y(latitude)});
        if (at.y >= 0.0 && at.y <= height)
            graticule_.push_back(gf::PaintSegment{gf::Point{0.0, at.y}, gf::Point{width, at.y}});
    }
    // The icons: a new cut when the scale or the digits changed; the icons
    // glide to it unless the view jumped (a new size or a new table).
    bool gliding = false;
    if (scale != cut_scale_) {
        cut_icons(tree_, scale, footprint(), metrics_, next_cut_);
        const bool changed = layer_.set_cut(tree_, next_cut_, places_.size());
        cut_scale_ = scale;
        if (settle_icons_) {
            layer_.settle();
            settle_icons_ = false;
        } else if (changed) {
            gliding = true;
        }
    }
    place_icons();
    repaint();
    if (gliding)
        kick();
}

bool MapView::HoveredLast::operator()(const PlacedIcon &left, const PlacedIcon &right) const noexcept {
    const int left_rank = (left.live ? 1 : 0) + (left.hovered ? 2 : 0);
    const int right_rank = (right.live ? 1 : 0) + (right.hovered ? 2 : 0);
    return left_rank < right_rank;
}

// Every icon of every world copy that meets the view, in view units, in
// draw order: leaving icons first, the hovered one last.
void MapView::place_icons() {
    placed_.clear();
    const std::vector<IconEntry> &entries = layer_.entries();
    layer_.drawn(order_);
    const double size = footprint();
    const WorldCopies copies = camera_.copies();
    for (std::size_t copy = 0U; copy < copies.count; ++copy) {
        const double offset = static_cast<double>(copies.offsets[copy]);
        for (const std::uint32_t index : order_) {
            const IconEntry &entry = entries[index];
            const PlanePoint point = camera_.world_to_view(PlanePoint{entry.x + offset, entry.y});
            const bool hovered = hovered_.has_value() && *hovered_ == entry.summary.key;
            double radius = icon_radius(entry.summary, size, metrics_);
            if (hovered)
                radius *= tuning::hover_scale;
            if (point.x < -radius || point.y < -radius || point.x > camera_.width() + radius ||
                point.y > camera_.height() + radius) {
                continue;
            }
            PlacedIcon placed{};
            placed.entry = index;
            placed.x = point.x;
            placed.y = point.y;
            placed.radius = radius;
            placed.hovered = hovered;
            placed.live = entry.live;
            if (icon_kind(entry.summary) == IconKind::number) {
                placed.number = entry.summary.count;
                text_.clear();
                append_count(text_, placed.number);
                placed.number_width = measure_text_extent_utf8(text_, cluster_font_).logical_size.width;
            }
            placed_.push_back(placed);
        }
    }
    const HoveredLast hovered_last{};
    std::stable_sort(placed_.begin(), placed_.end(), hovered_last);
}

// --- Change ------------------------------------------------------------------

void MapView::repaint() {
    ++repaint_requests_;
    invalidate(gf::Dirty::paint);
}

gf::AnimationTickResult MapView::FrameTick::operator()(gf::FrameTime now) const {
    if (view == nullptr)
        return gf::AnimationTickResult::unchanged;
    const bool moving = (*view).advance(now);
    // Stopping inside a tick is safe: the timer applies a tick's result
    // only if its target neither started nor stopped it.
    if (!moving)
        (*view).timer_.stop();
    return gf::AnimationTickResult::damaged;
}

void MapView::kick() {
    moving_ = true;
    if (external_frames_ || timer_.started())
        return;
    last_frame_.reset();
    const FrameTick tick{this};
    timer_.start_every_frame(*this, tick);
}

void MapView::view_changed() {
    (*fan_).close();
    lay_out_view();
}

void MapView::pan_by(double dx, double dy) {
    if (dx == 0.0 && dy == 0.0)
        return;
    const MapCamera before = camera_;
    camera_.pan_by(dx, dy);
    if (zoom_goal_.has_value()) {
        (*zoom_goal_).anchor.x += dx;
        (*zoom_goal_).anchor.y += dy;
    }
    if (camera_ == before)
        return;
    view_changed();
}

void MapView::zoom_about(gf::Point point, double scale) {
    zoom_goal_.reset();
    const MapCamera before = camera_;
    camera_.zoom_about(PlanePoint{point.x, point.y}, scale);
    if (camera_ == before)
        return;
    view_changed();
}

void MapView::ease_zoom_about(gf::Point point, double scale) {
    const double goal = std::clamp(scale, camera_.minimum_scale(), std::max(camera_.minimum_scale(), camera_.maximum_scale()));
    if (goal == camera_.scale() && !zoom_goal_.has_value())
        return;
    zoom_goal_ = ZoomGoal{point, goal};
    (*fan_).close();
    kick();
}

void MapView::reset_view() {
    zoom_goal_.reset();
    const MapCamera before = camera_;
    const PlanePoint start{project_x(tuning::start_longitude), project_y(tuning::start_latitude)};
    camera_.look_at(start, tuning::world_units_at_zoom_zero * std::exp2(tuning::start_zoom));
    if (camera_ == before)
        return;
    settle_icons_ = true;
    view_changed();
}

// One frame: the zoom eases in log space about its anchor; the icons glide
// toward the cut. Each ease is per 60 Hz frame, scaled to the elapsed time.
bool MapView::advance(gf::FrameTime now) {
    double elapsed = tuning::frame_ms_60hz;
    if (last_frame_.has_value())
        elapsed = std::min(tuning::longest_step_ms, std::max(0.0, milliseconds_between(*last_frame_, now)));
    last_frame_ = now;
    bool zooming = false;
    if (zoom_goal_.has_value()) {
        const ZoomGoal goal = *zoom_goal_;
        const double ease = 1.0 - std::pow(1.0 - tuning::zoom_ease, elapsed / tuning::frame_ms_60hz);
        const double log_now = std::log(camera_.scale());
        const double log_goal = std::log(goal.scale);
        double next = goal.scale;
        if (std::fabs(log_goal - log_now) > 0.0005) {
            next = std::exp(log_now + (log_goal - log_now) * ease);
            zooming = true;
        } else {
            zoom_goal_.reset();
        }
        camera_.zoom_about(PlanePoint{goal.anchor.x, goal.anchor.y}, next);
        lay_out_view();
    }
    const bool gliding = layer_.update(elapsed, camera_.scale());
    place_icons();
    repaint();
    moving_ = zooming || gliding;
    if (!moving_)
        last_frame_.reset();
    return moving_;
}

// --- Input -------------------------------------------------------------------

std::optional<PlacedIcon> MapView::icon_at(gf::Point point) const noexcept {
    for (std::size_t rank = placed_.size(); rank > 0U; --rank) {
        const PlacedIcon &placed = placed_[rank - 1U];
        if (!placed.live)
            continue;
        const double dx = point.x - placed.x;
        const double dy = point.y - placed.y;
        const double reach = std::max(placed.radius, tuning::pick_minimum) + tuning::pick_slack;
        if (dx * dx + dy * dy <= reach * reach)
            return placed;
    }
    return std::nullopt;
}

std::optional<gf::Point> MapView::busiest_icon() const noexcept {
    std::optional<gf::Point> best{};
    std::uint32_t most = 0U;
    const std::vector<IconEntry> &entries = layer_.entries();
    for (const PlacedIcon &placed : placed_) {
        if (!placed.live || placed.entry >= entries.size())
            continue;
        const std::uint32_t count = entries[placed.entry].summary.count;
        if (count > most) {
            most = count;
            best = gf::Point{placed.x, placed.y};
        }
    }
    return best;
}

void MapView::describe(const ClusterSummary &summary, std::string &out) const {
    out.clear();
    if (summary.count == 1U && summary.first_place < capitals_.size()) {
        const Capital &capital = capitals_[summary.first_place];
        out.append(capital.name);
        out.append(", ");
        out.append(capital.country);
        return;
    }
    append_count(out, summary.count);
    out.append(" capitals:");
    bool first = true;
    for (std::size_t region = 0U; region < region_count; ++region) {
        if (summary.counts[region] == 0U)
            continue;
        out.append(first ? " " : ", ");
        first = false;
        append_count(out, summary.counts[region]);
        out.append(" in ");
        out.append(region_name(static_cast<Region>(region)));
    }
}

void MapView::set_hover(std::optional<PlacedIcon> placed) {
    std::optional<ClusterKey> key{};
    const std::vector<IconEntry> &entries = layer_.entries();
    if (placed.has_value() && (*placed).entry < entries.size())
        key = entries[(*placed).entry].summary.key;
    if (key == hovered_)
        return;
    hovered_ = key;
    cursor = stxlib::Optional<gf::CursorKind>::of(key.has_value() ? gf::CursorKind::hand : gf::CursorKind::arrow);
    text_.clear();
    if (key.has_value())
        describe(entries[(*placed).entry].summary, text_);
    // Empty text asks the owner for its default status.
    if (listener_ != nullptr)
        (*listener_).map_status(std::string_view(text_));
    place_icons();
    repaint();
}

// A click on an icon opens its fan where it was drawn, a card per capital
// in name order.
void MapView::activate(const PlacedIcon &placed) {
    const std::vector<IconEntry> &entries = layer_.entries();
    if (placed.entry >= entries.size())
        return;
    const IconEntry &entry = entries[placed.entry];
    if (entry.cut_icon < 0)
        return;
    members_.clear();
    icon_places(tree_, layer_.cut(), layer_.cut().icons[static_cast<std::size_t>(entry.cut_icon)], members_);
    const ByName by_name{capitals_};
    std::sort(members_.begin(), members_.end(), by_name);
    std::vector<FanCard> cards;
    cards.reserve(members_.size());
    for (const std::uint32_t member : members_) {
        if (member >= capitals_.size())
            continue;
        const Capital &capital = capitals_[member];
        FanCard card{};
        card.place = member;
        card.title = std::string(capital.name);
        card.lines[0] = std::string(capital.country);
        card.lines[1] = std::string(region_name(capital.region));
        append_degrees(card.lines[2], capital.latitude, 'N', 'S');
        card.lines[2].append(", ");
        append_degrees(card.lines[2], capital.longitude, 'E', 'W');
        card.line_count = 3U;
        card.region = capital.region;
        cards.push_back(std::move(card));
    }
    if (cards.empty())
        return;
    set_hover(std::nullopt);
    (*fan_).open(std::move(cards), gf::Point{placed.x, placed.y}, client_rectangle());
}

void MapView::on_mouse_down(gf::MouseEventArgs &arguments) {
    gf::Control::on_mouse_down(arguments);
    if (arguments.handled || arguments.button != gf::PointerButton::primary)
        return;
    drag_ = Drag{arguments.location, arguments.location, false};
    arguments.handled = true;
}

void MapView::on_mouse_move(gf::MouseEventArgs &arguments) {
    gf::Control::on_mouse_move(arguments);
    const gf::Point point = arguments.location;
    if (drag_.has_value()) {
        Drag &drag = *drag_;
        const double total_x = point.x - drag.start.x;
        const double total_y = point.y - drag.start.y;
        if (!drag.moved && total_x * total_x + total_y * total_y < tuning::drag_threshold_squared)
            return;
        const double dx = point.x - drag.last.x;
        const double dy = point.y - drag.last.y;
        drag.moved = true;
        drag.last = point;
        arguments.handled = true;
        zoom_goal_.reset();
        pan_by(dx, dy);
        return;
    }
    if ((*fan_).is_open())
        return;
    set_hover(icon_at(point));
}

void MapView::on_mouse_up(gf::MouseEventArgs &arguments) {
    gf::Control::on_mouse_up(arguments);
    if (!drag_.has_value())
        return;
    const Drag drag = *drag_;
    drag_.reset();
    if (drag.moved)
        return;
    const std::optional<PlacedIcon> placed = icon_at(arguments.location);
    if (placed.has_value())
        activate(*placed);
}

// A detented wheel zooms toward the pointer (with Ctrl, at the pinch rate:
// a host's pinch reported as Ctrl and the wheel); a precise scroll without
// Ctrl (a touchpad's two fingers, a touch pan, a fling's momentum) pans,
// the content following the fingers.
void MapView::apply_wheel(gf::Point location, gf::Point delta, gf::WheelDeltaUnit unit, gf::Modifier modifiers) {
    const bool pinch = gf::has_modifier(modifiers, gf::Modifier::control);
    if (unit == gf::WheelDeltaUnit::pixels && !pinch) {
        pan_by(delta.x, delta.y);
        return;
    }
    double travel = delta.y;
    if (unit == gf::WheelDeltaUnit::lines)
        travel *= tuning::units_per_wheel_line;
    if (travel == 0.0)
        return;
    const double per_100 = pinch ? tuning::pinch_wheel_zoom_per_100 : tuning::wheel_zoom_per_100;
    const double levels = travel / 100.0 * per_100;
    const double base = zoom_goal_.has_value() ? (*zoom_goal_).scale : camera_.scale();
    if (unit == gf::WheelDeltaUnit::pixels)
        zoom_about(location, camera_.scale() * std::exp2(levels));
    else
        ease_zoom_about(location, base * std::exp2(levels));
}

void MapView::on_mouse_wheel(gf::MouseEventArgs &arguments) {
    apply_wheel(arguments.location, arguments.wheel_delta, arguments.wheel_unit, arguments.modifiers);
    arguments.handled = true;
    gf::Control::on_mouse_wheel(arguments);
}

void MapView::on_mouse_double_click(gf::MouseEventArgs &arguments) {
    gf::Control::on_mouse_double_click(arguments);
    if (icon_at(arguments.location).has_value())
        return;
    const double base = zoom_goal_.has_value() ? (*zoom_goal_).scale : camera_.scale();
    ease_zoom_about(arguments.location, base * std::exp2(tuning::double_click_zoom));
    arguments.handled = true;
}

void MapView::on_mouse_leave() {
    gf::Control::on_mouse_leave();
    if (hovered_.has_value())
        set_hover(std::nullopt);
}

// A pinch zooms about its focal point and pans with it; a smart magnify (a
// two-finger double tap) zooms in as a double click does.
void MapView::on_gesture(gf::GestureEventArgs &arguments) {
    gf::Control::on_gesture(arguments);
    if (arguments.handled)
        return;
    if (arguments.kind == gf::GestureKind::magnify) {
        arguments.handled = true;
        if (arguments.gesture_phase == gf::GesturePhase::cancelled)
            return;
        if (arguments.scale > 0.0 && arguments.scale != 1.0)
            zoom_about(arguments.location, camera_.scale() * arguments.scale);
        pan_by(arguments.translation.x, arguments.translation.y);
        return;
    }
    if (arguments.kind == gf::GestureKind::smart_magnify) {
        arguments.handled = true;
        ease_zoom_about(arguments.location, camera_.scale() * std::exp2(tuning::double_click_zoom));
    }
}

void MapView::on_key_down(gf::KeyEventArgs &arguments) {
    gf::Control::on_key_down(arguments);
    if (arguments.handled || (*fan_).is_open())
        return;
    const std::uint32_t key = arguments.physical_key;
    const double step = tuning::key_pan_units;
    const gf::Point centre{camera_.width() / 2.0, camera_.height() / 2.0};
    const double base = zoom_goal_.has_value() ? (*zoom_goal_).scale : camera_.scale();
    arguments.handled = true;
    if (key == gf::PhysicalKey::left)
        pan_by(step, 0.0);
    else if (key == gf::PhysicalKey::right)
        pan_by(-step, 0.0);
    else if (key == gf::PhysicalKey::up)
        pan_by(0.0, step);
    else if (key == gf::PhysicalKey::down)
        pan_by(0.0, -step);
    else if (key == gf::PhysicalKey::equal || key == gf::PhysicalKey::keypad_plus)
        ease_zoom_about(centre, base * 2.0);
    else if (key == gf::PhysicalKey::minus || key == gf::PhysicalKey::keypad_minus)
        ease_zoom_about(centre, base / 2.0);
    else if (key == gf::PhysicalKey::home)
        reset_view();
    else
        arguments.handled = false;
}

gf::TouchDeclaration MapView::touch_declaration(gf::Point window_position) const {
    static_cast<void>(window_position);
    gf::TouchDeclaration declaration{};
    declaration.allows = touch_action();
    declaration.pans = gf::TouchAction::pan_x | gf::TouchAction::pan_y;
    const PlanePoint travel = camera_.travel();
    declaration.pan_position = gf::Point{travel.x, travel.y};
    return declaration;
}

gf::SemanticDescriptor MapView::semantic_descriptor() const {
    gf::SemanticDescriptor descriptor = gf::Control::semantic_descriptor();
    descriptor.role = gf::SemanticRole::group;
    descriptor.name = "World map";
    std::string value;
    append_count(value, static_cast<std::uint32_t>(capitals_.size()));
    value.append(" capitals in ");
    append_count(value, static_cast<std::uint32_t>(layer_.cut().icons.size()));
    value.append(" icons");
    descriptor.value = std::move(value);
    return descriptor;
}

// --- FanOutListener ------------------------------------------------------------

void MapView::fan_hovered(const FanCard &card) {
    if (listener_ == nullptr || card.place >= capitals_.size())
        return;
    const Capital &capital = capitals_[card.place];
    text_.clear();
    text_.append(capital.name);
    text_.append(", ");
    text_.append(capital.country);
    (*listener_).map_status(std::string_view(text_));
}

void MapView::fan_chosen(const FanCard &card) {
    if (listener_ != nullptr && card.place < capitals_.size())
        (*listener_).map_capital_chosen(card.place);
}

void MapView::fan_closed() {
    if (listener_ != nullptr)
        (*listener_).map_status(std::string_view{});
}

void MapView::fan_wheel(const FanWheel &wheel) { apply_wheel(wheel.location, wheel.delta, wheel.unit, wheel.modifiers); }

// --- Paint -------------------------------------------------------------------

// One tile drawn under its transform: its lines in tile units, their
// strokes divided by the transform's scale so they keep their width in
// view units.
void MapView::paint_tile(gf::Painter &painter, const DrawnTile &drawn) const {
    const MapTile &tile = tiles_.layer(level_, drawn.layer).tiles[drawn.tile];
    if (tile.path == nullptr || drawn.map.xx <= 0.0)
        return;
    const double unit = 1.0 / drawn.map.xx;
    const double pad = 2.0 * unit;
    gf::PaintTransformGroup group{};
    group.bounds = gf::Rect{tile.reach.x - pad, tile.reach.y - pad, tile.reach.width + 2.0 * pad,
                            tile.reach.height + 2.0 * pad};
    group.transform = gf::PaintTransform{drawn.map.xx, 0.0, 0.0, drawn.map.yy, drawn.map.dx, drawn.map.dy};
    painter.begin_transform(group);
    const gf::SharedPaintPath shared = tile.shared();
    gf::StrokeStyle edge{};
    edge.join = gf::StrokeJoin::round;
    if (drawn.layer == MapLayer::borders) {
        edge.color = palette_.border;
        edge.width = tuning::border_width * unit;
        painter.stroke_shared_path(shared, edge);
    } else {
        const bool land = drawn.layer == MapLayer::land;
        painter.fill_shared_path(shared, land ? palette_.land : palette_.lake, gf::PolygonFillRule::even_odd);
        edge.color = land ? palette_.land_edge : palette_.lake_edge;
        edge.width = tuning::coast_width * unit;
        painter.stroke_shared_path(shared, edge);
    }
    painter.end_transform();
}

// A capital: its region's marker. A cluster: a plain white disc with its
// count.
void MapView::paint_icon(gf::Painter &painter, const PlacedIcon &placed) const {
    const std::vector<IconEntry> &entries = layer_.entries();
    if (placed.entry >= entries.size())
        return;
    const IconEntry &entry = entries[placed.entry];
    const std::array<gf::Point, 1> centre{{gf::Point{placed.x, placed.y}}};
    gf::MarkerStyle marker{};
    marker.edge_width = tuning::marker_edge_width;
    if (placed.number == 0U) {
        const std::size_t region = region_index(entry.summary.region);
        marker.shape = region_shapes[region];
        marker.size = 2.0 * placed.radius;
        marker.fill = faded(palette_.regions[region], entry.alpha);
        marker.edge = faded(palette_.marker_edge, entry.alpha);
        painter.draw_markers(std::span<const gf::Point>(centre), marker);
        return;
    }
    marker.shape = gf::MarkerShape::circle;
    marker.size = 2.0 * placed.radius;
    marker.fill = faded(palette_.cluster, entry.alpha);
    marker.edge = faded(palette_.cluster_edge, entry.alpha);
    painter.draw_markers(std::span<const gf::Point>(centre), marker);
    std::array<char, 16> number{};
    const int written = std::snprintf(number.data(), number.size(), "%u", static_cast<unsigned int>(placed.number));
    if (written <= 0)
        return;
    const std::string_view text(number.data(), static_cast<std::size_t>(written));
    const gf::Point origin{placed.x - placed.number_width / 2.0, placed.y + cluster_baseline_};
    painter.draw_text_utf8(origin, text, cluster_font_, faded(palette_.cluster_text, entry.alpha));
}

// Paint replays the last layout: the ocean, the tiles, the graticule and
// the icons. Nothing is laid out here.
void MapView::on_paint(gf::Painter &painter, gf::Rect local_damage) {
    static_cast<void>(local_damage);
    timer_.note_painted();
    const gf::Rect bounds = client_rectangle();
    gf::PartPaint ocean{};
    ocean.family = gf::ControlVisualRole::panel;
    ocean.role = gf::PartRole::face;
    ocean.bounds = bounds;
    ocean.corner_radius.set(0.0);
    ocean.key.set(gf::PartKey{ocean_part, {}, {}});
    gf::paint_part(painter, *this, ocean);
    painter.save();
    painter.clip_rect(bounds);
    for (const DrawnTile &drawn : drawn_) {
        if (drawn.layer != MapLayer::borders)
            paint_tile(painter, drawn);
    }
    if (!graticule_.empty()) {
        gf::StrokeStyle line{};
        line.color = palette_.graticule;
        line.width = tuning::graticule_width;
        painter.stroke_segments(std::span<const gf::PaintSegment>(graticule_), line);
    }
    for (const DrawnTile &drawn : drawn_) {
        if (drawn.layer == MapLayer::borders)
            paint_tile(painter, drawn);
    }
    for (const PlacedIcon &placed : placed_)
        paint_icon(painter, placed);
    painter.restore();
}

} // namespace pocket_reference::map
