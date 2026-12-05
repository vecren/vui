module vui.compose;
import :constraints;
using namespace rstd::prelude;
using rstd::rc::Rc;

namespace vui::compose::compiler {
struct ConstraintsTag {};
struct ConstraintContentTag {};
struct ConstraintBoundary {
    Option<SubcompositionLease> lease;
};
struct ConstraintParameters final : ComponentParameters {
    Rc<ConstraintBody> body;
    Option<LayoutConstraints> constraints;
    ConstraintParameters(Rc<ConstraintBody> value, Option<LayoutConstraints> limits = {})
        : body(rstd::move(value)), constraints(limits) {}
    auto type() const -> rstd::any::TypeId override { return rstd::any::TypeId::of<ConstraintParameters>(); }
    auto equal(const ComponentParameters &other) const -> bool override {
        if (other.type() != type())
            return false;
        const auto &value = static_cast<const ConstraintParameters &>(other);
        return body.get() == value.body.get() && constraints == value.constraints;
    }
};

struct ConstraintBoundaryElement {
    Rc<ConstraintBoundary> owner;
    State<Option<SubcompositionRequest>> state;
    auto prepare(PrepareContext &context, Option<UiId> previous, NodeStyle style) -> ComposeResult<UiNodeRef> {
        auto node =
            previous.is_some() ? context.edit().existing(*previous) : context.edit().create(LayoutKind::Stack, style);
        context.style(node, style);
        auto target = context.target();
        context.on_mount(
            [owner = owner, state = state, target](CommittedContext &committed) mutable -> ComposeResult<EffectLease> {
                auto id = target.id();
                if (id.is_err())
                    return Err(id.unwrap_err());
                auto bound = committed.session().document().bind_subcomposition(
                    id.unwrap(),
                    [state](SubcompositionRequest request) -> Result<empty, UiError> {
                        auto written = state.set(Some(request));
                        if (written.is_err())
                            return Err(written.unwrap_err().stage == ComposeStage::Closed ? UiError::Cancelled
                                                                                          : UiError::InvalidValue);
                        return Ok(empty {});
                    });
                if (bound.is_err())
                    return Err(ComposeError(ComposeStage::Effect, Some(bound.unwrap_err())));
                owner.get()->lease = Some(bound.unwrap());
                return Ok(EffectLease([owner]() mutable {
                    owner.get()->lease = None();
                }));
            });
        return Ok(node);
    }
};

auto constraint_element(Key key, Rc<ConstraintBody> body, rstd::source_location source) -> Element {
    auto parameters = Rc<ComponentParameters>(new ConstraintParameters(body));
    return component<ConstraintsTag>(
        rstd::move(key),
        [body = rstd::move(body), source](CompositionContext &context) mutable -> Element {
            auto state = require(context.state<Option<SubcompositionRequest>>(Key { 1 }, None()));
            auto boundary =
                require(context.remember<Rc<ConstraintBoundary>>(Key { 2 }, []() -> ComposeResult<Rc<ConstraintBoundary>> {
                    return Ok(rstd::rc::make_rc<ConstraintBoundary>());
                }));
            auto owner = require(boundary.get())->clone();
            auto request = require(context.read(state.value())).value();
            Vec<Element> children;
            if (request.is_some()) {
                children.push(component<ConstraintContentTag>(
                    Key { 1 },
                    [body, constraints = request->constraints](CompositionContext &child) mutable {
                        return body.get()->invoke->operator()(child, constraints);
                    },
                    source,
                    Rc<ComponentParameters>(new ConstraintParameters(body, Some(request->constraints)))));
                context.on_commit([owner, request = *request](CommittedContext &committed) -> ComposeResult<empty> {
                    if (owner->lease.is_none())
                        return Err(ComposeError(ComposeStage::Action, Some(UiError::Cancelled)));
                    auto completed = committed.session().document().complete_subcomposition(*owner->lease, request);
                    if (completed.is_err())
                        return Err(ComposeError(ComposeStage::Action, Some(completed.unwrap_err())));
                    return Ok(empty {});
                });
            }
            return element(ConstraintBoundaryElement { owner, state }, rstd::move(children), source);
        },
        source,
        rstd::move(parameters));
}
}

namespace vui::compose {
namespace {
struct MeasureRequest {
    SubcompositionRequest request;
    LayoutMeasurements measurements;
    friend auto operator==(const MeasureRequest &, const MeasureRequest &) -> bool = default;
};

struct MeasureBinding {
    struct Node {
        Rc<compiler::ConstraintBoundary> owner;
        compose::State<Option<MeasureRequest>> requested;
        bool attached {};

        auto connect(BehaviorContext &context) -> ComposeResult<empty> {
            auto lease = context.document().bind_measurement_subcomposition(
                context.target(),
                [requested = requested](SubcompositionRequest request, const LayoutMeasurements &measured)
                    -> Result<empty, UiError> {
                    auto written = requested.set(Some(MeasureRequest { request, measured }));
                    if (written.is_err())
                        return Err(written.unwrap_err().stage == ComposeStage::Closed ? UiError::Cancelled
                                                                                      : UiError::InvalidValue);
                    return Ok(empty {});
                });
            if (lease.is_err())
                return Err(ComposeError(ComposeStage::Effect, Some(lease.unwrap_err())));
            owner.get()->lease = Some(lease.unwrap());
            return Ok(empty {});
        }

        auto attach(BehaviorContext &context, rstd::rc::Weak<Node> receiver) -> ComposeResult<EffectLease> {
            auto connected = connect(context);
            if (connected.is_err())
                return Err(connected.unwrap_err());
            attached = true;
            return Ok(EffectLease([receiver = rstd::move(receiver)] {
                if (auto live = receiver.upgrade()) {
                    live->get()->attached = false;
                    live->get()->owner.get()->lease = None();
                }
            }));
        }
    };
    Rc<compiler::ConstraintBoundary> owner;
    compose::State<Option<MeasureRequest>> requested;

    auto create() const -> ComposeResult<Node> { return Ok(Node { owner.clone(), requested }); }
    auto update(Node &node, BehaviorContext &context) const -> ComposeResult<ModifierChange> {
        if (node.owner.get() != owner.get() || node.requested.value().id() != requested.value().id()) {
            if (node.attached)
                node.owner.get()->lease = None();
            node.owner = owner;
            node.requested = requested;
        }
        if (node.attached && !node.owner->lease) {
            auto connected = node.connect(context);
            if (connected.is_err())
                return Err(connected.unwrap_err());
        }
        return Ok(ModifierChange::None);
    }
};
} // namespace

auto layout_measurements(CompositionContext &context, Key key) -> ComposeResult<LayoutMeasurementFeedback> {
    auto requested = context.state<Option<MeasureRequest>>(Key(key), None());
    if (requested.is_err())
        return Err(requested.unwrap_err());
    auto state = requested.unwrap();
    auto boundary = context.remember<Rc<compiler::ConstraintBoundary>>(
        Key(key),
        []() -> ComposeResult<Rc<compiler::ConstraintBoundary>> {
            return Ok(rstd::rc::make_rc<compiler::ConstraintBoundary>());
        });
    if (boundary.is_err())
        return Err(boundary.unwrap_err());
    auto opened = boundary.unwrap().get();
    if (opened.is_err())
        return Err(opened.unwrap_err());
    auto owner = opened.unwrap()->clone();
    auto observed = context.read(state.value());
    if (observed.is_err())
        return Err(observed.unwrap_err());
    const auto &current = observed->value();
    if (current) {
        context.on_commit([owner, request = current->request](CommittedContext &committed) -> ComposeResult<empty> {
            if (!owner->lease || owner->lease->request() != Some(request))
                return Ok(empty {});
            auto completed = committed.session().document().complete_subcomposition(*owner->lease, request);
            if (completed.is_err())
                return Err(ComposeError(ComposeStage::Action, Some(completed.unwrap_err())));
            return Ok(empty {});
        });
    }
    auto measured = current ? Some(LayoutMeasurements(current->measurements)) : None<LayoutMeasurements>();
    return Ok(LayoutMeasurementFeedback(rstd::move(measured),
                                        BehaviorDeclaration(MeasureBinding { rstd::move(owner), state })));
}
}
