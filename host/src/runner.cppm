export module vui.host:runner;
import :desktop;
import :frames;
import :session;
using namespace rstd::prelude;

export namespace vui::host {
struct HostEvents {
    Vec<InputEvent> input;
    SurfaceInfo surface;
    VkExtent2D extent {};
    bool redraw {}, close_requested {};
    Serial dropped_input {};
    Option<gpu::Error> error;
    Option<bool> minimized, suspended;
    // None uses renderer readiness, zero waits for a platform frame, and other values are one-time credits.
    Option<Serial> frame_opportunity;
    // Renderer progress alone does not require a UI update.
    bool renderer_wake {};
    Vec<DesktopEvent> desktop;
    bool application_wake {};
};
struct HostDriver {
    template <class Self, class Delegate = void>
    struct Api {
        using Trait = HostDriver;
        auto wait(Index timeout) -> HostEvents { return rstd::trait_call<0>(this, timeout); }
        auto timing() -> FrameTiming { return rstd::trait_call<1>(this); }
    };
    template <class T>
    using Funcs = rstd::TraitFuncs<&T::wait, &T::timing>;
};
struct RunHooks {
    template <class Self, class Delegate = void>
    struct Api {
        using Trait = RunHooks;
        auto before_advance(const HostEvents &events) -> Result<empty, UiError> {
            return rstd::trait_call<0>(this, events);
        }
        auto after_advance(const AdvanceResult &result) -> Result<empty, UiError> {
            return rstd::trait_call<1>(this, result);
        }
        auto on_frame_event(const FrameEvent &event) -> Result<empty, UiError> {
            return rstd::trait_call<2>(this, event);
        }
        auto on_close_requested() -> bool { return rstd::trait_call<3>(this); }
    };
    template <class T>
    using Funcs = rstd::TraitFuncs<&T::before_advance, &T::after_advance, &T::on_frame_event, &T::on_close_requested>;
};
template <class B, class A, class F, class C>
struct CallbackHooks {
    B before;
    A after;
    F frame;
    C close;
    auto before_advance(const HostEvents &events) -> Result<empty, UiError> { return before(events); }
    auto after_advance(const AdvanceResult &result) -> Result<empty, UiError> { return after(result); }
    auto on_frame_event(const FrameEvent &event) -> Result<empty, UiError> { return frame(event); }
    auto on_close_requested() -> bool { return close(); }
};
template <class B, class A, class F, class C>
auto callback_hooks(B b, A a, F f, C c) {
    return CallbackHooks<B, A, F, C> { rstd::move(b), rstd::move(a), rstd::move(f), rstd::move(c) };
}
enum class RunStage { State,
                      Session,
                      Frame,
                      Callback,
                      Shutdown,
                      Host };
struct RunError {
    struct FrameFailure {
        Serial request, submission;
        Option<FrameIdentity> frame;
        Option<rstd::time::Instant> requested, observed;
        explicit FrameFailure(const FrameEvent &event)
            : request(event.request), submission(event.submission), frame(event.frame),
              requested(event.requested), observed(event.observed) {}
    };
    RunStage stage;
    Option<SessionError> session;
    Option<gpu::Error> gpu;
    Option<UiError> callback;
    Option<FrameError> frame;
    Option<FrameRequestError> request;
    Option<FrameFailure> failed_frame;
};
struct RunStats {
    Serial gpu_completed {}, dropped_input {};
    Serial pumps {}, application_wakes {}, advances {}, frame_requests {};
    Serial visual_advances {}, paint_only_advances {};
};
namespace detail {
struct AdvanceOnWake {
    auto operator()(const HostEvents &) const -> Result<bool, UiError> { return Ok(true); }
};
struct IgnoreRunError {
    void operator()(const RunError &) const {}
};
struct RunObserver {
    using After = Box<dyn<rstd::FnMut<void(const SurfaceInfo &, const AdvanceResult &)>>>;
    using Frame = Box<dyn<rstd::FnMut<void(const FrameEvent &)>>>;
    using End = Box<dyn<rstd::FnMut<void(const RunError *)>>>;
    After after;
    Frame frame;
    End end;
};
struct Observation;
}
// Keep on the UI thread. Dropping the lease disconnects all three callbacks.
class ObservationLease {
    rstd::rc::Rc<detail::RunObserver> callbacks_;
    friend struct detail::Observation;
    explicit ObservationLease(rstd::rc::Rc<detail::RunObserver> callbacks)
        : callbacks_(rstd::move(callbacks)) {}

  public:
    ObservationLease(const ObservationLease &) = delete;
    ObservationLease(ObservationLease &&) = default;
    auto operator=(ObservationLease &&) -> ObservationLease & = default;
};
namespace detail {
struct Observation {
    rstd::rc::Weak<RunObserver> observer;

    auto start(RunObserver callbacks) -> Option<ObservationLease> {
        if (!observer.expired())
            return None();
        auto owner = rstd::rc::make_rc<RunObserver>(rstd::move(callbacks));
        observer = owner.downgrade();
        return Some(ObservationLease(rstd::move(owner)));
    }
    void end(const RunError *error) {
        auto active = observer.upgrade();
        observer = {};
        if (active)
            (*active->get()->end)(error);
    }
};
}
template <class Frames>
class SessionRunner {
    UiSession &session_;
    Frames &frames_;
    DiagnosticsOptions diagnostics_;
    bool request_close_ {}, request_redraw_ {}, running_ {}, finished_ {};
    bool dirty_ { true }, closing_ {}, animating_ {}, driving_ {};
    Option<SurfaceInfo> advanced_surface_;
    Option<bool> minimized_, suspended_;
    RunStats stats_;
    detail::Observation observation_;
    friend class Application;
    friend class WindowGroup;
    friend class AndroidApplication;
    void end_observation(const RunError *error) { observation_.end(error); }
    auto fail(RunError error) -> Result<RunStats, RunError> { return Err(rstd::move(error)); }

  public:
    SessionRunner(UiSession &session, Frames &frames, DiagnosticsOptions diagnostics = {}, detail::Observation observation = {})
        : session_(session), frames_(frames), diagnostics_(diagnostics), observation_(rstd::move(observation)) {}
    SessionRunner(const SessionRunner &) = delete;
    auto observe(detail::RunObserver callbacks) -> Option<ObservationLease> {
        if (running_ || driving_ || closing_ || finished_)
            return None();
        return observation_.start(rstd::move(callbacks));
    }
    void request_close() { request_close_ = true; }
    void request_redraw() { request_redraw_ = true; }
    void set_diagnostics(DiagnosticsOptions options) { diagnostics_ = options; }
    void set_frame_interval(Serial nanoseconds) { frames_.set_frame_interval(nanoseconds); }
    auto set_present_mode(gpu::PresentMode mode) -> Result<empty, gpu::Error> {
        auto previous = frames_.requested_present_mode();
        auto configured = frames_.set_present_mode(mode);
        if (configured.is_ok() && previous != mode)
            request_redraw();
        return configured;
    }
    auto stats() const -> RunStats { return stats_; }
    auto animating() const -> bool { return animating_; }
    auto frame_requested() const -> bool { return session_.frame_requested(); }
    auto next_wait(FrameTiming timing, bool waiting_on_runtime = false) -> Index {
        auto tasks = session_.local_wait();
        if (!closing_ && tasks.immediate)
            return 0;
        if ((dirty_ || request_close_ || request_redraw_ || session_.delivery_pending()) && !closing_)
            return 0;
        const auto schedule = session_.advance_schedule();
        auto deadline = schedule.next_tick;
        auto wait = frames_.wait_milliseconds(bool(schedule.continuous), timing, deadline);
        // The wait probe may release application-owned frame resources.
        if constexpr (requires { frames_.visual_opportunity(timing); }) {
            if (!closing_ && frame_requested() && frames_.visual_opportunity(timing))
                return 0;
        }
        if constexpr (requires { frames_.visual_wait(timing); }) {
            if (!closing_ && frame_requested())
                wait = rstd::min(wait, frames_.visual_wait(timing));
        }
        if (deadline)
            wait = rstd::min(wait, Index(*deadline <= timing.now_ns ? 0 : (rstd::min(*deadline - timing.now_ns, Serial(1'000'000'000)) + 999'999) / 1'000'000));
        if (!closing_ && tasks.active && !waiting_on_runtime)
            wait = rstd::min(wait, Index(8));
        return wait;
    }
    template <class Hooks, class Wake = detail::AdvanceOnWake>
        requires rstd::Impled<Hooks, RunHooks>
    auto pump(const HostEvents &events, FrameTiming timing, Hooks &hooks, Wake &&wake = {}) -> Result<bool, RunError> {
        return pump_with_clock(events, [timing] {
            return timing;
        },
                               hooks,
                               wake);
    }
    template <class Clock, class Hooks, class Wake = detail::AdvanceOnWake>
        requires rstd::Impled<Hooks, RunHooks>
    auto pump_with_clock(const HostEvents &events, Clock clock, Hooks &hooks, Wake &&wake = {}) -> Result<bool, RunError> {
        return pump_turn(events, clock, hooks, wake, true);
    }

  private:
    template <class Clock, class Hooks, class Wake>
    auto pump_turn(const HostEvents &events, Clock &clock, Hooks &hooks, Wake &&wake, bool wake_on_idle) -> Result<bool, RunError> {
        if (running_ || finished_)
            return Err(RunError { RunStage::State });
        running_ = true;
        struct Guard {
            bool &running;
            ~Guard() { running = false; }
        } guard { running_ };
        decltype(auto) callbacks = rstd::as<RunHooks>(hooks);
        auto dispatch_frames = [&]() -> Result<empty, RunError> {
            for (const auto &event : frames_.poll_events()) {
                if (event.type == FrameEventType::Failed)
                    return Err(RunError { RunStage::Frame, {}, event.error.clone(), {}, event.plan_error, {}, Some(RunError::FrameFailure(event)) });
                if (event.type == FrameEventType::PresentRejected)
                    dirty_ = true;
                if (event.type == FrameEventType::Skipped && event.plan_error == Some(FrameError::InvalidSurface))
                    dirty_ = true;
                if (event.type == FrameEventType::GpuComplete) {
                    ++stats_.gpu_completed;
                    auto view = event.completed_view();
                    if (view && !closing_) {
                        auto accepted = session_.complete_frame(rstd::move(*view));
                        if (accepted.is_err())
                            return Err(RunError { RunStage::Frame, {}, {}, {}, Some(accepted.unwrap_err()) });
                    }
                }
                auto observed = callbacks.on_frame_event(event);
                if (observed.is_err())
                    return Err(RunError { RunStage::Callback, {}, {}, Some(observed.unwrap_err()) });
                if (auto observer = observation_.observer.upgrade())
                    (*observer->get()->frame)(event);
            }
            return Ok(empty {});
        };
        if (events.error.is_some())
            return Err(RunError { RunStage::Host, {}, events.error.clone() });
        ++stats_.pumps;
        const bool redraw = rstd::exchange(request_redraw_, false) || events.redraw;
        dirty_ |= redraw;
        stats_.dropped_input += rstd::min(events.dropped_input, ~Serial {} - stats_.dropped_input);
        const bool close_requested = events.close_requested || request_close_;
        if (close_requested && !closing_) {
            request_close_ = false;
            if (callbacks.on_close_requested()) {
                closing_ = true;
                end_observation(nullptr);
                auto closed = session_.close();
                if (closed.is_err())
                    return Err(RunError { RunStage::Session, Some(closed.unwrap_err()) });
                frames_.close();
            }
        }
        if (!closing_) {
            auto tasks = session_.poll_local();
            if (!tasks)
                return Err(RunError { RunStage::Session, Some(tasks.unwrap_err()) });
            const bool suspended = (events.suspended && *events.suspended) || (events.minimized && *events.minimized);
            frames_.set_suspended(suspended);
            frames_.set_surface(events.extent, events.surface.generation);
            auto timing = clock();
            if constexpr (requires { frames_.set_frame_opportunity(events.frame_opportunity, timing); })
                frames_.set_frame_opportunity(events.frame_opportunity, timing);
            auto opportunity = [&](FrameTiming current) -> Option<FrameTiming> {
                if (suspended || !frame_requested())
                    return None();
                if constexpr (requires { frames_.visual_opportunity(current); })
                    return frames_.visual_opportunity(current);
                return events.frame_opportunity.is_none() ? Some(current) : None<FrameTiming>();
            };
            bool advance = !advanced_surface_ || *advanced_surface_ != events.surface || redraw ||
                           !events.input.is_empty() || !events.desktop.is_empty() || events.dropped_input || close_requested ||
                           minimized_ != events.minimized || suspended_ != events.suspended;
            if (advance || events.application_wake || (wake_on_idle && !events.renderer_wake) || tasks->ran) {
                ++stats_.application_wakes;
                auto notified = wake(events);
                if (notified.is_err())
                    return Err(RunError { RunStage::Callback, {}, {}, Some(notified.unwrap_err()) });
                advance |= notified.unwrap();
                if (rstd::exchange(request_redraw_, false)) {
                    dirty_ = true;
                    advance = true;
                }
            }
            timing = clock();
            auto visual = opportunity(timing);
            if (advance || session_.needs_advance(visual.unwrap_or(timing), events.surface, bool(visual))) {
                auto before = callbacks.before_advance(events);
                if (before.is_err())
                    return Err(RunError { RunStage::Callback, {}, {}, Some(before.unwrap_err()) });
                timing = clock();
                visual = opportunity(timing);
                const auto sample = visual.unwrap_or(timing);
                if (advance || session_.needs_advance(sample, events.surface, bool(visual))) {
                    auto advanced = session_.advance(events.input.as_slice(), sample, events.surface, diagnostics_, { bool(visual), !advance });
                    if (advanced.is_err())
                        return Err(RunError { RunStage::Session, Some(advanced.unwrap_err()) });
                    auto result = advanced.unwrap();
                    if constexpr (requires { frames_.sampled_visual_opportunity(); })
                        if (visual && (result.frame_needed || frame_requested()))
                            frames_.sampled_visual_opportunity();
                    ++stats_.advances;
                    stats_.visual_advances += bool(visual);
                    stats_.paint_only_advances += result.paint_only;
                    advanced_surface_ = Some(SurfaceInfo(events.surface));
                    minimized_ = events.minimized;
                    suspended_ = events.suspended;
                    animating_ = result.animations_active;
                    auto after = callbacks.after_advance(result);
                    if (after.is_err())
                        return Err(RunError { RunStage::Callback, {}, {}, Some(after.unwrap_err()) });
                    if (auto mutation = detail::poll_failed_mutation(session_))
                        return Err(RunError { RunStage::Callback, {}, {}, mutation->error });
                    if (auto observer = observation_.observer.upgrade())
                        (*observer->get()->after)(events.surface, result);
                    dirty_ |= result.frame_needed;
                    // A Wayland callback is armed by a commit, even if the sample did not change paint.
                    dirty_ |= visual.is_some() && frame_requested() && events.frame_opportunity.is_some();
                }
            }
            if (dirty_) {
                auto requested = frames_.request();
                if (requested.is_ok()) {
                    dirty_ = false;
                    ++stats_.frame_requests;
                } else if (requested.unwrap_err() != FrameRequestError::Busy) {
                    auto dispatched = dispatch_frames();
                    if (dispatched.is_err())
                        return Err(dispatched.unwrap_err());
                    auto status = frames_.status();
                    return Err(
                        RunError { RunStage::Frame, {}, rstd::move(status.fault), {}, {}, Some(requested.unwrap_err()) });
                }
            }
        }
        auto pumped = frames_.pump_with_clock(clock);
        if (pumped.is_err())
            return Err(RunError { RunStage::Frame, {}, Some(pumped.unwrap_err()) });
        auto stopped = frames_.status().closed;
        auto dispatched = dispatch_frames();
        if (dispatched.is_err())
            return Err(dispatched.unwrap_err());
        finished_ = stopped;
        return Ok(!stopped);
    }

    template <class Driver, class BeforeErrorClose>
    void abort(Driver &driver, RunError &error, BeforeErrorClose &&before_error_close) {
        decltype(auto) platform = rstd::as<HostDriver>(driver);
        // A faulted worker can fail the pump before the frame queue is dispatched.
        if (error.stage == RunStage::Frame && !error.failed_frame)
            for (const auto &event : frames_.poll_events())
                if (event.type == FrameEventType::Failed) {
                    error.failed_frame = Some(RunError::FrameFailure(event));
                    break;
                }
        before_error_close(static_cast<const RunError &>(error));
        end_observation(&error);
        (void)session_.close();
        frames_.close();
        while (!frames_.status().closed) {
            (void)frames_.pump_with_clock([&] {
                return platform.timing();
            });
            (void)frames_.poll_events();
            (void)platform.wait(1);
        }
        finished_ = true;
    }

  public:
    template <class Driver, class Hooks, class Wake = detail::AdvanceOnWake, class BeforeErrorClose = detail::IgnoreRunError>
        requires rstd::Impled<Driver, HostDriver> && rstd::Impled<Hooks, RunHooks>
    auto run(Driver &driver, Hooks &hooks, Wake &&wake = {}, BeforeErrorClose &&before_error_close = {})
        -> Result<RunStats, RunError> {
        if (running_ || finished_ || driving_)
            return Err(RunError { RunStage::State });
        driving_ = true;
        struct Guard {
            bool &driving;
            ~Guard() { driving = false; }
        } guard { driving_ };
        decltype(auto) platform = rstd::as<HostDriver>(driver);
        for (;;) {
            auto events = [&] {
                if constexpr (requires { driver.wait_with_runtime(Index {}, session_); })
                    return driver.wait_with_runtime(next_wait(platform.timing(), true), session_);
                else if constexpr (requires { driver.wait_with_runtime(Index {}, session_.local_wait()); })
                    return driver.wait_with_runtime(next_wait(platform.timing(), bool(session_.local_wait().wait_fd)), session_.local_wait());
                else
                    return platform.wait(next_wait(platform.timing()));
            }();
            auto result = pump_with_clock(events, [&] {
                return platform.timing();
            },
                                          hooks,
                                          wake);
            if (result.is_err()) {
                auto error = result.unwrap_err();
                abort(driver, error, before_error_close);
                return fail(rstd::move(error));
            }
            if (!result.unwrap()) {
                end_observation(nullptr);
                return Ok(stats_);
            }
        }
    }
};
class Runner {
    FrameLoop frames_;
    SessionRunner<FrameLoop> runner_;

  public:
    Runner(UiSession &session, gpu::Renderer &renderer, bool windowed = true)
        : frames_(session, renderer, windowed), runner_(session, frames_) {}
    void request_close() { runner_.request_close(); }
    void request_redraw() { runner_.request_redraw(); }
    void set_frame_interval(Serial value) { runner_.set_frame_interval(value); }
    auto set_present_mode(gpu::PresentMode mode) -> Result<empty, gpu::Error> { return runner_.set_present_mode(mode); }
    auto stats() const -> RunStats { return runner_.stats(); }
    template <class Driver, class Hooks, class Wake = detail::AdvanceOnWake, class BeforeErrorClose = detail::IgnoreRunError>
    auto run(Driver &driver, Hooks &hooks, Wake &&wake = {}, BeforeErrorClose &&before_error_close = {})
        -> Result<RunStats, RunError> {
        return runner_.run(driver, hooks, wake, before_error_close);
    }
};
} // namespace vui::host
