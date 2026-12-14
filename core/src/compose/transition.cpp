module vui.compose;
import :transition;
import :compiler;
import :lifecycle;
import rstd.log;
using namespace rstd::prelude;
using namespace rstd::literals;
using namespace rstd::literals;
using rstd::rc::Rc;

namespace vui::compose::detail {
namespace {
template <class T>
auto copy_some(const Option<T> &value) -> Option<T> { return value ? Some(T(*value)) : None(); }

enum class PlaybackPhase { Timed,
                           Seeking,
                           AwaitingCommit,
                           Cancelling,
                           Committing };

struct PageLayer {
    Key key;
    Content content;
};

struct GhostPaint {
    Key source;
    Option<PaintedSubtree> paint;
    Option<UiError> capture_error;
    Option<Size> size;
    Option<UiId> root;
    Option<LayerPose> pose;
};

struct Segment {
    Serial id;
    PageLayer from, to;
    TransitionSpec visual;
    OptionalAction<void(const ContentTransitionEvent &)> on_end;
    Serial duration {};
    Option<Serial> preview;
    SpringSpec settle;
    Rc<GhostPaint> ghost;
    SizeTransform size_transform;
    Option<Size> initial_size;
    OptionalAction<Serial(Size, Size)> duration_for_size {};

    auto clone() const -> Segment {
        return { id, from, to, visual, on_end, duration, preview, settle, ghost, size_transform, initial_size, duration_for_size };
    }
};

struct SegmentPlan {
    PageLayer current;
    Option<Segment> pair;
    PlaybackPhase phase { PlaybackPhase::Timed };

    auto clone() const -> SegmentPlan { return { current, pair ? Some(pair->clone()) : None<Segment>(), phase }; }
};

struct PendingSeek {
    Serial id;
    Scalar progress {}, velocity {};
    bool committing {};
};

auto unit(Scalar value) -> Scalar { return rstd::cmp::min(Scalar(1), rstd::cmp::max(Scalar(0), value)); }

auto resume_pose(LayerPose pose, LayerPose initial, LayerPose target, LayerPose previous, Scalar progress) -> LayerPose {
    // Opacity and spatial motion can have different delays and finish before the overall transition.
    const auto resume = [progress](Scalar value, Scalar start, Scalar end, Scalar old) {
        const auto remaining = start == end ? 1 - progress : unit((value - end) / (start - end));
        return value + (old - start) * remaining;
    };
    const auto &p = pose.transform;
    const auto &i = initial.transform;
    const auto &t = target.transform;
    const auto &o = previous.transform;
    return { { resume(p.a, i.a, t.a, o.a), resume(p.b, i.b, t.b, o.b),
               resume(p.c, i.c, t.c, o.c), resume(p.d, i.d, t.d, o.d),
               resume(p.tx, i.tx, t.tx, o.tx), resume(p.ty, i.ty, t.ty, o.ty) },
             resume(pose.opacity, initial.opacity, target.opacity, previous.opacity) };
}

auto valid(const TransitionFrame &frame) -> bool {
    return frame.incoming.transform.valid() && frame.outgoing.transform.valid() && finite(frame.incoming.opacity) &&
           finite(frame.outgoing.opacity);
}

struct TransitionLayerLayout {
    auto operator==(const TransitionLayerLayout &) const -> bool = default;

    auto measure(LayoutMeasureContext &context, LayoutConstraints constraints) -> Result<Size, UiError> {
        Size size;
        for (usize i {}; i < context.child_count(); ++i) {
            // A presentation layer must not loosen constraints needed by subcomposition.
            auto desired = context.measure_child(i, constraints);
            if (!desired)
                return Err(desired.unwrap_err());
            size.width = rstd::cmp::max(size.width, desired->width);
            size.height = rstd::cmp::max(size.height, desired->height);
        }
        return Ok(size);
    }

    auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
        for (usize i {}; i < context.child_count(); ++i) {
            auto placed = context.arrange_child(i, { 0, 0, size.width, size.height });
            if (!placed)
                return placed;
        }
        return Ok(empty {});
    }

    auto prepare(PrepareContext &context, Option<UiId> previous, NodeStyle style) -> ComposeResult<UiNodeRef> {
        return Ok(context.layout_adapter(previous, style, *this));
    }
};

constexpr auto transition_log = rstd::log::Target { "vui.compose.transition"_str };

auto capture_failure(Option<UiError> error) -> ref<str> {
    if (!error)
        return "no published frame"_str;
    switch (*error) {
    case UiError::InvalidId: return "outgoing node missing from published frame"_str;
    case UiError::LayoutPending: return "layout or recording incomplete"_str;
    case UiError::InvalidValue: return "live content cannot be replayed"_str;
    case UiError::Limit: return "invalid snapshot node count"_str;
    default: return "snapshot capture failed"_str;
    }
}

struct SnapshotElement {
    Rc<GhostPaint> ghost;

    auto prepare(PrepareContext &context, Option<UiId> previous, NodeStyle style) -> ComposeResult<UiNodeRef> {
        const auto node =
            previous ? context.edit().existing(*previous) : context.edit().create(LayoutKind::Stack, style);
        context.owns_children();
        context.style(node, style);
        auto target = context.target();
        context.on_mount([target, ghost = ghost](CommittedContext &committed) mutable -> ComposeResult<EffectLease> {
            auto id = target.id();
            if (id.is_err())
                return Err(id.unwrap_err());
            if (auto paint = rstd::exchange(ghost.get()->paint, None<PaintedSubtree>()); paint) {
                auto &document = committed.session().document();
                auto result = document.append_painted_subtree(id.unwrap(), rstd::move(*paint));
                if (result)
                    ghost.get()->root = Some(result.unwrap());
                else
                    rstd::log::warn(transition_log, "AnimatedContent skipping exit snapshot key={} stage=mount ui={}",
                                    ghost->source.label().as_str(), unsigned(result.unwrap_err()));
            } else if (!ghost->root) {
                rstd::log::warn(transition_log, "AnimatedContent skipping exit snapshot key={} stage=capture reason={}",
                                ghost->source.label().as_str(), capture_failure(ghost->capture_error));
            }
            return Ok(EffectLease {});
        });
        return Ok(node);
    }
};

auto snapshot(const UiUpdate *published, UiId node, const Key &source, Option<Size> size,
              Option<LayerPose> pose) -> Rc<GhostPaint> {
    // Even an unavailable frame must not remount the retired page and its effects.
    auto ghost = rstd::rc::make_rc<GhostPaint>(Key(source));
    if (!published)
        return ghost;
    auto captured = published->capture_painted_subtree(node, PaintRoot::Local);
    if (!captured) {
        ghost.get()->capture_error = Some(captured.unwrap_err());
        return ghost;
    }
    if (!size) {
        const auto &slot = *published->get(node)->layout_slot;
        size = Some(Size { slot.width, slot.height });
    }
    ghost.get()->paint = Some(captured.unwrap());
    ghost.get()->size = size;
    ghost.get()->pose = pose;
    return ghost;
}
} // namespace

struct TransitionPlayback::State {
    const Serial identity { new_session() };
    UiSession *session {};
    UiId owner, primary, incoming, outgoing;
    Option<PageLayer> current;
    Option<Segment> run;
    Option<PendingSeek> pending;
    Option<Serial> served_preview;
    Option<AnimationEndReason> terminal;
    Option<compose::State<Serial>> restage;
    Option<MotionRegistration> driver;
    PresentationLease lease;
    PlaybackPhase phase { PlaybackPhase::Timed };
    Option<Serial> start;
    Serial duration {};
    Scalar progress {}, sampled_progress {}, velocity {};
    Option<LayerPose> resume_from, resume_to;
    Option<TransitionFrame> first, final_pose, presented;
    Option<Size> presented_size;
    struct LayerSizes {
        Size incoming, outgoing;
    };
    Option<LayerSizes> layers;

    auto primary_incoming() const -> bool {
        return phase == PlaybackPhase::Timed || phase == PlaybackPhase::Committing;
    }

    void wake() {
        if (session && driver)
            (void)session->motion().request(driver->id);
    }

    void release() {
        if (lease.id() && session &&
            session->document().release_presentation(lease, LeaseEndPolicy::RestoreBase).is_err()) {
            // One sibling may already have been retired by the successful composition commit.
            lease.revoke();
            PresentationBatch reset;
            auto &document = session->document();
            for (auto id : { incoming, outgoing }) {
                if (!document.valid(id))
                    continue;
                reset.transform(id, {});
                reset.opacity(id, 1);
            }
            (void)document.set_presentation(reset);
        }
        lease = {};
    }

    auto finish(AnimationEndReason reason) -> Option<ContentTransitionEvent> {
        if (!run)
            return None();
        release();
        auto segment = rstd::exchange(run, None<Segment>());
        terminal = None();
        if (segment->preview && pending && pending->id == *segment->preview)
            pending = None();
        return Some(ContentTransitionEvent { rstd::move(segment->from.key), rstd::move(segment->to.key), reason });
    }

    void close() {
        const auto callback = run ? rstd::move(run->on_end) : OptionalAction<void(const ContentTransitionEvent &)> {};
        auto event = finish(terminal.unwrap_or(AnimationEndReason::TargetDetached));
        driver = None();
        restage = None();
        current = None();
        pending = None();
        served_preview = None();
        presented_size = None();
        layers = None();
        session = nullptr;
        progress = 0;
        sampled_progress = 0;
        if (callback && event)
            (*callback)(*event);
    }

    auto stop(AnimationEndReason reason) -> Result<MotionStatus, MotionError> {
        terminal = Some(reason);
        if (restage)
            (void)restage->update([](Serial value) {
                return value + 1;
            });
        return Ok(MotionStatus::Idle);
    }

    auto sample(MotionContext &context, FrameTiming timing) -> Result<MotionStatus, MotionError> {
        if (!run || !session || terminal)
            return Ok(MotionStatus::Idle);
        // Even an idle seek is frame-driven, and is only resampled by the next explicit request.
        (void)context.request_frame();
        auto &document = session->document();
        if (!document.valid(incoming) || !document.valid(outgoing))
            return stop(AnimationEndReason::TargetDetached);
        // Another driver can invalidate document layout earlier in this same frame.
        if (!layers)
            return Ok(MotionStatus::Running);
        const auto now = timing.sample_time_ns();
        if (!start) {
            start = Some(Serial(now));
            duration = run->duration_for_size ? (*run->duration_for_size)(layers->incoming, layers->outgoing)
                                              : run->duration;
        }
        const auto elapsed = now >= *start ? now - *start : 0;
        auto position = progress;
        bool done {};
        if (phase == PlaybackPhase::Timed) {
            done = elapsed >= duration;
            position = done ? 1 : Scalar(elapsed) / Scalar(duration);
        } else if (phase == PlaybackPhase::Cancelling || phase == PlaybackPhase::Committing) {
            const Scalar goal = phase == PlaybackPhase::Cancelling ? 0 : 1;
            auto spring = run->settle.make({ progress, velocity }, goal);
            if (spring.valid()) {
                auto value = spring.sample(elapsed);
                done = spring.settled(value) || elapsed >= 5'000'000'000;
                position = done ? goal : value.value;
            } else {
                done = true;
                position = goal;
            }
        }
        if (!lease.active()) {
            PropertyKey keys[] = { { incoming, PresentationProperty::Transform },
                                   { incoming, PresentationProperty::Opacity },
                                   { outgoing, PresentationProperty::Transform },
                                   { outgoing, PresentationProperty::Opacity } };
            auto acquired = document.take_over(slice<PropertyKey>::from_array(keys), TakeoverPolicy::RejectOccupied);
            if (acquired.is_err())
                return stop(AnimationEndReason::Cancelled);
            lease = acquired.unwrap();
        }
        if ((resume_from || resume_to) && !final_pose)
            final_pose = Some(run->visual.sample({ 1, layers->incoming, layers->outgoing, duration }));
        auto frame = run->visual.sample({ unit(position), layers->incoming, layers->outgoing, duration });
        if (resume_from || resume_to) {
            if (!first)
                first = Some(TransitionFrame(frame));
            if (resume_from)
                frame.outgoing = resume_pose(frame.outgoing, first->outgoing, final_pose->outgoing, *resume_from, unit(position));
            if (resume_to)
                frame.incoming = resume_pose(frame.incoming, first->incoming, final_pose->incoming, *resume_to, unit(position));
        }
        if (!valid(frame))
            return stop(AnimationEndReason::Cancelled);
        PresentationBatch batch;
        batch.transform(incoming, frame.incoming.transform);
        batch.opacity(incoming, unit(frame.incoming.opacity));
        batch.transform(outgoing, frame.outgoing.transform);
        batch.opacity(outgoing, unit(frame.outgoing.opacity));
        if (context.write(lease, batch).is_err())
            return stop(AnimationEndReason::TargetDetached);
        presented = Some(frame);
        const auto last = sampled_progress;
        sampled_progress = unit(position);
        if (run->size_transform.sample && last != sampled_progress && document.invalidate_layout(owner).is_err())
            return stop(AnimationEndReason::TargetDetached);
        if (done) {
            return stop(phase == PlaybackPhase::Cancelling ? AnimationEndReason::Cancelled
                                                           : AnimationEndReason::Finished);
        }
        return Ok(phase == PlaybackPhase::Seeking || phase == PlaybackPhase::AwaitingCommit ? MotionStatus::Idle
                                                                                            : MotionStatus::Running);
    }

    auto current_pose(const Key &key) const -> Option<LayerPose> {
        if (!run || !presented)
            return None();
        if (run->to.key == key)
            return Some(LayerPose(presented->incoming));
        if ((run->ghost ? run->ghost->source : run->from.key) == key)
            return Some(LayerPose(presented->outgoing));
        return None();
    }
};

TransitionPlayback::TransitionPlayback() : state_(rstd::rc::make_rc<State>()) {}
TransitionPlayback::~TransitionPlayback() = default;

auto TransitionPlayback::expect_preview(Serial request_id) -> bool {
    auto &state = *state_.get();
    if (!request_id || state.served_preview == Some(Serial(request_id)))
        return false;
    state.pending = Some(PendingSeek { request_id });
    return true;
}

auto TransitionPlayback::seek(Scalar progress) -> bool {
    auto &state = *state_.get();
    if (!finite(progress))
        return false;
    if (state.pending && (!state.run || state.run->preview != Some(Serial(state.pending->id)))) {
        if (state.pending->committing)
            return false;
        state.pending->progress = unit(progress);
        return true;
    }
    if (!state.run || state.terminal || state.phase != PlaybackPhase::Seeking)
        return false;
    const auto value = unit(progress);
    if (state.progress != value) {
        state.progress = value;
        state.wake();
    }
    return true;
}

auto TransitionPlayback::cancel(Scalar velocity) -> bool {
    auto &state = *state_.get();
    if (state.pending && (!state.run || state.run->preview != Some(Serial(state.pending->id)))) {
        // A cancelled request must not mount later even if its argument is still being published.
        state.served_preview = Some(Serial(state.pending->id));
        state.pending = None();
        return true;
    }
    if (!state.run || state.terminal ||
        (state.phase != PlaybackPhase::Seeking && state.phase != PlaybackPhase::AwaitingCommit))
        return false;
    state.phase = PlaybackPhase::Cancelling;
    state.velocity = finite(velocity) ? velocity : 0;
    state.start = None();
    state.wake();
    return true;
}

auto TransitionPlayback::commit(Scalar velocity) -> bool {
    auto &state = *state_.get();
    if (!finite(velocity))
        return false;
    if (state.pending && (!state.run || state.run->preview != Some(Serial(state.pending->id)))) {
        if (state.pending->committing)
            return false;
        state.pending->committing = true;
        state.pending->velocity = velocity;
        return true;
    }
    if (!state.run || state.terminal || state.phase != PlaybackPhase::Seeking)
        return false;
    state.phase = PlaybackPhase::AwaitingCommit;
    state.velocity = velocity;
    return true;
}

auto TransitionPlayback::progress() const -> Scalar {
    const auto &state = *state_;
    if (state.pending)
        return state.pending->progress;
    return state.phase == PlaybackPhase::Seeking || state.phase == PlaybackPhase::AwaitingCommit
               ? state.progress
               : state.sampled_progress;
}

auto TransitionPlayback::preview_active(Serial request_id) const -> bool {
    return state_->run && state_->run->preview == Some(Serial(request_id));
}

auto TransitionPlayback::presents_outgoing(const Key &key) const -> bool {
    return state_->run && state_->run->from.key == key;
}

struct TransitionHost {
    using State = TransitionPlayback::State;
    struct Layers {
        UiId primary, peer;
    };
    Rc<State> state;
    SegmentPlan plan;
    compose::State<Serial> invalidation;

    struct TransitionLayout {
        usize visible;
        Rc<State> state;

        auto resizing() const -> bool {
            return visible == usize(2) && state->run && state->run->size_transform.sample;
        }

        auto measure(LayoutMeasureContext &context, LayoutConstraints constraints) -> Result<Size, UiError> {
            auto primary = context.measure_child(usize(), constraints);
            if (primary.is_err())
                return Err(primary.unwrap_err());
            Size peer {};
            if (visible == usize(2)) {
                auto desired = context.measure_child(usize(1), constraints);
                if (desired.is_err())
                    return Err(desired.unwrap_err());
                peer = *desired;
            }
            for (auto i = visible; i < context.child_count(); ++i) {
                auto skipped = context.skip_hidden_child(i);
                if (skipped.is_err())
                    return Err(skipped.unwrap_err());
            }
            if (context.measuring_intrinsics() || !resizing())
                return primary;
            const auto &run = *state->run;
            const auto incoming = state->primary_incoming() ? *primary : peer;
            const auto outgoing = state->primary_incoming() ? peer : *primary;
            const auto initial = run.initial_size ? *run.initial_size : outgoing;
            auto size =
                (*run.size_transform.sample)({ state->sampled_progress, initial, incoming, run.preview.is_some() });
            if (!size.valid())
                return Err(UiError::InvalidValue);
            size.width = rstd::cmp::max(constraints.min_width,
                                        rstd::cmp::min(size.width, constraints.max_width.unwrap_or(size.width)));
            size.height = rstd::cmp::max(constraints.min_height,
                                         rstd::cmp::min(size.height, constraints.max_height.unwrap_or(size.height)));
            return Ok(size);
        }

        auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
            const auto transform_size = resizing();
            const Size *frozen = nullptr;
            if (visible == usize(2) && state->run && state->run->ghost && state->run->ghost->size)
                frozen = &*state->run->ghost->size;
            if ((transform_size || (frozen && *frozen != size)) && state->run->size_transform.clip) {
                auto clipped = context.set_clip({ true, { 0, 0, size.width, size.height }, 0 });
                if (clipped.is_err())
                    return clipped;
            }
            State::LayerSizes layers;
            const auto incoming_index = state->primary_incoming() ? usize() : usize(1);
            for (usize i {}; i < visible; ++i) {
                auto &extent = i == incoming_index ? layers.incoming : layers.outgoing;
                extent = size;
                if (i == usize(1) && frozen) {
                    extent = *frozen;
                } else if (transform_size) {
                    // Keep the page at its measured size while the container reveals it.
                    auto desired = context.desired_child(i);
                    if (desired.is_err())
                        return Err(desired.unwrap_err());
                    extent = *desired;
                }
                auto placed = context.arrange_child(i, { 0, 0, extent.width, extent.height });
                if (placed.is_err())
                    return placed;
            }
            for (auto i = visible; i < context.child_count(); ++i) {
                auto skipped = context.skip_hidden_child(i);
                if (skipped.is_err())
                    return skipped;
            }
            state.get()->presented_size = Some(size);
            const bool ready = visible == usize(2) && !state->layers;
            state.get()->layers = visible == usize(2) ? Some(layers) : None<State::LayerSizes>();
            // A composition can mount after motion was sampled for this frame.
            if (ready)
                state.get()->wake();
            return Ok(empty {});
        }
    };

    auto operator==(const TransitionHost &other) const -> bool {
        if (state.get() != other.state.get() || plan.pair.is_some() != other.plan.pair.is_some())
            return false;
        if (!plan.pair)
            return true;
        return plan.pair->id == other.plan.pair->id && plan.phase == other.plan.phase;
    }

    static auto project(UiSession &session, const State &state, PageLayer target, const AnimatedContentOptions &options,
                        const Option<TransitionPreview> &preview, const Vec<ParkedTransitionLayer> &parked,
                        bool allow_preview_handoff) -> SegmentPlan {
        SegmentPlan next { rstd::move(target), {} };
        if (!state.current)
            return next;
        const auto changed = state.current->key != next.current.key;
        const auto running = state.run && !state.terminal;
        if (changed) {
            if (allow_preview_handoff && running && state.phase == PlaybackPhase::AwaitingCommit &&
                state.run->to.key == next.current.key) {
                next.phase = PlaybackPhase::Committing;
                next.pair = Some(state.run->clone());
                next.pair->to = next.current;
            } else if (options.transition && options.transition->enabled()) {
                const auto &transition = *options.transition;
                auto peer = *state.current;
                Rc<GhostPaint> ghost;
                bool keep {};
                for (const auto &layer : parked)
                    keep |= layer.key == peer.key;
                if (!keep && transition.visual.exit_rendering == ExitRendering::SnapshotIfPossible) {
                    const auto *published = session.visual_update();
                    // During a fade-through the previous exit may still be the only visible layer.
                    // Capture its painted root directly so repeated interruptions never nest snapshots.
                    if (running && state.run->ghost && state.run->ghost->root && state.presented &&
                        state.run->ghost->source != next.current.key &&
                        state.presented->outgoing.opacity > state.presented->incoming.opacity) {
                        const auto &previous = *state.run->ghost;
                        ghost = snapshot(published, *previous.root, previous.source, previous.size,
                                         Some(LayerPose(state.presented->outgoing)));
                    } else {
                        ghost = snapshot(published, state.primary, peer.key, {}, state.current_pose(peer.key));
                    }
                }
                next.pair = Some(Segment { new_session(),
                                           rstd::move(peer),
                                           next.current,
                                           transition.visual,
                                           options.on_end,
                                           transition.duration_ns,
                                           {},
                                           {},
                                           rstd::move(ghost),
                                           options.size_transform,
                                           state.presented_size,
                                           transition.duration_for_size });
            }
            return next;
        }

        const bool requested = preview && preview->target != next.current.key;
        if (requested && state.served_preview != Some(Serial(preview->request_id))) {
            const auto prepared = state.pending && state.pending->id == preview->request_id;
            next.phase = prepared && state.pending->committing ? PlaybackPhase::AwaitingCommit : PlaybackPhase::Seeking;
            next.pair = Some(Segment { new_session(),
                                       next.current,
                                       { preview->target, preview->content },
                                       preview->transition.visual,
                                       options.on_end,
                                       0,
                                       Some(Serial(preview->request_id)),
                                       preview->transition.settle,
                                       {},
                                       options.size_transform,
                                       state.presented_size });
        } else if (running) {
            const auto old_phase = state.phase;
            const auto matched = requested && state.run->preview == Some(Serial(preview->request_id)) &&
                                 state.run->to.key == preview->target;
            if (old_phase != PlaybackPhase::Timed && old_phase != PlaybackPhase::Committing &&
                old_phase != PlaybackPhase::Cancelling && !matched)
                return next;
            next.phase = old_phase;
            next.pair = Some(state.run->clone());
            if (old_phase == PlaybackPhase::Timed || old_phase == PlaybackPhase::Committing)
                next.pair->to = next.current;
            else {
                next.pair->from = next.current;
                if (matched)
                    next.pair->to.content = preview->content;
            }
        }
        return next;
    }

    static auto layer(PageLayer page, TransitionLayerRole role, Scalar z, Rc<GhostPaint> ghost,
                      const OptionalAction<TransitionLayerResolver::Signature> &resolve, rstd::source_location source) -> Element {
        const auto live = role == TransitionLayerRole::Current;
        const auto visible = role != TransitionLayerRole::Parked;
        if (!ghost && resolve) {
            if (auto replacement = (*resolve)(page.key, role))
                page.content = rstd::move(*replacement);
        }
        auto child = ghost ? element(SnapshotElement { rstd::move(ghost) }, {}, source) : page.content.compose(page.key);
        auto node = element(TransitionLayerLayout {}, elements({ rstd::move(child) }), source)
                        .key(rstd::move(page.key))
                        .style(NodeStyle { .layout = { .horizontal = Alignment::Stretch, .vertical = Alignment::Stretch },
                                           .visible = visible,
                                           .hit_test_visible = live,
                                           .enabled = live,
                                           .hit_self = false,
                                           .z_index = z });
        if (!live && visible)
            return with_semantics(rstd::move(node), SemanticsProperties { .exclude_subtree = true });
        return node;
    }

    static auto compose(CompositionContext &context, const Key &target, const Content &content,
                        const AnimatedContentOptions &options, const Option<TransitionPreview> &preview,
                        const Rc<TransitionPlayback> &playback, const Vec<ParkedTransitionLayer> &parked,
                        const OptionalAction<TransitionLayerResolver::Signature> &resolve, bool allow_preview_handoff,
                        rstd::source_location source) -> Element {
        auto invalidation = require(context.state<Serial>(Key { 2 }, 0), source);
        (void)require(context.read(invalidation.value()), source);
        auto state = playback->state_.clone();
        auto next =
            project(context.session(), *state, { target, content }, options, preview, parked, allow_preview_handoff);
        const auto committed = next.phase == PlaybackPhase::Timed || next.phase == PlaybackPhase::Committing;
        const auto above = next.pair && next.pair->visual.order == LayerOrder::IncomingAbove;
        const auto primary_z = next.pair && above == committed ? Scalar(1) : Scalar(0);
        const auto role = !next.pair  ? TransitionLayerRole::Current
                          : committed ? TransitionLayerRole::Incoming
                                      : TransitionLayerRole::Outgoing;
        Vec<Element> layers;
        layers.push(layer(next.current, role, primary_z, {}, resolve, source));
        if (next.pair) {
            auto &peer = committed ? next.pair->from : next.pair->to;
            auto peer_role = committed ? TransitionLayerRole::Outgoing : TransitionLayerRole::Preview;
            layers.push(layer(peer, peer_role, 1 - primary_z, next.pair->ghost, resolve, source));
        }
        for (const auto &entry : parked) {
            const auto *peer = next.pair ? &(committed ? next.pair->from.key : next.pair->to.key) : nullptr;
            if (entry.key != target && (!peer || *peer != entry.key))
                layers.push(layer({ entry.key, entry.content }, TransitionLayerRole::Parked, 0, {}, resolve, source));
        }
        const auto identity = state->identity;
        return element(TransitionHost { rstd::move(state), rstd::move(next), rstd::move(invalidation) },
                       rstd::move(layers),
                       source)
            .key(Key { identity })
            .style(NodeStyle { .layout = { .horizontal = Alignment::Stretch, .vertical = Alignment::Stretch },
                               .hit_self = false });
    }

    auto prepare(PrepareContext &context, Option<UiId> previous, NodeStyle style) -> ComposeResult<UiNodeRef> {
        const auto node =
            previous ? context.edit().existing(*previous) : context.edit().create(LayoutKind::Custom, style);
        context.style(node, style);
        if (!previous || !context.same_adapter(*this))
            context.edit().layout(node, TransitionLayout { usize(plan.pair ? 2 : 1), state });
        auto target = context.target();
        auto ids = rstd::rc::make_rc<Layers>();
        context.on_prepared(
            [ids, node, paired = plan.pair.is_some()](UiDocument::PreparedEdit &edit) mutable -> ComposeResult<empty> {
                auto children = edit.children(node);
                if (children.len() < usize(paired ? 2 : 1))
                    return Err(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)));
                ids.get()->primary = children[usize()];
                if (paired)
                    ids.get()->peer = children[usize(1)];
                return Ok(empty {});
            });
        context.on_commit([state = state, target, ids, plan = plan.clone(), invalidation = invalidation](CommittedContext &committed) mutable -> ComposeResult<empty> {
            auto root = target.id();
            if (root.is_err())
                return Err(root.unwrap_err());
            const auto id = root.unwrap();
            if (state->session && (state->session != &committed.session() || state->owner != id))
                return Err(ComposeError(ComposeStage::Effect, Some(UiError::PropertyOwned)));
            auto &value = *state.get();
            value.session = &committed.session();
            value.owner = id;
            value.restage = Some(rstd::move(invalidation));
            const bool changed = value.run.is_some() != plan.pair.is_some() ||
                                 (value.run && plan.pair && value.run->id != plan.pair->id);
            Option<ContentTransitionEvent> event;
            OptionalAction<void(const ContentTransitionEvent &)> callback;
            if (changed) {
                value.resume_from = None();
                value.resume_to = None();
            }
            if (changed && value.run) {
                if (plan.pair) {
                    value.resume_from = plan.pair->ghost ? plan.pair->ghost->pose : value.current_pose(plan.pair->from.key);
                    value.resume_to = value.current_pose(plan.pair->to.key);
                }
                auto reason =
                    value.run->preview && value.current && value.current->key == plan.current.key && !plan.pair
                        ? AnimationEndReason::Cancelled
                        : AnimationEndReason::Replaced;
                callback = rstd::move(value.run->on_end);
                event = value.finish(value.terminal.unwrap_or(reason));
            }
            const bool settling =
                !changed && value.phase == PlaybackPhase::AwaitingCommit && plan.phase == PlaybackPhase::Committing;
            value.current = Some(rstd::move(plan.current));
            value.primary = ids->primary;
            value.run = rstd::move(plan.pair);
            value.phase = plan.phase;
            if (value.run) {
                const bool primary_incoming = value.primary_incoming();
                value.incoming = primary_incoming ? ids->primary : ids->peer;
                value.outgoing = primary_incoming ? ids->peer : ids->primary;
                if (changed) {
                    value.layers = None();
                    value.first = None();
                    value.final_pose = None();
                    value.presented = None();
                    value.progress = value.sampled_progress = value.velocity = 0;
                    if (value.run->preview) {
                        value.served_preview = value.run->preview;
                        if (value.pending && value.pending->id == *value.run->preview) {
                            value.progress = value.sampled_progress = value.pending->progress;
                            value.velocity = value.pending->velocity;
                            value.pending = None();
                        }
                    }
                }
                if (!value.driver) {
                    auto bound = value.session->motion().bind(state.downgrade());
                    if (bound.is_ok())
                        value.driver = Some(bound.unwrap());
                    else
                        (void)value.stop(AnimationEndReason::Cancelled);
                }
                if (changed || settling) {
                    value.start = None();
                    value.wake();
                }
            } else {
                value.progress = value.sampled_progress = 0;
            }
            if (callback && event)
                (*callback)(*event);
            return Ok(empty {});
        });
        context.on_mount([state = state, target](CommittedContext &) -> ComposeResult<EffectLease> {
            auto mounted = target.id();
            return Ok(EffectLease([state, mounted = mounted.is_ok() ? Some(mounted.unwrap()) : None<UiId>()]() mutable {
                if (mounted && state->owner == *mounted)
                    state.get()->close();
            }));
        });
        return Ok(node);
    }
};

namespace {
auto describe(CompositionContext &context, const Key &target, const Content &content,
              const AnimatedContentOptions &options, const Option<TransitionPreview> &preview,
              Rc<TransitionPlayback> playback, const Vec<ParkedTransitionLayer> &parked,
              const OptionalAction<TransitionLayerResolver::Signature> &resolve, bool allow_preview_handoff) -> Element {
    if (!playback) {
        playback = remember([] {
            return rstd::rc::make_rc<TransitionPlayback>();
        });
    }
    return TransitionHost::compose(context, target, content, options, preview, playback, parked, resolve, allow_preview_handoff, context.source());
}
} // namespace

auto transition_content(const Key &target, Content content, const AnimatedContentOptions &options,
                        Option<TransitionPreview> preview, Rc<TransitionPlayback> playback,
                        Vec<ParkedTransitionLayer> parked, OptionalAction<TransitionLayerResolver::Signature> resolve,
                        bool allow_preview_handoff) -> Element {
    return describe(*compiler::context(), target, content, options, preview, rstd::move(playback), parked, resolve, allow_preview_handoff);
}
} // namespace vui::compose::detail

namespace vui::compose {
auto NavTransitions::clone() const -> NavTransitions {
    return { detail::copy_some(push), detail::copy_some(pop), detail::copy_some(replace), detail::copy_some(reset), detail::copy_some(predictive_pop) };
}

auto AnimatedContentOptions::clone() const -> AnimatedContentOptions {
    return { detail::copy_some(transition), on_end, size_transform };
}

auto animated_content(const Key &target, Content content, const AnimatedContentOptions &options) -> Element {
    return detail::describe(*compiler::context(), target, content, options, {}, {}, {}, {}, true);
}
} // namespace vui::compose
