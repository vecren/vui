module vui.compose;

import rstd;
import vui.controls;
import :navigation;
import :movable;
import :transition;
import :saveable;
import :callables;
import :compiler;
import :element;
import :environment;
import :inputs;
import :lifecycle;
import :runtime;
import :types;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::rc::make_rc;
using rstd::rc::Rc;
using rstd::rc::Weak;

namespace vui::compose {
template <>
struct ParameterEquality<PageScope> {
    static constexpr bool comparable = true;
    static auto equal(const PageScope &a, const PageScope &b) -> bool { return a == b; }
};

namespace {
template <class T>
auto copy_option(const Option<T> &value) -> Option<T> { return value ? Some(T(*value)) : None(); }

auto page_local() -> const CompositionLocal<Option<PageScope>> & {
    static const CompositionLocal<Option<PageScope>> local { None<PageScope>() };
    return local;
}

auto scene_content() -> const CompositionLocal<Element> & {
    static const CompositionLocal<Element> content { Element {} };
    return content;
}

auto pages(const NavSnapshot &value) -> slice<PageEntry> {
    return value.pages.get() ? value.pages->as_slice() : slice<PageEntry> {};
}

auto top(slice<PageEntry> entries) -> PageId {
    return entries.is_empty() ? PageId {} : entries[entries.len() - usize(1)].id;
}

auto prefix(slice<PageEntry> a, slice<PageEntry> b, usize count) -> bool {
    for (usize i {}; i < count; ++i)
        if (a[i].id != b[i].id)
            return false;
    return true;
}

auto contains(slice<PageEntry> entries, PageId id) -> bool {
    for (const auto &entry : entries)
        if (entry.id == id)
            return true;
    return false;
}

auto in_pane(const Option<Scene> &scene, PageId id) -> bool {
    if (scene)
        for (const auto pane : scene->panes.as_slice())
            if (pane == id)
                return true;
    return false;
}

auto previous_page(slice<PageEntry> entries, const Option<Scene> &scene) -> PageId {
    if (scene) {
        for (usize i {}; i < scene->panes.len(); ++i) {
            const auto id = scene->panes[i];
            if (!contains(entries, id))
                fail(ComposeError(ComposeStage::Key));
            for (usize j {}; j < i; ++j)
                if (scene->panes[j] == id)
                    fail(ComposeError(ComposeStage::Key));
        }
        if (scene->previous) {
            const auto id = *scene->previous;
            if (!contains(entries, id) || id == top(entries))
                fail(ComposeError(ComposeStage::Key));
            return id;
        }
    }
    return entries.len() > usize(1) ? entries[entries.len() - usize(2)].id : PageId {};
}

auto policy(const NavSnapshot &snapshot) -> BackDisposition {
    if (snapshot.back)
        return *snapshot.back;
    return pages(snapshot).len() > usize(1) ? BackDisposition::Pop : BackDisposition::Bubble;
}

auto transition_for(slice<PageEntry> previous, slice<PageEntry> next, const NavTransitions &transitions)
    -> Option<TimedTransition> {
    if (previous.is_empty() || next.is_empty() || top(previous) == top(next))
        return None();
    const auto a = previous.len(), b = next.len();
    if (a < b && prefix(previous, next, a))
        return copy_option(transitions.push);
    if (a > b && prefix(previous, next, b))
        return copy_option(transitions.pop);
    if (a == b && prefix(previous, next, a - usize(1)))
        return copy_option(transitions.replace);
    return copy_option(transitions.reset);
}

enum class BackStatus { Dragging,
                        WaitingForOwner,
                        Settling };

struct BackTicket {
    Serial id;
    PopRequest request;
    BackStatus status { BackStatus::Dragging };
    Scalar velocity {};
    FocusBookmark focus;
    Serial focus_revision {};
};

struct EntryLifetime {
    PageId id;
    Option<PageEntry> page;
    usize references {};
    bool retired {};
    bool transitioning {};
    Rc<MovableContent> placement;
};
}

BackGesture::BackGesture(BackGesture &&other) noexcept : driver_(rstd::exchange(other.driver_, None<Driver>())) {}

auto BackGesture::operator=(BackGesture &&other) noexcept -> BackGesture & {
    if (this != &other) {
        if (driver_)
            (void)cancel();
        driver_ = rstd::exchange(other.driver_, None<Driver>());
    }
    return *this;
}

BackGesture::~BackGesture() {
    if (driver_)
        (void)cancel();
}

auto BackGesture::seek(Scalar progress) -> Result<empty, BackInputError> {
    return driver_ ? (*driver_)(progress, None()) : Result<empty, BackInputError>(Err(BackInputError::Stale));
}

auto BackGesture::commit(Scalar progress_per_second) -> Result<empty, BackInputError> {
    if (!finite(progress_per_second))
        return Err(BackInputError::InvalidSample);
    auto driver = rstd::exchange(driver_, None<Driver>());
    if (!driver)
        return Err(BackInputError::Stale);
    return (*driver)(progress_per_second, Some(true));
}

auto BackGesture::cancel(Scalar progress_per_second) -> Result<empty, BackInputError> {
    if (!finite(progress_per_second))
        return Err(BackInputError::InvalidSample);
    auto driver = rstd::exchange(driver_, None<Driver>());
    if (!driver)
        return Err(BackInputError::Stale);
    return (*driver)(progress_per_second, Some(false));
}

auto current_page() -> Option<PageScope> {
    return read(page_local());
}

void on_page_active(EffectKeys keys, ActivePageEffect start) {
    const auto page = current_page();
    require(bool(page), "on_page_active requires a nav_display entry"_str);
    if (page->interactive())
        effect(rstd::move(keys), rstd::move(start));
}

struct NavDisplayState {
    SaveableScope saved;
    State<Serial> signal;
    Rc<detail::TransitionPlayback> motion;
    PageId previous_id;
    Rc<const Vec<PageDecorator>> decorators;
    NavSnapshot committed;
    Option<PopAction> action;
    Option<PredictiveTransition> predictive;
    Vec<EntryLifetime> entries;
    Option<BackTicket> back;
    Serial serial {};
    Serial structure_revision {};
    bool request_pending {};
    UiSession *session {};

    NavDisplayState(Index capacity, State<Serial> signal, Rc<const Vec<PageDecorator>> decorators)
        : saved(capacity), signal(signal), decorators(rstd::move(decorators)) {}

    ~NavDisplayState() { collect(); }

    void invalidate() { (void)signal.set(++serial); }

    auto lifetime(PageId id) -> EntryLifetime * {
        for (auto &entry : entries)
            if (entry.id == id)
                return &entry;
        return nullptr;
    }

    void forget(PageId id) {
        saved.forget(Key { id.value });
        if (decorators.get())
            for (auto i = decorators->len(); i > usize();) {
                const auto &removed = (*decorators)[--i].on_removed;
                if (removed)
                    (*removed)(id);
            }
    }

    void collect() {
        for (usize i {}; i < entries.len();) {
            if (!entries[i].retired || entries[i].references != usize() || entries[i].transitioning) {
                ++i;
                continue;
            }
            const auto id = entries[i].id;
            (void)entries.remove(i);
            forget(id);
        }
    }

    void retain(PageId id, Rc<MovableContent> placement) {
        auto *entry = lifetime(id);
        if (!entry) {
            entries.push({ id, {}, usize(1), false, false, rstd::move(placement) });
            return;
        }
        entry->placement = rstd::move(placement);
        ++entry->references;
    }

    void release(PageId id) {
        if (auto *entry = lifetime(id); entry && entry->references != usize())
            --entry->references;
    }

    void release_if_unpresented(PageId id) {
        if (auto *entry = lifetime(id); entry && !motion->presents_outgoing(Key { id.value })) {
            entry->transitioning = false;
            collect();
        }
    }

    auto matching_pop(const NavSnapshot &next) const -> bool {
        const auto old = pages(committed);
        const auto updated = pages(next);
        return back && old.len() > updated.len() && top(updated) == back->request.to &&
               prefix(old, updated, updated.len());
    }

    void validate(const NavSnapshot &next) {
        const auto values = pages(next);
        if (policy(next) == BackDisposition::Pop && values.len() < usize(2))
            fail(ComposeError(ComposeStage::Key));
        for (usize i {}; i < values.len(); ++i) {
            const auto id = values[i].id;
            if (!id.value || (lifetime(id) && lifetime(id)->retired))
                fail(ComposeError(ComposeStage::Key));
            for (usize j {}; j < i; ++j)
                if (values[j].id == id)
                    fail(ComposeError(ComposeStage::Key));
        }
    }

    void publish(NavSnapshot next, PopAction handler, Option<PredictiveTransition> transition, Option<PageId> leaving,
                 Rc<detail::TransitionPlayback> playback, PageId target, UiSession &ui) {
        session = &ui;
        predictive = rstd::move(transition);
        const auto updated = pages(next);
        const auto previous = pages(committed);
        const bool host_changed = motion.get() != playback.get();
        const bool scene_changed = host_changed || previous_id != target;
        const auto changed = scene_changed || previous.len() != updated.len() || !prefix(previous, updated, updated.len());
        if (changed)
            ++structure_revision;
        if (back && (host_changed || back->status != BackStatus::Settling)) {
            if (changed || policy(next) != BackDisposition::Pop || !predictive) {
                (void)motion.get()->cancel();
                back = None();
            }
        }
        previous_id = target;
        motion = rstd::move(playback);
        for (auto &entry : entries) {
            entry.retired = !contains(updated, entry.id);
            if (host_changed)
                entry.transitioning = false;
            if (leaving && entry.id == *leaving && entry.retired)
                entry.transitioning = true;
        }
        for (const auto &page : updated) {
            if (auto *entry = lifetime(page.id))
                entry->page = Some(PageEntry(page));
            else
                entries.push({ page.id, Some(PageEntry(page)) });
        }
        committed = rstd::move(next);
        action = Some(rstd::move(handler));
        collect();
    }

    void close() {
        session = nullptr;
        action = None();
        back = None();
        committed = {};
        for (auto &entry : entries) {
            entry.retired = true;
            entry.transitioning = false;
        }
    }

    auto permits(PageId id) const -> bool { return session && id.value && top(pages(committed)) == id; }

    auto pop_request(PageId id, BackSource source) const -> PopRequest {
        return { id, previous_id, source };
    }

    auto request(const Weak<NavDisplayState> &owner, PageId id, BackSource source) -> bool {
        if (!permits(id))
            return true;
        if (policy(committed) == BackDisposition::Bubble)
            return false;
        if (policy(committed) == BackDisposition::Block || request_pending || back)
            return true;
        const auto requested = pop_request(id, source);
        request_pending = true;
        auto queued = session->defer_idle([owner, requested, revision = structure_revision] {
            if (auto live = owner.upgrade()) {
                auto *state = live->get();
                state->request_pending = false;
                if (state->structure_revision == revision && state->permits(requested.from) &&
                    policy(state->committed) == BackDisposition::Pop && state->action)
                    return (*state->action)(requested) == PopDecision::Accepted;
            }
            return false;
        });
        if (queued.is_err())
            request_pending = false;
        return true;
    }

    void settle_cancel(Scalar velocity = 0) {
        if (!back)
            return;
        back->status = BackStatus::Settling;
        const auto animating = motion->preview_active(back->id);
        const auto cancelled = motion.get()->cancel(velocity);
        if (!cancelled || !animating) {
            back = None();
            invalidate();
        }
    }

    void finish(const Weak<NavDisplayState> &owner, Serial ticket, const ContentTransitionEvent &event) {
        const bool preview = back && back->id == ticket;
        if (event.reason != AnimationEndReason::Cancelled || !preview)
            for (auto &entry : entries)
                if (entry.transitioning && event.from == Key { entry.id.value })
                    entry.transitioning = false;
        collect();
        if (!preview)
            return;
        auto ended = back.take();
        if (event.reason != AnimationEndReason::Cancelled || !session)
            return;
        (void)session->defer_idle([owner, ended = ended.unwrap()] {
            if (auto live = owner.upgrade(); live && live->get()->permits(ended.request.from)) {
                auto &input = live->get()->session->input();
                if (input.focus_revision() - ended.focus_revision == 1) {
                    auto restored = input.restore_focus(ended.focus);
                    return restored.is_ok() && restored.unwrap();
                }
            }
            return false;
        });
    }

    auto drive(const Weak<NavDisplayState> &owner, Serial ticket, Scalar sample, Option<bool> finish)
        -> Result<empty, BackInputError> {
        if (!session || !back || back->id != ticket || back->status != BackStatus::Dragging)
            return Err(BackInputError::Stale);
        if (!finish) {
            if (!finite(sample) || sample < 0 || sample > 1)
                return Err(BackInputError::InvalidSample);
            return motion.get()->seek(sample) ? Result<empty, BackInputError>(Ok(empty {}))
                                              : Result<empty, BackInputError>(Err(BackInputError::Stale));
        }
        if (!*finish) {
            settle_cancel(sample);
            return Ok(empty {});
        }
        back->status = BackStatus::WaitingForOwner;
        back->velocity = sample;
        auto queued = session->defer_idle([owner, ticket] {
            auto live = owner.upgrade();
            if (!live)
                return false;
            auto *state = live->get();
            if (!state->back || state->back->id != ticket || state->back->status != BackStatus::WaitingForOwner)
                return false;
            if (!state->action || !state->motion.get()->commit(state->back->velocity) ||
                (*state->action)(state->back->request) != PopDecision::Accepted) {
                state->settle_cancel();
                return true;
            }
            auto check = state->session->defer_idle([owner, ticket] {
                if (auto pending = owner.upgrade()) {
                    auto *host = pending->get();
                    if (host->back && host->back->id == ticket && host->back->status == BackStatus::WaitingForOwner) {
                        host->settle_cancel();
                        return true;
                    }
                }
                return false;
            });
            if (check.is_err())
                state->settle_cancel();
            return true;
        });
        if (queued.is_err())
            settle_cancel();
        return Ok(empty {});
    }

    auto begin(const Weak<NavDisplayState> &owner, PageId id, BackSource source)
        -> Result<BackGesture, BackInputError> {
        if (!permits(id))
            return Err(BackInputError::Stale);
        if (policy(committed) == BackDisposition::Block)
            return Err(BackInputError::Blocked);
        if (policy(committed) == BackDisposition::Bubble)
            return Err(BackInputError::Bubble);
        if (!predictive)
            return Err(BackInputError::NoPreview);
        if (request_pending || back)
            return Err(BackInputError::Busy);
        const auto ticket = new_session();
        if (!motion.get()->expect_preview(ticket))
            return Err(BackInputError::Busy);
        auto &input = session->input();
        back = Some(BackTicket { .id = ticket,
                                 .request = pop_request(id, source),
                                 .focus = input.bookmark_focus(),
                                 .focus_revision = input.focus_revision() });
        invalidate();
        return Ok(BackGesture(
            BackGesture::Driver { [owner, ticket](Scalar sample, Option<bool> finish) -> Result<empty, BackInputError> {
                auto live = owner.upgrade();
                if (!live)
                    return Err(BackInputError::Stale);
                return live->get()->drive(owner, ticket, sample, finish);
            } }));
    }
};

namespace {
auto page_content(Rc<NavDisplayState> host, const PageEntry &entry, PagePhase phase) -> Content {
    const auto *life = host.get()->lifetime(entry.id);
    auto placement = life ? life->placement : Rc<MovableContent> {};
    if (!placement)
        placement = make_rc<MovableContent>(MovableContent { [] { return read(scene_content()); } });
    return Content { [owner = host.downgrade(), entry, phase, placement](CompositionContext &context) {
        auto live = owner.upgrade();
        if (!live)
            return fragment();
        auto host = live.unwrap();
        const auto input = phase == PagePhase::Current;
        const auto actions = require(context.remember<PageScope>(
            Key { 1 },
            { Key { entry.id.value }, Key { Serial(phase) } },
            [&]() -> ComposeResult<PageScope> {
                return Ok(PageScope {
                    entry.id,
                    phase,
                    Action<bool(BackSource)> { [owner = host.downgrade(), id = entry.id, input](BackSource source) {
                        auto live = owner.upgrade();
                        return !input || !live || live->get()->request(owner, id, source);
                    } },
                    Action<Result<BackGesture, BackInputError>(BackSource)> {
                        [owner = host.downgrade(), id = entry.id, input](BackSource source) -> Result<BackGesture, BackInputError> {
                            auto live = owner.upgrade();
                            return input && live ? live->get()->begin(owner, id, source)
                                                 : Result<BackGesture, BackInputError>(Err(BackInputError::Stale));
                        } },
                });
            }));
        const auto scope = require(actions.get());
        require(context.effect(
            Key { 2 },
            { Key { entry.id.value } },
            [host = host.clone(), id = entry.id, placement](CommittedContext &) mutable {
                host.get()->retain(id, placement);
                return ComposeResult<EffectLease>(Ok(EffectLease([host, id]() mutable {
                    host.get()->release(id);
                })));
            }));
        Content wrapped = entry.content;
        if (host->decorators.get())
            for (auto i = host->decorators->len(); i > usize();) {
                const auto index = --i;
                wrapped = Content { [scope = *scope, wrap = (*host->decorators)[index].wrap, inner = wrapped, index](CompositionContext &) {
                    return wrap.compose(Key { Serial(index.to_primitive()) }, scope, inner);
                } };
            }
        const auto access = phase == PagePhase::BackPreview && entry.retention != PageRetention::KeepMounted
                                ? SaveableAccess::ReadOnly
                                : SaveableAccess::ReadWrite;
        auto page = provide({ page_local().provides(Some(PageScope(*scope))) },
                            saveable_state_scope(host->saved, Key { entry.id.value }, rstd::move(wrapped), access));
        return provide({ scene_content().provides(rstd::move(page)) }, (*placement)());
    } };
}

auto empty_page() -> Content {
    static const Content content { [] {
        return fragment();
    } };
    return content;
}

}

auto nav_display(const NavSnapshot &snapshot, PopAction on_pop_request, const NavDisplayOptions &options) -> Element {
    const auto watch = state(Serial {});
    (void)read(watch);
    auto owner = remember([&] {
        return make_rc<NavDisplayState>(options.saved_state_capacity, watch, options.decorators);
    });
    owner.get()->validate(snapshot);
    const auto current = pages(snapshot);
    const auto previous = pages(owner->committed);
    const auto active = top(current);
    auto scene = options.scene_strategy && active.value ? (*options.scene_strategy)(snapshot) : None<Scene>();
    const auto target = previous_page(current, scene);
    EffectKeys placement;
    if (scene) {
        placement = EffectKeys { scene->key };
        for (const auto pane : scene->panes.as_slice())
            placement = EffectKeys { StableValue { placement }, pane.value };
    }
    const auto playback = remember(placement, [] {
        return make_rc<detail::TransitionPlayback>();
    });
    const bool same_scene = owner->motion.get() == playback.get();
    const auto destination = in_pane(scene, active) ? PageId {} : active;
    const auto target_change = same_scene ? transition_for(previous, current, options.transitions) : None<TimedTransition>();
    const bool can_preview = destination.value && !in_pane(scene, target) && options.transitions.predictive_pop;
    const auto handoff = same_scene && owner->back && owner->back->status == BackStatus::WaitingForOwner &&
                         owner->matching_pop(snapshot) && owner->motion->preview_active(owner->back->id);
    const auto leaving = target_change && target_change->duration_ns && !handoff &&
                                 target_change->visual.exit_rendering == ExitRendering::SnapshotIfPossible &&
                                 !contains(current, top(previous))
                             ? Some(top(previous))
                             : None<PageId>();
    const auto root = node();
    on_commit([owner, snapshot, on_pop_request, playback, target,
               predictive = can_preview ? copy_option(options.transitions.predictive_pop) : None<PredictiveTransition>(),
               leaving, handoff](CommittedContext &context) mutable -> ComposeResult<empty> {
        auto *host = owner.get();
        if (handoff && host->back)
            host->back->status = BackStatus::Settling;
        host->publish(snapshot, on_pop_request, rstd::move(predictive), leaving, playback, target, context.session());
        if (leaving) {
            auto check = context.session().defer_idle([weak = owner.downgrade(), id = *leaving] {
                if (auto live = weak.upgrade())
                    live->get()->release_if_unpresented(id);
                return false;
            });
            if (check.is_err())
                host->release_if_unpresented(*leaving);
        }
        return Ok(empty {});
    });
    effect({}, [owner, root](CommittedContext &context) mutable -> ComposeResult<EffectLease> {
        auto resolved = context.resolve(root);
        if (!resolved)
            return Err(resolved.unwrap_err());
        auto connected = context.session().input().on(
            *resolved,
            EventType::KeyDown,
            [weak = owner.downgrade()](EventContext &event, const RoutedEvent &routed) {
                if (routed.input.key != vui::Key::Back || event.default_prevented())
                    return;
                if (auto live = weak.upgrade(); live) {
                    auto *host = live->get();
                    const auto active = top(pages(host->committed));
                    if (!active.value)
                        return;
                    const auto handled = routed.input.repeat ? policy(host->committed) != BackDisposition::Bubble
                                                             : host->request(weak, active, BackSource::Keyboard);
                    if (handled) {
                        event.prevent_default();
                        event.stop_propagation();
                    }
                }
            },
            RoutePhase::Bubble);
        if (!connected) {
            auto error = ComposeError(ComposeStage::Input);
            error.input = Some(connected.unwrap_err());
            return Err(rstd::move(error));
        }
        return Ok(EffectLease([owner, session = &context.session(), connection = connected.unwrap()]() mutable {
            (void)session->input().disconnect(connection);
            owner.get()->close();
            // The Compose cleanup runs before retired node links are invalidated.
            (void)session->defer_idle([owner]() mutable {
                owner.get()->collect();
                return false;
            });
        }));
    });

    Option<detail::TransitionPreview> preview;
    const auto same = current.len() == previous.len() && prefix(current, previous, current.len());
    if (same_scene && owner->back && active == owner->back->request.from && target == owner->back->request.to &&
        can_preview && same && policy(snapshot) == BackDisposition::Pop) {
        for (const auto &entry : current)
            if (entry.id == target)
                preview = Some(detail::TransitionPreview { Key { target.value }, page_content(owner, entry, PagePhase::BackPreview),
                                                          *options.transitions.predictive_pop, owner->back->id });
    }

    Vec<detail::ParkedTransitionLayer> parked;
    for (const auto &entry : current)
        if (entry.id != active && !in_pane(scene, entry.id) && entry.retention == PageRetention::KeepMounted)
            parked.push({ Key { entry.id.value }, page_content(owner, entry, PagePhase::Covered) });
    auto resolver = detail::TransitionLayerResolver {
        [owner, snapshot, old = owner->committed](const Key &key, detail::TransitionLayerRole role) -> Option<Content> {
            using Role = detail::TransitionLayerRole;
            const auto phase = role == Role::Current    ? PagePhase::Current
                               : role == Role::Incoming ? PagePhase::Entering
                               : role == Role::Outgoing ? PagePhase::Exiting
                               : role == Role::Preview  ? PagePhase::BackPreview
                                                        : PagePhase::Covered;
            for (const auto &entry : pages(snapshot))
                if (key == Key { entry.id.value })
                    return Some(page_content(owner, entry, phase));
            for (const auto &entry : pages(old))
                if (key == Key { entry.id.value })
                    return Some(page_content(owner, entry, phase));
            for (const auto &entry : owner->entries)
                if (entry.page && key == Key { entry.id.value })
                    return Some(page_content(owner, *entry.page, phase));
            return None();
        }
    };
    auto on_end = Action<void(const ContentTransitionEvent &)> {
        [weak = owner.downgrade(),
         ticket = owner->back ? owner->back->id : Serial {}](const ContentTransitionEvent &event) {
            if (auto live = weak.upgrade(); live)
                live->get()->finish(weak, ticket, event);
        }
    };
    auto content =
        !destination.value ? empty_page() : page_content(owner, current[current.len() - usize(1)], PagePhase::Current);
    auto host = detail::transition_content(Key { destination.value }, rstd::move(content),
                                           { copy_option(target_change), rstd::move(on_end), options.size_transform },
                                           rstd::move(preview), playback, rstd::move(parked),
                                           rstd::move(resolver), handoff);
    if (scene) {
        auto panes = make_rc<Vec<ScenePage>>();
        for (const auto id : scene->panes.as_slice()) {
            for (const auto &entry : current) {
                if (entry.id != id)
                    continue;
                auto page = page_content(owner, entry, id == active ? PagePhase::Current : PagePhase::Visible);
                panes.get()->push({ id, page.compose(Key { id.value }) });
                break;
            }
        }
        host = scene->layout.compose(Key(scene->key), SceneScope { panes.to_const(), destination, rstd::move(host) });
    }
    return stack({ rstd::move(host) }).style(NodeStyleBuilder {}.hit_self(false).build()).reference(root);
}
}
