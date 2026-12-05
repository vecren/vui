export module vui.compose:lazy;
export import :lazy_content;
export import :lazy_state;
import :controls;
export import :lazy_grid;

export namespace vui::compose {
using namespace rstd::prelude;

struct LazyCacheWindow {
    Scalar ahead {}, behind {};
    Index nested_prefetch { 2 };
    auto valid() const -> bool { return finite(ahead) && finite(behind) && ahead >= 0 && behind >= 0; }
    friend auto operator==(const LazyCacheWindow &, const LazyCacheWindow &) -> bool = default;
};

struct LazyOptions {
    Insets padding;
    Scalar spacing {}, cross_spacing {};
    bool reverse_layout {}, user_scroll_enabled { true };
    ScrollMotionOptions motion { .enabled = true };
    Scalar estimated_extent { 48 };
    Alignment cross_alignment { Alignment::Stretch };
    Index overscan { 2 }, max_materialized { 1024 };
    LazyArrangement main_arrangement {}, cross_arrangement {};
    bool prefetch { true };
    Index retained_slots_per_type { 7 };
    Option<LazyCacheWindow> cache_window;
    Index saved_state_capacity { 128 };
    // Masonry can estimate an unmeasured item from mean lane width / aspect ratio.
    Option<Scalar> masonry_estimate_aspect_ratio;
    friend auto operator==(const LazyOptions &, const LazyOptions &) -> bool = default;
};

}

namespace vui::compose {
auto make_lazy_layout(LazyContent content, LazyOptions options, bool horizontal, Option<GridCells> grid,
                      Option<LazyState> state, rstd::source_location source, bool masonry = false) -> Element;
}

export namespace vui::compose {
inline auto lazy_column(LazyContent content, LazyOptions options, LazyState state,
                        rstd::source_location source = rstd::source_location::current()) -> Element {
    return make_lazy_layout(rstd::move(content), options, false, {}, Some(rstd::move(state)), source);
}

inline auto lazy_column(LazyContent content, LazyOptions options = {},
                        rstd::source_location source = rstd::source_location::current()) -> Element {
    return make_lazy_layout(rstd::move(content), options, false, {}, {}, source);
}

inline auto lazy_row(LazyContent content, LazyOptions options, LazyState state,
                     rstd::source_location source = rstd::source_location::current()) -> Element {
    return make_lazy_layout(rstd::move(content), options, true, {}, Some(rstd::move(state)), source);
}

inline auto lazy_row(LazyContent content, LazyOptions options = {},
                     rstd::source_location source = rstd::source_location::current()) -> Element {
    return make_lazy_layout(rstd::move(content), options, true, {}, {}, source);
}

inline auto lazy_vertical_grid(GridCells cells, LazyContent content, LazyOptions options, LazyState state,
                               rstd::source_location source = rstd::source_location::current()) -> Element {
    return make_lazy_layout(rstd::move(content), options, false, Some(cells), Some(rstd::move(state)), source);
}

inline auto lazy_vertical_grid(GridCells cells, LazyContent content, LazyOptions options = {},
                               rstd::source_location source = rstd::source_location::current()) -> Element {
    return make_lazy_layout(rstd::move(content), options, false, Some(cells), {}, source);
}

// Grid-sized lanes with independently measured heights and one virtual viewport.
// Custom spans, sticky items and range decorations are not supported.
inline auto lazy_vertical_masonry_grid(GridCells cells, LazyContent content, LazyOptions options, LazyState state,
                                       rstd::source_location source = rstd::source_location::current()) -> Element {
    return make_lazy_layout(rstd::move(content), options, false, Some(cells), Some(rstd::move(state)), source, true);
}

inline auto lazy_vertical_masonry_grid(GridCells cells, LazyContent content, LazyOptions options = {},
                                       rstd::source_location source = rstd::source_location::current()) -> Element {
    return make_lazy_layout(rstd::move(content), options, false, Some(cells), {}, source, true);
}

inline auto lazy_horizontal_grid(GridCells cells, LazyContent content, LazyOptions options, LazyState state,
                                 rstd::source_location source = rstd::source_location::current()) -> Element {
    return make_lazy_layout(rstd::move(content), options, true, Some(cells), Some(rstd::move(state)), source);
}

inline auto lazy_horizontal_grid(GridCells cells, LazyContent content, LazyOptions options = {},
                                 rstd::source_location source = rstd::source_location::current()) -> Element {
    return make_lazy_layout(rstd::move(content), options, true, Some(cells), {}, source);
}
} // namespace vui::compose
