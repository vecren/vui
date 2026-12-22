export module vui:layout.types;
import :types;
using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::rc::Rc;

export namespace vui {
enum class Alignment { Start,
                       Center,
                       End,
                       Stretch };
inline auto valid_alignment(Alignment value) -> bool {
    return value == Alignment::Start || value == Alignment::Center || value == Alignment::End ||
           value == Alignment::Stretch;
}
enum class MainAxisArrangement { Start,
                                 Center,
                                 End,
                                 SpaceBetween,
                                 SpaceAround,
                                 SpaceEvenly };
struct LinearLayoutOptions {
    MainAxisArrangement arrangement { MainAxisArrangement::Start };
    // When set, overrides the children's alignment on the cross axis only.
    Option<Alignment> cross_axis_alignment;
    friend auto operator==(const LinearLayoutOptions &, const LinearLayoutOptions &) -> bool = default;
    auto valid() const -> bool {
        return arrangement >= MainAxisArrangement::Start && arrangement <= MainAxisArrangement::SpaceEvenly &&
               (!cross_axis_alignment || valid_alignment(*cross_axis_alignment));
    }
};
struct LayoutConstraints {
    Option<Scalar> max_width, max_height;
    Scalar min_width {}, min_height {};
    friend auto operator==(const LayoutConstraints &, const LayoutConstraints &) -> bool = default;
    auto valid() const -> bool {
        return Size { min_width, min_height }.valid() &&
               (max_width.is_none() || (finite(*max_width) && *max_width >= min_width)) &&
               (max_height.is_none() || (finite(*max_height) && *max_height >= min_height));
    }
};
class LayoutMeasurements {
    LayoutConstraints constraints_;
    Rc<Vec<Size>> children_;

  public:
    LayoutMeasurements(LayoutConstraints constraints, Vec<Size> children)
        : constraints_(constraints), children_(rstd::rc::make_rc<Vec<Size>>(rstd::move(children))) {}
    LayoutMeasurements(const LayoutMeasurements &) = default;
    LayoutMeasurements(LayoutMeasurements &&) = default;
    auto operator=(const LayoutMeasurements &) -> LayoutMeasurements & = default;
    auto operator=(LayoutMeasurements &&) -> LayoutMeasurements & = default;
    auto constraints() const -> LayoutConstraints { return constraints_; }
    auto children() const -> slice<Size> { return children_->as_slice(); }
    friend auto operator==(const LayoutMeasurements &a, const LayoutMeasurements &b) -> bool {
        if (a.constraints_ != b.constraints_ || a.children().len() != b.children().len())
            return false;
        if (a.children_.get() == b.children_.get())
            return true;
        for (usize i {}; i < a.children().len(); ++i)
            if (a.children()[i] != b.children()[i])
                return false;
        return true;
    }
};
enum class IntrinsicSize : unsigned char { Auto,
                                           Max };
struct LayoutStyle {
    Option<Scalar> width, height;
    Scalar gap {}, padding {};
    Scalar min_width {}, min_height {};
    Option<Scalar> max_width, max_height;
    Alignment horizontal { Alignment::Start }, vertical { Alignment::Start };
    LinearLayoutOptions linear;
    // Only Row and Column consume weight. Unused space from a non-filling child stays free.
    Scalar weight {};
    bool weight_fill { true };
    // A numeric dimension takes precedence, including while an animation is active.
    IntrinsicSize intrinsic_width { IntrinsicSize::Auto }, intrinsic_height { IntrinsicSize::Auto };
    friend auto operator==(const LayoutStyle &, const LayoutStyle &) -> bool = default;
    auto valid() const -> bool {
        return intrinsic_width <= IntrinsicSize::Max && intrinsic_height <= IntrinsicSize::Max &&
               (width.is_none() || (finite(*width) && *width >= 0)) &&
               (height.is_none() || (finite(*height) && *height >= 0)) && finite(gap) && finite(padding) && gap >= 0 &&
               padding >= 0 && LayoutConstraints { max_width, max_height, min_width, min_height }.valid() &&
               valid_alignment(horizontal) && valid_alignment(vertical) && linear.valid() && finite(weight) &&
               weight >= 0;
    }
};
enum class LayoutIssue { ConstraintConflict,
                         Strategy,
                         MissingChild,
                         InvalidChild,
                         Limit };
struct LayoutDiagnostic {
    UiId node;
    LayoutIssue issue;
    // Operation and reason are static labels. Child indices include zero.
    ref<str> operation { "layout"_str }, reason { ""_str };
    Option<usize> child {};

    auto issue_name() const -> ref<str> {
        switch (issue) {
        case LayoutIssue::ConstraintConflict:
            return "ConstraintConflict"_str;
        case LayoutIssue::Strategy:
            return "Strategy"_str;
        case LayoutIssue::MissingChild:
            return "MissingChild"_str;
        case LayoutIssue::InvalidChild:
            return "InvalidChild"_str;
        case LayoutIssue::Limit:
            return "Limit"_str;
        }
        rstd::unreachable();
    }
};
} // namespace vui
