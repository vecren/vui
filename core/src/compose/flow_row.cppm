export module vui.compose:flow_row;
import :element;

using namespace rstd::prelude;

export namespace vui::compose {
struct FlowRowOptions {
    Scalar column_spacing {}, row_spacing {};
    bool right_to_left {};
    Alignment row_alignment { Alignment::Start };
    bool reverse_items_in_row {};
    unsigned max_items_per_row {};
    Alignment align { Alignment::Start };
    Option<MainAxisArrangement> arrangement;
};

struct FlowColumnOptions {
    Scalar row_spacing {}, column_spacing {};
    unsigned max_items_per_column {};
    Alignment align { Alignment::Start };
    MainAxisArrangement arrangement { MainAxisArrangement::Start };
};
struct GridOptions {
    Scalar min_column_width {}, column_spacing {}, row_spacing {};
    Alignment align { Alignment::Start };
};

auto grid(Vec<Element> children, GridOptions options,
          source_location source = source_location::current()) -> Element;
auto flow_column(Vec<Element> children, FlowColumnOptions options = {},
                 source_location source = source_location::current()) -> Element;
auto flow_row(Vec<Element> children, FlowRowOptions options = {},
              source_location source = source_location::current()) -> Element;
}
