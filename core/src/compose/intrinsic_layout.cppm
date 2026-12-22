export module vui.compose:intrinsic_layout;
import :element;
import :runtime;

using namespace rstd::prelude;
using rstd::cmp::max;
using rstd::cmp::min;

namespace vui::compose {
export struct IntrinsicInsetOptions {
    Scalar horizontal {};
    Option<Scalar> height;
    bool ceil_content_width {};
};

namespace {
auto bounded(Scalar value, Scalar minimum, Option<Scalar> maximum) -> Scalar {
    return max(minimum, min(value, maximum.unwrap_or(value)));
}

template <class Layout>
auto prepare_layout(const Layout &layout, PrepareContext &context, Option<UiId> previous, NodeStyle style)
    -> ComposeResult<UiNodeRef> {
    const auto node = previous ? context.edit().existing(*previous) : context.edit().create(LayoutKind::Custom, style);
    context.style(node, style);
    context.edit().layout(node, layout);
    return Ok(node);
}

struct TrailingClipRow {
    Scalar spacing;

    auto measure(LayoutMeasureContext &context, LayoutConstraints limits) -> Result<Size, UiError> {
        Size result {};
        for (usize i; i < context.child_count(); ++i) {
            auto child = context.measure_child(i, { limits.max_width, limits.max_height });
            if (!child)
                return Err(child.unwrap_err());
            result.width += child->width + (i == usize() ? 0 : spacing);
            result.height = max(result.height, child->height);
        }
        return Ok(Size { bounded(result.width, limits.min_width, limits.max_width),
                         bounded(result.height, limits.min_height, limits.max_height) });
    }

    auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
        if (auto clip = context.set_clip({ true, Rect { 0, 0, size.width, size.height } }); !clip)
            return clip;
        auto right = size.width;
        for (auto i = context.child_count(); i > usize();) {
            i -= usize(1);
            auto child = context.desired_child(i);
            if (!child)
                return Err(child.unwrap_err());
            if (auto result = context.place_child(i, { { right - child->width, 0, child->width, child->height }, *child, {} });
                !result)
                return result;
            right -= child->width + spacing;
        }
        return Ok(empty {});
    }

    auto prepare(PrepareContext &context, Option<UiId> previous, NodeStyle style) -> ComposeResult<UiNodeRef> {
        return prepare_layout(*this, context, previous, style);
    }
};

struct IntrinsicInset {
    IntrinsicInsetOptions options;

    auto measure(LayoutMeasureContext &context, LayoutConstraints limits) -> Result<Size, UiError> {
        if (context.child_count() != usize(1))
            return Err(UiError::InvalidValue);
        const auto limit = options.height ? Some(bounded(*options.height, limits.min_height, limits.max_height))
                                          : limits.max_height;
        auto width = limits.min_width;
        if (!limits.max_width || *limits.max_width > width) {
            auto natural = context.query_child(usize(), IntrinsicAxis::Width, { {}, limit });
            if (!natural)
                return Err(natural.unwrap_err());
            const auto content = options.ceil_content_width ? Scalar(f64(*natural).ceil().to_primitive()) : *natural;
            width = bounded(content + 2 * options.horizontal, limits.min_width, limits.max_width);
        }
        auto child = context.measure_child(usize(), { Some(max(Scalar(0), width - 2 * options.horizontal)), limit });
        if (!child)
            return Err(child.unwrap_err());
        const auto height = bounded(options.height.unwrap_or(child->height), limits.min_height, limits.max_height);
        return Ok(Size { width, height });
    }

    auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
        const auto start = min(options.horizontal, size.width / 2);
        if (auto clip = context.set_clip({ true, Rect { 0, 0, size.width, size.height } }); !clip)
            return clip;
        return context.arrange_child(usize(), { start, 0, size.width - 2 * start, size.height });
    }

    auto prepare(PrepareContext &context, Option<UiId> previous, NodeStyle style) -> ComposeResult<UiNodeRef> {
        return prepare_layout(*this, context, previous, style);
    }
};
} // namespace

// Keep each child's measured width; clip overflow at the leading edge of the row.
export auto trailing_clip_row(Vec<Element> children, Scalar spacing = 0,
                              source_location source = source_location::current()) -> Element {
    if (!finite(spacing) || spacing < 0)
        fail(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)), source);
    return element(TrailingClipRow { spacing }, rstd::move(children), source).hit_self(false);
}

// Size from one child's intrinsic width before applying inset and the parent constraints.
export auto intrinsic_inset(Element child, IntrinsicInsetOptions options = {},
                            source_location source = source_location::current()) -> Element {
    if (!finite(options.horizontal) || options.horizontal < 0 ||
        (options.height && (!finite(*options.height) || *options.height < 0)))
        fail(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)), source);
    Vec<Element> children;
    children.push(rstd::move(child));
    return element(IntrinsicInset { options }, rstd::move(children), source).hit_self(false);
}
} // namespace vui::compose
