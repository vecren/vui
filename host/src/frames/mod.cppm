export module vui.host:frames;
import vui;
import vui.render;
using namespace rstd::prelude;

export namespace vui::host {
// Apply VUI_DAMAGE=1 (measure) or VUI_DAMAGE=present (measure and hint). Other values leave options unchanged.
void configure_damage_from_env(gpu::DrawOptions &draw);

using RenderThreadInit = Box<dyn<rstd::FnMut<void()>>>;

enum class FrameEventType {
    Submitted,
    PresentQueued,
    PresentRejected,
    GpuComplete,
    Skipped,
    Failed,
    Cancelled,
    CaptureReady,
    CaptureCancelled,
    PresentationComplete
};
enum class PresentationFeedback { Unsupported,
                                  Presented,
                                  Unavailable };
enum class FrameRequestError { Busy,
                               Closing,
                               Faulted,
                               Limit };
struct CaptureSelection {
    Serial surface_generation;
    Serial min_ui_revision;
};
struct RenderSnapshot {
    unsigned validation_errors {};
    Option<gpu::DrawStats> draws;
    Option<gpu::FrameTimings> timings;
    gpu::TextCacheStats text;
    gpu::ImageCacheStats images;
    Option<gpu::PresentMode> present_mode;
    VkExtent2D extent {};
    gpu::SurfaceResizeStats surface_resize;
    gpu::FrameResourceStats frame_resources;
    Option<vrento::vulkan::GpuMemoryUsage> gpu_memory;
};
struct FrameEvent {
    Serial request {};
    FrameEventType type {};
    Option<FrameIdentity> frame;
    Serial submission {};
    Option<gpu::PresentStatus> present;
    Option<gpu::Error> error;
    Option<FrameError> plan_error;
    PresentationFeedback presentation { PresentationFeedback::Unsupported };
    Option<InputTimings> inputs;
    // Producer time. The platform's display time, when known, is reported separately.
    Option<rstd::time::Instant> observed { Some(rstd::time::Instant::now()) };
    Serial earlier_unselected_input_batches {};
    Serial capture {};
    Option<gpu::Pixels> pixels;
    Option<UiFrame> view;
    Option<Serial> presented_ns;
    Option<Serial> platform_frame_id;
    Option<gpu::PresentDamage> damage;
    // Attempts observed in this completed frame, not in a dropped, rejected or obsolete frame.
    MemoryVector<ImageResidentResult> resident_images;
    Option<rstd::time::Instant> requested;
    bool feedback_pending {};
    Option<Serial> expected_present_ns, deadline_ns;
    auto completed_view() const -> Option<UiFrame> {
        if (type != FrameEventType::GpuComplete || !view || present == Some(gpu::PresentStatus::OutOfDate) ||
            present == Some(gpu::PresentStatus::Rejected))
            return None();
        return Some(UiFrame(*view));
    }
};
struct FrameLoopStatus {
    Option<Serial> active, pending;
    bool submitted {}, rebuilding {}, suspended {}, closing {}, closed {}, backpressure {};
    Option<gpu::Error> fault;
    auto clone() const -> FrameLoopStatus {
        return { active, pending, submitted, rebuilding, suspended, closing, closed, backpressure, fault.clone() };
    }
};
struct FramePacket {
    FramePlan plan;
    Option<InputTimings> inputs;
    bool frozen {};
    Option<UiFrame> view;
    FrameTiming timing;
};
} // namespace vui::host

namespace vui::host::detail {
inline auto plan_frame_packet(UiSession &session, bool culling = true, MemoryVector<FrameDraw> overlay = {})
    -> Result<FramePacket, FrameError> {
    auto frame = session.plan_ui_frame_with_overlay(culling ? gpu::frame_clip_culling : nullptr, rstd::move(overlay));
    if (frame.is_err())
        return Err(frame.unwrap_err());
    return Ok(FramePacket { frame->plan(), session.last_successful_input_timings(), false, Some(rstd::move(*frame)) });
}

struct FrameRequest {
    Serial id {};
    rstd::time::Instant at {};

    auto event(FrameEventType type, Option<FrameIdentity> frame = {}, Serial submission = {}) const -> FrameEvent {
        FrameEvent result { id, type, frame, submission };
        result.requested = Some(rstd::time::Instant(at));
        return result;
    }
};

inline void finish_pending_request(Option<FrameRequest> &pending, MemoryVector<FrameEvent> &events, FrameEventType outcome) {
    if (pending.is_none())
        return;
    events.push(pending->event(outcome));
    pending = None();
}

inline auto is_terminal_frame_event(FrameEventType type) -> bool {
    return type == FrameEventType::GpuComplete || type == FrameEventType::Skipped ||
           type == FrameEventType::Cancelled || type == FrameEventType::Failed;
}
class FrameLimitWarnings {
    struct Warning {
        gpu::Stage stage;
        String name;
        Serial reported_ns, repeated {};
    };
    MemoryVector<Warning> warnings_ { memory_allocator(MemoryKind::Host) };

  public:
    ~FrameLimitWarnings();
    void record(const gpu::Error &error, Serial now);
};
} // namespace vui::host::detail

export namespace vui::host {
template <class Backend = gpu::Renderer>
class FrameExecutor {
    struct Active {
        detail::FrameRequest request;
        FrameIdentity frame;
        Serial submission {};
        Option<InputTimings> inputs;
        Serial earlier_unselected_input_batches {};
        Option<UiFrame> view;
        Option<gpu::PresentStatus> present;
        FrameTiming timing;
    };
    struct PendingPresentation {
        FrameIdentity frame;
        detail::FrameRequest request;
        Serial submission, queued_ns;
        FrameTiming timing;
        bool passive {};
    };
    Backend &renderer_;
    bool windowed_;
    gpu::DrawOptions options_;
    Option<Active> active_;
    Option<detail::FrameRequest> pending_;
    MemoryVector<FrameEvent> events_ { memory_allocator(MemoryKind::Host) };
    MemoryVector<PendingPresentation> presentations_ { memory_allocator(MemoryKind::Host) };
    Serial frame_period_ns_ { 16'666'667 };
    Serial frame_interval_ns_ {};
    Option<Serial> last_submission_ns_;
    gpu::PresentMode presentation_ { gpu::PresentMode::Fifo };
    gpu::PresentMode configured_presentation_ { gpu::PresentMode::Fifo };
    Serial next_request_ {}, generation_ {}, submitted_input_sequence_ {};
    VkExtent2D extent_ {}, configured_extent_ {};
    bool surface_invalid_ {}, surface_check_ {}, closing_ {}, closed_ {}, waiting_ {}, externally_suspended_ {};
    bool paced_ {}, feedback_delayed_ {};
    Option<gpu::Error> fault_;
    detail::FrameLimitWarnings limit_warnings_;

    static auto waiting(const gpu::Error &error) -> bool {
        return (error.stage == gpu::Stage::Acquire || error.stage == gpu::Stage::Timeout ||
                error.stage == gpu::Stage::Pending) &&
               (error.result == VK_TIMEOUT || error.result == VK_NOT_READY);
    }
    auto backpressure() const -> bool { return events_.len() >= usize(56); }
    auto suspended() const -> bool { return windowed_ && (externally_suspended_ || !extent_.width || !extent_.height); }
    auto configure_needed() const -> bool {
        return windowed_ && (surface_invalid_ || surface_check_ || extent_.width != configured_extent_.width ||
                             extent_.height != configured_extent_.height || presentation_ != configured_presentation_);
    }
    auto obsolete(FrameIdentity frame) const -> bool {
        return windowed_ && generation_ && frame.surface_generation != generation_;
    }
    auto presentation_limited() const -> bool {
        if (!paced_ || feedback_delayed_ || presentation_ != gpu::PresentMode::Fifo || presentations_.len() < usize(2))
            return false;
        unsigned active {};
        for (const auto &pending : presentations_)
            if (!pending.passive && ++active == 2)
                return true;
        return false;
    }
    void observe_presentation(const PendingPresentation &pending, bool presented, Option<Serial> presented_ns) {
        auto event = pending.request.event(FrameEventType::PresentationComplete, Some(FrameIdentity(pending.frame)), pending.submission);
        event.presentation = presented ? PresentationFeedback::Presented : PresentationFeedback::Unavailable;
        event.presented_ns = presented_ns;
        event.platform_frame_id = pending.timing.platform_frame_id;
        event.expected_present_ns = pending.timing.expected_present_ns;
        event.deadline_ns = pending.timing.deadline_ns;
        events_.push(rstd::move(event));
    }
    void cancel_presentations() {
        for (const auto &pending : presentations_)
            observe_presentation(pending, false, {});
        presentations_.clear();
        feedback_delayed_ = false;
    }
    void collect_presentations(Serial now) {
        if constexpr (requires { renderer_.poll_presentations(); }) {
            for (const auto &sample : renderer_.poll_presentations()) {
                presentations_.retain([&](const PendingPresentation &pending) {
                    if (pending.frame != sample.frame)
                        return true;
                    observe_presentation(pending, sample.presented, sample.presented_ns);
                    if (!pending.passive)
                        feedback_delayed_ = !sample.presented;
                    return false;
                });
            }
            // A compositor can withhold feedback while a surface is hidden.
            constexpr Serial feedback_timeout_ns = 100'000'000;
            presentations_.retain([&](const PendingPresentation &pending) {
                if (now < pending.queued_ns || now - pending.queued_ns < feedback_timeout_ns)
                    return true;
                observe_presentation(pending, false, {});
                if (!pending.passive)
                    feedback_delayed_ = true;
                return false;
            });
        }
    }
    auto configure_surface() -> Result<empty, gpu::Error> {
        auto configured = [&]() {
            if constexpr (requires { renderer_.configure_surface(extent_, presentation_, Serial {}); }) {
                if (!surface_invalid_)
                    return renderer_.configure_surface(extent_, presentation_, 0);
            }
            return renderer_.resize(extent_, presentation_, 0);
        }();
        if (configured.is_ok()) {
            if (surface_invalid_ || configured_extent_.width != extent_.width ||
                configured_extent_.height != extent_.height || configured_presentation_ != presentation_)
                cancel_presentations();
            configured_extent_ = extent_;
            configured_presentation_ = presentation_;
            surface_invalid_ = surface_check_ = false;
        }
        return configured;
    }
    auto interval_remaining(Serial now) const -> Serial {
        if (!frame_interval_ns_ || last_submission_ns_.is_none())
            return 0;
        auto elapsed = now >= *last_submission_ns_ ? now - *last_submission_ns_ : 0;
        return elapsed < frame_interval_ns_ ? frame_interval_ns_ - elapsed : 0;
    }
    void notify(FrameEventType type, Option<gpu::Error> error = None(), Option<gpu::PresentStatus> present = None(),
                Option<gpu::PresentDamage> damage = None(), bool feedback_pending = false) {
        auto event = active_->request.event(type, Some(active_->frame), active_->submission);
        event.error = rstd::move(error);
        event.present = present;
        event.feedback_pending = feedback_pending;
        event.damage = rstd::move(damage);
        event.platform_frame_id = active_->timing.platform_frame_id;
        event.expected_present_ns = active_->timing.expected_present_ns;
        event.deadline_ns = active_->timing.deadline_ns;
        if (active_->view)
            event.view = Some(UiFrame(*active_->view));
        if (type == FrameEventType::GpuComplete) {
            event.present = active_->present;
            if constexpr (requires { renderer_.take_resident_image_results(); }) {
                auto results = renderer_.take_resident_image_results();
                if (!results.is_empty() && !obsolete(active_->frame) &&
                    event.present != Some(gpu::PresentStatus::OutOfDate) &&
                    event.present != Some(gpu::PresentStatus::Rejected)) {
                    if constexpr (requires { event.resident_images = rstd::move(results); }) {
                        event.resident_images = rstd::move(results);
                    } else {
                        event.resident_images = MemoryVector<ImageResidentResult>::with_capacity_in(
                            results.len(),
                            memory_allocator(MemoryKind::Host));
                        for (auto &result : results)
                            event.resident_images.push(rstd::move(result));
                    }
                }
            }
        }
        if (active_->inputs.is_some()) {
            event.inputs = Some(InputTimings(*active_->inputs));
            event.earlier_unselected_input_batches = active_->earlier_unselected_input_batches;
        }
        events_.push(rstd::move(event));
    }
    auto fail(gpu::Error error) -> Result<empty, gpu::Error> {
        bool first = fault_.is_none();
        fault_ = Some(gpu::Error(error));
        if (active_.is_some()) {
            if (first)
                notify(FrameEventType::Failed, Some(gpu::Error(error)));
            if (!active_->submission || error.result == VK_ERROR_DEVICE_LOST)
                active_ = None();
        }
        detail::finish_pending_request(pending_, events_, FrameEventType::Cancelled);
        return Err(error);
    }

    auto retry_or_fail(gpu::Error error) -> Result<empty, gpu::Error> {
        if (!waiting(error))
            return fail(error);
        waiting_ = true;
        return Ok(empty {});
    }
    auto submit_active(auto &clock) -> Result<empty, gpu::Error> {
        auto submitted = renderer_.submit();
        if (submitted.is_err()) {
            auto error = submitted.unwrap_err();
            if (windowed_ && error.stage == gpu::Stage::Acquire && error.result == VK_ERROR_OUT_OF_DATE_KHR) {
                surface_invalid_ = true;
                return Ok(empty {});
            }
            return retry_or_fail(error);
        }
        active_->submission = submitted.unwrap();
        last_submission_ns_ = Some(clock().now_ns);
        if (active_->inputs.is_some()) {
            auto sequence = active_->inputs->batch().successful_sequence;
            active_->earlier_unselected_input_batches = sequence - submitted_input_sequence_ - 1;
            submitted_input_sequence_ = sequence;
        }
        notify(FrameEventType::Submitted);
        if (windowed_) {
            auto presented = [&] {
                if constexpr (requires { renderer_.present(active_->timing.expected_present_ns); })
                    return renderer_.present(active_->timing.expected_present_ns);
                else
                    return renderer_.present();
            }();
            if (presented.is_err())
                return fail(presented.unwrap_err());
            auto result = presented.unwrap();
            auto status = result.status;
            bool rejected = status == gpu::PresentStatus::OutOfDate || status == gpu::PresentStatus::Rejected;
            active_->present = Some(status);
            Option<gpu::PresentDamage> damage;
            if constexpr (requires { result.damage; })
                if (status == gpu::PresentStatus::Queued)
                    damage = rstd::move(result.damage);
            bool passive {}, pending {};
            if constexpr (requires { result.observation_pending; })
                passive = result.observation_pending;
            if constexpr (requires { result.timing_pending; })
                pending = result.timing_pending;
            notify(rejected ? FrameEventType::PresentRejected : FrameEventType::PresentQueued, None(), Some(status), rstd::move(damage), pending || passive);
            surface_invalid_ |= status == gpu::PresentStatus::OutOfDate;
            surface_check_ |= status == gpu::PresentStatus::Suboptimal;
            if (pending || passive)
                presentations_.push({ active_->frame, active_->request, active_->submission, *last_submission_ns_, active_->timing, passive });
        }
        return Ok(empty {});
    }

    auto enqueue(detail::FrameRequest request) -> Result<Serial, FrameRequestError> {
        if (closing_ || closed_)
            return Err(FrameRequestError::Closing);
        if (fault_.is_some())
            return Err(FrameRequestError::Faulted);
        if (backpressure())
            return Err(FrameRequestError::Busy);
        if (request.id <= next_request_)
            return Err(FrameRequestError::Limit);
        detail::finish_pending_request(pending_, events_, FrameEventType::Skipped);
        next_request_ = request.id;
        pending_ = Some(request);
        return Ok(next_request_);
    }

  public:
    // The loop exclusively schedules renderer work. Both owners must outlive it.
    FrameExecutor(Backend &renderer, bool windowed = true, gpu::DrawOptions options = {})
        : renderer_(renderer), windowed_(windowed), options_(options), extent_(renderer.pixel_extent()),
          configured_extent_(extent_) {}
    FrameExecutor(const FrameExecutor &) = delete;
    auto operator=(const FrameExecutor &) -> FrameExecutor & = delete;
    auto request(Option<Serial> identity = {}) -> Result<Serial, FrameRequestError> {
        return enqueue({ identity.unwrap_or(next_request_ + 1), rstd::time::Instant::now() });
    }
    void set_surface(VkExtent2D extent, Serial generation) {
        if (!windowed_ || closing_ || closed_)
            return;
        if (generation_ != generation || extent_.width != extent.width || extent_.height != extent.height)
            cancel_presentations();
        extent_ = extent;
        generation_ = generation;
    }
    void set_suspended(bool value) {
        if (closing_ || closed_)
            return;
        if (value && !externally_suspended_)
            cancel_presentations();
        surface_check_ |= externally_suspended_ && !value;
        externally_suspended_ = value;
    }
    void close() {
        if (closing_ || closed_)
            return;
        closing_ = true;
        detail::finish_pending_request(pending_, events_, FrameEventType::Cancelled);
    }
    auto poll_events() -> MemoryVector<FrameEvent> {
        MemoryVector<FrameEvent> result { memory_allocator(MemoryKind::Host) };
        if (!events_.is_empty())
            rstd::mem::swap(events_, result);
        return result;
    }

  private:
    friend class ThreadedFrames;
    void drain_events(MemoryVector<FrameEvent> &result) {
        result.clear();
        if (!events_.is_empty())
            rstd::mem::swap(events_, result);
    }

  public:
    auto status() const -> FrameLoopStatus {
        return { active_.is_some() ? Some(Serial(active_->request.id)) : None<Serial>(),
                 pending_ ? Some(Serial(pending_->id)) : None<Serial>(),
                 active_.is_some() && active_->submission != 0,
                 configure_needed(),
                 suspended(),
                 closing_,
                 closed_,
                 backpressure(),
                 fault_.clone() };
    }
    void set_frame_period(Serial nanoseconds) {
        if (nanoseconds)
            frame_period_ns_ = nanoseconds;
    }
    // Uses the same monotonic clock as pump and wait_milliseconds; zero removes the limit.
    void set_frame_interval(Serial nanoseconds) { frame_interval_ns_ = nanoseconds; }
    void set_timings(bool enabled) { options_.timings = enabled; }
    auto production_wait(Serial now) const -> Index {
        return presentation_limited() ? 1 : Index((interval_remaining(now) + 999'999) / 1'000'000);
    }
    auto visual_opportunity(FrameTiming timing) const -> Option<FrameTiming> {
        if (closing_ || closed_ || fault_.is_some() || suspended() || active_.is_some() || backpressure() ||
            production_wait(timing.now_ns))
            return None();
        return Some(timing);
    }
    auto visual_wait(FrameTiming timing) const -> Index {
        if (closing_ || closed_ || fault_.is_some() || suspended() || active_.is_some() || backpressure())
            return 1000;
        return rstd::min(Index(1000), production_wait(timing.now_ns));
    }
    void set_paced(bool value) { paced_ = value; }
    auto requested_present_mode() const -> gpu::PresentMode { return presentation_; }
    auto set_present_mode(gpu::PresentMode mode) -> Result<empty, gpu::Error> {
        if (!windowed_ || closing_ || closed_ || unsigned(mode) > unsigned(gpu::PresentMode::FifoRelaxed))
            return Err(gpu::Error { gpu::Stage::State });
        if (presentation_ != mode)
            cancel_presentations();
        presentation_ = mode;
        return Ok(empty {});
    }
    auto detach_surface(Serial timeout_nanoseconds = 1'000'000'000) -> Result<empty, gpu::Error> {
        if (!windowed_ || closing_ || closed_)
            return Err(gpu::Error { gpu::Stage::State });
        externally_suspended_ = true;
        auto detached = renderer_.detach_surface(timeout_nanoseconds);
        if (detached.is_err())
            return detached;
        if (active_.is_some()) {
            notify(FrameEventType::Cancelled);
            active_ = None();
        }
        detail::finish_pending_request(pending_, events_, FrameEventType::Cancelled);
        cancel_presentations();
        extent_ = configured_extent_ = {};
        surface_invalid_ = surface_check_ = false;
        return Ok(empty {});
    }
    auto attach_surface(gpu::SurfaceHost &host, Serial generation) -> Result<empty, gpu::Error> {
        if (!windowed_ || closing_ || closed_ || !generation)
            return Err(gpu::Error { gpu::Stage::State });
        auto attached = renderer_.attach_surface(host);
        if (attached.is_err())
            return attached;
        extent_ = configured_extent_ = renderer_.pixel_extent();
        generation_ = generation;
        surface_invalid_ = surface_check_ = false;
        externally_suspended_ = false;
        return Ok(empty {});
    }
    auto wait_milliseconds(bool animating = false, FrameTiming timing = {}, Option<Serial> deadline = {}) const
        -> Index {
        auto animation_wait = [&]() -> Index {
            if (!animating && deadline.is_none())
                return 1000;
            auto target = deadline;
            if (animating && timing.expected_present_ns.is_some() && *timing.expected_present_ns > timing.now_ns &&
                (target.is_none() || *timing.expected_present_ns < *target))
                target = timing.expected_present_ns;
            auto duration =
                target.is_some() ? (*target > timing.now_ns ? *target - timing.now_ns : 0) : frame_period_ns_;
            duration = rstd::cmp::max(duration, interval_remaining(timing.now_ns));
            duration = rstd::min(Serial(1'000'000'000), duration);
            return static_cast<Index>(rstd::min(Serial(1000), (duration + 999'999) / 1'000'000));
        };
        if (closed_ || (fault_.is_some() && !closing_) || backpressure())
            return animation_wait();
        auto interval_wait = [&] {
            auto left = rstd::min(Serial(1'000'000'000), interval_remaining(timing.now_ns));
            return static_cast<Index>((left + 999'999) / 1'000'000);
        };
        if (closing_ || (active_.is_some() && active_->submission))
            return 1;
        if (!presentations_.is_empty())
            return 2;
        if ((active_.is_some() || pending_.is_some()) && !suspended())
            return waiting_ ? 1 : interval_wait();
        return animation_wait();
    }
    auto pump_with_clock(auto clock, auto produce) -> Result<empty, gpu::Error> {
        return pump_with_clock(clock, produce, [] {});
    }
    // Live clocks are sampled again after submission so preparation time cannot shorten the limit.
    auto pump_with_clock(auto clock, auto produce, auto synchronize) -> Result<empty, gpu::Error> {
        auto timing = clock();
        if (closed_)
            return Ok(empty {});
        if (fault_.is_some() && !closing_)
            return Err(*fault_);
        if (backpressure())
            return Ok(empty {});
        synchronize();
        waiting_ = false;
        collect_presentations(timing.now_ns);
        if (active_.is_some() && active_->submission) {
            auto completed = renderer_.poll();
            if (completed.is_err())
                return fail(completed.unwrap_err());
            if (completed.unwrap().is_some()) {
                notify(FrameEventType::GpuComplete);
                active_ = None();
            }
            return Ok(empty {});
        }
        if (active_.is_some() && closing_) {
            auto stopped = renderer_.shutdown(0);
            if (stopped.is_err())
                return retry_or_fail(stopped.unwrap_err());
            notify(FrameEventType::Cancelled);
            active_ = None();
            closed_ = true;
            return Ok(empty {});
        }
        if (active_.is_some() && (pending_.is_some() || configure_needed() || obsolete(active_->frame))) {
            auto discarded = renderer_.discard_prepared(0);
            if (discarded.is_err()) {
                auto error = discarded.unwrap_err();
                return retry_or_fail(error);
            }
            if (pending_.is_some())
                notify(FrameEventType::Skipped);
            else
                pending_ = Some(active_->request);
            active_ = None();
        }
        if (closing_) {
            auto stopped = renderer_.shutdown(0);
            if (stopped.is_err()) {
                auto error = stopped.unwrap_err();
                return retry_or_fail(error);
            }
            closed_ = true;
            return Ok(empty {});
        }
        if (suspended())
            return Ok(empty {});
        if (production_wait(timing.now_ns))
            return Ok(empty {});
        if (active_.is_some())
            return submit_active(clock);
        if (pending_.is_none())
            return Ok(empty {});
        auto request = *pending_;
        auto plan = produce();
        if (plan.is_err()) {
            if (plan.unwrap_err() == FrameError::Busy) {
                waiting_ = true;
                return Ok(empty {});
            }
            auto event = request.event(FrameEventType::Failed);
            event.plan_error = Some(plan.unwrap_err());
            events_.push(rstd::move(event));
            pending_ = None();
            return Ok(empty {});
        }
        auto packet = rstd::move(plan).unwrap();
        auto value = rstd::move(packet.plan);
        auto identity = value.identity();
        auto reject_obsolete = [&] {
            if (!obsolete(identity))
                return false;
            auto event = request.event(packet.frozen ? FrameEventType::Skipped : FrameEventType::Failed, Some(identity));
            event.plan_error = Some(FrameError::InvalidSurface);
            events_.push(rstd::move(event));
            pending_ = None();
            return true;
        };
        synchronize();
        if (closing_ || suspended() || reject_obsolete())
            return Ok(empty {});
        if (configure_needed()) {
            auto configured = configure_surface();
            if (configured.is_err())
                return retry_or_fail(configured.unwrap_err());
            synchronize();
            if (closing_ || suspended() || reject_obsolete() || configure_needed())
                return Ok(empty {});
        }
        auto inputs = rstd::move(packet.inputs);
        if (inputs.is_some()) {
            auto batch = inputs->batch();
            if (batch.successful_sequence <= submitted_input_sequence_ ||
                batch.scene_session != identity.scene_session || batch.render_revision > identity.scene_revision ||
                batch.ui_revision > identity.ui_revision)
                inputs = None();
        }
        auto prepared = renderer_.prepare(rstd::move(value), options_);
        if (prepared.is_err()) {
            auto error = prepared.unwrap_err();
            if (windowed_ && error.stage == gpu::Stage::Surface && error.result == VK_ERROR_OUT_OF_DATE_KHR) {
                surface_invalid_ = true;
                return Ok(empty {});
            }
            if (waiting(error))
                return retry_or_fail(error);
            const bool limited = error.is_frame_limit();
            if (limited)
                limit_warnings_.record(error, timing.now_ns);
            auto event = request.event(limited ? FrameEventType::Skipped : FrameEventType::Failed, Some(identity));
            event.error = Some(gpu::Error(error));
            events_.push(rstd::move(event));
            pending_ = None();
            if (error.result == VK_ERROR_DEVICE_LOST)
                return fail(error);
            return Ok(empty {});
        }
        active_ = Some(Active { request, identity, 0, rstd::move(inputs), 0, rstd::move(packet.view), {}, packet.timing });
        pending_ = None();
        synchronize();
        if (closing_ || suspended() || configure_needed() || obsolete(identity))
            return Ok(empty {});
        return submit_active(clock);
    }
};
class FrameLoop : public FrameExecutor<> {
    UiSession &session_;
    bool culling_;

  public:
    FrameLoop(UiSession &session, gpu::Renderer &renderer, bool windowed = true, gpu::DrawOptions options = {})
        : FrameExecutor<>(renderer, windowed, options), session_(session), culling_(options.culling) {}
    auto pump(FrameTiming timing = {}) -> Result<empty, gpu::Error> {
        return pump_with_clock([timing] {
            return timing;
        });
    }
    auto pump_with_clock(auto clock) -> Result<empty, gpu::Error> {
        return FrameExecutor<>::pump_with_clock(clock, [&] {
            return detail::plan_frame_packet(session_, culling_);
        });
    }
};
} // namespace vui::host
