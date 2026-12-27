export module vui.js:scroll;
import :engine;
import :native;
import vui.compose;
import vecjs;
import vecjs.host;

using namespace rstd::prelude;
using namespace rstd::literals;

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
    if (at >= args.len() || args[at].is_undefined())
        return fallback;
    cx::require(args[at].is_number() && finite(args[at].as_number()), "expected a finite number"_str);
    return args[at].as_number();
}

auto duration(slice<Value> args, usize at) -> Serial {
    auto ms = number_arg(args, at, 250);
    cx::require(ms >= 0 && ms <= 4'294'967'295., "invalid scroll duration"_str);
    return Serial(ms * 1'000'000);
}

void require_scroll(slice<Value> args) {
    cx::require(!cx::compiler::current(), "cannot scroll while composing"_str);
    cx::require(!args.is_empty() && !args[usize()].is_undefined(), "missing scroll target"_str);
}

auto viewport(Engine &vm, const Value &self) -> cx::ScrollState & {
    return get_handle<cx::ScrollState>(vm, self, "expected a ScrollState"_str);
}

void boundaries(Engine &vm, const Root &object, auto read) {
    handle_property(vm, object, "canScrollForward"_str, [read](Engine &vm, const Value &self, slice<Value>) {
        return Value::boolean(read(vm, self).can_scroll_forward);
    });
    handle_property(vm, object, "canScrollBackward"_str, [read](Engine &vm, const Value &self, slice<Value>) {
        return Value::boolean(read(vm, self).can_scroll_backward);
    });
}
}
}

export namespace vui::js::detail {
auto create_lazy_state(Engine &vm, slice<Value> args) -> Value {
    cx::require(args.is_empty(), "createLazyState expects no arguments"_str);
    auto object = vecjs::host::make_handle(vm.realm, cx::LazyState {});
    boundaries(vm, object, [](Engine &vm, const Value &self) {
        return observe(cx::require(lazy(vm, self).scroll_availability_value(), cx::state_error));
    });
    handle_property(vm, object, "firstVisibleIndex"_str, [](Engine &vm, const Value &self, slice<Value>) {
        return Value::number(observe(cx::require(lazy(vm, self).first_visible_index_value(), cx::state_error)));
    });
    handle_property(vm, object, "firstVisibleOffset"_str, [](Engine &vm, const Value &self, slice<Value>) {
        return Value::number(layout(lazy(vm, self)).first_visible_offset);
    });
    handle_property(vm, object, "lastVisibleIndex"_str, [](Engine &vm, const Value &self, slice<Value>) {
        auto info = layout(lazy(vm, self));
        double last = -1;
        for (const auto &item : info.visible_items())
            last = rstd::cmp::max(last, double(item.index));
        return Value::number(last);
    });
    handle_property(vm, object, "itemCount"_str, [](Engine &vm, const Value &self, slice<Value>) {
        return Value::number(layout(lazy(vm, self)).item_count);
    });
    handle_method(vm, object, "nearEnd"_str, 0, [](Engine &vm, const Value &self, slice<Value> args) {
        auto remaining = args.is_empty() || args[usize()].is_undefined() ? 0 : index_arg(args[usize()]);
        auto &list = lazy(vm, self);
        if (!cx::compiler::current()) {
            auto current = list.current_layout_info();
            return Value::boolean(current && current->near_end(remaining));
        }
        return Value::boolean(layout(list).near_end(remaining));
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
            return Value::undefined();
        });
    }
    return object.get();
}

auto create_scroll_state(Engine &vm, slice<Value> args) -> Value {
    cx::require(args.is_empty(), "createScrollState expects no arguments"_str);
    auto object = vecjs::host::make_handle(vm.realm, cx::ScrollState {});
    boundaries(vm, object, [](Engine &vm, const Value &self) {
        return observe(cx::require(viewport(vm, self).scroll_availability_value(), cx::state_error));
    });
    handle_property(vm, object, "offset"_str, [](Engine &vm, const Value &self, slice<Value>) {
        return Value::number(observe(cx::require(viewport(vm, self).position_value(), cx::state_error)).offset);
    });
    handle_property(vm, object, "maxOffset"_str, [](Engine &vm, const Value &self, slice<Value>) {
        return Value::number(observe(cx::require(viewport(vm, self).position_value(), cx::state_error)).maximum);
    });
    for (bool animate : { false, true }) {
        handle_method(vm, object, animate ? "animateScrollTo"_str : "scrollTo"_str, 1, [animate](Engine &vm, const Value &self, slice<Value> args) {
            require_scroll(args);
            auto value = number_arg(args, usize(), 0);
            auto ns = animate ? duration(args, usize(1)) : 0;
            auto &view = viewport(vm, self);
            auto result = ns ? view.animate_scroll_to(value, ns) : view.scroll_to(value);
            cx::require(result.is_ok(), "cannot scroll this ScrollView"_str);
            return Value::undefined();
        });
    }
    return object.get();
}

auto scroll_view(cx::Element child, const Props &props) -> cx::Element {
    ScrollStyle style;
    const NativeProps input(props);
    if (input.has("axis"_str)) {
        auto axis = input.string("axis"_str);
        cx::require(axis.as_str() == "horizontal"_str || axis.as_str() == "vertical"_str,
                    "expected horizontal or vertical scroll axis"_str);
        style.axes = { axis.as_str() == "horizontal"_str, axis.as_str() == "vertical"_str };
    }
    style.user_scroll_enabled = props.boolean("userScrollEnabled"_str, true);
    style.motion.enabled = props.boolean("dragScrollEnabled"_str, false);
    auto state = NativeProps(props).optional<cx::ScrollState>("state"_str);
    return state ? cx::scroll_view(rstd::move(child), style, *state)
                 : cx::scroll_view(rstd::move(child), style);
}
}
