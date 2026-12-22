module;
#include <rstd/macro.hpp>

module vui.compose;
import :flow_row;
import :runtime;

using namespace rstd::prelude;
using rstd::cmp::max;
using rstd::cmp::min;

namespace vui::compose {
namespace {
struct FlowRowLayout {
    FlowRowOptions options;

    auto place(slice<Size> children, LayoutConstraints limits, auto &&put) const -> Result<Size, UiError> {
        Scalar y {}, widest {};
        auto bounded = [](Scalar value, Option<Scalar> limit) {
            return min(value, limit.unwrap_or(value));
        };
        for (usize first {}; first < children.len();) {
            auto row_width = bounded(children[first].width, limits.max_width);
            auto row_height = children[first].height;
            auto end = first + usize(1);
            for (; end < children.len(); ++end) {
                const auto next_width = row_width + options.column_spacing + children[end].width;
                if (limits.max_width && next_width > *limits.max_width)
                    break;
                row_width = next_width;
                row_height = max(row_height, children[end].height);
            }
            if (first != usize {})
                y += options.row_spacing;
            const auto available = limits.max_width.unwrap_or(row_width);
            const auto spare = max(Scalar(0), available - row_width);
            auto x = options.row_alignment == Alignment::End      ? spare
                     : options.row_alignment == Alignment::Center ? spare / 2
                                                                  : 0;
            for (auto index = first; index < end; ++index) {
                const auto slot = options.reverse_items_in_row ? end - usize(1) - (index - first) : index;
                const auto item = children[slot];
                const auto width = bounded(item.width, limits.max_width);
                const auto left = options.right_to_left ? available - x - width : x;
                rstd_try(put(slot, Rect { left, y, width, item.height }));
                x += width + options.column_spacing;
            }
            widest = max(widest, row_width);
            y += row_height;
            first = end;
        }
        return Ok(Size { widest, y });
    }

    auto measure(LayoutMeasureContext &context, LayoutConstraints limits) -> Result<Size, UiError> {
        Vec<Size> children;
        children.reserve(context.child_count());
        for (usize index {}; index < context.child_count(); ++index)
            children.push(rstd_try(context.measure_child(index, { limits.max_width, limits.max_height })));
        auto natural = rstd_try(place(children.as_slice(), limits, [](usize, Rect) -> Result<empty, UiError> {
            return Ok(empty {});
        }));
        natural.height = min(natural.height, limits.max_height.unwrap_or(natural.height));
        return Ok(natural);
    }

    auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
        Vec<Size> children;
        children.reserve(context.child_count());
        for (usize index {}; index < context.child_count(); ++index)
            children.push(rstd_try(context.desired_child(index)));
        const auto natural = rstd_try(place(children.as_slice(), { Some(Scalar(size.width)), {} }, [&](usize index, Rect rect) {
            return context.arrange_child(index, rect);
        }));
        if (natural.height > size.height)
            return context.set_clip({ true, { 0, 0, size.width, size.height }, 0 });
        return Ok(empty {});
    }
};

struct FlowRowElement {
    FlowRowOptions options;

    auto prepare(PrepareContext &context, Option<UiId> previous, NodeStyle style) -> ComposeResult<UiNodeRef> {
        const auto node = previous ? context.edit().existing(*previous) : context.edit().create(LayoutKind::Custom, style);
        context.style(node, style);
        context.edit().layout(node, FlowRowLayout { options });
        return Ok(node);
    }
};
}

auto flow_row(Vec<Element> children, FlowRowOptions options, source_location source) -> Element {
    if (!finite(options.column_spacing) || options.column_spacing < 0 ||
        !finite(options.row_spacing) || options.row_spacing < 0 ||
        !valid_alignment(options.row_alignment) || options.row_alignment == Alignment::Stretch)
        fail(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)), source);
    return element(FlowRowElement { options }, rstd::move(children), source).hit_self(false);
}
}
