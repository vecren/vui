module vui;
import :state.observation;
import :state.graph;
import :state.tracking;
import rstd;
using namespace rstd::prelude;
using rstd::rc::Rc;

namespace vui::state {
auto ReadCapture::contains(NodeId value) const -> bool {
    for (const auto &read : reads)
        if (read.value == value)
            return true;
    return false;
}

auto ReadCapture::observed(const GraphView &graph, const NodeId &value, Version version) -> Option<StateError> {
    if (error || contains(value))
        return error;
    if (parent_)
        error = parent_->observed(graph, value, version);
    if (!error)
        reads.push({ graph, value, version });
    return error;
}

void ReadObservation::Scope::failed(const GraphView &graph, const NodeId &value, Version version, StateError) {
    // A failed computed value can become readable after an upstream change.
    observed(graph, value, version);
}

auto ReadObservation::Scope::publish(const Rc<Scope> &self, bool success) -> Option<StateError> {
    Vec<Watch> additions;
    for (const auto &read : reads) {
        bool present = false;
        for (const auto &watch : watches)
            if (watch.id == read.value && watch.subscription.alive()) {
                present = true;
                break;
            }
        if (present)
            continue;
        auto next = read.graph.watch(read.value, [weak = self.downgrade()](Invalidation change) {
            auto scope = weak.upgrade();
            if (!scope || (*scope)->pending)
                return;
            auto &receiver = *scope->get();
            receiver.pending = true;
            receiver.notifying = true;
            (*receiver.notify)(change);
            receiver.notifying = false;
        });
        if (next.is_err())
            return Some(next.unwrap_err());
        additions.push({ read.value, next.unwrap(), success });
    }
    // Only the last success and the current attempt can trigger a retry.
    watches.retain([&](const Watch &watch) {
        return watch.subscription.alive() && ((!success && watch.committed) || contains(watch.id));
    });
    if (success)
        for (auto &watch : watches)
            watch.committed = true;
    for (auto &watch : additions)
        watches.push(rstd::move(watch));
    return None();
}

void ReadObservation::clear() {
    if (scope_) {
        scope_.get()->cleared = true;
        scope_.get()->watches.clear();
    }
}

auto ReadObservation::operator=(ReadObservation &&other) -> ReadObservation & {
    if (this != &other) {
        clear();
        scope_ = rstd::move(other.scope_);
    }
    return *this;
}
} // namespace vui::state
