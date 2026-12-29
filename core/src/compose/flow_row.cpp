module vui.compose;
import :flow_row;
import :runtime;

using namespace rstd::prelude;

namespace vui::compose {
namespace {
auto wrapped(LayoutKind kind, Vec<Element> children, Scalar gap, MainAxisArrangement arrangement,
             Alignment align, FlowOptions flow, source_location source) -> Element {
    NativeOptions options;
    options.style.hit_self = false;
    options.style.container.gap = gap;
    options.style.container.linear = { arrangement, Some(align), Some(flow) };
    if (!options.style.container.valid())
        fail(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)), source);
    return native(kind, rstd::move(options), rstd::move(children), source);
}
}

auto flow_row(Vec<Element> children, FlowRowOptions options, source_location source) -> Element {
    if (!valid_alignment(options.row_alignment) || options.row_alignment == Alignment::Stretch)
        fail(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)), source);
    return wrapped(LayoutKind::Row, rstd::move(children), options.column_spacing, options.arrangement.unwrap_or(static_cast<MainAxisArrangement>(options.row_alignment)), options.align, { options.row_spacing, options.max_items_per_row, options.reverse_items_in_row, options.right_to_left }, source);
}

auto flow_column(Vec<Element> children, FlowColumnOptions options, source_location source) -> Element {
    return wrapped(LayoutKind::Column, rstd::move(children), options.row_spacing, options.arrangement, options.align, { options.column_spacing, options.max_items_per_column }, source);
}

auto grid(Vec<Element> children, GridOptions options, source_location source) -> Element {
    if (!(options.min_column_width > 0))
        fail(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)), source);
    return wrapped(LayoutKind::Row, rstd::move(children), options.column_spacing, MainAxisArrangement::Start, options.align, { .line_gap = options.row_spacing, .min_column_width = options.min_column_width }, source);
}
}
