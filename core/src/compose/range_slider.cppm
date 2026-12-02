export module vui.compose:range_slider;
import vui.controls;
import :element;
import :callables;
import :slider;

using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vui::compose {
auto range_slider(Element track, Element start_thumb, Element end_thumb, SliderRange value,
                  Action<void(SliderRange)> changed, SliderOptions options, ref<str> label,
                  SliderInteractionCallbacks interaction,
                  rstd::source_location source = rstd::source_location::current()) -> Element;
auto range_slider(Element track, Element start_thumb, Element end_thumb, SliderRange value,
                  Action<void(SliderRange)> changed, SliderOptions options = {}, ref<str> label = ""_str,
                  rstd::source_location source = rstd::source_location::current()) -> Element;
}
