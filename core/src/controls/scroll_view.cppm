export module vui.controls:scroll_view;
import vui;
export import :scroll_types;
import :types;
import :wheel_scroll_motion;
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

namespace vui {
class ScrollInteraction {
    friend class ScrollDeltaLease;
    friend class ScrollState;
    friend class ScrollbarActivity;
    enum class Mode { Idle,
                      Pending,
                      Drag,
                      NestedDrag,
                      Animate,
                      Programmatic,
                      Wheel,
                      WheelDelta } mode_ { Mode::Idle };
    enum class UserActivity { None,
                              Drag,
                              Wheel,
                              Discrete } user_activity_ { UserActivity::None };
    enum class Phase { Rest,
                       Decay,
                       Spring };
    struct Axis {
        Phase phase { Phase::Rest };
        ScalarMotion initial;
        Scalar target {};
        Serial started {};
    } x_, y_;
    struct OffsetAnimation {
        Rc<ScrollAnimationStatus> status;
        Point from, to;
        Serial started, duration;
        bool user_scroll {};
    };
    UiSession &session_;
    UiId root_, viewport_;
    ScrollStyle &style_;
    bool focus_on_pointer_;
    Signal<void(UserScroll)> &changed_;
    Signal<void(bool)> &activity_changed_;
    Option<Box<ScrollDeltaResolver>> &resolve_delta_;
    Option<Box<ScrollSnapLayout>> &snap_layout_;
    rstd::rc::Weak<ScrollInteraction> owner_;
    Serial gesture_ {};
    ParticipantRegistration participant_;
    MotionRegistration motion_;
    Binding pointer_routes_, metrics_, availability_;
    PanRecognizer pan_;
    VelocityTracker tracker_;
    PresentationLease lease_;
    Option<PointerKey> pointer_;
    Option<Transform> inverse_;
    Point anchor_, origin_, last_local_, velocity_, written_, tracked_offset_;
    Size viewport_size_;
    Point maximum_;
    bool geometry_known_ {}, rebase_ {}, boundary_owned_ {};
    Option<UiError> error_;
    Option<OffsetAnimation> animation_;
    Option<detail::WheelScrollMotion> wheel_;
    struct WheelDelta {
        rstd::rc::Weak<ScrollInteraction> owner;
        Serial gesture;
        Box<ScrollDeltaCompletion> complete;
        WheelDelta(rstd::rc::Weak<ScrollInteraction> owner, Serial gesture, Box<ScrollDeltaCompletion> complete)
            : owner(rstd::move(owner)), gesture(gesture), complete(rstd::move(complete)) {}
        ~WheelDelta();
        auto finish() const -> Option<Rc<ScrollInteraction>>;
    };
    Option<Serial> wheel_deadline_;
    DeviceId wheel_device_ {};
    bool publishing_activity_ {};
    Option<Box<ScrollDeltaCompletion>> pending_delta_;
    Point decay_position_;
    Point fling_velocity_;
    bool post_fling_delivered_ {};
    Point pending_decay_delta_;
    Serial pending_decay_time_ {};
    struct EdgeSpring {
        Axis axis;
        bool trailing;
    };
    Option<EdgeSpring> edge_spring_;
    Scalar edge_pull_ {};
    struct NestedOrigin {
        rstd::rc::Weak<ScrollInteraction> owner;
        UiId target;
        Serial gesture;
    };
    struct Ancestor;
    struct NestedRoute {
        ScrollNestedPhase phase;
        UiId source;
        Point consumed, remaining;
        ScrollInteraction *drag_source {};
    };
    struct NestedDragListener {
        UiId node;
        BindingGuard guard;
        rstd::rc::Weak<ScrollNestedReceiver> receiver;
    };
    struct BoundaryHit {
        Scalar velocity;
        Serial time;
    };
    Option<NestedOrigin> nested_origin_;
    Point drag_delta_, nested_remaining_, nested_consumed_;
    Vec<rstd::rc::Weak<ScrollInteraction>> nested_drag_members_;
    Vec<NestedDragListener> nested_drag_listeners_;
    bool nested_scroll_ {}, handoff_pending_ {};
    usize scrollbar_activities_ {};
    auto ui() -> UiDocument & { return session_.document(); }
    static auto bounded(Scalar value, Scalar maximum) -> Scalar {
        return value < 0 ? 0 : value > maximum ? maximum
                                               : value;
    }
    static auto bounded(Point value, Point maximum) -> Point {
        return { bounded(value.x, maximum.x), bounded(value.y, maximum.y) };
    }
    auto masked(Point value) const -> Point {
        return { style_.axes.horizontal ? value.x : 0, style_.axes.vertical ? value.y : 0 };
    }
    auto now() -> Serial {
        auto value = ui().animation_sample_time();
        return value.is_some() ? *value : 0;
    }
    void wake() {
        if (motion_.binding.alive())
            session_.motion().request(motion_.id);
    }
    void set_user_activity(UserActivity activity);
    auto user_active() const -> bool {
        return user_activity_ != UserActivity::None || scrollbar_activities_ != usize();
    }
    void publish_user_activity(bool previous);
    auto reset_motion(bool clamp, bool release, bool request) -> bool;
    auto interrupt_for_wheel() -> bool;
    auto reserve_wheel_delta() -> ScrollDeltaLease { return ScrollDeltaLease(owner_, gesture_); }
    auto begin_wheel_delta(Serial gesture) -> bool;
    void wheel_moved(DeviceId device);
    void wheel_ended(DeviceId device, ScrollPhase phase, Option<bool> momentum);
    auto acquire(TakeoverPolicy policy = TakeoverPolicy::PreserveCurrent) -> bool;
    auto owns_delta(Serial gesture) -> bool;
    auto local_event(const InputSnapshot &snapshot, const InputEvent &input) -> Option<InputEvent>;
    auto drag_value(Point position, const ViewportMetrics &metrics) const -> Point;
    void track(InputEvent event, const ViewportMetrics &metrics, Point actual, bool measured);
    auto write(Point value, const ViewportMetrics &metrics) -> bool;
    auto single_axis() const -> bool { return style_.axes.horizontal != style_.axes.vertical; }
    auto uses_scroll_deltas() const -> bool { return resolve_delta_ || nested_scroll_ || mode_ == Mode::NestedDrag; }
    auto uses_elastic_deltas() const -> bool {
        return uses_scroll_deltas() && single_axis() && style_.motion.movement == ScrollMovement::Elastic;
    }
    auto along(Point value) const -> Scalar { return style_.axes.horizontal ? value.x : value.y; }
    auto along(Size value) const -> Scalar { return style_.axes.horizontal ? value.width : value.height; }
    auto main_axis(Scalar value) const -> Point { return style_.axes.horizontal ? Point { value, 0 } : Point { 0, value }; }
    auto overscroll(const ViewportMetrics &metrics) const -> Scalar {
        const auto offset = along(metrics.offset);
        return offset - bounded(offset, along(metrics.maximum));
    }
    auto rubber(Scalar delta, Scalar extent) const -> Scalar;
    auto recover_pull(const ViewportMetrics &metrics) const -> Scalar;
    auto write_pull(Scalar pull, const ViewportMetrics &metrics) -> bool;
    auto drag_by(Point delta, const ViewportMetrics &metrics) -> bool;
    auto consume_drag(Point delta, ViewportMetrics metrics) -> bool;
    auto ancestor(Point delta, const ScrollInteraction *drag, bool test_range = true, NestedRoute *route = nullptr)
        -> Option<Ancestor>;
    void notify_nested(const InputSnapshot &snapshot, UiId node, NestedRoute &route);
    auto has_nested_connection() -> bool;
    auto pre_nested(ScrollNestedPhase phase, Point amount) -> Point;
    auto accepts_nested_drag(const ScrollInteraction &origin) const -> bool;
    auto matches_origin(const ScrollInteraction &origin) const -> bool;
    auto offer_drag(Point remaining, const ViewportMetrics &metrics) -> bool;
    void release_nested_drag();
    void finish_nested_drag(ScrollNestedDragEnd end);
    auto boundary_hit(const Axis &axis, Scalar edge, Serial time) const -> BoundaryHit;
    auto start_boundary_spring(Scalar remaining, const ViewportMetrics &metrics, BoundaryHit hit, Serial time) -> bool;
    auto dispatch_post_fling(Point consumed, Point available, Serial hit) -> Result<Point, UiError>;
    auto handoff_fling(Point velocity, Point remaining, const ViewportMetrics &metrics, Serial hit, Serial time,
                       bool complete) -> bool;
    auto reached_boundary(Point remaining, const ViewportMetrics &metrics, Serial time) -> bool;
    auto sample_edge_spring(const ViewportMetrics &metrics, Serial time) -> bool;
    auto resolve_delta(Point delta, const ViewportMetrics &metrics) -> Result<Option<ScrollDeltaResolution>, UiError>;
    void spring(Axis &axis, Scalar value, Scalar velocity, Scalar target, Serial started) {
        axis = { Phase::Spring, { value, velocity }, target, started };
    }
    void begin_axis(Axis &axis, Scalar value, Scalar velocity, Scalar maximum, bool enabled, Serial started);
    void begin_motion(const ViewportMetrics &metrics, Point velocity, Serial started, bool transferred = false);
    auto sample_axis(Axis &axis, Scalar maximum, Serial time) -> ScalarMotion;
    auto decay_sample(const Axis &axis, Serial elapsed) const -> ScalarMotion;
    auto decay_hit_time(const Axis &axis, Scalar edge, Serial elapsed) const -> Serial;
    auto begin_snap(const ViewportMetrics &metrics, Serial time) -> bool;
    void finish_fling();
    auto sample_scroll_deltas(MotionContext &context, const ViewportMetrics &metrics)
        -> Result<MotionStatus, MotionError>;
    void restart_animation(Point from, Serial time);
    auto sample_animation(MotionContext &context, const ViewportMetrics &metrics) -> Result<MotionStatus, MotionError>;
    auto sample_wheel(MotionContext &context, const ViewportMetrics &metrics) -> Result<MotionStatus, MotionError>;
    auto sample_motion(MotionContext &context) -> Result<MotionStatus, MotionError>;
    auto moving() const -> bool {
        return mode_ == Mode::Animate || mode_ == Mode::Programmatic || mode_ == Mode::Wheel;
    }
    void press(EventContext &, const RoutedEvent &event);
    void pending_up(EventContext &, const RoutedEvent &event);

  public:
    ScrollInteraction(UiSession &session, UiId root, UiId viewport, ScrollStyle &style, bool focus_on_pointer,
                      Signal<void(UserScroll)> &changed, Signal<void(bool)> &activity_changed,
                      Option<Box<ScrollDeltaResolver>> &resolve_delta, Option<Box<ScrollSnapLayout>> &snap_layout)
        : session_(session), root_(root), viewport_(viewport), style_(style), focus_on_pointer_(focus_on_pointer),
          changed_(changed), activity_changed_(activity_changed), resolve_delta_(resolve_delta),
          snap_layout_(snap_layout) {
        configure();
    }
    ~ScrollInteraction();
    void configure() {
        if (style_.line_step == ScrollStyle::automatic_line_step)
            (void)ui().default_text_line_size();
        pan_ = PanRecognizer({ style_.motion.threshold, style_.axes.horizontal && style_.axes.vertical ? PanAxis::Free : style_.axes.horizontal ? PanAxis::Horizontal
                                                                                                                                                : PanAxis::Vertical });
        inverse_ = None();
    }
    static auto make(UiSession &session, UiId root, UiId viewport, ScrollStyle &style, bool focus_on_pointer,
                     Signal<void(UserScroll)> &changed, Signal<void(bool)> &activity_changed,
                     Option<Box<ScrollDeltaResolver>> &resolve_delta, Option<Box<ScrollSnapLayout>> &snap_layout)
        -> Result<Rc<ScrollInteraction>, ControlError>;
    void stop(bool clamp = true, bool release = true, bool request = true);
    auto rebase_offset(Point value) -> Result<empty, UiError>;
    auto animate_offset(Point value, Serial duration_ns) -> Result<ScrollAnimation, UiError>;
    auto planned_wheel_offset(const ViewportMetrics &metrics) const -> Point;
    auto animate_wheel(Point delta, const ViewportMetrics &metrics) -> Result<Point, UiError>;
    auto retarget_offset(const ScrollAnimation &animation, Point value) -> Result<empty, UiError>;
    auto describe_semantics() const -> Result<empty, UiError>;
    auto status() const -> ScrollStatus {
        const bool dragging = mode_ == Mode::Drag || mode_ == Mode::NestedDrag;
        const bool scrollbar = scrollbar_activities_ != usize();
        return { dragging, moving(), velocity_, error_, scrollbar, dragging || scrollbar || mode_ == Mode::WheelDelta || user_activity_ != UserActivity::None };
    }
    auto observe(InputContext &context, const InputPacket &packet) -> InputDecision;
    void cancel(InputContext &context, CancelReason reason) {
        pan_.cancel(context, reason);
        tracker_.remove(context.pointer());
        if (pointer_ == Some(PointerKey(context.pointer())))
            stop(true, false);
    }
    auto handle(EventContext &context, const RoutedEvent &event) -> bool;
    auto sample(MotionContext &context, FrameTiming) -> Result<MotionStatus, MotionError>;
};
} // namespace vui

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
    Option<Rc<ScrollInteraction>> interaction_;
    static auto shift(Scalar value, Scalar amount, Scalar step, Scalar maximum) -> Scalar;
    static auto consumed(Scalar change, Scalar step, Scalar amount) -> Scalar;
    auto handle_wheel(EventContext &context, const RoutedEvent &event, ViewportMetrics metrics) -> bool;

    auto on_user_scroll_activity(UiDocument &ui, auto callback) -> Result<Binding, UiError> {
        auto connected = user_scroll_activity_.connect(ui.bindings(), rstd::move(callback));
        return connected.is_ok() ? Result<Binding, UiError>(Ok(rstd::move(connected).unwrap()))
                                 : Result<Binding, UiError>(Err(UiError::Limit));
    }

  public:
    ScrollState(UiId viewport, ScrollStyle style, bool focus_on_pointer = true)
        : viewport_(viewport), style_(style), focus_on_pointer_(focus_on_pointer) {}
    auto style() const -> ScrollStyle { return style_; }
    void configure_prepared(ScrollStyle style) { style_ = style; }
    auto finish_configuration() -> Result<empty, UiError>;
    auto viewport() const -> UiId { return viewport_; }
    auto connect(UiSession &session, UiId root) -> Result<empty, ControlError>;
    void stop() {
        if (interaction_.is_some())
            interaction_->get()->stop();
    }
    auto status() const -> ScrollStatus {
        return interaction_.is_some() ? interaction_->get()->status() : ScrollStatus {};
    }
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
    static auto connect(UiSession &session, UiId id) -> Result<empty, ControlError> {
        auto state = session.document().state<ScrollState>(id);
        return state ? state->connect(session, id)
                     : Result<empty, ControlError>(Err(ControlError { Some(UiError::InvalidId), {} }));
    }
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
    static auto finish_configuration(UiDocument &ui, UiId id) -> Result<empty, UiError> {
        auto state = ui.state<ScrollState>(id);
        return state ? state->finish_configuration() : Result<empty, UiError>(Err(UiError::InvalidId));
    }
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
    static auto status(UiDocument &ui, UiId id) -> Result<ScrollStatus, UiError> {
        auto state = ui.state<ScrollState>(id);
        return state ? Result<ScrollStatus, UiError>(Ok(state->status()))
                     : Result<ScrollStatus, UiError>(Err(UiError::InvalidId));
    }
    static auto stop(UiDocument &ui, UiId id) -> Result<empty, UiError> {
        auto state = ui.state<ScrollState>(id);
        if (!state)
            return Err(UiError::InvalidId);
        state->stop();
        return Ok(empty {});
    }
    static auto content(UiDocument &ui, UiId id) -> Result<Option<UiId>, UiError>;
    static auto attach_content(UiDocument &ui, UiId id, UiId content) -> Result<empty, UiError>;
    static auto set_style(UiDocument &ui, UiId id, ScrollStyle style) -> Result<empty, UiError>;
};
} // namespace vui
