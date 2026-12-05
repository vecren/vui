module;
#include <rstd/macro.hpp>

module vui.compose;
import :flow_row;
import :runtime;

using namespace rstd::prelude;
using rstd::cmp::max;

namespace vui::compose {
namespace {
struct FlowRowLayout {
    FlowRowOptions options;

    auto place(usize count, Option<Scalar> width, auto &&size_at, auto &&put) const -> Result<Size, UiError> {
        Scalar x{}, y{}, row_height{}, widest{};
        bool row_started{};
        for (usize i{}; i < count; ++i) {
            const auto item = rstd_try(size_at(i));
            auto start = row_started ? x + options.column_spacing : x;
            if (row_started && width && start + item.width > *width) {
                widest = max(widest, x);
                y += row_height + options.row_spacing;
                row_height = 0;
                start = 0;
            }
            const auto left = options.right_to_left && width ? *width - start - item.width : start;
            rstd_try(put(i, Rect{left, y, item.width, item.height}));
            x = start + item.width;
            row_height = max(row_height, item.height);
            row_started = true;
        }
        return Ok(Size{max(widest, x), y + row_height});
    }

    auto measure(LayoutMeasureContext &context, LayoutConstraints limits) -> Result<Size, UiError> {
        return place(context.child_count(), limits.max_width,
                     [&](usize index) { return context.measure_child(index, {limits.max_width, limits.max_height}); },
                     [](usize, Rect) -> Result<empty, UiError> { return Ok(empty{}); });
    }

    auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
        rstd_try(place(context.child_count(), Some(Scalar(size.width)),
                       [&](usize index) { return context.desired_child(index); },
                       [&](usize index, Rect rect) { return context.arrange_child(index, rect); }));
        return Ok(empty{});
    }
};

struct FlowRowElement {
    FlowRowOptions options;

    auto prepare(PrepareContext &context, Option<UiId> previous, NodeStyle style) -> ComposeResult<UiNodeRef> {
        const auto node = previous ? context.edit().existing(*previous) : context.edit().create(LayoutKind::Custom, style);
        context.style(node, style);
        context.edit().layout(node, FlowRowLayout{options});
        return Ok(node);
    }
};
}

auto flow_row(Vec<Element> children, FlowRowOptions options, source_location source) -> Element {
    if (!finite(options.column_spacing) || options.column_spacing < 0 ||
        !finite(options.row_spacing) || options.row_spacing < 0)
        fail(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)), source);
    return element(FlowRowElement{options}, rstd::move(children), source).hit_self(false);
}
}
