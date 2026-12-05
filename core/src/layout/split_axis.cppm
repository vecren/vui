export module vui:layout.split_axis;
import :types;
using namespace rstd::prelude;

export namespace vui {
enum class SplitSide { Leading,
                       Trailing };

struct SplitPaneExtent {
    Scalar minimum {}, preferred {};
    Option<Scalar> maximum;
    bool visible { true };

    auto operator==(const SplitPaneExtent &) const -> bool = default;
    auto valid() const -> bool {
        return finite(minimum) && minimum >= 0 && finite(preferred) && preferred >= 0 &&
               (!maximum || (finite(*maximum) && *maximum >= 0));
    }
    auto constrain(Scalar extent) const -> Scalar {
        // A pane's hard minimum wins when its bounds conflict.
        return rstd::cmp::max(minimum, maximum ? rstd::min(extent, *maximum) : extent);
    }
};

struct SplitAxisLayout {
    Scalar leading {}, divider {}, trailing {};
    auto trailing_offset() const -> Scalar { return leading + divider; }
    auto extent() const -> Scalar { return trailing_offset() + trailing; }
};

struct SplitPaneReveal {
    Scalar progress { 1 };
    Option<Scalar> expanded_extent;
    auto operator==(const SplitPaneReveal &) const -> bool = default;
    auto valid() const -> bool {
        return finite(progress) && progress >= 0 &&
               (!expanded_extent || (finite(*expanded_extent) && *expanded_extent >= 0));
    }
};

struct SplitAxisReveal {
    SplitPaneReveal leading, trailing;
    auto operator==(const SplitAxisReveal &) const -> bool = default;
    auto shows_divider() const -> bool { return leading.progress > 0 && trailing.progress > 0; }
};

struct SplitResizeRange {
    SplitSide side { SplitSide::Leading };
    Scalar initial {}, minimum {}, maximum {};

    // Delta is measured from the grab point towards the trailing edge.
    auto preferred_after(Scalar delta) const -> Result<Scalar, UiError> {
        if (!finite(delta))
            return Err(UiError::InvalidValue);
        auto extent = initial + (side == SplitSide::Leading ? delta : -delta);
        return Ok(rstd::cmp::max(minimum, rstd::min(extent, maximum)));
    }
};

struct SplitAxis {
    SplitPaneExtent leading, trailing;
    Scalar divider {};
    SplitSide fill { SplitSide::Trailing };

    auto operator==(const SplitAxis &) const -> bool = default;
    auto layout() const -> Result<SplitAxisLayout, UiError> { return solve(None()); }
    auto layout(Scalar available) const -> Result<SplitAxisLayout, UiError> { return solve(Some(available)); }

    auto reveal(Scalar available, const SplitAxisReveal &reveal) const -> Result<SplitAxisLayout, UiError> {
        auto measured = layout(available);
        if (!measured || !reveal.leading.valid() || !reveal.trailing.valid())
            return Err(UiError::InvalidValue);
        auto result = measured.unwrap();
        auto revealed = [](const SplitPaneExtent &pane, SplitPaneReveal value, Scalar normal) -> Scalar {
            if (!pane.visible)
                return 0;
            auto extent = value.progress * value.expanded_extent.unwrap_or(normal);
            return pane.maximum ? rstd::min(extent, *pane.maximum) : extent;
        };
        result.leading = revealed(leading, reveal.leading, result.leading);
        result.trailing = revealed(trailing, reveal.trailing, result.trailing);
        result.divider *= rstd::min(Scalar(1), rstd::min(reveal.leading.progress, reveal.trailing.progress));
        auto extent = result.extent();
        if (!finite(extent))
            return Err(UiError::InvalidValue);
        const bool leading_steady = leading.visible && reveal.leading.progress == 1;
        const bool trailing_steady = trailing.visible && reveal.trailing.progress == 1;
        if (extent < available && (leading_steady || trailing_steady)) {
            const bool give_leading = leading_steady && (!trailing_steady || fill == SplitSide::Leading);
            auto &receiver = give_leading ? result.leading : result.trailing;
            const auto &pane = give_leading ? leading : trailing;
            auto enlarged = receiver + (available - extent);
            receiver = pane.maximum ? rstd::min(enlarged, *pane.maximum) : enlarged;
        } else if (extent > available) {
            auto excess = extent - available;
            auto reduce = [&](Scalar &value, Scalar floor) {
                auto amount = rstd::min(excess, rstd::cmp::max(Scalar(0), value - floor));
                value -= amount;
                excess -= amount;
            };
            // A spring may overshoot, but the visible geometry must fit before the settled panes shrink.
            if (!trailing_steady)
                reduce(result.trailing, 0);
            if (!leading_steady)
                reduce(result.leading, 0);
            if (trailing_steady)
                reduce(result.trailing, trailing.minimum);
            if (leading_steady)
                reduce(result.leading, leading.minimum);
            reduce(result.divider, 0);
        }
        return Ok(result);
    }

    auto resize_range(Scalar available) const -> Result<Option<SplitResizeRange>, UiError> {
        auto measured = layout(available);
        if (measured.is_err())
            return Err(measured.unwrap_err());
        if (!leading.visible || !trailing.visible || divider == 0)
            return Ok(Option<SplitResizeRange> {});
        auto geometry = measured.unwrap();
        const bool leading_fills = fill == SplitSide::Leading;
        const auto &fixed = leading_fills ? trailing : leading;
        const auto &flexible = leading_fills ? leading : trailing;
        auto maximum = fixed.constrain(available - divider - flexible.minimum);
        if (maximum <= fixed.minimum)
            return Ok(Option<SplitResizeRange> {});
        return Ok(Some(SplitResizeRange {
            leading_fills ? SplitSide::Trailing : SplitSide::Leading,
            leading_fills ? geometry.trailing : geometry.leading,
            fixed.minimum,
            maximum,
        }));
    }

  private:
    auto solve(Option<Scalar> available) const -> Result<SplitAxisLayout, UiError> {
        if (!leading.valid() || !trailing.valid() || !finite(divider) || divider < 0 ||
            (fill != SplitSide::Leading && fill != SplitSide::Trailing) ||
            (available && (!finite(*available) || *available < 0)))
            return Err(UiError::InvalidValue);
        if (!leading.visible && !trailing.visible)
            return Ok(SplitAxisLayout {});
        if (!leading.visible || !trailing.visible) {
            const auto &pane = leading.visible ? leading : trailing;
            auto extent = pane.constrain(available.unwrap_or(pane.preferred));
            return Ok(leading.visible ? SplitAxisLayout { extent, 0, 0 } : SplitAxisLayout { 0, 0, extent });
        }

        const bool leading_fills = fill == SplitSide::Leading;
        const auto &flexible = leading_fills ? leading : trailing;
        const auto &fixed = leading_fills ? trailing : leading;
        auto fixed_extent = fixed.constrain(fixed.preferred);
        auto flexible_extent = flexible.constrain(available ? *available - divider - fixed_extent : flexible.preferred);
        // Shrink the preferred pane before clipping either pane below its minimum.
        if (available)
            fixed_extent = fixed.constrain(rstd::min(fixed_extent, *available - divider - flexible_extent));
        auto result = leading_fills ? SplitAxisLayout { flexible_extent, divider, fixed_extent }
                                    : SplitAxisLayout { fixed_extent, divider, flexible_extent };
        if (!finite(result.extent()))
            return Err(UiError::InvalidValue);
        return Ok(result);
    }
};
} // namespace vui
