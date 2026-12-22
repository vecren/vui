export module vui:layout.container;
import :layout.protocol;
import :node.types;
using namespace rstd::prelude;

export namespace vui {
struct ContainerLayout {
    LayoutKind kind;
    Scalar gap {};
    LinearLayoutOptions linear;
    StackAlignment stack_alignment;
    bool rtl {};

    static auto measurement_changed(LayoutKind parent, const ParentData &before, const ParentData &after) -> bool {
        auto changed = [&](const auto &key) {
            auto a = before.get(key), b = after.get(key);
            return a && b ? *a != *b : a != b;
        };
        if (parent == LayoutKind::Row)
            return changed(row_child_weight) || changed(row_child_weight_fill);
        if (parent == LayoutKind::Column)
            return changed(column_child_weight) || changed(column_child_weight_fill);
        if (parent == LayoutKind::Stack)
            return changed(stack_child_match_parent);
        return true;
    }

    auto measure(LayoutMeasureContext &context, LayoutConstraints limits) const -> Result<Size, UiError> {
        return measure_children(context, limits);
    }

    // Drafts expose the same read-only inputs without installing a layout strategy.
    template <class Context>
    auto measure_children(Context &context, LayoutConstraints limits) const -> Result<Size, UiError> {
        if (kind == LayoutKind::Stack)
            return measure_stack(context, limits);
        const bool row = kind == LayoutKind::Row;
        const auto upper = row ? limits.max_width : limits.max_height;
        const auto count = context.child_count();
        const auto gaps = gap_total(upper, count);
        const bool intrinsic = !upper && context.intrinsic_axis() == Some(row ? IntrinsicAxis::Width : IntrinsicAxis::Height);
        auto weight = [&](usize index) {
            auto data = context.child_parent_data(index);
            auto value = data ? data->get(row ? row_child_weight : column_child_weight) : nullptr;
            return value && (upper || intrinsic) ? *value : Scalar(0);
        };
        Scalar main = gaps, cross {}, largest {}, total {};
        bool pending {};
        auto accept = [&](Result<Size, UiError> result, Scalar ratio) -> Result<Scalar, UiError> {
            if (!result) {
                auto error = result.unwrap_err();
                if (error != UiError::LayoutPending)
                    return Err(error);
                pending = true;
                return Ok(Scalar(0));
            }
            cross = rstd::cmp::max(cross, row ? result->height : result->width);
            auto length = row ? result->width : result->height;
            if (intrinsic && ratio > 0) {
                const auto share = ratio / largest;
                return Ok(share > 0 ? length / share : length / ratio * largest);
            }
            main += length;
            return Ok(Scalar(0));
        };
        LayoutConstraints available { limits.max_width, limits.max_height };
        auto &end = row ? available.max_width : available.max_height;
        auto &start = row ? available.min_width : available.min_height;
        for (usize i {}; i < count; ++i) {
            auto w = weight(i);
            if (!finite(w) || w < 0)
                return Err(UiError::InvalidValue);
            if (w) {
                largest = rstd::cmp::max(largest, w);
                continue;
            }
            if (upper)
                end = Some(rstd::cmp::max(Scalar(0), *upper - main));
            auto measured = context.measure_child(i, available);
            if (upper && (largest > 0 || i + usize(1) < count) && measured && context.intrinsic_axis() == Some(row ? IntrinsicAxis::Height : IntrinsicAxis::Width)) {
                auto probe = context.probe_child(i, available);
                if (!probe)
                    return Err(probe.unwrap_err());
                (row ? measured->width : measured->height) = row ? probe->width : probe->height;
            }
            auto result = accept(rstd::move(measured), 0);
            if (!result)
                return Err(result.unwrap_err());
        }
        if (pending)
            return Err(UiError::LayoutPending);
        if (largest > 0) {
            for (usize i {}; i < count; ++i)
                total += weight(i) / largest;
            const auto remaining = upper ? rstd::cmp::max(Scalar(0), *upper - main) : 0;
            Scalar cumulative {}, previous {}, unit {};
            for (usize i {}; i < count; ++i) {
                auto w = weight(i);
                if (!w)
                    continue;
                if (upper) {
                    cumulative += w / largest;
                    const auto boundary = remaining * (cumulative / total);
                    const auto fill = context.child_parent_data(i)->get(row ? row_child_weight_fill : column_child_weight_fill);
                    end = Some(boundary - previous);
                    start = !fill || *fill ? *end : 0;
                    if constexpr (requires { context.report_weight(i, w, *end, true); })
                        context.report_weight(i, w, *end, !fill || *fill);
                    previous = boundary;
                }
                auto result = accept(context.measure_child(i, available), w);
                if (!result)
                    return Err(result.unwrap_err());
                unit = rstd::cmp::max(unit, *result);
            }
            if (pending)
                return Err(UiError::LayoutPending);
            if (intrinsic)
                main += unit * total;
        }
        return Ok(constrain(row ? Size { main, cross } : Size { cross, main }, limits));
    }

    auto arrange(LayoutArrangeContext &context, Size size) const -> Result<empty, UiError> {
        return arrange_children(context, size);
    }

    template <class Context>
    auto arrange_children(Context &context, Size size) const -> Result<empty, UiError> {
        const auto count = context.child_count();
        if (count == usize())
            return Ok(empty {});
        const bool row = kind == LayoutKind::Row;
        const bool stack = kind == LayoutKind::Stack;
        const auto length = row ? size.width : size.height;
        const auto n = Scalar(count.to_primitive());
        const auto gaps = gap_total(Some(Scalar(length)), count);
        auto spacing = n > 1 ? gaps / (n - 1) : 0;
        Scalar cursor {};
        if (!stack && linear.arrangement != MainAxisArrangement::Start) {
            Scalar occupied = gaps;
            for (usize i {}; i < count; ++i) {
                auto child = context.desired_child(i);
                if (!child)
                    return Err(child.unwrap_err());
                occupied += row ? child->width : child->height;
            }
            const auto free = rstd::cmp::max(Scalar(0), length - occupied);
            switch (linear.arrangement) {
            case MainAxisArrangement::Start:
                break;
            case MainAxisArrangement::Center:
                cursor = free / 2;
                break;
            case MainAxisArrangement::End:
                cursor = free;
                break;
            case MainAxisArrangement::SpaceBetween:
                if (n > 1)
                    spacing += free / (n - 1);
                break;
            case MainAxisArrangement::SpaceAround:
                cursor = free / (2 * n);
                spacing += free / n;
                break;
            case MainAxisArrangement::SpaceEvenly:
                cursor = free / (n + 1);
                spacing += cursor;
                break;
            }
        }
        for (usize i {}; i < count; ++i) {
            auto child = context.desired_child(i);
            if (!child)
                return Err(child.unwrap_err());
            auto x = stack_alignment.horizontal;
            auto y = stack_alignment.vertical;
            if (stack) {
                if (auto override = context.child_parent_data(i, stack_child_alignment)) {
                    if (override->horizontal)
                        x = *override->horizontal;
                    if (override->vertical)
                        y = *override->vertical;
                }
            } else {
                const auto alignment = context.child_parent_data(i, row ? row_child_alignment : column_child_alignment);
                (row ? y : x) = alignment ? *alignment : linear.cross_axis_alignment ? *linear.cross_axis_alignment
                                                                                     : Alignment::Start;
            }
            const auto start = row ? cursor : offset(x, size.width - child->width);
            const auto top = !row && !stack ? cursor : offset(y, size.height - child->height);
            auto result = context.arrange_child(i, { rtl ? size.width - start - child->width : start, top, child->width, child->height });
            if (!result)
                return result;
            cursor += (row ? child->width : child->height) + spacing;
        }
        return Ok(empty {});
    }

  private:
    auto gap_total(Option<Scalar> limit, usize count) const -> Scalar {
        const auto length = count > usize(1) ? gap * Scalar((count - usize(1)).to_primitive()) : Scalar(0);
        return limit ? rstd::min(length, *limit) : length;
    }
    static auto offset(Alignment alignment, Scalar slack) -> Scalar {
        return alignment == Alignment::Center ? slack / 2 : alignment == Alignment::End ? slack
                                                                                        : Scalar(0);
    }
    static auto constrain(Size size, LayoutConstraints limits) -> Size {
        return { rstd::cmp::max(limits.min_width, rstd::min(size.width, limits.max_width.unwrap_or(size.width))),
                 rstd::cmp::max(limits.min_height, rstd::min(size.height, limits.max_height.unwrap_or(size.height))) };
    }
    template <class Context>
    auto measure_stack(Context &context, LayoutConstraints limits) const -> Result<Size, UiError> {
        Size size {};
        bool pending {};
        auto follows = [&](usize i) {
            auto data = context.child_parent_data(i);
            auto match = data ? data->get(stack_child_match_parent) : nullptr;
            return match && *match;
        };
        for (usize i {}; i < context.child_count(); ++i) {
            if (follows(i))
                continue;
            auto result = context.measure_child(i, { limits.max_width, limits.max_height });
            if (!result) {
                if (result.unwrap_err() != UiError::LayoutPending)
                    return Err(result.unwrap_err());
                pending = true;
                continue;
            }
            size.width = rstd::cmp::max(size.width, result->width);
            size.height = rstd::cmp::max(size.height, result->height);
        }
        if (pending)
            return Err(UiError::LayoutPending);
        size = constrain(size, limits);
        if (!context.measuring_intrinsics()) {
            for (usize i {}; i < context.child_count(); ++i) {
                if (!follows(i))
                    continue;
                auto result = context.measure_child(i, { Some(size.width), Some(size.height), size.width, size.height });
                if (!result)
                    return Err(result.unwrap_err());
            }
        }
        return Ok(size);
    }
};
}
