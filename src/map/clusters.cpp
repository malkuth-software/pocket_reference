// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "map/clusters.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace pocket_reference::map {
namespace {

std::uint32_t mix32(std::uint32_t value) noexcept {
    std::uint32_t n = value;
    n = (n ^ 61U) ^ (n >> 16U);
    n = n * 9U;
    n ^= n >> 4U;
    n = n * 0x27d4eb2dU;
    n ^= n >> 15U;
    return n;
}

// The region most of the counted places are in; the first on a tie.
Region dominant_region(const std::array<std::uint32_t, region_count> &counts) noexcept {
    std::size_t best = 0U;
    for (std::size_t index = 1U; index < region_count; ++index) {
        if (counts[index] > counts[best])
            best = index;
    }
    return static_cast<Region>(best);
}

ClusterSummary leaf_summary(const MapPlace &place, std::uint32_t index) noexcept {
    ClusterSummary summary{};
    summary.x = place.x;
    summary.y = place.y;
    summary.counts[region_index(place.region)] = 1U;
    summary.count = 1U;
    const std::uint32_t hash = place_hash(index);
    summary.key = ClusterKey{1U, hash, hash};
    summary.first_place = index;
    summary.region = place.region;
    return summary;
}

// The summary of a's places followed by b's, placed at (x, y).
ClusterSummary joined_summary(const ClusterSummary &a, const ClusterSummary &b, double x, double y) noexcept {
    ClusterSummary summary{};
    summary.x = x;
    summary.y = y;
    for (std::size_t index = 0U; index < region_count; ++index)
        summary.counts[index] = a.counts[index] + b.counts[index];
    summary.count = a.count + b.count;
    summary.key = ClusterKey{summary.count, a.key.hash_xor ^ b.key.hash_xor, a.key.hash_sum + b.key.hash_sum};
    summary.first_place = a.first_place;
    summary.region = dominant_region(summary.counts);
    return summary;
}

double node_distance(const ClusterSummary &a, const ClusterSummary &b) noexcept {
    const double dx = a.x - b.x;
    const double dy = a.y - b.y;
    const double distance = std::sqrt(dx * dx + dy * dy);
    return distance;
}

std::size_t decimal_digits(std::uint32_t value) noexcept {
    std::size_t digits = 1U;
    std::uint32_t rest = value;
    while (rest >= 10U) {
        rest /= 10U;
        ++digits;
    }
    return digits;
}

// The half extent of a cluster's number: its box's half diagonal.
double number_half_diagonal(std::uint32_t shown, const IconMetrics &metrics) noexcept {
    const double width = static_cast<double>(decimal_digits(shown)) * metrics.digit_width;
    const double height = metrics.glyph_height;
    const double half = std::hypot(width / 2.0, height / 2.0);
    return half;
}

// Two icons joined into one at their weighted centroid (the near way
// round), its segments a's then b's appended to the cut's list.
ClusterIcon join_icons(const ClusterIcon &a, const ClusterIcon &b, std::vector<std::uint32_t> &segments) {
    const double count_a = static_cast<double>(a.summary.count);
    const double count_b = static_cast<double>(b.summary.count);
    const double total = count_a + count_b;
    const double b_x = a.summary.x - wrapped_dx(a.summary.x, b.summary.x);
    double x = (a.summary.x * count_a + b_x * count_b) / total;
    x -= std::floor(x);
    const double y = (a.summary.y * count_a + b.summary.y * count_b) / total;
    ClusterIcon joined{};
    joined.summary = joined_summary(a.summary, b.summary, x, y);
    joined.segment_first = static_cast<std::uint32_t>(segments.size());
    joined.segment_count = a.segment_count + b.segment_count;
    // Appending may move the list: copy by index, never through a span.
    for (std::uint32_t index = 0U; index < a.segment_count; ++index)
        segments.push_back(segments[a.segment_first + index]);
    for (std::uint32_t index = 0U; index < b.segment_count; ++index)
        segments.push_back(segments[b.segment_first + index]);
    return joined;
}

// The nearest other active node of an active slot, for build_cluster_tree:
// a named function object over the bookkeeping it updates.
struct NearestRefresh final {
    const std::vector<ClusterNode> &nodes;
    const std::vector<std::int32_t> &active;
    std::vector<std::int32_t> &nearest;
    std::vector<double> &nearest_distance;

    void operator()(std::size_t slot) const {
        nearest[slot] = -1;
        nearest_distance[slot] = std::numeric_limits<double>::infinity();
        if (active[slot] < 0)
            return;
        const ClusterSummary &here = nodes[static_cast<std::size_t>(active[slot])].summary;
        for (std::size_t other = 0U; other < active.size(); ++other) {
            if (other == slot || active[other] < 0)
                continue;
            const double distance = node_distance(here, nodes[static_cast<std::size_t>(active[other])].summary);
            if (distance < nearest_distance[slot]) {
                nearest_distance[slot] = distance;
                nearest[slot] = static_cast<std::int32_t>(other);
            }
        }
    }
};

} // namespace

std::size_t ClusterKeyHash::operator()(const ClusterKey &key) const noexcept {
    const std::uint64_t mixed = (static_cast<std::uint64_t>(key.hash_xor) << 32U) ^ key.hash_sum ^
                                (static_cast<std::uint64_t>(key.count) * 0x9e3779b97f4a7c15ULL);
    return static_cast<std::size_t>(mixed);
}

std::uint32_t place_hash(std::uint32_t id) noexcept {
    const std::uint32_t hash = mix32((id + 1U) * 2654435761U);
    return hash;
}

IconKind icon_kind(const ClusterSummary &summary) noexcept {
    if (summary.count == 1U)
        return IconKind::marker;
    return IconKind::number;
}

double icon_radius(const ClusterSummary &summary, double footprint, const IconMetrics &metrics) noexcept {
    const double marker = std::max(tuning::minimum_marker_radius, footprint * tuning::marker_share);
    if (icon_kind(summary) == IconKind::marker)
        return marker;
    const double shown = std::max(2.0, static_cast<double>(summary.count));
    const double grown = std::min(footprint * (tuning::marker_share + tuning::cluster_growth * std::log2(shown)),
                                  footprint * tuning::cluster_max_share);
    const double fit = number_half_diagonal(summary.count, metrics) + tuning::cluster_text_pad;
    const double radius = std::max({marker, grown, fit});
    return radius;
}

void build_cluster_tree(const std::vector<MapPlace> &places, ClusterTree &tree) {
    tree.nodes.clear();
    tree.leaf_order.clear();
    tree.root = -1;
    const std::size_t count = places.size();
    if (count == 0U)
        return;
    tree.nodes.reserve(2U * count - 1U);
    for (std::size_t index = 0U; index < count; ++index) {
        ClusterNode leaf{};
        leaf.summary = leaf_summary(places[index], static_cast<std::uint32_t>(index));
        tree.nodes.push_back(leaf);
    }
    std::vector<std::int32_t> active(count);
    for (std::size_t index = 0U; index < count; ++index)
        active[index] = static_cast<std::int32_t>(index);
    const double infinity = std::numeric_limits<double>::infinity();
    std::vector<std::int32_t> nearest(count, -1);
    std::vector<double> nearest_distance(count, infinity);
    const NearestRefresh refresh_slot{tree.nodes, active, nearest, nearest_distance};
    for (std::size_t slot = 0U; slot < count; ++slot)
        refresh_slot(slot);
    std::size_t remaining = count;
    while (remaining > 1U) {
        std::ptrdiff_t best = -1;
        for (std::size_t slot = 0U; slot < count; ++slot) {
            if (active[slot] < 0 || nearest[slot] < 0)
                continue;
            if (best < 0 || nearest_distance[slot] < nearest_distance[static_cast<std::size_t>(best)])
                best = static_cast<std::ptrdiff_t>(slot);
        }
        if (best < 0)
            break;
        const std::size_t best_slot = static_cast<std::size_t>(best);
        const std::size_t other_slot = static_cast<std::size_t>(nearest[best_slot]);
        const std::size_t a_index = static_cast<std::size_t>(active[best_slot]);
        const std::size_t b_index = static_cast<std::size_t>(active[other_slot]);
        const ClusterNode a = tree.nodes[a_index];
        const ClusterNode b = tree.nodes[b_index];
        const double weight_a = static_cast<double>(a.summary.count);
        const double weight_b = static_cast<double>(b.summary.count);
        const double total = weight_a + weight_b;
        const double x = (a.summary.x * weight_a + b.summary.x * weight_b) / total;
        const double y = (a.summary.y * weight_a + b.summary.y * weight_b) / total;
        ClusterNode joined{};
        joined.summary = joined_summary(a.summary, b.summary, x, y);
        // Kept monotone, so cutting the tree at one distance is consistent.
        joined.merge = std::max({nearest_distance[best_slot], a.merge, b.merge});
        joined.children = {{static_cast<std::int32_t>(a_index), static_cast<std::int32_t>(b_index)}};
        const std::int32_t joined_index = static_cast<std::int32_t>(tree.nodes.size());
        tree.nodes.push_back(joined);
        active[best_slot] = joined_index;
        active[other_slot] = -1;
        --remaining;
        refresh_slot(best_slot);
        nearest[other_slot] = -1;
        nearest_distance[other_slot] = infinity;
        const ClusterSummary &joined_here = tree.nodes[static_cast<std::size_t>(joined_index)].summary;
        for (std::size_t slot = 0U; slot < count; ++slot) {
            if (active[slot] < 0 || slot == best_slot)
                continue;
            if (nearest[slot] == static_cast<std::int32_t>(best_slot) ||
                nearest[slot] == static_cast<std::int32_t>(other_slot)) {
                refresh_slot(slot);
                continue;
            }
            const double distance =
                node_distance(tree.nodes[static_cast<std::size_t>(active[slot])].summary, joined_here);
            if (distance < nearest_distance[slot]) {
                nearest_distance[slot] = distance;
                nearest[slot] = static_cast<std::int32_t>(best_slot);
            }
        }
    }
    for (std::size_t slot = 0U; slot < count; ++slot) {
        if (active[slot] >= 0) {
            tree.root = active[slot];
            break;
        }
    }
    // Leaf ranges, top-down with an explicit stack (the tree's depth is
    // bounded by its node count, which the stack's storage holds): a
    // node's places are its first child's, then its second's.
    tree.leaf_order.assign(count, 0U);
    std::vector<std::int32_t> stack{};
    stack.reserve(64U);
    tree.nodes[static_cast<std::size_t>(tree.root)].leaf_first = 0U;
    stack.push_back(tree.root);
    while (!stack.empty()) {
        const std::size_t index = static_cast<std::size_t>(stack.back());
        stack.pop_back();
        ClusterNode &node = tree.nodes[index];
        node.leaf_count = node.summary.count;
        if (node.children[0] < 0) {
            tree.leaf_order[node.leaf_first] = static_cast<std::uint32_t>(index);
            continue;
        }
        ClusterNode &first = tree.nodes[static_cast<std::size_t>(node.children[0])];
        ClusterNode &second = tree.nodes[static_cast<std::size_t>(node.children[1])];
        first.leaf_first = node.leaf_first;
        second.leaf_first = node.leaf_first + first.summary.count;
        stack.push_back(node.children[1]);
        stack.push_back(node.children[0]);
    }
}

bool icons_overlap(const ClusterSummary &a, const ClusterSummary &b, double scale, double footprint,
                   const IconMetrics &metrics) noexcept {
    const double dx = wrapped_dx(a.x, b.x) * scale;
    const double dy = (a.y - b.y) * scale;
    const double reach = icon_radius(a, footprint, metrics) + icon_radius(b, footprint, metrics) + tuning::icon_gap;
    const bool overlap = dx * dx + dy * dy < reach * reach;
    return overlap;
}

void cut_icons(const ClusterTree &tree, double scale, double footprint, const IconMetrics &metrics, ClusterCut &cut) {
    cut.icons.clear();
    cut.segments.clear();
    cut.stack.clear();
    if (tree.root < 0)
        return;
    cut.stack.push_back(tree.root);
    while (!cut.stack.empty()) {
        const std::size_t index = static_cast<std::size_t>(cut.stack.back());
        cut.stack.pop_back();
        const ClusterNode &node = tree.nodes[index];
        bool whole = node.children[0] < 0;
        if (!whole) {
            const ClusterNode &a = tree.nodes[static_cast<std::size_t>(node.children[0])];
            const ClusterNode &b = tree.nodes[static_cast<std::size_t>(node.children[1])];
            whole = icons_overlap(a.summary, b.summary, scale, footprint, metrics);
        }
        if (whole) {
            ClusterIcon icon{};
            icon.summary = node.summary;
            icon.segment_first = static_cast<std::uint32_t>(cut.segments.size());
            icon.segment_count = 1U;
            cut.segments.push_back(static_cast<std::uint32_t>(index));
            cut.icons.push_back(icon);
            continue;
        }
        // The first child is visited (wholly) before the second.
        cut.stack.push_back(node.children[1]);
        cut.stack.push_back(node.children[0]);
    }
    // Join what still overlaps until nothing does; each join removes an
    // icon, so this ends.
    bool changed = true;
    while (changed) {
        changed = false;
        for (std::ptrdiff_t i = 0; i < static_cast<std::ptrdiff_t>(cut.icons.size()); ++i) {
            for (std::ptrdiff_t j = 0; j < static_cast<std::ptrdiff_t>(cut.icons.size()); ++j) {
                if (j == i)
                    continue;
                const std::size_t first = static_cast<std::size_t>(i);
                const std::size_t second = static_cast<std::size_t>(j);
                if (!icons_overlap(cut.icons[first].summary, cut.icons[second].summary, scale, footprint, metrics))
                    continue;
                const ClusterIcon joined = join_icons(cut.icons[first], cut.icons[second], cut.segments);
                cut.icons[first] = joined;
                cut.icons.erase(cut.icons.begin() + j);
                if (j < i)
                    i -= 1;
                j = -1;
                changed = true;
            }
        }
    }
}

void icon_places(const ClusterTree &tree, const ClusterCut &cut, const ClusterIcon &icon,
                 std::vector<std::uint32_t> &out) {
    for (std::uint32_t index = 0U; index < icon.segment_count; ++index) {
        const ClusterNode &node = tree.nodes[cut.segments[icon.segment_first + index]];
        for (std::uint32_t leaf = 0U; leaf < node.leaf_count; ++leaf)
            out.push_back(tree.leaf_order[node.leaf_first + leaf]);
    }
}

void IconLayer::index_entries() {
    by_key_.clear();
    for (std::size_t index = 0U; index < entries_.size(); ++index)
        by_key_[entries_[index].summary.key] = static_cast<std::uint32_t>(index);
}

// Drops the entries flagged in dead_, keeping the others' order.
void IconLayer::remove_dead() {
    std::size_t kept = 0U;
    for (std::size_t index = 0U; index < entries_.size(); ++index) {
        if (dead_[index] != 0U)
            continue;
        if (kept != index)
            entries_[kept] = entries_[index];
        ++kept;
    }
    const bool removed = kept != entries_.size();
    entries_.resize(kept);
    if (removed)
        index_entries();
}

bool IconLayer::set_cut(const ClusterTree &tree, ClusterCut &next, std::size_t place_count) {
    bool same = next.icons.size() == current_.icons.size();
    for (std::size_t index = 0U; same && index < next.icons.size(); ++index)
        same = next.icons[index].summary.key == current_.icons[index].summary.key;
    if (same) {
        // The same icons; a join made again is new storage with the same key.
        std::swap(current_, next);
        for (std::size_t index = 0U; index < current_.icons.size(); ++index) {
            const std::unordered_map<ClusterKey, std::uint32_t, ClusterKeyHash>::const_iterator found =
                by_key_.find(current_.icons[index].summary.key);
            if (found == by_key_.end())
                continue;
            IconEntry &entry = entries_[(*found).second];
            entry.summary = current_.icons[index].summary;
            entry.cut_icon = static_cast<std::int32_t>(index);
        }
        return false;
    }
    // The live entry holding each place, read from the outgoing cut.
    owner_.assign(place_count, -1);
    for (std::size_t index = 0U; index < entries_.size(); ++index) {
        const IconEntry &entry = entries_[index];
        if (!entry.live || entry.cut_icon < 0)
            continue;
        places_scratch_.clear();
        icon_places(tree, current_, current_.icons[static_cast<std::size_t>(entry.cut_icon)], places_scratch_);
        for (const std::uint32_t place : places_scratch_) {
            if (place < owner_.size())
                owner_[place] = static_cast<std::int32_t>(index);
        }
    }
    std::swap(current_, next);
    target_.assign(place_count, -1);
    for (std::size_t index = 0U; index < current_.icons.size(); ++index) {
        places_scratch_.clear();
        icon_places(tree, current_, current_.icons[index], places_scratch_);
        for (const std::uint32_t place : places_scratch_) {
            if (place < target_.size())
                target_[place] = static_cast<std::int32_t>(index);
        }
    }
    // Leaving: a merged part glides into the icon it joins; a split whole
    // stays where it is; both fade.
    for (IconEntry &entry : entries_) {
        const std::uint32_t first = entry.summary.first_place;
        const std::int32_t into = first < target_.size() ? target_[first] : -1;
        const bool wanted =
            into >= 0 && current_.icons[static_cast<std::size_t>(into)].summary.key == entry.summary.key;
        if (wanted)
            continue;
        entry.live = false;
        entry.cut_icon = -1;
        if (into >= 0 && current_.icons[static_cast<std::size_t>(into)].summary.count > entry.summary.count) {
            entry.goal_x = current_.icons[static_cast<std::size_t>(into)].summary.x;
            entry.goal_y = current_.icons[static_cast<std::size_t>(into)].summary.y;
        } else {
            entry.goal_x = entry.summary.x;
            entry.goal_y = entry.summary.y;
        }
    }
    // Arriving: a split's part starts at the icon it came out of, as opaque
    // as that one is; anything else fades in where it belongs.
    for (std::size_t index = 0U; index < current_.icons.size(); ++index) {
        const ClusterSummary &summary = current_.icons[index].summary;
        const std::unordered_map<ClusterKey, std::uint32_t, ClusterKeyHash>::const_iterator found =
            by_key_.find(summary.key);
        if (found != by_key_.end()) {
            IconEntry &existing = entries_[(*found).second];
            existing.summary = summary;
            existing.live = true;
            existing.cut_icon = static_cast<std::int32_t>(index);
            existing.goal_x = summary.x;
            existing.goal_y = summary.y;
            continue;
        }
        const std::int32_t from = summary.first_place < owner_.size() ? owner_[summary.first_place] : -1;
        const bool split = from >= 0 && entries_[static_cast<std::size_t>(from)].summary.count > summary.count;
        IconEntry entry{};
        entry.summary = summary;
        entry.cut_icon = static_cast<std::int32_t>(index);
        entry.x = split ? entries_[static_cast<std::size_t>(from)].x : summary.x;
        entry.y = split ? entries_[static_cast<std::size_t>(from)].y : summary.y;
        entry.alpha = split ? entries_[static_cast<std::size_t>(from)].alpha : 0.0;
        entry.goal_x = summary.x;
        entry.goal_y = summary.y;
        entry.live = true;
        by_key_[summary.key] = static_cast<std::uint32_t>(entries_.size());
        entries_.push_back(entry);
    }
    return true;
}

void IconLayer::settle() {
    dead_.assign(entries_.size(), 0U);
    for (std::size_t index = 0U; index < entries_.size(); ++index) {
        IconEntry &entry = entries_[index];
        if (!entry.live) {
            dead_[index] = 1U;
            continue;
        }
        entry.x = entry.goal_x;
        entry.y = entry.goal_y;
        entry.alpha = 1.0;
    }
    remove_dead();
}

bool IconLayer::update(double elapsed_ms, double scale) {
    const double follow = 1.0 - std::exp(-std::max(0.0, tuning::icon_transition_rate) * elapsed_ms / 1000.0);
    const double near = 0.05 / std::max(1.0, scale);
    bool moving = false;
    dead_.assign(entries_.size(), 0U);
    for (std::size_t index = 0U; index < entries_.size(); ++index) {
        IconEntry &entry = entries_[index];
        const double goal_alpha = entry.live ? 1.0 : 0.0;
        const double dx = wrapped_dx(entry.goal_x, entry.x);
        const double dy = entry.goal_y - entry.y;
        entry.x += dx * follow;
        entry.x -= std::floor(entry.x);
        entry.y += dy * follow;
        entry.alpha += (goal_alpha - entry.alpha) * follow;
        const bool settled =
            std::fabs(dx) < near && std::fabs(dy) < near && std::fabs(goal_alpha - entry.alpha) < 0.01;
        if (!settled) {
            moving = true;
            continue;
        }
        if (!entry.live) {
            dead_[index] = 1U;
            continue;
        }
        entry.x = entry.goal_x;
        entry.y = entry.goal_y;
        entry.alpha = 1.0;
    }
    remove_dead();
    return moving;
}

void IconLayer::drawn(std::vector<std::uint32_t> &order) const {
    order.clear();
    for (std::size_t index = 0U; index < entries_.size(); ++index) {
        if (!entries_[index].live)
            order.push_back(static_cast<std::uint32_t>(index));
    }
    for (std::size_t index = 0U; index < entries_.size(); ++index) {
        if (entries_[index].live)
            order.push_back(static_cast<std::uint32_t>(index));
    }
}

void IconLayer::reset() {
    entries_.clear();
    current_.icons.clear();
    current_.segments.clear();
    by_key_.clear();
}

} // namespace pocket_reference::map
