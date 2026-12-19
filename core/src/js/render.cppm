export module vui.js:render;
import :engine;
import :native;
import :widgets;
import vui.compose;
import vecjs;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::js::detail {
auto Engine::component(Value function, Value props) -> cx::Element {
    cx::require(function.is_Object(), "invalid component"_str);
    auto id = function.as_Object().id;
    if (!callable(function)) {
        auto control = controls.get(id.slot);
        cx::require(control && (**control).type == id, "unknown native component"_str);
        return cx::component((**control).identity, None<cx::Key>(), [view = (**control).render, inputs = Props { weak.upgrade().unwrap(), pin(props) }](cx::CompositionContext &scope) {
            return view(NativeProps(inputs), scope);
        });
    }
    return cx::component(cx::DynamicComponentType { id }, None<cx::Key>(), [owner = weak.upgrade().unwrap(), body = pin(function), props = pin(props)](cx::CompositionContext &scope) mutable {
        auto &vm = *owner.get();
        auto tree = vm.call(body.value(), { props.value() });
        return vm.render(tree.value(), scope);
    });
}

auto Props::styled(cx::Element value, cx::CompositionContext &scope) const -> cx::Element {
    auto request = get("onContextMenu"_str);
    if (!request.is_Undefined())
        value = with_context_menu(rstd::move(value), *this, rstd::move(request), scope);
    if (!get("width"_str).is_Undefined())
        value = rstd::move(value).width(number("width"_str));
    if (!get("height"_str).is_Undefined())
        value = rstd::move(value).height(number("height"_str));
    if (!get("gap"_str).is_Undefined())
        value = rstd::move(value).gap(number("gap"_str));
    if (!get("padding"_str).is_Undefined())
        value = rstd::move(value).padding(number("padding"_str));
    auto modifier = get("modifier"_str);
    if (modifier.is_Undefined())
        return value;
    auto &vm = *engine.get();
    auto ops = vm.field(modifier, name("ops"_str));
    auto count = vm.length(ops);
    cx::require(count <= 1024, "too many modifiers"_str);
    cx::Modifier chain;
    for (Index i {}; i < count; ++i) {
        auto op = vm.at(ops, i);
        auto tag = vm.at(op, 0);
        auto amount = vm.at(op, 1);
        cx::require(tag.is_String() && amount.is_Number(), "invalid modifier"_str);
        auto &kind = tag.as_String().value;
        auto n = amount.as_Number().value;
        cx::require(finite(n) && n >= 0, "invalid modifier argument"_str);
        if (kind == name("padding"_str))
            chain = rstd::move(chain).padding(n);
        else if (kind == name("clip"_str))
            chain = rstd::move(chain).clip(n);
        else if (kind == name("background"_str)) {
            cx::require(n <= 0xffffff && double(Index(n)) == n, "expected a 24-bit RGB color"_str);
            auto rgb = Index(n);
            chain = rstd::move(chain).background(Color::from_srgba8(rgb >> 16, (rgb >> 8) & 255, rgb & 255).unwrap());
        } else
            error(String::make("unknown modifier"_str));
    }
    return rstd::move(value).modifier(chain);
}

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

    auto native(const JsString &tag, Props props, cx::CallIdentity identity, unsigned depth) -> cx::Element {
        if (tag == name("Slot"_str)) {
            cx::require(vm.callable(props.get("children"_str)), "Slot expects a content function"_str);
            return props.content().compose(cx::Key { 0 }).identity(rstd::move(identity));
        }
        if (tag == name("Provider"_str)) {
            auto &local = vm.local(props.get("token"_str));
            auto binding = local.provides(Some(Stored { vm.pin(props.get("value"_str)) }));
            return cx::provide({ binding }, cx::fragment(children(props.get("children"_str), depth)))
                .identity(rstd::move(identity));
        }
        if (tag == name("LazyColumn"_str))
            return cx::component<LazyColumnTag>(rstd::move(identity),
                                                [props = rstd::move(props)](cx::CompositionContext &scope) {
                                                    return props.styled(lazy_column(props), scope);
                                                });
        if (tag == name("Text"_str))
            return props.styled(text_element(props.label(), props.number("size"_str, 14)), scope).identity(rstd::move(identity));
        auto single = [&](Value body) {
            cx::require(body.is_Object() && !vm.runtime.heap().is_array(body).unwrap_or(false),
                        "expected one child element"_str);
            return node(body, depth);
        };
        auto body = props.get("children"_str);
        if (tag == name("PopupHost"_str))
            return cx::window_popup_host(single(body)).identity(rstd::move(identity));
        if (tag == name("Popup"_str))
            return popup(single(body), props, scope).identity(rstd::move(identity));
        auto role = props.get("role"_str);
        auto build = [&]() -> cx::Element {
            if (tag == name("Button"_str)) {
                auto enabled = props.boolean("enabled"_str, true);
                const bool item = !role.is_Undefined();
                cx::require(!item || (role.is_String() && role.as_String().value == name("menuitem"_str)),
                            "unsupported button role"_str);
                const ButtonOptions options { .focus_on_press = item, .activation_enabled = enabled };
                auto title = props.get("label"_str);
                cx::require(!body.is_Object() || title.is_String(), "custom button content requires a label"_str);
                auto label = vm.text(title.is_Undefined() ? body : title);
                auto button = body.is_Object()
                                  ? cx::button(single(body).hit_test_visible(false), props.click(), {}, options)
                                  : cx::button(label.as_str(), props.click(), {}, options);
                if (item)
                    return cx::menu_item(rstd::move(button).style(NodeStyleBuilder {}.enabled(enabled).build()), rstd::move(label));
                if (body.is_Object())
                    return rstd::move(button).behavior(cx::semantics({ .label = Some(rstd::move(label)) }));
                return button;
            }
            if (tag == name("ScrollView"_str))
                return cx::scroll_view(single(body), { .viewport_layout = { .fit_height = props.boolean("fitHeight"_str, false) } });
            if (tag == name("Column"_str))
                return cx::column(children(body, depth));
            if (tag == name("Row"_str))
                return cx::row(children(body, depth));
            if (tag == name("Stack"_str))
                return cx::stack(children(body, depth));
            error(rstd::format("unknown JSX tag {}", tag.to_utf8_lossy().as_str()));
        };
        auto element = props.styled(build(), scope);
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
        auto identity = scope.identity(Serial(site.as_Number().value) + 1);
        auto build = [&]() -> cx::Element {
            if (type.is_Null())
                return cx::fragment(children(vm.field(props, name("children"_str)), depth))
                    .identity(rstd::move(identity));
            if (type.is_String())
                return native(type.as_String().value, { vm.weak.upgrade().unwrap(), vm.pin(props) }, rstd::move(identity), depth);
            return vm.component(type, props).identity(rstd::move(identity));
        };
        auto result = build();
        if (!absent(user_key))
            return rstd::move(result).key(vm.key(user_key));
        return result;
    }
};
}

auto Engine::render(Value value, cx::CompositionContext &scope) -> cx::Element {
    return Render { *this, scope }.node(value, 0);
}
}
