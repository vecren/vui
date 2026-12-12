export module vui.compose:lazy_state;
import :types;
import vui;
using rstd::rc::Rc;

export namespace vui::compose {
using namespace rstd::prelude;

struct LazyVisibleItemInfo {
    Index index {}, line {}, lane {}, span { 1 };
    Option<Key> key;
    Rect bounds;
    friend auto operator==(const LazyVisibleItemInfo &, const LazyVisibleItemInfo &) -> bool = default;
};

struct LazyRangeInfo {
    Index item_count {};
    // Relative to the start of the range.
    Option<Index> last_visible_index;
    auto near_end(Index remaining_items) const -> bool;
    friend auto operator==(const LazyRangeInfo &, const LazyRangeInfo &) -> bool = default;
};

struct LazyRangeObservation {
    Key key;
    LazyRangeInfo info;
    friend auto operator==(const LazyRangeObservation &, const LazyRangeObservation &) -> bool = default;
};

struct LazyLayoutInfo {
    Index first_visible_index {};
    Scalar first_visible_offset {};
    Index item_count {}, materialized_count {};
    Size viewport_size;
    Scalar before_content_padding {}, after_content_padding {};
    bool reverse_layout {};
    Rc<const Vec<LazyVisibleItemInfo>> visible;
    auto visible_items() const & -> slice<LazyVisibleItemInfo> {
        return visible ? visible->as_slice() : slice<LazyVisibleItemInfo>();
    }
    auto visible_items() const && -> slice<LazyVisibleItemInfo> = delete;
    bool can_scroll_forward {}, can_scroll_backward {};
    Index prefetched_count {}, retained_slot_count {};
    // Exact for lists and uniform grids; estimated for grids with custom spans.
    Index line_count_hint {};
    Index line_count_upper_bound {};
    Rc<const Vec<LazyRangeObservation>> range_observations;
    // Remaining logical distance from the viewport edge to the shortest masonry lane.
    // Unmeasured items use estimates; absent for other layout kinds.
    Option<Scalar> distance_to_shortest_lane_end;
    // The result borrows from this layout snapshot.
    auto range(const Key &key) const & -> const LazyRangeInfo *;
    auto range(const Key &key) const && -> const LazyRangeInfo * = delete;
    // Unmeasured spans are conservatively counted as one item per line.
    auto near_end(Index remaining_lines) const -> bool;
};

struct LazyScrollPosition {
    Index index {};
    Scalar offset {};
};

struct LazyScrollAvailability {
    bool can_scroll_forward {}, can_scroll_backward {};
    friend auto operator==(const LazyScrollAvailability &, const LazyScrollAvailability &) -> bool = default;
};

struct LazyScrollAnchor {
    Index index {};
    Option<Key> key;
    // Negative when the anchor starts after the viewport edge (such as a gap between masonry cards).
    Scalar offset {};
};

enum class LazyScrollStatus { Idle,
                              Requested,
                              Animating,
                              Finished,
                              Cancelled };
// Center offsets are relative to the line's midpoint alignment, in logical scroll direction.
enum class LazyScrollAlignment { Start,
                                 Center };

class LazyItemPin;
}

namespace vui::compose {
struct LazyPinLease {
    bool active { true };
    Box<rstd::dyn<rstd::FnMut<void()>>> wake;
    explicit LazyPinLease(Box<rstd::dyn<rstd::FnMut<void()>>> callback) : wake(rstd::move(callback)) {}
    ~LazyPinLease() {
        if (active)
            (*wake)();
    }
};

struct LazyStateObservation {
    state::Graph graph;
    Option<state::Cell<LazyLayoutInfo>> layout;
    Option<state::Cell<Index>> first_index;
    Option<state::Cell<LazyScrollAvailability>> availability;
};

using LazyAnchor = LazyScrollAnchor;

struct LazyStateData {
    LazyLayoutInfo info;
    Rc<LazyStateObservation> observation;
    Option<LazyAnchor> anchor;
    Option<LazyAnchor> pending_anchor;
    const void *owner {};
    bool layout_current {};
    Option<Index> requested;
    Scalar request_offset {};
    Serial request_duration {};
    LazyScrollAlignment request_alignment {};
    Serial request_revision {};
    LazyScrollStatus scroll_status {};
    Option<Box<rstd::dyn<rstd::FnMut<void()>>>> wake;
    Option<Box<rstd::dyn<rstd::FnMut<Result<LazyItemPin, UiError>(Index)>>>> pin;
    Option<Box<rstd::dyn<rstd::FnMut<void(const Key &)>>>> forget_item_state;
    auto request(Index index, Scalar offset, Serial duration, LazyScrollAlignment alignment) -> Result<empty, UiError>;
    auto publish_layout(LazyLayoutInfo next, Option<LazyAnchor> next_anchor, bool restored) -> Result<empty, UiError>;
};

struct LazyStateAccess;
}

export namespace vui::compose {
class LazyItemPin {
    friend struct LazyStateAccess;
    Rc<LazyPinLease> lease_;
    explicit LazyItemPin(Rc<LazyPinLease> lease) : lease_(rstd::move(lease)) {}

  public:
    LazyItemPin(const LazyItemPin &) = delete;
    auto operator=(const LazyItemPin &) -> LazyItemPin & = delete;
    LazyItemPin(LazyItemPin &&) = default;
    auto operator=(LazyItemPin &&) -> LazyItemPin & = default;
    auto active() const -> bool { return lease_ && lease_->active; }
    void release() { lease_.reset(); }
};

class LazyState {
    friend class OptionalLazyState;
    friend struct LazyStateAccess;
    Rc<LazyStateData> data_ { rstd::rc::make_rc<LazyStateData>() };

  public:
    auto same_instance(const LazyState &other) const -> bool { return data_.get() == other.data_.get(); }
    auto layout_info() const -> LazyLayoutInfo { return data_->info; }
    // Unlike layout_info(), excludes geometry retained after detach or awaiting replacement.
    auto current_layout_info() const -> Option<LazyLayoutInfo> {
        if (!data_->layout_current)
            return None();
        return Some(LazyLayoutInfo(data_->info));
    }
    auto layout_info_value() const -> Result<state::Value<LazyLayoutInfo>, state::StateError>;
    auto first_visible_index_value() const -> Result<state::Value<Index>, state::StateError>;
    // A position-only change does not invalidate readers of the boundaries.
    auto scroll_availability_value() const -> Result<state::Value<LazyScrollAvailability>, state::StateError>;
    auto scroll_position() const -> LazyScrollPosition {
        return { data_->info.first_visible_index, data_->info.first_visible_offset };
    }
    // The last committed item anchor, or a restored anchor still awaiting layout.
    auto scroll_anchor() const -> Option<LazyScrollAnchor>;
    auto scroll_status() const -> LazyScrollStatus { return data_->scroll_status; }
    auto pin_item(Index index) -> Result<LazyItemPin, UiError>;
    auto forget_item_state(const Key &key) -> Result<empty, UiError>;
    static auto restore(LazyScrollPosition position) -> Result<LazyState, UiError>;
    static auto restore_anchor(LazyScrollAnchor anchor) -> Result<LazyState, UiError>;
    auto request_scroll_to_item(Index index, Scalar offset = 0,
                                LazyScrollAlignment alignment = LazyScrollAlignment::Start) -> Result<empty, UiError> {
        return data_.get()->request(index, offset, 0, alignment);
    }
    auto animate_scroll_to_item(Index index, Scalar offset = 0, Serial duration_ns = 250'000'000,
                                LazyScrollAlignment alignment = LazyScrollAlignment::Start) -> Result<empty, UiError> {
        return data_.get()->request(index, offset, duration_ns, alignment);
    }
};

class OptionalLazyState {
    friend struct LazyStateAccess;
    Rc<LazyStateData> data_;

  public:
    OptionalLazyState() = default;
    OptionalLazyState(const LazyState &state) : data_(state.data_.clone()) {}
    friend auto operator==(const OptionalLazyState &a, const OptionalLazyState &b) -> bool {
        return a.data_.get() == b.data_.get();
    }
};

// Remembers one LazyState and saves its anchor in the enclosing saveable scope, if present.
[[clang::annotate("vui.compose.hook.v2")]]
auto remember_saveable_lazy_state(Key key, CallSite site = {}) -> LazyState;

} // namespace vui::compose

namespace vui::compose {
struct LazyStateAccess {
    static auto share(const LazyState &state) -> Rc<LazyStateData> { return state.data_.clone(); }
    static auto take(OptionalLazyState &state) -> Rc<LazyStateData> { return rstd::move(state.data_); }
    static auto pin(Rc<LazyPinLease> lease) -> LazyItemPin { return LazyItemPin(rstd::move(lease)); }
};
}
