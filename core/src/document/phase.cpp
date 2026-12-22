module vui;
import :document.interface;
import :document.memory;
using namespace rstd::prelude;
using rstd::rc::Rc;

namespace vui {
auto DocumentQueryReads::current() const -> bool {
    for (const auto &read : values)
        if (!read.graph.matches_version(read.value, read.version))
            return false;
    return true;
}

auto DocumentQueryReads::replay() const -> Option<UiError> {
    auto consumer = state::ReadTracking::current();
    for (const auto &read : values)
        if (!consumer || consumer->observed(read.graph, read.value, read.version))
            return Some(UiError::InvalidValue);
    return None();
}

auto DocumentQueryScope::observed(const state::GraphView &graph, const state::NodeId &value, state::Version version)
    -> Option<state::StateError> {
    for (const auto &read : reads.values)
        if (read.value == value)
            return None();
    // The measuring caller owns subscriptions, including reads from nested and cached queries.
    if (!consumer_)
        return Some(state::StateError::Reentrant);
    if (auto error = consumer_->observed(graph, value, version))
        return error;
    reads.values.push({ graph, value, version });
    return None();
}

auto DocumentPhaseTransaction::protect(state::GraphView graph) -> Option<state::StateError> {
    for (const auto &entry : protections_)
        if (entry.graph.id() == graph.id())
            return None();
    if (protections_.len() >= usize(4096))
        return Some(state::StateError::Capacity);
    auto epoch = graph.epoch();
    if (epoch.is_err())
        return Some(epoch.unwrap_err());
    auto guard = state::protect_writes(graph);
    if (guard.is_err())
        return Some(guard.unwrap_err());
    protections_.push({ graph, guard.unwrap(), epoch.unwrap() });
    return None();
}

auto DocumentPhaseTransaction::observe_composition(state::GraphView graph)
    -> Result<state::ObservationBatch, state::StateError> {
    for (const auto &entry : protections_)
        if (entry.graph.id() == graph.id())
            return state::ObservationBatch::begin_protected(graph, entry.guard);
    return state::ObservationBatch::begin(graph);
}

auto UiDocument::observe_layout_composition(state::GraphView graph)
    -> Result<state::ObservationBatch, state::StateError> {
    if (!layout_measuring_root_ || !phase_transaction_)
        return Err(state::StateError::Reentrant);
    return phase_transaction_->observe_composition(graph);
}

void DocumentPhaseTransaction::report(UiId node, UiPhase phase, state::StateError error) {
    if (diagnostics_.len() < usize(256))
        diagnostics_.push({ node, phase, error });
}

void DocumentPhaseTransaction::stage(Rc<DocumentPhaseObservation> observation, bool completed) {
    for (auto &entry : candidates)
        if (entry.observation->target == observation->target && entry.observation->phase == observation->phase) {
            entry = { rstd::move(observation), completed };
            return;
        }
    candidates.push({ rstd::move(observation), completed });
}

auto DocumentPhaseTransaction::ready() const -> Option<state::StateError> {
    for (const auto &entry : protections_) {
        auto epoch = entry.graph.epoch();
        if (epoch.is_err())
            return Some(epoch.unwrap_err());
        if (epoch.unwrap() != entry.epoch)
            return Some(state::StateError::Reentrant);
    }
    return None();
}

DocumentPhaseReadScope::~DocumentPhaseReadScope() {
    if (!finished_ && (previous_ || !observation_->dependencies.is_empty()))
        transaction_.stage(observation_.clone(), false);
}

auto DocumentPhaseReadScope::observed(const state::GraphView &graph, const state::NodeId &value, state::Version)
    -> Option<state::StateError> {
    if (error_.is_some())
        return error_;
    for (const auto &entry : observation_->dependencies)
        if (entry.value == value)
            return None();
    auto error = observation_->dependencies.len() >= usize(4096) ? Some(state::StateError::Capacity)
                                                                 : transaction_.protect(graph);
    if (error.is_some()) {
        error_ = error;
        transaction_.report(observation_->target, observation_->phase, *error);
        return error;
    }
    observation_.get()->dependencies.push({ graph, value });
    return None();
}

auto DocumentPhaseReadScope::finish(bool executed) -> Option<UiError> {
    if (finished_)
        return error_.is_some() ? Some(UiError::InvalidValue) : None<UiError>();
    finished_ = true;
    if (executed && (previous_ || !observation_->dependencies.is_empty()))
        transaction_.stage(observation_.clone(), error_.is_none());
    return error_.is_some() ? Some(UiError::InvalidValue) : None<UiError>();
}

auto UiDocument::observe_phase(UiId id, UiPhase phase) -> DocumentPhaseReadScope {
    auto &node = *resolve(id);
    bool previous = bool(node.phase_observations[static_cast<unsigned>(phase)]);
    // An empty second pass must also retire reads staged earlier in this update.
    if (!previous && phase_transaction_->repeated_layout && phase != UiPhase::Paint)
        for (const auto &entry : phase_transaction_->candidates)
            if (entry.observation->target == id && entry.observation->phase == phase) {
                previous = true;
                break;
            }
    return DocumentPhaseReadScope(*phase_transaction_, id, phase, node.mount_generation, previous);
}

void UiDocument::schedule_phase(Rc<DocumentPhaseObservation> observation) {
    auto node = resolve(observation->target);
    if (!observation->active || observation->pending || !node || node->mount_generation != observation->mount ||
        !mounted(observation->target))
        return;
    observation.get()->pending = true;
    phase_invalidations_.push(observation.downgrade());
    changed(false, Some(UiId(observation->target)));
    bindings_.wake();
}

void UiDocument::apply_phase_invalidations() {
    auto pending = rstd::exchange(phase_invalidations_, decltype(phase_invalidations_)(detail::document_allocator()));
    for (const auto &weak : pending) {
        auto observation = weak.upgrade();
        if (observation.is_none())
            continue;
        auto &value = *observation->get();
        value.pending = false;
        auto node = resolve(value.target);
        if (!value.active || !node || node->mount_generation != value.mount || !mounted(value.target))
            continue;
        if (value.phase == UiPhase::Measure) {
            dirty_measure(value.target);
            mark_layout_dirty(Some(value.target), "phase.measure");
        } else if (value.phase == UiPhase::Placement) {
            dirty_arrange(value.target);
            mark_layout_dirty(Some(value.target), "phase.placement");
        } else
            node->paint_dirty = true;
    }
}

auto UiDocument::publish_phase_reads(DocumentPhaseTransaction &transaction) -> Option<UiError> {
    if (auto error = transaction.ready(); error.is_some()) {
        for (const auto &entry : transaction.candidates)
            transaction.report(entry.observation->target, entry.observation->phase, *error);
        return Some(UiError::InvalidValue);
    }
    for (auto &entry : transaction.candidates) {
        if (!entry.completed)
            return Some(UiError::InvalidValue);
        auto observation = entry.observation.clone();
        auto node = resolve(observation->target);
        if (!node || node->mount_generation != observation->mount)
            return Some(UiError::InvalidId);
        auto &previous = node->phase_observations[static_cast<unsigned>(observation->phase)];
        bool same = previous && previous->dependencies.len() == observation->dependencies.len();
        for (const auto &dependency : observation->dependencies) {
            if (!same)
                break;
            bool found {};
            for (const auto &old : previous->dependencies)
                found |= old.value == dependency.value;
            same = found;
        }
        if (same) {
            entry.observation = previous.clone();
            entry.reused = true;
            continue;
        }
        for (const auto &dependency : observation->dependencies) {
            auto subscription = dependency.graph.watch(
                dependency.value,
                [this, guard = lifetime(), weak = observation.downgrade()](state::Invalidation) {
                    auto value = weak.upgrade();
                    if (guard.alive() && value.is_some())
                        schedule_phase(rstd::move(*value));
                });
            if (subscription.is_err()) {
                transaction.report(observation->target, observation->phase, subscription.unwrap_err());
                return Some(UiError::InvalidValue);
            }
            observation.get()->subscriptions.push(subscription.unwrap());
        }
    }
    for (auto &entry : transaction.candidates) {
        if (entry.reused)
            continue;
        auto observation = entry.observation.clone();
        auto &slot = resolve(observation->target)->phase_observations[static_cast<unsigned>(observation->phase)];
        if (slot)
            slot.get()->close();
        slot = observation->dependencies.is_empty() ? Rc<DocumentPhaseObservation> {} : observation;
        observation.get()->active = true;
    }
    transaction.published = true;
    return None();
}

void UiDocument::discard_phase_reads(DocumentPhaseTransaction &transaction) {
    if (transaction.published)
        return;
    for (const auto &entry : transaction.candidates) {
        auto node = resolve(entry.observation->target);
        if (!node)
            continue;
        if (entry.observation->phase == UiPhase::Measure) {
            dirty_measure(entry.observation->target);
            mark_layout_dirty(Some(UiId(entry.observation->target)), "discard.measure");
        } else if (entry.observation->phase == UiPhase::Placement) {
            dirty_arrange(entry.observation->target);
            mark_layout_dirty(Some(UiId(entry.observation->target)), "discard.placement");
        } else
            node->paint_dirty = true;
    }
}

auto UiDocument::invalidate_placement(UiId id) -> Result<empty, UiError> {
    if (layout_active_ || painting_ || evaluating_ || editing_)
        return Err(UiError::Routing);
    if (!resolve(id))
        return Err(UiError::InvalidId);
    dirty_arrange(id);
    mark_layout_dirty(Some(id));
    changed(false, Some(id));
    bindings_.wake();
    return Ok(empty {});
}

void UiDocument::clear_phase_observations() {
    for (auto &slot : slots_)
        if (slot.node.is_some())
            for (auto &observation : slot.node->phase_observations) {
                if (observation)
                    observation.get()->close();
                observation = {};
            }
    phase_invalidations_.clear();
}
}
