export module vui.js:render;
import :engine;
import :native;
import :widgets;
import :layout;
import :events;
import :scroll;
import :editor;
import :media;
import :drag;
import :typography;
import vui.compose;
import vecjs;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::js::detail {
auto Engine::component(Value function, Value props, Serial site) -> cx::Element {
    cx::require(function.is_Object(), "invalid component"_str);
    auto id = function.as_Object().id;
    if (!callable(function)) {
        auto control = controls.get(id.slot);
        cx::require(control && (**control).type == id, "unknown native component"_str);
        return cx::component((**control).identity, None<cx::Key>(), [view = (**control).render, inputs = Props { weak.upgrade().unwrap(), pin(props), site }](cx::CompositionContext &scope) {
            return at_site(inputs.site, [&] {
                return view(NativeProps(inputs), scope);
            });
        });
    }
    return cx::component(cx::DynamicComponentType { id }, None<cx::Key>(), [owner = weak.upgrade().unwrap(), body = pin(function), props = pin(props)](cx::CompositionContext &scope) mutable {
        auto &vm = *owner.get();
        auto tree = vm.call(body.value(), { props.value() });
        return vm.render(tree.value(), scope);
    });
}

}

namespace vui::js {
auto NativeProps::bind_outer(compose::Element value, compose::CompositionContext &scope) const -> compose::Element {
    auto request = props_.get("onContextMenu"_str);
    if (!request.is_Undefined())
        value = detail::with_context_menu(rstd::move(value), props_, rstd::move(request), scope);
    value = detail::root_bindings(rstd::move(value), props_);
    value = detail::with_drag(rstd::move(value), props_, scope);
    return detail::with_hover(rstd::move(value), props_, scope);
}

auto NativeProps::bind_root(compose::Element value, compose::CompositionContext &scope) const -> compose::Element {
    return compose::with_outer_modifier(bind_outer(rstd::move(value), scope), detail::input_events(props_, scope));
}
}

namespace vui::js::detail {

namespace {
auto text_element(String label, Scalar size = 14) -> cx::Element {
    auto text = cx::text(label.as_str()).format(TextFormatBuilder {}.size(size).build());
    return cx::with_semantics(rstd::move(text), { .role = SemanticsRole::Text, .label = rstd::move(label) });
}

struct LazyColumnTag {};

struct Render {
    Engine &vm;
    cx::CompositionContext &scope;
    unsigned visited {};

    auto children(Value value, unsigned depth) -> Vec<cx::Element> {
        Vec<cx::Element> result;
        if (vm.runtime.heap().is_array(value).unwrap_or(false)) {
            auto count = vm.length(value);
            cx::require(count <= 65536, "too many JSX children"_str);
            for (Index i {}; i < count; ++i)
                result.push(node(vm.at(value, i), depth + 1));
        } else if (!absent(value))
            result.push(node(value, depth + 1));
        return result;
    }

    auto native(const Value &jsx, const JsString &tag, Props props, cx::CallIdentity identity, unsigned depth) -> cx::Element {
        validate_builtin_props(tag, props);
        if (tag == name("Slot"_str)) {
            cx::require(vm.callable(props.get("children"_str)), "Slot expects a content function"_str);
            return NativeProps(props).content().compose(cx::Key { 0 }).identity(rstd::move(identity));
        }
        if (tag == name("Provider"_str)) {
            auto &local = vm.local(vm.field(jsx, name("token"_str)));
            auto binding = local.provides(Some(Stored { vm.pin(props.get("value"_str)) }));
            return cx::provide({ binding }, cx::fragment(children(props.get("children"_str), depth)))
                .identity(rstd::move(identity));
        }
        if (tag == name("LazyColumn"_str))
            return cx::component<LazyColumnTag>(rstd::move(identity),
                                                [props = rstd::move(props)](cx::CompositionContext &scope) {
                                                    return at_site(props.site, [&] {
                                                        return NativeProps(props).bind_root(lazy_column(props), scope);
                                                    });
                                                });
        if (tag == name("Text"_str))
            return styled_text(rstd::move(props), rstd::move(identity), scope);
        auto single = [&](Value body) {
            cx::require(body.is_Object() && !vm.runtime.heap().is_array(body).unwrap_or(false),
                        "expected one child element"_str);
            return node(body, depth);
        };
        auto body = props.get("children"_str);
        if (tag == name("RowItem"_str) || tag == name("ColumnItem"_str) || tag == name("StackItem"_str))
            return layout_item(tag, props, single(body)).identity(rstd::move(identity));
        if (tag == name("PopupHost"_str))
            return cx::window_popup_host(single(body)).identity(rstd::move(identity));
        if (tag == name("Popup"_str))
            return popup(single(body), props, scope).identity(rstd::move(identity));
        auto role = props.get("role"_str);
        NativeProps input(props);
        auto build = [&]() -> cx::Element {
            if (tag == name("Button"_str)) {
                auto enabled = props.boolean("enabled"_str, true);
                const bool item = !role.is_Undefined();
                cx::require(!item || (role.is_String() && role.as_String().value == name("menuitem"_str)),
                            "unsupported button role"_str);
                const ButtonOptions options { .focus_on_press = item };
                auto title = props.get("label"_str);
                cx::require(!body.is_Object() || title.is_String(), "custom button content requires a label"_str);
                auto label = vm.text(title.is_Undefined() ? body : title);
                auto style = button_style(props);
                auto button = body.is_Object()
                                  ? cx::button(single(body).hit_test_visible(false), input.action("onClick"_str), style, options)
                                  : cx::button(label.as_str(), input.action("onClick"_str), style, options);
                button = clipboard(rstd::move(button).style(NodeStyleBuilder {}.enabled(enabled).build()), props, scope);
                if (item)
                    return cx::menu_item(rstd::move(button), rstd::move(label));
                if (body.is_Object())
                    return rstd::move(button).behavior(cx::semantics({ .label = Some(rstd::move(label)) }));
                return button;
            }
            if (tag == name("TextField"_str))
                return text_field(props, scope);
            if (tag == name("Svg"_str) || tag == name("Image"_str))
                return media_element(tag, props);
            if (tag == name("ScrollView"_str))
                return scroll_view(single(body), props);
            if (tag == name("AnimatedContent"_str))
                return animated(props, scope);
            if (tag == name("WithConstraints"_str))
                return layout_container(tag, props, {});
            if (tag == name("Column"_str) || tag == name("Row"_str) || tag == name("Stack"_str))
                return layout_container(tag, props, children(body, depth));
            error(rstd::format("unknown JSX tag {}", tag.to_utf8_lossy().as_str()));
        };
        auto element = tag == name("TextField"_str) ? input.bind_outer(build(), scope) : input.bind_root(build(), scope);
        if (!role.is_Undefined() && tag != name("Button"_str)) {
            cx::require(role.is_String() && role.as_String().value == name("menu"_str), "unsupported container role"_str);
            element = cx::menu_navigation(rstd::move(element));
        }
        return rstd::move(element).identity(rstd::move(identity));
    }

    auto node(Value value, unsigned depth) -> cx::Element {
        cx::require(++visited <= 65536 && depth <= 128, "JSX tree exceeds composition limits"_str);
        if (absent(value) || value.is_Boolean())
            return cx::fragment();
        if (value.is_String() || value.is_Number())
            return text_element(vm.text(value));
        if (vm.runtime.heap().is_array(value).unwrap_or(false))
            return cx::fragment(children(value, depth));
        auto type = vm.field(value, name("type"_str));
        auto props = vm.field(value, name("props"_str));
        auto user_key = vm.field(value, name("key"_str));
        auto site = vm.field(value, name("site"_str));
        cx::require(props.is_Object() && site.is_Number() && site.as_Number().value >= 0 &&
                        site.as_Number().value <= 9007199254740991.,
                    "expected a JSX element"_str);
        auto call_site = Serial(site.as_Number().value);
        auto identity = scope.identity(call_site + 1);
        auto build = [&]() -> cx::Element {
            if (type.is_Null())
                return cx::fragment(children(vm.field(props, name("children"_str)), depth))
                    .identity(rstd::move(identity));
            if (type.is_String())
                return native(value, type.as_String().value, { vm.weak.upgrade().unwrap(), vm.pin(props), call_site }, rstd::move(identity), depth);
            return vm.component(type, props, call_site).identity(rstd::move(identity));
        };
        return at_site(call_site, [&] {
            auto result = build();
            if (!absent(user_key))
                return rstd::move(result).key(vm.key(user_key));
            return result;
        });
    }
};
}

auto Engine::render(Value value, cx::CompositionContext &scope) -> cx::Element {
    return Render { *this, scope }.node(value, 0);
}
}
