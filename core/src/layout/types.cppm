export module vui:layout.types;
import :types;
using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::rc::Rc;

export namespace vui {
enum class IntrinsicAxis : unsigned char { Width,
                                           Height };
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
    Option<Alignment> cross_axis_alignment;
    friend auto operator==(const LinearLayoutOptions &, const LinearLayoutOptions &) -> bool = default;
    auto valid() const -> bool {
        return arrangement >= MainAxisArrangement::Start && arrangement <= MainAxisArrangement::SpaceEvenly &&
               (!cross_axis_alignment || (valid_alignment(*cross_axis_alignment) && *cross_axis_alignment != Alignment::Stretch));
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
namespace sizing {
struct Preferred {
    enum class Kind : unsigned char { Auto,
                                      Fill,
                                      MaxContent,
                                      Exact };
    Kind kind { Kind::Auto };
    Scalar length {};
    constexpr Preferred() = default;
    constexpr explicit Preferred(Kind mode) : kind(mode) {}
    constexpr Preferred(Scalar value) : kind(Kind::Exact), length(value) {}
    auto operator==(const Preferred &) const -> bool = default;
};

inline constexpr Preferred Auto {}, Fill { Preferred::Kind::Fill }, MaxContent { Preferred::Kind::MaxContent };

struct Axis {
    struct Maximum {
        Option<Scalar> value;
        Maximum() = default;
        Maximum(Scalar length) : value(Some(length)) {}
        Maximum(Option<Scalar> bound) : value(bound) {}
        auto operator==(const Maximum &) const -> bool = default;
    };
    Scalar min {};
    Maximum max {};
    Preferred prefer {};
    auto operator==(const Axis &) const -> bool = default;
    auto valid() const -> bool {
        return finite(min) && min >= 0 && (!max.value || (finite(*max.value) && *max.value >= min)) &&
               prefer.kind <= Preferred::Kind::Exact && finite(prefer.length) && prefer.length >= 0;
    }
};

struct SizeSpec {
    Axis width {}, height {};
    auto operator==(const SizeSpec &) const -> bool = default;
};

template <class Query>
auto resolve(const SizeSpec &spec, LayoutConstraints limits, Option<IntrinsicAxis> axis, Query &&query)
    -> Result<LayoutConstraints, UiError> {
    using rstd::cmp::min;
    using rstd::cmp::max;
    struct Range {
        Scalar &low;
        Option<Scalar> &high;
        auto bound(Scalar value) const -> Scalar { return max(low, min(value, high.unwrap_or(value))); }
        auto tight() const -> bool { return high && low == *high; }
        void fix(Scalar value) {
            low = bound(value);
            high = Some(low);
        }
        void project(const Axis &axis, bool queried) {
            low = bound(axis.min);
            if (axis.max.value)
                high = Some(bound(*axis.max.value));
            if (axis.prefer.kind == Preferred::Kind::Exact)
                fix(axis.prefer.length);
            else if (!queried && axis.prefer == Fill && high)
                low = *high;
        }
    };

    const bool query_width = axis == Some(IntrinsicAxis::Width);
    const bool query_height = axis == Some(IntrinsicAxis::Height);
    Range width { limits.min_width, limits.max_width };
    Range height { limits.min_height, limits.max_height };
    width.project(spec.width, query_width);
    height.project(spec.height, query_height);
    if ((query_width && width.tight()) || (query_height && height.tight()))
        return Ok(limits);
    if ((query_width || spec.width.prefer == MaxContent) && !width.tight()) {
        auto demand = query(IntrinsicAxis::Width, limits);
        if (!demand)
            return Err(demand.unwrap_err());
        width.fix(*demand);
    }
    if (!query_width && (query_height || spec.height.prefer == MaxContent) && !height.tight()) {
        auto demand = query(IntrinsicAxis::Height, limits);
        if (!demand)
            return Err(demand.unwrap_err());
        height.fix(*demand);
    }
    return Ok(limits);
}
}
struct StackAlignment {
    Alignment horizontal { Alignment::Start }, vertical { Alignment::Start };
    auto operator==(const StackAlignment &) const -> bool = default;
};
struct ContainerOptions {
    Scalar gap {};
    LinearLayoutOptions linear;
    StackAlignment stack_alignment;
    bool rtl {};
    auto operator==(const ContainerOptions &) const -> bool = default;
    auto valid() const -> bool {
        return finite(gap) && gap >= 0 && linear.valid() &&
               valid_alignment(stack_alignment.horizontal) && stack_alignment.horizontal != Alignment::Stretch &&
               valid_alignment(stack_alignment.vertical) && stack_alignment.vertical != Alignment::Stretch;
    }
};
struct LayoutStyle {
    sizing::SizeSpec size;
    Scalar padding {};
    friend auto operator==(const LayoutStyle &, const LayoutStyle &) -> bool = default;
    auto valid() const -> bool {
        return size.width.valid() && size.height.valid() && finite(padding) && padding >= 0;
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
