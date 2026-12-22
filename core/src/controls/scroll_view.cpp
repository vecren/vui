module vui.controls;
import rstd;
import :scroll_view;
import :wheel_scroll_motion;
using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::rc::Rc;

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

ScrollState::ScrollState(UiId viewport, ScrollStyle style, bool focus_on_pointer)
    : viewport_(viewport), style_(style), focus_on_pointer_(focus_on_pointer) {}

ScrollState::ScrollState(ScrollState &&) = default;
ScrollState::~ScrollState() = default;

void ScrollState::stop() {
    if (interaction_)
        interaction_.get()->stop();
}

auto ScrollState::status() const -> ScrollStatus {
    return interaction_ ? interaction_.get()->status() : ScrollStatus {};
}

auto ScrollView::connect(UiSession &session, UiId id) -> Result<empty, ControlError> {
    auto state = session.document().state<ScrollState>(id);
    return state ? state->connect(session, id)
                 : Result<empty, ControlError>(Err(ControlError { Some(UiError::InvalidId), {} }));
}

auto ScrollView::finish_configuration(UiDocument &ui, UiId id) -> Result<empty, UiError> {
    auto state = ui.state<ScrollState>(id);
    return state ? state->finish_configuration() : Result<empty, UiError>(Err(UiError::InvalidId));
}

auto ScrollView::status(UiDocument &ui, UiId id) -> Result<ScrollStatus, UiError> {
    auto state = ui.state<ScrollState>(id);
    return state ? Result<ScrollStatus, UiError>(Ok(state->status()))
                 : Result<ScrollStatus, UiError>(Err(UiError::InvalidId));
}

auto ScrollView::stop(UiDocument &ui, UiId id) -> Result<empty, UiError> {
    auto state = ui.state<ScrollState>(id);
    if (!state)
        return Err(UiError::InvalidId);
    state->stop();
    return Ok(empty {});
}

namespace {
constexpr Serial wheel_quiet_ns = 160'000'000;

auto wheel_deadline(Serial time) -> Serial { return time + rstd::cmp::min(wheel_quiet_ns, ~Serial {} - time); }
auto difference(Point a, Point b) -> Point { return { a.x - b.x, a.y - b.y }; }
auto sum(Point a, Point b) -> Point { return { a.x + b.x, a.y + b.y }; }

struct NestedConnection {
    rstd::rc::Weak<ScrollNestedReceiver> callback;
    BindingGuard guard;
};

auto nested_connection(UiDocument &document, UiId node) -> NestedConnection * {
    auto value = document.state<NestedConnection>(node, { rstd::any::TypeId::of<NestedConnection>(), 0 });
    return value && value->guard.alive() ? value : nullptr;
}

auto map_delta(const Transform &transform, Point delta) -> Point {
    return { transform.a * delta.x + transform.c * delta.y, transform.b * delta.x + transform.d * delta.y };
}

auto same_linear(const Transform &a, const Transform &b) -> bool {
    return a.a == b.a && a.b == b.b && a.c == b.c && a.d == b.d;
}

auto transfer_delta(const InputSnapshot &snapshot, UiId from, UiId to, Point delta) -> Option<Point> {
    auto source = snapshot.content_to_surface(from);
    auto target = snapshot.content_to_surface(to);
    if (source.is_err() || target.is_err())
        return None();
    auto inverse = target->inverse();
    if (!inverse)
        return None();
    const auto result = map_delta(*inverse, map_delta(*source, delta));
    return finite(result.x) && finite(result.y) ? Some(Point(result)) : None<Point>();
}
}

auto ScrollDeltaLease::write(Point offset, const ViewportMetrics &metrics) const -> Result<empty, UiError> {
    auto owner = owner_.upgrade();
    if (!owner || !owner->get()->owns_delta(gesture_))
        return Err(UiError::Cancelled);
    if (!owner->get()->write(offset, metrics))
        return Err(owner->get()->error_.unwrap_or(UiError::PropertyOwned));
    return Ok(empty {});
}

auto ScrollDeltaLease::reached_boundary(Point remaining, const ViewportMetrics &metrics) const
    -> Result<empty, UiError> {
    auto owner = owner_.upgrade();
    if (!owner || !owner->get()->owns_delta(gesture_))
        return Ok(empty {});
    auto &interaction = *owner->get();
    if (!interaction.reached_boundary(remaining, metrics, interaction.pending_decay_time_))
        return Err(interaction.error_.unwrap_or(UiError::PropertyOwned));
    return Ok(empty {});
}

ScrollInteraction::~ScrollInteraction() {
    release_nested_drag();
    finish_nested_drag(ScrollNestedDragEnd::Cancelled);
    if (animation_)
        *animation_->status.get() = ScrollAnimationStatus::Cancelled;
}

void ScrollInteraction::set_user_activity(UserActivity activity) {
    const auto previous = user_active();
    user_activity_ = activity;
    if (activity != UserActivity::Wheel)
        wheel_deadline_ = None();
    publish_user_activity(previous);
}

void ScrollInteraction::publish_user_activity(bool previous) {
    if (publishing_activity_ || previous == user_active() || !ui().lifetime().alive() || !ui().valid(root_))
        return;

    auto route = ui().acquire_route();
    publishing_activity_ = true;
    do {
        previous = user_active();
        activity_changed_.emit(previous).unwrap();
    } while (previous != user_active());
    publishing_activity_ = false;
}

auto ScrollbarActivity::active() const -> bool { return owner_.upgrade().is_some(); }

void ScrollbarActivity::start(const Rc<ScrollInteraction> &owner) {
    if (active())
        return;
    owner_ = owner.downgrade();
    auto writable = owner;
    const auto previous = writable->user_active();
    ++writable.get()->scrollbar_activities_;
    writable.get()->publish_user_activity(previous);
}

void ScrollbarActivity::reset() {
    auto owner = rstd::exchange(owner_, rstd::rc::Weak<ScrollInteraction> {}).upgrade();
    if (!owner)
        return;
    auto &interaction = *owner->get();
    const auto previous = interaction.user_active();
    --interaction.scrollbar_activities_;
    interaction.publish_user_activity(previous);
}

auto ScrollInteraction::interrupt_for_wheel() -> bool {
    if (mode_ == Mode::Idle)
        return true;
    if (mode_ == Mode::Wheel) {
        if (!wheel_deadline_)
            wheel_deadline_ = Some(wheel_deadline(now()));
        return reset_motion(true, true, true);
    }
    stop();
    return mode_ == Mode::Idle;
}

auto ScrollInteraction::begin_wheel_delta(Serial gesture) -> bool {
    if (gesture != gesture_ || mode_ != Mode::Idle || !acquire(TakeoverPolicy::RejectOccupied))
        return false;
    mode_ = Mode::WheelDelta;
    return true;
}

ScrollInteraction::WheelDelta::~WheelDelta() { (void)finish(); }

auto ScrollInteraction::WheelDelta::finish() const -> Option<Rc<ScrollInteraction>> {
    auto live = owner.upgrade();
    if (!live || (*live)->gesture_ != gesture || (*live)->mode_ != Mode::WheelDelta)
        return None();
    auto &value = *live->get();
    const bool owned = value.lease_.active();
    value.lease_.revoke();
    value.mode_ = Mode::Idle;
    ++value.gesture_;
    return owned ? rstd::move(live) : None<Rc<ScrollInteraction>>();
}

void ScrollInteraction::wheel_moved(DeviceId device) {
    const bool schedule = user_activity_ != UserActivity::Wheel || !wheel_deadline_;
    wheel_device_ = device;
    wheel_deadline_ = Some(wheel_deadline(now()));
    if (schedule && mode_ != Mode::Wheel)
        wake();
    set_user_activity(UserActivity::Wheel);
}

void ScrollInteraction::wheel_ended(DeviceId device, ScrollPhase phase, Option<bool> momentum) {
    if (phase != ScrollPhase::End || user_activity_ != UserActivity::Wheel || wheel_device_ != device)
        return;
    // A native contact end can be followed by native momentum from the same device.
    if (momentum == Some(false)) {
        wheel_deadline_ = Some(wheel_deadline(now()));
        return;
    }
    wheel_deadline_ = None();
    if (mode_ != Mode::Wheel) {
        wake();
        set_user_activity(UserActivity::None);
    }
}

auto ScrollInteraction::acquire(TakeoverPolicy policy) -> bool {
    if (lease_.active())
        return true;
    PropertyKey key { viewport_, PresentationProperty::ViewportOffset };
    auto value = ui().take_over(slice<PropertyKey>::from_raw_parts(&key, usize(1)), policy);
    if (value.is_err()) {
        error_ = Some(value.unwrap_err());
        return false;
    }
    lease_ = rstd::move(value).unwrap();
    return true;
}

auto ScrollInteraction::owns_delta(Serial gesture) -> bool {
    if (gesture_ != gesture || !lease_.active())
        return false;
    if (mode_ != Mode::NestedDrag)
        return true;
    auto origin = nested_origin_->owner.upgrade();
    if (origin && (*origin)->mode_ == Mode::Drag && matches_origin(**origin) &&
        session_.input().pointer_available((*origin)->root_) &&
        ui().is_descendant(root_, (*origin)->root_).unwrap_or(false))
        return true;
    stop(true, false, false);
    return false;
}

auto ScrollInteraction::local_event(const InputSnapshot &snapshot, const InputEvent &input) -> Option<InputEvent> {
    auto transform = snapshot.content_to_surface(root_);
    if (transform.is_err())
        return None();
    auto inverse = transform->inverse();
    if (inverse.is_none())
        return None();
    auto local = inverse->map(input.position);
    if (!finite(local.x) || !finite(local.y))
        return None();
    bool reset = inverse_ && (uses_scroll_deltas() ? !same_linear(*inverse_, *inverse) : *inverse_ != *inverse);
    if (reset && (mode_ == Mode::Drag || mode_ == Mode::Pending)) {
        auto metrics = ui().viewport_metrics(viewport_);
        if (metrics.is_ok()) {
            origin_ = metrics->offset;
            anchor_ = local;
            last_local_ = uses_scroll_deltas() ? map_delta(*inverse, input.position) : local;
        }
        tracker_.remove({ input.device, input.pointer });
        if (mode_ == Mode::Pending) {
            pan_ =
                PanRecognizer({ style_.motion.threshold, style_.axes.horizontal && style_.axes.vertical ? PanAxis::Free : style_.axes.horizontal ? PanAxis::Horizontal
                                                                                                                                                 : PanAxis::Vertical });
            auto down = input;
            down.type = EventType::PointerDown;
            down.position = local;
            InputContext context(snapshot, {}, { input.device, input.pointer });
            pan_.observe(context, { rstd::move(down), root_ });
        }
    }
    inverse_ = inverse;
    auto result = input;
    result.position = local;
    if (reset)
        result.history = {};
    return Some(rstd::move(result));
}

auto ScrollInteraction::drag_value(Point position, const ViewportMetrics &metrics) const -> Point {
    auto raw = masked({ origin_.x - (position.x - anchor_.x), origin_.y - (position.y - anchor_.y) });
    auto result = bounded(raw, metrics.maximum);
    if (style_.motion.movement == ScrollMovement::Elastic) {
        result.x += rubber(raw.x - result.x, metrics.viewport.width);
        result.y += rubber(raw.y - result.y, metrics.viewport.height);
    }
    return masked(result);
}

auto ScrollInteraction::rubber(Scalar delta, Scalar extent) const -> Scalar {
    if (extent <= 0)
        return 0;
    const auto amount = (1 - 1 / (1 + rstd::f64(delta).abs().to_primitive() * .55 / extent)) * extent * style_.motion.rubber_scale;
    return delta < 0 ? -amount : amount;
}

auto ScrollInteraction::recover_pull(const ViewportMetrics &metrics) const -> Scalar {
    const auto extent = along(metrics.viewport);
    const auto capacity = extent * style_.motion.rubber_scale;
    if (capacity <= 0)
        return 0;
    const auto stretch = overscroll(metrics);
    const auto ratio = bounded(rstd::f64(stretch).abs().to_primitive() / capacity, .99);
    return (stretch < 0 ? -1 : 1) * extent * ratio / (.55 * (1 - ratio));
}

auto ScrollInteraction::write_pull(Scalar pull, const ViewportMetrics &metrics) -> bool {
    edge_pull_ = pull;
    const auto extent = along(metrics.viewport);
    const auto offset = bounded(along(metrics.offset), along(metrics.maximum)) + rubber(pull, extent);
    return offset == along(metrics.offset) || write(main_axis(offset), metrics);
}

struct ScrollInteraction::Ancestor {
    Rc<ScrollInteraction> owner;
    Point delta, remainder, consumed;
    ViewportMetrics metrics;
};

auto ScrollInteraction::drag_by(Point delta, const ViewportMetrics &before) -> bool {
    if (!finite(delta.x) || !finite(delta.y)) {
        error_ = Some(UiError::InvalidValue);
        return false;
    }
    const auto gesture = gesture_;
    if (nested_scroll_)
        delta = pre_nested(ScrollNestedPhase::PreScroll, delta);
    if (gesture != gesture_)
        return true;
    if (delta == Point {}) {
        if (nested_scroll_) {
            NestedRoute route { ScrollNestedPhase::PostScroll, root_, {}, {}, this };
            (void)ancestor({}, this, true, &route);
        }
        return true;
    }
    auto metrics = before;
    if (uses_elastic_deltas()) {
        const auto stretch = overscroll(metrics);
        if (stretch) {
            if (!edge_pull_ || (edge_pull_ > 0) != (stretch > 0))
                edge_pull_ = recover_pull(metrics);
            const auto next = edge_pull_ + along(delta);
            if (!next || (next > 0) == (edge_pull_ > 0))
                return write_pull(next, metrics);
            if (!write_pull(0, metrics))
                return false;
            metrics.offset = bounded(metrics.offset, metrics.maximum);
            delta = main_axis(next);
        } else {
            edge_pull_ = 0;
        }
    }
    if (gesture != gesture_)
        return true;
    return consume_drag(delta, metrics);
}

auto ScrollInteraction::consume_drag(Point delta, ViewportMetrics metrics) -> bool {
    pending_delta_ = None();
    drag_delta_ = delta;
    const auto gesture = gesture_;
    auto result = resolve_delta(delta, metrics);
    if (gesture != gesture_)
        return true;
    if (result.is_err()) {
        error_ = Some(result.unwrap_err());
        return false;
    }
    if (auto resolved = result.unwrap(); resolved) {
        if (resolved->after_layout) {
            pending_delta_ = rstd::move(resolved->after_layout);
            return true;
        }
        const auto moved = resolved->consumed;
        const Point offset { metrics.offset.x + moved.x, metrics.offset.y + moved.y };
        if (moved != Point {} && !write(offset, metrics))
            return false;
        if (gesture != gesture_)
            return true;
        metrics.offset = offset;
        return reached_boundary(difference(delta, moved), metrics, 0);
    }
    const auto offset = bounded({ metrics.offset.x + delta.x, metrics.offset.y + delta.y }, metrics.maximum);
    return offset == metrics.offset || write(offset, metrics);
}

void ScrollInteraction::track(InputEvent event, const ViewportMetrics &metrics, Point actual, bool measured) {
    Vec<PointerSample> history;
    for (auto sample : event.history) {
        const auto local = inverse_->map(sample.position);
        if (measured) {
            const auto vector = map_delta(*inverse_, sample.position);
            sample.position = { -vector.x, -vector.y };
        } else {
            sample.position = drag_value(local, metrics);
        }
        history.push(rstd::move(sample));
    }
    event.history = history.as_slice();
    event.position = measured ? Point { inverse_->tx - event.position.x, inverse_->ty - event.position.y } : actual;
    tracker_.add(event);
    tracked_offset_ = actual;
}

auto ScrollInteraction::write(Point value, const ViewportMetrics &metrics) -> bool {
    PresentationBatch batch;
    batch.viewport_offset(viewport_, value);
    auto result = ui().write_presentation(lease_, batch);
    if (result.is_err()) {
        error_ = Some(result.unwrap_err());
        return false;
    }
    written_ = value;
    if (value != metrics.offset && mode_ != Mode::WheelDelta) {
        if (mode_ == Mode::NestedDrag)
            set_user_activity(UserActivity::Drag);
        changed_.emit({ value, metrics.maximum }).unwrap();
    }
    return true;
}

auto ScrollInteraction::resolve_delta(Point delta, const ViewportMetrics &metrics)
    -> Result<Option<ScrollDeltaResolution>, UiError> {
    if (!uses_scroll_deltas())
        return Ok(None<ScrollDeltaResolution>());
    if (resolve_delta_)
        return (**resolve_delta_)(masked(delta), metrics, true, Some(ScrollDeltaLease(owner_, gesture_)));
    const auto target = bounded(masked({ metrics.offset.x + delta.x, metrics.offset.y + delta.y }), metrics.maximum);
    return Ok(Some(ScrollDeltaResolution { difference(target, metrics.offset), {} }));
}

auto ScrollInteraction::matches_origin(const ScrollInteraction &origin) const -> bool {
    return nested_origin_ && nested_origin_->target == origin.root_ && nested_origin_->gesture == origin.gesture_;
}

auto ScrollInteraction::accepts_nested_drag(const ScrollInteraction &origin) const -> bool {
    return mode_ == Mode::Idle || (mode_ == Mode::Pending && pointer_ == origin.pointer_) ||
           (mode_ == Mode::NestedDrag && matches_origin(origin));
}

void ScrollInteraction::notify_nested(const InputSnapshot &snapshot, UiId node, NestedRoute &route) {
    auto connection = nested_connection(ui(), node);
    if (!connection || !session_.input().pointer_available(node))
        return;
    auto callback = connection->callback.upgrade();
    if (!callback)
        return;
    auto available = transfer_delta(snapshot, root_, node, route.remaining);
    auto consumed = transfer_delta(snapshot, root_, node, route.consumed);
    if (!available || !consumed)
        return;
    if (route.drag_source && callback->get()->finish) {
        auto &listeners = route.drag_source->nested_drag_listeners_;
        bool tracked = false;
        for (const auto &listener : listeners) {
            if (listener.node == node && listener.guard.same_binding(connection->guard)) {
                tracked = true;
                break;
            }
        }
        if (!tracked)
            listeners.push(NestedDragListener { node, connection->guard, connection->callback.clone() });
    }
    const ScrollNestedOffer offer { route.source, *consumed, *available };
    const auto taken = (*callback->get()->invoke)(route.phase, offer);
    DeltaOffer valid(*available);
    if (valid.consume(taken).is_err())
        return;
    auto returned = transfer_delta(snapshot, node, root_, valid.remaining);
    if (!returned)
        return;
    route.consumed = sum(route.consumed, difference(route.remaining, *returned));
    route.remaining = *returned;
}

auto ScrollInteraction::has_nested_connection() -> bool {
    auto cursor = root_;
    for (;;) {
        auto relation = ui().parent_relation(cursor);
        if (relation.is_err() || !*relation)
            break;
        cursor = (**relation).parent;
        if (nested_connection(ui(), cursor))
            return true;
    }
    return false;
}

auto ScrollInteraction::pre_nested(ScrollNestedPhase phase, Point amount) -> Point {
    auto snapshot = session_.input().snapshot();
    if (!snapshot)
        return amount;
    Vec<UiId> connections;
    auto cursor = root_;
    for (;;) {
        auto relation = ui().parent_relation(cursor);
        if (relation.is_err() || !*relation)
            break;
        cursor = (**relation).parent;
        if (nested_connection(ui(), cursor))
            connections.push(UiId(cursor));
    }
    NestedRoute route { phase, root_, {}, amount, phase == ScrollNestedPhase::PreScroll && mode_ == Mode::Drag ? this : nullptr };
    const auto gesture = gesture_;
    for (auto i = connections.len(); i != usize() && gesture_ == gesture;)
        notify_nested(*snapshot, connections[--i], route);
    return route.remaining;
}

auto ScrollInteraction::ancestor(Point delta, const ScrollInteraction *drag, bool test_range, NestedRoute *route)
    -> Option<Ancestor> {
    if (delta == Point {} && !route)
        return None();
    const auto snapshot = session_.input().snapshot();
    if (!snapshot || !session_.input().pointer_available(root_))
        return None();
    const auto gesture = gesture_;
    auto cursor = root_;
    for (;;) {
        auto relation = ui().parent_relation(cursor);
        if (relation.is_err() || !*relation)
            break;
        cursor = (**relation).parent;
        if (route) {
            notify_nested(*snapshot, cursor, *route);
            if (gesture_ != gesture)
                return None();
            delta = route->remaining;
        }
        if (delta == Point {})
            continue;
        auto state = ui().state<ScrollState>(cursor);
        if (!state || !state->interaction_ || !state->style_.user_scroll_enabled || !state->style_.motion.enabled ||
            !session_.input().pointer_available(cursor))
            continue;
        auto parent = state->interaction_.clone();
        if (drag ? !parent->accepts_nested_drag(*drag)
                 : parent->mode_ != Mode::Idle || !parent->style_.motion.inertia ||
                       (!parent->style_.motion.fling && !parent->style_.motion.deceleration_rate))
            continue;
        auto mapped = transfer_delta(*snapshot, root_, cursor, delta);
        if (!mapped)
            continue;
        const auto projected = parent->masked(*mapped);
        if (rstd::f64(projected.x).abs().to_primitive() + rstd::f64(projected.y).abs().to_primitive() <= 1e-6)
            continue;
        auto metrics = ui().viewport_metrics(parent->viewport_);
        if (metrics.is_err())
            continue;
        if (test_range) {
            if (parent->resolve_delta_) {
                auto resolved = (**parent->resolve_delta_)(projected, *metrics, false, {});
                if (resolved.is_err() || (*resolved && (*resolved)->consumed == Point {}))
                    continue;
            } else {
                const auto offset = bounded(metrics->offset, metrics->maximum);
                if (bounded(sum(offset, projected), metrics->maximum) == offset)
                    continue;
            }
        }
        const auto consumed =
            route ? transfer_delta(*snapshot, root_, cursor, route->consumed).unwrap_or(Point {}) : Point {};
        return Some(Ancestor { rstd::move(parent), projected, difference(*mapped, projected), consumed, *metrics });
    }
    return None();
}

auto ScrollInteraction::offer_drag(Point remaining, const ViewportMetrics &metrics) -> bool {
    auto source = nested_origin_ ? nested_origin_->owner.upgrade() : owner_.upgrade();
    if (!source || (*source)->mode_ != Mode::Drag || (nested_origin_ && !matches_origin(**source)))
        return true;
    const auto consumed = sum(nested_consumed_, difference(drag_delta_, remaining));
    remaining = sum(remaining, nested_remaining_);
    nested_remaining_ = {};
    nested_consumed_ = {};
    const auto gesture = gesture_;
    NestedRoute route { ScrollNestedPhase::PostScroll, (*source)->root_, consumed, remaining, source->get() };
    auto next = nested_scroll_ || mode_ == Mode::NestedDrag ? ancestor(remaining, source->get(), true, &route)
                                                            : None<Ancestor>();
    if (gesture_ != gesture || (*source)->mode_ != Mode::Drag)
        return true;
    if (next) {
        auto &parent = *next->owner.get();
        if (parent.mode_ != Mode::NestedDrag) {
            parent.stop(true, false, false);
            if (gesture_ != gesture || (*source)->mode_ != Mode::Drag || parent.mode_ != Mode::Idle)
                return true;
            if (!parent.acquire())
                return false;
            parent.mode_ = Mode::NestedDrag;
            parent.nested_origin_ = Some(NestedOrigin { (*source)->owner_, (*source)->root_, (*source)->gesture_ });
            source->get()->nested_drag_members_.push(next->owner.downgrade());
            next->metrics.offset = bounded(next->metrics.offset, next->metrics.maximum);
            next->metrics.boundary = ViewportBoundary::Clamped;
        }
        parent.nested_remaining_ = next->remainder;
        parent.nested_consumed_ = next->consumed;
        return parent.consume_drag(next->delta, next->metrics);
    }
    remaining = route.remaining;
    if (!(*source)->uses_elastic_deltas())
        return true;
    if (source->get() == this)
        return write_pull(along(remaining), metrics);
    auto snapshot = session_.input().snapshot();
    if (!snapshot)
        return true;
    auto returned = transfer_delta(*snapshot, root_, (*source)->root_, remaining);
    auto owner_metrics = ui().viewport_metrics((*source)->viewport_);
    if (!returned || owner_metrics.is_err())
        return true;
    return source->get()->write_pull((*source)->along(*returned), *owner_metrics);
}

void ScrollInteraction::release_nested_drag() {
    auto members = rstd::exchange(nested_drag_members_, Vec<rstd::rc::Weak<ScrollInteraction>> {});
    for (const auto &member : members)
        if (auto owner = member.upgrade(); owner && (*owner)->matches_origin(*this))
            owner->get()->stop(true, false, false);
}

void ScrollInteraction::finish_nested_drag(ScrollNestedDragEnd end) {
    auto listeners = rstd::exchange(nested_drag_listeners_, Vec<NestedDragListener> {});
    for (const auto &listener : listeners) {
        if (!listener.guard.alive())
            continue;
        auto receiver = listener.receiver.upgrade();
        if (!receiver)
            continue;
        const ScrollNestedDragFinish event {
            root_,
            session_.input().pointer_available(listener.node) ? end : ScrollNestedDragEnd::Cancelled
        };
        (**receiver->get()->finish)(event);
    }
}

auto ScrollInteraction::rebase_offset(Point value) -> Result<empty, UiError> {
    if (!lease_.active())
        return ui().set_viewport_offset(viewport_, value);
    PresentationBatch batch;
    batch.viewport_offset(viewport_, value);
    auto result = ui().write_presentation(lease_, batch);
    if (result.is_ok()) {
        if (wheel_)
            wheel_->shift(difference(value, written_));
        written_ = value;
        if (mode_ == Mode::Programmatic)
            restart_animation(value, now());
        else if (mode_ != Mode::Wheel)
            rebase_ = true;
    }
    return result;
}

auto ScrollInteraction::animate_offset(Point value, Serial duration_ns) -> Result<ScrollAnimation, UiError> {
    if (!finite(value.x) || !finite(value.y) || !duration_ns)
        return Err(UiError::InvalidValue);
    if (status().user_active)
        return Ok(ScrollAnimation(Rc<ScrollAnimationStatus> {}));
    auto metrics = ui().viewport_metrics(viewport_);
    if (metrics.is_err())
        return Err(metrics.unwrap_err());

    stop();
    if (mode_ != Mode::Idle)
        return Err(UiError::Cancelled);
    error_ = None();
    if (!acquire())
        return Err(*error_);
    auto status = rstd::rc::make_rc<ScrollAnimationStatus>(ScrollAnimationStatus::Running);
    animation_ = Some(
        OffsetAnimation { status.clone(), bounded(metrics->offset, metrics->maximum), masked(value), now(), duration_ns });
    mode_ = Mode::Programmatic;
    written_ = animation_->from;
    rebase_ = false;
    wake();
    return Ok(ScrollAnimation(rstd::move(status)));
}

auto ScrollInteraction::planned_wheel_offset(const ViewportMetrics &metrics) const -> Point {
    const auto continuing = mode_ == Mode::Wheel && lease_.active();
    return bounded(continuing ? wheel_->target() : metrics.offset, metrics.maximum);
}

auto ScrollInteraction::animate_wheel(Point delta, const ViewportMetrics &metrics) -> Result<Point, UiError> {
    if (delta == Point {})
        return Ok(Point {});
    const auto from = bounded(metrics.offset, metrics.maximum);
    const auto continuing = mode_ == Mode::Wheel && lease_.active();
    const auto planned = planned_wheel_offset(metrics);
    const auto target = bounded({ planned.x + delta.x, planned.y + delta.y }, metrics.maximum);
    if (!continuing) {
        if (target == from)
            return Ok(Point {});
        if (!interrupt_for_wheel())
            return Err(UiError::Cancelled);
        error_ = None();
        if (!acquire())
            return Err(*error_);
        wheel_ = Some(detail::WheelScrollMotion(style_.wheel_animation, from));
        written_ = from;
        mode_ = Mode::Wheel;
        rebase_ = false;
    }
    wheel_->retarget(now(), target);
    wake();
    return Ok(difference(target, planned));
}

void ScrollInteraction::restart_animation(Point from, Serial time) {
    auto &animation = *animation_;
    const auto elapsed = time > animation.started ? time - animation.started : Serial {};
    if (elapsed >= animation.duration)
        return;
    animation.duration -= elapsed;
    animation.from = from;
    animation.started = time;
}

auto ScrollInteraction::retarget_offset(const ScrollAnimation &animation, Point value) -> Result<empty, UiError> {
    if (!finite(value.x) || !finite(value.y))
        return Err(UiError::InvalidValue);
    if (mode_ != Mode::Programmatic || animation_->status.get() != animation.status_.get() || !lease_.active())
        return Err(UiError::Cancelled);
    const auto target = masked(value);
    if (target == animation_->to)
        return Ok(empty {});
    auto metrics = ui().viewport_metrics(viewport_);
    if (metrics.is_err())
        return Err(metrics.unwrap_err());
    restart_animation(metrics->offset, now());
    animation_->to = target;
    return Ok(empty {});
}

auto ScrollInteraction::sample_animation(MotionContext &context, const ViewportMetrics &metrics)
    -> Result<MotionStatus, MotionError> {
    const auto time = context.now_ns();
    auto &animation = *animation_;
    const auto target = bounded(animation.to, metrics.maximum);
    const auto elapsed = time > animation.started ? time - animation.started : Serial {};
    const bool finished = elapsed >= animation.duration;
    auto value = target;
    if (!finished) {
        const auto progress = Scalar(elapsed) / Scalar(animation.duration);
        const auto eased = progress * progress * (3 - 2 * progress);
        value = bounded({ animation.from.x + (target.x - animation.from.x) * eased,
                          animation.from.y + (target.y - animation.from.y) * eased },
                        metrics.maximum);
    }
    PresentationBatch batch;
    batch.viewport_offset(viewport_, value);
    if (auto written = context.write(lease_, batch); written.is_err()) {
        error_ = Some(UiError::PropertyOwned);
        stop(true, false, false);
        return Ok(MotionStatus::Idle);
    }
    written_ = value;
    if (animation.user_scroll && value != metrics.offset) {
        const auto gesture = gesture_;
        changed_.emit({ value, metrics.maximum }).unwrap();
        if (gesture != gesture_) {
            if (!moving())
                return Ok(MotionStatus::Idle);
            context.request_tick(time + rstd::cmp::min(Serial(8'333'333), ~Serial {} - time)).unwrap();
            return Ok(MotionStatus::Running);
        }
    }
    if (finished) {
        *animation.status.get() = ScrollAnimationStatus::Finished;
        stop(true, false, false);
        return Ok(MotionStatus::Idle);
    }
    const auto remaining = animation.duration - elapsed;
    const auto step = remaining < Serial(8'333'333) ? remaining : Serial(8'333'333);
    context.request_tick(time + (step <= ~Serial {} - time ? step : ~Serial {} - time)).unwrap();
    return Ok(MotionStatus::Running);
}

auto ScrollInteraction::sample_wheel(MotionContext &context, const ViewportMetrics &metrics)
    -> Result<MotionStatus, MotionError> {
    const auto time = context.now_ns();
    const auto target = bounded(wheel_->target(), metrics.maximum);
    if (target != wheel_->target())
        wheel_->constrain_target(time, target);
    const auto sampled = wheel_->sample(time);
    const auto value = bounded(sampled.offset, metrics.maximum);
    velocity_ = { value.x == sampled.offset.x ? sampled.velocity.x : 0,
                  value.y == sampled.offset.y ? sampled.velocity.y : 0 };
    if (value != metrics.offset) {
        PresentationBatch batch;
        batch.viewport_offset(viewport_, value);
        if (context.write(lease_, batch).is_err()) {
            error_ = Some(UiError::PropertyOwned);
            stop(true, false, false);
            return Ok(MotionStatus::Idle);
        }
    }
    written_ = value;
    const auto gesture = gesture_;
    if (value != metrics.offset)
        changed_.emit({ value, metrics.maximum }).unwrap();
    if (gesture == gesture_ && sampled.finished) {
        reset_motion(true, false, false);
        return Ok(MotionStatus::Idle);
    }
    if (!moving())
        return Ok(MotionStatus::Idle);
    context.request_frame().unwrap();
    return Ok(MotionStatus::Running);
}

auto ScrollInteraction::describe_semantics() const -> Result<empty, UiError> {
    unsigned actions = focus_on_pointer_ ? semantics_action_mask(SemanticsAction::Focus) : 0;
    if (style_.user_scroll_enabled)
        actions |= semantics_action_mask(SemanticsAction::ScrollForward) |
                   semantics_action_mask(SemanticsAction::ScrollBackward);
    return session_.semantics().set_default(root_, { .role = SemanticsRole::ScrollArea, .actions = actions });
}

void ScrollInteraction::begin_axis(Axis &axis, Scalar value, Scalar velocity, Scalar maximum, bool enabled,
                                   Serial started) {
    if (!enabled) {
        axis = {};
        return;
    }
    auto target = bounded(value, maximum);
    if (style_.motion.movement == ScrollMovement::Elastic && value != target)
        spring(axis, value, velocity, target, started);
    else if (style_.motion.inertia && (style_.motion.fling || style_.motion.deceleration_rate > 0) &&
             rstd::f64(velocity).abs().to_primitive() >= 1)
        axis = { Phase::Decay, { value, velocity }, 0, started };
    else
        axis = { Phase::Rest, { target, 0 }, target, started };
}

void ScrollInteraction::begin_motion(const ViewportMetrics &metrics, Point velocity, Serial started, bool transferred) {
    const auto settle_drag = mode_ == Mode::Drag;
    const auto gesture = gesture_;
    auto available = masked(velocity);
    const auto offer_fling = !transferred && nested_scroll_ && (settle_drag || available != Point {});
    if (offer_fling)
        available = masked(pre_nested(ScrollNestedPhase::PreFling, available));
    if (gesture != gesture_)
        return;
    velocity_ = style_.motion.inertia ? available : Point {};
    fling_velocity_ = velocity_;
    post_fling_delivered_ = false;
    begin_axis(x_, metrics.offset.x, velocity_.x, metrics.maximum.x, style_.axes.horizontal, started);
    begin_axis(y_, metrics.offset.y, velocity_.y, metrics.maximum.y, style_.axes.vertical, started);
    const auto at_rest = x_.phase == Phase::Rest && y_.phase == Phase::Rest;
    if (offer_fling && (at_rest || velocity_ == Point {})) {
        post_fling_delivered_ = true;
        auto dispatched = dispatch_post_fling({}, available, started);
        if (gesture != gesture_)
            return;
        if (dispatched.is_err())
            error_ = Some(dispatched.unwrap_err());
    }
    if (settle_drag)
        finish_nested_drag(ScrollNestedDragEnd::Released);
    if (gesture != gesture_)
        return;
    if (at_rest) {
        if (settle_drag && begin_snap(metrics, started))
            wake();
        else if (gesture == gesture_)
            stop(true, false);
        return;
    }
    if (!acquire()) {
        stop(true, false);
        return;
    }
    mode_ = Mode::Animate;
    rebase_ = false;
    if (uses_elastic_deltas()) {
        const auto stretch = overscroll(metrics);
        if (stretch) {
            const auto extent = along(metrics.viewport);
            const auto pull = edge_pull_ ? edge_pull_ : recover_pull(metrics);
            const auto slope = extent > 0 ? 1 + rstd::f64(pull).abs().to_primitive() * .55 / extent : 1;
            Axis axis;
            spring(axis, stretch, along(velocity_) * .55 * style_.motion.rubber_scale / (slope * slope), 0, started);
            edge_spring_ = Some(EdgeSpring { axis, stretch > 0 });
        }
        edge_pull_ = 0;
    }
    decay_position_ = metrics.offset;
    wake();
    if (transferred)
        set_user_activity(UserActivity::Drag);
}

auto ScrollInteraction::decay_sample(const Axis &axis, Serial elapsed) const -> ScalarMotion {
    if (axis.phase != Phase::Decay)
        return axis.initial;
    if (const auto curve = style_.motion.fling)
        return curve(axis.initial, style_.motion.deceleration_rate, elapsed);
    const auto drag = -rstd::f64(style_.motion.deceleration_rate).ln().to_primitive();
    if (drag > 0)
        return Decay { axis.initial, drag }.sample(elapsed);
    return { axis.initial.value + axis.initial.velocity * Scalar(elapsed) / 1e9, axis.initial.velocity };
}

auto ScrollInteraction::decay_hit_time(const Axis &axis, Scalar edge, Serial elapsed) const -> Serial {
    if (style_.motion.fling) {
        Serial first {}, last = elapsed;
        const auto forward = axis.initial.velocity > 0;
        while (first < last && last - first > 1'000) {
            const auto mid = first + (last - first) / 2;
            const auto value = decay_sample(axis, mid).value;
            if (forward ? value < edge : value > edge)
                first = mid;
            else
                last = mid;
        }
        return last;
    }
    auto seconds = (edge - axis.initial.value) / axis.initial.velocity;
    const auto drag = -rstd::f64(style_.motion.deceleration_rate).ln().to_primitive();
    if (drag > 0)
        seconds = -rstd::f64(-bounded(seconds * drag, 1)).ln_1p().to_primitive() / drag;
    return static_cast<Serial>(bounded(seconds * 1e9, Scalar(elapsed)));
}

auto ScrollInteraction::begin_snap(const ViewportMetrics &metrics, Serial time) -> bool {
    const auto &snap = style_.motion.snap;
    if (!snap.enabled())
        return false;
    const auto from = bounded(metrics.offset, metrics.maximum);
    const ScrollSnapRequest request { metrics, from, fling_velocity_, snap.alignment };
    const auto gesture = gesture_;
    Option<Point> chosen;
    if (snap.target)
        chosen = snap.target(request);
    else if (snap_layout_ && snap.alignment != ScrollSnapAlignment::None)
        chosen = (**snap_layout_)(request);
    if (!chosen && !snap.target && snap.interval != Point {}) {
        const auto nearest = [](Scalar value, Scalar step) {
            return step > 0 ? rstd::f64(value / step).round().to_primitive() * step : value;
        };
        chosen = Some(Point { nearest(from.x, snap.interval.x), nearest(from.y, snap.interval.y) });
    }
    if (gesture != gesture_ || !chosen || !finite(chosen->x) || !finite(chosen->y))
        return false;
    const auto target = bounded(masked(*chosen), metrics.maximum);
    if (target == from || !acquire())
        return false;
    auto status = rstd::rc::make_rc<ScrollAnimationStatus>(ScrollAnimationStatus::Running);
    animation_ = Some(OffsetAnimation { rstd::move(status), from, target, time, snap.duration_ns, true });
    mode_ = Mode::Programmatic;
    velocity_ = {};
    written_ = metrics.offset;
    return true;
}

void ScrollInteraction::finish_fling() {
    if (!nested_scroll_ || post_fling_delivered_ || fling_velocity_ == Point {})
        return;
    post_fling_delivered_ = true;
    NestedRoute route { ScrollNestedPhase::PostFling, root_, fling_velocity_, {} };
    (void)ancestor({}, nullptr, true, &route);
}

auto ScrollInteraction::sample_axis(Axis &axis, Scalar maximum, Serial time) -> ScalarMotion {
    auto elapsed = time >= axis.started ? time - axis.started : 0;
    if (axis.phase == Phase::Decay) {
        auto result = decay_sample(axis, elapsed);
        if (!finite(result.value) || !finite(result.velocity)) {
            error_ = Some(UiError::InvalidValue);
            axis = { Phase::Rest, { bounded(axis.initial.value, maximum), 0 }, 0, time };
            return axis.initial;
        }
        if (result.value < 0 || result.value > maximum) {
            auto target = bounded(result.value, maximum);
            if (style_.motion.movement == ScrollMovement::Clamped) {
                axis = { Phase::Rest, { target, 0 }, target, time };
                return axis.initial;
            }
            const auto hit = decay_hit_time(axis, target, elapsed);
            const auto speed = decay_sample(axis, hit).velocity;
            spring(axis, target, speed, target, axis.started + hit);
            elapsed = time - axis.started;
        } else {
            if (rstd::f64(result.velocity).abs().to_primitive() < 1) {
                axis = { Phase::Rest, { result.value, 0 }, result.value, time };
                result.velocity = 0;
            }
            return result;
        }
    }
    if (axis.phase == Phase::Spring) {
        auto omega = 2 / style_.motion.elasticity;
        Spring value { axis.initial, axis.target, omega * omega, 2 * omega, 1 };
        auto result = value.sample(elapsed);
        if (value.settled(result, .05, 1)) {
            axis = { Phase::Rest, { axis.target, 0 }, axis.target, time };
            return axis.initial;
        }
        return result;
    }
    return axis.initial;
}

auto ScrollInteraction::sample_edge_spring(const ViewportMetrics &metrics, Serial time) -> bool {
    auto &edge = *edge_spring_;
    const auto offset = along(metrics.offset);
    const auto base = edge.trailing ? along(metrics.maximum) : 0;
    if (edge.trailing ? offset < base - 1e-6 : offset > base + 1e-6) {
        edge.axis.phase = Phase::Rest;
        return true;
    }
    const auto sample = sample_axis(edge.axis, 0, time);
    const auto stretch = edge.trailing ? sample.value : -sample.value;
    if (stretch < 0)
        edge.axis.phase = Phase::Rest;
    const auto capacity = .99 * along(metrics.viewport) * style_.motion.rubber_scale;
    const auto position = base + (edge.trailing ? 1 : -1) * bounded(stretch, capacity);
    velocity_ = edge.axis.phase == Phase::Rest ? Point {} : main_axis(sample.velocity);
    return position == offset || write(main_axis(position), metrics);
}

auto ScrollInteraction::boundary_hit(const Axis &axis, Scalar edge, Serial time) const -> BoundaryHit {
    if (axis.phase != Phase::Decay)
        return { 0, time };
    const auto elapsed = time >= axis.started ? time - axis.started : 0;
    const auto hit = decay_hit_time(axis, edge, elapsed);
    return { decay_sample(axis, hit).velocity, axis.started + hit };
}

auto ScrollInteraction::start_boundary_spring(Scalar remaining, const ViewportMetrics &metrics, BoundaryHit hit,
                                              Serial time) -> bool {
    Axis axis;
    spring(axis, 0, hit.velocity, 0, hit.time);
    edge_spring_ = Some(EdgeSpring { axis, remaining > 0 });
    return sample_edge_spring(metrics, time);
}

auto ScrollInteraction::dispatch_post_fling(Point consumed, Point available, Serial hit) -> Result<Point, UiError> {
    NestedRoute route { ScrollNestedPhase::PostFling, root_, consumed, available };
    const auto gesture = gesture_;
    auto next = ancestor(available, nullptr, true, &route);
    UiId basis = root_;
    while (next && gesture_ == gesture) {
        auto &target = *next->owner.get();
        basis = target.root_;
        const auto delta = next->delta;
        if (target.style_.motion.movement == ScrollMovement::Elastic) {
            auto boundary = ui().set_viewport_boundary(target.viewport_, ViewportBoundary::Unclamped);
            if (boundary.is_err())
                return Err(boundary.unwrap_err());
            target.boundary_owned_ = true;
        }
        target.nested_scroll_ = target.has_nested_connection() || target.ancestor(delta, nullptr, false).is_some();
        target.begin_motion(next->metrics, delta, hit, true);
        const bool accepted = target.mode_ == Mode::Animate;
        route.remaining = accepted ? next->remainder : sum(delta, next->remainder);
        route.consumed = accepted ? sum(next->consumed, delta) : next->consumed;
        next = target.ancestor(route.remaining, nullptr, true, &route);
    }
    if (basis == root_)
        return Ok(route.remaining);
    auto snapshot = session_.input().snapshot();
    return Ok(snapshot ? transfer_delta(*snapshot, basis, root_, route.remaining).unwrap_or(Point {}) : Point {});
}

auto ScrollInteraction::handoff_fling(Point velocity, Point remaining, const ViewportMetrics &metrics, Serial hit,
                                      Serial time, bool complete) -> bool {
    if (!nested_scroll_ || (!ancestor(velocity, nullptr) && !has_nested_connection()))
        return false;
    auto queued = ui().defer([weak = owner_, gesture = gesture_, remaining, metrics, hit, time, velocity, complete](UiDocument &) -> Result<empty, UiError> {
        auto live = weak.upgrade();
        if (!live || (*live)->gesture_ != gesture || (*live)->mode_ != Mode::Animate || !(*live)->lease_.active())
            return Ok(empty {});
        auto &source = *live->get();
        source.handoff_pending_ = false;
        if (!source.session_.input().pointer_available(source.root_)) {
            source.stop(true, false, false);
            return Ok(empty {});
        }
        source.post_fling_delivered_ = true;
        auto available = source.dispatch_post_fling(difference(source.fling_velocity_, velocity), velocity, hit);
        if (available.is_err())
            return Err(available.unwrap_err());
        if (source.gesture_ != gesture || !complete)
            return Ok(empty {});
        if (source.uses_elastic_deltas() && rstd::f64(source.along(*available)).abs().to_primitive() >= 1 &&
            source.start_boundary_spring(source.along(remaining), metrics, { source.along(*available), hit }, time))
            return Ok(empty {});
        if (source.begin_snap(metrics, time))
            source.wake();
        else if (source.gesture_ == gesture)
            source.stop(true, false, false);
        return Ok(empty {});
    });
    handoff_pending_ = queued.is_ok();
    return handoff_pending_;
}

auto ScrollInteraction::reached_boundary(Point remaining, const ViewportMetrics &metrics, Serial time) -> bool {
    if (mode_ == Mode::Drag || mode_ == Mode::NestedDrag) {
        if (!nested_scroll_ && mode_ != Mode::NestedDrag)
            return !uses_elastic_deltas() || remaining == Point {} || write_pull(along(remaining), metrics);
        return offer_drag(remaining, metrics);
    }
    if (mode_ != Mode::Animate || remaining == Point {})
        return true;
    if (single_axis()) {
        const auto delta = along(remaining);
        if (rstd::f64(delta).abs().to_primitive() <= 1e-6)
            return true;
        const auto &axis = style_.axes.horizontal ? x_ : y_;
        const auto hit = boundary_hit(axis, along(decay_position_) - delta, time);
        if (handoff_fling(main_axis(hit.velocity), remaining, metrics, hit.time, time, true))
            return true;
        if (uses_elastic_deltas())
            return start_boundary_spring(delta, metrics, hit, time);
        return true;
    }
    Point velocity;
    Serial hit = time;
    auto cut_axis = [&](Axis &axis, Scalar remainder, Scalar &position, Scalar offset, Scalar &available) {
        if (axis.phase != Phase::Decay || rstd::f64(remainder).abs().to_primitive() <= 1e-6)
            return;
        const auto boundary = boundary_hit(axis, position - remainder, time);
        available = boundary.velocity;
        hit = rstd::cmp::min(hit, boundary.time);
        axis = { Phase::Rest, { offset, 0 }, offset, time };
        position = offset;
    };
    cut_axis(x_, remaining.x, decay_position_.x, metrics.offset.x, velocity.x);
    cut_axis(y_, remaining.y, decay_position_.y, metrics.offset.y, velocity.y);
    if (velocity != Point {})
        (void)handoff_fling(velocity, remaining, metrics, hit, time, x_.phase == Phase::Rest && y_.phase == Phase::Rest);
    return true;
}

auto ScrollInteraction::sample_scroll_deltas(MotionContext &context, const ViewportMetrics &metrics)
    -> Result<MotionStatus, MotionError> {
    const auto time = context.now_ns();
    const auto gesture = gesture_;
    const auto tick = [&] {
        context.request_tick(time + rstd::cmp::min(Serial(8'333'333), ~Serial {} - time)).unwrap();
        return Ok(MotionStatus::Running);
    };
    const auto finish = [&] {
        if (gesture != gesture_)
            return Ok(MotionStatus::Idle);
        finish_fling();
        if (gesture != gesture_)
            return Ok(MotionStatus::Idle);
        auto current = ui().viewport_metrics(viewport_);
        if (!error_ && current.is_ok() && begin_snap(*current, time))
            return tick();
        if (gesture == gesture_)
            stop(true, false, false);
        return Ok(MotionStatus::Idle);
    };
    if (handoff_pending_)
        return tick();
    if (edge_spring_) {
        const bool sampled = sample_edge_spring(metrics, time);
        if (gesture != gesture_)
            return Ok(MotionStatus::Idle);
        if (!sampled || edge_spring_->axis.phase == Phase::Rest)
            return finish();
        return tick();
    }
    if (pending_delta_) {
        const auto progress = (**pending_delta_)();
        if (gesture != gesture_)
            return Ok(MotionStatus::Idle);
        if (!progress.settled)
            return tick();
        pending_delta_ = None();
        if (progress.reached_boundary)
            return finish();
        decay_position_.x -= pending_decay_delta_.x - progress.consumed.x;
        decay_position_.y -= pending_decay_delta_.y - progress.consumed.y;
    }
    const auto x = decay_sample(x_, time >= x_.started ? time - x_.started : 0);
    const auto y = decay_sample(y_, time >= y_.started ? time - y_.started : 0);
    if (!finite(x.value) || !finite(x.velocity) || !finite(y.value) || !finite(y.velocity)) {
        error_ = Some(UiError::InvalidValue);
        return finish();
    }
    const auto value = masked({ x.value, y.value });
    velocity_ = masked({ x.velocity, y.velocity });
    const Point delta { value.x - decay_position_.x, value.y - decay_position_.y };
    decay_position_ = value;
    auto resolution = resolve_delta(delta, metrics);
    if (gesture != gesture_)
        return Ok(MotionStatus::Idle);
    if (resolution.is_err()) {
        error_ = Some(resolution.unwrap_err());
        return finish();
    }
    if (auto resolved = resolution.unwrap(); resolved) {
        if (resolved->after_layout) {
            pending_delta_ = rstd::move(resolved->after_layout);
            pending_decay_delta_ = delta;
            pending_decay_time_ = time;
            return tick();
        }
        const auto moved = resolved->consumed;
        const Point offset { metrics.offset.x + moved.x, metrics.offset.y + moved.y };
        if (moved != Point {} && !write(offset, metrics))
            return finish();
        if (gesture != gesture_)
            return Ok(MotionStatus::Idle);
        if (moved != delta) {
            auto at_edge = metrics;
            at_edge.offset = offset;
            if (!reached_boundary(difference(delta, moved), at_edge, time))
                return finish();
            if (edge_spring_ || handoff_pending_)
                return tick();
            if (single_axis() || (x_.phase == Phase::Rest && y_.phase == Phase::Rest))
                return finish();
        }
    } else {
        const auto offset = bounded({ metrics.offset.x + delta.x, metrics.offset.y + delta.y }, metrics.maximum);
        if (offset != metrics.offset && !write(offset, metrics))
            return finish();
        if (gesture != gesture_)
            return Ok(MotionStatus::Idle);
    }
    if (rstd::f64(x.velocity).abs().to_primitive() < 1 && rstd::f64(y.velocity).abs().to_primitive() < 1)
        return finish();
    return tick();
}

void ScrollInteraction::press(EventContext &, const RoutedEvent &event) {
    if (!style_.user_scroll_enabled ||
        (!style_.motion.enabled && mode_ != Mode::Programmatic && mode_ != Mode::Wheel) ||
        (event.input.pointer_kind != PointerKind::Touch && event.input.button != PointerButton::Primary) ||
        pointer_.is_some())
        return;
    stop(false, false);
    if (!style_.motion.enabled || mode_ != Mode::Idle)
        return;
    pointer_ = Some(PointerKey { event.input.device, event.input.pointer });
    mode_ = Mode::Pending;
    error_ = None();
}

void ScrollInteraction::pending_up(EventContext &, const RoutedEvent &event) {
    if (mode_ != Mode::Pending || pointer_ != Some(PointerKey { event.input.device, event.input.pointer }))
        return;
    pointer_ = None();
    auto metrics = ui().viewport_metrics(viewport_);
    if (metrics.is_ok())
        begin_motion(*metrics, {}, now());
    else
        stop(true, false);
}

auto ScrollInteraction::make(UiSession &session, UiId root, UiId viewport, ScrollStyle &style, bool focus_on_pointer,
                             Signal<void(UserScroll)> &changed, Signal<void(bool)> &activity_changed,
                             Option<Box<ScrollDeltaResolver>> &resolve_delta,
                             Option<Box<ScrollSnapLayout>> &snap_layout)
    -> Result<Rc<ScrollInteraction>, ControlError> {
    auto owner = rstd::rc::make_rc<ScrollInteraction>(session, root, viewport, style, focus_on_pointer, changed, activity_changed, resolve_delta, snap_layout);
    auto self = owner.downgrade();
    owner.get()->owner_ = self;
    auto participant = session.input().arena().bind(root, self);
    if (participant.is_err())
        return Err(ControlError { {}, Some(participant.unwrap_err()) });
    owner.get()->participant_ = rstd::move(participant).unwrap();
    auto motion = session.motion().bind(self);
    if (motion.is_err())
        return Err(ControlError { Some(UiError::Limit), {} });
    owner.get()->motion_ = rstd::move(motion).unwrap();
    owner.get()->pointer_routes_ = session.document().bindings().make();
    const auto pointer_guard = owner.get()->pointer_routes_.guard();
    auto press = session.input().on(
        root,
        EventType::PointerDown,
        pointer_guard,
        [self](auto &context, const auto &event) {
            if (auto owner = self.upgrade(); owner)
                owner->get()->press(context, event);
        },
        RoutePhase::Capture);
    if (press.is_err())
        return Err(ControlError { {}, Some(press.unwrap_err()) });
    auto up = session.input().on(
        root,
        EventType::PointerUp,
        pointer_guard,
        [self](auto &context, const auto &event) {
            if (auto owner = self.upgrade(); owner)
                owner->get()->pending_up(context, event);
        },
        RoutePhase::Capture);
    if (up.is_err())
        return Err(ControlError { {}, Some(up.unwrap_err()) });
    auto availability = session.input().on_input_availability_changed(
        root,
        [self, generation = session.input().input_availability(root).mount_generation](
            const InputAvailability &available) mutable {
            const bool remounted = generation != available.mount_generation;
            generation = available.mount_generation;
            if (!available.pointer || remounted)
                if (auto value = self.upgrade(); value)
                    value->get()->stop(true, false);
        });
    if (availability.is_err())
        return Err(ControlError { {}, Some(availability.unwrap_err()) });
    owner.get()->availability_ = rstd::move(availability).unwrap();
    owner.get()->metrics_ =
        session.document()
            .on_viewport_changed(viewport,
                                 [self](ViewportMetrics metrics) {
                                     auto owner = self.upgrade();
                                     if (owner.is_none())
                                         return;
                                     auto &value = *owner->get();
                                     if (value.mode_ == Mode::Wheel) {
                                         if (value.written_ != metrics.offset) {
                                             value.wheel_->shift(difference(metrics.offset, value.written_));
                                             value.written_ = metrics.offset;
                                         }
                                         const auto target = bounded(value.wheel_->target(), metrics.maximum);
                                         if (target != value.wheel_->target()) {
                                             value.wheel_->constrain_target(value.now(), target);
                                             value.wake();
                                         }
                                     } else if (value.mode_ == Mode::Programmatic) {
                                         if (value.written_ != metrics.offset) {
                                             value.restart_animation(metrics.offset, value.now());
                                             value.written_ = metrics.offset;
                                         }
                                     } else if (value.geometry_known_ &&
                                                (value.viewport_size_ != metrics.viewport ||
                                                 value.maximum_ != metrics.maximum ||
                                                 (value.mode_ == Mode::Animate && value.written_ != metrics.offset))) {
                                         value.rebase_ = true;
                                     }
                                     value.viewport_size_ = metrics.viewport;
                                     value.maximum_ = metrics.maximum;
                                     value.geometry_known_ = true;
                                 })
            .unwrap();
    return Ok(rstd::move(owner));
}

void ScrollInteraction::stop(bool clamp, bool release, bool request) {
    if (reset_motion(clamp, release, request))
        set_user_activity(UserActivity::None);
}

auto ScrollInteraction::reset_motion(bool clamp, bool release, bool request) -> bool {
    const auto gesture = gesture_;
    release_nested_drag();
    finish_nested_drag(ScrollNestedDragEnd::Cancelled);
    if (gesture != gesture_)
        return false;
    bool owned = mode_ != Mode::Idle || lease_.active() || boundary_owned_;
    auto pointer = pointer_;
    if (pointer)
        tracker_.remove(*pointer);
    pointer_ = None();
    mode_ = Mode::Idle;
    velocity_ = {};
    if (lease_.active())
        ui().release_presentation(lease_);
    else
        lease_.revoke();
    pending_delta_ = None();
    edge_spring_ = None();
    edge_pull_ = 0;
    nested_origin_ = None();
    drag_delta_ = {};
    nested_remaining_ = {};
    nested_consumed_ = {};
    fling_velocity_ = {};
    post_fling_delivered_ = false;
    nested_scroll_ = false;
    handoff_pending_ = false;
    ++gesture_;
    if (clamp && owned && ui().valid(viewport_)) {
        ui().set_viewport_boundary(viewport_, ViewportBoundary::Clamped);
        boundary_owned_ = false;
    }
    const auto observed_animation = bool(animation_) || bool(wheel_);
    if (animation_) {
        if (*animation_->status == ScrollAnimationStatus::Running)
            *animation_->status.get() = ScrollAnimationStatus::Cancelled;
        animation_ = None();
    }
    wheel_ = None();
    if (observed_animation && ui().valid(viewport_))
        ui().invalidate_viewport_observation(viewport_);
    if (request && (owned || user_activity_ == UserActivity::Wheel))
        wake();
    if (release && pointer) {
        auto key = *pointer;
        session_.input().release_input(slice<PointerKey>::from_raw_parts(&key, usize(1)));
    }
    return gesture_ == gesture + 1;
}

auto ScrollInteraction::observe(InputContext &context, const InputPacket &packet) -> InputDecision {
    if (!style_.user_scroll_enabled || !style_.motion.enabled || (!style_.axes.horizontal && !style_.axes.vertical) ||
        (packet.input.pointer_kind != PointerKind::Touch && packet.input.type == EventType::PointerDown &&
         packet.input.button != PointerButton::Primary) ||
        (pointer_.is_some() && *pointer_ != PointerKey { packet.input.device, packet.input.pointer }))
        return InputDecision::reject();
    if (mode_ == Mode::Drag && packet.input.type == EventType::PointerMove)
        return {};
    auto local = local_event(context.snapshot(), packet.input);
    if (local.is_none())
        return InputDecision::reject();
    return pan_.observe(context, { rstd::move(local).unwrap(), packet.target });
}

auto ScrollInteraction::handle(EventContext &context, const RoutedEvent &event) -> bool {
    if (event.input.type == EventType::Wheel && (mode_ == Mode::Drag || mode_ == Mode::NestedDrag)) {
        context.prevent_default();
        return true;
    }
    if (event.input.type == EventType::CaptureGained && event.target == root_ && style_.motion.enabled &&
        style_.user_scroll_enabled) {
        auto snapshot = session_.input().snapshot();
        auto metrics = ui().viewport_metrics(viewport_);
        if (snapshot.is_none() || metrics.is_err())
            return true;
        auto local = local_event(*snapshot, event.input);
        if (local.is_none())
            return true;
        if (mode_ == Mode::Programmatic || mode_ == Mode::Wheel) {
            stop(false, false);
            if (mode_ != Mode::Idle)
                return true;
        }
        if (!acquire())
            return true;
        pointer_ = Some(PointerKey { event.input.device, event.input.pointer });
        nested_scroll_ = has_nested_connection() || ancestor(masked({ 1, 1 }), this, false).is_some();
        mode_ = Mode::Drag;
        const auto initial_delta =
            style_.motion.synchronous_drag
                ? masked(pan_.displacement(*pointer_, local->position).unwrap_or(Point {}))
            : event.input.pointer_kind == PointerKind::Touch ? pan_.over_slop(*pointer_, local->position)
                                                             : Point {};
        anchor_ = difference(local->position, initial_delta);
        last_local_ = uses_scroll_deltas() ? difference(map_delta(*inverse_, event.input.position), initial_delta)
                                           : anchor_;
        origin_ = metrics->offset;
        rebase_ = false;
        tracked_offset_ = metrics->offset;
        tracker_.remove(*pointer_);
        if (style_.motion.movement == ScrollMovement::Elastic) {
            ui().set_viewport_boundary(viewport_, ViewportBoundary::Unclamped).unwrap();
            boundary_owned_ = true;
        }
        if (focus_on_pointer_)
            context.focus();
        set_user_activity(UserActivity::Drag);
        return true;
    }
    auto key = PointerKey { event.input.device, event.input.pointer };
    if (pointer_ != Some(PointerKey(key)))
        return false;
    if (event.input.type == EventType::PointerCancel || event.input.type == EventType::CaptureLost) {
        stop(true, false);
        return true;
    }
    if (mode_ != Mode::Drag || (event.input.type != EventType::PointerMove && event.input.type != EventType::PointerUp))
        return false;
    auto snapshot = session_.input().snapshot();
    auto metrics = ui().viewport_metrics(viewport_);
    if (snapshot.is_none() || metrics.is_err())
        return true;
    auto local = local_event(*snapshot, event.input);
    if (local.is_none()) {
        error_ = Some(UiError::InvalidValue);
        stop(true, false);
        return true;
    }
    const bool measured = uses_scroll_deltas();
    if (rebase_) {
        if (!measured)
            tracker_.translate(key, { metrics->offset.x - tracked_offset_.x, metrics->offset.y - tracked_offset_.y });
        origin_ = tracked_offset_ = metrics->offset;
        anchor_ = last_local_;
        rebase_ = false;
    }
    if (event.input.type == EventType::PointerMove) {
        const auto gesture = gesture_;
        auto value = metrics->offset;
        if (measured) {
            const auto delta = masked(difference(last_local_, map_delta(*inverse_, event.input.position)));
            if (!drag_by(delta, *metrics)) {
                stop(true, false);
                return true;
            }
        } else {
            value = drag_value(local->position, *metrics);
            if (value != metrics->offset && !write(value, *metrics)) {
                stop(true, false);
                return true;
            }
        }
        if (gesture != gesture_)
            return true;
        track(rstd::move(local).unwrap(), *metrics, value, measured);
        last_local_ = measured ? map_delta(*inverse_, event.input.position) : inverse_->map(event.input.position);
    } else {
        const auto gesture = gesture_;
        release_nested_drag();
        if (gesture != gesture_)
            return true;
        pending_delta_ = None();
        track(rstd::move(local).unwrap(), *metrics, metrics->offset, measured);
        const auto velocity = tracker_.velocity(key).unwrap_or(Point {});
        tracker_.remove(key);
        pointer_ = None();
        begin_motion(*metrics, velocity, now());
    }
    context.prevent_default();
    return true;
}

auto ScrollInteraction::sample(MotionContext &context, FrameTiming) -> Result<MotionStatus, MotionError> {
    auto sampled = sample_motion(context);
    if (sampled.is_err() || *sampled != MotionStatus::Idle)
        return sampled;

    const auto time = context.now_ns();
    if ((mode_ == Mode::Idle || mode_ == Mode::WheelDelta) && user_activity_ == UserActivity::Wheel) {
        if (wheel_deadline_ && time < *wheel_deadline_) {
            context.request_tick(*wheel_deadline_).unwrap();
            return Ok(MotionStatus::Running);
        }
        set_user_activity(UserActivity::None);
    }
    // A callback can replace completed motion while the runtime is sampling.
    if (moving()) {
        context.request_tick(time + rstd::cmp::min(Serial(8'333'333), ~Serial {} - time)).unwrap();
        return Ok(MotionStatus::Running);
    }
    return sampled;
}

auto ScrollInteraction::sample_motion(MotionContext &context) -> Result<MotionStatus, MotionError> {
    if (mode_ == Mode::Idle && user_activity_ != UserActivity::Wheel)
        return Ok(MotionStatus::Idle);
    if (!session_.input().pointer_available(root_)) {
        stop(true, false, false);
        return Ok(MotionStatus::Idle);
    }
    if (!moving())
        return Ok(MotionStatus::Idle);
    if (!lease_.active()) {
        error_ = Some(UiError::PropertyOwned);
        stop(true, false, false);
        return Ok(MotionStatus::Idle);
    }
    auto metrics = ui().viewport_metrics(viewport_);
    if (metrics.is_err()) {
        context.request_tick(context.now_ns() + 8'333'333).unwrap();
        return Ok(MotionStatus::Running);
    }
    if (mode_ == Mode::Programmatic)
        return sample_animation(context, *metrics);
    if (mode_ == Mode::Wheel)
        return sample_wheel(context, *metrics);
    if (uses_scroll_deltas())
        return sample_scroll_deltas(context, *metrics);
    if (rebase_) {
        begin_axis(x_, metrics->offset.x, velocity_.x, metrics->maximum.x, style_.axes.horizontal, context.now_ns());
        begin_axis(y_, metrics->offset.y, velocity_.y, metrics->maximum.y, style_.axes.vertical, context.now_ns());
        rebase_ = false;
    }
    auto x = sample_axis(x_, metrics->maximum.x, context.now_ns()),
         y = sample_axis(y_, metrics->maximum.y, context.now_ns());
    velocity_ = { x.velocity, y.velocity };
    PresentationBatch batch;
    Point value { x.value, y.value };
    batch.viewport_offset(viewport_, value);
    auto written = context.write(lease_, batch);
    if (written.is_err()) {
        error_ = Some(UiError::PropertyOwned);
        stop(true, false, false);
        return Ok(MotionStatus::Idle);
    }
    written_ = value;
    const auto gesture = gesture_;
    if (value != metrics->offset)
        changed_.emit({ value, metrics->maximum }).unwrap();
    if (gesture != gesture_)
        return Ok(MotionStatus::Idle);
    if (x_.phase == Phase::Rest && y_.phase == Phase::Rest) {
        auto current = *metrics;
        current.offset = value;
        if (error_ || !begin_snap(current, context.now_ns())) {
            if (gesture == gesture_)
                stop(true, false, false);
            return Ok(MotionStatus::Idle);
        }
    }
    context.request_tick(context.now_ns() + 8'333'333).unwrap();
    return Ok(MotionStatus::Running);
}

auto ScrollState::shift(Scalar value, Scalar amount, Scalar step, Scalar maximum) -> Scalar {
    if (amount > 0)
        return amount >= (maximum - value) / step ? maximum : value + amount * step;
    return amount <= -value / step ? 0 : value + amount * step;
}

auto ScrollState::consumed(Scalar change, Scalar step, Scalar amount) -> Scalar {
    auto result = change / step;
    return amount > 0 ? (result > amount ? amount : result) : (result < amount ? amount : result);
}

auto ScrollState::set_style(UiDocument &ui, ScrollStyle style) -> Result<empty, UiError> {
    if (!style.valid())
        return Err(UiError::InvalidValue);
    stop();
    auto result = ui.set_viewport_layout(viewport_, style.axes, Some(ViewportLayoutOptions(style.viewport_layout)));
    if (result.is_ok()) {
        style_ = style;
        if (interaction_) {
            interaction_.get()->configure();
            return interaction_->describe_semantics();
        }
    }
    return result;
}

auto ScrollState::finish_configuration() -> Result<empty, UiError> {
    stop();
    if (!interaction_)
        return Ok(empty {});
    interaction_.get()->configure();
    return interaction_->describe_semantics();
}

auto ScrollState::connect(UiSession &session, UiId root) -> Result<empty, ControlError> {
    auto value = ScrollInteraction::make(session, root, viewport_, style_, focus_on_pointer_, user_scrolled_, user_scroll_activity_, resolve_delta_, snap_layout_);
    if (value.is_err())
        return Err(value.unwrap_err());
    auto described = (*value)->describe_semantics();
    if (described.is_err())
        return Err(ControlError { Some(described.unwrap_err()), {} });
    stop();
    interaction_ = rstd::move(value).unwrap();
    return Ok(empty {});
}

auto ScrollState::handle_wheel(EventContext &context, const RoutedEvent &event, ViewportMetrics metrics) -> bool {
    const auto remaining = context.scroll_remaining();
    const bool horizontal = style_.wheel_mode == ScrollWheelMode::SingleAxis && style_.axes.horizontal &&
                            !style_.axes.vertical && rstd::f64(remaining.y).abs().to_primitive() > rstd::f64(remaining.x).abs().to_primitive();
    const bool vertical = style_.wheel_mode == ScrollWheelMode::SingleAxis && style_.axes.vertical &&
                          !style_.axes.horizontal && rstd::f64(remaining.x).abs().to_primitive() > rstd::f64(remaining.y).abs().to_primitive();
    const auto amount = horizontal ? Point { remaining.y, 0 } : vertical ? Point { 0, remaining.x }
                                                                         : remaining;
    Point step { 1, 1 };
    const bool lines = event.input.scroll_unit == ScrollUnit::Lines;
    if (lines) {
        const auto line_step = style_.line_step > 0 ? style_.line_step : Scalar(40);
        step = { line_step, line_step };
        if (style_.line_step == ScrollStyle::automatic_line_step)
            if (auto line = context.document().default_text_line_size())
                step = { 3 * rstd::cmp::max(Scalar(5), line->width), 3 * rstd::cmp::max(Scalar(5), line->height) };
    }
    const auto direction = style_.wheel_direction;
    const auto to_input = [direction, amount, step, horizontal, vertical](Point delta) {
        Point used { consumed(delta.x * direction.x, step.x, amount.x),
                     consumed(delta.y * direction.y, step.y, amount.y) };
        return horizontal ? Point { 0, used.x } : vertical ? Point { used.y, 0 }
                                                           : used;
    };
    const Point delta { style_.axes.horizontal ? amount.x * direction.x * step.x : 0,
                        style_.axes.vertical ? amount.y * direction.y * step.y : 0 };
    if (delta == Point {})
        return false;
    const auto device = event.input.device;
    const auto consume = [&](Point moved) {
        context.consume_scroll(to_input(moved));
        if (context.scroll_remaining() == Point {})
            context.prevent_default();
        if (interaction_)
            interaction_.get()->wheel_moved(device);
    };
    if ((lines || event.input.scroll_discrete) && style_.wheel_animation != ScrollWheelAnimation::Immediate &&
        interaction_ && (!resolve_delta_ || resolve_wheel_target_)) {
        auto &interaction = *interaction_.get();
        auto distance = delta;
        if (resolve_wheel_target_) {
            if (interaction.mode_ != ScrollInteraction::Mode::Wheel) {
                if (!interaction.interrupt_for_wheel())
                    return false;
                if (auto actual = context.document().viewport_metrics(viewport_); actual.is_ok())
                    metrics = *actual;
            }
            const auto gesture = interaction.gesture_;
            const auto ahead = difference(interaction.planned_wheel_offset(metrics), metrics.offset);
            auto result = (**resolve_wheel_target_)(delta, metrics, context.can_defer_scroll(), ahead);
            if (result.is_err() || interaction.gesture_ != gesture)
                return false;
            if (auto target = result.unwrap(); target) {
                if (target->after_layout) {
                    auto deferred = context.defer_scroll([owner = interaction.owner_, gesture, to_input, device, phase = event.input.scroll_phase, momentum = event.input.momentum, complete = target->after_layout.unwrap()]() mutable -> Point {
                        auto live = owner.upgrade();
                        if (!live || live->get()->gesture_ != gesture)
                            return {};
                        auto &value = *live->get();
                        auto settled = value.ui().viewport_metrics(value.viewport_);
                        if (settled.is_err())
                            return {};
                        const auto moved = value.animate_wheel((*complete)().consumed, *settled).unwrap_or(Point {});
                        if (moved != Point {})
                            value.wheel_moved(device);
                        value.wheel_ended(device, phase, momentum);
                        return to_input(moved);
                    });
                    return deferred.is_ok();
                }
                distance = target->consumed;
            }
        }
        auto moved = interaction.animate_wheel(distance, metrics);
        if (moved.is_ok() && *moved != Point {})
            consume(*moved);
        return false;
    }

    auto wheel_target = [&](const ViewportMetrics &current) -> Point {
        return { style_.axes.horizontal ? shift(current.offset.x, amount.x * direction.x, step.x, current.maximum.x)
                                        : current.offset.x,
                 style_.axes.vertical ? shift(current.offset.y, amount.y * direction.y, step.y, current.maximum.y)
                                      : current.offset.y };
    };
    if (wheel_target(metrics) == metrics.offset)
        return false;
    if (interaction_ && !interaction_.get()->interrupt_for_wheel())
        return false;
    auto &document = context.document();
    if (auto actual = document.viewport_metrics(viewport_); actual.is_ok())
        metrics = *actual;
    const auto apply = [&](Point next) {
        if (next != metrics.offset && document.set_viewport_offset(viewport_, next).is_ok()) {
            if (auto actual = document.viewport_metrics(viewport_); actual.is_ok())
                next = actual->offset;
            if (next == metrics.offset)
                return;
            consume(difference(next, metrics.offset));
            user_scrolled_.emit({ next, metrics.maximum }).unwrap();
        }
    };
    if (resolve_delta_) {
        const bool can_defer = context.can_defer_scroll();
        auto *interaction = interaction_ ? interaction_.get() : nullptr;
        const auto gesture = interaction ? interaction->gesture_ : Serial {};
        // A deferred writer must not go through set_offset(), which cancels user activity.
        auto lease = can_defer && interaction ? Some(interaction->reserve_wheel_delta()) : None<ScrollDeltaLease>();
        auto result = (**resolve_delta_)(delta, metrics, can_defer, rstd::move(lease));
        if (result.is_err())
            return false;
        if (interaction && interaction->gesture_ != gesture)
            return false;
        if (auto resolved = result.unwrap(); resolved) {
            if (!resolved->after_layout) {
                apply(sum(metrics.offset, resolved->consumed));
                return false;
            }
            if (interaction && !interaction->begin_wheel_delta(gesture))
                return false;
            auto pending = rstd::rc::make_rc<ScrollInteraction::WheelDelta>(
                interaction ? interaction->owner_ : rstd::rc::Weak<ScrollInteraction> {},
                gesture,
                resolved->after_layout.unwrap());
            const auto id = event.current;
            const auto phase = event.input.scroll_phase;
            const auto momentum = event.input.momentum;
            auto deferred =
                context.defer_scroll([&document, id, to_input, pending, device, phase, momentum]() mutable -> Point {
                    const auto moved = (*pending.get()->complete)().consumed;
                    auto live = pending->finish();
                    auto state = document.state<ScrollState>(id);
                    if (state && moved != Point {}) {
                        auto settled = document.viewport_metrics(state->viewport_);
                        if (live)
                            live->get()->wheel_moved(device);
                        if (settled.is_ok())
                            state->user_scrolled_.emit({ settled->offset, settled->maximum }).unwrap();
                    }
                    if (live)
                        live->get()->wheel_ended(device, phase, momentum);
                    return to_input(moved);
                });
            if (deferred.is_ok())
                return true;
        }
    }
    apply(wheel_target(metrics));
    return false;
}

void ScrollState::handle(EventContext &context, const RoutedEvent &event) {
    if (interaction_ && interaction_.get()->handle(context, event))
        return;
    if (!style_.user_scroll_enabled)
        return;
    const bool semantic = event.input.type == EventType::SemanticAction && event.target == event.current &&
                          (event.input.semantic_action == SemanticsAction::ScrollForward ||
                           event.input.semantic_action == SemanticsAction::ScrollBackward);
    const bool key_scroll = event.input.type == EventType::KeyDown &&
                            (event.target == event.current || (!event.input.modifiers.control &&
                                                               (event.input.key == Key::PageUp || event.input.key == Key::PageDown)));
    if ((semantic || key_scroll) && context.default_prevented())
        return;
    const auto wheel = event.input.type == EventType::Wheel;
    if (semantic || key_scroll)
        stop();
    auto visual = context.visual(viewport_);
    if (!visual || visual->viewport.is_none())
        return;
    auto actual = context.document().viewport_metrics(viewport_);
    auto metrics = actual.is_ok() ? *actual : *visual->viewport;
    auto next = metrics.offset;
    const auto line_step = style_.line_step > 0 ? style_.line_step : Scalar(40);
    if (focus_on_pointer_ && event.input.type == EventType::PointerDown && event.input.button == PointerButton::Primary) {
        if (context.focus().is_ok())
            context.prevent_default();
    } else if (wheel) {
        const bool deferred = handle_wheel(context, event, metrics);
        if (!deferred && interaction_)
            interaction_.get()->wheel_ended(event.input.device, event.input.scroll_phase, event.input.momentum);
    } else if (semantic || key_scroll) {
        auto page = [&](Scalar direction) {
            if (style_.axes.horizontal && (!style_.axes.vertical || (semantic && metrics.maximum.y <= 0)))
                next.x = shift(next.x, direction * metrics.viewport.width, 1, metrics.maximum.x);
            else
                next.y = shift(next.y, direction * metrics.viewport.height, 1, metrics.maximum.y);
        };
        if (semantic) {
            const auto direction = event.input.semantic_action == SemanticsAction::ScrollForward ? 1 : -1;
            page(style_.reverse_semantics ? -direction : direction);
            if (next == metrics.offset)
                return;
        } else
            switch (event.input.key) {
            case Key::Left:
                next.x = shift(next.x, -1, line_step, metrics.maximum.x);
                break;
            case Key::Right:
                next.x = shift(next.x, 1, line_step, metrics.maximum.x);
                break;
            case Key::Up:
                next.y = shift(next.y, -1, line_step, metrics.maximum.y);
                break;
            case Key::Down:
                next.y = shift(next.y, 1, line_step, metrics.maximum.y);
                break;
            case Key::PageUp:
                page(-1);
                break;
            case Key::PageDown:
                page(1);
                break;
            case Key::Home:
                next = {};
                break;
            case Key::End:
                next = metrics.maximum;
                break;
            default:
                return;
            }
        if (event.target != event.current && next == metrics.offset)
            return;
        if (context.document().set_viewport_offset(viewport_, next).is_ok()) {
            context.prevent_default();
            if (semantic)
                context.stop_propagation();
            if (next != metrics.offset) {
                if (interaction_)
                    interaction_.get()->set_user_activity(ScrollInteraction::UserActivity::Discrete);
                user_scrolled_.emit({ next, metrics.maximum }).unwrap();
                if (interaction_)
                    interaction_.get()->set_user_activity(ScrollInteraction::UserActivity::None);
            }
        }
    }
}

auto ScrollState::rebase_offset(UiDocument &ui, Point value) -> Result<empty, UiError> {
    return interaction_ ? interaction_.get()->rebase_offset(value)
                        : ui.set_viewport_offset(viewport_, value);
}

auto ScrollView::rebase_offset(UiDocument &ui, UiId id, Point value) -> Result<empty, UiError> {
    auto state = ui.state<ScrollState>(id);
    return state ? state->rebase_offset(ui, value) : Result<empty, UiError>(Err(UiError::InvalidId));
}

auto ScrollView::animate_offset(UiDocument &ui, UiId id, Point value, Serial duration_ns)
    -> Result<ScrollAnimation, UiError> {
    auto state = ui.state<ScrollState>(id);
    if (!state || !state->interaction_)
        return Err(UiError::InvalidId);
    return state->interaction_.get()->animate_offset(value, duration_ns);
}

auto ScrollView::retarget_offset(UiDocument &ui, UiId id, const ScrollAnimation &animation, Point value)
    -> Result<empty, UiError> {
    auto state = ui.state<ScrollState>(id);
    if (!state || !state->interaction_)
        return Err(UiError::InvalidId);
    return state->interaction_.get()->retarget_offset(animation, value);
}

namespace {
struct ScrollHostLayout {
    auto measure(LayoutMeasureContext &context, LayoutConstraints bounds) -> Result<Size, UiError> {
        if (context.child_count() != usize(1))
            return Err(UiError::MissingChild);
        return context.measure_child(usize(), bounds);
    }
    auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
        return context.arrange_child(usize(), { 0, 0, size.width, size.height });
    }
};
}

auto ScrollView::prepare(UiDocument &ui, UiEditBatch &edit, Option<UiId> previous, NodeStyle style, ScrollStyle scroll,
                         Option<NodeStyle> before) -> Result<Prepared, UiError> {
    if (!scroll.valid())
        return Err(UiError::InvalidValue);
    auto state = previous.is_some() ? ui.state<ScrollState>(*previous) : nullptr;
    if (previous.is_some() && !state)
        return Err(UiError::InvalidId);
    auto node = previous.is_some() ? edit.existing(*previous) : edit.create(LayoutKind::Custom, style);
    if (!previous)
        edit.layout(node, ScrollHostLayout {});
    if (before.is_some()) {
        edit.style(node, NodeStylePatch::difference(*before, style));
    } else
        edit.style(node, style);
    bool changed = state && state->style() != scroll;
    if (changed) {
        struct Patch final : UiStatePatch {
            ScrollStyle style;
            explicit Patch(ScrollStyle value) : style(value) {}
            auto type() const -> rstd::any::TypeId override { return rstd::any::TypeId::of<ScrollState>(); }
            void publish(UiNodeState &target) override {
                static_cast<UiStoredState<ScrollState> &>(target).value.configure_prepared(style);
            }
        };
        auto patch = Box<Patch>::make(scroll);
        edit.patch(node, Box<UiStatePatch>::from_raw(rstd::move(patch).into_raw().template cast<UiStatePatch>()));
    }
    return Ok(Prepared { node, previous.is_none(), changed });
}

auto ScrollView::prepare_state(UiDocument::PreparedEdit &edit, Prepared prepared, ScrollStyle scroll)
    -> Result<empty, UiError> {
    auto children = edit.children(prepared.node);
    if (children.len() != usize(1))
        return Err(UiError::MissingChild);
    if (prepared.created) {
        auto stored = edit.state(prepared.node, ScrollState(children[usize()], scroll, false));
        if (stored.is_err())
            return stored;
    }
    if (prepared.created || prepared.changed)
        return edit.viewport_layout(children[usize()], scroll.axes, Some(ViewportLayoutOptions(scroll.viewport_layout)));
    return Ok(empty {});
}

auto ScrollView::create(UiSession &session, UiId content, NodeStyle style, ScrollStyle scroll)
    -> Result<UiId, ControlError> {
    auto &ui = session.document();
    if (!scroll.valid())
        return Err(ControlError { Some(UiError::InvalidValue), {} });
    if (!ui.valid(content))
        return Err(ControlError { Some(UiError::InvalidId), {} });
    style.focusable = true;
    auto root = ui.create<CustomLayout>(style);
    if (root.is_err())
        return Err(ControlError { Some(root.unwrap_err()), {} });
    auto id = root.unwrap();
    auto failure = [&](UiError error) -> Result<UiId, ControlError> {
        ui.destroy(id);
        return Err(ControlError { Some(error), {} });
    };
    auto layout = ui.install_layout(id, ScrollHostLayout {});
    if (!layout)
        return failure(layout.unwrap_err());
    auto viewport = ui.append<Viewport>(id);
    if (viewport.is_err())
        return failure(viewport.unwrap_err());
    auto view = viewport.unwrap();
    ui.set_viewport_layout(view, scroll.axes, Some(ViewportLayoutOptions(scroll.viewport_layout))).unwrap();
    auto stored = ui.attach_state(id, ScrollState(view, scroll));
    if (stored.is_err())
        return failure(stored.unwrap_err());
    auto behavior = session.input().attach_behavior<ScrollState>(id);
    if (behavior.is_err()) {
        ui.destroy(id);
        return Err(ControlError { {}, Some(behavior.unwrap_err()) });
    }
    auto attached = ui.attach(view, content);
    if (attached.is_err())
        return failure(attached.unwrap_err());
    auto connected = ui.state<ScrollState>(id)->connect(session, id);
    if (connected.is_err()) {
        ui.destroy(id);
        return Err(connected.unwrap_err());
    }
    return Ok(id);
}

void ScrollView::start_scrollbar_activity(UiDocument &ui, UiId id, ScrollbarActivity &activity) {
    auto state = ui.state<ScrollState>(id);
    if (state && state->interaction_)
        activity.start(state->interaction_);
}

auto ScrollView::scroll_from_scrollbar(UiDocument &ui, UiId id, bool vertical, Scalar position)
    -> Result<empty, UiError> {
    auto route = ui.acquire_route();
    auto state = ui.state<ScrollState>(id);
    if (!state)
        return Err(UiError::InvalidId);
    state->stop();
    const auto viewport = state->viewport();
    auto before = ui.viewport_metrics(viewport);
    if (before.is_err())
        return Err(before.unwrap_err());

    auto offset = before->offset;
    if (vertical)
        offset.y = position * before->maximum.y;
    else
        offset.x = position * before->maximum.x;
    if (offset == before->offset)
        return Ok(empty {});

    auto written = ui.set_viewport_offset(viewport, offset);
    if (written.is_err())
        return written;
    auto after = ui.viewport_metrics(viewport);
    if (after.is_ok() && after->offset != before->offset)
        state->user_scrolled_.emit({ after->offset, after->maximum }).unwrap();
    return Ok(empty {});
}

auto ScrollView::set_offset(UiDocument &ui, UiId id, Point value) -> Result<empty, UiError> {
    auto state = ui.state<ScrollState>(id);
    if (state)
        state->stop();
    return state ? ui.set_viewport_offset(state->viewport(), value) : Result<empty, UiError>(Err(UiError::InvalidId));
}

auto ScrollView::set_delta_resolver(UiDocument &ui, UiId id, Option<Box<ScrollDeltaResolver>> resolver,
                                    Option<Box<ScrollWheelTargetResolver>> wheel_target)
    -> Result<empty, UiError> {
    auto state = ui.state<ScrollState>(id);
    if (!state)
        return Err(UiError::InvalidId);
    state->resolve_delta_ = rstd::move(resolver);
    state->resolve_wheel_target_ = rstd::move(wheel_target);
    return Ok(empty {});
}

auto ScrollView::set_snap_layout(UiDocument &ui, UiId id, Option<Box<ScrollSnapLayout>> layout)
    -> Result<empty, UiError> {
    auto state = ui.state<ScrollState>(id);
    if (!state)
        return Err(UiError::InvalidId);
    state->snap_layout_ = rstd::move(layout);
    return Ok(empty {});
}

auto ScrollView::bind_nested_scroll(UiDocument &ui, UiId id, Box<ScrollNestedCallback> callback,
                                    Option<Box<ScrollNestedDragCallback>> finish)
    -> Result<ScrollNestedBinding, UiError> {
    const NodeStateKey key { rstd::any::TypeId::of<NestedConnection>(), 0 };
    auto previous = ui.state<NestedConnection>(id, key);
    if (previous && previous->guard.alive())
        return Err(UiError::PropertyOwned);
    auto owner = rstd::rc::make_rc<ScrollNestedReceiver>(rstd::move(callback), rstd::move(finish));
    auto binding = ui.bindings().make();
    NestedConnection entry { owner.downgrade(), binding.guard() };
    if (previous)
        *previous = rstd::move(entry);
    else {
        auto attached = ui.attach_state(id, rstd::move(entry), key);
        if (attached.is_err())
            return Err(attached.unwrap_err());
    }
    return Ok(ScrollNestedBinding(rstd::move(owner), rstd::move(binding)));
}

auto ScrollView::metrics(UiDocument &ui, UiId id) -> Result<ViewportMetrics, UiError> {
    auto state = ui.state<ScrollState>(id);
    return state ? ui.viewport_metrics(state->viewport()) : Result<ViewportMetrics, UiError>(Err(UiError::InvalidId));
}

auto ScrollView::content(UiDocument &ui, UiId id) -> Result<Option<UiId>, UiError> {
    auto state = ui.state<ScrollState>(id);
    return state ? ui.viewport_content(state->viewport()) : Result<Option<UiId>, UiError>(Err(UiError::InvalidId));
}

auto ScrollView::attach_content(UiDocument &ui, UiId id, UiId content) -> Result<empty, UiError> {
    auto state = ui.state<ScrollState>(id);
    return state ? ui.attach(state->viewport(), content) : Result<empty, UiError>(Err(UiError::InvalidId));
}

auto ScrollView::set_style(UiDocument &ui, UiId id, ScrollStyle style) -> Result<empty, UiError> {
    auto state = ui.state<ScrollState>(id);
    return state ? state->set_style(ui, style) : Result<empty, UiError>(Err(UiError::InvalidId));
}
} // namespace vui
