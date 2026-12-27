module vui;
import :runtime.session;
using namespace rstd::prelude;

namespace vui {
namespace {
struct SubcompositionProgress {
    struct Entry {
        UiId target;
        Serial request {};
        unsigned changes {};
    };
    Vec<Entry> entries;
    auto observe(const Vec<SubcompositionRequest> &requests) -> Result<bool, UiError> {
        bool progressed {};
        for (const auto &request : requests) {
            Entry *found {};
            for (auto &entry : entries)
                if (entry.target == request.target) {
                    found = &entry;
                    break;
                }
            if (!found) {
                if (entries.len() >= usize(4096))
                    return Err(UiError::Limit);
                entries.push(Entry { request.target, request.id, 1 });
                progressed = true;
            } else if (found->request != request.id) {
                if (++found->changes > 16)
                    return Err(UiError::Limit);
                found->request = request.id;
                progressed = true;
            }
        }
        return Ok(progressed);
    }
};
}

auto UiSession::begin_input_timings(slice<InputEvent> events) -> Option<InputTimings::Data> {
    if (input_sequence_ == ~Serial {} || successful_input_sequence_ == ~Serial {})
        return None();
    InputTimings::Data result;
    result.batch.input_count = events.len();
    for (usize i {}; i < events.len(); ++i) {
        if (events[i].stamp.is_none()) {
            ++result.batch.untraced;
            continue;
        }
        if (result.samples.len() >= usize(1024)) {
            ++result.batch.omitted;
            continue;
        }
        result.samples.push({ i, *events[i].stamp, {}, {}, false });
        auto &sample = result.samples[result.samples.len() - usize(1)];
        sample.type = events[i].type;
        sample.sample_time = events[i].sample_time;
        sample.age_at_receipt_ns = events[i].age_at_receipt_ns;
        sample.history_count = events[i].history.len().to_primitive();
        sample.history_lost = events[i].history_lost;
    }
    if (result.samples.is_empty())
        return None();
    result.batch.sequence = ++input_sequence_;
    return Some(rstd::move(result));
}

void UiSession::finish_input_timings(Option<InputTimings::Data> data, Option<SessionStage> error, bool has_events) {
    active_inputs_ = nullptr;
    last_inputs_ = None();
    if (has_events)
        applied_inputs_ = None();
    if (data.is_none())
        return;
    auto value = data.unwrap();
    auto &batch = value.batch;
    batch.document = document_.session();
    batch.scene_session = render_session_;
    batch.ui_revision = document_.revision();
    batch.render_revision = endpoint_.scene().revision();
    batch.finished = rstd::time::Instant::now();
    batch.error = error;
    if (error.is_none())
        batch.successful_sequence = ++successful_input_sequence_;
    last_inputs_ = Some(InputTimings(rstd::move(value)));
    if (error.is_none())
        applied_inputs_ = Some(InputTimings(*last_inputs_));
}

auto UiSession::ContentInbox::subscribe(const ContentSource &source) -> ContentSubscription {
    const auto id = source.id();
    {
        auto mail = mail_->lock().unwrap();
        mail->subscribed.insert(id);
    }
    auto listener = FrameWaker::make([shared = mail_.clone(), id] {
        Option<FrameWaker> wake;
        {
            auto mail = shared->lock().unwrap();
            if (!mail->subscribed.contains(id))
                return FrameWakeResult::Closed;
            mail->pending.insert(id);
            if (mail->waker)
                wake = Some(FrameWaker(*mail->waker));
        }
        return wake ? wake->request() : FrameWakeResult::Coalesced;
    });
    return source.subscribe(rstd::move(listener)).unwrap();
}

void UiSession::ContentInbox::forget(Serial id) {
    auto mail = mail_->lock().unwrap();
    mail->subscribed.remove(id);
    mail->pending.remove(id);
}

auto UiSession::ContentInbox::take() -> Vec<Serial> {
    Vec<Serial> ids;
    auto mail = mail_->lock().unwrap();
    if (mail->pending.is_empty())
        return ids;
    ids.reserve(mail->pending.len());
    auto entries = mail->pending.iter();
    while (auto id = entries.next())
        ids.push(Serial(**id));
    mail->pending.clear();
    return ids;
}

auto UiSession::ContentInbox::pending() const -> bool {
    return !mail_->lock().unwrap()->pending.is_empty();
}

void UiSession::ContentInbox::set_waker(Option<FrameWaker> waker) {
    Option<FrameWaker> wake;
    {
        auto mail = mail_->lock().unwrap();
        rstd::mem::swap(mail->waker, waker);
        if (mail->waker && !mail->pending.is_empty())
            wake = Some(FrameWaker(*mail->waker));
    }
    if (wake)
        wake->request();
}

void UiSession::ContentInbox::close() {
    Option<FrameWaker> retired;
    auto mail = mail_->lock().unwrap();
    mail->subscribed.clear();
    mail->pending.clear();
    retired = mail->waker.take();
}

auto UiSession::observe_content(ContentScanStats &stats) -> bool {
    Vec<Serial> possibly_unused;
    bool changed {};
    auto scan = [&](const DisplayList &list, bool added) {
        if (!list.has_frame_queries())
            return;
        ++stats.lists;
        stats.operations += list.operations().len().to_primitive();
        list.for_each_content_source([&](const ContentSource &source) {
            const auto id = source.id();
            if (auto entry = content_.get_mut(id)) {
                auto &refs = (*entry)->references;
                if (added)
                    ++refs;
                else if (--refs == usize())
                    possibly_unused.push(Serial(id));
            } else if (added) {
                ContentObservation observed { source, usize(1), {} };
                if (!source.closed())
                    observed.subscription = Some(content_inbox_.subscribe(source));
                content_.insert(id, rstd::move(observed));
                changed = true;
            }
        });
    };
    auto changes = content_update_ ? update_->changes_from(*content_update_) : None<Vec<UiId>>();
    if (changes) {
        for (auto id : *changes) {
            ++stats.checked;
            const auto *old = content_update_->get(id);
            const auto *now = update_->get(id);
            if (old && now && old->content.same_content(now->content))
                continue;
            if (old)
                scan(old->content, false);
            if (now)
                scan(now->content, true);
        }
    } else {
        if (content_update_) {
            ++stats.full_fallbacks;
            auto entries = content_.values_mut();
            while (auto entry = entries.next()) {
                (*entry)->references = {};
                possibly_unused.push((*entry)->source.id());
            }
        } else {
            ++stats.initial_scans;
        }
        for (const auto &node : update_->visuals()) {
            ++stats.checked;
            scan(node.content, true);
        }
    }
    // Release only after accounting for transfers between nodes in the same publication.
    for (auto id : possibly_unused) {
        auto entry = content_.get(id);
        if (entry && (*entry)->references == usize()) {
            content_inbox_.forget(id);
            content_.remove(id);
            changed = true;
        }
    }
    for (auto id : content_.is_empty() ? Vec<Serial> {} : content_inbox_.take()) {
        if (auto entry = content_.get_mut(id)) {
            ++stats.notified_sources;
            if ((*entry)->source.closed()) {
                content_inbox_.forget(id);
                (*entry)->subscription = None();
            }
            changed = true;
        }
    }
    content_update_ = Some(UiUpdate(*update_));
    return changed;
}

auto UiSession::resume_subcomposition(UiError error) -> Result<bool, SessionError> {
    auto staged = finish_layout_transactions(error == UiError::LayoutPending);
    if (staged.is_err())
        return staged;
    if (error != UiError::LayoutPending || document_.pending_subcompositions() == usize())
        return staged;
    auto dispatched = document_.dispatch_subcompositions();
    if (dispatched.is_err())
        return Err(SessionError { SessionStage::Update, Some(dispatched.unwrap_err()) });
    return Ok(staged.unwrap() || dispatched.unwrap() != usize() || updates_.pending());
}

auto UiSession::finish_layout_transactions(bool commit) -> Result<bool, SessionError> {
    auto transaction = rstd::exchange(layout_transaction_, None());
    if (!transaction)
        return Ok(false);
    auto finished = (**transaction)(commit);
    if (finished.is_err())
        return Err(SessionError { SessionStage::Update, Some(finished.unwrap_err()) });
    return Ok(commit);
}

auto UiSession::measure_input(Size size) -> Result<InputSnapshot, UiError> {
    layout_transaction_open_ = true;
    auto measured = document_.input_snapshot(size, { active_timings_ != nullptr });
    layout_transaction_open_ = false;
    return measured;
}

auto UiSession::measure_update(Size size) -> Result<UiUpdate, UiError> {
    layout_transaction_open_ = true;
    auto measured = document_.update(size, { active_timings_ != nullptr });
    layout_transaction_open_ = false;
    return measured;
}

auto UiSession::settle_hover(const InputEvent *next) -> Result<bool, SessionError> {
    if (!input_.hover_pending(next))
        return Ok(false);
    auto flushed = input_.flush_hover(next);
    if (flushed.is_err())
        return Err(SessionError { SessionStage::Input, {}, Some(flushed.unwrap_err()) });
    return Ok(true);
}

auto UiSession::flush_mutations() -> Result<empty, SessionError> {
    if (mutations_.len() + document_.pending_mutations() > usize(4096))
        return Err(SessionError { SessionStage::Backpressure });
    auto mutations = document_.flush_mutations(mutation_reporting_);
    if (mutations.is_err())
        return Err(SessionError { SessionStage::Update, Some(mutations.unwrap_err()) });
    for (auto &result : mutations.unwrap())
        mutations_.push(rstd::move(result));
    return Ok(empty {});
}

auto UiSession::settle_input(Size size, const FrameTiming &timing, UpdateStats &stats, const InputEvent *next_event)
    -> Result<empty, SessionError> {
    auto work = UiWorkProbes::span(document_.active_work_probes_, UiWork::SettleInput);
    auto sample_time = timing.sample_time_ns();
    SubcompositionProgress progress;
    for (unsigned iteration {}; iteration < 16;) {
        ++iteration;
        if (auto flushed = flush_mutations(); flushed.is_err())
            return Err(flushed.unwrap_err());
        auto sampled = document_.sample_animations(sample_time);
        if (sampled.is_err()) {
            SessionError e { SessionStage::Animation };
            e.animation = Some(sampled.unwrap_err());
            return Err(rstd::move(e));
        }
        auto driven = motion_.sample(timing, false);
        if (driven.is_err())
            return Err(SessionError { SessionStage::Animation });
        auto callbacks = document_.dispatch_animation_callbacks();
        if (callbacks.is_err()) {
            SessionError e { SessionStage::Animation };
            e.animation = Some(callbacks.unwrap_err());
            return Err(rstd::move(e));
        }
        CpuTimer geometry(active_timings_ ? &active_timings_->geometry : nullptr);
        auto state = state_bindings_.drain(true);
        if (state.is_err())
            return Err(SessionError { SessionStage::Update, Some(state.unwrap_err()) });
        auto composed = updates_.drain(*this);
        if (composed.is_err())
            return Err(SessionError { SessionStage::Update, Some(composed.unwrap_err()) });
        auto next = measure_input(size);
        geometry.pause();
        stats.add(document_.input_stats());
        if (active_timings_)
            active_timings_->work.add(document_.input_stats());
        if (active_timings_)
            if (auto timing = document_.last_update_timings(); timing.is_some()) {
                active_timings_->layout.add(timing->layout);
                active_timings_->collect.add(timing->collect);
            }
        if (next.is_err()) {
            auto observed = next.unwrap_err() == UiError::LayoutPending
                                ? progress.observe(document_.subcomposition_requests())
                                : Result<bool, UiError>(Ok(false));
            if (observed.is_err()) {
                (void)finish_layout_transactions(false);
                document_.report_subcomposition_limit();
                return Err(SessionError { SessionStage::Limit, Some(observed.unwrap_err()) });
            }
            auto resumed = resume_subcomposition(next.unwrap_err());
            if (resumed.is_err())
                return Err(resumed.unwrap_err());
            if (resumed.unwrap()) {
                if (observed.unwrap())
                    --iteration;
                continue;
            }
            return Err(SessionError { SessionStage::Update, Some(next.unwrap_err()) });
        }
        auto snapshot = rstd::move(next).unwrap();
        auto viewport_callbacks = document_.dispatch_viewport_callbacks(snapshot);
        if (viewport_callbacks.is_err())
            return Err(SessionError { SessionStage::Update, Some(viewport_callbacks.unwrap_err()) });
        auto geometry_callbacks = document_.dispatch_geometry_callbacks(snapshot);
        if (geometry_callbacks.is_err())
            return Err(SessionError { SessionStage::Update, Some(geometry_callbacks.unwrap_err()) });
        auto revision = snapshot.revision();
        auto synced = input_.synchronize_snapshot(rstd::move(snapshot), true);
        if (synced.is_err())
            return Err(SessionError { SessionStage::Input, {}, Some(synced.unwrap_err()) });
        auto current = [&] {
            return revision == document_.revision() && document_.pending_mutations() == usize() &&
                   !document_.pending_animation_callbacks() && !document_.pending_viewport_callbacks() &&
                   !document_.pending_geometry_callbacks() && !input_.maintenance_pending() &&
                   !state_bindings_.pending() && !motion_.pending(timing, false) && !updates_.pending();
        };
        if (current()) {
            auto revealed = settle_focus(input_.snapshot().unwrap(), iteration);
            if (revealed.is_err())
                return Err(revealed.unwrap_err());
            if (revealed.unwrap())
                continue;
            if (next_event) {
                auto hovered = settle_hover(next_event);
                if (hovered.is_err())
                    return Err(hovered.unwrap_err());
                if (hovered.unwrap() &&
                    (!current() || revealed_focus_ != input_.focus_revision() ||
                     (iteration < 12 && input_.focus_search_pending()) || input_.hover_pending(next_event)))
                    continue;
            }
            return Ok(empty {});
        }
    }
    if (document_.pending_subcompositions() != usize()) {
        document_.report_subcomposition_limit();
        return Err(SessionError { SessionStage::Limit, Some(UiError::Limit) });
    }
    return Err(SessionError { SessionStage::Limit });
}

auto UiSession::settle(Size size, const FrameTiming &timing, UpdateStats &stats, bool frame)
    -> Result<empty, SessionError> {
    auto work = UiWorkProbes::span(document_.active_work_probes_, UiWork::Settle);
    auto sample_time = timing.sample_time_ns();
    SubcompositionProgress progress;
    for (unsigned iteration {}; iteration < 16;) {
        ++iteration;
        if (auto flushed = flush_mutations(); flushed.is_err())
            return Err(flushed.unwrap_err());
        auto sampled = document_.sample_animations(sample_time);
        if (sampled.is_err()) {
            SessionError error { SessionStage::Animation };
            error.animation = Some(sampled.unwrap_err());
            return Err(rstd::move(error));
        }
        auto driven = motion_.sample(timing, frame);
        if (driven.is_err())
            return Err(SessionError { SessionStage::Animation });
        auto callbacks = document_.dispatch_animation_callbacks();
        if (callbacks.is_err()) {
            SessionError error { SessionStage::Animation };
            error.animation = Some(callbacks.unwrap_err());
            return Err(rstd::move(error));
        }
        auto state = state_bindings_.drain();
        if (state.is_err())
            return Err(SessionError { SessionStage::Update, Some(state.unwrap_err()) });
        auto state_result = state.unwrap();
        auto composed = updates_.drain(*this);
        if (composed.is_err())
            return Err(SessionError { SessionStage::Update, Some(composed.unwrap_err()) });
        auto next = measure_update(size);
        stats.add(document_.update_stats());
        if (active_timings_) {
            const auto sample = document_.last_update_timings().unwrap();
            active_timings_->update.add(sample.update);
            active_timings_->layout.add(sample.layout);
            active_timings_->paint.add(sample.paint);
            active_timings_->collect.add(sample.collect);
            active_timings_->work.add(sample.work);
        }
        if (next.is_err()) {
            auto observed = next.unwrap_err() == UiError::LayoutPending
                                ? progress.observe(document_.subcomposition_requests())
                                : Result<bool, UiError>(Ok(false));
            if (observed.is_err()) {
                (void)finish_layout_transactions(false);
                document_.report_subcomposition_limit();
                return Err(SessionError { SessionStage::Limit, Some(observed.unwrap_err()) });
            }
            auto resumed = resume_subcomposition(next.unwrap_err());
            if (resumed.is_err())
                return Err(resumed.unwrap_err());
            if (resumed.unwrap()) {
                if (observed.unwrap())
                    --iteration;
                continue;
            }
            return Err(SessionError { SessionStage::Update, Some(next.unwrap_err()) });
        }
        update_ = Some(next.unwrap());
        auto viewport_callbacks = document_.dispatch_viewport_callbacks(*update_);
        if (viewport_callbacks.is_err())
            return Err(SessionError { SessionStage::Update, Some(viewport_callbacks.unwrap_err()) });
        auto geometry_callbacks = document_.dispatch_geometry_callbacks(*update_);
        if (geometry_callbacks.is_err())
            return Err(SessionError { SessionStage::Update, Some(geometry_callbacks.unwrap_err()) });
        auto synced = input_.synchronize_snapshot(*update_, true);
        if (synced.is_err())
            return Err(SessionError { SessionStage::Input, {}, Some(synced.unwrap_err()) });
        auto current = [&] {
            return document_.frame_current(update_->revision()) && document_.pending_mutations() == usize() &&
                   !document_.pending_animation_callbacks() && !document_.pending_viewport_callbacks() &&
                   !document_.pending_geometry_callbacks() && !input_.maintenance_pending() &&
                   (!state_bindings_.pending() || state_result.groups >= usize(16)) && !motion_.pending(timing, frame) &&
                   !updates_.pending();
        };
        if (current()) {
            auto revealed = settle_focus(*update_, iteration);
            if (revealed.is_err())
                return Err(revealed.unwrap_err());
            if (revealed.unwrap())
                continue;
            auto hovered = settle_hover();
            if (hovered.is_err())
                return Err(hovered.unwrap_err());
            if (hovered.unwrap() &&
                (!current() || revealed_focus_ != input_.focus_revision() ||
                 (iteration < 12 && input_.focus_search_pending()) || input_.hover_pending()))
                continue;
            return Ok(empty {});
        }
    }
    if (document_.pending_subcompositions() != usize()) {
        document_.report_subcomposition_limit();
        return Err(SessionError { SessionStage::Limit, Some(UiError::Limit) });
    }
    return Err(SessionError { SessionStage::Limit });
}

UiSession::~UiSession() {
    close_state_ = CloseState::Closing;
    deliveries_.get()->close();
    content_inbox_.close();
    updates_.close(*this);
    document_.close_subcompositions();
#if !__is_target_os(unknown)
    tasks_ = None();
#endif
    document_.clear_phase_observations();
    document_.bindings().set_waker(None());
    state_bindings_.close();
}

auto UiSession::set_frame_waker(Option<FrameWaker> waker) -> Result<empty, SessionError> {
    if (close_state_ != CloseState::Open)
        return Err(SessionError { SessionStage::Closed });
    if (advancing_ || planning_ || !document_.can_route())
        return Err(SessionError { SessionStage::Reentrant });
    if (waker.is_some() && !waker->valid())
        waker = None();
    document_.bindings().set_waker(waker.is_some() ? Some(FrameWaker(*waker)) : None<FrameWaker>());
    state_bindings_.set_waker(waker ? Some(FrameWaker(*waker)) : None<FrameWaker>());
    deliveries_->queue->set_waker(waker ? Some(FrameWaker(*waker)) : None<FrameWaker>());
    content_inbox_.set_waker(rstd::move(waker));
    return Ok(empty {});
}

auto UiSession::content_pending() const -> bool {
    return close_state_ == CloseState::Open && !content_.is_empty() && content_inbox_.pending();
}

auto UiSession::advance(slice<InputEvent> events, FrameTiming timing, SurfaceInfo surface, DiagnosticsOptions options,
                        AdvanceScheduling scheduling)
    -> Result<AdvanceResult, SessionError> {
    if (!deliveries_->local())
        return Err(SessionError { SessionStage::Update, Some(UiError::Routing) });
    if (close_state_ != CloseState::Open)
        return Err(SessionError { SessionStage::Closed });
    if (advancing_ || planning_ || !document_.can_route())
        return Err(SessionError { SessionStage::Reentrant });
    document_.active_work_probes_ = work_probes_ ? &**work_probes_ : nullptr;
    struct ResetProbes {
        UiWorkProbes *&slot;
        ~ResetProbes() { slot = nullptr; }
    } reset_probes { document_.active_work_probes_ };
    auto work = UiWorkProbes::span(document_.active_work_probes_, UiWork::Advance);
    AdvanceTimings sample;
    sample.requested = timing;
    active_timings_ = options.timings ? &sample : nullptr;
    CpuTimer timer(active_timings_ ? &sample.advance : nullptr);
    auto inputs = begin_input_timings(events);
    active_inputs_ = inputs.is_some() ? &*inputs : nullptr;
    input_cursor_ = usize();
    auto result = advance_impl(events, timing, surface, scheduling);
    timer.pause();
    active_timings_ = nullptr;
    last_timings_ = None();
    if (options.timings) {
        sample.document = document_.session();
        sample.ui_revision = document_.revision();
        sample.render_revision = visual_.applied_revision();
    }
    if (result.is_err()) {
        auto error = result.unwrap_err();
        finish_input_timings(rstd::move(inputs), Some(error.stage), !events.is_empty());
        if (options.timings) {
            sample.error = Some(error.stage);
            sample.processed_events = error.processed_events;
            last_timings_ = Some(sample);
        }
        return Err(rstd::move(error));
    }
    finish_input_timings(rstd::move(inputs), None(), !events.is_empty());
    if (options.timings)
        last_timings_ = Some(sample);
    return result;
}

auto UiSession::advance_schedule() const -> AdvanceSchedule {
    const auto motion = motion_.schedule();
    return { motion.next_tick, document_.animations_active() || motion.continuous || continuous_frame_work() };
}

auto UiSession::needs_advance(FrameTiming timing, const SurfaceInfo &surface, bool frame) const -> bool {
    // Full-advance probes can call application code; observe motion again for visual work.
    return full_advance_pending(timing, surface) || (frame && motion_.tick_due(timing, true)) ||
           document_.frame_repaint_pending(update_->revision());
}

auto UiSession::observation_input(const SurfaceInfo &surface) const -> Option<InputSnapshot> {
    if (advancing_ || planning_ || close_state_ != CloseState::Open || !surface_ || *surface_ != surface ||
        !input_.update_ || !input_.update_->root() || document_.input_snapshot_pending(*input_.update_, surface.logical_size) ||
        document_.pending_mutations() != usize() || state_bindings_.pending() || updates_.pending() ||
        input_.pending_sync() || input_.focus_search_pending() || revealed_focus_ != input_.focus_revision())
        return None();
    return input_.snapshot();
}

auto UiSession::full_advance_pending(FrameTiming timing, const SurfaceInfo &surface) const -> bool {
    return delivery_pending() || !surface_ || *surface_ != surface || !update_ || !document_.frame_current(update_->revision()) ||
           document_.pending_mutations() != usize() || !idle_work_.is_empty() || !after_input_work_.is_empty() ||
           input_.pending_sync() || revealed_focus_ != input_.focus_revision() || input_.focus_search_pending() ||
           document_.pending_animation_callbacks() || document_.pending_geometry_callbacks() ||
           document_.pending_viewport_callbacks() || document_.animations_active() || frame_content_.active() ||
           motion_.tick_due(timing, false) || state_bindings_.pending() || updates_.pending() || content_pending() ||
           document_.binding_cleanup_pending();
}

auto UiSession::input_settle_pending(Size size, const FrameTiming &timing) const -> bool {
    return !input_.update_ || document_.input_snapshot_pending(*input_.update_, size) ||
           document_.pending_mutations() != usize() || document_.pending_animation_callbacks() ||
           document_.pending_viewport_callbacks() || document_.pending_geometry_callbacks() ||
           document_.animations_active() || motion_.pending(timing, false) || input_.maintenance_pending() ||
           input_.focus_search_.is_some() || revealed_focus_ != input_.focus_revision() ||
           state_bindings_.pending() || updates_.pending();
}

auto UiSession::settle_paint(const FrameTiming &timing, const SurfaceInfo &surface, UpdateStats &stats)
    -> Result<bool, SessionError> {
    if (needs_advance(timing, surface, false) || !motion_.tick_due(timing, true))
        return Ok(false);
    motion_paint_.clear();
    if (motion_.sample(timing, true, &motion_paint_).is_err())
        return Err(SessionError { SessionStage::Animation });
    const bool mixed = needs_advance(timing, surface, false);
    for (auto id : motion_paint_)
        if (document_.valid(id))
            if (auto invalidated = document_.invalidate_paint(id); invalidated.is_err())
                return Err(SessionError { SessionStage::Update, Some(invalidated.unwrap_err()) });
    if (mixed)
        return Ok(false);
    if (document_.sample_animations(timing.sample_time_ns()).is_err())
        return Err(SessionError { SessionStage::Animation });
    auto next = document_.update(surface.logical_size, { active_timings_ != nullptr });
    if (next.is_err())
        return Err(SessionError { SessionStage::Update, Some(next.unwrap_err()) });
    stats.add(document_.update_stats());
    if (active_timings_) {
        const auto sample = document_.last_update_timings().unwrap();
        active_timings_->update.add(sample.update);
        active_timings_->paint.add(sample.paint);
        active_timings_->collect.add(sample.collect);
        active_timings_->work.add(sample.work);
    }
    update_ = Some(next.unwrap());
    if (full_advance_pending(timing, surface) || !input_.update_ ||
        input_.update_->hit_revision() != update_->hit_revision() ||
        input_.update_->topology_revision() != update_->topology_revision() ||
        input_.update_->input_eligibility_revision() != update_->input_eligibility_revision())
        return Ok(false);
    input_.update_ = Some(InputSnapshot(*update_));
    return Ok(true);
}

auto UiSession::advance_impl(slice<InputEvent> events, FrameTiming timing, SurfaceInfo surface,
                             AdvanceScheduling scheduling)
    -> Result<AdvanceResult, SessionError> {
    usize processed {};
    auto failure = [&](SessionError error) -> Result<AdvanceResult, SessionError> {
        input_.deferred_wheel_ = None();
        error.processed_events = processed;
        return Err(rstd::move(error));
    };
    if (!surface.valid())
        return failure(SessionError { SessionStage::Surface });
    if (timing.now_ns < last_timing_.now_ns)
        return failure(SessionError { SessionStage::Timing });
    if (!surface_ || *surface_ != surface)
        input_.completed_frame_ = None();
    advancing_ = true;
    struct Guard {
        bool &flag;
        ~Guard() { flag = false; }
    } guard { advancing_ };
    auto sample_time = timing.sample_time_ns();
    timing.sample_ns = Some(rstd::cmp::max(sample_time, document_.animation_sample_time().unwrap_or(0)));
    last_timing_ = timing;
    if (auto delivered = deliveries_.get()->drain(); delivered.is_err())
        return failure(SessionError { SessionStage::Update, Some(delivered.unwrap_err()) });
    const auto idle_ready = events.is_empty() && !idle_work_.is_empty();
    UpdateStats stats;
    bool paint_only {};
    if (events.is_empty() && scheduling.frame_opportunity && scheduling.allow_paint_only) {
        auto painted = settle_paint(timing, surface, stats);
        if (painted.is_err())
            return failure(painted.unwrap_err());
        paint_only = painted.unwrap();
    }
    if (!paint_only)
        input_.begin_input_batch();
    auto settled = paint_only          ? Result<empty, SessionError>(Ok(empty {}))
                   : events.is_empty() ? settle(surface.logical_size, timing, stats, scheduling.frame_opportunity)
                                       : settle_input(surface.logical_size, timing, stats, &events[usize()]);
    if (settled.is_err())
        return failure(settled.unwrap_err());
    for (usize event_index {}; event_index < events.len();) {
        InputEvent event = events[event_index];
        auto last = event_index;
        Vec<PointerSample> history;
        while (last + usize(1) < events.len() &&
               history.len() + events[last].history.len() + events[last + usize(1)].history.len() < usize(512) &&
               !document_.pending_mutations().to_primitive() && !state_bindings_.pending() && !updates_.pending() &&
               input_.can_coalesce(events[last], events[last + usize(1)])) {
            for (const auto &sample : events[last].history)
                history.push(PointerSample(sample));
            history.push({ events[last].sample_time, events[last].position, events[last].pressure, events[last].tilt, events[last].twist });
            ++last;
        }
        if (last != event_index) {
            event = events[last];
            for (auto i = event_index; i < last; ++i)
                event.history_lost += rstd::min(events[i].history_lost, ~Serial {} - event.history_lost);
            for (const auto &sample : event.history)
                history.push(PointerSample(sample));
            event.history = history.as_slice();
        }
        auto count = last - event_index + usize(1);
        auto sample_begin = input_cursor_;
        Option<rstd::time::Instant> dispatch_started;
        if (active_inputs_) {
            while (input_cursor_ < active_inputs_->samples.len() &&
                   active_inputs_->samples[input_cursor_].index < processed + count)
                ++input_cursor_;
            if (input_cursor_ != sample_begin)
                dispatch_started = Some(rstd::time::Instant::now());
        }
        CpuTimer input_time(active_timings_ ? &active_timings_->input : nullptr);
        auto dispatched = input_.dispatch_for_session(event);
        input_time.pause();
        auto record_dispatch = [&](bool success) {
            if (!dispatch_started)
                return;
            auto finished = rstd::time::Instant::now();
            for (auto i = sample_begin; i < input_cursor_; ++i) {
                auto &sample = active_inputs_->samples[i];
                sample.dispatch_started = dispatch_started;
                sample.dispatch_finished = Some(rstd::time::Instant(finished));
                sample.dispatched = success;
                sample.coalesced = sample.index != last;
                if (sample.index == last)
                    sample.work = input_.work();
            }
        };
        processed += count;
        event_index = last + usize(1);
        if (active_timings_)
            active_timings_->processed_events = processed;
        if (dispatched.is_err()) {
            record_dispatch(false);
            return failure(SessionError { SessionStage::Input, {}, Some(dispatched.unwrap_err()) });
        }
        const bool deferred_wheel = input_.deferred_wheel_.is_some();
        if (!deferred_wheel)
            record_dispatch(true);
        const auto *next = event_index < events.len() ? &events[event_index] : nullptr;
        // Wheel continuation needs fresh geometry, but does not resolve ordinary or passive hover.
        while (input_.deferred_wheel_ || input_settle_pending(surface.logical_size, timing) ||
               (next && input_.hover_pending(next))) {
            settled = settle_input(surface.logical_size, timing, stats, input_.deferred_wheel_ ? nullptr : next);
            if (settled.is_err()) {
                if (deferred_wheel)
                    record_dispatch(false);
                return failure(settled.unwrap_err());
            }
            if (!input_.deferred_wheel_)
                break;
            CpuTimer resume_time(active_timings_ ? &active_timings_->input : nullptr);
            auto resumed = input_.resume_wheel();
            resume_time.pause();
            if (resumed.is_err()) {
                record_dispatch(false);
                return failure(SessionError { SessionStage::Input, {}, Some(resumed.unwrap_err()) });
            }
        }
        if (deferred_wheel)
            record_dispatch(true);
    }
    if (!events.is_empty()) {
        settled = settle(surface.logical_size, timing, stats, scheduling.frame_opportunity);
        if (settled.is_err())
            return failure(settled.unwrap_err());
    }
    if (!after_input_work_.is_empty()) {
        auto callbacks = rstd::exchange(after_input_work_, decltype(after_input_work_) {});
        bool changed {};
        for (auto &callback : callbacks)
            changed |= (*callback)();
        if (changed) {
            settled = settle(surface.logical_size, timing, stats, scheduling.frame_opportunity);
            if (settled.is_err())
                return failure(settled.unwrap_err());
        }
    }
    if (idle_ready) {
        auto work = idle_work_.remove(usize());
        if ((*work)()) {
            settled = settle(surface.logical_size, timing, stats, scheduling.frame_opportunity);
            if (settled.is_err())
                return failure(settled.unwrap_err());
        }
    }
    bool changed = published_ui_ != update_->revision();
    bool surface_changed = surface_.is_none() || *surface_ != surface;
    auto published = publish_update();
    if (published.is_err())
        return failure(published.unwrap_err());
    surface_ = Some(surface);
    ContentScanStats content_work;
    bool content_changed = observe_content(content_work);
    if (!idle_work_.is_empty() || !after_input_work_.is_empty() || input_.focus_search_pending())
        document_.bindings().wake();
    return Ok(AdvanceResult { update_->revision(), visual_.applied_revision(), stats, changed || surface_changed || content_changed || frame_content_.active(), processed, document_.animations_active() || motion_.active() || frame_content_.active() || document_.frame_repaint_pending(update_->revision()), delivery_pending() || state_bindings_.pending() || updates_.pending() || !idle_work_.is_empty() || !after_input_work_.is_empty() || input_.focus_search_pending(), changed ? visual_.last_build_stats() : SceneBuildStats {}, content_work, paint_only });
}

auto UiSession::publish_update() -> Result<empty, SessionError> {
    bool changed = published_ui_ != update_->revision();
    if (changed) {
        auto transaction = visual_.build(*update_, { active_timings_ != nullptr });
        if (active_timings_)
            active_timings_->build.add(visual_.last_build_timings()->build);
        if (transaction.is_err())
            return Err(SessionError { SessionStage::Publish, {}, {}, Some(transaction.unwrap_err()) });
        auto pending = Some(transaction.unwrap());
        auto enqueued = endpoint_.try_enqueue(pending);
        if (enqueued != EnqueueResult::Accepted) {
            visual_.acknowledge(ApplyEvent::Cancelled(pending->header())).unwrap();
            return Err(SessionError { SessionStage::Backpressure });
        }
        endpoint_.apply_pending({ active_timings_ != nullptr });
        if (active_timings_)
            active_timings_->apply.add(endpoint_.last_apply_timings()->apply);
        auto applied = endpoint_.poll_events();
        for (const auto &event : applied) {
            if (active_inputs_ && event.is_Applied())
                active_inputs_->batch.applied = Some(rstd::time::Instant::now());
            auto acknowledged = visual_.acknowledge(event);
            if (acknowledged.is_err())
                return Err(SessionError { SessionStage::Publish, {}, {}, Some(acknowledged.unwrap_err()) });
            if (event.is_Rejected())
                return Err(SessionError { SessionStage::Apply, {}, {}, {}, Some(ApplyError(event.as_Rejected().error)) });
            if (event.is_Cancelled())
                return Err(SessionError { SessionStage::Closed });
        }
        published_ui_ = update_->revision();
    }
    return Ok(empty {});
}

auto UiSession::plan_frame(FrameClipPolicy clip_policy, Vec<FrameDraw> overlay) -> Result<FramePlan, FrameError> {
    return plan_frame_impl(clip_policy, overlay.deref_mut());
}

auto UiSession::plan_frame_impl(FrameClipPolicy clip_policy, mut_ref<FrameDraw[]> overlay) -> Result<FramePlan, FrameError> {
    if (close_state_ != CloseState::Open || surface_.is_none())
        return Err(FrameError::InvalidSurface);
    if (advancing_ || planning_ || !document_.can_route())
        return Err(FrameError::InvalidContent);
    if (frame_id_ == ~Serial {})
        return Err(FrameError::Limit);
    planning_ = true;
    struct Guard {
        bool &value;
        ~Guard() { value = false; }
    } guard { planning_ };
    auto timing = last_timing_;
    timing.sample_ns = update_->animation_sample_time();
    if (timing.sample_ns.is_none())
        return Err(FrameError::InvalidContent);
    auto refresh = [&]() -> Result<const UiUpdate *, FrameError> {
        if (!document_.frame_current(update_->revision()) || document_.pending_mutations() != usize() ||
            input_.hover_pending()) {
            UpdateStats stats;
            auto settled = settle(surface_->logical_size, timing, stats);
            if (settled.is_err())
                return Err(FrameError::InvalidContent);
        }
        return Ok(&*update_);
    };
    auto initial = refresh();
    if (initial.is_err())
        return Err(initial.unwrap_err());
    auto layout = update_->layout_revision();
    auto prepared = frame_content_.prepare(refresh, *surface_);
    if (prepared.is_err())
        return Err(prepared.unwrap_err());
    auto refreshed = refresh();
    if (refreshed.is_err())
        return Err(refreshed.unwrap_err());
    if (layout != update_->layout_revision())
        return Err(FrameError::InvalidContent);
    auto published = publish_update();
    if (published.is_err())
        return Err(FrameError::InvalidContent);
    ContentScanStats content_work;
    observe_content(content_work);
    Vec<FrameDraw> draws;
    auto recorded = frame_content_.record_overlays(*update_, *surface_, draws);
    if (recorded.is_err())
        return Err(recorded.unwrap_err());
    if (!document_.frame_current(update_->revision()) || document_.pending_mutations() != usize())
        return Err(FrameError::InvalidContent);
    return planner_.build_with_overlays(endpoint_.scene(), *surface_, ++frame_id_, clip_policy, draws.deref_mut(), overlay);
}

auto UiSession::plan_ui_frame(FrameClipPolicy clip_policy, Vec<FrameDraw> overlay) -> Result<UiFrame, FrameError> {
    return plan_ui_frame_impl(clip_policy, overlay.deref_mut());
}

auto UiSession::plan_ui_frame_with_overlay(FrameClipPolicy clip_policy, MemoryVector<FrameDraw> overlay)
    -> Result<UiFrame, FrameError> {
    return plan_ui_frame_impl(clip_policy, overlay.deref_mut());
}

auto UiSession::plan_ui_frame_impl(FrameClipPolicy clip_policy, mut_ref<FrameDraw[]> overlay) -> Result<UiFrame, FrameError> {
    auto plan = plan_frame_impl(clip_policy, overlay);
    if (plan.is_err())
        return Err(plan.unwrap_err());
    auto frame = visual_.frame(rstd::move(*plan));
    if (frame.is_err())
        return Err(FrameError::InvalidContent);
    return Ok(rstd::move(*frame));
}

auto UiSession::complete_frame(UiFrame frame) -> Result<bool, FrameError> {
    if (close_state_ != CloseState::Open)
        return Ok(false);
    if (advancing_ || planning_ || !document_.can_route())
        return Err(FrameError::InvalidContent);
    if (frame.update().document() != document_.session() || frame.identity().scene_session != render_session_)
        return Err(FrameError::InvalidContent);
    if (!surface_ || frame.surface() != *surface_ || frame.identity().id <= input_.completed_frame_id_)
        return Ok(false);
    input_.completed_frame_id_ = frame.identity().id;
    input_.completed_frame_ = Some(rstd::move(frame));
    return Ok(true);
}

auto UiSession::close() -> Result<empty, SessionError> {
    if (!deliveries_->local())
        return Err(SessionError { SessionStage::Update, Some(UiError::Routing) });
    if (close_state_ == CloseState::Closed)
        return Ok(empty {});
    if (close_state_ == CloseState::Closing || advancing_ || planning_ || !document_.can_route())
        return Err(SessionError { SessionStage::Reentrant });
    close_state_ = CloseState::Closing;
    deliveries_.get()->close();
    after_input_work_.clear();
    content_inbox_.close();
    updates_.close(*this);
    document_.close_subcompositions();
#if !__is_target_os(unknown)
    tasks_ = None();
#endif
    state_bindings_.close();
    motion_.close();
    frame_content_.close();
    auto animations = document_.close_animations();
    if (animations.is_err()) {
        close_state_ = CloseState::Interrupted;
        SessionError error { SessionStage::Animation };
        error.animation = Some(animations.unwrap_err());
        return Err(rstd::move(error));
    }
    auto result = input_.close();
    if (result.is_err()) {
        close_state_ = CloseState::Interrupted;
        return Err(SessionError { SessionStage::Input, {}, Some(result.unwrap_err()) });
    }
    for (auto &mutation : document_.cancel_mutations().unwrap())
        mutations_.push(rstd::move(mutation));
    document_.clear_phase_observations();
    document_.bindings().close();
    endpoint_.close();
    planner_.clear_retained();
    content_.clear();
    content_update_ = None();
    close_state_ = CloseState::Closed;
    last_timings_ = None();
    last_inputs_ = None();
    applied_inputs_ = None();
    return Ok(empty {});
}
} // namespace vui
