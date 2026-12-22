// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
// FanOut: the fan-out, its own control over the map. When a cluster is
// clicked the map opens it with the cluster's places as cards; the cards
// lie on a dial (fan_geometry.hpp) whose reading slot, east of the pivot,
// holds the level card. Moving the pointer down the island turns the dial;
// a click on a card chooses it; Escape, or a click outside the island,
// closes the fan; a wheel over it goes to the map.
//
// It draws in GUI.Forms' painter's transform groups: each card is laid out
// once, level and unscaled, in its own coordinates, and drawn turned and
// scaled about its centre, its face and text as parts of the fan_out
// anatomy (the theme styles fan-out::part(card), part(card-title) and
// part(card-text)); a fading card is drawn in a paint group of its opacity.
//
// Retained: the cards' text is fitted and their height laid out when the
// fan opens and when the text scale changes, never while it moves; while
// the dial turns or the cards glide, an AnimationTimer ticks on the
// window's display-paced frames and stops when everything rests, so a
// resting fan paints nothing.
//
// The listener is borrowed: the map, which owns the fan, outlives its use.

#include "map/capitals.hpp"
#include "map/fan_geometry.hpp"
#include "map/map_palette.hpp"

#include <gui_forms/anatomy.hpp>
#include <gui_forms/animation/animation_timer/animation_timer.hpp>
#include <gui_forms/control.hpp>
#include <gui_forms/events/key_events/key_events.hpp>
#include <gui_forms/events/mouse_events/mouse_events.hpp>
#include <gui_forms/types/paint_path/paint_path.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pocket_reference::map {

// One card: the place it stands for, its title and up to
// tuning::card_detail_lines lines.
struct FanCard final {
    std::uint32_t place{};
    std::string title{};
    std::array<std::string, tuning::card_detail_lines> lines{};
    std::size_t line_count{};
    Region region{Region::africa};
};

// A wheel step over the fan, for the map.
struct FanWheel final {
    gui_forms::Point location{};
    gui_forms::Point delta{};
    gui_forms::WheelDeltaUnit unit{gui_forms::WheelDeltaUnit::lines};
    gui_forms::Modifier modifiers{gui_forms::Modifier::none};
};

// What the fan tells the map, on the UI thread.
class FanOutListener {
public:
    virtual ~FanOutListener() = default;
    // The card in the reading slot changed (the first when the fan opens).
    virtual void fan_hovered(const FanCard &card) = 0;
    // A card was clicked, or Enter pressed on the reading card.
    virtual void fan_chosen(const FanCard &card) = 0;
    // The fan closed (Escape, a click outside the island, or close()).
    virtual void fan_closed() = 0;
    // A wheel step over the open fan.
    virtual void fan_wheel(const FanWheel &wheel) = 0;
};

class FanOut final : public gui_forms::Control {
public:
    explicit FanOut(gui_forms::StableId stable_id);
    ~FanOut() override;
    FanOut(const FanOut &) = delete;
    FanOut &operator=(const FanOut &) = delete;

    // The anatomy, for ApplicationThemeConfig::controls.
    [[nodiscard]] static const gui_forms::ControlAnatomy &fan_anatomy() noexcept;
    [[nodiscard]] const gui_forms::ControlAnatomy &anatomy() const noexcept override;

    void set_listener(FanOutListener *listener) noexcept { listener_ = listener; }
    // The dial's and the strips' colours (copied).
    void set_palette(const MapPalette &palette);

    // Opens with `cards` (at least one) from `anchor` within `visible`, both
    // in the fan's coordinates.
    void open(std::vector<FanCard> cards, gui_forms::Point anchor, gui_forms::Rect visible);
    void close();
    [[nodiscard]] bool is_open() const noexcept { return open_; }

    // One frame at `now`: the focus and the slot follow their goals and each
    // card eases to its place. True while anything moves.
    bool advance(gui_forms::FrameTime now);
    // Tests step the fan themselves (advance) instead of its timer.
    void set_external_frames(bool external) noexcept;
    // The timer is running, or a step is owed.
    [[nodiscard]] bool animating() const noexcept { return moving_ || timer_.started(); }

    [[nodiscard]] const FanGeometry &geometry() const & noexcept { return geometry_; }
    const FanGeometry &geometry() const && = delete;
    [[nodiscard]] std::size_t card_count() const noexcept { return cards_.size(); }
    [[nodiscard]] std::optional<std::size_t> front() const noexcept { return front_; }
    [[nodiscard]] std::optional<CardPlace> card_place(std::size_t index) const noexcept;
    [[nodiscard]] CardSize card_size() const noexcept { return geometry_.card; }
    // Whether every card's fitted text, measured now in the fonts in force,
    // lies inside its card: the check of the cards' layout at a text scale.
    [[nodiscard]] bool text_fits() const;
    // Repaints the fan asked for (its invalidations), for tests.
    [[nodiscard]] std::uint64_t repaint_requests() const noexcept { return repaint_requests_; }

protected:
    [[nodiscard]] gui_forms::Size measure(gui_forms::Size available) override;
    void arrange(gui_forms::Rect final_bounds) override;
    void on_paint(gui_forms::Painter &painter, gui_forms::Rect local_damage) override;
    void on_mouse_down(gui_forms::MouseEventArgs &arguments) override;
    void on_mouse_move(gui_forms::MouseEventArgs &arguments) override;
    void on_mouse_wheel(gui_forms::MouseEventArgs &arguments) override;
    void on_key_down(gui_forms::KeyEventArgs &arguments) override;
    [[nodiscard]] bool hit_test_local(gui_forms::Point local_point) const override;
    [[nodiscard]] gui_forms::SemanticDescriptor semantic_descriptor() const override;

private:
    // A part of the anatomy, by its index in the part names.
    enum class Part : std::uint8_t { card, card_title, card_text };
    // One card's text, fitted to the card's room in the fonts of the
    // layout.
    struct CardText final {
        std::string title{};
        std::array<std::string, tuning::card_detail_lines> lines{};
        std::size_t line_count{};
    };
    // The fonts and line metrics the cards were laid out in.
    struct CardFonts final {
        gui_forms::FontSpec title{};
        gui_forms::FontSpec text{};
        double title_ascent{};
        double title_height{};
        double text_ascent{};
        double text_height{};
        double text_scale{};
    };
    // The AnimationTimer's target: a named function object with the fan.
    struct FrameTick final {
        FanOut *fan{};
        gui_forms::AnimationTickResult operator()(gui_forms::FrameTime now) const;
    };

    bool step(double elapsed_ms);
    void kick();
    void repaint();
    void set_front(std::size_t index);
    [[nodiscard]] std::optional<std::size_t> card_at(gui_forms::Point point);
    // Lays the cards out in the fonts in force (their text and height);
    // false when nothing changed.
    bool lay_out_cards();
    [[nodiscard]] CardFonts current_fonts() const;
    [[nodiscard]] std::string fitted(std::string_view text, const gui_forms::FontSpec &font, double room) const;
    void paint_track(gui_forms::Painter &painter);
    void trace_arc(double from, double to, double inset);
    void paint_card(gui_forms::Painter &painter, std::size_t index);
    void paint_text(gui_forms::Painter &painter, Part part, const gui_forms::FontSpec &font, std::string_view text,
                    gui_forms::Point baseline, double width) const;

    FanOutListener *listener_{};
    MapPalette palette_{paper_palette()};
    std::vector<FanCard> cards_{};
    std::vector<CardText> texts_{};
    std::vector<CardPlace> slots_{};
    CardFonts fonts_{};
    gui_forms::Point anchor_{};
    gui_forms::Rect visible_{};
    FanGeometry geometry_{};
    double slot_goal_y_{};
    double focus_{};
    double focus_goal_{};
    std::optional<std::size_t> front_{};
    bool open_{};
    bool closing_{};
    bool moving_{};
    bool external_frames_{};
    std::optional<gui_forms::FrameTime> last_frame_{};
    std::uint64_t repaint_requests_{};
    gui_forms::AnimationTimer timer_{};
    // Drawing buffers, reused.
    gui_forms::PaintPath path_{};
    std::vector<std::uint32_t> order_{};
};

} // namespace pocket_reference::map
