export module vui:runtime.session;
import :input.router;
import :motion.drivers;
import :scene.visual;
import :frame.types;
import :frame.content;
import :memory;
import :state.bindings;
import :runtime.delivery;
#if !__is_target_os(unknown)
import :runtime.async;
#endif
import :runtime.update;
import :semantics;
import rstd;
using namespace rstd::prelude;

export namespace vui {
enum class SessionStage {
    Closed,
    Reentrant,
    Timing,
    Surface,
    Update,
    Input,
    Publish,
    Apply,
    Limit,
    Backpressure,
    Animation,
    Async
};
struct SessionError {
    SessionStage stage;
    Option<UiError> ui {};
    Option<InputError> input {};
    Option<PublishError> publish {};
    Option<ApplyError> apply {};
    usize processed_events {};
    Option<AnimationError> animation {};
    Option<rstd::io::ErrorKind> async_error {};
};
struct ContentScanStats {
    Serial checked {}, lists {}, operations {}, notified_sources {}, initial_scans {}, full_fallbacks {};
};
struct AdvanceResult {
    Serial ui_revision {}, render_revision {};
    UpdateStats stats;
    bool frame_needed {};
    usize processed_events {};
    bool animations_active {};
    bool state_pending {};
    SceneBuildStats scene {};
    ContentScanStats content {};
    bool paint_only {};
};
struct AdvanceScheduling {
    bool frame_opportunity { true };
    bool allow_paint_only { true };
};
struct AdvanceSchedule {
    Option<Serial> next_tick;
    bool continuous {};
};
struct AdvanceTimings {
    Serial document {}, ui_revision {}, render_revision {};
    FrameTiming requested;
    CpuTiming advance, geometry, update, layout, paint, collect, input, build, apply;
    UpdateStats work;
    usize processed_events {};
    Option<SessionStage> error;
};
struct InputSample {
    usize index {};
    InputStamp stamp;
    Option<rstd::time::Instant> dispatch_started, dispatch_finished;
    bool dispatched {}, coalesced {};
    SampleTime sample_time;
    Option<Serial> age_at_receipt_ns;
    Serial history_count {}, history_lost {};
    InputWork work;
    EventType type {};
};
struct InputBatchTiming {
    Serial document {}, sequence {}, successful_sequence {}, scene_session {}, ui_revision {}, render_revision {};
    usize input_count {}, untraced {}, omitted {};
    Option<rstd::time::Instant> applied;
    rstd::time::Instant finished {};
    Option<SessionStage> error;
};
class InputTimings {
    struct Data {
        InputBatchTiming batch;
        Vec<InputSample> samples;
    };
    rstd::sync::Arc<Data> data_;
    explicit InputTimings(Data data) : data_(rstd::sync::Arc<Data>::make(rstd::move(data))) {}
    friend class UiSession;

  public:
    InputTimings(const InputTimings &other) : data_(other.data_.clone()) {}
    auto operator=(const InputTimings &other) -> InputTimings & {
        if (this != &other)
            data_ = other.data_.clone();
        return *this;
    }
    InputTimings(InputTimings &&) = default;
    auto operator=(InputTimings &&) -> InputTimings & = default;
    auto batch() const -> InputBatchTiming { return data_->batch; }
    auto samples() const -> slice<InputSample> { return data_->samples.as_slice(); }
};
class UiSession {
    Option<Box<UiWorkProbes>> work_probes_;
    UiDocument document_;
    MotionRuntime motion_ { document_ };
    FrameContentRuntime frame_content_ { document_ };
    EventRouter input_ { document_ };
    Semantics semantics_ { document_, input_ };
    UiStateBindings state_bindings_ { document_ };
    UiUpdates updates_ { document_ };
    Serial render_session_ { new_session() };
    VisualBuilder visual_ { render_session_ };
    RenderEndpoint endpoint_ { render_session_ };
    FramePlanner planner_ { None<Index>(), true };
    Option<UiUpdate> update_;
    Option<SurfaceInfo> surface_;
    rstd::rc::Rc<detail::DeliveryOwner> deliveries_;
#if !__is_target_os(unknown)
    Option<Box<detail::UiTasks>> tasks_;
    auto task_runtime(bool local) -> Result<rstd::async::Runtime *, UiError>;
    auto check_local_drive() -> Result<empty, SessionError>;
#endif
    MutationReporting mutation_reporting_ { MutationReporting::All };
    Vec<MutationResult> mutations_;
    Vec<UiId> motion_paint_;
    FrameTiming last_timing_;
    Vec<Box<rstd::dyn<rstd::FnMut<bool()>>>> idle_work_;
    Vec<Box<rstd::dyn<rstd::FnMut<bool()>>>> after_input_work_;
    Serial published_ui_ {}, frame_id_ {}, revealed_focus_ {};
    bool advancing_ {}, planning_ {};
    enum class CloseState { Open,
                            Closing,
                            Interrupted,
                            Closed };
    CloseState close_state_ { CloseState::Open };
    AdvanceTimings *active_timings_ {};
    Option<AdvanceTimings> last_timings_;
    InputTimings::Data *active_inputs_ {};
    Option<InputTimings> last_inputs_, applied_inputs_;
    Serial input_sequence_ {}, successful_input_sequence_ {};
    usize input_cursor_ {};
    auto begin_input_timings(slice<InputEvent> events) -> Option<InputTimings::Data>;
    void finish_input_timings(Option<InputTimings::Data> data, Option<SessionStage> error, bool has_events);
    class ContentInbox {
        struct Mail {
            rstd::collections::HashSet<Serial> subscribed, pending;
            Option<FrameWaker> waker;
        };
        using Shared = rstd::sync::Arc<rstd::sync::Mutex<Mail>>;
        Shared mail_ { Shared::make() };

      public:
        auto subscribe(const ContentSource &source) -> ContentSubscription;
        void forget(Serial id);
        auto take() -> Vec<Serial>;
        auto pending() const -> bool;
        void set_waker(Option<FrameWaker> waker);
        void close();
    };
    ContentInbox content_inbox_;
    struct ContentObservation {
        ContentSource source;
        usize references;
        Option<ContentSubscription> subscription;
    };
    rstd::collections::HashMap<Serial, ContentObservation> content_;
    Option<UiUpdate> content_update_;
    auto observe_content(ContentScanStats &stats) -> bool;

    template <class Snapshot>
    auto settle_focus(const Snapshot &snapshot, unsigned iteration) -> Result<bool, SessionError> {
        if (input_.focus_search_pending()) {
            if (iteration >= 12)
                return Ok(false);
            auto searched = input_.continue_focus_search();
            if (searched.is_err())
                return Err(SessionError { SessionStage::Input, {}, Some(searched.unwrap_err()) });
            if (searched.unwrap())
                return Ok(true);
        }
        if (revealed_focus_ != input_.focus_revision()) {
            // Closing a focus scope restores the previous control at the user's current scroll position.
            if (auto target = input_.focused(); target && input_.scope_restore_revision_ != input_.focus_revision()) {
                auto revealed = document_.bring_into_view(snapshot, *target, input_.focused_text_link_bounds());
                if (revealed.is_err())
                    return Err(SessionError { SessionStage::Update, Some(revealed.unwrap_err()) });
            }
            revealed_focus_ = input_.focus_revision();
            if (!document_.frame_current(snapshot.revision()))
                return Ok(true);
        }
        return Ok(input_.release_focus_search());
    }
    auto flush_mutations() -> Result<empty, SessionError>;
    auto settle_input(Size size, const FrameTiming &timing, UpdateStats &stats, const InputEvent *next)
        -> Result<empty, SessionError>;
    auto settle_hover(const InputEvent *next = nullptr) -> Result<bool, SessionError>;
    auto input_settle_pending(Size size, const FrameTiming &timing) const -> bool;
    auto settle(Size size, const FrameTiming &timing, UpdateStats &stats, bool frame = false)
        -> Result<empty, SessionError>;
    auto settle_paint(const FrameTiming &, const SurfaceInfo &, UpdateStats &) -> Result<bool, SessionError>;
    auto full_advance_pending(FrameTiming, const SurfaceInfo &) const -> bool;
    auto continuous_frame_work() const -> bool {
        return frame_content_.active() || (update_ && document_.frame_repaint_pending(update_->revision()));
    }
    auto resume_subcomposition(UiError) -> Result<bool, SessionError>;
    using LayoutTransaction = Box<rstd::dyn<rstd::FnMut<Result<empty, UiError>(bool)>>>;
    Option<LayoutTransaction> layout_transaction_;
    bool layout_transaction_open_ {};
    auto finish_layout_transactions(bool commit) -> Result<bool, SessionError>;
    auto measure_input(Size) -> Result<InputSnapshot, UiError>;
    auto measure_update(Size) -> Result<UiUpdate, UiError>;

  public:
    UiSession() : UiSession(MutationReporting::All) {}
    explicit UiSession(MutationReporting reporting, UiDeliveryLimits limits = {})
        : deliveries_(rstd::rc::make_rc<detail::DeliveryOwner>(limits)), mutation_reporting_(reporting) {}
    ~UiSession();
    UiSession(const UiSession &) = delete;
    auto operator=(const UiSession &) -> UiSession & = delete;
    auto document() -> UiDocument & { return document_; }
    auto enable_work_probes() -> UiWorkProbes & {
        if (!work_probes_)
            work_probes_ = Some(Box<UiWorkProbes>::make());
        return **work_probes_;
    }
    void enable_frame_planner_timings() { planner_.enable_timings(); }
    auto input() -> EventRouter & { return input_; }
    auto semantics() -> Semantics & { return semantics_; }
    auto motion() -> MotionRuntime & { return motion_; }
    auto frame_content() -> FrameContentRuntime & { return frame_content_; }
    auto state_bindings() -> UiStateBindings & { return state_bindings_; }
    auto updates() -> UiUpdates & { return updates_; }
    auto delivery_pending() const -> bool { return deliveries_->queue->pending(); }
#if !__is_target_os(unknown)
    auto ui_executor() -> Result<rstd::async::AnyExecutor, UiError>;
    auto local_wait() const [[clang::lifetimebound]] -> rstd::async::RuntimeTurn {
        return tasks_ ? (*tasks_)->turn : rstd::async::RuntimeTurn {};
    }
    auto poll_local() [[clang::lifetimebound]] -> Result<rstd::async::RuntimeTurn, SessionError>;
    auto local_waker() -> Option<FrameWaker>;
    auto park_local(rstd::time::Duration limit) -> Result<empty, SessionError>;
    template <rstd::async::AwaitableInput A>
    auto spawn_local(A task) -> Result<rstd::async::JoinHandle<rstd::async::await_output_t<A>>, UiError> {
        auto runtime = task_runtime(true);
        if (!runtime)
            return Err(runtime.unwrap_err());
        return Ok((*runtime)->spawn_local(rstd::move(task)));
    }
    template <class F>
    auto spawn_local_with(F &&start) -> Result<rstd::async::JoinHandle<rstd::async::await_output_t<rstd::mtp::invoke_result_t<F &>>>, UiError> {
        auto runtime = task_runtime(true);
        if (!runtime)
            return Err(runtime.unwrap_err());
        return Ok((*runtime)->spawn_local_with(rstd::forward<F>(start)));
    }
    template <rstd::async::AwaitableInput A>
    auto spawn(A task) -> Result<rstd::async::JoinHandle<rstd::async::await_output_t<A>>, UiError> {
        auto runtime = task_runtime(false);
        if (!runtime)
            return Err(runtime.unwrap_err());
        return Ok((*runtime)->spawn(rstd::move(task)));
    }
    template <class F>
    auto spawn_with(F &&start) -> Result<rstd::async::JoinHandle<rstd::async::await_output_t<rstd::mtp::invoke_result_t<F &>>>, UiError> {
        auto runtime = task_runtime(false);
        if (!runtime)
            return Err(runtime.unwrap_err());
        return Ok((*runtime)->spawn_with(rstd::forward<F>(start)));
    }
#endif
    template <class T, class F>
    auto receiver(F callback, UiDelivery mode = UiDelivery::Fifo) -> Result<UiReceiver<T>, UiError> {
        if (!deliveries_->local())
            return Err(UiError::Routing);
        if (close_state_ != CloseState::Open)
            return Err(UiError::Cancelled);
        auto handler = rstd::rc::make_rc_as_in<detail::DeliveryHandler, detail::TypedDeliveryHandler<T, F>>(
            ::alloc::Global {},
            rstd::move(callback));
        auto address = deliveries_.get()->add(mode, rstd::move(handler));
        if (address.is_err())
            return Err(address.unwrap_err());
        return Ok(UiReceiver<T>(deliveries_, address.unwrap()));
    }
    template <class T, class F>
    auto receiver(UiId target, BindingGuard guard, F callback, UiDelivery mode = UiDelivery::Fifo)
        -> Result<UiReceiver<T>, UiError> {
        if (!deliveries_->local())
            return Err(UiError::Routing);
        if (close_state_ != CloseState::Open)
            return Err(UiError::Cancelled);
        auto mount = document_.mount_state(target);
        if (mount.is_err())
            return Err(mount.unwrap_err());
        if (!mount->mounted || !guard.alive())
            return Err(UiError::Cancelled);
        auto apply = [this, target, generation = mount->generation, guard, callback = rstd::move(callback)](T value) mutable
            -> Result<empty, UiError> {
            auto current = document_.mount_state(target);
            if (!guard.alive() || current.is_err() || !current->mounted || current->generation != generation)
                return Ok(empty {});
            return detail::apply_message(callback, document_, UiId(target), rstd::move(value));
        };
        return receiver<T>(rstd::move(apply), mode);
    }
    auto accepting_layout_transaction() const -> bool { return layout_transaction_open_ && document_.layout_measuring_root_; }
    auto layout_transaction_pending() const -> bool { return layout_transaction_.is_some(); }
    template <class F>
    auto stage_layout_transaction(F finish) -> Result<empty, UiError> {
        if (!accepting_layout_transaction() || layout_transaction_)
            return Err(UiError::Routing);
        layout_transaction_ = Some(LayoutTransaction::make(rstd::move(finish)));
        return Ok(empty {});
    }
    template <class F>
    auto defer_idle(F callback) -> Result<empty, UiError> {
        if (close_state_ != CloseState::Open)
            return Err(UiError::Cancelled);
        if (idle_work_.len() >= usize(4096))
            return Err(UiError::Limit);
        idle_work_.push(Box<rstd::dyn<rstd::FnMut<bool()>>>::make(rstd::move(callback)));
        document_.bindings().wake();
        return Ok(empty {});
    }
    // Runs outside input routing after the batch has settled. Return true to settle changes before publishing.
    template <class F>
    auto defer_after_input(F callback) -> Result<empty, UiError> {
        if (close_state_ != CloseState::Open)
            return Err(UiError::Cancelled);
        if (after_input_work_.len() >= usize(4096))
            return Err(UiError::Limit);
        after_input_work_.push(Box<rstd::dyn<rstd::FnMut<bool()>>>::make(rstd::move(callback)));
        if (!advancing_)
            document_.bindings().wake();
        return Ok(empty {});
    }
    auto next_tick() const -> Option<Serial> { return motion_.next_tick(); }
    auto frame_requested() const -> bool { return motion_.frame_requested(); }
    auto continuous_advance() const -> bool {
        return document_.animations_active() || motion_.continuous() || continuous_frame_work();
    }
    auto advance_schedule() const -> AdvanceSchedule;
    auto needs_advance(FrameTiming timing, const SurfaceInfo &surface, bool frame = true) const -> bool;
    // A host callback may schedule state changes after a successful advance.
    auto observation_input(const SurfaceInfo &surface) const -> Option<InputSnapshot>;
    auto render_scene() const -> const RenderScene & { return endpoint_.scene(); }
    auto set_frame_waker(Option<FrameWaker> waker) -> Result<empty, SessionError>;
    auto content_pending() const -> bool;
    auto visual_update() const -> const UiUpdate * { return update_.is_some() ? &*update_ : nullptr; }
    auto render_id(UiId id) const -> Option<RenderId> { return visual_.render_id(id); }
    auto poll_mutations() -> Vec<MutationResult> { return rstd::exchange(mutations_, Vec<MutationResult> {}); }
    auto last_advance_timings() const -> Option<AdvanceTimings> { return last_timings_; }
    auto last_input_timings() const -> Option<InputTimings> {
        return last_inputs_.is_some() ? Some(InputTimings(*last_inputs_)) : None<InputTimings>();
    }
    auto last_successful_input_timings() const -> Option<InputTimings> {
        return applied_inputs_.is_some() ? Some(InputTimings(*applied_inputs_)) : None<InputTimings>();
    }
    auto advance(slice<InputEvent> events, FrameTiming timing, SurfaceInfo surface, DiagnosticsOptions options = {},
                 AdvanceScheduling scheduling = {})
        -> Result<AdvanceResult, SessionError>;

  private:
    auto advance_impl(slice<InputEvent> events, FrameTiming timing, SurfaceInfo surface, AdvanceScheduling scheduling)
        -> Result<AdvanceResult, SessionError>;

    auto publish_update() -> Result<empty, SessionError>;
    auto plan_frame_impl(FrameClipPolicy, mut_ref<FrameDraw[]>) -> Result<FramePlan, FrameError>;
    auto plan_ui_frame_impl(FrameClipPolicy, mut_ref<FrameDraw[]>) -> Result<UiFrame, FrameError>;

  public:
    auto plan_frame(FrameClipPolicy clip_policy = {}, Vec<FrameDraw> overlay = {}) -> Result<FramePlan, FrameError>;
    auto plan_ui_frame(FrameClipPolicy clip_policy = {}, Vec<FrameDraw> overlay = {}) -> Result<UiFrame, FrameError>;
    auto plan_ui_frame_with_overlay(FrameClipPolicy clip_policy, MemoryVector<FrameDraw> overlay)
        -> Result<UiFrame, FrameError>;
    // The host acknowledges a completed plan; GPU completion does not prove display presentation.
    auto complete_frame(UiFrame frame) -> Result<bool, FrameError>;
    auto close() -> Result<empty, SessionError>;
};
} // namespace vui
