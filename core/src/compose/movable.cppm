export module vui.compose:movable;
import :compiler;
import :runtime;
import :element;
using namespace rstd::prelude;
using rstd::rc::Rc;

export namespace vui::compose {
class [[clang::annotate("vui.compose.content.type.v2")]] MovableContent {
    Rc<MovableIdentity> identity_;

  public:
    template <class F>
        requires(!rstd::mtp::same_as<rstd::mtp::decay<F>, MovableContent>)
    explicit MovableContent([[clang::annotate("vui.compose.content.v2")]] F body,
                            rstd::source_location source = rstd::source_location::current())
        : identity_(rstd::rc::make_rc<MovableIdentity>(
              rstd::rc::make_rc<ViewFunction>(
                  [body = rstd::move(body)](CompositionContext &context) mutable -> Element {
                      if constexpr (requires { body(context); })
                          return body(context);
                      else
                          return body();
                  }),
              source)) {}
    MovableContent(const MovableContent &) = default;
    MovableContent(MovableContent &&) = default;
    auto operator=(const MovableContent &) -> MovableContent & = default;
    auto operator=(MovableContent &&) -> MovableContent & = default;
    [[clang::annotate("vui.compose.content.call.v2")]]
    auto operator()(CallSite site = {}) const -> Element;
    auto same_instance(const MovableContent &other) const -> bool { return identity_.get() == other.identity_.get(); }
};
template <> struct ParameterEquality<MovableContent> : compiler::InstanceEquality<MovableContent> {};
}
