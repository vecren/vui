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
    cx::require(vecjs::as_object(function) != nullptr, "invalid component"_str);
    if (!vecjs::callable(function)) {
        auto view = get_handle<NativeView>(*this, function, "unknown native component"_str);
        return cx::component(cx::DynamicComponentType { pin(function) }, None<cx::Key>(), [view, inputs = Props { weak.upgrade().unwrap(), pin(props), site }](cx::CompositionContext &scope) {
            return at_site(inputs.site, [&] {
                return view(NativeProps(inputs), scope);
            });
        });
    }
    auto body = pin(function);
    return cx::component(cx::DynamicComponentType { body }, None<cx::Key>(), [owner = weak.upgrade().unwrap(), body, props = pin(props)](cx::CompositionContext &scope) mutable {
        auto &vm = *owner.get();
        auto tree = vm.call(body.get(), { props.get() });
        return vm.render(tree.get(), scope);
    });
}

}

namespace vui::js {
auto NativeProps::bind_outer(compose::Element value, compose::CompositionContext &scope) const -> compose::Element {
    auto request = props_.get("onContextMenu"_str);
    if (!request.is_undefined())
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
        if (vecjs::is_array(value)) {
            auto count = vm.length(value);
            cx::require(count <= 65536, "too many JSX children"_str);
            for (Index i {}; i < count; ++i)
                result.push(node(vm.at(value, i), depth + 1));
        } else if (!vecjs::nullish(value))
            result.push(node(value, depth + 1));
        return result;
    }

    auto native(const Value &jsx, ref<str> tag, Props props, cx::CallIdentity identity, unsigned depth) -> cx::Element {
        validate_builtin_props(tag, props);
        if (tag == "Slot"_str) {
            cx::require(vecjs::callable(props.get("children"_str)), "Slot expects a content function"_str);
            return NativeProps(props).content().compose(cx::Key { 0 }).identity(rstd::move(identity));
        }
        if (tag == "Provider"_str) {
            auto &local = vm.local(vm.field(jsx, "token"_str));
            auto binding = local.provides(Some(vm.pin(props.get("value"_str))));
            return cx::provide({ binding }, cx::fragment(children(props.get("children"_str), depth)))
                .identity(rstd::move(identity));
        }
        if (tag == "LazyColumn"_str)
            return cx::component<LazyColumnTag>(rstd::move(identity),
                                                [props = rstd::move(props)](cx::CompositionContext &scope) {
                                                    return at_site(props.site, [&] {
                                                        return NativeProps(props).bind_root(lazy_column(props), scope);
                                                    });
                                                });
        if (tag == "Text"_str)
            return styled_text(rstd::move(props), rstd::move(identity), scope);
        auto single = [&](Value body) {
            cx::require(vecjs::as_object(body) && !vecjs::is_array(body),
                        "expected one child element"_str);
            return node(body, depth);
        };
        auto body = props.get("children"_str);
        if (tag == "RowItem"_str || tag == "ColumnItem"_str || tag == "StackItem"_str)
            return layout_item(tag, props, single(body)).identity(rstd::move(identity));
        if (tag == "PopupHost"_str)
            return cx::window_popup_host(single(body)).identity(rstd::move(identity));
        if (tag == "Popup"_str)
            return popup(single(body), props, scope).identity(rstd::move(identity));
        auto role = props.get("role"_str);
        NativeProps input(props);
        auto build = [&]() -> cx::Element {
            if (tag == "Button"_str) {
                auto enabled = props.boolean("enabled"_str, true);
                const bool item = !role.is_undefined();
                cx::require(!item || (vecjs::as_text(role) && vecjs::as_text(role)->utf8() == "menuitem"_str),
                            "unsupported button role"_str);
                const auto duration = press_duration(props);
                const ButtonOptions options { .focus_on_press = item,
                                              .appearance = duration ? ButtonAppearance::Custom : ButtonAppearance::Default };
                auto title = props.get("label"_str);
                cx::require(!vecjs::as_object(body) || vecjs::as_text(title), "custom button content requires a label"_str);
                auto label = vm.text(title.is_undefined() ? body : title);
                auto style = button_style(props);
                auto button = vecjs::as_object(body)
                                  ? cx::button(single(body).hit_test_visible(false), input.action("onClick"_str), style, options)
                                  : cx::button(label.as_str(), input.action("onClick"_str), style, options);
                if (duration)
                    button = cx::with_outer_modifier(rstd::move(button), cx::button_background(style, duration));
                button = clipboard(rstd::move(button).style(NodeStyleBuilder {}.enabled(enabled).build()), props, scope, item ? ClipboardScope::Focus : ClipboardScope::Source);
                if (item)
                    return cx::menu_item(rstd::move(button), rstd::move(label));
                if (vecjs::as_object(body))
                    return rstd::move(button).behavior(cx::semantics({ .label = Some(rstd::move(label)) }));
                return button;
            }
            if (tag == "TextField"_str)
                return input.basic_text_field(scope);
            if (tag == "Svg"_str || tag == "Image"_str)
                return media_element(tag, props);
            if (tag == "ScrollView"_str)
                return scroll_view(single(body), props);
            if (tag == "AnimatedContent"_str)
                return animated(props, scope);
            if (tag == "WithConstraints"_str)
                return layout_container(tag, props, {});
            if (tag == "Column"_str || tag == "Row"_str || tag == "FlowRow"_str || tag == "FlowColumn"_str || tag == "Grid"_str || tag == "Stack"_str)
                return layout_container(tag, props, children(body, depth));
            error(rstd::format("unknown JSX tag {}", tag));
        };
        auto element = tag == "TextField"_str ? input.bind_outer(build(), scope) : input.bind_root(build(), scope);
        if (!role.is_undefined() && tag != "Button"_str) {
            auto name = vecjs::as_text(role);
            if (name && name->utf8() == "toolbar"_str && (tag == "Row"_str || tag == "Column"_str))
                element = cx::toolbar_navigation(rstd::move(element), tag == "Column"_str);
            else {
                cx::require(name && name->utf8() == "menu"_str, "unsupported container role"_str);
                element = cx::menu_navigation(rstd::move(element));
            }
        }
        return rstd::move(element).identity(rstd::move(identity));
    }

    auto node(Value value, unsigned depth) -> cx::Element {
        cx::require(++visited <= 65536 && depth <= 128, "JSX tree exceeds composition limits"_str);
        if (vecjs::nullish(value) || vecjs::is_boolean(value))
            return cx::fragment();
        if (vecjs::as_text(value) || value.is_number())
            return text_element(vm.text(value));
        if (vecjs::is_array(value))
            return cx::fragment(children(value, depth));
        auto type = vm.field(value, "type"_str);
        auto props = vm.field(value, "props"_str);
        auto user_key = vm.field(value, "key"_str);
        auto site = vm.field(value, "site"_str);
        cx::require(vecjs::as_object(props) && site.is_number() && site.as_number() >= 0 &&
                        site.as_number() <= 9007199254740991.,
                    "expected a JSX element"_str);
        auto call_site = Serial(site.as_number());
        auto identity = scope.identity(call_site + 1);
        auto build = [&]() -> cx::Element {
            if (type == Value::null())
                return cx::fragment(children(vm.field(props, "children"_str), depth))
                    .identity(rstd::move(identity));
            if (vecjs::as_text(type))
                return native(value, vecjs::as_text(type)->utf8(), { vm.weak.upgrade().unwrap(), vm.pin(props), call_site }, rstd::move(identity), depth);
            return vm.component(type, props, call_site).identity(rstd::move(identity));
        };
        return at_site(call_site, [&] {
            auto result = build();
            if (!vecjs::nullish(user_key))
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
