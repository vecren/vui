module vui.compose;
import :constraints;
using namespace rstd::prelude;
using rstd::rc::Rc;

namespace vui::compose::compiler {
struct ConstraintsTag {};
struct ConstraintContentTag {};
constexpr Serial constraint_slot = 1;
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

auto constraint_content(Rc<ConstraintBody> body, LayoutConstraints constraints, rstd::source_location source)
    -> Element {
    auto parameters = Rc<ComponentParameters>(new ConstraintParameters(body, Some(constraints)));
    return component<ConstraintContentTag>(
        Key { constraint_slot },
        [body = rstd::move(body), constraints](CompositionContext &context) mutable {
            return body.get()->invoke->operator()(context, constraints);
        },
        source,
        rstd::move(parameters));
}

struct ConstraintBoundary {
    Rc<ConstraintBody> body;
    rstd::source_location source;
    Option<SubcomposeSlots> slots;
    Option<SubcompositionLease> lease;
    Option<LayoutConstraints> completed;

    auto content(LayoutConstraints constraints) const -> Element {
        return constraint_content(body.clone(), constraints, source);
    }

    auto submit(LayoutConstraints constraints, CommitAction committed) const -> ComposeResult<empty> {
        Vec<SubcomposeSlot> children;
        children.push({ constraint_slot, Some(content(constraints)) });
        return slots->submit(rstd::move(children), rstd::move(committed));
    }

    auto pending() const -> Option<SubcompositionRequest> {
        return lease ? lease->request() : None<SubcompositionRequest>();
    }

    auto refresh_content() const -> ComposeResult<empty> {
        if (!slots || !lease || !completed || pending())
            return Ok(empty {});
        return submit(*completed, CommitAction::make([](CommittedContext &) -> ComposeResult<empty> {
            return Ok(empty {});
        }));
    }
};

auto complete_constraint(rstd::rc::Weak<ConstraintBoundary> owner, SubcompositionRequest request,
                         Rc<ConstraintBody> body) -> CommitAction {
    return CommitAction::make([owner = rstd::move(owner), request, body = rstd::move(body)](CommittedContext &committed)
                                  -> ComposeResult<empty> {
        auto live = owner.upgrade();
        if (!live || !live->get()->lease || live->get()->lease->request() != Some(request))
            return Ok(empty {});
        auto completed = committed.session().document().complete_subcomposition(*live->get()->lease, request);
        if (completed.is_err())
            return Err(ComposeError(ComposeStage::Action, Some(completed.unwrap_err())));
        if (completed.unwrap()) {
            live->get()->completed = Some(LayoutConstraints(request.constraints));
            if (live->get()->body.get() != body.get())
                return (*live)->refresh_content();
        }
        return Ok(empty {});
    });
}

auto submit_constraint(const Rc<ConstraintBoundary> &owner, SubcompositionRequest request) -> ComposeResult<empty> {
    return owner->submit(request.constraints, complete_constraint(owner.downgrade(), request, owner->body.clone()));
}

struct ConstraintBoundaryElement {
    Rc<ConstraintBoundary> owner;
    auto prepare(PrepareContext &context, Option<UiId> previous, NodeStyle style) -> ComposeResult<UiNodeRef> {
        auto node =
            previous.is_some() ? context.edit().existing(*previous) : context.edit().create(LayoutKind::Stack, style);
        context.style(node, style);
        auto target = context.target();
        auto slots = context.layout_subcompose_slots();
        context.on_mount(
            [owner = owner, target, slots = rstd::move(slots)](CommittedContext &committed) mutable
                -> ComposeResult<EffectLease> {
                auto id = target.id();
                if (id.is_err())
                    return Err(id.unwrap_err());
                auto *session = &committed.session();
                auto weak = owner.downgrade();
                using Fallback = Box<rstd::dyn<rstd::FnMut<Result<empty, UiError>(SubcompositionRequest)>>>;
                auto bound = session->document().bind_layout_subcomposition(
                    id.unwrap(),
                    Fallback::make([weak](SubcompositionRequest request) -> Result<empty, UiError> {
                        auto live = weak.upgrade();
                        if (!live || !live->get()->slots)
                            return Err(UiError::Cancelled);
                        auto submitted = submit_constraint(*live, request);
                        if (submitted.is_err()) {
                            auto error = submitted.unwrap_err();
                            return Err(error.ui.unwrap_or(error.stage == ComposeStage::Closed ? UiError::Cancelled
                                                                                              : UiError::InvalidValue));
                        }
                        return Ok(empty {});
                    }),
                    LayoutSubcompositionMeasure::make(
                        [weak, session](SubcompositionRequest request)
                            -> Result<Option<LayoutSubcompositionDraft>, UiError> {
                            auto live = weak.upgrade();
                            if (!live || !live->get()->slots)
                                return Err(UiError::Cancelled);
                            return (*live)->slots->measure(*session, request, (*live)->content(request.constraints), complete_constraint(weak, request, live->get()->body.clone()));
                        }));
                if (bound.is_err())
                    return Err(ComposeError(ComposeStage::Effect, Some(bound.unwrap_err())));
                owner.get()->slots = Some(rstd::move(slots));
                owner.get()->lease = Some(bound.unwrap());
                return Ok(EffectLease([owner]() mutable {
                    owner.get()->lease = None();
                    owner.get()->slots = None();
                    owner.get()->completed = None();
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
            auto boundary =
                require(context.remember<Rc<ConstraintBoundary>>(Key { 2 }, [&]() -> ComposeResult<Rc<ConstraintBoundary>> {
                    return Ok(rstd::rc::make_rc<ConstraintBoundary>(ConstraintBoundary { body.clone(), source, {}, {}, {} }));
                }));
            auto owner = require(boundary.get())->clone();
            if (owner->body.get() != body.get() || owner->pending()) {
                context.on_commit([owner, body, source](CommittedContext &) mutable -> ComposeResult<empty> {
                    owner.get()->body = body.clone();
                    owner.get()->source = source;
                    // Replacing the declaration discards its queued slots but keeps the document request.
                    if (auto request = owner->pending())
                        return submit_constraint(owner, *request);
                    return owner->refresh_content();
                });
            }
            return element(ConstraintBoundaryElement { owner }, {}, source);
        },
        source,
        rstd::move(parameters));
}
}

namespace vui::compose {
namespace {
struct MeasurementBoundary {
    Option<SubcompositionLease> lease;
};

struct MeasureRequest {
    SubcompositionRequest request;
    LayoutMeasurements measurements;
    friend auto operator==(const MeasureRequest &, const MeasureRequest &) -> bool = default;
};

struct MeasureBinding {
    struct Node {
        Rc<MeasurementBoundary> owner;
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
    Rc<MeasurementBoundary> owner;
    compose::State<Option<MeasureRequest>> requested;

    auto create() const -> ComposeResult<Node> { return Ok(Node { owner.clone(), requested }); }
    auto update(Node &node, BehaviorContext &context) const -> ComposeResult<empty> {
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
        return Ok(empty {});
    }
};
} // namespace

auto layout_measurements(CompositionContext &context, Key key) -> ComposeResult<LayoutMeasurementFeedback> {
    auto requested = context.state<Option<MeasureRequest>>(Key(key), None());
    if (requested.is_err())
        return Err(requested.unwrap_err());
    auto state = requested.unwrap();
    auto boundary = context.remember<Rc<MeasurementBoundary>>(
        Key(key),
        []() -> ComposeResult<Rc<MeasurementBoundary>> {
            return Ok(rstd::rc::make_rc<MeasurementBoundary>());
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
