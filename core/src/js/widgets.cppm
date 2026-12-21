export module vui.js:widgets;
import :engine;
import :scroll;
import :layout;
import :native;
import vui.compose;
import vecjs;

using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vui::js::detail {
auto lazy_column(const Props &props) -> cx::Element;
auto with_context_menu(cx::Element, const Props &, Value, cx::CompositionContext &) -> cx::Element;
auto popup(cx::Element, const Props &, cx::CompositionContext &) -> cx::Element;
}

namespace vui::js::detail {
namespace {
struct PointShape {
    static constexpr auto describe(Point *) {
        return NativeRecord<NativeMember<&Point::x, "x">, NativeMember<&Point::y, "y">> {};
    }
};

struct LazyItems {
    rstd::rc::Rc<Engine> engine;
    Root items, item, item_key;
    rstd::collections::HashMap<Index, cx::ComposeError> failures;

    explicit LazyItems(const Props &props)
        : engine(props.engine.clone()),
          items(engine.get()->pin(props.get("items"_str))),
          item(engine.get()->pin(props.get("item"_str))),
          item_key(engine.get()->pin(props.get("itemKey"_str))) {
        cx::require(engine.get()->callable(item.value()), "LazyColumn requires an item function"_str);
        cx::require(item_key.value().is_Undefined() || engine.get()->callable(item_key.value()),
                    "LazyColumn itemKey must be a function"_str);
    }

    auto invoke(const Root &function, Index index) -> Root {
        auto &vm = *engine.get();
        return vm.call(function.value(), { vm.at(items.value(), index), Value::Number(double(index)) });
    }

    auto describe(Index index) -> cx::LazyItemInfo {
        if (item_key.value().is_Undefined() || failures.contains_key(index))
            return {};
        try {
            auto result = invoke(item_key, index);
            return { .key = Some(engine.get()->key(result.value())) };
        } catch (cx::ComposeError &failure) {
            // Layout can query metadata outside an evaluation. Report errors when the item is composed.
            failures.insert(Index(index), rstd::move(failure));
            return {};
        }
    }

    auto build(cx::CompositionContext &scope, Index index) -> cx::Element {
        if (auto failure = failures.get(index))
            cx::fail(cx::ComposeError(**failure), scope.source());
        auto result = invoke(item, index);
        return engine.get()->render(result.value(), scope);
    }
};
}

auto lazy_content(const Props &props) -> cx::LazyContent {
    auto items = rstd::rc::make_rc<LazyItems>(props);
    const auto count = props.engine.get()->length(items->items.value());
    cx::LazyContent content;
    cx::require(content.items(count, [items](cx::CompositionContext &scope, Index index) mutable {
        return items.get()->build(scope, index);
    },
                              [items](Index index) mutable {
                                  return items.get()->describe(index);
                              }));
    return content;
}

auto lazy_column(const Props &props) -> cx::Element {
    auto content = lazy_content(props);
    cx::LazyOptions options;
    if (auto state = NativeProps(props).optional<cx::LazyState>("state"_str))
        options.state = state.unwrap();
    options.spacing = props.number("spacing"_str, options.spacing);
    options.estimated_extent = props.number("estimatedExtent"_str, options.estimated_extent);
    options.reverse_layout = props.boolean("reverseLayout"_str, options.reverse_layout);
    options.main_arrangement = lazy_arrangement(props);
    options.user_scroll_enabled = props.boolean("userScrollEnabled"_str, options.user_scroll_enabled);
    options.prefetch = props.boolean("prefetch"_str, options.prefetch);
    return cx::lazy_column(rstd::move(options), rstd::move(content));
}

auto with_context_menu(cx::Element value, const Props &props, Value handler, cx::CompositionContext &scope) -> cx::Element {
    auto &vm = *props.engine.get();
    cx::require(vm.callable(handler), "expected a function for onContextMenu"_str);
    auto request = [owner = props.engine.clone(), callback = vm.pin(handler), signal = scope.signal()](
                       const cx::ContextMenuRequest &event) mutable -> bool {
        auto live = signal.upgrade();
        if (!live || live->get()->closed || owner->closed)
            return false;
        try {
            auto input = frozen_record(*owner.get(), [&](auto define) {
                define("x"_str, Value::Number(event.position.x));
                define("y"_str, Value::Number(event.position.y));
                define("localX"_str, Value::Number(event.local.x));
                define("localY"_str, Value::Number(event.local.y));
                define("keyboard"_str, Value::Boolean(event.keyboard));
            });
            auto result = owner.get()->call(callback.value(), { input.value() });
            auto answer = result.value();
            return !answer.is_Boolean() || answer.as_Boolean().value;
        } catch (cx::ComposeError &failure) {
            failure.stage = cx::ComposeStage::Action;
            live->get()->report(rstd::move(failure));
            return true;
        }
    };
    return cx::on_context_menu(rstd::move(value), rstd::move(request));
}

auto popup(cx::Element panel, const Props &props, cx::CompositionContext &scope) -> cx::Element {
    cx::PopupOptions options;
    options.presentation = cx::PopupPresentation::Overlay;
    const auto alpha = props.number("backdropAlpha"_str, 0);
    cx::require(alpha >= 0 && alpha <= 1, "expected backdropAlpha between 0 and 1"_str);
    options.backdrop = prop_color(props, "backdropColor"_str, rgb(0)).opacity(float(alpha));
    if (!props.boolean("dismissOnOutsidePress"_str, true))
        options.outside_press = OutsidePressPolicy::Ignore;
    options.modal = props.boolean("modal"_str, options.modal);
    options.input.focus_first = props.boolean("focusFirst"_str, false);
    options.input.dismiss_on_window_blur = props.boolean("dismissOnWindowBlur"_str, false);
    auto inset = props.number("inset"_str);
    options.content_insets = { inset, inset, inset, inset };
    if (auto position = NativeProps(props).optional<Point, PointShape>("position"_str)) {
        options.point_placement = Some(cx::PopupPointPlacement {
            *position,
            cx::read_locale(scope).layout_direction == cx::LayoutDirection::RightToLeft });
    }
    anchor_popup(options, props, scope);
    return cx::popup(rstd::move(panel), [dismiss = NativeProps(props).action("onDismiss"_str)](PopupCloseReason) {
        return dismiss();
    },
                     rstd::move(options));
}
}

auto vui::js::NativeProps::lazy_content() const -> compose::LazyContent {
    return detail::lazy_content(props_);
}
