export module vui:input.router;
import :input.focus;
import :input.hit_test;
import :input.protocol;
import :interaction.arena;
import :input.scopes;
import :scene.visual;
using namespace rstd::prelude;

export namespace vui {
struct ConnectionId {
    Serial owner {}, value {};
    friend auto operator==(const ConnectionId &, const ConnectionId &) -> bool = default;
};
struct InputAvailability {
    bool mounted {}, visible {}, enabled {}, window_focused {}, pointer {};
    Serial mount_generation {};
    auto operator==(const InputAvailability &) const -> bool = default;
};
struct KeyPressAlias {
    Key source;
    Modifiers modifiers;
    Key target;
};
enum class PointerCaptureMode { Routed,
                                Exclusive };
class EventRouter;
class EventContext;
struct Behavior {
    template <class Self, class Delegate = void>
    struct Api {
        using Trait = Behavior;
        void handle(EventContext &context, const RoutedEvent &event) { rstd::trait_call<0>(this, context, event); }
    };
    template <class T>
    using Funcs = rstd::TraitFuncs<&T::handle>;
};
class EventContext {
    EventRouter &router_;
    const RoutedEvent &event_;
    bool &stopped_;
    bool &prevented_;
    Point &remaining_scroll_;
    Serial registration_ {};
    bool retiring_ {};
    const Option<BindingGuard> *scroll_behavior_ {};
    Option<Point> host_local_;
    bool modifier_contains_ {};
    using ScrollCompletion = rstd::dyn<rstd::FnMut<Point()>>;
    auto defer_scroll_completion(Box<ScrollCompletion> completion) -> Result<empty, InputError>;
    friend class EventRouter;
    EventContext(EventRouter &router, const RoutedEvent &event, bool &stopped, bool &prevented, Point &remaining_scroll)
        : router_(router), event_(event), stopped_(stopped), prevented_(prevented),
          remaining_scroll_(remaining_scroll) {}

  public:
    auto document() -> UiDocument &;
    auto visual(UiId id) const -> const UiVisual *;
    auto content_position() const -> Option<Point>;
    auto completed_content(UiId id, Serial source_id) const -> Result<Option<FrameContent>, FrameError>;
    auto completed_image(UiId id, Serial image_id) const -> Result<Option<FrameImage>, FrameError>;
    auto scroll_remaining() const -> Point { return remaining_scroll_; }
    auto consume_scroll(Point amount) -> Result<empty, InputError>;
    // The final wheel behavior at a node may settle its layout before reporting consumption.
    auto can_defer_scroll() const -> bool;
    template <class F>
    auto defer_scroll(F completion) -> Result<empty, InputError> {
        if (!can_defer_scroll())
            return Err(InputError::Unavailable);
        return defer_scroll_completion(Box<ScrollCompletion>::make(rstd::move(completion)));
    }
    void stop_propagation() { stopped_ = true; }
    void prevent_default() { prevented_ = true; }
    auto default_prevented() const -> bool { return prevented_; }
    auto hit_within() const -> bool;
    auto capture_pointer(PointerCaptureMode mode = PointerCaptureMode::Routed) -> Result<empty, InputError>;
    auto release_pointer() -> Result<empty, InputError>;
    // Suppress cursor-based focus clearing for this PointerDown. Explicit focus requests still apply.
    void retain_focus_on_pointer_press();
    auto focus() -> Result<empty, InputError>;
    auto focus_revision() const -> Serial;
    auto focused_text_link() const -> Option<Serial>;
    auto activate_text_link(Serial id) -> bool;
    auto restart_text_input() -> Result<empty, InputError>;
    auto read_clipboard() -> Result<String, ClipboardError>;
    auto request_clipboard() -> Result<Serial, ClipboardError>;
    auto request_clipboard_write(ref<str>) -> Result<Serial, ClipboardError>;
    auto write_clipboard(ref<str>) -> Result<empty, ClipboardError>;
    template <class F>
    auto defer(F callback) -> Result<Serial, UiError> {
        return document().defer(rstd::move(callback));
    }
};

class EventRouter {
    friend class EventContext;
    friend class UiSession;
    friend class Semantics;
    struct BehaviorEntry {
        UiId target;
        NodeStateKey role;
        Serial registration { new_session() }, group {};
        explicit BehaviorEntry(UiId id, NodeStateKey key = {}) : target(id), role(key) {}
        Option<BindingGuard> binding;
        InputDelivery delivery { InputDelivery::EverySample };
        bool input_position {};
        virtual ~BehaviorEntry() = default;
        virtual void invoke(EventContext &, const RoutedEvent &) = 0;
    };
    template <class T>
    struct NodeBehavior : BehaviorEntry {
        NodeBehavior(UiId id, NodeStateKey key) : BehaviorEntry(id, key) {}
        void invoke(EventContext &context, const RoutedEvent &event) override {
            if (auto state = context.document().template state<T>(this->target, this->role))
                rstd::as<vui::Behavior>(*state).handle(context, event);
        }
    };
    struct Handler {
        ConnectionId id;
        UiId target;
        EventType type;
        RoutePhase phase;
        Serial registration { new_session() }, group {};
        bool active { true }, owns_binding {};
        ScopeAccess access { ScopeAccess::Scoped };
        Option<BindingGuard> binding;
        Handler(ConnectionId id, UiId target, EventType type, RoutePhase phase)
            : id(id), target(target), type(type), phase(phase) {}
        virtual ~Handler() = default;
        virtual void invoke(EventContext &, const RoutedEvent &) = 0;
    };
    template <class F>
    struct Callback : Handler {
        F function;
        Callback(ConnectionId id, UiId target, EventType type, RoutePhase phase, F function)
            : Handler(id, target, type, phase), function(rstd::move(function)) {}
        void invoke(EventContext &context, const RoutedEvent &event) override { function(context, event); }
    };
    struct PointerRecipient {
        Serial registration, group;
        UiId current, target;
        RoutePhase phase;
    };
    struct PositionedHover {
        UiId node;
        Serial registration;
        auto operator==(const PositionedHover &) const -> bool = default;
    };
    struct PassiveHoverTarget {
        UiId node;
        Option<NodeStateKey> modifier;
        auto operator==(const PassiveHoverTarget &) const -> bool = default;
    };
    struct Pointer {
        Index id {};
        Point position {};
        PointerKind kind {};
        unsigned buttons {};
        Option<UiId> hover, capture, sequence_target;
        DeviceId device {};
        SequenceId sequence {};
        Serial capture_registration {};
        Vec<PointerRecipient> recipients;
        bool contact {}, claimed {}, relinquished {};
        SampleTime sample_time;
        NativeCaptureResult native_capture { NativeCaptureResult::Unsupported };
        bool inside_window { true };
        Vec<UiId> hover_path;
        Vec<PositionedHover> positioned_hover;
        bool hover_dirty {}, hit_pending { true };
        Option<PassiveHoverTarget> passive_hover;
    };
    enum class CommandType { Capture,
                             Release,
                             Focus,
                             RestartText,
                             CancelSubtree };
    struct Command {
        CommandType type;
        Index pointer {};
        Option<UiId> target;
        InputEvent input;
        DeviceId device {};
        FocusDirection direction { FocusDirection::Enter };
        FocusOrigin focus_origin { FocusOrigin::Programmatic };
        bool force_focus {}, report_focus_refusal {};
        PointerCaptureMode capture_mode { PointerCaptureMode::Routed };
        Option<Serial> text_link;
        Serial registration {};
    };
    UiDocument &document_;
    Serial owner_ { new_session() }, next_handler_ { 1 };
    Serial registration_group_ {};
    bool *group_registered_ {};
    void set_registration_group(Serial group, bool *registered) {
        registration_group_ = group;
        group_registered_ = registered;
        arena_.set_registration_group(group, registered);
    }
    Vec<Box<Handler>> handlers_;
    Vec<Box<BehaviorEntry>> behaviors_;
    template <class T>
    struct AvailabilityObserver {
        UiId target;
        BindingGuard guard;
        T available {};
        Box<rstd::dyn<rstd::FnMut<void(const T &)>>> changed;
    };
    Vec<AvailabilityObserver<bool>> pointer_observers_;
    Vec<AvailabilityObserver<InputAvailability>> input_observers_;
    Vec<AvailabilityObserver<FocusState>> focus_observers_;
    struct PassiveHoverObserver {
        PassiveHoverTarget target;
        BindingGuard guard;
        Box<rstd::dyn<rstd::FnMut<void(bool)>>> changed;
        bool require_hit {};
    };
    Vec<PassiveHoverObserver> passive_hover_observers_;
    bool availability_dirty_ {};
    struct ObserverIndex {
        usize index;
        bool pointer;
    };
    rstd::collections::HashMap<Index, Vec<ObserverIndex>> availability_index_;
    bool availability_index_dirty_ { true };
    Serial disconnected_revision_ {}, live_availability_revision_ {};
    Vec<usize> pending_pointer_, pending_input_;
    void index_availability();
    void select_availability(slice<UiId> roots, const InputSnapshot *next);
    void synchronize_availability(const InputSnapshot *next);
    void prune_availability();
    struct NodeRoutes {
        Vec<usize> behaviors, handlers;
    };
    Vec<NodeRoutes> node_routes_;
    bool routes_dirty_ { true }, prune_requested_ { true };
    Serial route_disconnect_revision_ {}, destruction_revision_ {};
    Vec<BindingGuard> polled_routes_;
    void watch_route_guard(const BindingGuard &guard) {
        if (!prune_requested_ && !document_.bindings().tracks_disconnect(guard))
            polled_routes_.push(BindingGuard(guard));
    }
    auto expired_receivers() const -> bool;
    void prune_routes();
    usize every_sample_ {}, motion_handlers_ {}, positioned_behaviors_ {};
    void index_routes();
    auto node_routes(UiId id) -> NodeRoutes * {
        index_routes();
        return usize(id.slot) < node_routes_.len() ? &node_routes_[usize(id.slot)] : nullptr;
    }
    Vec<Pointer> pointers_;
    Vec<PointerContact> contacts_;
    InputArena arena_ { document_ };
    InputScopes scopes_ { document_ };
    using PlatformBackCallback = Box<rstd::dyn<rstd::FnMut<bool(const PlatformBackGesture &)>>>;
    struct PlatformBackTarget {
        UiId node;
        BindingGuard guard;
        rstd::rc::Rc<PlatformBackCallback> callback;
    };
    Vec<PlatformBackTarget> platform_back_targets_;
    Option<PlatformBackTarget> platform_back_active_;
    Serial platform_back_mount_ {};
    bool delivering_platform_back_ {}, platform_back_invalidated_ {};
    auto platform_back_available(const PlatformBackTarget &target) const -> bool;
    SequenceId next_sequence_ { 1 };
    Vec<Command> commands_;
    struct Transfer {
        ParticipantId participant;
        Vec<PointerKey> pointers;
    };
    Vec<Transfer> transfers_;
    Vec<Vec<PointerKey>> releases_;
    Option<InputSnapshot> update_;
    Option<UiFrame> completed_frame_;
    auto completed_node(UiId id) const -> bool;
    Serial completed_frame_id_ {};
    Option<UiDocument::RouteScope> scope_;
    Option<UiId> focus_;
    struct TextLinkFocus {
        Serial id, revision, mount;
        auto operator==(const TextLinkFocus &) const -> bool = default;
    };
    Option<TextLinkFocus> text_link_focus_;
    using TextLinkActivation = Box<rstd::dyn<rstd::FnMut<bool(Serial)>>>;
    struct TextLinkBinding {
        UiId node;
        BindingGuard guard;
        TextLinkActivation activate;
    };
    rstd::collections::HashMap<Index, TextLinkBinding> text_link_actions_;
    Serial focus_revision_ {};
    InputMode input_mode_ { InputMode::Keyboard };
    AutoClearFocusBehavior auto_clear_focus_ { AutoClearFocusBehavior::Default };
    bool focus_captured_ {}, focus_dirty_ {}, focus_visible_ {};
    bool retain_pointer_focus_ {};
    bool sharing_ {};
    Vec<UiId> shared_targets_;
    Vec<UiId> route_nodes_, owner_targets_;
    struct RouteState {
        InputEvent input;
        UiId target;
        Serial cutoff;
        Point remaining;
        bool stopped {}, prevented {};
        Pointer *pointer {};
    };
    struct WheelCompletion {
        Box<EventContext::ScrollCompletion> complete;
        Option<BindingGuard> guard;
    };
    struct DeferredWheel {
        InputSnapshot snapshot;
        Vec<UiId> nodes;
        usize cursor;
        RouteState route;
        WheelCompletion completion;
    };
    bool wheel_deferral_ {};
    Option<WheelCompletion> wheel_completion_;
    Option<DeferredWheel> deferred_wheel_;
    bool busy_ {}, controls_ { true }, window_focused_ { true }, closed_ {};
    Option<InputError> failure_;
    InputWork work_;
    Option<Box<rstd::dyn<rstd::FnMut<void(EventRouter &, const InputEvent &)>>>> navigation_;
    Vec<KeyPressAlias> key_press_aliases_;
    struct FocusHistory {
        UiId child;
        Serial group_mount, child_mount, key;
    };
    struct FocusPolicy {
        UiId node;
        FocusProperties properties;
        Option<Box<FocusRoute>> route;
        Option<FocusHistory> history;
    };
    Vec<FocusPolicy> focus_policies_;
    struct ModifierFocusTarget {
        NodeStateKey role;
        Focusability mode;
    };
    struct ModifierFocusTargets {
        UiId node;
        Vec<ModifierFocusTarget> targets;
    };
    rstd::collections::HashMap<Index, ModifierFocusTargets> modifier_focus_targets_;
    bool resolving_focus_ {};
    struct FocusSearchProvider {
        UiId root;
        BindingGuard guard;
        Box<rstd::dyn<rstd::FnMut<bool(const InputSnapshot &, FocusDirection)>>> extend;
        Box<rstd::dyn<rstd::FnMut<bool()>>> release;
        Box<rstd::dyn<rstd::FnMut<bool(const InputSnapshot &, UiId)>>> accepts;
    };
    Vec<FocusSearchProvider> focus_providers_;
    struct FocusSearch {
        UiId origin, root;
        Serial revision, mount;
        FocusDirection direction { FocusDirection::Next };
        bool selected {};
        Index probes {};
    };
    Option<FocusSearch> focus_search_;
    Option<Box<rstd::dyn<rstd::FnMut<NativeCaptureResult(PointerKind, bool)>>>> native_capture_;
    Option<Box<rstd::dyn<rstd::Fn<Serial()>>>> native_long_press_timeout_;
    Option<Box<rstd::dyn<rstd::Fn<bool(HapticFeedback)>>>> native_haptic_feedback_;
    struct CursorEntry {
        UiId node;
        PointerCursors cursors;
    };
    using NativeCursor = rstd::dyn<rstd::FnMut<void(Option<PointerCursorState>)>>;
    rstd::collections::HashMap<Index, CursorEntry> pointer_cursors_;
    Option<PointerKey> cursor_pointer_;
    Option<PointerCursorState> pointer_cursor_;
    Option<Box<NativeCursor>> native_pointer_cursor_;
    Option<Box<rstd::dyn<rstd::FnMut<NativeTextInputResult(Option<TextInputRequest>)>>>> native_text_input_;
    Option<Box<rstd::dyn<rstd::FnMut<NativeTextInputResult(Option<TextInputState>)>>>> native_text_state_;
    Option<TextInputRequest> text_request_;
    Option<UiId> text_client_;
    NativeTextInputResult text_result_ { NativeTextInputResult::Unsupported };
    struct TextClientEntry {
        UiId client;
        TextSurrounding surrounding;
        TextChangeCause cause { TextChangeCause::Other };
        TextInputComposition composition;
        bool secure {};
        bool resend {};
    };
    Vec<TextClientEntry> text_clients_;
    Option<TextInputState> delivered_text_state_;
    Option<Box<rstd::dyn<rstd::FnMut<Result<String, ClipboardError>()>>>> clipboard_read_;
    Option<Box<rstd::dyn<rstd::FnMut<Result<empty, ClipboardError>(ref<str>)>>>> clipboard_write_;
    Option<Box<rstd::dyn<rstd::FnMut<Result<empty, ClipboardError>(Serial)>>>> clipboard_request_;
    Option<Box<rstd::dyn<rstd::FnMut<Result<empty, ClipboardError>(Serial, Serial, ref<str>)>>>>
        clipboard_write_request_;
    struct ClipboardPending {
        Serial id;
        UiId target;
        Serial focus_revision;
        bool write {};
    };
    Vec<ClipboardPending> clipboard_pending_;
    struct WheelPassThrough {
        UiId target;
        BindingGuard guard;
    };
    Vec<WheelPassThrough> wheel_pass_through_;
    static void path(const InputSnapshot &update, UiId id, Vec<UiId> &result);
    static auto path(const InputSnapshot &update, UiId id) -> Vec<UiId>;
    auto eligible(const InputSnapshot &update, UiId id, bool pointer, bool require_focus = true) const -> bool {
        return input_eligible(update, id, pointer, require_focus) && scopes_.allows(update, id, pointer);
    }
    auto hit_at(const InputSnapshot &snapshot, Point position, bool wheel = false) -> Option<UiId>;
    auto hit_self(const UiVisual &, Point host_local, bool ordinary) -> bool;
    static auto local(const InputSnapshot &update, slice<UiId> route, usize index, Point point) -> Point;
    void refresh_contacts();
    auto pointer(Index id, DeviceId device = 0) -> Pointer *;
    static void record_recipient(Pointer *, const RoutedEvent &, Serial registration, Serial group);
    void invoke_positioned(BehaviorEntry &, EventContext &, const RoutedEvent &, const ModifierHitRegion *, bool inside);
    void behavior(const InputSnapshot &, EventContext &, const RoutedEvent &, bool prevented, Pointer *pointer = nullptr);
    void invoke(const InputSnapshot &update, slice<UiId> nodes, usize index, RoutePhase phase, RouteState &route);
    void bubble(const InputSnapshot &update, Vec<UiId> &nodes, usize cursor, RouteState &route);
    auto route(const InputSnapshot &update, UiId target, InputEvent input, bool direct = false) -> bool;
    auto dispatch_for_session(InputEvent input) -> Result<empty, InputError>;
    auto resume_wheel() -> Result<empty, InputError>;
    auto allows_semantics(const InputSnapshot &snapshot, UiId target) const -> bool;
    auto focus_policy_index(UiId id) const -> usize;
    auto focus_policy(UiId id) const -> const FocusPolicy *;
    auto modifier_focus_target(const UiVisual &) const -> const ModifierFocusTarget *;
    auto modifier_focus_bounds(const InputSnapshot &, UiId) const -> Option<Rect>;
    auto focus_area(UiId id) const -> Option<Rect>;
    auto focus_eligible(const InputSnapshot &snapshot, UiId id) const -> bool;
    auto text_link_view(const InputSnapshot &snapshot, UiId id) const -> const UiVisual *;
    auto text_link_target(UiId node, Option<Serial> link = {}) const -> Option<TextLinkFocus>;
    auto tab_text_link(UiId node, bool backwards, Option<Serial> after = {}) const -> Option<Serial>;
    auto focused_text_link(UiId node) const -> Option<Serial>;
    auto focused_text_link_bounds() const -> Option<Rect>;
    auto activate_text_link(UiId node, Serial link) -> bool;
    auto focus_request_eligible(const InputSnapshot &snapshot, UiId id) const -> bool;
    auto focus_branch(UiId id) const -> bool;
    auto focus_override(const FocusPolicy &, FocusRouteRequest) -> FocusDestination;
    auto focus_order(FocusDirection direction) -> FocusDestination;
    auto saved_focus_child(const FocusPolicy &group) const -> Option<UiId>;
    auto resolve_focus_request(Option<UiId> target, FocusDirection direction) -> FocusDestination;
    void remember_focus_exit(Option<UiId> from, Option<UiId> to);
    auto focus_group_descendant(UiId root, FocusDirection direction) -> Option<UiId>;
    auto navigate_focus(Option<UiId> target, FocusDirection direction) -> Result<empty, InputError>;
    auto focus_accepted(UiId id) -> bool;
    auto focus_retention_boundary(const InputSnapshot &snapshot, UiId target) const -> UiId;
    auto focus_neighbor(FocusDirection direction, bool wrap) -> Option<UiId>;
    auto spatial_focus_neighbor(FocusDirection direction) -> Option<UiId>;
    auto focus_provider(UiId root) -> FocusSearchProvider *;
    auto enclosing_focus_provider(UiId origin, Option<UiId> neighbor, Option<UiId> after = {}) -> FocusSearchProvider *;
    auto continue_focus_search() -> Result<bool, InputError>;
    auto release_focus_search() -> bool;
    auto focus_search_pending() const -> bool { return focus_search_ && !focus_search_->selected; }
    auto dispatch_semantics(UiId target, SemanticsAction action, Option<SemanticsPosition>, Option<Serial> text_link)
        -> Result<bool, InputError>;
    static auto event(EventType type, const Pointer &pointer) -> InputEvent;
    void hover(Pointer &pointer, Option<UiId> target);
    void positioned_hover(Pointer &);
    void passive_hover(Pointer &pointer, Option<PassiveHoverTarget> target);
    void clear_hover(Pointer &pointer);
    void update_hover(Pointer &pointer);
    auto needs_hover(const Pointer &, const InputEvent *next = nullptr) const -> bool;
    auto hover_pending(const InputEvent *next = nullptr) const -> bool;
    auto flush_hover(const InputEvent *next = nullptr) -> Result<empty, InputError>;
    auto maintenance_pending() const -> bool;
    auto synchronize_snapshot(InputSnapshot update, bool defer_hover) -> Result<empty, InputError>;
    void refresh_pointer_cursor();
    void capture_native(Pointer &pointer, bool enabled);
    void release(Pointer &pointer, bool shared = true);
    void cancel(Pointer &pointer, CancelReason reason = CancelReason::Explicit);
    auto capture_registration_alive(const Pointer &) -> bool;
    auto refresh_arena_capture(Pointer &) -> bool;
    auto cancel_retiring_registrations(slice<BehaviorEntry *>, slice<Handler *>, slice<Serial>)
        -> Result<empty, InputError>;
    void dispatch_text_cancelled(UiId client, CancelReason reason);
    void change_focus(Option<UiId> target, CancelReason text_reason = CancelReason::FocusLost,
                      FocusOrigin origin = FocusOrigin::Programmatic, Option<Serial> link = {});
    auto apply_focus_request(Option<UiId> target, FocusDirection direction, bool force = false, Option<UiId> scope = {},
                             FocusOrigin origin = FocusOrigin::Programmatic, Option<Serial> link = {})
        -> Result<empty, InputError>;
    auto change_focus_capture(UiId target, bool captured) -> Result<empty, InputError>;
    void update_input_mode(InputMode mode);
    void cancel_subtree_inputs(UiId root, bool current = false);
    auto text_client_entry(UiId client) -> TextClientEntry *;
    auto text_client_entry(UiId client) const -> const TextClientEntry *;
    auto current_text_state() const -> Option<TextInputState>;
    auto text_client_changed(UiId client) -> Result<empty, InputError>;
    void notify_text_input(bool force);
    void cancel_text_input(CancelReason reason);
    void refresh_text_input(bool force = false);
    void apply_transfer(const OwnershipChange &change);
    void drain();
    void begin();
    void dispatch_availability(auto &observers, UiWork stage, auto read, Vec<usize> *selected = nullptr) {
        auto probes = document_.active_work_probes_;
        auto work = UiWorkProbes::span(probes, stage);
        auto counts = probes ? &probes->counts(stage) : nullptr;
        auto notify = [&](auto &observer) {
            if (!observer.guard.alive())
                return;
            if (counts)
                ++counts->checked;
            auto available = read(observer.target);
            if (available != observer.available) {
                if (counts)
                    ++counts->changed;
                observer.available = available;
                observer.changed->operator()(available);
            }
            if (!document_.valid(observer.target))
                observer.guard.disconnect();
        };
        if (!selected) {
            for (auto &observer : observers)
                notify(observer);
        } else {
            rstd::slice_::sort_unstable_by(selected->as_mut_slice().as_mut_ref(),
                                           [](usize a, usize b) {
                                               return a < b;
                                           });
            usize previous = observers.len();
            for (auto i : *selected) {
                if (previous != i)
                    notify(observers[i]);
                previous = i;
            }
        }
    }
    auto end() -> Result<empty, InputError>;
    auto command(Command value) -> Result<empty, InputError>;
    auto same_mount(const InputSnapshot &next, UiId id, bool pointer) const -> bool;

  public:
    class BehaviorEdit {
        struct Role {
            UiId target;
            NodeStateKey key;
            bool include_group {};
        };
        struct Order {
            UiId target;
            Vec<NodeStateKey> roles;
        };
        Vec<Box<BehaviorEntry>> entries_;
        Vec<BindingGuard> bindings_;
        Vec<Role> retired_;
        Vec<Order> orders_;
        bool published_ {};
        friend class EventRouter;

      public:
        BehaviorEdit() = default;
        BehaviorEdit(const BehaviorEdit &) = delete;
        BehaviorEdit(BehaviorEdit &&) = default;
        ~BehaviorEdit() {
            if (!published_)
                for (auto &binding : bindings_)
                    binding.disconnect();
        }
    };
    class RegistrationScope {
        EventRouter &router_;
        Serial previous_;
        bool *was_registered_;
        friend class EventRouter;
        RegistrationScope(EventRouter &router, Serial group, bool &registered)
            : router_(router), previous_(router.registration_group_), was_registered_(router.group_registered_) {
            router_.set_registration_group(group, &registered);
        }

      public:
        RegistrationScope(const RegistrationScope &) = delete;
        ~RegistrationScope() { router_.set_registration_group(previous_, was_registered_); }
    };
    auto registration_scope(Serial group, bool &registered) -> RegistrationScope { return RegistrationScope(*this, group, registered); }
    template <class T>
        requires rstd::Impled<T, vui::Behavior>
    auto prepare_behavior(BehaviorEdit &edit, const UiDocument::PreparedEdit &document, UiNodeRef ref,
                          NodeStateKey role = {}) -> Result<empty, InputError> {
        if (closed_)
            return Err(InputError::Unavailable);
        if (busy_ || document_.routing())
            return Err(InputError::Reentrant);
        auto target = document.id(ref);
        if (target.session != document_.session() || document.state_type(ref, role) != Some(rstd::any::TypeId::of<T>()))
            return Err(InputError::InvalidId);
        for (const auto &entry : behaviors_)
            if (entry->target == target && entry->role == role && (entry->binding.is_none() || entry->binding->alive()))
                return Err(InputError::InvalidSequence);
        for (const auto &entry : edit.entries_)
            if (entry->target == target && entry->role == role)
                return Err(InputError::InvalidSequence);
        if (behaviors_.len() + edit.entries_.len() >= usize(65536))
            return Err(InputError::Limit);
        auto entry = Box<NodeBehavior<T>>::make(target, role);
        edit.entries_.push(Box<BehaviorEntry>::from_raw(rstd::move(entry).into_raw().template cast<BehaviorEntry>()));
        behaviors_.reserve(edit.entries_.len());
        return Ok(empty {});
    }
    template <class T>
        requires rstd::Impled<T, vui::Behavior>
    auto prepare_bind_behavior(BehaviorEdit &edit, const UiDocument::PreparedEdit &document, UiNodeRef ref,
                               rstd::rc::Weak<T> receiver, InputDelivery delivery = InputDelivery::EverySample,
                               NodeStateKey role = {}, bool input_position = false) -> Result<Binding, InputError> {
        return prepare_receiver_behavior<T>(edit, document, ref, rstd::move(receiver), nullptr, delivery, role, input_position);
    }
    template <class T>
        requires rstd::Impled<T, vui::Behavior>
    auto prepare_bind_behavior(BehaviorEdit &edit, const UiDocument::PreparedEdit &document, UiNodeRef ref,
                               BindingReceiver<T> &receiver, InputDelivery delivery = InputDelivery::EverySample,
                               NodeStateKey role = {}, bool input_position = false) -> Result<Binding, InputError> {
        return prepare_receiver_behavior(edit, document, ref, receiver.downgrade(), &receiver, delivery, role, input_position);
    }

  private:
    template <class T>
        requires rstd::Impled<T, vui::Behavior>
    auto prepare_receiver_behavior(BehaviorEdit &edit, const UiDocument::PreparedEdit &document, UiNodeRef ref,
                                   rstd::rc::Weak<T> receiver, BindingReceiver<T> *lifetime, InputDelivery delivery,
                                   NodeStateKey role, bool input_position) -> Result<Binding, InputError> {
        if (closed_)
            return Err(InputError::Unavailable);
        if (busy_ || document_.routing())
            return Err(InputError::Reentrant);
        auto target = document.id(ref);
        if (target.session != document_.session() || receiver.expired())
            return Err(InputError::InvalidId);
        for (const auto &entry : behaviors_)
            if (entry->target == target && entry->role == role && (entry->binding.is_none() || entry->binding->alive()))
                return Err(InputError::InvalidSequence);
        for (const auto &entry : edit.entries_)
            if (entry->target == target && entry->role == role)
                return Err(InputError::InvalidSequence);
        if (behaviors_.len() + edit.entries_.len() >= usize(65536))
            return Err(InputError::Limit);
        auto binding = lifetime ? document_.bindings().make(*lifetime) : document_.bindings().make(receiver);
        struct Entry : BehaviorEntry {
            rstd::rc::Weak<T> receiver;
            Entry(UiId id, rstd::rc::Weak<T> value, BindingGuard guard, NodeStateKey key, InputDelivery delivery)
                : BehaviorEntry(id, key), receiver(rstd::move(value)) {
                this->binding = Some(rstd::move(guard));
                this->delivery = delivery;
            }
            void invoke(EventContext &context, const RoutedEvent &event) override {
                auto value = receiver.upgrade();
                if (this->binding->alive() && value.is_some())
                    rstd::as<vui::Behavior>(*value->get()).handle(context, event);
            }
        };
        auto entry = Box<Entry>::make(target, rstd::move(receiver), binding.guard(), role, delivery);
        entry.get()->input_position = input_position;
        edit.entries_.push(Box<BehaviorEntry>::from_raw(rstd::move(entry).into_raw().template cast<BehaviorEntry>()));
        edit.bindings_.push(binding.guard());
        behaviors_.reserve(edit.entries_.len());
        return Ok(rstd::move(binding));
    }

  public:
    auto retire_behavior(BehaviorEdit &edit, UiId target, NodeStateKey role, bool include_group = false)
        -> Result<empty, InputError>;
    auto prepare_behavior_order(BehaviorEdit &edit, UiId target, Vec<NodeStateKey> roles) -> Result<empty, InputError>;
    auto publish_behaviors(BehaviorEdit edit) -> Result<empty, InputError>;
    explicit EventRouter(UiDocument &document) : document_(document) {}
    ~EventRouter();
    void begin_input_batch() {
        if (!busy_ && route_disconnect_revision_ != document_.bindings().disconnect_revision())
            prune_requested_ = true;
    }
    EventRouter(const EventRouter &) = delete;
    auto operator=(const EventRouter &) -> EventRouter & = delete;
    template <class T>
        requires rstd::Impled<T, vui::Behavior>
    auto attach_behavior(UiId target, NodeStateKey role = {}) -> Result<empty, InputError> {
        if (closed_)
            return Err(InputError::Unavailable);
        if (busy_ || document_.routing())
            return Err(InputError::Reentrant);
        if (!document_.state<T>(target, role))
            return Err(InputError::InvalidId);
        for (const auto &behavior : behaviors_)
            if (behavior->target == target && behavior->role == role &&
                (behavior->binding.is_none() || behavior->binding->alive()))
                return Err(InputError::InvalidSequence);
        if (behaviors_.len() >= usize(65536))
            return Err(InputError::Limit);
        auto behavior = Box<NodeBehavior<T>>::make(target, role);
        behaviors_.push(Box<BehaviorEntry>::from_raw(rstd::move(behavior).into_raw().template cast<BehaviorEntry>()));
        routes_dirty_ = true;
        return Ok(empty {});
    }
    template <class T>
        requires rstd::Impled<T, vui::Behavior>
    auto bind_behavior(UiId target, rstd::rc::Weak<T> receiver, InputDelivery delivery = InputDelivery::EverySample,
                       NodeStateKey role = {}) -> Result<Binding, InputError> {
        if (closed_)
            return Err(InputError::Unavailable);
        if (busy_ || document_.routing())
            return Err(InputError::Reentrant);
        if (!document_.valid(target))
            return Err(InputError::InvalidId);
        for (const auto &entry : behaviors_)
            if (entry->target == target && entry->role == role && (entry->binding.is_none() || entry->binding->alive()))
                return Err(InputError::InvalidSequence);
        if (behaviors_.len() >= usize(65536))
            return Err(InputError::Limit);
        routes_dirty_ = true;
        auto binding = document_.bindings().make(receiver);
        watch_route_guard(binding.guard());
        struct Entry : BehaviorEntry {
            rstd::rc::Weak<T> receiver;
            Entry(UiId id, rstd::rc::Weak<T> value, BindingGuard guard, NodeStateKey role)
                : BehaviorEntry(id, role), receiver(rstd::move(value)) {
                this->binding = Some(BindingGuard(guard));
            }
            void invoke(EventContext &context, const RoutedEvent &event) override {
                auto value = receiver.upgrade();
                if (this->binding->alive() && value.is_some())
                    rstd::as<vui::Behavior>(*value->get()).handle(context, event);
            }
        };
        auto entry = Box<Entry>::make(target, rstd::move(receiver), binding.guard(), role);
        entry->delivery = delivery;
        entry->group = registration_group_;
        behaviors_.push(Box<BehaviorEntry>::from_raw(rstd::move(entry).into_raw().template cast<BehaviorEntry>()));
        if (group_registered_)
            *group_registered_ = true;
        return Ok(rstd::move(binding));
    }
    template <class T, class F>
    auto bind_on(UiId target, EventType type, rstd::rc::Weak<T> receiver, F function,
                 RoutePhase phase = RoutePhase::Target, ScopeAccess access = ScopeAccess::Scoped)
        -> Result<Binding, InputError> {
        auto binding = document_.bindings().make(receiver);
        auto guard = binding.guard();
        auto result = on(
            target,
            type,
            [receiver = rstd::move(receiver), guard, function = rstd::move(function)](auto &context,
                                                                                      const auto &event) mutable {
                auto value = receiver.upgrade();
                if (guard.alive() && value.is_some())
                    function(*value->get(), context, event);
            },
            phase,
            access);
        if (result.is_err())
            return Err(result.unwrap_err());
        for (auto &handler : handlers_)
            if (handler->id == result.unwrap()) {
                handler->binding = Some(BindingGuard(guard));
                handler->owns_binding = true;
                watch_route_guard(guard);
            }
        return Ok(rstd::move(binding));
    }
    template <class F>
    auto on(UiId target, EventType type, F callback, RoutePhase phase = RoutePhase::Target,
            ScopeAccess access = ScopeAccess::Scoped) -> Result<ConnectionId, InputError> {
        if (closed_)
            return Err(InputError::Unavailable);
        if (!document_.valid(target))
            return Err(InputError::InvalidId);
        if (next_handler_ == ~Serial {} || handlers_.len() >= usize(65536))
            return Err(InputError::Limit);
        routes_dirty_ = true;
        ConnectionId id { owner_, next_handler_++ };
        auto handler = Box<Callback<F>>::make(id, target, type, phase, rstd::move(callback));
        handler->access = access;
        handler->group = registration_group_;
        handlers_.push(Box<Handler>::from_raw(rstd::move(handler).into_raw().template cast<Handler>()));
        if (group_registered_)
            *group_registered_ = true;
        return Ok(id);
    }
    template <class F>
    auto on(UiId target, EventType type, BindingGuard guard, F callback, RoutePhase phase = RoutePhase::Target,
            ScopeAccess access = ScopeAccess::Scoped) -> Result<ConnectionId, InputError> {
        auto result = on(
            target,
            type,
            [guard, callback = rstd::move(callback)](auto &context, const auto &event) mutable {
                if (guard.alive())
                    callback(context, event);
            },
            phase,
            access);
        if (result.is_ok())
            for (auto &handler : handlers_)
                if (handler->id == result.unwrap()) {
                    handler->binding = Some(BindingGuard(guard));
                    watch_route_guard(guard);
                }
        return result;
    }
    auto disconnect(ConnectionId id) -> bool;
    template <class F>
    void set_native_long_press_timeout(F callback) {
        native_long_press_timeout_ = Some(Box<rstd::dyn<rstd::Fn<Serial()>>>::make(rstd::move(callback)));
    }
    auto long_press_timeout_ns() const -> Serial;
    template <class F>
    void set_native_haptic_feedback(F callback) {
        native_haptic_feedback_ = Some(Box<rstd::dyn<rstd::Fn<bool(HapticFeedback)>>>::make(rstd::move(callback)));
    }
    auto perform_haptic_feedback(HapticFeedback feedback) const -> bool;
    template <class F>
    void set_native_capture(F callback) {
        native_capture_ =
            Some(Box<rstd::dyn<rstd::FnMut<NativeCaptureResult(PointerKind, bool)>>>::make(rstd::move(callback)));
    }
    // The nearest policy on the mouse's captured or hovered path wins. Empty shapes inherit.
    auto set_pointer_cursors(UiId target, PointerCursors cursors) -> Result<empty, InputError>;
    auto pointer_cursor() const -> Option<PointerCursorState> { return pointer_cursor_; }
    template <class F>
    auto set_native_pointer_cursor(F callback) -> Result<empty, InputError> {
        auto cleared = clear_native_pointer_cursor();
        if (!cleared)
            return cleared;
        native_pointer_cursor_ = Some(Box<NativeCursor>::make(rstd::move(callback)));
        (*native_pointer_cursor_)->operator()(pointer_cursor_);
        return Ok(empty {});
    }
    auto clear_native_pointer_cursor() -> Result<empty, InputError>;
    // Keep the host alive until this router is closed, destroyed, or explicitly unbound.
    template <class F>
    auto set_native_text_input(F callback) -> Result<empty, InputError> {
        if (closed_)
            return Err(InputError::Unavailable);
        if (busy_ || !document_.can_route())
            return Err(InputError::Reentrant);
        if (native_text_input_.is_some())
            (*native_text_input_)->operator()(None<TextInputRequest>());
        if (native_text_state_.is_some())
            (*native_text_state_)->operator()(None<TextInputState>());
        native_text_state_ = None();
        delivered_text_state_ = None();
        native_text_input_ = Some(
            Box<rstd::dyn<rstd::FnMut<NativeTextInputResult(Option<TextInputRequest>)>>>::make(rstd::move(callback)));
        text_result_ = (*native_text_input_)->operator()(text_request_);
        return Ok(empty {});
    }
    template <class F>
    auto set_native_text_input_state(F callback) -> Result<empty, InputError> {
        if (closed_)
            return Err(InputError::Unavailable);
        if (busy_ || !document_.can_route())
            return Err(InputError::Reentrant);
        if (native_text_input_.is_some())
            (*native_text_input_)->operator()(None<TextInputRequest>());
        if (native_text_state_.is_some())
            (*native_text_state_)->operator()(None<TextInputState>());
        native_text_input_ = None();
        delivered_text_state_ = None();
        native_text_state_ = Some(
            Box<rstd::dyn<rstd::FnMut<NativeTextInputResult(Option<TextInputState>)>>>::make(rstd::move(callback)));
        notify_text_input(true);
        return Ok(empty {});
    }
    auto clear_native_text_input() -> Result<empty, InputError>;
    auto text_input_request() const -> Option<TextInputRequest> { return text_request_; }
    auto text_input_state() const -> Option<TextInputState> { return current_text_state(); }
    auto text_input_client() const -> Option<UiId> { return text_client_; }
    auto text_input_result() const -> NativeTextInputResult { return text_result_; }
    auto set_text_input_secure(UiId client, bool secure) -> Result<empty, InputError>;
    auto set_text_input_surrounding(UiId client, TextSurrounding surrounding,
                                    TextChangeCause cause = TextChangeCause::Other,
                                    TextInputComposition composition = {}, bool resend = false)
        -> Result<empty, InputError>;
    auto restart_text_input(UiId client) -> Result<empty, InputError> {
        if (text_client_ != Some(client))
            return Err(InputError::Unavailable);
        return command({ CommandType::RestartText, 0, Some(client) });
    }
    template <class Read, class Write>
    auto set_clipboard(Read read, Write write) -> Result<empty, InputError> {
        if (closed_)
            return Err(InputError::Unavailable);
        if (busy_ || !document_.can_route())
            return Err(InputError::Reentrant);
        clipboard_request_ = None();
        clipboard_write_request_ = None();
        clipboard_pending_.clear();
        clipboard_read_ = Some(Box<rstd::dyn<rstd::FnMut<Result<String, ClipboardError>()>>>::make(rstd::move(read)));
        clipboard_write_ =
            Some(Box<rstd::dyn<rstd::FnMut<Result<empty, ClipboardError>(ref<str>)>>>::make(rstd::move(write)));
        return Ok(empty {});
    }
    template <class Request>
    auto set_clipboard_request(Request request) -> Result<empty, InputError> {
        if (closed_)
            return Err(InputError::Unavailable);
        if (busy_ || !document_.can_route())
            return Err(InputError::Reentrant);
        clipboard_pending_.retain([](const ClipboardPending &pending) {
            return pending.write;
        });
        clipboard_request_ =
            Some(Box<rstd::dyn<rstd::FnMut<Result<empty, ClipboardError>(Serial)>>>::make(rstd::move(request)));
        return Ok(empty {});
    }
    template <class Request>
    auto set_clipboard_write_request(Request request) -> Result<empty, InputError> {
        if (closed_)
            return Err(InputError::Unavailable);
        if (busy_ || !document_.can_route())
            return Err(InputError::Reentrant);
        clipboard_pending_.retain([](const ClipboardPending &pending) {
            return !pending.write;
        });
        clipboard_write_request_ =
            Some(Box<rstd::dyn<rstd::FnMut<Result<empty, ClipboardError>(Serial, Serial, ref<str>)>>>::make(
                rstd::move(request)));
        return Ok(empty {});
    }
    auto clear_clipboard() -> Result<empty, InputError>;
    auto read_clipboard() -> Result<String, ClipboardError>;
    auto request_clipboard(UiId target) -> Result<Serial, ClipboardError>;
    auto write_clipboard(ref<str> text) -> Result<empty, ClipboardError>;
    auto request_clipboard_write(UiId target, Serial activation, ref<str> text) -> Result<Serial, ClipboardError>;
    auto native_capture(Index id, DeviceId device = 0) const -> NativeCaptureResult;
    template <class F>
    void set_navigation(F policy) {
        navigation_ =
            Some(Box<rstd::dyn<rstd::FnMut<void(EventRouter &, const InputEvent &)>>>::make(rstd::move(policy)));
    }
    // A successful Begin captures subsequent samples, including the terminal event, for this mounted target.
    template <class F>
    auto on_platform_back(UiId target, F callback) -> Result<Binding, InputError> {
        if (closed_)
            return Err(InputError::Unavailable);
        if (busy_ || delivering_platform_back_ || document_.routing())
            return Err(InputError::Reentrant);
        if (!document_.valid(target))
            return Err(InputError::InvalidId);
        platform_back_targets_.retain([](const auto &entry) {
            return entry.guard.alive();
        });
        if (platform_back_targets_.len() >= usize(4096))
            return Err(InputError::Limit);
        auto binding = document_.bindings().make();
        platform_back_targets_.push(
            { target, binding.guard(), rstd::rc::make_rc<PlatformBackCallback>(PlatformBackCallback::make(rstd::move(callback))) });
        return Ok(rstd::move(binding));
    }
    auto can_handle_platform_back() const -> bool;
    auto platform_back(PlatformBackGesture gesture) -> bool;
    // Route an unhandled, non-repeating key press again with its unmodified alias before navigation.
    void set_key_press_aliases(Vec<KeyPressAlias> aliases) { key_press_aliases_ = rstd::move(aliases); }
    // Skip this subtree during wheel hit testing while the binding is alive.
    auto pass_wheel_through(UiId target) -> Result<Binding, InputError>;
    auto pointer_available(UiId id) const -> bool;
    auto hovered(UiId id, PointerKind kind = PointerKind::Mouse) const -> bool;
    auto passively_hovered(UiId target, NodeStateKey role) const -> bool;
    // Observe the topmost registered mouse-hover region without changing event routing or focus.
    template <class F>
    auto on_passive_hover_changed(UiId target, F callback, Option<NodeStateKey> modifier = {}, bool require_hit = false)
        -> Result<Binding, InputError> {
        if (closed_)
            return Err(InputError::Unavailable);
        if (busy_ || document_.routing())
            return Err(InputError::Reentrant);
        if (!document_.valid(target))
            return Err(InputError::InvalidId);
        passive_hover_observers_.retain([](const auto &entry) {
            return entry.guard.alive();
        });
        if (passive_hover_observers_.len() >= usize(65536))
            return Err(InputError::Limit);
        const PassiveHoverTarget region { target, modifier };
        for (const auto &entry : passive_hover_observers_)
            if (entry.target == region)
                return Err(InputError::InvalidSequence);
        auto binding = document_.bindings().make();
        passive_hover_observers_.push(
            { region, binding.guard(), Box<rstd::dyn<rstd::FnMut<void(bool)>>>::make(rstd::move(callback)), require_hit });
        for (auto &pointer : pointers_) {
            if (pointer.passive_hover == Some(region))
                pointer.passive_hover = None();
            pointer.hit_pending = true;
        }
        return Ok(rstd::move(binding));
    }
    auto input_availability(UiId id) -> InputAvailability;
    template <class F>
    auto on_input_availability_changed(UiId target, F callback) -> Result<Binding, InputError> {
        if (closed_)
            return Err(InputError::Unavailable);
        if (busy_ || document_.routing())
            return Err(InputError::Reentrant);
        if (!document_.valid(target))
            return Err(InputError::InvalidId);
        prune_availability();
        if (input_observers_.len() >= usize(65536))
            return Err(InputError::Limit);
        auto binding = document_.bindings().make();
        input_observers_.push(
            { target, binding.guard(), input_availability(target), Box<rstd::dyn<rstd::FnMut<void(const InputAvailability &)>>>::make(rstd::move(callback)) });
        availability_index_dirty_ = true;
        return Ok(rstd::move(binding));
    }
    template <class F>
    auto on_pointer_availability_changed(UiId target, F callback) -> Result<Binding, InputError> {
        if (closed_)
            return Err(InputError::Unavailable);
        if (busy_ || document_.routing())
            return Err(InputError::Reentrant);
        if (!document_.valid(target))
            return Err(InputError::InvalidId);
        prune_availability();
        if (pointer_observers_.len() >= usize(65536))
            return Err(InputError::Limit);
        auto binding = document_.bindings().make();
        pointer_observers_.push(
            { target, binding.guard(), pointer_available(target), Box<rstd::dyn<rstd::FnMut<void(const bool &)>>>::make([callback = rstd::move(callback)](const bool &value) mutable {
                  callback(value);
              }) });
        availability_index_dirty_ = true;
        return Ok(rstd::move(binding));
    }
    auto focus_candidates() const -> Vec<UiId>;
    auto set_focus_properties(UiId id, FocusProperties properties, Option<Box<FocusRoute>> route = {})
        -> Result<empty, InputError>;
    auto clear_focus_properties(UiId id) -> Result<empty, InputError>;
    auto set_modifier_focus_target(UiId id, NodeStateKey role, Focusability mode) -> Result<empty, InputError>;
    void clear_modifier_focus_target(UiId id, NodeStateKey role);
    auto move_focus(bool backwards) -> Result<empty, InputError>;
    auto move_focus(FocusDirection direction) -> Result<empty, InputError>;
    template <class Extend, class Release, class Accepts>
    auto on_focus_search(UiId root, Extend extend, Release release, Accepts accepts) -> Result<Binding, InputError> {
        if (closed_)
            return Err(InputError::Unavailable);
        if (busy_ || !document_.can_route())
            return Err(InputError::Reentrant);
        if (!document_.valid(root))
            return Err(InputError::InvalidId);
        focus_providers_.retain([](const auto &provider) {
            return provider.guard.alive();
        });
        if (focus_provider(root))
            return Err(InputError::InvalidSequence);
        if (focus_providers_.len() >= usize(4096))
            return Err(InputError::Limit);
        auto binding = document_.bindings().make();
        focus_providers_.push(
            { root, binding.guard(), Box<rstd::dyn<rstd::FnMut<bool(const InputSnapshot &, FocusDirection)>>>::make([extend = rstd::move(extend)](const InputSnapshot &snapshot, FocusDirection direction) mutable {
                  if constexpr (requires { extend(snapshot, direction); })
                      return extend(snapshot, direction);
                  else
                      return (direction == FocusDirection::Next || direction == FocusDirection::Previous) &&
                             extend(direction == FocusDirection::Previous);
              }),
              Box<rstd::dyn<rstd::FnMut<bool()>>>::make(rstd::move(release)),
              Box<rstd::dyn<rstd::FnMut<bool(const InputSnapshot &, UiId)>>>::make(rstd::move(accepts)) });
        return Ok(rstd::move(binding));
    }
    auto transfer_input(ParticipantId participant, slice<PointerKey> pointers) -> Result<empty, InputError>;
    auto arena() -> InputArena & { return arena_; }
    auto release_input(slice<PointerKey> pointers) -> Result<empty, InputError>;
    auto work() const -> InputWork { return work_; }
    auto contacts() const -> slice<PointerContact> { return contacts_.as_slice(); }
    auto focused() const -> Option<UiId> { return focus_; }
    // Attach activation to the links projected by this text node.
    auto bind_text_link_action(UiId node, TextLinkActivation action) -> Result<Binding, InputError>;
    auto focus_state(UiId target) const -> FocusState;
    auto input_mode() const -> InputMode { return input_mode_; }
    auto auto_clear_focus_behavior() const -> AutoClearFocusBehavior { return auto_clear_focus_; }
    void set_auto_clear_focus_behavior(AutoClearFocusBehavior behavior) { auto_clear_focus_ = behavior; }
    auto capture_focus(UiId target) -> Result<empty, InputError> { return change_focus_capture(target, true); }
    auto free_focus(UiId target) -> Result<empty, InputError> { return change_focus_capture(target, false); }
    template <class F>
    auto on_focus_changed(UiId target, F callback) -> Result<Binding, InputError> {
        if (closed_)
            return Err(InputError::Unavailable);
        if (busy_ || document_.routing())
            return Err(InputError::Reentrant);
        if (!document_.valid(target))
            return Err(InputError::InvalidId);
        focus_observers_.retain([](const auto &observer) {
            return observer.guard.alive();
        });
        if (focus_observers_.len() >= usize(65536))
            return Err(InputError::Limit);
        auto binding = document_.bindings().make();
        focus_observers_.push({ target, binding.guard(), focus_state(target), Box<rstd::dyn<rstd::FnMut<void(const FocusState &)>>>::make(rstd::move(callback)) });
        return Ok(rstd::move(binding));
    }
    auto cancel_subtree(UiId root) -> Result<empty, InputError>;
    auto cancel_detached() -> Result<empty, InputError>;
    auto focus_revision() const -> Serial { return focus_revision_; }
    auto captured(Index id, DeviceId device = 0) const -> Option<UiId>;
    auto open_scope(UiId root, InputScopeOptions options, BindingGuard guard)
        -> Result<InputScopeRegistration, InputError> {
        return scopes_.open(root, options, guard);
    }
    auto set_scope_options(const InputScopeRegistration &scope, InputScopeOptions options)
        -> Result<empty, InputError> {
        return scopes_.set_options(scope, options);
    }
    auto pointer_scope_allows(UiId target) const -> bool {
        return !closed_ && update_ && scopes_.allows(*update_, target, true);
    }
    auto focus_when_ready(UiId target, Option<ScopeId> scope, BindingGuard guard)
        -> Result<FocusRequestId, InputError> {
        return scopes_.request(target, scope, guard);
    }
    auto focus_when_ready(UiId target, ScopeId scope, BindingGuard guard) -> Result<FocusRequestId, InputError> {
        return scopes_.request(target, Some(scope), guard);
    }
    auto bookmark_focus() const -> FocusBookmark {
        return update_.is_some() ? scopes_.bookmark(*update_, focus_) : FocusBookmark {};
    }
    auto restore_focus(const FocusBookmark &bookmark) -> Result<bool, InputError> {
        if (!update_ || focus_)
            return Ok(false);
        auto target = scopes_.restore_target(*update_, { bookmark, false }, [this](const InputSnapshot &snapshot, UiId id) {
            return focus_request_eligible(snapshot, id);
        });
        if (!target)
            return Ok(false);
        auto restored = request_focus(target);
        return restored.is_ok() ? Result<bool, InputError>(Ok(true))
                                : Result<bool, InputError>(Err(restored.unwrap_err()));
    }
    auto poll_scope_events() -> Vec<ScopeEvent> { return scopes_.poll_events(); }
    auto poll_focus_events() -> Vec<FocusRequestEvent> { return scopes_.poll_focus_events(); }
    auto scope_diagnostics() const -> ScopeDiagnostics { return scopes_.diagnostics(); }
    auto focus_request_result(FocusRequestId id) const -> Option<FocusRequestEvent> { return scopes_.focus_result(id); }
    auto pending_sync() const -> bool;
    auto request_focus(Option<UiId> target, FocusDirection direction = FocusDirection::Enter,
                       FocusOrigin origin = FocusOrigin::Programmatic) -> Result<empty, InputError> {
        if (!target && direction == FocusDirection::Enter)
            direction = FocusDirection::Exit;
        return command({ .type = CommandType::Focus, .target = target, .direction = direction, .focus_origin = origin, .report_focus_refusal = true });
    }
    auto clear_focus(bool force = false) -> Result<empty, InputError> {
        return command({ .type = CommandType::Focus, .direction = FocusDirection::Exit, .force_focus = force, .report_focus_refusal = true });
    }
    auto synchronize(InputSnapshot update) -> Result<empty, InputError>;
    auto can_coalesce(const InputEvent &a, const InputEvent &b) -> bool;
    auto snapshot() const -> Option<InputSnapshot> {
        return update_.is_some() ? Some(InputSnapshot(*update_)) : None<InputSnapshot>();
    }
    auto completed_content(UiId id, Serial source_id) const -> Result<Option<FrameContent>, FrameError>;
    auto completed_image(UiId id, Serial image_id) const -> Result<Option<FrameImage>, FrameError>;
    auto dispatch(InputEvent input) -> Result<empty, InputError>;
    auto close() -> Result<empty, InputError>;
};
} // namespace vui
