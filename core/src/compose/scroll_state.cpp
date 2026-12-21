module;
#include <rstd/macro.hpp>

module vui.compose;
import :scroll_state;
import :controls;
import :runtime;
using namespace rstd::prelude;
using rstd::rc::Rc;
using rstd::rc::Weak;

namespace vui::compose {
namespace {
auto boundaries(ScrollPosition value) -> ScrollAvailability {
    return { value.offset < value.maximum, value.offset > 0 };
}

auto point(Scalar offset, bool horizontal) -> Point {
    return horizontal ? Point { offset, 0 } : Point { 0, offset };
}
}

struct ScrollStateData {
    struct Observation {
        state::Graph graph;
        Option<state::Cell<ScrollPosition>> position;
        Option<state::Cell<ScrollAvailability>> availability;
    };
    Rc<Observation> observation;
    ScrollPosition position;
    Scalar saved {};
    Weak<ComposeSignal> signal;
    BindingGuard binding;
    UiId id {};
    bool horizontal {};

    auto observe() -> Result<empty, state::StateError> {
        if (!observation) {
            auto data = rstd::rc::make_rc<Observation>();
            auto batch = rstd_try(state::ObservationBatch::begin(data.get()->graph.view()));
            data.get()->position = Some(rstd_try(batch.cell(position)));
            data.get()->availability = Some(rstd_try(batch.cell(boundaries(position))));
            batch.publish();
            observation = rstd::move(data);
        }
        return Ok(empty {});
    }

    auto publish(ScrollPosition next) -> Result<empty, state::StateError> {
        saved = next.offset;
        if (position == next)
            return Ok(empty {});
        if (!observation) {
            position = next;
            return Ok(empty {});
        }
        auto batch = rstd_try(state::begin_update(observation->graph.view()));
        rstd_try(batch.set(*observation->position, ScrollPosition(next)));
        if (boundaries(position) != boundaries(next))
            rstd_try(batch.set(*observation->availability, boundaries(next)));
        rstd_try(batch.commit());
        position = next;
        return Ok(empty {});
    }

    void changed(ViewportMetrics metrics) {
        auto result = publish(horizontal ? ScrollPosition { metrics.offset.x, metrics.maximum.x }
                                         : ScrollPosition { metrics.offset.y, metrics.maximum.y });
        if (!result)
            if (auto live = signal.upgrade())
                live->get()->report(state_error(result.unwrap_err()));
    }
};

ScrollState::ScrollState() : data_(rstd::rc::make_rc<ScrollStateData>()) {}
ScrollState::ScrollState(const ScrollState &) = default;
ScrollState::ScrollState(ScrollState &&) noexcept = default;
auto ScrollState::operator=(const ScrollState &) -> ScrollState & = default;
auto ScrollState::operator=(ScrollState &&) noexcept -> ScrollState & = default;
ScrollState::~ScrollState() = default;
auto ScrollState::same_instance(const ScrollState &other) const -> bool { return data_.get() == other.data_.get(); }

auto ScrollState::position_value() const -> Result<state::Value<ScrollPosition>, state::StateError> {
    auto owner = data_.clone();
    rstd_try(owner.get()->observe());
    return Ok(owner->observation->position->value());
}

auto ScrollState::scroll_availability_value() const -> Result<state::Value<ScrollAvailability>, state::StateError> {
    auto owner = data_.clone();
    rstd_try(owner.get()->observe());
    return Ok(owner->observation->availability->value());
}

auto ScrollState::scroll_to(Scalar offset) const -> Result<empty, UiError> {
    return animate_scroll_to(offset, 0);
}

auto ScrollState::animate_scroll_to(Scalar offset, Serial duration_ns) const -> Result<empty, UiError> {
    if (!finite(offset))
        return Err(UiError::InvalidValue);
    auto owner = data_.clone();
    auto live = owner->signal.upgrade();
    if (!owner->binding.alive() || !live || live->get()->closed || !live->get()->lifetime.alive()) {
        owner.get()->saved = offset;
        return Ok(empty {});
    }
    auto &doc = *live->get()->document;
    const auto target = point(offset, owner->horizontal);
    if (!duration_ns)
        return ScrollView::set_offset(doc, owner->id, target);
    rstd_try(ScrollView::animate_offset(doc, owner->id, target, duration_ns));
    return Ok(empty {});
}

struct ScrollBinding {
    struct Node {
        Rc<ScrollStateData> owner;
        Binding metrics;
        bool horizontal {}, attached {};

        auto connect(BehaviorContext &context) -> ComposeResult<empty> {
            if (owner->binding.alive())
                return Err(ComposeError(ComposeStage::Effect, Some(UiError::PropertyOwned)));
            auto &doc = context.document();
            auto id = context.target();
            auto bound = ScrollView::on_metrics_changed(doc, id, [weak = owner.downgrade()](ViewportMetrics value) {
                if (auto live = weak.upgrade())
                    live->get()->changed(value);
            });
            if (!bound)
                return Err(ComposeError(ComposeStage::Effect, Some(bound.unwrap_err())));
            auto request = ScrollView::set_offset(doc, id, point(owner->saved, horizontal));
            if (!request)
                return Err(ComposeError(ComposeStage::Effect, Some(request.unwrap_err())));
            metrics = bound.unwrap();
            owner.get()->binding = metrics.guard();
            owner.get()->signal = context.signal();
            owner.get()->id = id;
            owner.get()->horizontal = horizontal;
            if (auto current = ScrollView::metrics(doc, id))
                owner.get()->changed(current.unwrap());
            return Ok(empty {});
        }

        auto attach(BehaviorContext &context, Weak<Node> receiver) -> ComposeResult<EffectLease> {
            rstd_try(connect(context));
            attached = true;
            return Ok(EffectLease([receiver = rstd::move(receiver)] {
                if (auto node = receiver.upgrade()) {
                    node->get()->attached = false;
                    node->get()->metrics.disconnect();
                }
            }));
        }
    };
    ScrollState state;
    bool horizontal;

    auto create() const -> ComposeResult<Node> { return Ok(Node { state.data_.clone(), {}, horizontal }); }
    auto update(Node &node, BehaviorContext &context) const -> ComposeResult<empty> {
        if (node.owner.get() != state.data_.get() || node.horizontal != horizontal) {
            node.metrics.disconnect();
            node.owner = state.data_.clone();
            node.horizontal = horizontal;
        }
        if (node.attached && !node.metrics.alive())
            return node.connect(context);
        return Ok(empty {});
    }
};

auto scroll_view(Element content, ScrollStyle style, const ScrollState &state, rstd::source_location source) -> Element {
    if (style.axes.horizontal == style.axes.vertical)
        fail(ComposeError(ComposeStage::Evaluation, Some(UiError::InvalidValue)), source);
    return scroll_view(rstd::move(content), style, source).behavior(ScrollBinding { state, style.axes.horizontal });
}
}
