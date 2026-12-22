// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "map/fan_out.hpp"

#include <gui_forms/engine/part_painting/part_painting.hpp>
#include <gui_forms/surface_root/surface_root.hpp>
#include <gui_forms/theme/stock_anatomies/stock_anatomies.hpp>
#include <gui_forms/types/painter/painter.hpp>
#include <gui_forms/typography/types/typography_types.hpp>

#include <stxlib/optional.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <numbers>
#include <span>
#include <string_view>
#include <utility>

namespace gf = gui_forms;

namespace pocket_reference::map {
namespace {

constexpr std::size_t part_count = 3U;
constexpr std::array<std::string_view, part_count> part_names{{"card", "card_title", "card_text"}};
constexpr std::array<gf::PartRole, part_count> part_roles{{gf::PartRole::face, gf::PartRole::label, gf::PartRole::label}};
constexpr std::array<gf::AnatomyState, 1> card_states{{gf::AnatomyState::hot}};
constexpr std::string_view ellipsis = "\xe2\x80\xa6";
// The text's room inside a card: the inset at the strip's end and half of
// it at the other.
constexpr double text_room = tuning::card_width - 1.5 * tuning::card_text_inset;

// The anatomy: the panel's parts, then the fan's.
struct AnatomyStorage final {
    std::vector<gf::PartDeclaration> parts;
    gf::ControlAnatomy anatomy{};
};

AnatomyStorage make_anatomy() {
    AnatomyStorage storage;
    const gf::ControlAnatomy *base = nullptr;
    for (const gf::ControlAnatomy &stock : gf::stock_control_anatomies()) {
        if (stock.control_id == "panel")
            base = &stock;
    }
    if (base != nullptr)
        storage.parts.assign((*base).parts.begin(), (*base).parts.end());
    for (std::size_t index = 0U; index < part_count; ++index) {
        gf::PartDeclaration declaration{};
        declaration.name = part_names[index];
        declaration.role = part_roles[index];
        if (index == 0U)
            declaration.states = std::span<const gf::AnatomyState>(card_states);
        storage.parts.push_back(declaration);
    }
    storage.anatomy.control_id = "fan_out";
    storage.anatomy.parts = std::span<const gf::PartDeclaration>(storage.parts.data(), storage.parts.size());
    if (base != nullptr)
        storage.anatomy.states = (*base).states;
    return storage;
}

double milliseconds_between(gf::FrameTime from, gf::FrameTime to) noexcept {
    const std::chrono::duration<double, std::milli> elapsed = to - from;
    return elapsed.count();
}

std::size_t clamp_index(double value, std::size_t count) noexcept {
    if (count == 0U)
        return 0U;
    const double rounded = std::floor(value + 0.5);
    const double clamped = std::clamp(rounded, 0.0, static_cast<double>(count - 1U));
    return static_cast<std::size_t>(clamped);
}

gf::FontSpec font_of(double size, std::uint16_t weight) noexcept {
    gf::FontSpec font{};
    font.role = gf::FontRole::control;
    font.size = size;
    font.weight = weight;
    return font;
}

// Where `text`'s code points start, and its end.
void code_point_ends(std::string_view text, std::vector<std::size_t> &ends) {
    ends.clear();
    for (std::size_t index = 1U; index < text.size(); ++index) {
        const unsigned char byte = static_cast<unsigned char>(text[index]);
        if ((byte & 0xc0U) != 0x80U)
            ends.push_back(index);
    }
    ends.push_back(text.size());
}

} // namespace

FanOut::FanOut(gf::StableId stable_id) : gf::Control(std::move(stable_id)) {
    // A finger on the open fan turns the dial as the pointer does: no pan,
    // no pinch (the map's declaration is intersected with this one).
    set_touch_action(gf::TouchAction::none);
    path_.reserve(64U, 256U);
    order_.reserve(256U);
}

FanOut::~FanOut() { timer_.stop(); }

const gf::ControlAnatomy &FanOut::fan_anatomy() noexcept {
    static const AnatomyStorage storage = make_anatomy();
    return storage.anatomy;
}

const gf::ControlAnatomy &FanOut::anatomy() const noexcept { return fan_anatomy(); }

void FanOut::set_palette(const MapPalette &palette) {
    if (palette == palette_)
        return;
    palette_ = palette;
    if (!slots_.empty())
        repaint();
}

void FanOut::set_external_frames(bool external) noexcept {
    external_frames_ = external;
    if (external)
        timer_.stop();
}

std::optional<CardPlace> FanOut::card_place(std::size_t index) const noexcept {
    if (index >= slots_.size())
        return std::nullopt;
    return slots_[index];
}

// --- Layout ----------------------------------------------------------------

FanOut::CardFonts FanOut::current_fonts() const {
    CardFonts fonts{};
    fonts.title = effective_font(font_of(tuning::card_title_size, 600U));
    fonts.text = effective_font(font_of(tuning::card_text_size, 400U));
    const gf::TextExtent title = measure_text_extent_utf8("Ag", fonts.title);
    const gf::TextExtent text = measure_text_extent_utf8("Ag", fonts.text);
    fonts.title_ascent = title.ascent;
    fonts.title_height = title.ascent + title.descent + title.line_gap;
    fonts.text_ascent = text.ascent;
    fonts.text_height = text.ascent + text.descent + text.line_gap;
    fonts.text_scale = effective_text_scale();
    return fonts;
}

// `text` whole when it fits `room`, else its longest prefix (whole code
// points, trailing spaces dropped) that leaves room for an ellipsis, with
// the ellipsis.
std::string FanOut::fitted(std::string_view text, const gf::FontSpec &font, double room) const {
    if (measure_text_extent_utf8(text, font).logical_size.width <= room)
        return std::string(text);
    std::vector<std::size_t> ends;
    code_point_ends(text, ends);
    std::size_t low = 0U;
    std::size_t high = ends.size();
    std::string trial;
    while (low < high) {
        const std::size_t middle = (low + high + 1U) / 2U;
        trial.assign(text.substr(0U, ends[middle - 1U]));
        trial.append(ellipsis);
        if (measure_text_extent_utf8(trial, font).logical_size.width <= room)
            low = middle;
        else
            high = middle - 1U;
    }
    std::string kept(text.substr(0U, low > 0U ? ends[low - 1U] : 0U));
    while (!kept.empty() && kept.back() == ' ')
        kept.pop_back();
    kept.append(ellipsis);
    return kept;
}

bool FanOut::lay_out_cards() {
    const CardFonts fonts = current_fonts();
    const bool same_fonts = fonts.text_scale == fonts_.text_scale && fonts.title_height == fonts_.title_height &&
                            fonts.text_height == fonts_.text_height && texts_.size() == cards_.size();
    if (same_fonts)
        return false;
    fonts_ = fonts;
    texts_.resize(cards_.size());
    std::size_t most_lines = 0U;
    for (std::size_t index = 0U; index < cards_.size(); ++index) {
        const FanCard &card = cards_[index];
        CardText &text = texts_[index];
        text.title = fitted(card.title, fonts_.title, text_room);
        text.line_count = std::min(card.line_count, tuning::card_detail_lines);
        for (std::size_t line = 0U; line < text.line_count; ++line)
            text.lines[line] = fitted(card.lines[line], fonts_.text, text_room);
        most_lines = std::max(most_lines, text.line_count);
    }
    const double height =
        2.0 * tuning::card_pad_y + fonts_.title_height + static_cast<double>(most_lines) * fonts_.text_height;
    const CardSize size{tuning::card_width, height};
    // The dial is laid out again for the new card size; the card in the
    // reading slot stays the one there, its slot at that card's height.
    geometry_ = fan_layout(cards_.size(), size, PlanePoint{anchor_.x, anchor_.y},
                           PlaneRect{visible_.x, visible_.y, visible_.width, visible_.height});
    slot_goal_y_ = fan_height_of(geometry_, focus_goal_);
    return true;
}

bool FanOut::text_fits() const {
    const CardFonts fonts = current_fonts();
    const double room = text_room + 0.5;
    for (std::size_t index = 0U; index < texts_.size(); ++index) {
        const CardText &text = texts_[index];
        if (measure_text_extent_utf8(text.title, fonts.title).logical_size.width > room)
            return false;
        for (std::size_t line = 0U; line < text.line_count; ++line) {
            if (measure_text_extent_utf8(text.lines[line], fonts.text).logical_size.width > room)
                return false;
        }
        const double needed =
            2.0 * tuning::card_pad_y + fonts.title_height + static_cast<double>(text.line_count) * fonts.text_height;
        if (needed > geometry_.card.height + 0.5)
            return false;
    }
    return true;
}

gf::Size FanOut::measure(gf::Size available) { return available; }

void FanOut::arrange(gf::Rect final_bounds) {
    gf::Control::arrange(final_bounds);
    // The text scale is read where layout runs: a changed scale lays the
    // open cards out again, once.
    if (!cards_.empty() && lay_out_cards())
        kick();
}

// --- Opening and closing -----------------------------------------------------

void FanOut::open(std::vector<FanCard> cards, gf::Point anchor, gf::Rect visible) {
    if (cards.empty())
        return;
    cards_ = std::move(cards);
    texts_.clear();
    anchor_ = anchor;
    visible_ = visible;
    open_ = true;
    closing_ = false;
    focus_ = 0.0;
    focus_goal_ = 0.0;
    front_ = 0U;
    fonts_ = CardFonts{};
    static_cast<void>(lay_out_cards());
    slot_goal_y_ = geometry_.pivot.y;
    slots_.resize(cards_.size());
    for (std::size_t index = 0U; index < cards_.size(); ++index) {
        const CardPlace target = fan_target_of(geometry_, focus_, index);
        slots_[index] = CardPlace{anchor.x, anchor.y, target.rotation, tuning::card_open_from, 0.0};
    }
    focusable = true;
    const gf::BorrowedPointer<gf::SurfaceRoot> root = attached_surface_root();
    if (root)
        static_cast<void>((*root).request_focus(shared_from_this()));
    if (listener_ != nullptr)
        (*listener_).fan_hovered(cards_[0]);
    kick();
}

void FanOut::close() {
    if (!open_)
        return;
    open_ = false;
    closing_ = true;
    focusable = false;
    if (listener_ != nullptr)
        (*listener_).fan_closed();
    kick();
}

void FanOut::set_front(std::size_t index) {
    if (front_.has_value() && *front_ == index)
        return;
    front_ = index;
    if (listener_ != nullptr)
        (*listener_).fan_hovered(cards_[index]);
}

// --- Motion ------------------------------------------------------------------

// One frame: the focus follows its goal, the reading card is updated, and
// each card eases to its place (the opening and closing glide).
bool FanOut::step(double elapsed_ms) {
    const double follow = 1.0 - std::exp(-std::max(0.0, tuning::fan_follow_rate) * elapsed_ms / 1000.0);
    focus_ += (focus_goal_ - focus_) * follow;
    geometry_.pivot.y += (slot_goal_y_ - geometry_.pivot.y) * follow;
    bool moving = std::fabs(focus_goal_ - focus_) > 0.001 || std::fabs(slot_goal_y_ - geometry_.pivot.y) > 0.05;
    if (!moving) {
        focus_ = focus_goal_;
        geometry_.pivot.y = slot_goal_y_;
    }
    if (!closing_ && !cards_.empty())
        set_front(clamp_index(focus_, cards_.size()));
    const double steps = elapsed_ms / tuning::frame_ms_60hz;
    const double ease = 1.0 - std::pow(1.0 - tuning::card_ease, steps);
    for (std::size_t index = 0U; index < slots_.size(); ++index) {
        CardPlace &slot = slots_[index];
        CardPlace target{};
        if (closing_)
            target = CardPlace{anchor_.x, anchor_.y, slot.rotation, tuning::card_open_from, 0.0};
        else
            target = fan_target_of(geometry_, focus_, index);
        slot.x += (target.x - slot.x) * ease;
        slot.y += (target.y - slot.y) * ease;
        slot.rotation += (target.rotation - slot.rotation) * ease;
        slot.scale += (target.scale - slot.scale) * ease;
        slot.alpha += (target.alpha - slot.alpha) * ease;
        const bool resting = std::fabs(target.x - slot.x) <= 0.2 && std::fabs(target.y - slot.y) <= 0.2 &&
                             std::fabs(target.rotation - slot.rotation) <= 0.001 &&
                             std::fabs(target.scale - slot.scale) <= 0.002 &&
                             std::fabs(target.alpha - slot.alpha) <= 0.01;
        if (resting)
            slot = target;
        else
            moving = true;
    }
    if (closing_ && !moving) {
        closing_ = false;
        slots_.clear();
        cards_.clear();
        texts_.clear();
        front_.reset();
    }
    return moving;
}

gf::AnimationTickResult FanOut::FrameTick::operator()(gf::FrameTime now) const {
    if (fan == nullptr)
        return gf::AnimationTickResult::unchanged;
    const bool moving = (*fan).advance(now);
    // Stopping inside a tick is safe: the timer applies a tick's result
    // only if its target neither started nor stopped it.
    if (!moving)
        (*fan).timer_.stop();
    return gf::AnimationTickResult::damaged;
}

void FanOut::repaint() {
    ++repaint_requests_;
    invalidate(gf::Dirty::paint);
}

void FanOut::kick() {
    repaint();
    moving_ = true;
    if (external_frames_ || timer_.started())
        return;
    last_frame_.reset();
    const FrameTick tick{this};
    timer_.start_every_frame(*this, tick);
}

bool FanOut::advance(gf::FrameTime now) {
    double elapsed = tuning::frame_ms_60hz;
    if (last_frame_.has_value())
        elapsed = std::min(tuning::longest_step_ms, std::max(0.0, milliseconds_between(*last_frame_, now)));
    last_frame_ = now;
    moving_ = step(elapsed);
    repaint();
    if (!moving_)
        last_frame_.reset();
    return moving_;
}

// --- Input -------------------------------------------------------------------

// The card whose drawn rectangle holds the point, topmost first.
std::optional<std::size_t> FanOut::card_at(gf::Point point) {
    fan_draw_order(slots_.size(), focus_, order_);
    for (std::size_t rank = order_.size(); rank > 0U; --rank) {
        const std::uint32_t index = order_[rank - 1U];
        const CardPlace &slot = slots_[index];
        if (slot.alpha <= 0.05)
            continue;
        if (card_contains(geometry_, slot, PlanePoint{point.x, point.y}))
            return index;
    }
    return std::nullopt;
}

// In the island the slot follows the pointer's height through the band and
// the focus follows the band's curve; leaving the island leaves the fan
// where it is.
void FanOut::on_mouse_move(gf::MouseEventArgs &arguments) {
    gf::Control::on_mouse_move(arguments);
    if (!open_)
        return;
    const PlanePoint point{arguments.location.x, arguments.location.y};
    if (!fan_island_contains(geometry_, point))
        return;
    const FanBand &band = geometry_.band;
    const double y = std::clamp(point.y, band.centre - band.half, band.centre + band.half);
    const double goal = fan_focus_at(geometry_, y);
    arguments.handled = true;
    if (goal == focus_goal_ && y == slot_goal_y_)
        return;
    focus_goal_ = goal;
    slot_goal_y_ = y;
    kick();
}

// The card under the pointer is chosen; a click in the island on no card
// does nothing; elsewhere closes.
void FanOut::on_mouse_down(gf::MouseEventArgs &arguments) {
    gf::Control::on_mouse_down(arguments);
    if (!open_)
        return;
    arguments.handled = true;
    const std::optional<std::size_t> index = card_at(arguments.location);
    if (index.has_value()) {
        if (listener_ != nullptr)
            (*listener_).fan_chosen(cards_[*index]);
        return;
    }
    if (fan_island_contains(geometry_, PlanePoint{arguments.location.x, arguments.location.y}))
        return;
    close();
}

void FanOut::on_mouse_wheel(gf::MouseEventArgs &arguments) {
    if (open_ && listener_ != nullptr) {
        const FanWheel wheel{arguments.location, arguments.wheel_delta, arguments.wheel_unit, arguments.modifiers};
        arguments.handled = true;
        (*listener_).fan_wheel(wheel);
    }
    gf::Control::on_mouse_wheel(arguments);
}

void FanOut::on_key_down(gf::KeyEventArgs &arguments) {
    gf::Control::on_key_down(arguments);
    if (arguments.handled || !open_)
        return;
    const std::uint32_t key = arguments.physical_key;
    if (key == gf::PhysicalKey::escape) {
        arguments.handled = true;
        close();
        return;
    }
    const bool forward = key == gf::PhysicalKey::down || key == gf::PhysicalKey::right;
    const bool back = key == gf::PhysicalKey::up || key == gf::PhysicalKey::left;
    if (forward || back) {
        arguments.handled = true;
        const double step_by = forward ? 1.0 : -1.0;
        const std::size_t index = clamp_index(std::floor(focus_goal_ + 0.5) + step_by, cards_.size());
        focus_goal_ = static_cast<double>(index);
        slot_goal_y_ = fan_height_of(geometry_, focus_goal_);
        kick();
        return;
    }
    if (key == gf::PhysicalKey::enter && front_.has_value()) {
        arguments.handled = true;
        if (listener_ != nullptr)
            (*listener_).fan_chosen(cards_[*front_]);
    }
}

bool FanOut::hit_test_local(gf::Point local_point) const {
    static_cast<void>(local_point);
    return open_;
}

gf::SemanticDescriptor FanOut::semantic_descriptor() const {
    gf::SemanticDescriptor descriptor = gf::Control::semantic_descriptor();
    descriptor.role = gf::SemanticRole::group;
    descriptor.name = "Capitals here";
    if (open_ && front_.has_value() && *front_ < cards_.size())
        descriptor.value = cards_[*front_].title;
    return descriptor;
}

// --- Paint -------------------------------------------------------------------

void FanOut::on_paint(gf::Painter &painter, gf::Rect local_damage) {
    static_cast<void>(local_damage);
    timer_.note_painted();
    if (slots_.empty())
        return;
    paint_track(painter);
    fan_draw_order(slots_.size(), focus_, order_);
    for (const std::uint32_t index : order_)
        paint_card(painter, index);
}

// A path along the arc from `from` to `to` (arc lengths from the reading
// slot), `inset` units toward the pivot.
void FanOut::trace_arc(double from, double to, double inset) {
    path_.clear();
    const double curvature = std::clamp(tuning::fan_curvature, 0.0, 1.0);
    if (curvature < 1e-3) {
        const ArcPoint top = fan_on_arc(geometry_, from, inset);
        const ArcPoint bottom = fan_on_arc(geometry_, to, inset);
        path_.move_to(gf::Point{top.x, top.y});
        path_.line_to(gf::Point{bottom.x, bottom.y});
        return;
    }
    const double bent = geometry_.slot_radius / curvature;
    const gf::Point centre{geometry_.pivot.x + geometry_.slot_radius - bent, geometry_.pivot.y};
    const double radius = std::max(1.0, bent - inset);
    const double degrees_per_radian = 180.0 / std::numbers::pi;
    // Clockwise on the y-down surface, as PaintPath::arc_to's positive
    // sweep is.
    path_.arc_to(centre, gf::Size{radius, radius}, from / bent * degrees_per_radian,
                 (to - from) / bent * degrees_per_radian);
}

// The fixed track over the window and the thumb sliding along it.
void FanOut::paint_track(gf::Painter &painter) {
    const std::size_t front = front_.has_value() ? std::min(*front_, slots_.size() - 1U) : 0U;
    const double alpha = slots_[front].alpha;
    if (alpha <= 0.01)
        return;
    const double half = fan_window_half(geometry_);
    const double inset = geometry_.card.width / 2.0 + tuning::fan_track_gap;
    const FanThumb thumb = fan_thumb(geometry_, focus_);
    gf::StrokeStyle track{};
    track.color = faded(palette_.track, alpha);
    track.width = tuning::fan_track_width;
    track.cap = gf::StrokeCap::round;
    trace_arc(-half, half, inset);
    painter.stroke_path(path_.view(), track);
    gf::StrokeStyle slider = track;
    slider.color = faded(palette_.thumb, alpha);
    slider.width = tuning::fan_thumb_width;
    trace_arc(thumb.middle - thumb.half, thumb.middle + thumb.half, inset);
    painter.stroke_path(path_.view(), slider);
}

void FanOut::paint_text(gf::Painter &painter, Part part, const gf::FontSpec &font, std::string_view text,
                        gf::Point baseline, double width) const {
    if (text.empty())
        return;
    gf::PartPaint label{};
    label.family = gf::ControlVisualRole::card;
    label.role = gf::PartRole::label;
    label.font = font;
    label.text = gf::lend_paint_text(text);
    label.key.set(gf::PartKey{part_names[static_cast<std::size_t>(part)], {}, {}});
    gf::paint_text_part_at(painter, *this, label, baseline, width);
}

// A landscape card along its spoke, its region strip at the inner end,
// drawn level in its own coordinates (its centre at 0, 0) inside a
// transform group that turns and scales it into place. A card south of the
// slot lies under its northern neighbour, so its title goes on its bottom
// edge; north of the slot, and in it, on top.
void FanOut::paint_card(gf::Painter &painter, std::size_t index) {
    const CardPlace &slot = slots_[index];
    if (slot.alpha <= 0.01 || index >= texts_.size())
        return;
    const FanCard &card = cards_[index];
    const CardText &text = texts_[index];
    const double w = geometry_.card.width;
    const double h = geometry_.card.height;
    const bool front = front_.has_value() && *front_ == index;
    const bool title_at_bottom = !front && static_cast<double>(index) > focus_;
    gf::PaintTransformGroup turned{};
    turned.bounds = gf::Rect{-w / 2.0 - 2.0, -h / 2.0 - 2.0, w + 4.0, h + 4.0};
    const double cosine = std::cos(slot.rotation) * slot.scale;
    const double sine = std::sin(slot.rotation) * slot.scale;
    turned.transform = gf::PaintTransform{cosine, sine, -sine, cosine, slot.x, slot.y};
    const bool fading = slot.alpha < 0.99;
    if (fading) {
        gf::PaintGroup group{};
        group.bounds = gf::transformed_paint_bounds(turned.transform, turned.bounds);
        group.opacity = slot.alpha;
        painter.begin_group(group);
    }
    painter.begin_transform(turned);
    const gf::Rect face{-w / 2.0, -h / 2.0, w, h};
    gf::PartPaint card_face{};
    card_face.family = gf::ControlVisualRole::card;
    card_face.role = gf::PartRole::face;
    card_face.bounds = face;
    card_face.corner_radius.set(tuning::card_radius);
    if (front)
        card_face.states.insert(gf::AnatomyState::hot);
    card_face.key.set(gf::PartKey{part_names[static_cast<std::size_t>(Part::card)], {}, {}});
    gf::paint_part(painter, *this, card_face);
    painter.fill_rounded_rect_corners(gf::Rect{face.x, face.y, tuning::card_strip, h},
                                      gf::PaintCornerRadii{tuning::card_radius, 0.0, 0.0, tuning::card_radius},
                                      palette_.regions[region_index(card.region)]);
    const double left = face.x + tuning::card_text_inset;
    const double top = face.y + tuning::card_pad_y;
    double lines_top = top + fonts_.title_height;
    double title_top = top;
    if (title_at_bottom) {
        lines_top = top;
        title_top = top + static_cast<double>(text.line_count) * fonts_.text_height;
    }
    paint_text(painter, Part::card_title, fonts_.title, text.title, gf::Point{left, title_top + fonts_.title_ascent},
               text_room);
    for (std::size_t line = 0U; line < text.line_count; ++line) {
        const double baseline = lines_top + static_cast<double>(line) * fonts_.text_height + fonts_.text_ascent;
        paint_text(painter, Part::card_text, fonts_.text, text.lines[line], gf::Point{left, baseline}, text_room);
    }
    painter.end_transform();
    if (fading)
        painter.end_group();
}

} // namespace pocket_reference::map
