module vui;
import :document.interface;
using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::rc::Rc;

namespace vui {
auto UiDocument::bind_subcomposition_receiver(UiId id,
                                              Box<rstd::dyn<rstd::FnMut<Result<empty, UiError>(SubcompositionRequest)>>> receiver, bool measurement_driven)
    -> Result<SubcompositionLease, UiError> {
    auto binding = bindings_.make();
    auto state = rstd::rc::make_rc<DocumentSubcomposition>(
        id,
        binding.guard(),
        rstd::move(receiver),
        measurement_driven);
    auto installed = install_subcomposition(id, state.clone());
    if (installed.is_err())
        return Err(installed.unwrap_err());
    return Ok(SubcompositionLease(rstd::move(state), rstd::move(binding)));
}

auto UiDocument::install_subcomposition(UiId id, Rc<DocumentSubcomposition> state) -> Result<empty, UiError> {
    if (!can_route())
        return Err(UiError::Routing);
    auto node = resolve(id);
    if (!node)
        return Err(UiError::InvalidId);
    if (!accepts_children(node->kind))
        return Err(UiError::InvalidValue);
    if (auto current = node->subcomposition.upgrade(); current.is_some() && current->get()->guard.alive())
        return Err(UiError::PropertyOwned);
    subcomposition_nodes_.retain([&](UiId target) {
        auto value = resolve(target);
        if (!value)
            return false;
        auto receiver = value->subcomposition.upgrade();
        return receiver.is_some() && receiver->get()->guard.alive();
    });
    bool known {};
    for (auto target : subcomposition_nodes_)
        known |= target == id;
    if (!known && subcomposition_nodes_.len() >= usize(4096))
        return Err(UiError::Limit);
    state.get()->mount = node->mount_generation;
    node->subcomposition = state.downgrade();
    if (!known)
        subcomposition_nodes_.push(UiId(id));
    changed(true, Some(id));
    return Ok(empty {});
}

auto UiDocument::bind_layout_subcomposition(
    UiId id, Box<rstd::dyn<rstd::FnMut<Result<empty, UiError>(SubcompositionRequest)>>> fallback,
    LayoutSubcompositionMeasure measure) -> Result<SubcompositionLease, UiError> {
    auto lease = bind_subcomposition_receiver(id, rstd::move(fallback), false);
    if (lease.is_ok())
        lease->state_.get()->measure = Some(rstd::move(measure));
    return lease;
}

auto UiDocument::require_subcomposition(UiId id, LayoutConstraints constraints) -> Result<Option<Size>, UiError> {
    auto &node = *resolve(id);
    auto receiver = node.subcomposition.upgrade();
    if (receiver.is_none() || !receiver->get()->guard.alive())
        return Ok(None<Size>());
    auto &state = *receiver->get();
    state.remount(node.mount_generation);
    if (state.measurement_driven)
        return Ok(None<Size>());
    if (state.completed == Some(constraints) && state.request.is_none())
        return Ok(None<Size>());
    if (state.staged_in == layout_subcomposition_attempt_ && state.request && state.request->constraints != constraints)
        return Err(UiError::LayoutPending);
    if (state.request.is_none() || state.request->constraints != constraints) {
        state.request = Some(SubcompositionRequest { id, new_session(), constraints });
        state.dispatched = false;
    }
    if (layout_measuring_root_ && state.measure && !state.dispatched) {
        auto measured = (**state.measure)(*state.request);
        if (measured.is_err())
            return Err(measured.unwrap_err());
        if (auto draft = measured.unwrap()) {
            if (state.staged_in != layout_subcomposition_attempt_) {
                state.staged_in = layout_subcomposition_attempt_;
                layout_subcomposition_staged_.push(UiId(id));
            }
            if (draft->desired)
                return Ok(Option<Size>(draft->desired));
        }
    }
    return Err(UiError::LayoutPending);
}

auto UiDocument::require_measurement_subcomposition(UiId id, LayoutMeasurements measurements)
    -> Result<empty, UiError> {
    auto &node = *resolve(id);
    auto receiver = node.subcomposition.upgrade();
    if (!receiver || !receiver->get()->guard.alive() || !receiver->get()->measurement_driven ||
        !measurements.constraints().valid())
        return Err(UiError::InvalidValue);
    for (const auto &size : measurements.children())
        if (!size.valid())
            return Err(UiError::InvalidValue);
    auto &state = *receiver->get();
    state.remount(node.mount_generation);
    if (!state.request && state.published_measurements && *state.published_measurements == measurements)
        return Ok(empty {});
    if (!state.measured || *state.measured != measurements) {
        state.request = Some(SubcompositionRequest { id, new_session(), measurements.constraints() });
        state.measured = Some(rstd::move(measurements));
        state.dispatched = false;
    }
    return Err(UiError::LayoutPending);
}

auto UiDocument::complete_subcomposition(const SubcompositionLease &lease, SubcompositionRequest request)
    -> Result<bool, UiError> {
    if (!can_route())
        return Err(UiError::Routing);
    if (!lease.alive() || !lease.state_)
        return Err(UiError::Cancelled);
    auto node = resolve(request.target);
    if (!node)
        return Err(UiError::InvalidId);
    auto owner = lease.state_.clone();
    auto &state = *owner.get();
    auto current = node->subcomposition.upgrade();
    if (!lease.alive() || current.is_none() || current->get() != &state)
        return Err(UiError::Cancelled);
    if (state.mount != node->mount_generation || state.request != Some(request))
        return Ok(false);
    if (state.measurement_driven)
        state.published_measurements = rstd::exchange(state.measured, None());
    else
        state.completed = Some(request.constraints);
    state.request = None();
    state.dispatched = false;
    changed(true, Some(request.target));
    return Ok(true);
}

auto UiDocument::subcomposition_requests() -> Vec<SubcompositionRequest> {
    Vec<SubcompositionRequest> result;
    for (auto target : subcomposition_nodes_) {
        auto node = resolve(target);
        if (!node || !mounted(target))
            continue;
        auto state = node->subcomposition.upgrade();
        if (state.is_some() && state->get()->guard.alive() && state->get()->request.is_some())
            result.push(SubcompositionRequest(*state->get()->request));
    }
    return result;
}

auto UiDocument::pending_subcompositions() -> usize {
    usize result {};
    for (auto target : subcomposition_nodes_) {
        auto node = resolve(target);
        if (!node || !mounted(target))
            continue;
        auto state = node->subcomposition.upgrade();
        if (state.is_some() && state->get()->guard.alive() && state->get()->request.is_some())
            ++result;
    }
    return result;
}

auto UiDocument::dispatch_subcompositions() -> Result<usize, UiError> {
    if (!can_route() || subcomposition_dispatching_)
        return Err(UiError::Routing);
    subcomposition_dispatching_ = true;
    struct Guard {
        bool &busy;
        ~Guard() { busy = false; }
    } guard { subcomposition_dispatching_ };
    Vec<Rc<DocumentSubcomposition>> ready;
    for (auto target : subcomposition_nodes_) {
        auto node = resolve(target);
        if (!node || !mounted(target))
            continue;
        auto state = node->subcomposition.upgrade();
        if (state.is_some() && state->get()->guard.alive() && state->get()->request.is_some() &&
            !state->get()->dispatched)
            ready.push(rstd::move(*state));
    }
    usize dispatched {};
    for (auto &state : ready) {
        if (!state->guard.alive() || state->request.is_none())
            continue;
        auto node = resolve(state->target);
        if (!node || !mounted(state->target) || node->mount_generation != state->mount)
            continue;
        auto current = node->subcomposition.upgrade();
        if (current.is_none() || current->get() != state.get())
            continue;
        auto request = *state->request;
        state.get()->dispatched = true;
        auto result = state.get()->callback->operator()(request);
        if (result.is_err()) {
            state.get()->dispatched = false;
            return Err(result.unwrap_err());
        }
        ++dispatched;
    }
    return Ok(dispatched);
}

void UiDocument::report_subcomposition_limit() {
    for (const auto &request : subcomposition_requests())
        layout_diagnostics_.push({ request.target, LayoutIssue::Limit, "subcompose"_str, "request_limit"_str });
}

void UiDocument::close_subcompositions() {
    for (auto target : subcomposition_nodes_) {
        auto node = resolve(target);
        if (!node)
            continue;
        auto state = node->subcomposition.upgrade();
        if (state.is_some())
            state->get()->guard.disconnect();
        node->subcomposition = {};
    }
    subcomposition_nodes_.clear();
}
}
