export module vui:layout.types;
import :types;
import :node.state;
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
struct GridTracks {
    Scalar width {}, remainder {};
    static auto adaptive_count(Scalar available, Scalar minimum, Scalar gap) -> Scalar {
        return rstd::cmp::max(Scalar(1), rstd::f64((available + gap) / (minimum + gap)).floor().to_primitive());
    }
    static auto distribute(Scalar space, Scalar count, Scalar gap) -> GridTracks {
        auto width = space / count;
        if (rstd::f64(space).floor().to_primitive() != space || rstd::f64(gap).floor().to_primitive() != gap)
            return { width };
        width = rstd::f64(width).floor().to_primitive();
        return { width, space - width * count };
    }
    auto at(Scalar lane) const -> Scalar { return width + (lane < remainder ? Scalar(1) : Scalar(0)); }
};
struct FlowLine {
    usize number {}, first {}, end {};
    Scalar offset {}, main {}, cross {};
};
struct FlowMeasurement {
    Vec<FlowLine> lines;
    unsigned columns {};
    // Main-axis thresholds from the measured item bases. Zero means no candidate.
    Scalar lower {}, upper {};
};
struct FlowOptions {
    Scalar line_gap {};
    unsigned max_items {};
    bool reverse_items {}, right_to_left {};
    Scalar min_column_width {};
    auto operator==(const FlowOptions &) const -> bool = default;
};
struct LinearLayoutOptions {
    MainAxisArrangement arrangement { MainAxisArrangement::Start };
    Option<Alignment> cross_axis_alignment;
    Option<FlowOptions> flow;
    friend auto operator==(const LinearLayoutOptions &, const LinearLayoutOptions &) -> bool = default;
    auto valid() const -> bool {
        return (!flow || (finite(flow->line_gap) && flow->line_gap >= 0 &&
                          finite(flow->min_column_width) && flow->min_column_width >= 0 &&
                          (!flow->min_column_width || (!flow->max_items && arrangement == MainAxisArrangement::Start)))) &&
               arrangement >= MainAxisArrangement::Start && arrangement <= MainAxisArrangement::SpaceEvenly &&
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

enum class SizeLimit : unsigned char { None,
                                       Minimum,
                                       Maximum,
                                       Preferred,
                                       Intrinsic,
                                       Padding };
struct SizeLimits {
    SizeLimit width {}, height {};
};

template <class Query>
auto resolve(const SizeSpec &spec, LayoutConstraints limits, Option<IntrinsicAxis> axis, Query &&query,
             SizeLimits *inspection = nullptr)
    -> Result<LayoutConstraints, UiError> {
    using rstd::cmp::min;
    using rstd::cmp::max;
    struct Range {
        Scalar &low;
        Option<Scalar> &high;
        SizeLimit *reason;
        auto bound(Scalar value) const -> Scalar { return max(low, min(value, high.unwrap_or(value))); }
        auto tight() const -> bool { return high && low == *high; }
        void fix(Scalar value, SizeLimit cause) {
            low = bound(value);
            if (reason && low != value && *reason == SizeLimit::None)
                *reason = cause;
            high = Some(low);
        }
        void project(const Axis &axis, bool queried) {
            if (reason) {
                if (high && axis.min > *high)
                    *reason = SizeLimit::Minimum;
                else if (axis.max.value && *axis.max.value < low)
                    *reason = SizeLimit::Maximum;
            }
            low = bound(axis.min);
            if (axis.max.value)
                high = Some(bound(*axis.max.value));
            if (axis.prefer.kind == Preferred::Kind::Exact)
                fix(axis.prefer.length, SizeLimit::Preferred);
            else if (!queried && axis.prefer == Fill && high)
                low = *high;
        }
    };

    const bool query_width = axis == Some(IntrinsicAxis::Width);
    const bool query_height = axis == Some(IntrinsicAxis::Height);
    Range width { limits.min_width, limits.max_width, inspection ? &inspection->width : nullptr };
    Range height { limits.min_height, limits.max_height, inspection ? &inspection->height : nullptr };
    width.project(spec.width, query_width);
    height.project(spec.height, query_height);
    if ((query_width && width.tight()) || (query_height && height.tight()))
        return Ok(limits);
    if ((query_width || spec.width.prefer == MaxContent) && !width.tight()) {
        auto demand = query(IntrinsicAxis::Width, limits);
        if (!demand)
            return Err(demand.unwrap_err());
        width.fix(*demand, SizeLimit::Intrinsic);
    }
    if (!query_width && (query_height || spec.height.prefer == MaxContent) && !height.tight()) {
        auto demand = query(IntrinsicAxis::Height, limits);
        if (!demand)
            return Err(demand.unwrap_err());
        height.fix(*demand, SizeLimit::Intrinsic);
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
enum class MeasureReason : unsigned char { Initial,
                                           Constraints,
                                           Invalidated,
                                           Padding };
struct LayoutBoundary {
    LayoutConstraints input, content;
    Size output;
    sizing::SizeLimits limits;
};
struct LayoutQuery {
    Option<IntrinsicAxis> axis;
    Option<usize> modifier, child;
    LayoutConstraints input;
    Size output;
};
struct LayoutAllocation {
    usize child;
    Scalar weight, share;
    bool fill;
};
struct LayoutMeasurement {
    MeasureReason reason {};
    LayoutBoundary frame;
    Vec<LayoutBoundary> modifiers;
    Vec<LayoutQuery> queries;
    Vec<LayoutAllocation> allocations;
    bool truncated {};
    auto clone() const -> LayoutMeasurement {
        return { reason, frame, modifiers.clone(), queries.clone(), allocations.clone(), truncated };
    }
};
enum class LayoutIssue { ConstraintConflict,
                         UnsupportedIntrinsic,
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
    Option<IntrinsicAxis> axis {};
    Option<UiId> requester {};
    Option<usize> modifier {};
    Option<NodeStateKey> role {};

    auto issue_name() const -> ref<str> {
        switch (issue) {
        case LayoutIssue::ConstraintConflict:
            return "ConstraintConflict"_str;
        case LayoutIssue::UnsupportedIntrinsic:
            return "UnsupportedIntrinsic"_str;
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
