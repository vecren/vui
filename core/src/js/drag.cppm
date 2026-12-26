export module vui.js:drag;
import :engine;
import :events;
import vui.compose;
import vecjs;
using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::rc::Rc;
using rstd::rc::Weak;

namespace vui::js::detail {
namespace {
struct DragEvent {
    Stored data;
    Point origin, position;

    void send(const Callback &handler, Point local, bool dropped = false) const {
        handler.invoke([&](Engine &vm) {
            return frozen_record(vm, [&](auto define) {
                define("data"_str, data.get());
                define("x"_str, Value::number(position.x));
                define("y"_str, Value::number(position.y));
                define("localX"_str, Value::number(local.x));
                define("localY"_str, Value::number(local.y));
                define("startX"_str, Value::number(origin.x));
                define("startY"_str, Value::number(origin.y));
                define("dropped"_str, Value::boolean(dropped));
            });
        });
    }
    void send(const Option<Callback> &handler, Point local, bool dropped = false) const {
        if (handler)
            send(*handler, local, dropped);
    }
};

struct DropHandlers {
    Callback drop;
    Option<Callback> enter, over, leave;
};

struct DropTarget {
    struct Node {
        Rc<DropHandlers> handlers;
        bool attached {};

        auto attach(cx::BehaviorContext &context, Weak<Node> receiver) -> cx::ComposeResult<cx::EffectLease> {
            auto &doc = context.document();
            auto key = NodeStateKey::of<DropTarget>();
            auto id = context.target();
            if (auto *slot = doc.state<Weak<Node>>(id, key))
                *slot = receiver.clone();
            else {
                auto stored = doc.attach_state(id, receiver.clone(), key);
                if (!stored)
                    return Err(cx::ComposeError(cx::ComposeStage::Effect, Some(stored.unwrap_err())));
            }
            attached = true;
            return Ok(cx::EffectLease([receiver = rstd::move(receiver)] {
                if (auto live = receiver.upgrade())
                    live->get()->attached = false;
            }));
        }
    };
    Rc<DropHandlers> handlers;
    auto create() const -> cx::ComposeResult<Node> { return Ok(Node { handlers }); }
    auto update(Node &node, cx::BehaviorContext &) const -> cx::ComposeResult<empty> {
        node.handlers = handlers;
        return Ok(empty {});
    }
};

struct DropHit {
    Weak<DropTarget::Node> receiver;
    Transform inverse;

    auto target() const -> Rc<DropTarget::Node> {
        auto live = receiver.upgrade();
        return live && live->get()->attached ? live.unwrap() : Rc<DropTarget::Node> {};
    }
};

auto hit_target(UiSession &session, const Engine &vm, Point position) -> DropHit {
    auto &router = session.input();
    auto snapshot = router.snapshot();
    if (!snapshot)
        return {};
    auto cursor = HitTest::target_at(*snapshot, position);
    while (cursor) {
        auto id = *cursor;
        cursor = snapshot->get(id)->parent;
        auto *slot = session.document().state<Weak<DropTarget::Node>>(id, NodeStateKey::of<DropTarget>());
        if (!slot)
            continue;
        auto live = slot->upgrade();
        if (!live || !live->get()->attached || live->get()->handlers->drop.owner.get() != &vm ||
            !router.pointer_available(id))
            continue;
        auto matrix = snapshot->local_to_surface(id);
        if (auto inverse = matrix ? matrix->inverse() : None<Transform>())
            return { slot->clone(), inverse.unwrap() };
    }
    return {};
}

struct DragHandlers {
    Rc<Engine> owner;
    Stored data;
    Option<Callback> start, move, end, cancel;
};

struct Gesture {
    PointerKey key;
    DragEvent event;
    Point local {};
    bool claiming {}, active {};
    DropHit hit {};

    void leave() {
        if (auto target = hit.target())
            event.send(target->handlers->leave, hit.inverse.map(event.position));
        hit = {};
    }

    auto update(DropHit next, bool moved, bool release) -> bool {
        auto target = next.target();
        const auto point = next.inverse.map(event.position);
        const bool changed = target.get() != hit.target().get();
        const bool over = moved || changed || point != hit.inverse.map(event.position);
        if (changed) {
            leave();
            if (target)
                event.send(target->handlers->enter, point);
        }
        hit = rstd::move(next);
        if (!target)
            return false;
        if (release)
            event.send(target->handlers->drop, point);
        else if (over)
            event.send(target->handlers->over, point);
        return release;
    }
};

struct DragSource {
    struct Node {
        Rc<DragHandlers> handlers;
        UiSession *session {};
        PanRecognizer pan {};
        Option<Gesture> gesture;

        void cancel_drag() {
            pan = PanRecognizer {};
            if (auto current = gesture.take(); current && current->active) {
                current->leave();
                current->event.send(handlers->cancel, current->local);
            }
        }

        auto observe(InputContext &context, const InputPacket &packet) -> InputDecision {
            const auto &input = packet.input;
            auto primary = input.pointer_kind == PointerKind::Touch || input.button == PointerButton::Primary;
            if (input.type == EventType::PointerDown) {
                if (gesture && gesture->key == context.pointer())
                    return {};
                if (gesture || !primary)
                    return InputDecision::reject();
                gesture = Some(Gesture { context.pointer(), { handlers->data, input.position, input.position } });
            }
            if (!gesture || gesture->key != context.pointer())
                return InputDecision::reject();
            if (gesture->active)
                return {};
            if (input.type == EventType::PointerUp) {
                if (primary) {
                    cancel_drag();
                    return InputDecision::reject();
                }
                return {};
            }
            auto decision = pan.observe(context, packet);
            gesture->claiming = decision.state == InputDecisionState::Accept;
            return decision;
        }

        void cancel(InputContext &context, CancelReason) {
            if (gesture && gesture->key == context.pointer())
                cancel_drag();
        }

        void handle(EventContext &context, const RoutedEvent &event) {
            const auto &input = event.input;
            if (!gesture || gesture->key != PointerKey { input.device, input.pointer })
                return;
            auto &current = *gesture;
            const bool moved = !current.active || current.event.position != input.position || current.local != event.local;
            current.event.position = input.position;
            current.local = event.local;
            if (input.type == EventType::PointerCancel || input.type == EventType::CaptureLost) {
                // The previous pointer owner loses capture before the pan winner gains it.
                if (current.active || !current.claiming)
                    cancel_drag();
                return;
            }
            bool release = input.type == EventType::PointerUp;
            if (release && input.pointer_kind != PointerKind::Touch && input.button != PointerButton::Primary)
                return;
            if (!current.active) {
                if (!current.claiming || release)
                    return;
                current.active = true;
                if (auto *button = context.document().state<ButtonState>(event.current))
                    button->suppress_pointer_click(current.key);
                current.event.send(handlers->start, current.local);
            }
            context.prevent_default();
            context.stop_propagation();
            if (!release && moved)
                current.event.send(handlers->move, current.local);
            auto dropped = current.update(hit_target(*session, *handlers->owner.get(), input.position), moved, release);
            if (release) {
                current.leave();
                current.event.send(handlers->end, current.local, dropped);
                gesture = None();
                pan = PanRecognizer {};
            }
        }

        auto attach(cx::BehaviorContext &context, Weak<Node> receiver) -> cx::ComposeResult<cx::EffectLease> {
            session = &context.session();
            auto &router = session->input();
            auto arena = router.arena().bind(context.target(), receiver.clone());
            if (!arena)
                return Err(cx::ComposeError(cx::ComposeStage::Effect));
            Vec<Binding> bindings;
            bindings.push(rstd::move(arena->binding));
            for (auto type : { EventType::PointerMove, EventType::PointerUp, EventType::PointerCancel, EventType::CaptureLost }) {
                auto link = router.bind_on(context.target(), type, receiver.clone(), [](Node &node, EventContext &context, const RoutedEvent &event) {
                    node.handle(context, event);
                });
                if (!link)
                    return Err(cx::ComposeError(cx::ComposeStage::Effect));
                bindings.push(link.unwrap());
            }
            return Ok(cx::EffectLease([receiver = rstd::move(receiver), bindings = rstd::move(bindings)]() mutable {
                if (auto live = receiver.upgrade())
                    live->get()->cancel_drag();
                bindings.clear();
            }));
        }
    };
    Rc<DragHandlers> handlers;
    auto create() const -> cx::ComposeResult<Node> { return Ok(Node { handlers }); }
    auto update(Node &node, cx::BehaviorContext &) const -> cx::ComposeResult<empty> {
        if (node.handlers->owner.get() != handlers->owner.get())
            node.cancel_drag();
        node.handlers = handlers;
        return Ok(empty {});
    }
};
}
}

export namespace vui::js::detail {
auto with_drag(cx::Element value, const Props &props, cx::CompositionContext &scope) -> cx::Element {
    auto handler = [&](ref<str> key) -> Option<Callback> {
        return props.get(key).is_undefined() ? None<Callback>() : Some(Callback(props, key, scope));
    };
    const auto drop = !props.get("onDrop"_str).is_undefined();
    auto data = props.get("dragData"_str);
    if ((!drop && data.is_undefined()) || !props.boolean("enabled"_str, true))
        return value;
    if (drop) {
        DropHandlers callbacks { Callback(props, "onDrop"_str, scope), handler("onDragEnter"_str), handler("onDragOver"_str), handler("onDragLeave"_str) };
        value = rstd::move(value).behavior(DropTarget { rstd::rc::make_rc<DropHandlers>(rstd::move(callbacks)) });
    }
    if (!data.is_undefined()) {
        DragHandlers callbacks { props.engine.clone(), props.engine.get()->pin(data), handler("onDragStart"_str), handler("onDragMove"_str), handler("onDragEnd"_str), handler("onDragCancel"_str) };
        value = rstd::move(value).behavior(DragSource { rstd::rc::make_rc<DragHandlers>(rstd::move(callbacks)) });
    }
    return value;
}
}
