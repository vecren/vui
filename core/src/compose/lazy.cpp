module;
#include <rstd/macro.hpp>

module vui.compose;
import :lazy;
import :types;
import :lazy_item_motion;
import :lazy_masonry_geometry;
import :saveable;
import :controls;
import :runtime;

using namespace rstd::prelude;
using vui::compose::detail::make_composition_rc;

namespace vui::compose {
struct LazyRangePaint {
    struct Entry {
        Shape shape;
        Color color;
        friend auto operator==(const Entry &, const Entry &) -> bool = default;
    };
    Vec<Entry> entries;
};
}

namespace rstd {
template <>
struct Impl<vui::Paint, vui::compose::LazyRangePaint> : ImplBase<vui::compose::LazyRangePaint> {
    auto paint(vui::PaintContext &context) -> Result<empty, vui::UiError> {
        for (const auto &entry : self().entries)
            context.canvas().fill(entry.shape, entry.color);
        context.children();
        return Ok(empty {});
    }
};
}

namespace vui::compose {
namespace detail {
struct SubcomposeSlotsAccess {
    static auto bind(PrepareContext &context, const Vec<usize> &recycle_seeds) -> SubcomposeSlots {
        return context.subcompose_slots(recycle_seeds);
    }
};
} // namespace detail

namespace {
using rstd::rc::Rc;

auto smaller(Scalar a, Scalar b) -> Scalar { return a < b ? a : b; }
auto larger(Scalar a, Scalar b) -> Scalar { return a > b ? a : b; }

auto copy_key(const Option<Key> &key) -> Option<Key> { return key ? Some(Key(*key)) : None<Key>(); }

struct LazyRootTag {};
struct LazyItemTag {};

struct LazyItemParameters final : ComponentParameters {
    LazyContent content;
    Index index;
    LazyItemParameters(LazyContent source, Index item) : content(rstd::move(source)), index(item) {}
    auto type() const -> rstd::any::TypeId override { return rstd::any::TypeId::of<LazyItemParameters>(); }
    auto equal(const ComponentParameters &other) const -> bool override {
        if (other.type() != type())
            return false;
        const auto &item = static_cast<const LazyItemParameters &>(other);
        return index == item.index && content.identity() == item.content.identity();
    }
};

struct MeasuredLine {
    Index index;
    Scalar extent;
    Index measured_items, item_count;
    auto complete() const -> bool { return measured_items == item_count; }
};

struct LazyScrollStep {
    Scalar consumed {};
    Option<Index> measure;
};

constexpr unsigned max_scroll_probes = 8;
constexpr unsigned max_wheel_probe_lines = 16;

class LazyGeometry {
    struct Node {
        Index left {}, right {};
        Scalar adjustment {}, extent {};
        bool measured {};
    };
    Vec<Node> nodes_;
    static constexpr Index highest_bit = Index(1) << 31;
    Scalar estimate_ { 48 }, spacing_ {};

    auto step(Scalar extent) const -> Scalar { return larger(0, extent + spacing_); }

    auto write(Index node, Index bit, const MeasuredLine &line, bool &changed) -> Scalar {
        if (!bit) {
            auto &leaf = nodes_[usize(node)];
            changed |= leaf.extent != line.extent;
            const auto delta = step(line.extent) - step(leaf.extent);
            leaf.extent = line.extent;
            leaf.measured = line.complete();
            leaf.adjustment += delta;
            return delta;
        }
        const auto branch = line.index & bit ? &Node::right : &Node::left;
        auto child = nodes_[usize(node)].*branch;
        if (!child) {
            child = Index(nodes_.len().to_primitive());
            nodes_.push(Node { .extent = estimate_ });
            nodes_[usize(node)].*branch = child;
        }
        const auto delta = write(child, bit >> 1, line, changed);
        nodes_[usize(node)].adjustment += delta;
        return delta;
    }

    auto leaf_at(Index line) const -> const Node * {
        Index node {};
        for (auto bit = highest_bit; bit; bit >>= 1) {
            const auto &branch = nodes_[usize(node)];
            node = line & bit ? branch.right : branch.left;
            if (!node)
                return nullptr;
        }
        return &nodes_[usize(node)];
    }

  public:
    void reset(Scalar estimate, Scalar spacing) {
        nodes_.clear();
        nodes_.push(Node {});
        estimate_ = estimate;
        spacing_ = spacing;
    }

    auto record(const Vec<MeasuredLine> &lines) -> bool {
        bool changed {};
        if (nodes_.len() == usize(1) && !lines.is_empty()) {
            Scalar mean {};
            Index n {};
            for (const auto &line : lines)
                mean += (line.extent - mean) / Scalar(++n);
            if (mean * 2 < estimate_ || mean > estimate_ * 2) {
                estimate_ = larger(1, mean);
                changed = true;
            }
        }
        for (const auto &line : lines)
            write(0, highest_bit, line, changed);
        return changed;
    }

    auto position(Index line) const -> Scalar {
        auto position = Scalar(line) * step(estimate_);
        Index node {};
        for (auto bit = highest_bit; bit; bit >>= 1) {
            const auto &branch = nodes_[usize(node)];
            if (line & bit) {
                if (branch.left)
                    position += nodes_[usize(branch.left)].adjustment;
                node = branch.right;
            } else {
                node = branch.left;
            }
            if (!node)
                break;
        }
        return position;
    }
    auto size(Index line) const -> Scalar {
        const auto *leaf = leaf_at(line);
        return leaf ? leaf->extent : estimate_;
    }
    auto measured(Index line) const -> bool {
        const auto *leaf = leaf_at(line);
        return leaf && leaf->measured;
    }
    auto extent(Index count) const -> Scalar { return count ? position(count - 1) + size(count - 1) : 0; }
    auto line_at(Scalar offset, Index count) const -> Index {
        auto first = Index(), last = count ? count - 1 : 0;
        while (first < last) {
            const auto previous = last - first;
            const auto middle = first + previous / 2 + previous % 2;
            if (position(middle) <= offset)
                first = middle;
            else
                last = middle - 1;
        }
        return first;
    }
};

struct Cell {
    Index line {}, lane {}, span { 1 };
};

struct GridMeasureCursor {
    Index line {};
    LazyGridLine row;
    Vec<Index> lanes;
};

struct LazySlot {
    enum class Kind { Active,
                      Probe,
                      Pinned,
                      Moving,
                      Prefetched,
                      Spare };
    Key key;
    Option<Key> saved_key;
    Option<Key> content_type;
    Index index;
    Serial id {};
    Kind kind { Kind::Active };
    Option<LayoutConstraints> premeasure;
    bool recycle {}; // Pending in slot selection; moved into the window operation before commit.
    Option<bool> moving_before;
#if LITO_FEAT_COMPOSE_STATISTICS
    bool scroll_probe {};
#endif
    auto placed() const -> bool { return kind <= Kind::Moving; }
    auto cacheable_wrapper() const -> bool {
        return kind == Kind::Active && !premeasure && !moving_before;
    }
#if LITO_FEAT_COMPOSE_STATISTICS
    friend auto operator==(const LazySlot &a, const LazySlot &b) -> bool {
        // Demand provenance does not affect the wrapper or its reuse.
        return a.key == b.key && a.saved_key == b.saved_key && a.content_type == b.content_type &&
               a.index == b.index && a.id == b.id && a.kind == b.kind && a.premeasure == b.premeasure &&
               a.recycle == b.recycle && a.moving_before == b.moving_before;
    }
#else
    friend auto operator==(const LazySlot &, const LazySlot &) -> bool = default;
#endif
};

struct CachedLazyWrapper {
    usize position; // Index in the corresponding committed slot window.
    Element element;
};
using LazyWrapperCache = rstd::collections::HashMap<Serial, CachedLazyWrapper>;

struct LazyWindowDraft {
    Vec<LazySlot> slots;
    Vec<usize> recycle_seeds;
    LazyWrapperCache wrappers;
    Vec<Element> children;
    Vec<SubcomposeSlot> requested;
};

class LazyRuntime;
auto make_lazy_wrapper(const Rc<LazyRuntime> &, const LazyContent &, const LazySlot &, rstd::source_location) -> Element;

auto describe_slot(const LazyContent &content, Index index, LazySlot::Kind kind,
                   Option<LayoutConstraints> limits = {}) -> LazySlot {
    auto metadata = content.describe(index);
    auto encoded = metadata.key ? rstd::format("k{}", metadata.key->encoded().as_str()) : rstd::format("p{}", index);
    return { Key(encoded.as_str()), rstd::move(metadata.key), rstd::move(metadata.content_type), index, {}, kind, limits };
}

struct LazyPinTarget {
    rstd::rc::Weak<LazyRuntime> owner;
    Serial container;
    Key slot;
    friend auto operator==(const LazyPinTarget &a, const LazyPinTarget &b) -> bool {
        return a.container == b.container && a.slot == b.slot;
    }
};

const CompositionLocal<StableValue<Option<LazyPinTarget>>> lazy_parent_pin { StableValue<Option<LazyPinTarget>> { None() } };

class LazyRuntime {
    LazyContent content_;
    LazyOptions options_;
    bool horizontal_ {};
    bool masonry_ {};
    Option<GridCells> grid_;
    Rc<LazyStateData> state_;
    Rc<LazyStateData> default_state_;
    // The holder stays the same for all saved item declarations in this runtime.
    Rc<SaveableStateHolder> saved_state_ { make_composition_rc<SaveableStateHolder>() };
    SubcomposeSlots subcompose_;
    Serial revision_ {};

    LazyGeometry geometry_;
    LazyGridSlots slots_;
    LazyGridLines lines_;
    detail::LazyMasonryGeometry masonry_geometry_;
    Index masonry_stable_prefix_ {};
    Scalar cross_ {};
    bool cross_bounded_ {};
    Option<LayoutConstraints> parent_bounds_;
    bool geometry_ready_ {}, pending_ {}, rebase_ { true };
    Option<LazyAnchor> anchor_;
    Vec<LazyAnchor> masonry_lane_anchors_;
    Option<Scalar> last_logical_offset_;
    Option<ScrollAnimation> scroll_animation_;
    Serial animation_request_ {};
    Scalar extent_ {}, arranged_extent_ {}, masonry_estimate_ {};
    Vec<Index> requested_, rendered_;
#if LITO_FEAT_COMPOSE_STATISTICS
    Vec<Index> requested_probes_;
#endif
    Vec<LazySlot> slots_in_use_;
    LazyWrapperCache committed_wrappers_;
    rstd::source_location wrapper_source_;
    bool wrapper_slots_current_ {};
    struct Pin {
        Index index;
        Option<Key> key;
        rstd::rc::Weak<LazyPinLease> lease;
    };
    Vec<Pin> pins_;
    Serial pin_container_ { new_session() };
    Option<LazyPinTarget> parent_pin_target_;
    Option<LazyItemPin> parent_pin_;
    Vec<Index> focus_items_;
    Option<Index> focus_line_;
    bool focus_invalidated_ {};
    Option<Binding> focus_search_;
    Serial next_slot_ { 1 };
    struct Prefetch {
        LazySlot slot;
        Index line;
    };
    Vec<Prefetch> prefetched_;
    DetachedChildren prefetch_children_;
    Vec<Index> masonry_prefetch_;
    usize masonry_prefetch_next_ {};
    Option<Index> prefetch_line_, prefetch_start_, prefetch_end_;
    Option<Scalar> prefetch_offset_;
    Option<bool> prefetch_forward_;
    Index prefetch_item_start_ {}, prefetch_item_count_ {}, prefetch_item_offset_ {};
    Index demand_begin_ {}, demand_end_ {};
    Serial prefetch_generation_ { 1 };
    bool prefetch_queued_ {};
    bool prefetch_constraints_changed_ {};
    rstd::rc::Weak<LazyRuntime> owner_;
    UiSession *session_ {};
    struct Placement {
        Cell cell;
        Scalar extent, cross;
        UiId node;
    };
    Vec<Placement> placements_;
    Vec<MeasuredLine> measured_lines_;
    Rc<LazyRangePaint> range_paints_;
    Option<Binding> range_painter_;
    Index retained_count_ {}, nested_prefetched_count_ {};
    struct ScrollProbe {
        Index first, last;
    };
    struct ScrollRequest {
        Scalar remaining;
        rstd::rc::Weak<ScrollDeltaProgress> progress;
        Option<ScrollDeltaLease> lease;
        Option<Scalar> wheel_ahead;
        Option<ScrollProbe> measure;
        unsigned probes {};
    };
    Option<ScrollRequest> scroll_delta_;
    Option<Index> sticky_, next_sticky_line_;
    Scalar sticky_offset_ {};
    LazyItemAnimator item_animator_;
    Scalar moving_origin_ {}, moving_extent_ {};
    Rc<Box<LazyMoveCompletion>> move_completion_;
    Vec<Serial> completed_moves_;
    Scalar item_rebase_delta_ {};
    Option<Serial> item_window_revision_;

    UiDocument *document_ {};
    UiId node_, viewport_, scroll_;
    Option<Binding> metrics_;
    Option<Binding> user_scroll_activity_;

    auto main(Size value) const -> Scalar { return horizontal_ ? value.width : value.height; }
    auto cross(Size value) const -> Scalar { return horizontal_ ? value.height : value.width; }
    auto point(Scalar value) const -> Point { return horizontal_ ? Point { value, 0 } : Point { 0, value }; }
    auto axis(Point value) const -> Scalar { return horizontal_ ? value.x : value.y; }
    auto scroll_offset(const ViewportMetrics &metrics) const -> Scalar {
        return smaller(larger(0, axis(metrics.offset)), axis(metrics.maximum));
    }
    auto physical_offset(Scalar logical, Scalar maximum) const -> Point {
        return point(options_.reverse_layout ? maximum - logical : logical);
    }
    auto oriented(Scalar value) const -> Scalar { return options_.reverse_layout ? -value : value; }
    auto start_padding() const -> Scalar {
        auto padding = options_.padding;
        return options_.reverse_layout ? (horizontal_ ? padding.right : padding.bottom)
                                       : (horizontal_ ? padding.left : padding.top);
    }
    auto end_padding() const -> Scalar {
        auto padding = options_.padding;
        return options_.reverse_layout ? (horizontal_ ? padding.left : padding.top)
                                       : (horizontal_ ? padding.right : padding.bottom);
    }
    auto centered_line_start(Scalar viewport, Scalar extent) const -> Scalar {
        const auto before = options_.reverse_layout ? end_padding() : start_padding();
        return before + (viewport - start_padding() - end_padding() - extent) * .5;
    }
    auto cross_start() const -> Scalar { return horizontal_ ? options_.padding.top : options_.padding.left; }
    auto cross_end() const -> Scalar { return horizontal_ ? options_.padding.bottom : options_.padding.right; }
    auto size(Scalar along, Scalar across) const -> Size {
        return horizontal_ ? Size { along, across } : Size { across, along };
    }
    auto line_count() const -> Index { return grid_ && !masonry_ ? lines_.line_count_hint() : content_.count(); }
    auto line_position(Index line) const -> Scalar {
        return masonry_ ? masonry_geometry_.item(line)->start : geometry_.position(line);
    }
    auto span() {
        return [this](Index item, Index remaining) {
            return content_.span(item, { slots_.count(), remaining });
        };
    }
    auto line_for(Index index) -> Result<Index, UiError> {
        return grid_ && !masonry_ ? lines_.line_for_item(index, span()) : Result<Index, UiError>(Ok(index));
    }
    auto first_in(Index line) -> Result<Index, UiError> {
        if (!grid_ || masonry_)
            return Ok(line);
        const auto resolved = rstd_try(lines_.line_at(line, span()));
        return Ok(resolved.first);
    }
    auto cell_for(Index index, GridMeasureCursor &cursor) -> Result<Cell, UiError> {
        if (masonry_)
            return Ok(Cell { .line = index, .lane = masonry_geometry_.measurement_lane(index) });
        if (!grid_)
            return Ok(Cell { .line = index });
        auto contains = [&] {
            return index >= cursor.row.first && usize(index - cursor.row.first) < cursor.row.spans.len();
        };
        if (!contains()) {
            const auto line = rstd_try(line_for(index));
            auto row = rstd_try(lines_.line_at(line, span()));
            cursor.line = line;
            cursor.row = rstd::move(row);
            if (!contains())
                return Err(UiError::InvalidValue);
            cursor.lanes.clear();
            Index lane {};
            for (const auto span : cursor.row.spans) {
                cursor.lanes.push(Index(lane));
                lane += span;
            }
        }
        const auto item = usize(index - cursor.row.first);
        return Ok(Cell { cursor.line, cursor.lanes[item], cursor.row.spans[item] });
    }
    struct LocatedAnchor {
        Index index;
        const LazyAnchor *previous;
    };

    auto locate_anchor(const LazyContent &content) const -> LocatedAnchor {
        const auto &primary = *anchor_;
        if (const auto located = nearby_lazy_index(content, primary.index, primary.key))
            return { *located, &primary };
        if (masonry_ && primary.key) {
            Option<LocatedAnchor> fallback;
            for (const auto &lane : masonry_lane_anchors_)
                if (lane.key && lane.key != primary.key)
                    if (auto located = nearby_lazy_index(content, lane.index, lane.key)) {
                        fallback = Some(LocatedAnchor { *located, &lane });
                        break;
                    }
            for (Index i {}; i < content.count(); ++i) {
                const auto key = content.describe(i).key;
                if (key == primary.key)
                    return { i, &primary };
                if (!fallback && key)
                    for (const auto &lane : masonry_lane_anchors_)
                        if (lane.key == key) {
                            fallback = Some(LocatedAnchor { i, &lane });
                            break;
                        }
            }
            if (fallback)
                return *fallback;
        }
        return { rstd::cmp::min(primary.index, content.count() - 1), &primary };
    }

    void capture_masonry_anchors(Scalar logical, Scalar viewport) {
        masonry_lane_anchors_.clear();
        const auto begin = logical - start_padding();
        for (Index lane {}; lane < masonry_geometry_.lane_count(); ++lane) {
            const auto index = masonry_geometry_.lane_anchor(lane, begin);
            if (!index)
                continue;
            const auto item = masonry_geometry_.item(*index).unwrap();
            if (item.start < begin + viewport && item.start + item.extent > begin)
                masonry_lane_anchors_.push(LazyAnchor { *index, content_.describe(*index).key, logical - item.start });
        }
    }

    auto restore_index(const LazyAnchor &saved) const -> Index {
        if (auto nearby = nearby_lazy_index(content_, saved.index, saved.key))
            return *nearby;
        // A remounted viewport may see a completely reordered list.
        if (saved.key)
            for (Index i {}; i < content_.count(); ++i)
                if (content_.describe(i).key == saved.key)
                    return i;
        return rstd::cmp::min(saved.index, content_.count() - 1);
    }

    void clear_pins() {
        for (const auto &pin : pins_)
            if (auto lease = pin.lease.upgrade(); lease)
                lease->get()->active = false;
        pins_.clear();
        parent_pin_ = None();
    }

    void pin_released() {
        pins_.retain([](const Pin &pin) {
            return !pin.lease.expired();
        });
        if (pins_.is_empty())
            parent_pin_ = None();
        (void)refresh_slots();
    }

    auto refresh_slots() -> bool { return submit_window().is_ok(); }

    static auto pin_limit(const LazyOptions &options) -> usize {
        return usize(rstd::cmp::min(Index(64), options.max_materialized / 2));
    }

    auto pin_parent() -> Result<empty, UiError> {
        if (!parent_pin_target_ || (parent_pin_ && parent_pin_->active()))
            return Ok(empty {});
        auto parent = parent_pin_target_->owner.upgrade();
        if (!parent || parent->get() == this)
            return Err(UiError::InvalidId);
        for (const auto &slot : (*parent)->slots_in_use_) {
            if (!slot.placed() || slot.key != parent_pin_target_->slot)
                continue;
            parent_pin_ = Some(rstd_try(parent->get()->make_pin(*parent, slot.index)));
            return Ok(empty {});
        }
        return Err(UiError::Cancelled);
    }

    auto make_pin(const Rc<LazyRuntime> &owner, Index index) -> Result<LazyItemPin, UiError> {
        if (!document_ || !state_)
            return Err(UiError::InvalidId);
        if (index >= content_.count())
            return Err(UiError::InvalidValue);
        pins_.retain([](const Pin &pin) {
            return !pin.lease.expired();
        });
        if (pins_.len() >= pin_limit(options_))
            return Err(UiError::Limit);
        rstd_try(pin_parent());
        auto wake = Box<rstd::dyn<rstd::FnMut<void()>>>::make([weak = owner.downgrade()] {
            if (auto live = weak.upgrade(); live)
                live->get()->pin_released();
        });
        auto lease = make_composition_rc<LazyPinLease>(rstd::move(wake));
        pins_.push({ index, content_.describe(index).key, lease.downgrade() });
        if (!refresh_slots())
            return Err(UiError::Cancelled);
        return Ok(LazyStateAccess::pin(rstd::move(lease)));
    }

    auto extend_focus(const InputSnapshot &snapshot, FocusDirection direction) -> bool {
        if (focus_invalidated_ || !geometry_ready_ || requested_.is_empty())
            return false;
        bool backwards = direction == FocusDirection::Previous;
        if (direction != FocusDirection::Next && direction != FocusDirection::Previous) {
            auto transform = snapshot.local_to_surface(node_);
            if (transform.is_err())
                return false;
            auto inverse = transform->inverse();
            if (!inverse)
                return false;
            const bool horizontal = direction == FocusDirection::Left || direction == FocusDirection::Right;
            const auto sign = direction == FocusDirection::Left || direction == FocusDirection::Up ? -1 : 1;
            const Point local =
                horizontal ? Point { sign * inverse->a, sign * inverse->b } : Point { sign * inverse->c, sign * inverse->d };
            const auto main = axis(local);
            const auto cross = horizontal_ ? local.y : local.x;
            if (main == 0 || __builtin_fabs(main) < __builtin_fabs(cross))
                return false;
            backwards = (main < 0) != options_.reverse_layout;
            if (masonry_) {
                const auto viewport = axis({ state_->info.viewport_size.width, state_->info.viewport_size.height });
                const auto edge = last_logical_offset_.unwrap_or(0) - start_padding() + (backwards ? 0 : viewport);
                const auto step = masonry_estimate_ + options_.spacing;
                const auto limit = usize(options_.max_materialized);
                auto depth = focus_line_.unwrap_or(0);
                for (unsigned tries {}; tries < 4; ++tries, ++depth) {
                    const auto distance = Scalar(depth) * step;
                    const auto start = backwards ? edge - distance - step : edge + distance;
                    if (start >= masonry_geometry_.extent() || start + step <= 0)
                        return false;
                    auto candidates = masonry_geometry_.intersecting(start, start + step);
                    const auto before = focus_items_.len();
                    for (auto item : candidates) {
                        if (requested_.len() + focus_items_.len() >= limit)
                            break;
                        bool active {};
                        for (auto index : requested_)
                            active |= index == item;
                        for (auto index : focus_items_)
                            active |= index == item;
                        if (!active)
                            focus_items_.push(Index(item));
                    }
                    if (focus_items_.len() > before) {
                        focus_line_ = Some(Index(depth + 1));
                        return refresh_slots();
                    }
                }
                return false;
            }
        }
        const auto line = focus_line_ ? *focus_line_ : backwards ? demand_begin_
                                                                 : demand_end_;
        if (backwards ? line == 0 : line + 1 >= line_count())
            return false;
        const auto next = backwards ? line - 1 : line + 1;
        auto first = next;
        Index count = 1;
        if (grid_ && !masonry_) {
            auto row = lines_.line_at(next, span());
            if (row.is_err() || row->spans.is_empty())
                return false;
            first = row->first;
            count = Index(row->spans.len().to_primitive());
        }
        if (requested_.len() + focus_items_.len() + usize(count) >= usize(options_.max_materialized))
            return false;
        focus_line_ = Some(Index(next));
        for (Index i {}; i < count; ++i)
            focus_items_.push(first + i);
        return refresh_slots();
    }

    auto release_focus() -> bool {
        focus_line_ = None();
        focus_invalidated_ = false;
        if (focus_items_.is_empty())
            return false;
        focus_items_.clear();
        return refresh_slots();
    }

    auto focus_candidate(const InputSnapshot &snapshot, UiId target) const -> bool {
        for (usize i {}; i < placements_.len() && i < slots_in_use_.len(); ++i) {
            const auto &slot = slots_in_use_[i];
            if (slot.kind == LazySlot::Kind::Active || !input_descendant(snapshot, placements_[i].node, target))
                continue;
            if (slot.kind != LazySlot::Kind::Probe)
                return false;
            for (const auto index : focus_items_)
                if (index == slot.index)
                    return true;
            return false;
        }
        return true;
    }

#if LITO_FEAT_COMPOSE_STATISTICS
    auto is_requested_probe(Index index) const -> bool {
        for (auto probe : requested_probes_)
            if (probe == index)
                return true;
        return false;
    }

    void update_probe_origins(Vec<LazySlot> &slots) const {
        for (auto &slot : slots.as_mut_slice().as_mut_ref())
            slot.scroll_probe = slot.kind == LazySlot::Kind::Active && is_requested_probe(slot.index);
    }
#endif

    auto publish_requested(Vec<Index> wanted
#if LITO_FEAT_COMPOSE_STATISTICS
                           ,
                           Vec<Index> probes = {}
#endif
                           ) -> Result<empty, UiError> {
        bool changed = wanted.len() != requested_.len();
        for (usize i {}; !changed && i < wanted.len(); ++i)
            changed = wanted[i] != requested_[i];
#if LITO_FEAT_COMPOSE_STATISTICS
        auto previous_probes = rstd::exchange(requested_probes_, rstd::move(probes));
#endif
        if (changed) {
            auto previous = rstd::exchange(requested_, rstd::move(wanted));
            auto submitted = submit_window(true);
            if (submitted.is_err()) {
                requested_ = rstd::move(previous);
#if LITO_FEAT_COMPOSE_STATISTICS
                requested_probes_ = rstd::move(previous_probes);
#endif
                return Err(submitted.unwrap_err().ui.unwrap_or(UiError::InvalidValue));
            }
        }
#if LITO_FEAT_COMPOSE_STATISTICS
        else if (!item_window_revision_ && (!requested_probes_.is_empty() || !previous_probes.is_empty()))
            update_probe_origins(slots_in_use_);
#endif
        return Ok(empty {});
    }

    auto request_masonry_window(Scalar logical, Scalar viewport, Option<Index> priority) -> Result<empty, UiError> {
        const auto begin = logical - start_padding();
        const auto end = begin + viewport;
        auto visible = masonry_geometry_.intersecting(begin, end);
        demand_begin_ = visible.is_empty() ? 0 : visible[usize(0)];
        demand_end_ = visible.is_empty() ? 0 : visible[visible.len() - usize(1)];
        Vec<Index> wanted;
        const auto limit = usize(options_.max_materialized);
        if (priority)
            wanted.push(Index(*priority));
        const auto append = [&](const Vec<Index> &items, bool exclude_visible) {
            for (const auto index : items) {
                if (wanted.len() >= limit)
                    break;
                if (priority == Some(index))
                    continue;
                if (exclude_visible) {
                    const auto position = *masonry_geometry_.item(index);
                    if (position.start < end && position.start + position.extent > begin)
                        continue;
                }
                wanted.push(Index(index));
            }
        };
        append(visible, false);
        if (wanted.len() < limit) {
            const auto overscan = Scalar(options_.overscan) * (masonry_estimate_ + options_.spacing);
            auto behind = overscan;
            auto ahead = overscan;
            if (options_.cache_window) {
                if (prefetch_forward_.unwrap_or(true))
                    behind = larger(behind, options_.cache_window->behind);
                else
                    ahead = larger(ahead, options_.cache_window->behind);
            }
            auto nearby = masonry_geometry_.intersecting(begin - behind, end + ahead);
            append(nearby, true);
        }
        const auto reserved = priority && !pins_.is_empty() ? usize(1) : usize(0);
        auto [_, regular] = rstd::slice_::split_at_mut(wanted.as_mut_slice().as_mut_ref(), reserved);
        rstd::slice_::sort_unstable(regular);
        return publish_requested(rstd::move(wanted));
    }

    auto request_window(Index first_item, Scalar logical, Scalar viewport, Option<ScrollProbe> measure,
                        Option<Index> center_line) -> Result<empty, UiError> {
        if (masonry_)
            return request_masonry_window(logical, viewport, center_line ? center_line : measure.map([](const ScrollProbe &probe) {
                return probe.first;
            }));
        Vec<Index> wanted;
#if LITO_FEAT_COMPOSE_STATISTICS
        Vec<Index> probes;
#endif
        const auto visible_begin = geometry_.line_at(larger(0, logical - start_padding()), line_count());
        auto begin = visible_begin > options_.overscan ? visible_begin - options_.overscan : 0;
        const auto end = geometry_.line_at(larger(0, logical + viewport - start_padding()), line_count());
        const auto overscan_end = Serial(end) + options_.overscan;
        auto keep_end = overscan_end;
        if (options_.cache_window && options_.cache_window->behind > 0) {
            const bool forward = !prefetch_offset_ || logical == *prefetch_offset_ ? prefetch_forward_.unwrap_or(true)
                                                                                   : logical > *prefetch_offset_;
            if (forward)
                begin = rstd::cmp::min(
                    begin,
                    geometry_.line_at(larger(0, logical - start_padding() - options_.cache_window->behind),
                                      line_count()));
            else
                keep_end =
                    rstd::cmp::max(keep_end, Serial(geometry_.line_at(larger(0, logical + viewport - start_padding() + options_.cache_window->behind), line_count())));
        }
        demand_begin_ = begin;
        demand_end_ = Index(smaller(Scalar(keep_end), Scalar(line_count() ? line_count() - 1 : 0)));
        const auto limit = usize(options_.max_materialized);
        auto active_header = first_item < content_.count() ? content_.header_before(first_item) : None<Index>();
        auto previous_header = sticky_;
        next_sticky_line_ = None();
        const auto append_line = [&](Index line, usize line_limit, bool include_header = false) -> Result<empty, UiError> {
            if (!grid_) {
                if (include_header || active_header != Some(line))
                    wanted.push(Index(line));
                return Ok(empty {});
            }
            const auto row = rstd_try(lines_.line_at(line, span()));
            for (usize i {}; i < row.spans.len() && wanted.len() < line_limit; ++i) {
                const auto item = row.first + Index(i.to_primitive());
                if (include_header || active_header != Some(item))
                    wanted.push(Index(item));
            }
            return Ok(empty {});
        };
        bool header_in_target {};
        if (center_line) {
            rstd_try(append_line(*center_line, limit, true));
            for (auto item : wanted)
                header_in_target |= active_header == Some(Index(item));
            if (!header_in_target && wanted.len() == limit)
                active_header = None();
        }
        sticky_ = active_header;
        // Pins are composed first and may truncate the requested window.
        const auto priority = pins_.is_empty() ? usize() : wanted.len();
        const auto regular_limit = active_header && !header_in_target && limit != usize() ? limit - usize(1) : limit;
        const auto add_line = [&](Index line) -> Result<empty, UiError> {
            return center_line == Some(line) ? Result<empty, UiError>(Ok(empty {})) : append_line(line, regular_limit);
        };
        for (auto line = visible_begin;
             line < line_count() && Serial(line) <= overscan_end && wanted.len() < regular_limit;
             ++line)
            rstd_try(add_line(line));
        if (measure) {
#if LITO_FEAT_COMPOSE_STATISTICS
            const bool track_probes = scroll_delta_ && scroll_delta_->wheel_ahead &&
                                      subcompose_.statistics_enabled();
#endif
            const auto last = measure->last;
            auto line = measure->first;
            for (unsigned count {}; count < max_wheel_probe_lines && wanted.len() < regular_limit; ++count) {
                if (line < begin || Serial(line) > keep_end) {
#if LITO_FEAT_COMPOSE_STATISTICS
                    const auto before = wanted.len();
#endif
                    rstd_try(add_line(line));
#if LITO_FEAT_COMPOSE_STATISTICS
                    if (track_probes)
                        for (auto i = before; i < wanted.len(); ++i)
                            probes.push(Index(wanted[i]));
#endif
                }
                if (line == last)
                    break;
                line = line < last ? line + 1 : line - 1;
            }
        }
        for (auto line = visible_begin; line > begin && wanted.len() < regular_limit;)
            rstd_try(add_line(--line));
        for (auto line = overscan_end + 1; line < line_count() && line <= keep_end && wanted.len() < regular_limit;
             ++line)
            rstd_try(add_line(Index(line)));
        if (priority < wanted.len()) {
            auto [reserved, window] = rstd::slice_::split_at_mut(wanted.as_mut_slice().as_mut_ref(), priority);
            rstd::slice_::sort_unstable_by(window, [](Index a, Index b) {
                return a < b;
            });
        }
        if (active_header) {
            auto next = content_.header_after(*active_header);
            auto last = wanted.is_empty() ? 0 : wanted[wanted.len() - usize(1)];
            if (priority != usize())
                last = rstd::cmp::max(last, wanted[priority - usize(1)]);
            if (next && (!grid_ || (!wanted.is_empty() && *next <= last)))
                next_sticky_line_ = Some(rstd_try(line_for(*next)));
            if (!header_in_target)
                wanted.push(Index(*active_header));
        }
#if LITO_FEAT_COMPOSE_STATISTICS
        rstd_try(publish_requested(rstd::move(wanted), rstd::move(probes)));
#else
        rstd_try(publish_requested(rstd::move(wanted)));
#endif
        if ((active_header && sticky_offset_ != logical) || previous_header != active_header) {
            sticky_offset_ = logical;
            rstd_try(document_->invalidate_placement(node_));
        }
        return Ok(empty {});
    }

    void clear_prefetch() {
        ++prefetch_generation_;
        prefetch_queued_ = false;
        prefetch_line_ = None();
        prefetch_start_ = None();
        prefetch_end_ = None();
        prefetch_offset_ = None();
        prefetch_forward_ = None();
        prefetch_item_count_ = 0;
        prefetch_item_offset_ = 0;
        prune_prefetch([](const Prefetch &) {
            return false;
        });
        masonry_prefetch_.clear();
        masonry_prefetch_next_ = usize(0);
    }

    template <class F>
    void prune_prefetch(F keep) {
        prefetched_.retain([&](const Prefetch &item) {
            if (keep(item))
                return true;
            if (session_)
                prefetch_children_.cancel(*session_, Key(item.slot.id));
            return false;
        });
    }

    auto prefetch_count() const -> Index { return nested_prefetched_count_ + Index(prefetched_.len().to_primitive()); }

    auto publish_prefetch_count() -> Result<empty, UiError> {
        if (!state_ || !state_->layout_current || state_->info.prefetched_count == prefetch_count())
            return Ok(empty {});
        auto info = state_->info;
        info.prefetched_count = prefetch_count();
        return state_.get()->publish_layout(rstd::move(info), None(), false);
    }

    auto waiting_for_activation(Index index) const -> bool {
        // The demand range advances before its composition commits.
        if (item_window_revision_)
            for (auto wanted : requested_)
                if (wanted == index)
                    return true;
        return false;
    }

    auto has_prefetch_capacity() const -> bool {
        return slots_in_use_.len() + prefetched_.len() < usize(options_.max_materialized);
    }

    auto prepare_prefetch(Index index, Index line) -> bool {
        auto slot = describe_slot(content_, index, LazySlot::Kind::Prefetched, premeasure_constraints(index));
        // The materialized window can reclaim a compatible spare without building a second row.
        for (const auto &existing : slots_in_use_)
            if (existing.key == slot.key &&
                (existing.kind != LazySlot::Kind::Spare || existing.content_type == slot.content_type))
                return false;
        for (const auto &item : prefetched_)
            if (item.slot.key == slot.key)
                return false;
        auto owner = owner_.upgrade();
        if (!owner || next_slot_ == ~Serial {})
            return false;
        slot.id = next_slot_++;
        if (!prefetch_children_.prepare(*session_, make_lazy_wrapper(*owner, content_, slot, wrapper_source_)))
            return false;
        prefetched_.push({ rstd::move(slot), line });
        (void)publish_prefetch_count();
        return true;
    }

    void queue_prefetch() {
        if ((masonry_ ? masonry_prefetch_next_ >= masonry_prefetch_.len() : !prefetch_line_) || prefetch_queued_)
            return;
        auto queued = session_->defer_idle([weak = owner_, generation = prefetch_generation_]() mutable {
            auto owner = weak.upgrade();
            if (!owner || owner->get()->prefetch_generation_ != generation)
                return false;
            owner->get()->prefetch_queued_ = false;
            return owner->get()->precompose_next();
        });
        prefetch_queued_ = queued.is_ok();
    }

    auto precompose_next() -> bool {
        if (!has_prefetch_capacity())
            return false;
        if (masonry_) {
            while (masonry_prefetch_next_ < masonry_prefetch_.len()) {
                const auto index = masonry_prefetch_[masonry_prefetch_next_++];
                if (prepare_prefetch(index, index)) {
                    queue_prefetch();
                    return true;
                }
            }
            return false;
        }
        while (prefetch_line_) {
            const auto line = *prefetch_line_;
            if (!prefetch_item_count_) {
                if (grid_) {
                    auto row = lines_.line_at(line, span());
                    if (row.is_err() || row->spans.is_empty())
                        return false;
                    prefetch_item_start_ = row->first;
                    prefetch_item_count_ = Index(row->spans.len().to_primitive());
                } else {
                    prefetch_item_start_ = line;
                    prefetch_item_count_ = 1;
                }
            }
            const auto index = prefetch_item_start_ + prefetch_item_offset_++;
            if (prefetch_item_offset_ == prefetch_item_count_) {
                if (prefetch_line_ == prefetch_end_)
                    prefetch_line_ = None();
                else
                    prefetch_line_ = Some(Index(prefetch_forward_.unwrap_or(true) ? line + 1 : line - 1));
                prefetch_item_count_ = 0;
                prefetch_item_offset_ = 0;
            }
            if (!prepare_prefetch(index, line))
                continue;
            queue_prefetch();
            return true;
        }
        return false;
    }

    auto update_masonry_prefetch(Scalar logical, Scalar viewport, bool forward) -> Result<empty, UiError> {
        const auto radius = options_.cache_window ? options_.cache_window->ahead
                                                  : (Scalar(options_.overscan) + 1) *
                                                        (masonry_estimate_ + options_.spacing);
        const auto edge = logical - start_padding() + (forward ? viewport : 0);
        auto next = masonry_geometry_.intersecting(forward ? edge : edge - radius, forward ? edge + radius : edge);
        next.retain([&](Index index) {
            for (const auto active : requested_)
                if (active == index)
                    return false;
            return true;
        });
        if (next.as_slice() != masonry_prefetch_.as_slice()) {
            masonry_prefetch_ = rstd::move(next);
            masonry_prefetch_next_ = usize(0);
            prune_prefetch([&](const Prefetch &item) {
                if (waiting_for_activation(item.slot.index))
                    return true;
                for (const auto index : masonry_prefetch_)
                    if (item.slot.index == index)
                        return true;
                return false;
            });
        }
        queue_prefetch();
        return Ok(empty {});
    }

    auto update_prefetch(Scalar logical, Scalar viewport) -> Result<empty, UiError> {
        if (!options_.prefetch || !session_ || requested_.is_empty())
            return Ok(empty {});
        if (rstd::exchange(prefetch_constraints_changed_, false)) {
            clear_prefetch();
        }
        const auto previous = prefetch_offset_;
        prefetch_offset_ = Some(logical);
        if (previous && *previous != logical)
            prefetch_forward_ = Some(bool(logical > *previous));
        if (!prefetch_forward_ && !options_.cache_window)
            return Ok(empty {});
        const bool forward = prefetch_forward_.unwrap_or(true);
        if (masonry_)
            return update_masonry_prefetch(logical, viewport, forward);
        Option<Index> next;
        if (forward && demand_end_ + 1 < line_count())
            next = Some(Index(demand_end_ + 1));
        if (!forward && demand_begin_)
            next = Some(Index(demand_begin_ - 1));
        auto end = next;
        if (next && options_.cache_window) {
            const auto ahead = options_.cache_window->ahead;
            if (ahead == 0) {
                next = None();
                end = None();
            } else {
                auto edge = geometry_.line_at(
                    larger(0, (forward ? logical + viewport + ahead : logical - ahead) - start_padding()),
                    line_count());
                if (forward ? edge < *next : edge > *next) {
                    next = None();
                    end = None();
                } else
                    end = Some(Index(edge));
            }
        }
        if (next == prefetch_start_ && end == prefetch_end_) {
            if (has_prefetch_capacity())
                queue_prefetch();
            return Ok(empty {});
        }
        prefetch_start_ = next;
        prefetch_end_ = end;
        prefetch_line_ = next;
        prefetch_item_count_ = 0;
        prefetch_item_offset_ = 0;
        prune_prefetch([&](const Prefetch &item) {
            if (waiting_for_activation(item.slot.index))
                return true;
            if (!next || !end)
                return false;
            return forward ? *next <= item.line && item.line <= *end : *end <= item.line && item.line <= *next;
        });
        queue_prefetch();
        return Ok(empty {});
    }

    auto line_start(Index line, Scalar logical, Scalar line_extent) const -> Scalar {
        const auto count = line_count();
        const auto rank = options_.reverse_layout ? count - 1 - line : line;
        const auto start = options_.reverse_layout ? extent_ - logical - line_extent : logical;
        return start + arrangement_offset(options_.main_arrangement, arranged_extent_ - extent_, rank, count, options_.reverse_layout);
    }

    auto range_shape(const LazyRangeSpec &range, Size arranged) const -> Option<Shape> {
        const auto &decoration = *range.decoration;
        const auto last = range.end - 1;
        Option<Index> first_line, last_line;
        if (!grid_ || !content_.has_spans()) {
            const auto lanes = grid_ ? slots_.count() : Index(1);
            if (!lanes)
                return None();
            first_line = Some(Index(range.start / lanes));
            last_line = Some(Index(last / lanes));
        } else {
            bool intersects_window {};
            for (usize child {}; child < placements_.len(); ++child) {
                if (slots_in_use_[child].kind == LazySlot::Kind::Moving)
                    continue;
                const auto index = rendered_[child];
                if (index < range.start || index > last)
                    continue;
                const auto line = placements_[child].cell.line;
                intersects_window |= slots_in_use_[child].kind == LazySlot::Kind::Active && sticky_ != Some(index) &&
                                     demand_begin_ <= line && line <= demand_end_;
                if (index == range.start)
                    first_line = Some(Index(line));
                if (index == last)
                    last_line = Some(Index(line));
            }
            if (!intersects_window && (!last_line || (!first_line && !decoration.trailing_outset)))
                return None();
        }

        // Unmaterialized span boundaries are outside the item window. Extend the
        // paint to the content edge until the boundary's line is known.
        Scalar low {}, high = main(arranged);
        const auto edge = [&](Index line, bool trailing) {
            const auto extent = geometry_.size(line);
            const auto start = line_start(line, start_padding() + geometry_.position(line), extent);
            return start + (trailing ? extent : Scalar(0));
        };
        if (options_.reverse_layout) {
            if (last_line)
                low = larger(0, edge(*last_line, false) - decoration.trailing_outset);
            if (first_line)
                high = edge(*first_line, true);
        } else {
            if (first_line)
                low = edge(*first_line, false);
            if (last_line)
                high = smaller(main(arranged), edge(*last_line, true) + decoration.trailing_outset);
        }
        const auto across_start = decoration.extend_into_cross_padding ? Scalar(0) : cross_start();
        const auto across_end = cross(arranged) - (decoration.extend_into_cross_padding ? Scalar(0) : cross_end());
        const auto length = high - low;
        const auto width = across_end - across_start;
        if (width <= 0 || length <= 0)
            return None();
        const auto rect = horizontal_ ? Rect { low, across_start, length, width } : Rect { across_start, low, width, length };
        return Some(decoration.radii == CornerRadii {} ? Shape::rectangle(rect)
                                                       : Shape::rounded_rect(rect, decoration.radii));
    }

    void arrange_range_paints(LayoutArrangeContext &context, Size arranged) {
        if (!range_paints_)
            return;
        auto &entries = range_paints_.get()->entries;
        usize used {};
        bool changed {};
        for (const auto &range : content_.ranges()) {
            if (range.start == range.end || !range.decoration || range.decoration->color.a <= 0)
                continue;
            const auto shape = range_shape(range, arranged);
            if (!shape)
                continue;
            LazyRangePaint::Entry next { *shape, range.decoration->color };
            if (used == entries.len()) {
                entries.push(rstd::move(next));
                changed = true;
            } else if (entries[used] != next) {
                entries[used] = next;
                changed = true;
            }
            ++used;
        }
        while (entries.len() > used) {
            (void)entries.pop();
            changed = true;
        }
        if (changed)
            context.request_paint();
    }

    auto bind_range_painter() -> Result<empty, UiError> {
        if (!document_)
            return Ok(empty {});
        for (const auto &range : content_.ranges()) {
            if (range.start == range.end || !range.decoration || range.decoration->color.a <= 0)
                continue;
            if (!range_painter_) {
                auto paint = make_composition_rc<LazyRangePaint>();
                range_painter_ = Some(rstd_try(document_->bind_paint(node_, paint.downgrade())));
                range_paints_ = rstd::move(paint);
            }
            return Ok(empty {});
        }
        range_painter_ = None();
        range_paints_.reset();
        return Ok(empty {});
    }

    auto item_bounds(usize child) const -> Rect {
        const auto &place = placements_[child];
        auto logical = start_padding() + line_position(place.cell.line);
        if (sticky_ == Some(rendered_[child])) {
            logical = larger(logical, sticky_offset_);
            if (next_sticky_line_)
                logical = smaller(logical, start_padding() + geometry_.position(*next_sticky_line_) - place.extent);
        }
        auto along = line_start(place.cell.line, logical, place.extent);
        const auto &slot = slots_in_use_[child];
        if (slot.moving_before)
            along = moving_origin_ + (*slot.moving_before ? -place.extent : moving_extent_);
        auto across = cross_start();
        if (grid_)
            across += slots_.positions[usize(place.cell.lane)];
        else if (options_.cross_alignment == Alignment::Center)
            across += (cross_ - place.cross) * .5;
        else if (options_.cross_alignment == Alignment::End)
            across += cross_ - place.cross;
        return horizontal_ ? Rect { along, across, place.extent, place.cross }
                           : Rect { across, along, place.cross, place.extent };
    }

    auto publish_geometry(LazyScrollPosition first, Size viewport, Scalar physical, Scalar stretch, Scalar maximum,
                          bool restored) -> Result<empty, UiError> {
        if (item_window_revision_)
            return Ok(empty {});
        auto visible = make_composition_rc<Vec<LazyVisibleItemInfo>>();
        const auto ranges = content_.ranges();
        Rc<Vec<LazyRangeObservation>> observed_ranges;
        if (!ranges.is_empty()) {
            observed_ranges = make_composition_rc<Vec<LazyRangeObservation>>();
            observed_ranges.get()->reserve(ranges.len());
            for (const auto &range : ranges)
                observed_ranges.get()->push({ Key(range.key), { .item_count = range.end - range.start } });
        }
        Vec<LazyAnimatedItem> animated;
        const auto displayed = physical + stretch;
        const auto logical = options_.reverse_layout ? maximum - physical : physical;
        LazyItemViewport animation_viewport { viewport, point(-displayed), {}, {}, horizontal_, options_.reverse_layout };
        const auto viewport_extent = main(viewport);
        for (usize child {}; child < placements_.len(); ++child) {
            auto bounds = item_bounds(child);
            auto &position = horizontal_ ? bounds.x : bounds.y;
            position -= displayed;
            const bool leaving = slots_in_use_[child].kind == LazySlot::Kind::Moving;
            if (!leaving && (position >= viewport_extent || position + placements_[child].extent <= 0 ||
                             (masonry_ && placements_[child].extent <= 0)))
                continue;
            const auto index = rendered_[child];
            const auto &placement = placements_[child];
            auto metadata = content_.describe(index);
            const bool sticky = sticky_ == Some(index);
            if (metadata.animation)
                animated.push(
                    { placement.node, index, bounds, copy_key(metadata.key), *metadata.animation, sticky, leaving });
            if (leaving)
                continue;
            if (observed_ranges && slots_in_use_[child].kind == LazySlot::Kind::Active && viewport_extent > 0 &&
                bounds.width > 0 && bounds.height > 0 && content_.header_before(index) != Some(index)) {
                const auto cross_position = horizontal_ ? bounds.y : bounds.x;
                const auto cross_extent = horizontal_ ? bounds.height : bounds.width;
                if (cross_position < cross(viewport) && cross_position + cross_extent > 0) {
                    for (usize i {}; i < ranges.len(); ++i) {
                        const auto &range = ranges[i];
                        if (index < range.start || index >= range.end)
                            continue;
                        const auto local = index - range.start;
                        auto &last = (*observed_ranges.get())[i].info.last_visible_index;
                        if (!last || *last < local)
                            last = Some(Index(local));
                    }
                }
            }
            if (!sticky) {
                if (!animation_viewport.first || index < *animation_viewport.first)
                    animation_viewport.first = Some(Index(index));
                if (!animation_viewport.last || index > *animation_viewport.last)
                    animation_viewport.last = Some(Index(index));
            }
            const auto cell = placement.cell;
            visible.get()->push({ index, cell.line, cell.lane, cell.span, rstd::move(metadata.key), bounds });
        }
        auto anchor =
            anchor_ ? Some(LazyAnchor { anchor_->index, copy_key(anchor_->key), anchor_->offset }) : None<LazyAnchor>();
        const auto lines = line_count();
        rstd_try(state_.get()->publish_layout(
            { first.index, first.offset, content_.count(), Index(rendered_.len().to_primitive()), viewport, start_padding(), end_padding(), options_.reverse_layout, visible.to_const(), options_.reverse_layout ? physical > 0 : physical < maximum, options_.reverse_layout ? physical < maximum : physical > 0, prefetch_count(), retained_count_, lines, grid_ && !masonry_ ? lines_.line_count_upper_bound() : lines, observed_ranges ? observed_ranges.to_const() : Rc<const Vec<LazyRangeObservation>> {}, masonry_ ? Some(larger(0, masonry_geometry_.shortest_extent() + start_padding() - logical - viewport_extent)) : None<Scalar>() },
            rstd::move(anchor),
            restored));
        return item_animator_.update(*document_, content_, rstd::move(animated), *visible, animation_viewport, point(rstd::exchange(item_rebase_delta_, 0)), move_completion_);
    }

    auto place_moving_items(Index first_line, Scalar physical, Scalar viewport) -> Result<empty, UiError> {
        const auto viewport_changed = moving_origin_ != physical || moving_extent_ != viewport;
        moving_origin_ = physical;
        moving_extent_ = viewport;
        bool dirty {};
        for (usize child {}; child < placements_.len(); ++child) {
            auto &slot = slots_in_use_[child];
            if (slot.kind != LazySlot::Kind::Moving)
                continue;
            dirty |= viewport_changed || !slot.moving_before;
            if (!slot.moving_before)
                slot.moving_before = Some(bool((placements_[child].cell.line < first_line) != options_.reverse_layout));
        }
        return dirty ? document_->invalidate_placement(node_) : Result<empty, UiError>(Ok(empty {}));
    }

    void finish_move(UiId node) {
        for (usize child {}; child < placements_.len(); ++child) {
            const auto &slot = slots_in_use_[child];
            if (slot.kind != LazySlot::Kind::Moving || placements_[child].node != node)
                continue;
            for (auto id : completed_moves_)
                if (id == slot.id)
                    return;
            completed_moves_.push(Serial(slot.id));
            (void)refresh_slots();
            return;
        }
    }

    auto snap_to_line(const ScrollSnapRequest &request) const -> Option<Point> {
        const auto viewport = main(request.metrics.viewport);
        const auto maximum = axis(request.metrics.maximum);
        const auto proposed = axis(request.proposed);
        const auto velocity = axis(request.velocity);
        Option<Scalar> nearest;
        Scalar distance {};
        for (const auto &line : measured_lines_) {
            if (!line.complete())
                continue;
            auto target = line_start(line.index, start_padding() + line_position(line.index), line.extent);
            const auto free = viewport - line.extent;
            if (request.alignment == ScrollSnapAlignment::Center)
                target -= centered_line_start(viewport, line.extent);
            else if ((request.alignment == ScrollSnapAlignment::End) != options_.reverse_layout)
                target -= free;
            target = smaller(larger(0, target), maximum);
            const auto gap = __builtin_fabs(target - proposed);
            if (gap > viewport)
                continue;
            if (!nearest || gap < distance || (gap == distance && (target - *nearest) * velocity > 0)) {
                nearest = Some(Scalar(target));
                distance = gap;
            }
        }
        return nearest ? Some(point(*nearest)) : None<Point>();
    }

    auto line_measured(Index index, bool allow_cached) const -> bool {
        if (allow_cached)
            return geometry_.measured(index);
        auto first = usize(), last = measured_lines_.len();
        while (first < last) {
            const auto middle = first + (last - first) / usize(2);
            if (measured_lines_[middle].index < index)
                first = middle + usize(1);
            else
                last = middle;
        }
        return first < measured_lines_.len() && measured_lines_[first].index == index &&
               measured_lines_[first].complete();
    }

    auto scroll_step(Scalar logical, Scalar delta, Scalar viewport, bool allow_cached = false) const -> LazyScrollStep {
        if (!delta || !line_count())
            return {};
        auto line = geometry_.line_at(larger(0, logical - start_padding()), line_count());
        if (!line_measured(line, allow_cached))
            return { 0, Some(Index(line)) };
        if (delta < 0) {
            while (line) {
                const auto consumed = smaller(0, start_padding() + geometry_.position(line) - logical);
                if (delta >= consumed)
                    return { delta, {} };
                if (!line_measured(line - 1, allow_cached))
                    return { consumed, Some(Index(line - 1)) };
                --line;
            }
            return { larger(delta, -logical), {} };
        }
        while (line + 1 < line_count()) {
            const auto consumed = larger(0, start_padding() + geometry_.position(line + 1) - viewport - logical);
            if (delta <= consumed)
                return { delta, {} };
            if (!line_measured(line + 1, allow_cached))
                return { consumed, Some(Index(line + 1)) };
            ++line;
        }
        return { smaller(delta, larger(0, extent_ - viewport - logical)), {} };
    }

    auto resolve_delta(const Rc<LazyRuntime> &owner, Point delta, ViewportMetrics metrics, bool can_defer,
                       Option<ScrollDeltaLease> lease, Option<Scalar> wheel_ahead = {})
        -> Result<Option<ScrollDeltaResolution>, UiError> {
        if (!document_)
            return Ok(None<ScrollDeltaResolution>());
        // The row resolver cannot stop at an unmeasured edge of just one lane.
        if (masonry_)
            return Ok(None<ScrollDeltaResolution>());
        const auto amount = oriented(axis(delta));
        const auto viewport = main(metrics.viewport);
        if (!finite(amount) || viewport <= 0)
            return Ok(None<ScrollDeltaResolution>());
        if (!geometry_ready_ || item_window_revision_)
            return Ok(None<ScrollDeltaResolution>());
        const auto maximum = axis(metrics.maximum);
        const auto position = scroll_offset(metrics);
        const auto logical = options_.reverse_layout ? maximum - position : position;
        const auto planned = wheel_ahead ? smaller(larger(0, logical + *wheel_ahead), maximum) : logical;
        auto step = scroll_step(planned, amount, viewport, wheel_ahead.is_some());
        if (!step.measure) {
            if (step.consumed && cancel_center_scroll())
                schedule(owner);
            return Ok(Some(ScrollDeltaResolution { point(oriented(step.consumed)), {} }));
        }
        if (scroll_delta_ && scroll_delta_->progress.expired())
            scroll_delta_ = None();
        if (!can_defer || scroll_delta_)
            return Ok(None<ScrollDeltaResolution>());
        cancel_center_scroll();
        auto progress = make_composition_rc<ScrollDeltaProgress>();
        auto completion = Box<ScrollDeltaCompletion>::make([progress] {
            return *progress;
        });
        scroll_delta_ = Some(ScrollRequest { amount, progress.downgrade(), rstd::move(lease), wheel_ahead, {}, 0 });
        schedule(owner);
        if (!pending_) {
            scroll_delta_ = None();
            return Err(UiError::Limit);
        }
        return Ok(Some(ScrollDeltaResolution { {}, Some(rstd::move(completion)) }));
    }

    void finish_scroll_delta(bool reached_boundary = false) {
        if (auto progress = scroll_delta_->progress.upgrade(); progress) {
            progress->get()->settled = true;
            progress->get()->reached_boundary = reached_boundary;
        }
        scroll_delta_ = None();
    }

    auto consume_pending_scroll(Scalar &logical, Scalar viewport, ViewportMetrics metrics) -> Result<empty, UiError> {
        if (!scroll_delta_ || item_window_revision_)
            return Ok(empty {});
        auto progress = scroll_delta_->progress.upgrade();
        if (!progress) {
            scroll_delta_ = None();
            return Ok(empty {});
        }
        const auto wheel_ahead = scroll_delta_->wheel_ahead;
        const auto maximum = axis(metrics.maximum);
        auto proposed = logical;
        if (wheel_ahead) {
            const auto origin = smaller(larger(0, logical + *wheel_ahead), maximum);
            proposed = smaller(larger(0, origin + oriented(axis(progress->get()->consumed))), maximum);
        }
        auto step = scroll_step(proposed, scroll_delta_->remaining, viewport, wheel_ahead.is_some());
        if (step.consumed) {
            if (!wheel_ahead) {
                const auto target = physical_offset(logical + step.consumed, maximum);
                metrics.offset = physical_offset(logical, maximum);
                auto moved = scroll_delta_->lease ? scroll_delta_->lease->write(target, metrics)
                                                  : ScrollView::set_offset(*document_, scroll_, target);
                if (moved.is_err()) {
                    if (moved.unwrap_err() != UiError::Cancelled)
                        return moved;
                    finish_scroll_delta();
                    return Ok(empty {});
                }
                logical += step.consumed;
            }
            scroll_delta_->remaining -= step.consumed;
            const auto amount = point(oriented(step.consumed));
            progress->get()->consumed.x += amount.x;
            progress->get()->consumed.y += amount.y;
        }
        if (!step.measure) {
            const auto remaining = scroll_delta_->remaining;
            const bool boundary = __builtin_fabs(remaining) > 1e-6;
            if (scroll_delta_->lease) {
                metrics.offset = physical_offset(logical, axis(metrics.maximum));
                rstd_try(scroll_delta_->lease->reached_boundary(point(oriented(remaining)), metrics));
            }
            finish_scroll_delta(boundary);
        } else if ((!step.consumed && scroll_delta_->measure && scroll_delta_->measure->first == *step.measure) ||
                   scroll_delta_->probes == max_scroll_probes) {
            finish_scroll_delta();
        } else {
            auto last = *step.measure;
            if (wheel_ahead) {
                const auto target = proposed + step.consumed + scroll_delta_->remaining;
                const auto forward = scroll_delta_->remaining > 0;
                const auto edge = forward ? target + viewport : target;
                const auto line = geometry_.line_at(larger(0, edge - start_padding()), line_count());
                last = forward ? rstd::cmp::max(last, line) : rstd::cmp::min(last, line);
            }
            scroll_delta_->measure = Some(ScrollProbe { *step.measure, last });
            ++scroll_delta_->probes;
        }
        return Ok(empty {});
    }

    void finish_index_scroll(LazyScrollStatus status) {
        state_.get()->scroll_status = status;
        state_.get()->requested = None();
        scroll_animation_ = None();
    }

    auto center_scroll_requested() const -> bool {
        return state_ && state_->requested && state_->request_alignment == LazyScrollAlignment::Center;
    }

    auto cancel_center_scroll() -> bool {
        if (!center_scroll_requested())
            return false;
        finish_index_scroll(LazyScrollStatus::Cancelled);
        return true;
    }

    auto prepare_center_scroll() -> Result<empty, UiError> {
        const auto status = rstd_try(ScrollView::status(*document_, scroll_));
        if (status.dragging || status.scrollbar_active) {
            finish_index_scroll(LazyScrollStatus::Cancelled);
            return Ok(empty {});
        }
        if (scroll_delta_)
            finish_scroll_delta();
        if (scroll_animation_ && animation_request_ != state_->request_revision) {
            if (scroll_animation_->status() == ScrollAnimationStatus::Running)
                rstd_try(ScrollView::stop(*document_, scroll_));
            scroll_animation_ = None();
        }
        if (scroll_animation_ && scroll_animation_->status() == ScrollAnimationStatus::Cancelled)
            finish_index_scroll(LazyScrollStatus::Cancelled);
        return Ok(empty {});
    }

    auto scroll_to(Scalar target, Scalar maximum, Scalar viewport, Scalar &logical) -> Result<bool, UiError> {
        auto &state = *state_.get();
        if (state.request_duration) {
            const auto status = rstd_try(ScrollView::status(*document_, scroll_));
            if (status.user_active) {
                finish_index_scroll(LazyScrollStatus::Cancelled);
                return Ok(false);
            }
            if (scroll_animation_ && animation_request_ == state.request_revision) {
                switch (scroll_animation_->status()) {
                case ScrollAnimationStatus::Cancelled:
                    finish_index_scroll(LazyScrollStatus::Cancelled);
                    return Ok(false);
                case ScrollAnimationStatus::Running: {
                    auto retargeted = ScrollView::retarget_offset(*document_, scroll_, *scroll_animation_, physical_offset(target, maximum));
                    if (retargeted.is_err()) {
                        const auto error = retargeted.unwrap_err();
                        if (error != UiError::Cancelled)
                            return Err(error);
                        finish_index_scroll(LazyScrollStatus::Cancelled);
                    }
                    return Ok(false);
                }
                case ScrollAnimationStatus::Finished:
                    break;
                }
            } else if (target != logical) {
                const auto approach = viewport * 4;
                if (__builtin_fabs(target - logical) > approach) {
                    logical = target + (target > logical ? -approach : approach);
                    rstd_try(ScrollView::set_offset(*document_, scroll_, physical_offset(logical, maximum)));
                }
                scroll_animation_ = Some(rstd_try(ScrollView::animate_offset(
                    *document_,
                    scroll_,
                    physical_offset(target, maximum),
                    state.request_duration)));
                if (scroll_animation_->status() == ScrollAnimationStatus::Cancelled) {
                    finish_index_scroll(LazyScrollStatus::Cancelled);
                    return Ok(false);
                }
                animation_request_ = state.request_revision;
                state.scroll_status = LazyScrollStatus::Animating;
                return Ok(false);
            }
        }
        rstd_try(ScrollView::set_offset(*document_, scroll_, physical_offset(target, maximum)));
        logical = target;
        return Ok(true);
    }

    auto measured_center_offset(Index target, Scalar maximum, Scalar viewport) const -> Option<Scalar> {
        for (const auto &line : measured_lines_) {
            if (line.index != target || !line.complete())
                continue;
            const auto start = line_start(line.index, start_padding() + line_position(line.index), line.extent);
            const auto physical = start - centered_line_start(viewport, line.extent);
            return Some(options_.reverse_layout ? maximum - physical : physical);
        }
        return None();
    }

    auto measured_anchor_offset(Index line_index, Scalar offset) const -> Option<Scalar> {
        for (const auto &line : measured_lines_) {
            if (line.index != line_index)
                continue;
            const auto end = start_padding() + line.extent;
            if (offset < end)
                return Some(offset);
            if (line.complete())
                return Some(larger(0, end - 1));
            break;
        }
        return None();
    }

    auto refresh() -> Result<empty, UiError> {
        if (!document_ || !state_)
            return Ok(empty {});
        state_.get()->layout_current = false;
        if (!geometry_ready_)
            return Ok(empty {});
        auto metrics = ScrollView::metrics(*document_, scroll_);
        if (metrics.is_err()) {
            const auto why = metrics.unwrap_err();
            if (why == UiError::LayoutPending)
                return document_->invalidate_viewport_observation(viewport_);
            return Err(why);
        }
        const Scalar viewport = main(metrics->viewport);
        if (viewport <= 0)
            return Ok(empty {});
        const Scalar maximum = axis(metrics->maximum);
        const Scalar current = scroll_offset(*metrics);
        auto logical = options_.reverse_layout ? maximum - current : current;
        Scalar rebase_delta {};
        const auto old_line_count = line_count();
        const auto requested = state_->requested;
        const bool restoring = !requested && state_->pending_anchor && content_.count();
        Option<Index> rebased_index;
        Option<Scalar> rebased_offset;
        Option<Index> center_line;
        Option<Index> masonry_target;
        Option<Index> positioned_masonry_anchor;
        Option<Scalar> center_offset;
        bool center_arrived {};
        const auto centered = center_scroll_requested();
        if (centered)
            rstd_try(prepare_center_scroll());
        if (state_->requested && content_.count()) {
            const auto index = *requested < content_.count() ? *requested : content_.count() - 1;
            const auto line = rstd_try(line_for(index));
            if (old_line_count != line_count())
                return document_->invalidate_layout(node_);
            if (centered) {
                center_offset = measured_center_offset(line, maximum, viewport);
                if (center_offset) {
                    const auto target = smaller(larger(0, *center_offset + state_->request_offset), maximum);
                    center_arrived = rstd_try(scroll_to(target, maximum, viewport, logical));
                    if (masonry_ && center_arrived)
                        positioned_masonry_anchor = Some(Index(index));
                }
                if (state_->requested)
                    center_line = Some(Index(line));
            } else {
                const auto target = smaller(larger(0, line_position(line) + state_->request_offset), maximum);
                auto positioned = rstd_try(scroll_to(target, maximum, viewport, logical));
                if (positioned && (!masonry_ || measured_anchor_offset(line, 0))) {
                    if (masonry_)
                        positioned_masonry_anchor = Some(Index(index));
                    finish_index_scroll(LazyScrollStatus::Finished);
                } else if (masonry_ && state_->requested) {
                    masonry_target = Some(Index(line));
                }
            }
        } else if (rebase_ || restoring) {
            auto adjusted = logical;
            if (anchor_ && content_.count()) {
                const auto [index, previous] = locate_anchor(content_);
                const auto line = rstd_try(line_for(index));
                if (old_line_count != line_count())
                    return document_->invalidate_layout(node_);
                rebased_index = Some(Index(index));
                rebased_offset = masonry_ ? Some(Scalar(previous->offset)) : measured_anchor_offset(line, previous->offset);
                // Start at the line when its measured extent cannot yet locate the anchor.
                adjusted = smaller(larger(0, line_position(line) + rebased_offset.unwrap_or(0)), maximum);
            } else if (options_.reverse_layout && !anchor_) {
                adjusted = 0;
            }
            if (adjusted != logical) {
                const auto corrected = physical_offset(adjusted, maximum);
                rstd_try(ScrollView::rebase_offset(*document_, scroll_, corrected));
                rebase_delta = axis(corrected) - current;
            }
            logical = adjusted;
        }
        rebase_ = false;
        const auto before_consuming = logical;
        rstd_try(consume_pending_scroll(logical, viewport, *metrics));
        Scalar stretch {};
        if (metrics->boundary == ViewportBoundary::Unclamped) {
            auto settled = ScrollView::metrics(*document_, scroll_);
            if (settled.is_ok())
                stretch = axis(settled->offset) - scroll_offset(*settled);
        }
        const auto first = masonry_ ? masonry_geometry_.anchor_at(logical).unwrap_or(0)
                                    : geometry_.line_at(larger(0, logical), line_count());
        const auto first_item = rstd_try(first_in(first));
        const auto offset = first_item < content_.count() ? logical - line_position(first) : 0;
        const LazyScrollPosition position =
            first_item < content_.count() ? LazyScrollPosition { first_item, larger(0, offset) }
                                          : LazyScrollPosition {};
        auto priority = center_line;
        if (masonry_ && !priority)
            priority = masonry_target ? masonry_target : positioned_masonry_anchor ? positioned_masonry_anchor
                                                                                   : rebased_index;
        rstd_try(request_window(first_item, logical, viewport, scroll_delta_ ? scroll_delta_->measure : None<ScrollProbe>(), priority));
        if (positioned_masonry_anchor) {
            const auto index = *positioned_masonry_anchor;
            anchor_ = Some(LazyAnchor { index, content_.describe(index).key, logical - line_position(index) });
        } else if (rebased_index && before_consuming == logical && (item_window_revision_ || rebased_offset)) {
            // A regrouped line can start with a different key than the reflow anchor.
            if (item_window_revision_)
                rebase_ = true;
            else
                anchor_ = Some(LazyAnchor { *rebased_index, content_.describe(*rebased_index).key, *rebased_offset });
        } else if (!content_.count()) {
            anchor_ = None();
            masonry_lane_anchors_.clear();
        } else if (!anchor_ || requested || rebased_index || !last_logical_offset_ ||
                   __builtin_fabs(logical - *last_logical_offset_) > 1e-6) {
            anchor_ = Some(LazyAnchor { position.index, content_.describe(position.index).key, masonry_ ? offset : position.offset });
        }
        if (masonry_ && !rebase_ && content_.count() &&
            (requested || rebased_index || !last_logical_offset_ || logical != *last_logical_offset_))
            capture_masonry_anchors(logical, viewport);
        last_logical_offset_ = Some(logical);
        if (scroll_delta_ && !item_window_revision_)
            finish_scroll_delta();
        item_rebase_delta_ += rebase_delta;
        if (old_line_count != line_count())
            return document_->invalidate_layout(node_);
        if (center_line && !item_window_revision_) {
            if (center_arrived) {
                finish_index_scroll(LazyScrollStatus::Finished);
            } else if (!center_offset) {
                // Pins can leave too little room for a complete target line.
                if (scroll_animation_ && scroll_animation_->status() == ScrollAnimationStatus::Running)
                    rstd_try(ScrollView::stop(*document_, scroll_));
                finish_index_scroll(LazyScrollStatus::Cancelled);
            }
        }
        const auto physical = axis(physical_offset(logical, maximum));
        if (!item_window_revision_)
            rstd_try(place_moving_items(first, physical + stretch, viewport));
        rstd_try(update_prefetch(logical, viewport));
        return publish_geometry(position, metrics->viewport, physical, stretch, maximum, restoring && rebased_offset.is_some());
    }

  public:
    ~LazyRuntime() { unbind_state(); }

    auto pin_context(const Rc<LazyRuntime> &owner, const Key &slot) const -> StableValue<Option<LazyPinTarget>> {
        return { Some(LazyPinTarget { owner.downgrade(), pin_container_, Key(slot) }) };
    }

    auto set_parent_pin_target(Option<LazyPinTarget> target) -> Result<empty, UiError> {
        if (parent_pin_target_ == target)
            return Ok(empty {});
        parent_pin_target_ = rstd::move(target);
        auto previous = rstd::exchange(parent_pin_, None<LazyItemPin>());
        if (pins_.is_empty())
            return Ok(empty {});
        auto updated = pin_parent();
        if (updated.is_err()) {
            clear_pins();
            (void)refresh_slots();
        }
        return updated;
    }

    auto state_for(const Rc<LazyStateData> &supplied) -> Rc<LazyStateData> {
        if (supplied)
            return supplied.clone();
        if (!default_state_)
            default_state_ = make_composition_rc<LazyStateData>();
        return default_state_.clone();
    }

    auto can_cache_wrappers() const -> bool { return pins_.is_empty() && !parent_pin_; }

    auto matches_wrapper_configuration(UiSession &session, const LazyContent &content, const LazyOptions &options,
                                       bool horizontal, const Option<GridCells> &grid, bool masonry,
                                       const Rc<LazyStateData> &state, const Option<LazyPinTarget> &parent_pin,
                                       rstd::source_location source) const -> bool {
        return wrapper_slots_current_ && session_ == &session && parent_pin_target_ == parent_pin &&
               content_.identity() == content.identity() && options_ == options && horizontal_ == horizontal &&
               grid_ == grid && masonry_ == masonry && state_.get() == state.get() &&
               wrapper_source_.file_name() == source.file_name() &&
               wrapper_source_.function_name() == source.function_name() &&
               wrapper_source_.line() == source.line() && wrapper_source_.column() == source.column();
    }

    auto committed_wrapper(const LazySlot &slot) const -> const Element * {
        const auto cached = committed_wrappers_.get(slot.id);
        return cached && slots_in_use_[(**cached).position] == slot ? &(**cached).element : nullptr;
    }

    void commit_wrappers(LazyWrapperCache wrappers, rstd::source_location source) {
        committed_wrappers_ = rstd::move(wrappers);
        wrapper_source_ = source;
        wrapper_slots_current_ = true;
    }

    auto window_revision() const -> Serial { return revision_; }

    auto build_window(const Rc<LazyRuntime> &owner, const LazyContent &content, const LazyOptions &options,
                      bool nested, bool cache_wrappers, bool reuse_wrappers, rstd::source_location source,
                      bool submit_slots = false)
        -> ComposeResult<LazyWindowDraft> {
        LazyWindowDraft window;
        window.slots = rstd_try(compose_slots(content, options, nested));
        if (submit_slots)
            window.requested.reserve(window.slots.len() + usize(1));
        else
            window.children.reserve(window.slots.len() + usize(1));
        const bool trace = submit_slots && subcompose_.trace_enabled();
        const bool same_content = trace && content.identity() == content_.identity() && options == options_;
        const auto add_request = [&](const LazySlot &slot, Option<Element> declaration, bool recycle = false) {
            SubcomposeSlot request { slot.id, rstd::move(declaration), recycle };
            if (trace && slot.kind == LazySlot::Kind::Active) {
                request.origin = recycle ? LazySlotOrigin::Recycled : LazySlotOrigin::First;
                if (!recycle) {
                    if (same_content)
                        for (const auto &pending : prefetched_)
                            if (pending.slot.id == slot.id && pending.slot.key == slot.key) {
                                request.origin = LazySlotOrigin::Prefetched;
                                break;
                            }
                    if (request.origin == LazySlotOrigin::First)
                        for (const auto &previous : slots_in_use_) {
                            if (previous.id != slot.id || previous.key != slot.key)
                                continue;
                            if (previous.kind == LazySlot::Kind::Prefetched)
                                request.origin = LazySlotOrigin::Prefetched;
                            else if (!previous.placed())
                                request.origin = LazySlotOrigin::Retained;
                            else
                                request.origin = same_content && previous == slot ? LazySlotOrigin::Unchanged
                                                                                  : LazySlotOrigin::Changed;
                            break;
                        }
                }
                if (request.origin == LazySlotOrigin::Unchanged && request.declaration &&
                    request.replacement == LazySlotCause::None)
                    request.replacement = !cache_wrappers   ? LazySlotCause::WrapperCacheDisabled
                                          : !reuse_wrappers ? LazySlotCause::WrapperCacheStale
                                                            : LazySlotCause::WrapperCacheMiss;
            }
            window.requested.push(rstd::move(request));
        };
        for (usize i {}; i < window.slots.len(); ++i) {
            auto &slot = window.slots[i];
            const bool recycle = rstd::exchange(slot.recycle, false);
            const bool cacheable = cache_wrappers && slot.cacheable_wrapper();
            const auto *cached = cacheable && reuse_wrappers && !recycle ? committed_wrapper(slot) : nullptr;
            if (cached && submit_slots) {
                window.wrappers.insert(slot.id, CachedLazyWrapper { i, *cached });
                add_request(slot, None());
                continue;
            }
            auto wrapper = cached ? Element(*cached) : make_lazy_wrapper(owner, content, slot, source);
            if (cacheable)
                window.wrappers.insert(slot.id, CachedLazyWrapper { i, wrapper });
            if (submit_slots)
                add_request(slot, Some(rstd::move(wrapper)), recycle);
            else {
                if (recycle)
                    window.recycle_seeds.push(usize(i));
                window.children.push(rstd::move(wrapper));
            }
        }
        if (submit_slots)
            window.requested.push({ LazyItemAnimator::layer_slot, None() });
        else
            window.children.push(item_animator_.layer(source));
        return Ok(rstd::move(window));
    }

    void stage_item_changes(Vec<LazyItemGhost> ghosts) { item_animator_.stage_changes(rstd::move(ghosts)); }

    auto capture_item_changes(UiDocument &document, const LazyContent &content, const Vec<LazySlot> &slots) const
        -> Option<Vec<LazyItemGhost>> {
        if (content_.identity() == content.identity())
            return None();
        Vec<Index> retained;
        for (const auto &slot : slots)
            if (slot.kind == LazySlot::Kind::Moving)
                retained.push(Index(slot.index));
        return Some(item_animator_.capture_changes(document, content, retained));
    }

    void scroll_to_position(EventContext &context, const RoutedEvent &event) {
        if (!state_ || !options_.user_scroll_enabled ||
            event.input.semantic_action != SemanticsAction::ScrollToPosition || !event.input.semantic_position)
            return;
        const auto position = *event.input.semantic_position;
        const auto main = horizontal_ ? position.column : position.row;
        const auto cross = horizontal_ ? position.row : position.column;
        auto index = main;
        if (masonry_) {
            const auto placement = masonry_geometry_.item(index);
            if (!placement || cross != placement->lane)
                return;
        } else if (grid_) {
            if (cross >= slots_.count())
                return;
            auto line = lines_.line_at(main, span());
            if (line.is_err())
                return;
            index = line->first;
            auto lane = Index();
            bool found {};
            for (auto width : line->spans) {
                lane += width;
                if (cross < lane) {
                    found = true;
                    break;
                }
                ++index;
            }
            if (!found)
                return;
        } else if (cross != 0) {
            return;
        }
        if (index >= content_.count())
            return;
        if (state_.get()->request(index, 0, 0, LazyScrollAlignment::Start).is_ok())
            context.prevent_default();
    }

    auto compose_slots(const LazyContent &content, const LazyOptions &options, bool nested) const
        -> ComposeResult<Vec<LazySlot>> {
        rstd::int64_t shift {};
        if (anchor_ && content.count() && content.identity() != content_.identity()) {
            const auto [index, previous] = locate_anchor(content);
            shift = rstd::int64_t(index) - previous->index;
        }
        Vec<LazySlot> slots;
        Vec<bool> claimed;
        for (const auto &slot : slots_in_use_) {
            (void)slot;
            claimed.push(false);
        }
        const auto add = [&](Index index, LazySlot::Kind kind, Option<LayoutConstraints> limits = {}) -> ComposeResult<empty> {
            for (auto &slot : slots.as_mut_slice().as_mut_ref()) {
                if (slot.index != index)
                    continue;
                if (kind < slot.kind)
                    slot.kind = kind;
                return Ok(empty {});
            }
            auto next = describe_slot(content, index, kind, limits);
            for (const auto &slot : slots)
                if (slot.key == next.key)
                    return Err(ComposeError(ComposeStage::Key));
            for (usize i {}; i < slots_in_use_.len(); ++i) {
                const auto &previous = slots_in_use_[i];
                if (previous.key != next.key)
                    continue;
                if (previous.kind == LazySlot::Kind::Spare && previous.content_type != next.content_type)
                    continue;
                next.id = previous.id;
                claimed[i] = true;
                if (kind == LazySlot::Kind::Moving && previous.kind == kind && previous.index == index)
                    next.moving_before = previous.moving_before;
                break;
            }
            if (next.placed() && content.identity() == content_.identity() && options == options_)
                for (const auto &item : prefetched_)
                    if (item.slot.index == index && item.slot.key == next.key) {
                        next.id = item.slot.id;
                        break;
                    }
            slots.push(rstd::move(next));
            return Ok(empty {});
        };
        auto kept_pins = usize();
        for (const auto &pin : pins_) {
            if (kept_pins >= pin_limit(options))
                break;
            const auto lease = pin.lease.upgrade();
            if (!lease || !(*lease)->active)
                continue;
            auto index = nearby_lazy_index(content, pin.index, pin.key);
            if (!index)
                continue;
            rstd_try(add(*index, LazySlot::Kind::Pinned));
            ++kept_pins;
        }
        for (const auto requested : requested_) {
            if (slots.len() >= usize(options.max_materialized))
                break;
            const auto shifted = rstd::int64_t(requested) + shift;
            if (shifted < 0 || shifted >= content.count())
                continue;
            rstd_try(add(Index(shifted), LazySlot::Kind::Active));
        }
        if (content.identity() == content_.identity()) {
            for (const auto index : focus_items_) {
                if (slots.len() >= usize(options.max_materialized))
                    break;
                rstd_try(add(index, LazySlot::Kind::Probe));
            }
            for (const auto &slot : slots_in_use_) {
                if (slots.len() >= usize(options.max_materialized))
                    break;
                if (slot.kind != LazySlot::Kind::Moving)
                    continue;
                bool completed {};
                for (auto id : completed_moves_)
                    completed |= id == slot.id;
                if (completed)
                    continue;
                rstd_try(add(slot.index, LazySlot::Kind::Moving));
            }
        } else {
            for (auto index : item_animator_.moved_items(content)) {
                if (slots.len() >= usize(options.max_materialized))
                    break;
                rstd_try(add(index, LazySlot::Kind::Moving));
            }
        }
        const auto sticky = sticky_ ? rstd::int64_t(*sticky_) + shift : -1;
        rstd::slice_::sort_unstable_by(slots.as_mut_slice().as_mut_ref(),
                                       [sticky](const LazySlot &a, const LazySlot &b) {
                                           if (a.index == sticky)
                                               return false;
                                           if (b.index == sticky)
                                               return true;
                                           return a.index < b.index;
                                       });
        if (nested && options.prefetch && !geometry_ready_ && requested_.is_empty()) {
            const auto count = rstd::cmp::min(content.count(),
                                              options.cache_window ? options.cache_window->nested_prefetch : Index(2));
            for (Index i {}; i < count && slots.len() < usize(options.max_materialized); ++i)
                rstd_try(add(i, LazySlot::Kind::Prefetched));
        }
        auto next = next_slot_;
        for (usize i {}; i < slots.len(); ++i) {
            auto &slot = slots[i];
            if (slot.id)
                continue;
            for (usize i {}; i < slots_in_use_.len(); ++i) {
                const auto &previous = slots_in_use_[i];
                if (claimed[i] || previous.kind != LazySlot::Kind::Spare || previous.content_type != slot.content_type)
                    continue;
                slot.id = previous.id;
                slot.recycle = previous.key != slot.key;
                claimed[i] = true;
                break;
            }
            if (!slot.id) {
                if (next == ~Serial {})
                    return Err(ComposeError(ComposeStage::Limit));
                slot.id = next++;
            }
        }
        const auto active_and_prefetched = slots.len();
        auto spare_limit = usize(options.max_materialized);
        if (content.identity() == content_.identity() && options == options_)
            for (const auto &item : prefetched_) {
                bool claimed_by_window {};
                for (const auto &slot : slots)
                    claimed_by_window |= slot.id == item.slot.id;
                if (!claimed_by_window && spare_limit > active_and_prefetched)
                    --spare_limit;
            }
        for (auto i = slots_in_use_.len(); i > usize() && slots.len() < spare_limit;) {
            --i;
            if (claimed[i])
                continue;
            const auto &previous = slots_in_use_[i];
            Index retained {};
            for (auto slot = active_and_prefetched; slot < slots.len(); ++slot)
                if (slots[slot].content_type == previous.content_type)
                    ++retained;
            if (retained >= options.retained_slots_per_type)
                continue;
            slots.push({ Key(previous.key),
                         {},
                         copy_key(previous.content_type),
                         previous.index,
                         previous.id,
                         LazySlot::Kind::Spare });
        }
#if LITO_FEAT_COMPOSE_STATISTICS
        if (!requested_probes_.is_empty() && content.identity() == content_.identity() && options == options_)
            update_probe_origins(slots);
#endif
        return Ok(rstd::move(slots));
    }

    auto configure(const Rc<LazyRuntime> &owner, LazyContent content, LazyOptions options, bool horizontal,
                   Option<GridCells> grid, bool masonry, Rc<LazyStateData> state, Serial slot_revision,
                   Vec<LazySlot> slots) -> Result<empty, UiError> {
        if (state->owner && state->owner != this)
            return Err(UiError::PropertyOwned);
        const bool content_changed = content_.identity() != content.identity();
        const bool changed =
            content_changed || options_ != options || horizontal_ != horizontal || grid_ != grid || masonry_ != masonry;
        if (masonry_ && !masonry) {
            masonry_geometry_ = {};
            masonry_lane_anchors_.clear();
        }
        if (!masonry_ || !masonry || grid_ != grid || options_.cross_spacing != options.cross_spacing ||
            options_.spacing != options.spacing || options_.estimated_extent != options.estimated_extent ||
            options_.masonry_estimate_aspect_ratio != options.masonry_estimate_aspect_ratio) {
            masonry_stable_prefix_ = 0;
        } else if (content_changed) {
            auto prefix = rstd::cmp::min(masonry_stable_prefix_, content.count());
            for (const auto index : masonry_geometry_.measured_items()) {
                if (index >= prefix)
                    break;
                const auto before = content_.describe(index);
                const auto after = content.describe(index);
                if (!before.key || before.key != after.key || before.content_type != after.content_type ||
                    before.measurement_revision != after.measurement_revision) {
                    prefix = index;
                    break;
                }
            }
            masonry_stable_prefix_ = prefix;
        }
        if (changed) {
            completed_moves_.clear();
            clear_prefetch();
            if (focus_line_) {
                focus_invalidated_ = true;
                focus_items_.clear();
            }
            auto kept_pins = usize();
            for (auto &pin : pins_.as_mut_slice().as_mut_ref()) {
                auto lease = pin.lease.upgrade();
                if (!lease || !(*lease)->active)
                    continue;
                auto located = nearby_lazy_index(content, pin.index, pin.key);
                if (located && kept_pins < pin_limit(options)) {
                    pin.index = *located;
                    ++kept_pins;
                } else {
                    lease->get()->active = false;
                }
            }
            pins_.retain([](const Pin &pin) {
                auto lease = pin.lease.upgrade();
                return lease && (*lease)->active;
            });
            if (pins_.is_empty())
                parent_pin_ = None();
        }
        content_ = rstd::move(content);
        options_ = options;
        saved_state_.get()->set_capacity(options.saved_state_capacity);
        horizontal_ = horizontal;
        masonry_ = masonry;
        grid_ = grid;
        const bool state_changed = state_.get() != state.get();
        if (state_changed) {
            if (document_ && scroll_animation_)
                (void)ScrollView::stop(*document_, scroll_);
            unbind_state();
            state_ = rstd::move(state);
            state_.get()->owner = this;
            anchor_ = None();
            masonry_lane_anchors_.clear();
            last_logical_offset_ = None();
            if (state_->anchor)
                anchor_ = Some(LazyAnchor { state_->anchor->index, copy_key(state_->anchor->key), state_->anchor->offset });
            rebase_ = true;
            state_.get()->wake = Some(Box<rstd::dyn<rstd::FnMut<void()>>>::make([weak = owner.downgrade()] {
                if (auto live = weak.upgrade(); live)
                    live->get()->schedule(*live);
            }));
            state_.get()->pin = Some(Box<rstd::dyn<rstd::FnMut<Result<LazyItemPin, UiError>(Index)>>>::make(
                [weak = owner.downgrade()](Index index) -> Result<LazyItemPin, UiError> {
                    auto live = weak.upgrade();
                    if (!live)
                        return Err(UiError::Cancelled);
                    return live->get()->make_pin(*live, index);
                }));
            state_.get()->forget_item_state = Some(Box<rstd::dyn<rstd::FnMut<void(const Key &)>>>::make(
                [holder = saved_state_.clone()](const Key &key) mutable {
                    holder.get()->forget(key);
                }));
        }
        if ((state_changed || content_changed) && state_->pending_anchor && content_.count()) {
            const auto &saved = *state_->pending_anchor;
            const auto index = restore_index(saved);
            anchor_ = Some(LazyAnchor { index, content_.describe(index).key, saved.offset });
        }
        if (changed) {
            geometry_.reset(options.estimated_extent, options.spacing);
            geometry_ready_ = false;
            rebase_ = true;
            lines_.reset(content_.count(), slots_.count(), content_.has_spans());
            if (document_)
                rstd_try(bind_range_painter());
        }
        return commit_window(rstd::move(slots), slot_revision, changed);
    }

    auto commit_window(Vec<LazySlot> slots, Serial slot_revision, bool configuration_changed = false)
        -> Result<empty, UiError> {
        wrapper_slots_current_ = false;
        const bool window_committed = item_window_revision_ && slot_revision >= *item_window_revision_;
        if (window_committed)
            item_window_revision_ = None();
        const auto previous_count = rendered_.len();
        usize placed {};
        bool placed_changed {};
        Index spares {}, prefetched {};
        for (const auto &slot : slots) {
            if (slot.placed()) {
                if (placed < previous_count) {
                    placed_changed |= rendered_[placed] != slot.index ||
                                      (slots_in_use_[placed].kind == LazySlot::Kind::Moving) !=
                                          (slot.kind == LazySlot::Kind::Moving);
                    rendered_[placed] = slot.index;
                } else {
                    rendered_.push(Index(slot.index));
                }
                ++placed;
            } else if (slot.kind == LazySlot::Kind::Spare) {
                ++spares;
            } else {
                ++prefetched;
            }
            if (next_slot_ <= slot.id)
                next_slot_ = slot.id + 1;
        }
        rendered_.truncate(placed);
        placed_changed |= placed != previous_count;
        slots_in_use_ = rstd::move(slots);
        usize remaining = usize(options_.max_materialized) - slots_in_use_.len();
        prune_prefetch([&](const Prefetch &item) {
            if (remaining == usize())
                return false;
            for (const auto &slot : slots_in_use_)
                if (slot.placed() && slot.index == item.slot.index)
                    return false;
            --remaining;
            return true;
        });
        const bool slot_counts_changed = nested_prefetched_count_ != prefetched || retained_count_ != spares;
        nested_prefetched_count_ = prefetched;
        retained_count_ = spares;
        if (configuration_changed || placed_changed || rebase_)
            state_.get()->layout_current = false;
        if (document_ && (configuration_changed || placed_changed))
            rstd_try(document_->invalidate_layout(node_));
        return document_ && !configuration_changed && (rebase_ || placed_changed || window_committed || slot_counts_changed)
                   ? document_->invalidate_viewport_observation(viewport_)
                   : Result<empty, UiError>(Ok(empty {}));
    }

#if LITO_FEAT_COMPOSE_STATISTICS
    auto requested_window_cause(const Vec<LazySlot> &slots) const -> LazyWindowCause {
        bool has_probe = !requested_probes_.is_empty();
        for (const auto &slot : slots_in_use_)
            has_probe |= slot.scroll_probe;
        if (!has_probe)
            return LazyWindowCause::Normal;

        rstd::collections::HashMap<Serial, usize> previous;
        usize previous_normal {}, previous_probe {};
        for (usize i {}; i < slots_in_use_.len(); ++i) {
            const auto &slot = slots_in_use_[i];
            if (!slot.placed())
                continue;
            previous.insert(slot.id, i);
            ++(slot.scroll_probe ? previous_probe : previous_normal);
        }
        bool normal_changed {}, probe_changed {};
        Option<usize> last_normal;
        for (const auto &slot : slots) {
            if (!slot.placed())
                continue;
            const auto old = previous.get(slot.id);
            if (old) {
                const auto position = **old;
                const auto &prior = slots_in_use_[position];
                --(prior.scroll_probe ? previous_probe : previous_normal);
                if (prior == slot) {
                    if (!prior.scroll_probe && !slot.scroll_probe) {
                        normal_changed |= last_normal && position < *last_normal;
                        last_normal = Some(usize(position));
                    }
                    continue;
                }
                if (prior.kind == LazySlot::Kind::Active && slot.kind != LazySlot::Kind::Active) {
                    (prior.scroll_probe ? probe_changed : normal_changed) = true;
                    continue;
                }
            }
            (slot.scroll_probe ? probe_changed : normal_changed) = true;
        }
        probe_changed |= previous_probe != usize();
        normal_changed |= previous_normal != usize();
        return !probe_changed   ? LazyWindowCause::Normal
               : normal_changed ? LazyWindowCause::Mixed
                                : LazyWindowCause::ScrollMeasurement;
    }
#endif

    auto submit_window([[maybe_unused]] bool attribute_request = false) -> ComposeResult<empty> {
        auto owner = owner_.upgrade();
        if (!owner || !state_)
            return Err(ComposeError(ComposeStage::Action, Some(UiError::Cancelled)));
        if (revision_ == ~Serial {})
            return Err(ComposeError(ComposeStage::Limit));
        const auto next = revision_ + 1;
        const auto source = wrapper_source_;
        const bool cache = can_cache_wrappers();
        auto window = rstd_try(build_window(*owner, content_, options_, parent_pin_target_.is_some(), cache, cache && wrapper_slots_current_, source, true));
#if LITO_FEAT_COMPOSE_STATISTICS
        const auto cause = attribute_request && subcompose_.statistics_enabled()
                               ? requested_window_cause(window.slots)
                               : LazyWindowCause::Normal;
#endif
        auto committed = CommitAction::make([weak = owner_, next, source,
#if LITO_FEAT_COMPOSE_STATISTICS
                                             had_probes = !requested_probes_.is_empty(),
#endif
                                             slots = rstd::move(window.slots),
                                             wrappers = rstd::move(window.wrappers)](CommittedContext &) mutable
                                                -> ComposeResult<empty> {
            auto live = weak.upgrade();
            if (!live || !live->get()->session_ || live->get()->revision_ != next)
                return Ok(empty {});
            auto &runtime = *live->get();
#if LITO_FEAT_COMPOSE_STATISTICS
            if (had_probes || !runtime.requested_probes_.is_empty())
                runtime.update_probe_origins(slots);
#endif
            rstd_try(runtime.commit_window(rstd::move(slots), next), Err(ComposeError(ComposeStage::Action, Some(_e))));
            runtime.commit_wrappers(rstd::move(wrappers), source);
            return Ok(empty {});
        });
#if LITO_FEAT_COMPOSE_STATISTICS
        rstd_try(subcompose_.submit(rstd::move(window.requested), rstd::move(committed), cause));
#else
        rstd_try(subcompose_.submit(rstd::move(window.requested), rstd::move(committed)));
#endif
        revision_ = next;
        item_window_revision_ = Some(Serial(next));
        state_.get()->layout_current = false;
        return Ok(empty {});
    }

    void schedule(const Rc<LazyRuntime> &owner) {
        if (!document_ || pending_)
            return;
        auto queued = document_->defer([weak = owner.downgrade()](UiDocument &) -> Result<empty, UiError> {
            if (auto live = weak.upgrade(); live) {
                live->get()->pending_ = false;
                return live->get()->refresh();
            }
            return Ok(empty {});
        });
        pending_ = queued.is_ok();
    }

    auto attach(const Rc<LazyRuntime> &owner, UiSession &session, UiId node, UiId viewport, UiId scroll,
                DetachedChildren prefetch_children, SubcomposeSlots subcompose)
        -> Result<empty, UiError> {
        if (!state_)
            return Err(UiError::PropertyOwned);
        auto &document = session.document();
        auto observed = rstd_try(
            ScrollView::on_metrics_changed(document, scroll, [weak = owner.downgrade()](ViewportMetrics) {
                if (auto live = weak.upgrade(); live)
                    live->get()->schedule(*live);
            }));
        const auto weak = owner.downgrade();
        auto activity = rstd_try(ScrollView::on_user_scroll_activity(document, scroll, [weak](bool active) {
            if (active)
                if (auto live = weak.upgrade(); live && live->get()->cancel_center_scroll())
                    live->get()->schedule(*live);
        }));
        auto focus = session.input().on_focus_search(
            scroll,
            [weak](const InputSnapshot &snapshot, FocusDirection direction) {
                auto live = weak.upgrade();
                return live && live->get()->extend_focus(snapshot, direction);
            },
            [weak]() {
                auto live = weak.upgrade();
                return live && live->get()->release_focus();
            },
            [weak](const InputSnapshot &snapshot, UiId target) {
                auto live = weak.upgrade();
                return live && (*live)->focus_candidate(snapshot, target);
            });
        if (focus.is_err())
            return Err(UiError::Routing);
        auto delta_resolver = Box<ScrollDeltaResolver>::make(
            [weak](Point delta, ViewportMetrics metrics, bool can_defer, Option<ScrollDeltaLease> lease) -> Result<Option<ScrollDeltaResolution>, UiError> {
                if (auto live = weak.upgrade(); live)
                    return live->get()->resolve_delta(*live, delta, metrics, can_defer, rstd::move(lease));
                return Ok(None<ScrollDeltaResolution>());
            });
        auto wheel_resolver = Box<ScrollWheelTargetResolver>::make(
            [weak](Point delta, ViewportMetrics metrics, bool can_defer, Point ahead) -> Result<Option<ScrollDeltaResolution>, UiError> {
                if (auto live = weak.upgrade(); live) {
                    auto &runtime = *live->get();
                    return runtime.resolve_delta(*live, delta, metrics, can_defer, {}, Some(runtime.oriented(runtime.axis(ahead))));
                }
                return Ok(None<ScrollDeltaResolution>());
            });
        rstd_try(ScrollView::set_delta_resolver(document, scroll, Some(rstd::move(delta_resolver)), Some(rstd::move(wheel_resolver))));
        rstd_try(ScrollView::set_snap_layout(
            document,
            scroll,
            Some(Box<ScrollSnapLayout>::make([weak](const ScrollSnapRequest &request) -> Option<Point> {
                if (auto live = weak.upgrade(); live)
                    return (*live)->snap_to_line(request);
                return None();
            }))));
        move_completion_ = make_composition_rc<Box<LazyMoveCompletion>>(Box<LazyMoveCompletion>::make([weak](UiId item) {
            if (auto live = weak.upgrade(); live)
                live->get()->finish_move(item);
        }));
        document_ = &document;
        session_ = &session;
        owner_ = owner.downgrade();
        prefetch_children_ = rstd::move(prefetch_children);
        subcompose_ = rstd::move(subcompose);
        node_ = node;
        viewport_ = viewport;
        scroll_ = scroll;
        metrics_ = Some(rstd::move(observed));
        user_scroll_activity_ = Some(rstd::move(activity));
        focus_search_ = Some(focus.unwrap());
        return bind_range_painter();
    }
    void detach() {
        wrapper_slots_current_ = false;
        committed_wrappers_.clear();
        clear_prefetch();
        focus_search_ = None();
        focus_items_.clear();
        focus_line_ = None();
        focus_invalidated_ = false;
        session_ = nullptr;
        owner_ = {};
        subcompose_ = {};
        metrics_ = None();
        user_scroll_activity_ = None();
        range_painter_ = None();
        range_paints_.reset();
        if (scroll_delta_)
            finish_scroll_delta();
        if (document_) {
            (void)ScrollView::set_delta_resolver(*document_, scroll_, {});
            (void)ScrollView::set_snap_layout(*document_, scroll_, {});
        }
        unbind_state();
        state_.reset();
        item_animator_.reset();
        move_completion_.reset();
        completed_moves_.clear();
        item_window_revision_ = None();
        item_rebase_delta_ = 0;
        document_ = nullptr;
    }

    void unbind_state() {
        if (state_ && state_->owner == this) {
            if (scroll_animation_) {
                state_.get()->requested = None();
                state_.get()->scroll_status = LazyScrollStatus::Cancelled;
                scroll_animation_ = None();
            }
            state_.get()->owner = nullptr;
            state_.get()->layout_current = false;
            state_.get()->wake = None();
            state_.get()->pin = None();
            state_.get()->forget_item_state = None();
            if (!pins_.is_empty()) {
                clear_pins();
                if (document_ && session_)
                    (void)refresh_slots();
            }
        }
    }

    auto item_constraints(Index index, Cell cell) const -> Result<LayoutConstraints, UiError> {
        const auto span_size = grid_            ? Some(slots_.extent(cell.lane, cell.span))
                               : cross_bounded_ ? Some(Scalar(cross_))
                                                : None<Scalar>();
        const auto span_min = span_size && (grid_ || options_.cross_alignment == Alignment::Stretch) ? *span_size : 0;
        auto constraints =
            horizontal_ ? LayoutConstraints { {}, span_size, 0, span_min } : LayoutConstraints { span_size, {}, span_min, 0 };
        if (grid_)
            return Ok(constraints);
        const auto metadata = content_.describe(index);
        auto fill = [](Option<Scalar> fraction, Option<Scalar> bound, Scalar padding, Scalar &min, Option<Scalar> &max) -> bool {
            if (!fraction)
                return true;
            if (!finite(*fraction) || *fraction < 0 || *fraction > 1)
                return false;
            if (bound) {
                min = larger(0, *bound - padding) * *fraction;
                max = Some(Scalar(min));
            }
            return true;
        };
        const auto width = parent_bounds_ ? parent_bounds_->max_width : None<Scalar>();
        const auto height = parent_bounds_ ? parent_bounds_->max_height : None<Scalar>();
        if (!fill(metadata.fill_parent_max_width, width, options_.padding.left + options_.padding.right, constraints.min_width, constraints.max_width) ||
            !fill(metadata.fill_parent_max_height, height, options_.padding.top + options_.padding.bottom, constraints.min_height, constraints.max_height))
            return Err(UiError::InvalidValue);
        return Ok(constraints);
    }

    auto premeasure_constraints(Index index) -> Option<LayoutConstraints> {
        if (!geometry_ready_)
            return None();
        GridMeasureCursor cursor;
        auto cell = cell_for(index, cursor);
        if (cell.is_err())
            return None();
        auto constraints = item_constraints(index, *cell);
        if (constraints.is_err())
            return None();
        return Some(LayoutConstraints { constraints->max_width, constraints->max_height });
    }

    auto saved_item(Element item, const Key &key) const -> Element {
        return with_saved_item(rstd::move(item), saved_state_.clone(), Key(key));
    }

    auto measure(LayoutMeasureContext &context, LayoutConstraints limits) -> Result<Size, UiError> {
        const auto cross_limit = horizontal_ ? limits.max_height : limits.max_width;
        const auto minimum = horizontal_ ? limits.min_height : limits.min_width;
        const auto requested_cross = cross_limit ? *cross_limit : minimum;
        const auto available = larger(0, requested_cross - cross_start() - cross_end());
        const auto parent_bounds = grid_ ? None<LayoutConstraints>() : context.parent_viewport_constraints();
        if (!geometry_ready_ || cross_ != available || cross_bounded_ != cross_limit.is_some() ||
            parent_bounds_ != parent_bounds) {
            prefetch_constraints_changed_ = geometry_ready_;
            if (grid_) {
                if (!cross_limit)
                    return Err(UiError::InvalidValue);
                auto slots = rstd_try(grid_->slots(available, options_.cross_spacing, options_.max_materialized, options_.cross_arrangement));
                if (!masonry_ && slots_.count() != slots.count())
                    lines_.reset(content_.count(), slots.count(), content_.has_spans());
                slots_ = rstd::move(slots);
            }
            if (masonry_) {
                if (cross_ != available || !cross_bounded_)
                    masonry_stable_prefix_ = 0;
                masonry_estimate_ = options_.estimated_extent;
                if (options_.masonry_estimate_aspect_ratio) {
                    const auto mean_width = slots_.extent(0, slots_.count()) -
                                            Scalar(slots_.count() - 1) * options_.cross_spacing;
                    if (mean_width > 0)
                        masonry_estimate_ = mean_width / Scalar(slots_.count()) / *options_.masonry_estimate_aspect_ratio;
                }
                rstd_try(masonry_geometry_.configure(content_.count(), slots_.count(), masonry_estimate_, options_.spacing, masonry_stable_prefix_));
                masonry_stable_prefix_ = content_.count();
            }
            cross_ = available;
            cross_bounded_ = cross_limit.is_some();
            parent_bounds_ = parent_bounds;
            geometry_.reset(options_.estimated_extent, options_.spacing);
            geometry_ready_ = true;
            rebase_ = true;
        }

        placements_.clear();
        measured_lines_.clear();
        GridMeasureCursor cursor;
        bool pending {};
        for (usize child {}; child < rendered_.len(); ++child) {
            const auto cell = rstd_try(cell_for(rendered_[child], cursor));
            const auto constraints = rstd_try(item_constraints(rendered_[child], cell));
            auto measured = context.measure_child(child, constraints);
            if (measured.is_err()) {
                const auto error = measured.unwrap_err();
                if (error != UiError::LayoutPending || masonry_)
                    return Err(error);
                // Sibling cell constraints do not depend on the pending child's size.
                pending = true;
            }
            if (pending)
                continue;
            const auto child_size = measured.unwrap();
            const auto child_id = rstd_try(context.child_id(child));
            const auto extent = main(child_size);
            placements_.push({ cell, extent, cross(child_size), child_id });
            if (slots_in_use_[child].kind == LazySlot::Kind::Moving)
                continue;
            if (masonry_) {
                rebase_ |= rstd_try(masonry_geometry_.measure(rendered_[child], extent));
                measured_lines_.push({ cell.line, extent, 1, 1 });
                continue;
            }
            auto position = measured_lines_.len();
            while (position != usize() && measured_lines_[position - usize(1)].index >= cell.line)
                --position;
            if (position < measured_lines_.len() && measured_lines_[position].index == cell.line) {
                auto &line = measured_lines_[position];
                line.extent = larger(line.extent, extent);
                ++line.measured_items;
            } else {
                const auto line_items = grid_ ? Index(cursor.row.spans.len().to_primitive()) : Index(1);
                measured_lines_.insert(position, { cell.line, extent, 1, line_items });
            }
        }
        if (pending)
            return Err(UiError::LayoutPending);
        for (auto child = rendered_.len(); child < context.child_count(); ++child)
            rstd_try(context.measure_child(child, { Some(Scalar(0)), Some(Scalar(0)) }));
        if (!masonry_)
            rebase_ = geometry_.record(measured_lines_) || rebase_;
        extent_ = (masonry_ ? masonry_geometry_.extent() : geometry_.extent(line_count())) + start_padding() + end_padding();
        if (!finite(extent_))
            return Err(UiError::InvalidValue);
        if (rebase_ && document_)
            rstd_try(document_->invalidate_viewport_observation(viewport_));
        auto across = requested_cross;
        if (!cross_limit)
            for (const auto &placement : placements_)
                across = larger(across, placement.cross + cross_start() + cross_end());
        return Ok(size(extent_, across));
    }

    auto arrange_inactive(LayoutArrangeContext &context) -> Result<empty, UiError> {
        for (auto child = rendered_.len(); child < context.child_count(); ++child)
            rstd_try(context.arrange_child(child, {}));
        return Ok(empty {});
    }

    auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
        arranged_extent_ = main(size);
        arrange_range_paints(context, size);
        for (usize child {}; child < placements_.len(); ++child)
            rstd_try(context.arrange_child(child, item_bounds(child)));
        return arrange_inactive(context);
    }
};

struct LazyLayout {
    Rc<LazyRuntime> runtime;
    auto measure(LayoutMeasureContext &context, LayoutConstraints limits) -> Result<Size, UiError> {
        if (context.measuring_intrinsics())
            return Err(UiError::InvalidValue);
        return runtime.get()->measure(context, limits);
    }
    auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
        return runtime.get()->arrange(context, size);
    }
};

auto parent(UiDocument &document, UiId id) -> Result<UiId, UiError> {
    const auto relation = rstd_try(document.parent_relation(id));
    if (!relation)
        return Err(UiError::InvalidId);
    return Ok(relation->parent);
}

struct LazyElement {
    Rc<LazyRuntime> runtime;
    Vec<usize> recycle_seeds;
    auto prepare(PrepareContext &context, Option<UiId> previous, NodeStyle style) -> ComposeResult<UiNodeRef> {
        auto node = previous ? context.edit().existing(*previous) : context.edit().create(LayoutKind::Custom, style);
        context.style(node, style);
        if (context.activating())
            context.edit().layout(node, LazyLayout { runtime.clone() });
        auto slots = detail::SubcomposeSlotsAccess::bind(context, recycle_seeds);
        context.on_mount([runtime = runtime, target = context.target(), prefetch = context.detached_children(), subcompose = rstd::move(slots)](CommittedContext &committed) mutable
                             -> ComposeResult<EffectLease> {
            const auto node = rstd_try(committed.resolve(target));
            auto &document = committed.session().document();
            const auto viewport = rstd_try(parent(document, node), Err(ComposeError(ComposeStage::Effect, Some(_e))));
            const auto scroll = rstd_try(parent(document, viewport), Err(ComposeError(ComposeStage::Effect, Some(_e))));
            auto action = document.bindings().make();
            auto registered = committed.session().input().on(
                scroll,
                EventType::SemanticAction,
                action.guard(),
                [weak = runtime.downgrade()](EventContext &context, const RoutedEvent &event) {
                    if (auto live = weak.upgrade(); live)
                        live->get()->scroll_to_position(context, event);
                });
            if (registered.is_err())
                return Err(ComposeError(ComposeStage::Effect, Some(UiError::Routing)));
            rstd_try(document.set_viewport_requires_bounds(viewport, true),
                     Err(ComposeError(ComposeStage::Effect, Some(_e))));
            rstd_try(runtime.get()->attach(runtime, committed.session(), node, viewport, scroll, prefetch, subcompose),
                     Err(ComposeError(ComposeStage::Effect, Some(_e))));
            return Ok(EffectLease([runtime, action = rstd::move(action)]() mutable {
                action = {};
                runtime.get()->detach();
            }));
        });
        return Ok(node);
    }
};

auto make_lazy_wrapper(const Rc<LazyRuntime> &runtime, const LazyContent &content, const LazySlot &slot,
                       rstd::source_location source) -> Element {
    Vec<Element> contents;
    if (slot.kind == LazySlot::Kind::Spare) {
        auto data = detail::component_data<LazyItemTag>(
            Key(slot.key),
            [](CompositionContext &) -> Element {
                return Element {};
            },
            source,
            {},
            true);
        data.get()->retain_native = true;
        contents.push(Element(rstd::move(data)));
    } else {
        const auto index = slot.index;
        auto data = detail::component_data<LazyItemTag>(
            Key(slot.key),
            [content, index](CompositionContext &context) {
                return content.build(index, context);
            },
            source,
            Rc<ComponentParameters>(new LazyItemParameters(content, index)),
            slot.kind == LazySlot::Kind::Prefetched);
        data.get()->activation_reason = RecomposeReason::LazyActivation;
        if (slot.kind == LazySlot::Kind::Prefetched)
            data.get()->premeasure = slot.premeasure;
        auto item = Element(rstd::move(data));
        if (slot.saved_key)
            item = runtime->saved_item(rstd::move(item), *slot.saved_key);
        contents.push(rstd::move(item));
    }
    auto wrapper = stack(rstd::move(contents), source).key(Key(slot.id));
    if (slot.kind != LazySlot::Kind::Spare) {
        auto data = make_composition_rc<ElementData>(wrapper.data());
        data.get()->locals.push(lazy_parent_pin.provides(runtime->pin_context(runtime, slot.key)));
        data.get()->reuse_when_shared = slot.cacheable_wrapper();
        wrapper = Element(rstd::move(data));
    }
    if (!slot.placed())
        wrapper = rstd::move(wrapper).style(NodeStyleBuilder {}.visible(false).hit_test_visible(false).build());
    else if (slot.kind == LazySlot::Kind::Moving)
        wrapper = with_semantics(
            rstd::move(wrapper).style(NodeStyleBuilder {}.enabled(false).hit_test_visible(false).build()),
            { .exclude_subtree = true });
    return wrapper;
}
} // namespace

static auto make_lazy_layout(LazyContent content, LazyOptions options, bool horizontal, Option<GridCells> grid,
                             Option<LazyState> state, rstd::source_location source, bool masonry = false) -> Element {
    auto name = rstd::ffi::CStr::from_ptr(source.file_name()).to_str().unwrap();
    auto site = rstd::format("lazy:{}:{}:{}", name, source.line(), source.column());
    auto root = component<LazyRootTag>(
        Key(site.as_str()),
        [content = rstd::move(content), options, horizontal, grid, masonry, supplied = state ? LazyStateAccess::share(*state) : Rc<LazyStateData> {}, source](CompositionContext &context) -> Element {
            if (!options.padding.valid() || (options.cache_window && !options.cache_window->valid()) ||
                !finite(options.spacing) || !finite(options.cross_spacing) || !finite(options.estimated_extent) ||
                options.estimated_extent <= 0 || !options.max_materialized ||
                !valid_alignment(options.cross_alignment) || !valid_arrangement(options.main_arrangement) ||
                !valid_arrangement(options.cross_arrangement))
                fail(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)), source);
            if (options.masonry_estimate_aspect_ratio &&
                (!masonry || !finite(*options.masonry_estimate_aspect_ratio) ||
                 *options.masonry_estimate_aspect_ratio <= 0))
                fail(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)), source);
            if (masonry) {
                if (options.spacing < 0 || options.cross_spacing < 0 || content.has_spans() ||
                    options.main_arrangement >= LazyArrangement::SpaceBetween)
                    fail(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)), source);
                for (const auto &range : content.ranges())
                    if (range.decoration)
                        fail(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)), source);
            }
            auto remembered = require(context.remember<Rc<LazyRuntime>>(
                Key { 1 },
                []() -> ComposeResult<Rc<LazyRuntime>> {
                    return Ok(make_composition_rc<LazyRuntime>());
                }));
            auto runtime = require(remembered.get())->clone();
            auto enclosing_pin = require(context.read(lazy_parent_pin));
            const auto &pin_target = enclosing_pin.value().value;
            auto parent_pin = pin_target ? Some(LazyPinTarget(*pin_target)) : None<LazyPinTarget>();
            const bool nested = parent_pin.is_some();
            auto state = runtime.get()->state_for(supplied);
            const bool cache_wrappers = context.synchronous() && runtime->can_cache_wrappers();
            const bool reuse_wrappers =
                cache_wrappers && runtime->matches_wrapper_configuration(
                                      context.session(),
                                      content,
                                      options,
                                      horizontal,
                                      grid,
                                      masonry,
                                      state,
                                      parent_pin,
                                      source);
            auto window = require(runtime.get()->build_window(runtime, content, options, nested, cache_wrappers, reuse_wrappers, source));
            auto ghosts = runtime->capture_item_changes(context.session().document(), content, window.slots);
            context.on_commit(
                [runtime, content, options, horizontal, grid, masonry, state = rstd::move(state), slot_revision = runtime->window_revision(), parent_pin = rstd::move(parent_pin), slots = rstd::move(window.slots), ghosts = rstd::move(ghosts), wrappers = rstd::move(window.wrappers), source](CommittedContext &) mutable
                    -> ComposeResult<empty> {
                    rstd_try(runtime.get()->configure(runtime, content, options, horizontal, grid, masonry, rstd::move(state), slot_revision, rstd::move(slots)),
                             Err(ComposeError(ComposeStage::Action, Some(_e))));
                    rstd_try(runtime.get()->set_parent_pin_target(rstd::move(parent_pin)),
                             Err(ComposeError(ComposeStage::Action, Some(_e))));
                    if (ghosts)
                        runtime.get()->stage_item_changes(ghosts.unwrap());
                    runtime.get()->commit_wrappers(rstd::move(wrappers), source);
                    return Ok(empty {});
                });
            auto motion = options.motion;
            ScrollStyle scroll { .axes = { horizontal, !horizontal },
                                 .motion = motion,
                                 .user_scroll_enabled = options.user_scroll_enabled,
                                 .reverse_semantics = options.reverse_layout };
            auto body = element(LazyElement { runtime, rstd::move(window.recycle_seeds) }, rstd::move(window.children), source);
            auto style = NodeStyleBuilder {};
            if (horizontal)
                style.horizontal(Alignment::Stretch);
            else
                style.vertical(Alignment::Stretch);
            auto body_style = style.build();
            body_style.retain_draw_children = true;
            auto actions = semantics_action_mask(SemanticsAction::Focus);
            if (options.user_scroll_enabled)
                actions |= semantics_action_mask(SemanticsAction::ScrollForward) |
                           semantics_action_mask(SemanticsAction::ScrollBackward) |
                           semantics_action_mask(SemanticsAction::ScrollToPosition);
            auto collection = SemanticsCollection { .horizontal = horizontal };
            if (!grid) {
                collection.rows = Some(horizontal ? Index(1) : content.count());
                collection.columns = Some(horizontal ? content.count() : Index(1));
            }
            return with_semantics(
                scroll_view(rstd::move(body).style(body_style), scroll, source),
                { .role = SemanticsRole::ScrollArea, .actions = actions, .collection = Some(collection) });
        },
        source);
#if LITO_FEAT_COMPOSE_STATISTICS
    return rstd::move(root).diagnostic_name("LazyRoot");
#else
    return root;
#endif
}
auto lazy_column(LazyContent content, LazyOptions options, LazyState state,
                 rstd::source_location source) -> Element {
    return make_lazy_layout(rstd::move(content), options, false, {}, Some(rstd::move(state)), source);
}

auto lazy_column(LazyContent content, LazyOptions options,
                 rstd::source_location source) -> Element {
    return make_lazy_layout(rstd::move(content), options, false, {}, {}, source);
}

auto lazy_row(LazyContent content, LazyOptions options, LazyState state,
              rstd::source_location source) -> Element {
    return make_lazy_layout(rstd::move(content), options, true, {}, Some(rstd::move(state)), source);
}

auto lazy_row(LazyContent content, LazyOptions options,
              rstd::source_location source) -> Element {
    return make_lazy_layout(rstd::move(content), options, true, {}, {}, source);
}

auto lazy_vertical_grid(GridCells cells, LazyContent content, LazyOptions options, LazyState state,
                        rstd::source_location source) -> Element {
    return make_lazy_layout(rstd::move(content), options, false, Some(cells), Some(rstd::move(state)), source);
}

auto lazy_vertical_grid(GridCells cells, LazyContent content, LazyOptions options,
                        rstd::source_location source) -> Element {
    return make_lazy_layout(rstd::move(content), options, false, Some(cells), {}, source);
}

auto lazy_vertical_masonry_grid(GridCells cells, LazyContent content, LazyOptions options, LazyState state,
                                rstd::source_location source) -> Element {
    return make_lazy_layout(rstd::move(content), options, false, Some(cells), Some(rstd::move(state)), source, true);
}

auto lazy_vertical_masonry_grid(GridCells cells, LazyContent content, LazyOptions options,
                                rstd::source_location source) -> Element {
    return make_lazy_layout(rstd::move(content), options, false, Some(cells), {}, source, true);
}

auto lazy_horizontal_grid(GridCells cells, LazyContent content, LazyOptions options, LazyState state,
                          rstd::source_location source) -> Element {
    return make_lazy_layout(rstd::move(content), options, true, Some(cells), Some(rstd::move(state)), source);
}

auto lazy_horizontal_grid(GridCells cells, LazyContent content, LazyOptions options,
                          rstd::source_location source) -> Element {
    return make_lazy_layout(rstd::move(content), options, true, Some(cells), {}, source);
}

} // namespace vui::compose
