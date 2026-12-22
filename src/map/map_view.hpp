// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
// MapView: Pocket Reference's map page, a GUI.Forms control over stx_map.
// It draws the built-in world map (land, lakes and Natural Earth's default
// borders, Web Mercator, wrapped east and west, at four levels of detail)
// and the capitals as icons: each region its own marker, nearby capitals
// joined into plain numbered discs that split as the view zooms in. A
// click on an icon opens its fan (FanOut, a child control over the map)
// with a card per capital.
//
// Input: a drag pans; the wheel zooms toward the pointer (Ctrl with the
// wheel at the pinch rate); a precise scroll (a touchpad's two fingers, a
// touch pan and its fling) pans; a touchpad's or touch screen's pinch
// zooms about its focal point; double click zooms in; the arrow keys pan,
// + and - zoom, Home goes back to the start. A touch-screen finger may pan
// both ways and pinch (Control::set_touch_action: pan_x | pan_y |
// pinch_zoom), and the view reports where its panning stands
// (touch_declaration), so a fling glides until it stops or meets the
// world's top or bottom.
//
// Retained: the map's lines are cut into tiles of shared paths once
// (MapTiles), and every change of view, data or text scale lays out the
// view once (lay_out_view: the level of detail, the visible tiles and
// their transforms, the graticule, the icon cut and the icons' places);
// paint only replays that layout. Nothing repaints without a change: a
// pointer move that changes no hover, a wheel of no travel, an arrange to
// the same size or a palette or table already in force asks for nothing.
// While a zoom eases or icons glide between cuts, an AnimationTimer ticks
// on the window's display-paced frames and stops when everything rests.
//
// The colours of the cartography are content (MapPalette); the ocean is
// the theme's part map-view::part(ocean).
//
// The listener and the capitals table are borrowed: both outlive the
// view's use of them.

#include "map/capitals.hpp"
#include "map/clusters.hpp"
#include "map/fan_out.hpp"
#include "map/map_camera.hpp"
#include "map/map_palette.hpp"
#include "map/map_tiles.hpp"
#include "map/world_map.hpp"

#include <gui_forms/anatomy.hpp>
#include <gui_forms/animation/animation_timer/animation_timer.hpp>
#include <gui_forms/control.hpp>
#include <gui_forms/events/gesture_events/gesture_events.hpp>
#include <gui_forms/events/input_events/input_events.hpp>
#include <gui_forms/events/key_events/key_events.hpp>
#include <gui_forms/events/mouse_events/mouse_events.hpp>
#include <gui_forms/types/paint_marks/paint_marks.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pocket_reference::map {

// What the map tells its owner, on the UI thread. Borrowed.
class MapViewListener {
public:
    virtual ~MapViewListener() = default;
    // The status text: what the pointer is over, or empty for the owner's
    // default. Borrowed for the call.
    virtual void map_status(std::string_view text) = 0;
    // A capital was chosen on its card (its index in the table).
    virtual void map_capital_chosen(std::size_t capital) = 0;
};

// One icon as the last layout placed it, in the view's coordinates.
struct PlacedIcon final {
    std::uint32_t entry{};
    double x{};
    double y{};
    double radius{};
    // A numbered disc's count and its width in the cluster font.
    std::uint32_t number{};
    double number_width{};
    bool hovered{};
    bool live{};
};

class MapView final : public gui_forms::Control, private FanOutListener {
public:
    static constexpr bool initialize_tree_after_construction = true;
    explicit MapView(gui_forms::StableId id);
    ~MapView() override;
    // Makes the fan-out layer: add_child needs a shared owner, so it is made
    // after construction (make_control).
    void initialize_control_tree();
    MapView(const MapView &) = delete;
    MapView &operator=(const MapView &) = delete;

    // The anatomy, for ApplicationThemeConfig::controls.
    [[nodiscard]] static const gui_forms::ControlAnatomy &map_anatomy() noexcept;
    [[nodiscard]] const gui_forms::ControlAnatomy &anatomy() const noexcept override;

    void set_listener(MapViewListener *listener) noexcept { listener_ = listener; }
    void set_palette(const MapPalette &palette);
    [[nodiscard]] const MapPalette &palette() const & noexcept { return palette_; }
    const MapPalette &palette() const && = delete;
    // The capitals shown (borrowed; the built-in table by default). The
    // same table again changes nothing.
    void set_capitals(std::span<const Capital> capitals);

    // Moves the view at once: everything drawn moves by (dx, dy).
    void pan_by(double dx, double dy);
    // Zooms at once to `scale` (view units per world) about `point`.
    void zoom_about(gui_forms::Point point, double scale);
    // Zooms toward `scale` about `point`, eased.
    void ease_zoom_about(gui_forms::Point point, double scale);
    // Back to the start: the whole of the default view.
    void reset_view();

    // One frame at `now`: the zoom eases and the icons glide. True while
    // anything still moves.
    bool advance(gui_forms::FrameTime now);
    // Tests step the view (and its fan) themselves instead of the timers.
    void set_external_frames(bool external) noexcept;
    // A zoom eases or icons glide (the timer runs, or a step is owed).
    [[nodiscard]] bool animating() const noexcept { return moving_ || timer_.started(); }

    [[nodiscard]] const MapCamera &camera() const & noexcept { return camera_; }
    const MapCamera &camera() const && = delete;
    [[nodiscard]] const IconLayer &icon_layer() const & noexcept { return layer_; }
    const IconLayer &icon_layer() const && = delete;
    [[nodiscard]] std::span<const PlacedIcon> placed_icons() const & noexcept { return placed_; }
    std::span<const PlacedIcon> placed_icons() const && = delete;
    [[nodiscard]] const IconMetrics &icon_metrics() const noexcept { return metrics_; }
    [[nodiscard]] double footprint() const noexcept;
    [[nodiscard]] std::size_t level() const noexcept { return level_; }
    [[nodiscard]] std::size_t drawn_tiles() const noexcept { return drawn_.size(); }
    [[nodiscard]] FanOut &fan() const noexcept { return *fan_; }
    [[nodiscard]] bool loaded() const noexcept { return tiles_.built(); }
    // What the view counted, for tests: the repaints it asked for and the
    // layouts it ran.
    [[nodiscard]] std::uint64_t repaint_requests() const noexcept { return repaint_requests_; }
    [[nodiscard]] std::uint64_t layouts() const noexcept { return layouts_; }
    // Where the icon with the most capitals was last placed, if any.
    [[nodiscard]] std::optional<gui_forms::Point> busiest_icon() const noexcept;

    [[nodiscard]] gui_forms::TouchDeclaration touch_declaration(gui_forms::Point window_position) const override;

protected:
    [[nodiscard]] gui_forms::Size measure(gui_forms::Size available) override;
    void arrange(gui_forms::Rect final_bounds) override;
    void on_paint(gui_forms::Painter &painter, gui_forms::Rect local_damage) override;
    void on_mouse_down(gui_forms::MouseEventArgs &arguments) override;
    void on_mouse_move(gui_forms::MouseEventArgs &arguments) override;
    void on_mouse_up(gui_forms::MouseEventArgs &arguments) override;
    void on_mouse_wheel(gui_forms::MouseEventArgs &arguments) override;
    void on_mouse_double_click(gui_forms::MouseEventArgs &arguments) override;
    void on_mouse_leave() override;
    void on_gesture(gui_forms::GestureEventArgs &arguments) override;
    void on_key_down(gui_forms::KeyEventArgs &arguments) override;
    [[nodiscard]] gui_forms::SemanticDescriptor semantic_descriptor() const override;

private:
    // A zoom easing about a fixed view point.
    struct ZoomGoal final {
        gui_forms::Point anchor{};
        double scale{};
    };
    struct Drag final {
        gui_forms::Point start{};
        gui_forms::Point last{};
        bool moved{};
    };
    // One tile to draw: which layer, which tile, and its transform.
    struct DrawnTile final {
        MapLayer layer{MapLayer::land};
        std::uint32_t tile{};
        AxisMap map{};
    };
    // The AnimationTimer's target: a named function object with the view.
    struct FrameTick final {
        MapView *view{};
        gui_forms::AnimationTickResult operator()(gui_forms::FrameTime now) const;
    };
    // Lower first: leaving icons, then live ones, the hovered one last.
    struct HoveredLast final {
        [[nodiscard]] bool operator()(const PlacedIcon &left, const PlacedIcon &right) const noexcept;
    };

    // Loads the map and the tiles, once, the first time the view has a size.
    void ensure_loaded();
    void rebuild_places();
    // Reads the fonts in force; true when the cluster digits measure
    // differently from the last layout's.
    bool refresh_metrics();
    // The one layout of a change (header comment), then a repaint.
    void lay_out_view();
    void place_icons();
    void repaint();
    void kick();
    // A pan or a zoom: the fan closes, the view is laid out again.
    void view_changed();
    void apply_wheel(gui_forms::Point location, gui_forms::Point delta, gui_forms::WheelDeltaUnit unit,
                     gui_forms::Modifier modifiers);
    [[nodiscard]] std::optional<PlacedIcon> icon_at(gui_forms::Point point) const noexcept;
    void set_hover(std::optional<PlacedIcon> placed);
    void activate(const PlacedIcon &placed);
    void describe(const ClusterSummary &summary, std::string &out) const;
    void paint_tile(gui_forms::Painter &painter, const DrawnTile &drawn) const;
    void paint_icon(gui_forms::Painter &painter, const PlacedIcon &placed) const;

    // FanOutListener
    void fan_hovered(const FanCard &card) override;
    void fan_chosen(const FanCard &card) override;
    void fan_closed() override;
    void fan_wheel(const FanWheel &wheel) override;

    MapViewListener *listener_{};
    MapPalette palette_{paper_palette()};
    std::span<const Capital> capitals_{};
    WorldMap world_{};
    MapTiles tiles_{};
    std::vector<MapPlace> places_{};
    ClusterTree tree_{};
    ClusterCut next_cut_{};
    IconLayer layer_{};
    IconMetrics metrics_{};
    gui_forms::FontSpec cluster_font_{};
    double cluster_baseline_{};
    double cut_scale_{};
    MapCamera camera_{};
    std::optional<ZoomGoal> zoom_goal_{};
    std::optional<Drag> drag_{};
    std::optional<ClusterKey> hovered_{};
    std::size_t level_{};
    bool load_tried_{};
    bool settle_icons_{true};
    bool moving_{};
    bool external_frames_{};
    std::optional<gui_forms::FrameTime> last_frame_{};
    std::uint64_t repaint_requests_{};
    std::uint64_t layouts_{};
    gui_forms::AnimationTimer timer_{};
    std::shared_ptr<FanOut> fan_{};
    // The layout paint replays.
    std::vector<DrawnTile> drawn_{};
    std::vector<gui_forms::PaintSegment> graticule_{};
    std::vector<PlacedIcon> placed_{};
    // Working storage, reused.
    std::vector<std::uint32_t> order_{};
    std::vector<std::uint32_t> members_{};
    std::string text_{};
};

} // namespace pocket_reference::map
