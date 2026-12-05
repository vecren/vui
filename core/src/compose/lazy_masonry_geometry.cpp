module vui.compose;
import :lazy_masonry_geometry;

using namespace rstd::prelude;
using rstd::cmp::max;
using rstd::cmp::min;

namespace vui::compose::detail {

auto LazyMasonryGeometry::priority(Index index) -> Index {
    index = (index ^ (index >> 16)) * Index(0x7feb352dU);
    index = (index ^ (index >> 15)) * Index(0x846ca68bU);
    return index ^ (index >> 16);
}

void LazyMasonryGeometry::update(Index index) {
    auto &node = at(index);
    node.sum = sum(node.left) + advance(index) + sum(node.right);
    node.positive = node.extent > 0 || (node.left != none && at(node.left).positive) ||
                    (node.right != none && at(node.right).positive);
}

auto LazyMasonryGeometry::insert(Index root, Index item) -> Index {
    if (root == none)
        return item;
    const auto side = item < root ? &Item::left : &Item::right;
    const auto other = item < root ? &Item::right : &Item::left;
    const auto child = insert(at(root).*side, item);
    at(root).*side = child;
    if (priority(child) < priority(root)) {
        update(root);
        return root;
    }
    at(root).*side = at(child).*other;
    at(child).*other = root;
    update(root);
    update(child);
    return child;
}

auto LazyMasonryGeometry::merge(Index left, Index right) -> Index {
    if (left == none || right == none)
        return left == none ? right : left;
    if (priority(left) > priority(right)) {
        at(left).right = merge(at(left).right, right);
        update(left);
        return left;
    }
    at(right).left = merge(left, at(right).left);
    update(right);
    return right;
}

auto LazyMasonryGeometry::erase(Index root, Index item) -> Index {
    if (root == item)
        return merge(at(root).left, at(root).right);
    const auto side = item < root ? &Item::left : &Item::right;
    at(root).*side = erase(at(root).*side, item);
    update(root);
    return root;
}

auto LazyMasonryGeometry::lane_prefix(Index lane, Index item) const -> Scalar {
    Scalar prefix{};
    auto root = roots_[usize(lane)];
    while (root != none) {
        const auto &node = at(root);
        if (root >= item)
            root = node.left;
        else {
            prefix += sum(node.left) + advance(root);
            root = node.right;
        }
    }
    return prefix;
}

auto LazyMasonryGeometry::shortest_before(Index item) const -> Index {
    Index selected{};
    Scalar leading = lane_prefix(0, item);
    for (Index lane{1}; lane < lane_count(); ++lane) {
        const auto trailing = lane_prefix(lane, item);
        if (trailing < leading) {
            leading = trailing;
            selected = lane;
        }
    }
    return selected;
}

auto LazyMasonryGeometry::configure(Index next, Index lanes, Scalar estimate, Scalar spacing, Index stable_prefix)
    -> Result<empty, UiError> {
    if (!lanes || !finite(estimate) || estimate <= 0 || !finite(spacing) || spacing < 0 ||
        !finite((estimate + spacing) * Scalar(next)))
        return Err(UiError::InvalidValue);
    if (lane_count() != lanes || estimate_ != estimate || spacing_ != spacing) {
        items_.clear();
        roots_.clear();
        for (Index lane{}; lane < lanes; ++lane)
            roots_.push(Index(none));
    }
    estimate_ = estimate;
    spacing_ = spacing;
    const auto prefix = min(stable_prefix, min(next, count()));
    if (next == count() && prefix == next)
        return Ok(empty{});
    while (count() > next)
        (void)items_.pop();
    for (auto &root : roots_.as_mut_slice().as_mut_ref())
        root = none;
    for (Index index{}; index < next; ++index) {
        const bool bound = index < prefix && at(index).bound;
        Index lane = bound ? at(index).lane : 0;
        const auto size = bound ? at(index).extent : estimate;
        if (!bound)
            for (Index next_lane{1}; next_lane < lanes; ++next_lane)
                if (sum(roots_[usize(next_lane)]) < sum(roots_[usize(lane)]))
                    lane = next_lane;
        const Item item{.lane = lane, .extent = size, .sum = size + spacing, .bound = bound, .positive = size > 0};
        if (index == count())
            items_.push(Item(item));
        else
            at(index) = item;
        auto &root = roots_[usize(lane)];
        root = insert(root, index);
    }
    return Ok(empty{});
}

auto LazyMasonryGeometry::measure(Index index, Scalar extent) -> Result<bool, UiError> {
    if (index >= count() || !finite(extent) || extent < 0 ||
        !finite((extent + spacing_) * Scalar(count())))
        return Err(UiError::InvalidValue);
    auto &node = at(index);
    const auto lane = measurement_lane(index);
    const bool changed = node.extent != extent || node.lane != lane;
    if (changed) {
        auto &previous = roots_[usize(node.lane)];
        previous = erase(previous, index);
        node = {.lane = lane, .extent = extent, .sum = extent + spacing_, .bound = true, .positive = extent > 0};
        auto &root = roots_[usize(lane)];
        root = insert(root, index);
    } else {
        node.bound = true;
    }
    return Ok(changed);
}

auto LazyMasonryGeometry::item(Index index) const -> Option<MasonryPlacement> {
    if (index >= count())
        return None();
    const auto &node = at(index);
    return Some(MasonryPlacement{node.lane, lane_prefix(node.lane, index), node.extent});
}

auto LazyMasonryGeometry::extent() const -> Scalar {
    Scalar result{};
    for (auto root : roots_)
        result = max(result, sum(root) - spacing_);
    return result;
}

auto LazyMasonryGeometry::shortest_extent() const -> Scalar {
    if (!count() || !lane_count())
        return 0;
    auto result = sum(roots_[usize(0)]);
    for (Index lane{1}; lane < min(count(), lane_count()); ++lane)
        result = min(result, sum(roots_[usize(lane)]));
    return max(Scalar(0), result - spacing_);
}

auto LazyMasonryGeometry::first_after(Index root, Scalar prefix, Scalar offset) const -> Index {
    if (root == none || !at(root).positive || prefix + sum(root) - spacing_ <= offset)
        return none;
    const auto &node = at(root);
    const auto left = first_after(node.left, prefix, offset);
    if (left != none)
        return left;
    const auto start = prefix + sum(node.left);
    if (node.extent > 0 && start + node.extent > offset)
        return root;
    return first_after(node.right, start + advance(root), offset);
}

auto LazyMasonryGeometry::last_item(Index root) const -> Index {
    if (root == none || !at(root).positive)
        return none;
    const auto &node = at(root);
    const auto last = last_item(node.right);
    if (last != none)
        return last;
    return node.extent > 0 ? root : last_item(node.left);
}

auto LazyMasonryGeometry::anchor_at(Scalar offset) const -> Option<Index> {
    if (!finite(offset))
        return None();
    Index best = none;
    Scalar distance{};
    bool intersects{};
    for (auto root : roots_) {
        auto candidate = first_after(root, 0, offset);
        if (candidate == none)
            candidate = last_item(root);
        if (candidate == none)
            continue;
        const auto &node = at(candidate);
        const auto start = lane_prefix(node.lane, candidate);
        const auto inside = start <= offset + spacing_ && start + node.extent > offset;
        const auto difference = __builtin_fabs(start - offset);
        if (best == none || (inside && !intersects) ||
            (inside == intersects && (difference < distance || (difference == distance && candidate < best)))) {
            best = candidate;
            distance = difference;
            intersects = inside;
        }
    }
    return best == none ? None<Index>() : Some(Index(best));
}

void LazyMasonryGeometry::collect(Index root, Scalar prefix, Scalar begin, Scalar end, Vec<Index> &out) const {
    if (root == none || !at(root).positive || prefix >= end || prefix + sum(root) - spacing_ <= begin)
        return;
    const auto &node = at(root);
    const auto start = prefix + sum(node.left);
    collect(node.left, prefix, begin, end, out);
    if (start < end && node.extent > 0 && start + node.extent > begin)
        out.push(Index(root));
    collect(node.right, start + advance(root), begin, end, out);
}

auto LazyMasonryGeometry::intersecting(Scalar begin, Scalar end) const -> Vec<Index> {
    Vec<Index> result;
    if (finite(begin) && finite(end) && begin < end) {
        for (auto root : roots_)
            collect(root, 0, begin, end, result);
        rstd::slice_::sort_unstable(result.as_mut_slice().as_mut_ref());
    }
    return result;
}
}
