module vui.host:frames.worker;
import :diagnostics;
import :frames;
import rstd;
import vui;
using namespace rstd::prelude;

namespace vui::host {
// The UI owns the session and retains every plan until the renderer releases it.
class ThreadedFrames {
    struct Control {
        VkExtent2D extent {};
        Serial generation {}, interval {}, revision {};
        gpu::SurfaceHost *replacement {};
        Serial surface_request {}, surface_generation {};
        gpu::PresentMode mode { gpu::PresentMode::Fifo };
        Option<Serial> image_retention_bytes;
        Option<Serial> diagnostics_after_request;
        bool suspended {}, close {}, paced {};
    };
    struct CaptureRequest {
        Serial id;
        Option<CaptureSelection> selection;
    };
    struct DiagnosticCompletion {
        FrameIdentity frame;
        Serial observed_ns;
        Option<Scalar> gpu_ms;
        Option<Serial> items, batches;
    };
    struct ChannelState {
        Control control;
        Option<FramePacket> packet;
        detail::FrameRequest request;
        Option<Serial> working;
        MemoryVector<FrameEvent> events { memory_allocator(MemoryKind::Host) };
        MemoryVector<Serial> released { memory_allocator(MemoryKind::Host) };
        FrameLoopStatus status;
        RenderSnapshot snapshot;
        Option<DiagnosticCompletion> completion;
        bool ready { true }, stopped {};
        Option<CaptureRequest> capture;
        Serial surface_completed {};
        Option<gpu::Error> surface_error;
    };
    struct Channel {
        rstd::sync::Mutex<ChannelState> state;
        rstd::sync::Condvar changed;
        Option<FrameWaker> waker;
        explicit Channel(Option<FrameWaker> wake) : waker(rstd::move(wake)) {}
        void wake_ui() const {
            if (waker.is_some())
                (void)waker->request();
        }
    };
    UiSession &session_;
    rstd::sync::Arc<Channel> channel_;
    Option<rstd::thread::JoinHandle<void>> worker_;
    Option<detail::FrameRequest> pending_;
    Serial next_request_ {}, next_capture_ {};
    struct Lease {
        Serial request;
        FramePlan plan;
        Option<UiFrame> view;
    };
    MemoryVector<Lease> leases_ { memory_allocator(MemoryKind::Host) };
    MemoryVector<FrameEvent> events_ { memory_allocator(MemoryKind::Host) };
    FrameLoopStatus status_;
    RenderSnapshot snapshot_;
    struct Diagnostics {
        detail::DiagnosticsOverlay overlay;
        MemoryVector<Scalar> intervals_ms { memory_allocator(MemoryKind::Host) };
        Option<DiagnosticCompletion> completion;
        MemoryStats memory;
        Vec<DiagnosticRamArea> application_ram;
        Option<rstd::process::ResidentMemory> resident_memory;
        Option<Serial> last_memory_sample_ns;
    };
    using DiagnosticStorage = Box<Diagnostics, rstd::alloc::SharedAllocator>;
    Option<DiagnosticStorage> diagnostics_;
    Option<DiagnosticRamSource> diagnostic_ram_source_;
    SurfaceInfo diagnostic_surface_;
    Insets diagnostic_insets_;
    bool closing_ {}, windowed_;
    gpu::DrawOptions draw_;
    Serial capture_pending_ {};
    Serial opportunity_ {}, consumed_opportunity_ {}, sampled_opportunity_ {};
    Serial opportunity_request_ {}, opportunity_retry_ns_ {};
    FrameTiming opportunity_timing_;
    bool paced_ {};
    auto opportunity_ready(Serial now) const -> bool {
        auto cutoff = opportunity_timing_.deadline_ns;
        if (!cutoff)
            cutoff = opportunity_timing_.expected_present_ns;
        return !paced_ || (opportunity_ > consumed_opportunity_ && now >= opportunity_retry_ns_ &&
                           (!cutoff || now < *cutoff));
    }
    auto accepts_packet(const ChannelState &) const -> bool;
    auto packet_opportunity(FrameTiming timing) const -> Option<FrameTiming>;
    auto change_surface(gpu::SurfaceHost *, Serial generation) -> Result<empty, gpu::Error>;
    auto enqueue_capture(Option<CaptureSelection>) -> Result<Serial, FrameRequestError>;

    static auto capture_failed(Serial id, Option<gpu::Error> fault = {}) -> FrameEvent {
        FrameEvent event;
        event.type = FrameEventType::CaptureReady;
        event.capture = id;
        event.error = fault.is_some() ? rstd::move(fault) : Some(gpu::Error { gpu::Stage::State });
        return event;
    }

    static auto clock() -> FrameTiming {
        return { Serial(rstd::time::Instant::now().duration_since_epoch().as_nanos().to_primitive()), {} };
    }
    template <class Backend>
    static void execute(Backend &renderer, bool windowed, gpu::DrawOptions draw,
                        rstd::sync::Arc<Channel> channel) {
        FrameExecutor frames(renderer, windowed, draw);
        const auto heap = try_memory_heap().unwrap();
        Serial next_maintenance_ns {};
        MemoryVector<FrameEvent> events { memory_allocator(MemoryKind::Host) };
        Option<FramePacket> packet;
        detail::FrameRequest request;
        Serial revision {}, surface_completed {};
        Option<Serial> image_retention_bytes;
        Option<Serial> diagnostics_after_request;
        Option<CaptureRequest> capture;
        Option<Serial> last_memory_sample_ns;
        Option<vrento::vulkan::GpuMemoryUsage> gpu_memory;
        bool enqueued {}, release_pending {};
        for (;;) {
            Control control;
            bool capacity {};
            {
                auto locked = channel->state.lock().unwrap();
                control = locked->control;
                capacity = locked->events.len() < usize(48);
                if (capture.is_none())
                    capture = rstd::exchange(locked->capture, Option<CaptureRequest> {});
                if (packet.is_none() && locked->packet.is_some() && control.surface_request == surface_completed) {
                    packet = rstd::move(locked->packet);
                    locked->packet = None();
                    request = locked->request;
                    locked->working = Some(request.id);
                    locked->ready = false;
                    enqueued = false;
                }
            }
            if (revision != control.revision) {
                revision = control.revision;
                frames.set_surface(control.extent, control.generation);
                frames.set_suspended(control.suspended);
                frames.set_frame_interval(control.interval);
                frames.set_paced(control.paced);
                if (windowed)
                    (void)frames.set_present_mode(control.mode);
                if (diagnostics_after_request != control.diagnostics_after_request) {
                    diagnostics_after_request = control.diagnostics_after_request;
                    frames.set_timings(draw.timings || diagnostics_after_request.is_some());
                    gpu_memory = None();
                    last_memory_sample_ns = None();
                }
                if (control.image_retention_bytes && image_retention_bytes != control.image_retention_bytes) {
                    image_retention_bytes = control.image_retention_bytes;
                    if constexpr (requires { renderer.set_image_retention_bytes(Serial {}); })
                        (void)renderer.set_image_retention_bytes(*image_retention_bytes);
                }
            }
            bool changing_surface = control.surface_request != surface_completed;
            bool changed_surface {};
            if (changing_surface) {
                auto changed = [&]() -> Result<empty, gpu::Error> {
                    if constexpr (requires {
                                      renderer.detach_surface(Serial {});
                                      renderer.attach_surface(*control.replacement);
                                  }) {
                        auto detached = frames.detach_surface(0);
                        if (detached.is_err())
                            return detached;
                        release_pending = false;
                        if (control.replacement)
                            return frames.attach_surface(*control.replacement, control.surface_generation);
                        return Ok(empty {});
                    } else
                        return Err(gpu::Error { gpu::Stage::State });
                }();
                bool failed = changed.is_err();
                Option<gpu::Error> cause = failed ? Some(changed.unwrap_err()) : Option<gpu::Error> {};
                bool waiting = cause.is_some() && (cause->result == VK_TIMEOUT || cause->result == VK_NOT_READY);
                if (!waiting) {
                    surface_completed = control.surface_request;
                    changed_surface = true;
                    {
                        auto locked = channel->state.lock().unwrap();
                        locked->surface_completed = surface_completed;
                        locked->surface_error = rstd::move(cause);
                        locked->control.extent =
                            !failed && control.replacement ? renderer.pixel_extent() : VkExtent2D {};
                        locked->control.generation = control.surface_generation;
                        locked->control.suspended = failed || !control.replacement;
                        ++locked->control.revision;
                    }
                    channel->changed.notify_all();
                }
            }
            if (control.close)
                frames.close();
            if (packet.is_some() && !enqueued && !control.close && !changing_surface) {
                (void)frames.enqueue(request);
                enqueued = true;
            }
            if ((capacity && !changing_surface) || control.close) {
                (void)frames.pump_with_clock(
                    clock,
                    [&]() -> Result<FramePacket, FrameError> {
                        if (packet.is_none())
                            return Err(FrameError::Busy);
                        return Ok(FramePacket { FramePlan(packet->plan), packet->inputs.clone(), packet->frozen, packet->view ? Some(UiFrame(*packet->view)) : Option<UiFrame> {}, packet->timing });
                    },
                    [&] {
                        Control latest;
                        {
                            auto locked = channel->state.lock().unwrap();
                            latest = locked->control;
                        }
                        frames.set_surface(latest.extent, latest.generation);
                        frames.set_suspended(latest.suspended);
                        frames.set_frame_interval(latest.interval);
                        frames.set_paced(latest.paced);
                        if (windowed)
                            (void)frames.set_present_mode(latest.mode);
                        if (latest.close)
                            frames.close();
                    });
            }
            frames.drain_events(events);
            if (packet.is_some() && changed_surface) {
                bool terminal {};
                for (const auto &event : events)
                    terminal |= event.request == request.id && detail::is_terminal_frame_event(event.type);
                if (!terminal)
                    events.push(request.event(FrameEventType::Cancelled, Some(packet->plan.identity())));
            }
            if (packet.is_some() && !enqueued && control.close) {
                events.push(request.event(FrameEventType::Cancelled, Some(packet->plan.identity())));
                enqueued = true;
            }
            const FrameEvent *completed {};
            bool terminal {};
            for (const auto &event : events) {
                if (event.type == FrameEventType::GpuComplete)
                    completed = &event;
                if (event.type == FrameEventType::Failed)
                    frames.close();
                terminal |= detail::is_terminal_frame_event(event.type);
            }
            release_pending |= completed != nullptr;
            Option<DiagnosticCompletion> completion;
            if (diagnostics_after_request && completed && completed->request > *diagnostics_after_request &&
                completed->frame &&
                completed->present != Some(gpu::PresentStatus::OutOfDate) &&
                completed->present != Some(gpu::PresentStatus::Rejected)) {
                completion = Some(DiagnosticCompletion { *completed->frame, clock().now_ns });
            }
            bool expired {};
            if (capture.is_some() && capture->selection.is_some()) {
                auto locked = channel->state.lock().unwrap();
                expired = locked->control.generation > capture->selection->surface_generation;
            }
            if (expired) {
                FrameEvent result;
                result.type = FrameEventType::CaptureCancelled;
                result.capture = capture->id;
                capture = None();
                events.push(rstd::move(result));
            } else if (capture.is_some() && completed && completed->frame.is_some() &&
                       (capture->selection.is_none() ||
                        (completed->frame->surface_generation == capture->selection->surface_generation &&
                         completed->frame->ui_revision >= capture->selection->min_ui_revision &&
                         completed->present != Some(gpu::PresentStatus::OutOfDate) &&
                         completed->present != Some(gpu::PresentStatus::Rejected)))) {
                auto pixels = renderer.readback();
                auto result = request.event(FrameEventType::CaptureReady, completed->frame, completed->submission);
                result.capture = capture->id;
                capture = None();
                if (pixels.is_ok())
                    result.pixels = Some(rstd::move(pixels).unwrap());
                else
                    result.error = Some(pixels.unwrap_err());
                events.push(rstd::move(result));
            }
            RenderSnapshot snapshot { renderer.validation_errors(), renderer.draw_stats(), renderer.frame_timings(), renderer.text_cache_stats(), renderer.image_cache_stats(), {}, renderer.pixel_extent() };
            if (diagnostics_after_request) {
                if (changed_surface) {
                    gpu_memory = None();
                    last_memory_sample_ns = None();
                }
                if (completion) {
                    const auto &timings = snapshot.timings;
                    if (timings && timings->frame == completion->frame &&
                        timings->gpu_status == gpu::GpuTimingStatus::Available && timings->gpu_nanoseconds) {
                        completion->gpu_ms = Some(Scalar(*timings->gpu_nanoseconds / 1'000'000.));
                    }
                    const auto &draws = snapshot.draws;
                    if (draws && draws->frame == completion->frame) {
                        completion->items = Some(Serial(draws->items));
                        completion->batches = Some(Serial(draws->batches));
                    }
                    if constexpr (requires { renderer.device_session().unwrap().gpu_memory_usage(); }) {
                        const auto now = completion->observed_ns;
                        if (!last_memory_sample_ns || now - *last_memory_sample_ns >= 500'000'000) {
                            auto device = renderer.device_session();
                            gpu_memory = device.is_ok() ? device->gpu_memory_usage() : None();
                            last_memory_sample_ns = Some(Serial(now));
                        }
                    }
                }
                snapshot.gpu_memory = gpu_memory;
            }
            if constexpr (requires { renderer.present_mode(); })
                snapshot.present_mode = renderer.present_mode();
            if constexpr (requires { renderer.surface_resize_stats(); })
                snapshot.surface_resize = renderer.surface_resize_stats();
            auto status = frames.status();
            Option<Serial> released;
            if (packet.is_some() && (terminal || release_pending) && status.active.is_none() &&
                status.pending.is_none() && status.fault.is_none() && !status.closing) {
                auto release =
                    release_pending ? renderer.release_completed_frame() : Result<empty, gpu::Error>(Ok(empty {}));
                if (release.is_ok()) {
                    release_pending = false;
                    // The UI lease remains alive after this worker reference is dropped.
                    packet = None();
                    released = Some(request.id);
                } else {
                    auto error = release.unwrap_err();
                    // Acquire completion is independent of GPU submission completion.
                    if (error.stage != gpu::Stage::Timeout || error.result != VK_TIMEOUT) {
                        release_pending = false;
                        auto failed = request.event(FrameEventType::Failed, Some(packet->plan.identity()));
                        failed.error = Some(rstd::move(error));
                        events.push(rstd::move(failed));
                        frames.close();
                    }
                }
            }
            if (status.fault.is_some())
                frames.close();
            if constexpr (requires { renderer.frame_resource_stats(); })
                snapshot.frame_resources = renderer.frame_resource_stats();
            bool stopped = status.closed;
            if (stopped) {
                packet = None();
                if (request.id)
                    released = Some(request.id);
                if (capture.is_some())
                    events.push(capture_failed(capture->id, status.fault.clone()));
            }
            bool notify = !events.is_empty() || released.is_some() || stopped;
            {
                auto locked = channel->state.lock().unwrap();
                locked->events.append(events);
                if (stopped && locked->capture.is_some()) {
                    locked->events.push(capture_failed(locked->capture->id, status.fault.clone()));
                    locked->capture = None();
                }
                if (released.is_some()) {
                    locked->released.push(Serial(*released));
                    if (locked->working == released)
                        locked->working = None();
                }
                locked->status = status.clone();
                if (snapshot.draws.is_none())
                    snapshot.draws = locked->snapshot.draws;
                if (snapshot.timings.is_none())
                    snapshot.timings = locked->snapshot.timings;
                if (diagnostics_after_request == locked->control.diagnostics_after_request) {
                    if (completion)
                        locked->completion = completion;
                } else {
                    snapshot.gpu_memory = None();
                }
                locked->snapshot = rstd::move(snapshot);
                auto ready = packet.is_none() && !stopped && !control.close && !changing_surface &&
                             status.fault.is_none() && !frames.production_wait(clock().now_ns);
                notify |= ready && !locked->ready;
                locked->ready = ready;
                locked->stopped = stopped;
            }
            if (notify)
                channel->wake_ui();
            if (stopped) {
                channel->changed.notify_all();
                break;
            }
            const auto timing = clock();
            const auto wait = changing_surface || release_pending ? Index(1) : frames.wait_milliseconds(false, timing);
            // Periodic UI updates can interrupt every idle wait before it times out.
            if (!control.close && !packet && wait >= 1000 && timing.now_ns >= next_maintenance_ns) {
                (void)heap.maintain();
                next_maintenance_ns = timing.now_ns + 1'000'000'000;
            }
            auto locked = channel->state.lock().unwrap();
            if (locked->control.revision != revision || locked->control.close != control.close ||
                locked->packet.is_some() || locked->capture.is_some())
                continue;
            (void)channel->changed.wait_timeout(locked, rstd::time::Duration::from_millis(rstd::u64(wait ? wait : 1)));
        }
    }
    void collect();
    void observe_diagnostic_completion(DiagnosticCompletion);
    auto diagnostic_draws() -> MemoryVector<FrameDraw>;
    auto pump_pending(FrameTiming timing) -> Result<empty, gpu::Error>;

  public:
    // Renderer is exclusively borrowed until join; it must outlive this object.
    ThreadedFrames(UiSession &session, bool windowed, Option<FrameWaker> waker = {},
                   gpu::DrawOptions draw = { .timings = true }, bool diagnostics = false)
        : session_(session), channel_(rstd::sync::Arc<Channel>::make_in(memory_allocator(MemoryKind::Host), rstd::move(waker))), windowed_(windowed),
          draw_(draw) {
        set_diagnostics_enabled(diagnostics);
    }
    ThreadedFrames(const ThreadedFrames &) = delete;
    ~ThreadedFrames();
    template <class Backend>
    auto start(Backend &renderer, Option<RenderThreadInit> init = {}) -> Result<empty, gpu::Error> {
        if (worker_.is_some() || closing_)
            return Err(gpu::Error { gpu::Stage::State });
        auto spawned =
            rstd::thread::spawn([&renderer, windowed = windowed_, draw = draw_, channel = channel_.clone(), hook = rstd::move(init)]() mutable {
                auto lifetime = rstd::move(hook);
                if (lifetime)
                    (**lifetime)();
                execute(renderer, windowed, draw, rstd::move(channel));
            });
        if (spawned.is_err())
            return Err(gpu::Error { gpu::Stage::State });
        worker_ = Some(rstd::move(spawned).unwrap());
        return Ok(empty {});
    }
    void join();
    auto request() -> Result<Serial, FrameRequestError>;
    void set_surface(VkExtent2D extent, Serial generation);
    auto set_diagnostics_enabled(bool enabled) -> bool;
    auto set_diagnostic_ram_source(Option<DiagnosticRamSource> source) -> bool;
    void set_diagnostic_surface(const SurfaceInfo &surface, Insets insets = {});
    void set_suspended(bool value);
    void set_frame_opportunity(Option<Serial> sequence, FrameTiming timing);
    auto visual_opportunity(FrameTiming timing) const -> Option<FrameTiming>;
    void sampled_visual_opportunity() {
        if (paced_)
            sampled_opportunity_ = opportunity_;
    }
    auto needs_frame_opportunity(FrameTiming timing, bool demand = false) const -> bool;
    auto can_request_platform_frame() const -> bool {
        auto locked = channel_->state.lock().unwrap();
        return accepts_packet(*locked);
    }
    auto detach_surface() -> Result<empty, gpu::Error> { return change_surface(nullptr, 0); }
    auto attach_surface(gpu::SurfaceHost &host, Serial generation) -> Result<empty, gpu::Error> {
        return change_surface(&host, generation);
    }
    void set_frame_interval(Serial value);
    auto requested_present_mode() const -> gpu::PresentMode {
        auto locked = channel_->state.lock().unwrap();
        return locked->control.mode;
    }
    auto set_present_mode(gpu::PresentMode mode) -> Result<empty, gpu::Error>;
    auto set_image_retention_bytes(Serial bytes) -> Result<empty, gpu::Error>;
    // Captures the next GPU completion observed after the render thread accepts this request.
    auto request_capture() -> Result<Serial, FrameRequestError> { return enqueue_capture({}); }
    // A superseded surface generation finishes the request with CaptureCancelled.
    auto request_capture(CaptureSelection selection) -> Result<Serial, FrameRequestError> {
        return enqueue_capture(Some(selection));
    }
    auto pump_with_clock(auto clock) -> Result<empty, gpu::Error> { return pump_pending(clock()); }
    auto pump(FrameTiming timing = {}) -> Result<empty, gpu::Error> {
        return pump_with_clock([timing] {
            return timing;
        });
    }
    void close();
    auto status() -> FrameLoopStatus;
    auto snapshot() -> RenderSnapshot {
        collect();
        return snapshot_;
    }
    auto poll_events() -> MemoryVector<FrameEvent> {
        collect();
        MemoryVector<FrameEvent> result { memory_allocator(MemoryKind::Host) };
        if (!events_.is_empty())
            rstd::mem::swap(events_, result);
        return result;
    }
    auto wait_milliseconds(bool animating = false, FrameTiming timing = {}, Option<Serial> deadline = {}) -> Index;
};
} // namespace vui::host
