export module vui.js:scroll;
import :engine;
import vui.compose;
import vecjs;
import vecjs.host;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::rc::Rc;

namespace vui::js::detail {
namespace {
template <class T>
auto observe(const state::Value<T> &source) -> T {
    auto *scope = cx::compiler::current();
    auto value = scope ? cx::require(scope->read(source)) : cx::require(state::read(source), cx::state_error);
    return value.value();
}

auto lazy(Engine &vm, const Value &self) -> cx::LazyState & {
    return get_handle<cx::LazyState>(vm, self, "expected a LazyState"_str);
}

auto layout(const cx::LazyState &value) -> cx::LazyLayoutInfo {
    if (!cx::compiler::current())
        return value.layout_info();
    return observe(cx::require(value.layout_info_value(), cx::state_error));
}

auto index_arg(const Value &value) -> Index {
    return require_native(vecjs::host::decode_native<u32>(value)).to_primitive();
}

auto number_arg(slice<Value> args, usize at, Scalar fallback) -> Scalar {
    if (at >= args.len() || args[at].is_Undefined())
        return fallback;
    cx::require(args[at].is_Number() && finite(args[at].as_Number().value), "expected a finite number"_str);
    return args[at].as_Number().value;
}

auto duration(slice<Value> args, usize at) -> Serial {
    auto ms = number_arg(args, at, 250);
    cx::require(ms >= 0 && ms <= 4'294'967'295., "invalid scroll duration"_str);
    return Serial(ms * 1'000'000);
}

void require_scroll(slice<Value> args) {
    cx::require(!cx::compiler::current(), "cannot scroll while composing"_str);
    cx::require(!args.is_empty() && !args[usize()].is_Undefined(), "missing scroll target"_str);
}

struct ScrollPosition {
    Scalar offset {}, maximum {};
    friend auto operator==(const ScrollPosition &, const ScrollPosition &) -> bool = default;
};

struct Viewport {
    state::Graph graph;
    state::Cell<ScrollPosition> position { cx::require(graph.cell(ScrollPosition {}), cx::state_error) };
    state::Cell<cx::LazyScrollAvailability> availability {
        cx::require(graph.cell(cx::LazyScrollAvailability {}), cx::state_error)
    };
    Scalar saved {};
    rstd::rc::Weak<cx::ComposeSignal> signal;
    BindingGuard binding;
    UiId id {};

    void changed(ViewportMetrics metrics) {
        const auto y = metrics.offset.y, maximum = metrics.maximum.y;
        saved = y;
        auto batch = state::begin_update(graph.view());
        if (!batch || !batch->set(position, ScrollPosition { y, maximum }) ||
            !batch->set(availability, cx::LazyScrollAvailability { y < maximum, y > 0 }) ||
            !batch->commit()) {
            if (auto live = signal.upgrade())
                live->get()->report(cx::ComposeError(cx::ComposeStage::Effect, Some(UiError::InvalidValue)));
        }
    }

    void scroll(Scalar offset, Serial ns) {
        auto live = signal.upgrade();
        if (!binding.alive() || !live || live->get()->closed || !live->get()->lifetime.alive()) {
            saved = offset;
            return;
        }
        auto &doc = *live->get()->document;
        Point target { 0, offset };
        auto ok = ns ? ScrollView::animate_offset(doc, id, target, ns).is_ok()
                     : ScrollView::set_offset(doc, id, target).is_ok();
        cx::require(ok, "cannot scroll this ScrollView"_str);
    }
};

auto viewport(Engine &vm, const Value &self) -> Rc<Viewport> & {
    return get_handle<Rc<Viewport>>(vm, self, "expected a ScrollState"_str);
}

struct ScrollBinding {
    struct Node {
        Rc<Viewport> owner;
        Binding metrics;
        bool attached {};

        auto connect(cx::BehaviorContext &context) -> cx::ComposeResult<empty> {
            if (owner->binding.alive())
                return Err(cx::ComposeError(cx::ComposeStage::Effect, Some(UiError::InvalidValue)));
            auto &doc = context.document();
            auto id = context.target();
            auto bound = ScrollView::on_metrics_changed(doc, id, [weak = owner.downgrade()](ViewportMetrics value) {
                if (auto live = weak.upgrade())
                    live->get()->changed(value);
            });
            if (!bound)
                return Err(cx::ComposeError(cx::ComposeStage::Effect, Some(bound.unwrap_err())));
            auto request = ScrollView::set_offset(doc, id, { 0, owner->saved });
            if (!request)
                return Err(cx::ComposeError(cx::ComposeStage::Effect, Some(request.unwrap_err())));
            metrics = bound.unwrap();
            owner.get()->binding = metrics.guard();
            owner.get()->signal = context.signal();
            owner.get()->id = id;
            if (auto current = ScrollView::metrics(doc, id))
                owner.get()->changed(current.unwrap());
            return Ok(empty {});
        }

        auto attach(cx::BehaviorContext &context, rstd::rc::Weak<Node> receiver) -> cx::ComposeResult<cx::EffectLease> {
            auto ready = connect(context);
            if (!ready)
                return Err(ready.unwrap_err());
            attached = true;
            return Ok(cx::EffectLease([receiver = rstd::move(receiver)] {
                if (auto node = receiver.upgrade()) {
                    node->get()->attached = false;
                    node->get()->metrics.disconnect();
                }
            }));
        }
    };
    Rc<Viewport> owner;

    auto create() const -> cx::ComposeResult<Node> { return Ok(Node { owner.clone(), {} }); }
    auto update(Node &node, cx::BehaviorContext &context) const -> cx::ComposeResult<empty> {
        if (node.owner.get() != owner.get()) {
            node.metrics.disconnect();
            node.owner = owner.clone();
        }
        if (node.attached && !node.metrics.alive())
            return node.connect(context);
        return Ok(empty {});
    }
};

void boundaries(Engine &vm, const Root &object, auto read) {
    handle_property(vm, object, "canScrollForward"_str, [read](Engine &vm, const Value &self, slice<Value>) {
        return Value::Boolean(read(vm, self).can_scroll_forward);
    });
    handle_property(vm, object, "canScrollBackward"_str, [read](Engine &vm, const Value &self, slice<Value>) {
        return Value::Boolean(read(vm, self).can_scroll_backward);
    });
}
}
}

export namespace vui::js::detail {
auto create_lazy_state(Engine &vm, slice<Value> args) -> Value {
    cx::require(args.is_empty(), "createLazyState expects no arguments"_str);
    auto object = make_handle(vm, cx::LazyState {});
    boundaries(vm, object, [](Engine &vm, const Value &self) {
        return observe(cx::require(lazy(vm, self).scroll_availability_value(), cx::state_error));
    });
    handle_property(vm, object, "firstVisibleIndex"_str, [](Engine &vm, const Value &self, slice<Value>) {
        return Value::Number(observe(cx::require(lazy(vm, self).first_visible_index_value(), cx::state_error)));
    });
    handle_property(vm, object, "firstVisibleOffset"_str, [](Engine &vm, const Value &self, slice<Value>) {
        return Value::Number(layout(lazy(vm, self)).first_visible_offset);
    });
    handle_property(vm, object, "lastVisibleIndex"_str, [](Engine &vm, const Value &self, slice<Value>) {
        auto info = layout(lazy(vm, self));
        double last = -1;
        for (const auto &item : info.visible_items())
            last = rstd::cmp::max(last, double(item.index));
        return Value::Number(last);
    });
    handle_property(vm, object, "itemCount"_str, [](Engine &vm, const Value &self, slice<Value>) {
        return Value::Number(layout(lazy(vm, self)).item_count);
    });
    handle_method(vm, object, "nearEnd"_str, 0, [](Engine &vm, const Value &self, slice<Value> args) {
        auto remaining = args.is_empty() || args[usize()].is_Undefined() ? 0 : index_arg(args[usize()]);
        auto &list = lazy(vm, self);
        if (!cx::compiler::current()) {
            auto current = list.current_layout_info();
            return Value::Boolean(current && current->near_end(remaining));
        }
        return Value::Boolean(layout(list).near_end(remaining));
    });
    for (bool animate : { false, true }) {
        handle_method(vm, object, animate ? "animateScrollToItem"_str : "scrollToItem"_str, 1, [animate](Engine &vm, const Value &self, slice<Value> args) {
            require_scroll(args);
            auto &list = lazy(vm, self);
            auto index = index_arg(args[usize()]);
            auto offset = number_arg(args, usize(1), 0);
            auto ns = animate ? duration(args, usize(2)) : 0;
            auto result = ns ? list.animate_scroll_to_item(index, offset, ns)
                             : list.request_scroll_to_item(index, offset);
            cx::require(result.is_ok(), "invalid LazyColumn scroll target"_str);
            return Value {};
        });
    }
    return object.value();
}

auto create_scroll_state(Engine &vm, slice<Value> args) -> Value {
    cx::require(args.is_empty(), "createScrollState expects no arguments"_str);
    auto object = make_handle(vm, rstd::rc::make_rc<Viewport>());
    boundaries(vm, object, [](Engine &vm, const Value &self) {
        return observe(viewport(vm, self)->availability.value());
    });
    handle_property(vm, object, "offset"_str, [](Engine &vm, const Value &self, slice<Value>) {
        return Value::Number(observe(viewport(vm, self)->position.value()).offset);
    });
    handle_property(vm, object, "maxOffset"_str, [](Engine &vm, const Value &self, slice<Value>) {
        return Value::Number(observe(viewport(vm, self)->position.value()).maximum);
    });
    for (bool animate : { false, true }) {
        handle_method(vm, object, animate ? "animateScrollTo"_str : "scrollTo"_str, 1, [animate](Engine &vm, const Value &self, slice<Value> args) {
            require_scroll(args);
            auto value = number_arg(args, usize(), 0);
            auto ns = animate ? duration(args, usize(1)) : 0;
            viewport(vm, self).get()->scroll(value, ns);
            return Value {};
        });
    }
    return object.value();
}

auto scroll_view(cx::Element child, const Props &props) -> cx::Element {
    ScrollStyle style;
    style.viewport_layout.fit_height = props.boolean("fitHeight"_str, false);
    style.user_scroll_enabled = props.boolean("userScrollEnabled"_str, true);
    auto view = cx::scroll_view(rstd::move(child), style);
    auto value = props.get("state"_str);
    if (value.is_Undefined())
        return view;
    auto &owner = viewport(*props.engine.get(), value);
    return rstd::move(view).behavior(ScrollBinding { owner.clone() });
}
}
