export module vui.compose:flow_row;
import :element;

using namespace rstd::prelude;

export namespace vui::compose {
struct FlowRowOptions {
    Scalar column_spacing {}, row_spacing {};
    bool right_to_left {};
    Alignment row_alignment { Alignment::Start };
    bool reverse_items_in_row {};
};

auto flow_row(Vec<Element> children, FlowRowOptions options = {},
              source_location source = source_location::current()) -> Element;
}
