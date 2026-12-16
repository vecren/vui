export module vui.compose:lazy;
export import :lazy_content;
export import :lazy_state;
import :controls;
import :modifier.value;
import :inputs;
import :lifecycle;
#if LITO_FEAT_COMPOSE_STATISTICS
import :compiler;
import :runtime;
#endif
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
    OptionalLazyState state;
    Insets padding;
    // Resolved at measure time and added to padding without shrinking the scroll viewport.
    PaddingValues content_padding;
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
    Modifier modifier {};
    OptionalNodeRef reference {};
    friend auto operator==(const LazyOptions &, const LazyOptions &) -> bool = default;
};

template <>
struct ParameterEquality<LazyState> : compiler::InstanceEquality<LazyState> {};
template <>
struct ParameterEquality<LazyContent> {
    static constexpr bool comparable = true;
    static auto equal(const LazyContent &a, const LazyContent &b) -> bool {
        return a.identity() == b.identity();
    }
};

[[vui::compose]]
inline auto remember_lazy_state() -> LazyState {
    return remember([] {
        return LazyState {};
    });
}

template <LazyListDeclaration F>
[[vui::compose]]
auto remember_lazy_content(EffectKeys dependencies,
                           [[clang::annotate("vui.compose.declaration.v1")]] F declare,
                           rstd::source_location source = rstd::source_location::current()) -> LazyContent {
#if LITO_FEAT_COMPOSE_STATISTICS
    bool created = false;
#endif
    auto content = remember(rstd::move(dependencies), [&] {
#if LITO_FEAT_COMPOSE_STATISTICS
        created = true;
#endif
        return lazy_content(rstd::move(declare), source);
    });
#if LITO_FEAT_COMPOSE_STATISTICS
    compiler::context(source)->trace_lazy_content(source, created);
#endif
    return content;
}

template <>
inline constexpr bool compiler::input_stable<LazyOptions> = true;
template <>
inline constexpr bool compiler::input_stable<GridCells> = true;

[[vui::compose]]
auto lazy_column(LazyOptions options, LazyContent content) -> Element;

[[vui::compose]]
auto lazy_row(LazyOptions options, LazyContent content) -> Element;

[[vui::compose]]
auto lazy_vertical_grid(GridCells cells, LazyOptions options, LazyContent content) -> Element;

[[vui::compose]]
auto lazy_horizontal_grid(GridCells cells, LazyOptions options, LazyContent content) -> Element;

// Grid-sized lanes with independently measured heights and one virtual viewport.
// Custom spans, sticky items and range decorations are not supported.
[[vui::compose]]
auto lazy_vertical_masonry_grid(GridCells cells, LazyOptions options, LazyContent content) -> Element;
} // namespace vui::compose
