export module vui.compose:modifier.content_size;
import :modifier.value;
import :callables;
import vui;

export namespace vui::compose {
enum class SizeAnimationAxis { Both,
                               Horizontal,
                               Vertical };

struct ContentSizeAnimation {
    SizeAnimationAxis axis { SizeAnimationAxis::Both };
    Alignment alignment { Alignment::Start };
    Serial duration_ns { 300'000'000 };
    Scalar (*easing)(Scalar) {};
    bool clip { true };
    bool enabled { true };
    bool snap_on_constraints_change {};
    OptionalAction<void(Size, Size)> on_finished;
    friend auto operator==(const ContentSizeAnimation &, const ContentSizeAnimation &) -> bool = default;
};
}
