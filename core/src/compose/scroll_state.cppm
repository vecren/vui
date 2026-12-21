export module vui.compose:scroll_state;
import :controls;
import :inputs;
import :lifecycle;
using namespace rstd::prelude;

namespace vui::compose {
struct ScrollStateData;
struct ScrollBinding;
}

export namespace vui::compose {
struct ScrollAvailability {
    bool can_scroll_forward {}, can_scroll_backward {};
    friend auto operator==(const ScrollAvailability &, const ScrollAvailability &) -> bool = default;
};

struct ScrollPosition {
    Scalar offset {}, maximum {};
    friend auto operator==(const ScrollPosition &, const ScrollPosition &) -> bool = default;
};

// One single-axis viewport may be attached at a time. Copies refer to the same position.
class ScrollState {
    friend struct ScrollBinding;
    rstd::rc::Rc<ScrollStateData> data_;

  public:
    ScrollState();
    ScrollState(const ScrollState &);
    ScrollState(ScrollState &&) noexcept;
    auto operator=(const ScrollState &) -> ScrollState &;
    auto operator=(ScrollState &&) noexcept -> ScrollState &;
    ~ScrollState();
    auto same_instance(const ScrollState &other) const -> bool;
    // Observations describe committed viewport metrics, independently of pending requests.
    auto position_value() const -> Result<state::Value<ScrollPosition>, state::StateError>;
    auto scroll_availability_value() const -> Result<state::Value<ScrollAvailability>, state::StateError>;
    // A detached request supplies the initial offset on the next attachment.
    auto scroll_to(Scalar offset) const -> Result<empty, UiError>;
    auto animate_scroll_to(Scalar offset, Serial duration_ns = 250'000'000) const -> Result<empty, UiError>;
};

template <>
struct ParameterEquality<ScrollState> : compiler::InstanceEquality<ScrollState> {};

[[vui::compose]]
inline auto remember_scroll_state() -> ScrollState {
    return remember([] {
        return ScrollState {};
    });
}

auto scroll_view(Element content, ScrollStyle style, const ScrollState &state,
                 rstd::source_location source = rstd::source_location::current()) -> Element;
}
