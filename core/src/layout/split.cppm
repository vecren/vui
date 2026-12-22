export module vui:layout.split;
import :layout.protocol;
import :layout.split_axis;
using namespace rstd::prelude;

export namespace vui {
enum class SplitOrientation { Horizontal,
                              Vertical };

// Child order is leading pane, trailing pane, then optional divider.
// The caller keeps skipped children mounted with visible=false.
struct SplitLayout {
    SplitAxis axis;
    SplitOrientation orientation { SplitOrientation::Horizontal };
    Option<SplitAxisReveal> reveal;
    Option<SplitSide> edge_divider;
    bool preserve_divider_extent {};

    auto operator==(const SplitLayout &) const -> bool = default;
    auto shows_divider() const -> bool {
        return axis.divider > 0 && (edge_divider || (axis.leading.visible && axis.trailing.visible &&
                                                     (!reveal || reveal->shows_divider())));
    }

    auto measure(LayoutMeasureContext &context, LayoutConstraints constraints) -> Result<Size, UiError> {
        if (!valid_slots(context.child_count()) || !constraints.valid())
            return Err(UiError::InvalidValue);
        const auto main_max = horizontal() ? constraints.max_width : constraints.max_height;
        const auto cross_max = horizontal() ? constraints.max_height : constraints.max_width;
        const auto main_min = horizontal() ? constraints.min_width : constraints.min_height;
        const auto cross_min = horizontal() ? constraints.min_height : constraints.min_width;
        auto target = main_max ? axis.layout(*main_max) : axis.layout();
        if (!target)
            return Err(target.unwrap_err());
        const auto main_size = main_max ? *main_max : rstd::cmp::max(main_min, target->extent());
        auto resolved = resolve(main_size);
        if (!resolved)
            return Err(resolved.unwrap_err());
        const auto geometry = resolved.unwrap();
        const auto cross_floor = cross_max ? *cross_max : Scalar {};
        auto cross_size = cross_max ? *cross_max : cross_min;
        for (usize i {}; i < context.child_count(); ++i) {
            if (!visible(i)) {
                auto skipped = context.skip_hidden_child(i);
                if (!skipped)
                    return Err(skipped.unwrap_err());
                continue;
            }
            auto extent = slot_extent(geometry, i, main_size);
            const auto child_limits = horizontal() ? LayoutConstraints { Some(extent), cross_max, extent, cross_floor }
                                                   : LayoutConstraints { cross_max, Some(extent), cross_floor, extent };
            auto measured = context.measure_child(i, child_limits);
            if (!measured)
                return Err(measured.unwrap_err());
            cross_size = rstd::cmp::max(cross_size, horizontal() ? measured->height : measured->width);
        }
        return Ok(horizontal() ? Size { main_size, cross_size } : Size { cross_size, main_size });
    }

    auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
        if (!valid_slots(context.child_count()) || !size.valid())
            return Err(UiError::InvalidValue);
        const auto main = horizontal() ? size.width : size.height;
        const auto cross = horizontal() ? size.height : size.width;
        auto resolved = resolve(main);
        if (!resolved)
            return Err(resolved.unwrap_err());
        const auto geometry = resolved.unwrap();
        if (geometry.extent() > main) {
            auto clipped = context.set_clip({ true, { 0, 0, size.width, size.height }, 0 });
            if (!clipped)
                return clipped;
        }
        for (usize i {}; i < context.child_count(); ++i) {
            if (!visible(i)) {
                auto skipped = context.skip_hidden_child(i);
                if (!skipped)
                    return skipped;
                continue;
            }
            const auto extent = slot_extent(geometry, i, main);
            const auto offset = i == usize(0) ? 0 : i == usize(1) ? geometry.trailing_offset()
                                                                  : divider_offset(geometry, main, extent);
            const auto slot = horizontal() ? Rect { offset, 0, extent, cross } : Rect { 0, offset, cross, extent };
            auto measured = context.desired_child(i);
            if (!measured)
                return Err(measured.unwrap_err());
            auto placed = context.place_child(i, { slot, *measured, {} });
            if (!placed)
                return placed;
        }
        return Ok(empty {});
    }

  private:
    auto resolve(Scalar available) const -> Result<SplitAxisLayout, UiError> {
        return reveal ? axis.reveal(available, *reveal) : axis.layout(available);
    }
    auto horizontal() const -> bool { return orientation == SplitOrientation::Horizontal; }
    auto valid_slots(usize count) const -> bool {
        return (horizontal() || orientation == SplitOrientation::Vertical) && (count == usize(2) || count == usize(3));
    }
    auto visible(usize i) const -> bool {
        return i == usize(0) ? axis.leading.visible : i == usize(1) ? axis.trailing.visible
                                                                    : shows_divider();
    }
    auto slot_extent(SplitAxisLayout geometry, usize i, Scalar main) const -> Scalar {
        if (i == usize(2) && (edge_divider || preserve_divider_extent))
            return rstd::min(axis.divider, main);
        return i == usize(0) ? geometry.leading : i == usize(1) ? geometry.trailing
                                                                : geometry.divider;
    }
    auto divider_offset(SplitAxisLayout geometry, Scalar main, Scalar extent) const -> Scalar {
        if (edge_divider)
            return *edge_divider == SplitSide::Trailing ? main - extent : 0;
        if (preserve_divider_extent)
            return rstd::cmp::max(Scalar {}, rstd::min(main - extent, geometry.leading + (geometry.divider - extent) / 2));
        return geometry.leading;
    }
};
} // namespace vui
