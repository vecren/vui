export module vui.controls:scroll_view;
import vui;
export import :scroll_types;
import :types;
using namespace rstd::prelude;
using rstd::rc::Rc;
export namespace vui {
class ScrollView;
class ScrollbarState;
}

namespace vui {
class ScrollInteraction;

class ScrollbarActivity {
    friend class ScrollView;
    rstd::rc::Weak<ScrollInteraction> owner_;
    void start(const Rc<ScrollInteraction> &owner);

  public:
    ScrollbarActivity() = default;
    ScrollbarActivity(const ScrollbarActivity &) = delete;
    auto operator=(const ScrollbarActivity &) -> ScrollbarActivity & = delete;
    ScrollbarActivity(ScrollbarActivity &&other) noexcept : owner_(rstd::move(other.owner_)) {}
    ~ScrollbarActivity() { reset(); }
    auto active() const -> bool;
    void reset();
};
}

export namespace vui {
class ScrollState;
enum class ScrollAnimationStatus { Running,
                                   Finished,
                                   Cancelled };

class ScrollAnimation {
    friend class ScrollInteraction;
    Rc<ScrollAnimationStatus> status_;
    explicit ScrollAnimation(Rc<ScrollAnimationStatus> status) : status_(rstd::move(status)) {}

  public:
    auto status() const -> ScrollAnimationStatus { return status_ ? *status_ : ScrollAnimationStatus::Cancelled; }
};

class ScrollDeltaLease {
    friend class ScrollInteraction;
    rstd::rc::Weak<ScrollInteraction> owner_;
    Serial gesture_ {};
    ScrollDeltaLease(rstd::rc::Weak<ScrollInteraction> owner, Serial gesture)
        : owner_(rstd::move(owner)), gesture_(gesture) {}

  public:
    auto write(Point offset, const ViewportMetrics &metrics) const -> Result<empty, UiError>;
    // A deferred request reports a remainder here once layout confirms its boundary.
    auto reached_boundary(Point remaining, const ViewportMetrics &metrics) const -> Result<empty, UiError>;
};

struct ScrollDeltaProgress {
    Point consumed;
    bool settled {}, reached_boundary {};
};

using ScrollDeltaCompletion = rstd::dyn<rstd::FnMut<ScrollDeltaProgress()>>;

struct ScrollDeltaResolution {
    Point consumed;
    Option<Box<ScrollDeltaCompletion>> after_layout;
};

// Deltas use viewport pixels. Deferred writers keep the initiating gesture's presentation lease.
using ScrollDeltaResolver = rstd::dyn<rstd::FnMut<Result<Option<ScrollDeltaResolution>, UiError>(
    Point, ViewportMetrics, bool, Option<ScrollDeltaLease>)>>;
// Measure a wheel delta from the pending target relative to the displayed offset, without moving the viewport.
using ScrollWheelTargetResolver =
    rstd::dyn<rstd::FnMut<Result<Option<ScrollDeltaResolution>, UiError>(Point, ViewportMetrics, bool, Point)>>;
using ScrollSnapLayout = rstd::dyn<rstd::FnMut<Option<Point>(const ScrollSnapRequest &)>>;
using ScrollNestedCallback = rstd::dyn<rstd::FnMut<Point(ScrollNestedPhase, const ScrollNestedOffer &)>>;
// For pointer drags only. Velocity uses the connection node's axes and is zero on cancellation.
using ScrollNestedDragCallback = rstd::dyn<rstd::FnMut<void(const ScrollNestedDragFinish &)>>;
struct ScrollNestedReceiver {
    Box<ScrollNestedCallback> invoke;
    Option<Box<ScrollNestedDragCallback>> finish;
};

class ScrollNestedBinding {
    friend class ScrollView;
    Rc<ScrollNestedReceiver> callback_;
    Binding binding_;
    ScrollNestedBinding(Rc<ScrollNestedReceiver> callback, Binding binding)
        : callback_(rstd::move(callback)), binding_(rstd::move(binding)) {}

  public:
    auto active() const -> bool { return binding_.alive(); }
    void disconnect() {
        binding_ = {};
        callback_.reset();
    }
};
}

export namespace vui {
class ScrollState {
    friend class ScrollView;
    friend class ScrollInteraction;
    UiId viewport_;
    ScrollStyle style_;
    bool focus_on_pointer_;
    Signal<void(UserScroll)> user_scrolled_;
    Signal<void(bool)> user_scroll_activity_;
    Option<Box<ScrollDeltaResolver>> resolve_delta_;
    Option<Box<ScrollWheelTargetResolver>> resolve_wheel_target_;
    Option<Box<ScrollSnapLayout>> snap_layout_;
    Rc<ScrollInteraction> interaction_;
    static auto shift(Scalar value, Scalar amount, Scalar step, Scalar maximum) -> Scalar;
    static auto consumed(Scalar change, Scalar step, Scalar amount) -> Scalar;
    auto handle_wheel(EventContext &context, const RoutedEvent &event, ViewportMetrics metrics) -> bool;

    auto on_user_scroll_activity(UiDocument &ui, auto callback) -> Result<Binding, UiError> {
        auto connected = user_scroll_activity_.connect(ui.bindings(), rstd::move(callback));
        return connected.is_ok() ? Result<Binding, UiError>(Ok(rstd::move(connected).unwrap()))
                                 : Result<Binding, UiError>(Err(UiError::Limit));
    }

  public:
    ScrollState(UiId viewport, ScrollStyle style, bool focus_on_pointer = true);
    ScrollState(ScrollState &&);
    ~ScrollState();
    auto style() const -> ScrollStyle { return style_; }
    void configure_prepared(ScrollStyle style) { style_ = style; }
    auto finish_configuration() -> Result<empty, UiError>;
    auto viewport() const -> UiId { return viewport_; }
    auto connect(UiSession &session, UiId root) -> Result<empty, ControlError>;
    void stop();
    auto status() const -> ScrollStatus;
    auto on_user_scrolled(UiDocument &ui, auto callback) -> Result<Binding, UiError> {
        auto connected = user_scrolled_.connect(ui.bindings(), rstd::move(callback));
        return connected.is_ok() ? Result<Binding, UiError>(Ok(rstd::move(connected).unwrap()))
                                 : Result<Binding, UiError>(Err(UiError::Limit));
    }
    auto set_style(UiDocument &ui, ScrollStyle style) -> Result<empty, UiError>;
    auto rebase_offset(UiDocument &ui, Point value) -> Result<empty, UiError>;
    void handle(EventContext &context, const RoutedEvent &event);
};
class ScrollView {
    friend class ScrollbarState;
    static void start_scrollbar_activity(UiDocument &ui, UiId id, ScrollbarActivity &activity);
    static auto scroll_from_scrollbar(UiDocument &ui, UiId id, bool vertical, Scalar position)
        -> Result<empty, UiError>;

  public:
    struct Prepared {
        UiNodeRef node;
        bool created {}, changed {};
    };
    static auto prepare(UiDocument &ui, UiEditBatch &edit, Option<UiId> previous, NodeStyle style, ScrollStyle scroll,
                        Option<NodeStyle> before = {}) -> Result<Prepared, UiError>;
    static auto prepare_state(UiDocument::PreparedEdit &edit, Prepared prepared, ScrollStyle scroll)
        -> Result<empty, UiError>;
    static auto connect(UiSession &session, UiId id) -> Result<empty, ControlError>;
    static auto set_delta_resolver(UiDocument &ui, UiId id, Option<Box<ScrollDeltaResolver>> resolver,
                                   Option<Box<ScrollWheelTargetResolver>> wheel_target = {})
        -> Result<empty, UiError>;
    static auto set_snap_layout(UiDocument &ui, UiId id, Option<Box<ScrollSnapLayout>> layout)
        -> Result<empty, UiError>;
    static auto bind_nested_scroll(UiDocument &ui, UiId id, Box<ScrollNestedCallback> callback,
                                   Option<Box<ScrollNestedDragCallback>> finish = {})
        -> Result<ScrollNestedBinding, UiError>;
    template <class F>
    static auto on_nested_scroll(UiDocument &ui, UiId id, F callback) -> Result<ScrollNestedBinding, UiError> {
        return bind_nested_scroll(ui, id, Box<ScrollNestedCallback>::make(rstd::move(callback)));
    }
    template <class F, class G>
    static auto on_nested_scroll(UiDocument &ui, UiId id, F callback, G finish)
        -> Result<ScrollNestedBinding, UiError> {
        return bind_nested_scroll(ui, id, Box<ScrollNestedCallback>::make(rstd::move(callback)), Some(Box<ScrollNestedDragCallback>::make(rstd::move(finish))));
    }
    static auto finish_configuration(UiDocument &ui, UiId id) -> Result<empty, UiError>;
    static auto on_metrics_changed(UiDocument &ui, UiId id, auto callback) -> Result<Binding, UiError> {
        auto state = ui.state<ScrollState>(id);
        return state ? ui.on_viewport_changed(state->viewport(), rstd::move(callback))
                     : Result<Binding, UiError>(Err(UiError::InvalidId));
    }
    // Programmatic offsets and layout clamping do not emit this input notification.
    static auto on_user_scrolled(UiDocument &ui, UiId id, auto callback) -> Result<Binding, UiError> {
        auto state = ui.state<ScrollState>(id);
        return state ? state->on_user_scrolled(ui, rstd::move(callback))
                     : Result<Binding, UiError>(Err(UiError::InvalidId));
    }
    // Notifies changes only; connecting does not replay the current activity.
    static auto on_user_scroll_activity(UiDocument &ui, UiId id, auto callback) -> Result<Binding, UiError> {
        auto state = ui.state<ScrollState>(id);
        return state ? state->on_user_scroll_activity(ui, rstd::move(callback))
                     : Result<Binding, UiError>(Err(UiError::InvalidId));
    }
    static auto create(UiSession &session, UiId content, NodeStyle style, ScrollStyle scroll = {})
        -> Result<UiId, ControlError>;
    static auto set_offset(UiDocument &ui, UiId id, Point value) -> Result<empty, UiError>;
    static auto rebase_offset(UiDocument &ui, UiId id, Point value) -> Result<empty, UiError>;
    static auto animate_offset(UiDocument &ui, UiId id, Point value, Serial duration_ns)
        -> Result<ScrollAnimation, UiError>;
    static auto retarget_offset(UiDocument &ui, UiId id, const ScrollAnimation &animation, Point value)
        -> Result<empty, UiError>;
    static auto metrics(UiDocument &ui, UiId id) -> Result<ViewportMetrics, UiError>;
    static auto status(UiDocument &ui, UiId id) -> Result<ScrollStatus, UiError>;
    static auto stop(UiDocument &ui, UiId id) -> Result<empty, UiError>;
    static auto content(UiDocument &ui, UiId id) -> Result<Option<UiId>, UiError>;
    static auto attach_content(UiDocument &ui, UiId id, UiId content) -> Result<empty, UiError>;
    static auto set_style(UiDocument &ui, UiId id, ScrollStyle style) -> Result<empty, UiError>;
};
} // namespace vui
