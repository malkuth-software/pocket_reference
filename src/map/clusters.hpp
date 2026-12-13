// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
// Clustering by zoom. The places are merged once, at load, into a tree:
// each step joins the two nearest centroids (world units). At a scale the
// icons are a cut of that tree: a node splits only where its two
// children's icons, drawn at their own sizes, keep clear of each other by
// tuning::icon_gap; any two icons of the cut that still overlap (from
// different branches, or across the date line) are joined into one. So no
// two icons overlap at rest. Icons change only through IconLayer's timed
// transition: a split's parts glide out of the old icon, a merge's parts
// glide into the new one and fade.
//
// A single place is drawn as its region's marker; a cluster as one plain
// disc numbered with its count.
//
// Storage: the tree holds its nodes by index (children are indices, never
// pointers) and lists its leaves so that every node's places are one
// contiguous range of leaf_order. A cut's icon names its places as a list
// of tree nodes ("segments"), since a join of two icons is not a tree node.

#include "map/capitals.hpp"
#include "map/map_plane.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace pocket_reference::map {

// One place the map shows, in world units.
struct MapPlace final {
    double x{};
    double y{};
    Region region{Region::africa};
};

// A place set's identity: equal sets give equal keys (the count, and the
// xor and the wrapping sum of the places' fixed hashes), so a join made
// again at another frame is the same icon.
struct ClusterKey final {
    std::uint32_t count{};
    std::uint32_t hash_xor{};
    std::uint32_t hash_sum{};

    friend bool operator==(const ClusterKey &left, const ClusterKey &right) noexcept {
        return left.count == right.count && left.hash_xor == right.hash_xor && left.hash_sum == right.hash_sum;
    }
};

struct ClusterKeyHash final {
    [[nodiscard]] std::size_t operator()(const ClusterKey &key) const noexcept;
};

// The fixed 32-bit hash of the place loaded `id`-th (0-based).
[[nodiscard]] std::uint32_t place_hash(std::uint32_t id) noexcept;

// What an icon shows of a place set.
struct ClusterSummary final {
    double x{};
    double y{};
    std::array<std::uint32_t, region_count> counts{};
    std::uint32_t count{};
    ClusterKey key{};
    // The set's first place, in concatenation order.
    std::uint32_t first_place{};
    // The region most of its places are in (the first such, in region
    // order, on a tie).
    Region region{Region::africa};
};

enum class IconKind : std::uint8_t { marker, number };

[[nodiscard]] IconKind icon_kind(const ClusterSummary &summary) noexcept;

// The cluster number's measured glyphs in the cluster font, at the text
// scale in force; the view measures them when its fonts change.
struct IconMetrics final {
    double digit_width{7.0};
    double glyph_height{11.0};
};

// An icon's drawn radius for a footprint, both in view units.
[[nodiscard]] double icon_radius(const ClusterSummary &summary, double footprint,
                                 const IconMetrics &metrics) noexcept;

struct ClusterNode final {
    ClusterSummary summary{};
    // World distance its children joined at (kept monotone up the tree).
    double merge{};
    // Children (tree node indices), -1 for a leaf.
    std::array<std::int32_t, 2> children{{-1, -1}};
    // Its places: leaf_order[leaf_first .. leaf_first + leaf_count).
    std::uint32_t leaf_first{};
    std::uint32_t leaf_count{};
};

struct ClusterTree final {
    std::vector<ClusterNode> nodes{};
    // Place indices, each tree node's places contiguous.
    std::vector<std::uint32_t> leaf_order{};
    std::int32_t root{-1};
};

// Builds the tree over `places` (cleared first): O(n^2) through
// nearest-neighbour bookkeeping.
void build_cluster_tree(const std::vector<MapPlace> &places, ClusterTree &tree);

struct ClusterIcon final {
    ClusterSummary summary{};
    // Its places: the leaves of tree nodes
    // segments[segment_first .. segment_first + segment_count).
    std::uint32_t segment_first{};
    std::uint32_t segment_count{};
};

// One cut: its icons and their segment lists. Reused from change to change.
struct ClusterCut final {
    std::vector<ClusterIcon> icons{};
    std::vector<std::uint32_t> segments{};
    // Working storage of cut_icons.
    std::vector<std::int32_t> stack{};
};

// The icons at `scale` (view units per world) for `footprint` (view
// units), no two overlapping, into `cut` (cleared first). The whole world,
// so the result depends on the scale only.
void cut_icons(const ClusterTree &tree, double scale, double footprint, const IconMetrics &metrics, ClusterCut &cut);

// Whether two icons overlap at `scale` (the shorter way round the world).
[[nodiscard]] bool icons_overlap(const ClusterSummary &a, const ClusterSummary &b, double scale, double footprint,
                                 const IconMetrics &metrics) noexcept;

// Appends `icon`'s places (indices) to `out`, in concatenation order.
void icon_places(const ClusterTree &tree, const ClusterCut &cut, const ClusterIcon &icon,
                 std::vector<std::uint32_t> &out);

// -- the drawn icons and their transitions ------------------------------------

struct IconEntry final {
    ClusterSummary summary{};
    // Its icon in the layer's current cut while live; -1 while leaving.
    std::int32_t cut_icon{-1};
    double x{};
    double y{};
    double alpha{};
    double goal_x{};
    double goal_y{};
    bool live{};
};

// The drawn icons, by key, in insertion order. Each is in the current cut
// (live) or leaving. update() eases every entry toward its goal at
// tuning::icon_transition_rate per second (exponential, frame-rate
// independent) and says whether anything still moves. At rest the entries
// are exactly the cut, each once.
class IconLayer final {
public:
    // Takes `next` as the current cut (swapping storage with it, so `next`
    // gets the previous cut's storage back for reuse) and starts the
    // transitions it needs. Returns whether the cut's icons changed.
    // `place_count` sizes the owner tables.
    bool set_cut(const ClusterTree &tree, ClusterCut &next, std::size_t place_count);
    // Every entry at its goal at once; leaving ones gone.
    void settle();
    // Eases every entry; true while anything still moves (more than 0.05
    // view units at `scale` units per world, or 0.01 in opacity).
    [[nodiscard]] bool update(double elapsed_ms, double scale);
    // The entries to draw, leaving ones first, as indices into entries().
    void drawn(std::vector<std::uint32_t> &order) const;
    // Forgets every entry and the current cut (a new place list).
    void reset();

    [[nodiscard]] const std::vector<IconEntry> &entries() const & noexcept { return entries_; }
    const std::vector<IconEntry> &entries() const && = delete;
    [[nodiscard]] const ClusterCut &cut() const & noexcept { return current_; }
    const ClusterCut &cut() const && = delete;

private:
    void index_entries();
    void remove_dead();

    std::vector<IconEntry> entries_{};
    ClusterCut current_{};
    // Key to entry index; rebuilt whenever entries move.
    std::unordered_map<ClusterKey, std::uint32_t, ClusterKeyHash> by_key_{};
    // Per place: its live entry (owner) and its new icon (target), -1 for
    // none. Working storage of set_cut.
    std::vector<std::int32_t> owner_{};
    std::vector<std::int32_t> target_{};
    std::vector<std::uint32_t> places_scratch_{};
    std::vector<std::uint8_t> dead_{};
};

} // namespace pocket_reference::map
