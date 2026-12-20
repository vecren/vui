module vui.host;
import :frames.worker;
import vui;
import rstd;
using namespace rstd::prelude;

namespace vui::host {
void ThreadedFrames::collect() {
    MemoryVector<FrameEvent> events { memory_allocator(MemoryKind::Host) };
    MemoryVector<Serial> released { memory_allocator(MemoryKind::Host) };
    Option<DiagnosticCompletion> completion;
    {
        auto locked = channel_->state.lock().unwrap();
        events = rstd::exchange(locked->events, rstd::move(events));
        released = rstd::exchange(locked->released, rstd::move(released));
        status_ = locked->status.clone();
        snapshot_ = locked->snapshot;
        if (diagnostics_)
            completion = rstd::exchange(locked->completion, Option<DiagnosticCompletion> {});
    }
    if (completion)
        observe_diagnostic_completion(*completion);
    for (auto id : released)
        leases_.retain([id](const Lease &lease) {
            return lease.request != id;
        });
    for (auto &event : events) {
        if (event.capture == capture_pending_ && event.capture)
            capture_pending_ = 0;
        if (opportunity_request_ && event.request == opportunity_request_ && detail::is_terminal_frame_event(event.type)) {
            opportunity_request_ = 0;
            if (event.type == FrameEventType::Skipped && event.error && event.error->is_frame_limit() &&
                consumed_opportunity_ == opportunity_ && !opportunity_timing_.deadline_ns &&
                !opportunity_timing_.expected_present_ns) {
                // A Wayland compositor callback is only armed by a commit.
                consumed_opportunity_ = sampled_opportunity_ = 0;
                opportunity_retry_ns_ = clock().now_ns + 16'666'667;
            }
        }
        events_.push(rstd::move(event));
    }
    channel_->changed.notify_one();
}

auto ThreadedFrames::set_diagnostics_enabled(bool enabled) -> bool {
    if (closing_ || enabled == diagnostics_.is_some())
        return false;
    diagnostics_ = enabled ? Some(DiagnosticStorage::make_in(memory_allocator(MemoryKind::Host))) : None();
    auto locked = channel_->state.lock().unwrap();
    auto &control = locked->control;
    // Completions from before this toggle do not belong to the new sample history.
    control.diagnostics_after_request = enabled ? Some(Serial(next_request_)) : None();
    locked->completion = None();
    locked->snapshot.gpu_memory = None();
    ++control.revision;
    channel_->changed.notify_one();
    return true;
}

auto ThreadedFrames::set_diagnostic_ram_source(Option<DiagnosticRamSource> source) -> bool {
    diagnostic_ram_source_ = rstd::move(source);
    if (!diagnostics_)
        return false;
    (**diagnostics_).last_memory_sample_ns = None();
    (**diagnostics_).application_ram.clear();
    return true;
}

void ThreadedFrames::set_diagnostic_surface(const SurfaceInfo &surface, Insets insets) {
    if (diagnostics_ && diagnostic_surface_ != surface) {
        auto &diagnostics = **diagnostics_;
        diagnostics.intervals_ms.clear();
        diagnostics.completion = None();
    }
    diagnostic_surface_ = surface;
    diagnostic_insets_ = insets;
}

void ThreadedFrames::observe_diagnostic_completion(DiagnosticCompletion completion) {
    auto &diagnostics = **diagnostics_;
    if (completion.frame.surface_generation != diagnostic_surface_.generation)
        return;
    if (auto &previous = diagnostics.completion; previous && completion.observed_ns > previous->observed_ns) {
        auto interval_ns = completion.observed_ns - previous->observed_ns;
        if (interval_ns >= 1'000'000'000) {
            diagnostics.intervals_ms.clear();
        } else {
            if (diagnostics.intervals_ms.len() == detail::diagnostic_history_capacity)
                (void)diagnostics.intervals_ms.remove(usize(0));
            diagnostics.intervals_ms.push(Scalar(interval_ns / 1'000'000.));
        }
    }
    diagnostics.completion = Some(completion);
}

auto ThreadedFrames::diagnostic_draws() -> MemoryVector<FrameDraw> {
    if (!diagnostics_)
        return {};
    auto &diagnostics = **diagnostics_;
    detail::DiagnosticSample sample { diagnostics.intervals_ms.as_slice() };
    if (auto advance = session_.last_advance_timings(); advance && !advance->error && advance->advance.calls)
        sample.ui_ms = Some(Scalar(advance->advance.nanoseconds / 1'000'000.));
    if (auto &completion = diagnostics.completion; completion) {
        sample.gpu_ms = completion->gpu_ms;
        sample.items = completion->items;
        sample.batches = completion->batches;
    }
    sample.gpu_memory = snapshot_.gpu_memory;
    const auto now = clock().now_ns;
    if (!diagnostics.last_memory_sample_ns || now - *diagnostics.last_memory_sample_ns >= 500'000'000) {
        diagnostics.resident_memory = rstd::process::resident_memory().ok();
        diagnostics.memory = memory_stats();
        if (diagnostic_ram_source_)
            diagnostics.application_ram = (**diagnostic_ram_source_)();
        diagnostics.last_memory_sample_ns = Some(Serial(now));
    }
    sample.memory = diagnostics.memory;
    sample.resident_memory = diagnostics.resident_memory;
    sample.application_ram = diagnostics.application_ram.as_slice();
    return diagnostics.overlay.draw(diagnostic_surface_, diagnostic_insets_, sample);
}

ThreadedFrames::~ThreadedFrames() {
    close();
    join();
}

void ThreadedFrames::join() {
    if (worker_.is_some()) {
        (void)rstd::move(*worker_).join();
        worker_ = None();
        collect();
        leases_.clear();
    }
}

auto ThreadedFrames::request() -> Result<Serial, FrameRequestError> {
    collect();
    if (closing_ || status_.closing || status_.closed)
        return Err(FrameRequestError::Closing);
    if (status_.fault.is_some())
        return Err(FrameRequestError::Faulted);
    if (events_.len() >= usize(48))
        return Err(FrameRequestError::Busy);
    if (next_request_ == ~Serial {})
        return Err(FrameRequestError::Limit);
    detail::finish_pending_request(pending_, events_, FrameEventType::Skipped);
    pending_ = Some(detail::FrameRequest { ++next_request_, rstd::time::Instant::now() });
    return Ok(next_request_);
}

auto ThreadedFrames::change_surface(gpu::SurfaceHost *host, Serial generation) -> Result<empty, gpu::Error> {
    if (worker_.is_none() || closing_ || (host && !generation))
        return Err(gpu::Error { gpu::Stage::State });
    collect();
    detail::finish_pending_request(pending_, events_, FrameEventType::Cancelled);
    auto locked = channel_->state.lock().unwrap();
    if (locked->stopped || locked->control.surface_request == ~Serial {})
        return Err(gpu::Error { gpu::Stage::State });
    if (locked->packet.is_some()) {
        locked->events.push(locked->request.event(FrameEventType::Cancelled, Some(locked->packet->plan.identity())));
        locked->released.push(Serial(locked->request.id));
        locked->packet = None();
    }
    auto request = ++locked->control.surface_request;
    consumed_opportunity_ = opportunity_;
    opportunity_request_ = opportunity_retry_ns_ = 0;
    locked->control.replacement = host;
    locked->control.surface_generation = generation;
    locked->control.suspended = true;
    locked->control.extent = {};
    ++locked->control.revision;
    locked->ready = false;
    channel_->changed.notify_all();
    while (locked->surface_completed < request && !locked->stopped)
        channel_->changed.wait(locked);
    if (locked->surface_completed != request)
        return Err(gpu::Error { gpu::Stage::State });
    if (locked->surface_error.is_some())
        return Err(*locked->surface_error);
    return Ok(empty {});
}

void ThreadedFrames::set_surface(VkExtent2D extent, Serial generation) {
    auto locked = channel_->state.lock().unwrap();
    auto &control = locked->control;
    if (control.extent.width == extent.width && control.extent.height == extent.height &&
        control.generation == generation)
        return;
    consumed_opportunity_ = opportunity_;
    opportunity_request_ = opportunity_retry_ns_ = 0;
    control.extent = extent;
    control.generation = generation;
    ++control.revision;
    channel_->changed.notify_one();
}

void ThreadedFrames::set_suspended(bool value) {
    auto locked = channel_->state.lock().unwrap();
    if (locked->control.suspended == value)
        return;
    if (value) {
        consumed_opportunity_ = opportunity_;
        opportunity_request_ = opportunity_retry_ns_ = 0;
    }
    locked->control.suspended = value;
    ++locked->control.revision;
    channel_->changed.notify_one();
}

void ThreadedFrames::set_frame_opportunity(Option<Serial> sequence, FrameTiming timing) {
    const bool paced = windowed_ && sequence.is_some();
    if (paced != paced_) {
        paced_ = paced;
        opportunity_ = consumed_opportunity_ = sampled_opportunity_ = 0;
        opportunity_request_ = opportunity_retry_ns_ = 0;
        opportunity_timing_ = {};
        auto locked = channel_->state.lock().unwrap();
        locked->control.paced = paced;
        ++locked->control.revision;
        channel_->changed.notify_one();
    }
    if (paced_ && *sequence > opportunity_) {
        opportunity_ = *sequence;
        opportunity_timing_ = timing;
        opportunity_retry_ns_ = 0;
        auto locked = channel_->state.lock().unwrap();
        if (locked->control.suspended || !locked->control.extent.width || !locked->control.extent.height) {
            consumed_opportunity_ = opportunity_;
            opportunity_request_ = 0;
        }
    }
}

auto ThreadedFrames::accepts_packet(const ChannelState &channel) const -> bool {
    const auto &control = channel.control;
    return !closing_ && !control.close && !channel.stopped && channel.status.fault.is_none() && channel.ready &&
           channel.packet.is_none() && events_.len() < usize(48) && channel.events.len() < usize(48) &&
           (!windowed_ || (!control.suspended && control.extent.width && control.extent.height));
}

auto ThreadedFrames::packet_opportunity(FrameTiming timing) const -> Option<FrameTiming> {
    if (!opportunity_ready(timing.now_ns))
        return None();
    auto locked = channel_->state.lock().unwrap();
    if (!accepts_packet(*locked))
        return None();
    if (paced_ && (opportunity_timing_.sample_ns || opportunity_timing_.expected_present_ns ||
                   opportunity_timing_.deadline_ns || opportunity_timing_.platform_frame_id)) {
        const auto now = timing.now_ns;
        timing = opportunity_timing_;
        timing.now_ns = now;
    }
    return Some(timing);
}

auto ThreadedFrames::visual_opportunity(FrameTiming timing) const -> Option<FrameTiming> {
    if (paced_ && sampled_opportunity_ == opportunity_)
        return None();
    return packet_opportunity(timing);
}

auto ThreadedFrames::needs_frame_opportunity(FrameTiming timing, bool demand) const -> bool {
    return paced_ && (demand || pending_.is_some()) && !opportunity_ready(timing.now_ns);
}

void ThreadedFrames::set_frame_interval(Serial value) {
    auto locked = channel_->state.lock().unwrap();
    locked->control.interval = value;
    ++locked->control.revision;
    channel_->changed.notify_one();
}

auto ThreadedFrames::set_present_mode(gpu::PresentMode mode) -> Result<empty, gpu::Error> {
    if (!windowed_ || closing_ || unsigned(mode) > unsigned(gpu::PresentMode::FifoRelaxed))
        return Err(gpu::Error { gpu::Stage::State });
    auto locked = channel_->state.lock().unwrap();
    locked->control.mode = mode;
    ++locked->control.revision;
    channel_->changed.notify_one();
    return Ok(empty {});
}

auto ThreadedFrames::set_image_retention_bytes(Serial bytes) -> Result<empty, gpu::Error> {
    auto locked = channel_->state.lock().unwrap();
    if (closing_ || locked->stopped || locked->status.closing)
        return Err(gpu::Error { gpu::Stage::State });
    if (locked->status.fault.is_some())
        return Err(*locked->status.fault);
    auto &control = locked->control;
    if (control.image_retention_bytes != Some(bytes)) {
        control.image_retention_bytes = Some(bytes);
        ++control.revision;
        channel_->changed.notify_one();
    }
    return Ok(empty {});
}

auto ThreadedFrames::enqueue_capture(Option<CaptureSelection> selection) -> Result<Serial, FrameRequestError> {
    collect();
    if (closing_ || status_.closing || status_.closed)
        return Err(FrameRequestError::Closing);
    if (capture_pending_)
        return Err(FrameRequestError::Busy);
    if (next_capture_ == ~Serial {})
        return Err(FrameRequestError::Limit);
    auto locked = channel_->state.lock().unwrap();
    if (locked->stopped || locked->status.closing)
        return Err(FrameRequestError::Closing);
    if (locked->status.fault.is_some())
        return Err(FrameRequestError::Faulted);
    locked->capture = Some(CaptureRequest { ++next_capture_, selection });
    capture_pending_ = next_capture_;
    channel_->changed.notify_one();
    return Ok(next_capture_);
}

auto ThreadedFrames::pump_pending(FrameTiming timing) -> Result<empty, gpu::Error> {
    collect();
    if (status_.fault.is_some() && !closing_)
        return Err(*status_.fault);
    if (closing_ || status_.closing || status_.closed || pending_.is_none() || events_.len() >= usize(48))
        return Ok(empty {});
    auto opportunity = packet_opportunity(timing);
    if (!opportunity)
        return Ok(empty {});
    auto planned = detail::plan_frame_packet(session_, draw_.culling, diagnostic_draws());
    if (planned.is_err()) {
        auto error = planned.unwrap_err();
        if (error == FrameError::Busy)
            return Ok(empty {});
        auto event = pending_->event(FrameEventType::Failed);
        event.plan_error = Some(error);
        events_.push(rstd::move(event));
        pending_ = None();
        return Ok(empty {});
    }
    auto packet = rstd::move(planned).unwrap();
    if (!packet.plan.concurrent_rendering()) {
        auto event = pending_->event(FrameEventType::Failed, Some(packet.plan.identity()));
        event.plan_error = Some(FrameError::ThreadUnsafe);
        events_.push(rstd::move(event));
        pending_ = None();
        return Ok(empty {});
    }
    auto id = pending_->id;
    if (paced_) {
        consumed_opportunity_ = opportunity_;
        opportunity_request_ = id;
    }
    packet.timing = *opportunity;
    leases_.push({ id, FramePlan(packet.plan), Some(UiFrame(*packet.view)) });
    packet.frozen = true;
    {
        auto locked = channel_->state.lock().unwrap();
        locked->packet = Some(rstd::move(packet));
        locked->request = *pending_;
        locked->ready = false;
    }
    pending_ = None();
    channel_->changed.notify_one();
    return Ok(empty {});
}

void ThreadedFrames::close() {
    if (closing_)
        return;
    closing_ = true;
    detail::finish_pending_request(pending_, events_, FrameEventType::Cancelled);
    auto locked = channel_->state.lock().unwrap();
    if (worker_.is_none() && locked->capture.is_some()) {
        events_.push(capture_failed(locked->capture->id));
        locked->capture = None();
        capture_pending_ = 0;
    }
    locked->control.close = true;
    channel_->changed.notify_one();
}

auto ThreadedFrames::status() -> FrameLoopStatus {
    collect();
    auto result = status_.clone();
    {
        auto locked = channel_->state.lock().unwrap();
        if (locked->packet.is_some())
            result.pending = Some(Serial(locked->request.id));
        else if (locked->working.is_some() && result.active.is_none())
            result.pending = locked->working;
    }
    if (pending_.is_some())
        result.pending = Some(Serial(pending_->id));
    result.closing |= closing_;
    return result;
}

auto ThreadedFrames::wait_milliseconds(bool animating, FrameTiming timing, Option<Serial> deadline) -> Index {
    collect();
    if (!events_.is_empty())
        return 0;
    if (closing_)
        return 1;
    if (pending_.is_some() && opportunity_ready(timing.now_ns)) {
        auto locked = channel_->state.lock().unwrap();
        if (locked->ready && (!windowed_ || (!locked->control.suspended && locked->control.extent.width &&
                                             locked->control.extent.height)))
            return 1;
    }
    auto target = deadline;
    if (opportunity_retry_ns_ > timing.now_ns && (animating || pending_) &&
        (!target || opportunity_retry_ns_ < *target))
        target = Some(Serial(opportunity_retry_ns_));
    if (animating && timing.expected_present_ns.is_some() && *timing.expected_present_ns > timing.now_ns &&
        (target.is_none() || *timing.expected_present_ns < *target))
        target = timing.expected_present_ns;
    if (target.is_some())
        return Index(
            rstd::min(Serial(1000), (*target > timing.now_ns ? *target - timing.now_ns + 999'999 : 0) / 1'000'000));
    return animating ? 16 : 1000;
}
} // namespace vui::host
