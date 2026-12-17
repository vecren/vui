export module vui.js:widgets;
import :engine;
import :native;
import vui.compose;
import vecjs;

using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vui::js::detail {
auto lazy_column(const Props &props) -> cx::Element;
}

namespace vui::js::detail {
namespace {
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
    options.spacing = props.number("spacing"_str, options.spacing);
    options.estimated_extent = props.number("estimatedExtent"_str, options.estimated_extent);
    options.reverse_layout = props.boolean("reverseLayout"_str, options.reverse_layout);
    options.user_scroll_enabled = props.boolean("userScrollEnabled"_str, options.user_scroll_enabled);
    options.prefetch = props.boolean("prefetch"_str, options.prefetch);
    return cx::lazy_column(rstd::move(options), rstd::move(content));
}
}

auto vui::js::NativeProps::lazy_content() const -> compose::LazyContent {
    return detail::lazy_content(props_);
}
