export module vui.compose:slider;
import vui.controls;
import :element;
import :runtime;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vui::compose {
struct SliderChangeFunction {
    Box<rstd::dyn<rstd::FnMut<ComposeResult<empty>(Scalar)>>> invoke;
    template <class F>
    explicit SliderChangeFunction(F changed)
        : invoke(Box<rstd::dyn<rstd::FnMut<ComposeResult<empty>(Scalar)>>>::make(
              [changed = rstd::move(changed)](Scalar value) mutable -> ComposeResult<empty> {
                  if constexpr (rstd::mtp::same_as<decltype(changed(value)), void>) {
                      changed(value);
                      return Ok(empty{});
                  } else
                      return changed(value);
              })) {}
};

auto slider_element(Element track, Element thumb, Scalar value, rstd::rc::Rc<SliderChangeFunction> changed,
                    SliderOptions options, ref<str> label, rstd::source_location source) -> Element;

// Track and thumb are decorative slots, each with one native root.
// Keep input, focus, and accessibility actions on the slider itself.
// The value initializes the slider and is applied again when changed by the caller.
template <class F>
auto slider(Element track, Element thumb, Scalar value, [[clang::annotate("vui.compose.deferred.v2")]] F changed,
            SliderOptions options = {}, ref<str> label = ""_str,
            rstd::source_location source = rstd::source_location::current()) -> Element {
    return slider_element(rstd::move(track), rstd::move(thumb), value,
                          rstd::rc::make_rc<SliderChangeFunction>(rstd::move(changed)), options, label, source);
}
} // namespace vui::compose
