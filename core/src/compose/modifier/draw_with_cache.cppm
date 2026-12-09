export module vui.compose:modifier.draw_with_cache;
import :modifier.element;
import :types;
import vui;
using namespace rstd::prelude;
using rstd::rc::Rc;

namespace vui::compose::detail {
template <class Build>
using DrawCacheValue = typename decltype(rstd::mtp::declval<const Build &>()(Size {}))::value_type;

template <class Callback>
auto equal_draw_cache_callback(const Callback &left, const Callback &right) -> bool {
    if constexpr (rstd::Impled<Callback, rstd::cmp::PartialEq<Callback>>)
        return rstd::as<rstd::cmp::PartialEq<Callback>>(left).eq(right);
    else if constexpr (requires { { left == right } -> rstd::mtp::convertible_to<bool>; })
        return left == right;
    else
        return false;
}

template <class Build, class Draw>
struct CachedDrawing {
    struct Callbacks {
        Build build;
        Draw draw;
    };
    struct Node {
        Rc<Callbacks> callbacks;
        DrawCache<DrawCacheValue<Build>> cache;

        auto draw(ModifierDrawContext &context) -> Result<empty, UiError> {
            const auto &functions = *callbacks;
            auto cached = cache.get(context, functions.build);
            if (cached.is_err())
                return Err(cached.unwrap_err());
            return functions.draw(context, **cached);
        }
    };

    Rc<Callbacks> callbacks;

    auto eq(const CachedDrawing &other) const noexcept -> bool {
        return callbacks.get() == other.callbacks.get() ||
               (equal_draw_cache_callback(callbacks->build, other.callbacks->build) &&
                equal_draw_cache_callback(callbacks->draw, other.callbacks->draw));
    }
    auto ne(const CachedDrawing &other) const noexcept -> bool { return !eq(other); }
    auto create() const -> ComposeResult<Node> { return Ok(Node { callbacks, {} }); }
    auto update(Node &node, BehaviorContext &) const -> ComposeResult<empty> {
        if (node.callbacks.get() != callbacks.get() &&
            !equal_draw_cache_callback(node.callbacks->build, callbacks->build))
            node.cache.invalidate();
        node.callbacks = callbacks;
        return Ok(empty {});
    }
};
} // namespace vui::compose::detail

export namespace vui::compose {
// Draw can place the remaining content with context.draw_content().
template <class Build, class Draw>
    requires requires(const Build &build, const Draw &draw, ModifierDrawContext &context,
                      const detail::DrawCacheValue<Build> &value) {
        requires !rstd::mtp::is_ref<detail::DrawCacheValue<Build>>;
        { build(Size {}) } -> rstd::mtp::same_as<Result<detail::DrawCacheValue<Build>, UiError>>;
        { draw(context, value) } -> rstd::mtp::same_as<Result<empty, UiError>>;
    }
auto draw_with_cache([[clang::annotate("vui.compose.deferred.v2")]] Build build,
                     [[clang::annotate("vui.compose.deferred.v2")]] Draw draw) -> BehaviorDeclaration {
    using Element = detail::CachedDrawing<Build, Draw>;
    using Callbacks = typename Element::Callbacks;
    return BehaviorDeclaration(Element { rstd::rc::make_rc<Callbacks>(Callbacks { rstd::move(build), rstd::move(draw) }) });
}
} // namespace vui::compose
