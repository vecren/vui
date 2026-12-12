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
    node.sum = sum(node.left) + node.delta + sum(node.right);
}

auto LazyMasonryGeometry::correct(Index root, Index item, Scalar delta) -> Index {
    if (root == none) {
        const auto index = Index(corrections_.len().to_primitive());
        corrections_.push(Correction { .item = item, .delta = delta, .sum = delta });
        return index;
    }
    if (at(root).item == item) {
        at(root).delta = delta;
        update(root);
        return root;
    }
    const auto left = item < at(root).item;
    const auto side = left ? &Correction::left : &Correction::right;
    const auto other = left ? &Correction::right : &Correction::left;
    const auto child = correct(at(root).*side, item, delta);
    at(root).*side = child;
    if (priority(at(child).item) < priority(at(root).item)) {
        update(root);
        return root;
    }
    at(root).*side = at(child).*other;
    at(child).*other = root;
    update(root);
    update(child);
    return child;
}

void LazyMasonryGeometry::record(Index item, const Measurement &value) {
    // Unmeasured entries are implicit. Each lane stores only deviations from its estimated stride.
    const auto estimated_lane = item % lane_count();
    auto &root = roots_[usize(value.lane)];
    if (value.lane == estimated_lane) {
        root = correct(root, item, value.extent - estimate_);
    } else {
        auto &previous = roots_[usize(estimated_lane)];
        previous = correct(previous, item, -(estimate_ + spacing_));
        root = correct(root, item, value.extent + spacing_);
    }
}

auto LazyMasonryGeometry::lane_prefix(Index lane, Index item) const -> Scalar {
    const auto estimated_items = item > lane ? (item - lane - 1) / lane_count() + 1 : Index {};
    auto prefix = Scalar(estimated_items) * (estimate_ + spacing_);
    auto root = roots_[usize(lane)];
    while (root != none) {
        const auto &node = at(root);
        if (node.item >= item)
            root = node.left;
        else {
            prefix += sum(node.left) + node.delta;
            root = node.right;
        }
    }
    return prefix;
}

auto LazyMasonryGeometry::shortest_before(Index item) const -> Index {
    Index selected {};
    Scalar leading = lane_prefix(0, item);
    for (Index lane { 1 }; lane < lane_count(); ++lane) {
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
        measured_ = {};
        corrections_.clear();
        roots_.clear();
        for (Index lane {}; lane < lanes; ++lane)
            roots_.push(Index(none));
    }
    estimate_ = estimate;
    spacing_ = spacing;
    const auto prefix = min(stable_prefix, min(next, count()));
    const auto last = measured_.last_key_value();
    if (last && *last->get<0>() >= prefix) {
        auto previous = rstd::exchange(measured_, {});
        corrections_.clear();
        for (auto &root : roots_.as_mut_slice().as_mut_ref())
            root = none;
        for (const auto [index, value] : previous.iter()) {
            if (*index >= prefix)
                break;
            (void)measured_.insert(*index, *value);
            record(*index, *value);
        }
    }
    count_ = next;
    return Ok(empty {});
}

auto LazyMasonryGeometry::measured_items() const -> Vec<Index> {
    Vec<Index> result;
    result.reserve(measured_.len());
    for (const auto [index, _] : measured_.iter())
        result.push(Index(*index));
    return result;
}

auto LazyMasonryGeometry::measurement_lane(Index index) const -> Index {
    const auto measured = measured_.get(index);
    return measured ? (*measured)->lane : shortest_before(index);
}

auto LazyMasonryGeometry::measure(Index index, Scalar extent) -> Result<bool, UiError> {
    if (index >= count() || !finite(extent) || extent < 0 ||
        !finite((extent + spacing_) * Scalar(count())))
        return Err(UiError::InvalidValue);
    const auto before = item(index).unwrap();
    const auto lane = measurement_lane(index);
    const bool changed = before.extent != extent || before.lane != lane;
    const Measurement value { lane, extent };
    (void)measured_.insert(index, value);
    if (changed)
        record(index, value);
    return Ok(changed);
}

auto LazyMasonryGeometry::item(Index index) const -> Option<MasonryPlacement> {
    if (index >= count())
        return None();
    const auto measured = measured_.get(index);
    const auto lane = measured ? (*measured)->lane : index % lane_count();
    return Some(MasonryPlacement { lane, lane_prefix(lane, index), measured ? (*measured)->extent : estimate_ });
}

auto LazyMasonryGeometry::extent() const -> Scalar {
    Scalar result {};
    for (Index lane {}; lane < lane_count(); ++lane)
        result = max(result, lane_prefix(lane, count_) - spacing_);
    return result;
}

auto LazyMasonryGeometry::shortest_extent() const -> Scalar {
    if (!count() || !lane_count())
        return 0;
    auto result = lane_prefix(0, count_);
    for (Index lane { 1 }; lane < min(count(), lane_count()); ++lane)
        result = min(result, lane_prefix(lane, count_));
    return max(Scalar(0), result - spacing_);
}

auto LazyMasonryGeometry::next_in_lane(Index lane, Index begin) const -> Index {
    const auto lanes = lane_count();
    while (begin < count_) {
        const auto estimated = Serial(begin) + (Serial(lane) + lanes - begin % lanes) % lanes;
        auto root = roots_[usize(lane)];
        Index corrected = none;
        while (root != none) {
            const auto &node = at(root);
            if (node.item < begin) {
                root = node.right;
            } else {
                corrected = node.item;
                root = node.left;
            }
        }
        if (estimated < corrected)
            return estimated < count_ ? Index(estimated) : none;
        if (corrected == none)
            break;
        const auto value = measured_.get(corrected).unwrap();
        if (value->lane == lane && value->extent > 0)
            return corrected;
        begin = corrected + 1;
    }
    return none;
}

auto LazyMasonryGeometry::first_after(Index lane, Index begin, Scalar offset) const -> Index {
    const auto finish = lane_prefix(lane, count_);
    while (begin < count_) {
        const auto target = max(lane_prefix(lane, begin), offset + spacing_);
        if (finish <= target)
            break;
        auto low = begin;
        auto high = count_;
        while (low < high) {
            const auto item = low + (high - low) / 2;
            if (lane_prefix(lane, item + 1) <= target)
                low = item + 1;
            else
                high = item;
        }
        if (low == count_)
            break;
        const auto candidate = item(low).unwrap();
        if (candidate.lane == lane && candidate.extent > 0 && candidate.start + candidate.extent > offset)
            return low;
        begin = low + 1;
    }
    return none;
}

auto LazyMasonryGeometry::last_item(Index lane) const -> Index {
    auto end = count_;
    while (end) {
        const auto target = lane_prefix(lane, end);
        if (target <= 0)
            break;
        Index low {};
        auto high = end - 1;
        while (low < high) {
            const auto item = low + (high - low) / 2;
            if (lane_prefix(lane, item + 1) < target)
                low = item + 1;
            else
                high = item;
        }
        const auto candidate = item(low).unwrap();
        if (candidate.lane == lane && candidate.extent > 0)
            return low;
        end = low;
    }
    return none;
}

auto LazyMasonryGeometry::lane_anchor(Index lane, Scalar offset) const -> Option<Index> {
    if (lane >= lane_count() || !finite(offset))
        return None();
    auto index = first_after(lane, 0, offset);
    if (index == none)
        index = last_item(lane);
    return index == none ? None<Index>() : Some(Index(index));
}

auto LazyMasonryGeometry::anchor_at(Scalar offset) const -> Option<Index> {
    if (!finite(offset))
        return None();
    Index best = none;
    Scalar distance {};
    bool intersects {};
    for (Index lane {}; lane < lane_count(); ++lane) {
        const auto candidate = lane_anchor(lane, offset);
        if (!candidate)
            continue;
        const auto node = item(*candidate).unwrap();
        const auto start = node.start;
        const auto inside = start <= offset + spacing_ && start + node.extent > offset;
        const auto difference = rstd::f64(start - offset).abs().to_primitive();
        if (best == none || (inside && !intersects) ||
            (inside == intersects && (difference < distance || (difference == distance && *candidate < best)))) {
            best = *candidate;
            distance = difference;
            intersects = inside;
        }
    }
    return best == none ? None<Index>() : Some(Index(best));
}

auto LazyMasonryGeometry::intersecting(Scalar begin, Scalar end) const -> Vec<Index> {
    Vec<Index> result;
    if (finite(begin) && finite(end) && begin < end) {
        for (Index lane {}; lane < lane_count(); ++lane)
            for (auto index = first_after(lane, 0, begin); index != none; index = next_in_lane(lane, index + 1)) {
                if (lane_prefix(lane, index) >= end)
                    break;
                result.push(Index(index));
            }
        rstd::slice_::sort_unstable(result.as_mut_slice().as_mut_ref());
    }
    return result;
}
}
