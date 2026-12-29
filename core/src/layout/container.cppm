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

    auto measure(LayoutMeasureContext &context, LayoutConstraints limits, FlowMeasurement *output = nullptr) const -> Result<Size, UiError> {
        return measure_children(context, limits, output);
    }

    auto arrange(LayoutArrangeContext &context, Size size, const FlowMeasurement *measured = nullptr) const -> Result<empty, UiError> {
        return arrange_children(context, size, measured);
    }

    // Keep the successful measurement with its owner until the next measure.
    template <class Context>
    auto measure_children(Context &context, LayoutConstraints limits, FlowMeasurement *output = nullptr) const -> Result<Size, UiError> {
        const auto &flow = linear.flow;
        if (kind == LayoutKind::Stack)
            return measure_stack(context, limits);
        const bool row = kind == LayoutKind::Row;
        const auto upper = row ? limits.max_width : limits.max_height;
        const auto count = context.child_count();
        const bool intrinsic = !upper && context.intrinsic_axis() == Some(row ? IntrinsicAxis::Width : IntrinsicAxis::Height);
        const bool query_cross = upper && context.intrinsic_axis() == Some(row ? IntrinsicAxis::Height : IntrinsicAxis::Width);
        const bool grid = flow && flow->min_column_width;
        unsigned cap = flow ? flow->max_items : 0;
        GridTracks tracks;
        if (grid) {
            if (!row)
                return Err(UiError::InvalidValue);
            const auto demand = upper ? GridTracks::adaptive_count(*upper, flow->min_column_width, gap)
                                      : rstd::cmp::max(Scalar(1), Scalar(count.to_primitive()));
            const auto slots = rstd::min(demand, Scalar(4294967295.));
            cap = unsigned(slots);
            tracks = upper ? GridTracks::distribute(rstd::cmp::max(Scalar(0), *upper - (slots - 1) * gap), slots, gap)
                           : GridTracks { flow->min_column_width };
        }
        if (context.measuring_intrinsics())
            output = nullptr;
        if (flow && output) {
            output->lines.clear();
            output->columns = grid ? cap : 0;
            output->lower = output->upper = 0;
            if (grid && upper) {
                const auto stride = flow->min_column_width + gap;
                if (cap > 1)
                    output->lower = (cap - 1) * stride + flow->min_column_width;
                output->upper = cap * stride + flow->min_column_width;
            }
        }
        auto weight = [&](usize index) {
            auto data = context.child_parent_data(index);
            auto value = data ? data->get(row ? row_child_weight : column_child_weight) : nullptr;
            return value && (grid || upper || intrinsic) ? *value : Scalar(0);
        };
        const LayoutConstraints available { limits.max_width, limits.max_height };
        FlowLine line;
        line.main = flow ? 0 : gap_total(upper, count);
        Scalar largest {}, basis {}, longest {}, extent {};
        bool pending {};
        auto measure_item = [&](usize i, LayoutConstraints range, bool need_main) -> Result<Size, UiError> {
            auto size = context.measure_child(i, range);
            if (!size && size.unwrap_err() == UiError::LayoutPending) {
                pending = true;
                return Ok(Size {});
            }
            if (size && query_cross && need_main) {
                auto probe = context.probe_child(i, range);
                if (!probe)
                    return Err(probe.unwrap_err());
                (row ? size->width : size->height) = row ? probe->width : probe->height;
            }
            return size;
        };
        auto finish = [&](usize end) -> Result<empty, UiError> {
            line.end = end;
            if (largest > 0) {
                Scalar total {}, cumulative {}, previous {}, unit {};
                for (auto i = line.first; i < end; ++i)
                    total += weight(i) / largest;
                const auto remaining = upper ? rstd::cmp::max(Scalar(0), *upper - line.main) : 0;
                for (auto i = line.first; i < end; ++i) {
                    const auto w = weight(i);
                    if (!w)
                        continue;
                    auto range = available;
                    if (upper) {
                        cumulative += w / largest;
                        const auto boundary = remaining * (cumulative / total);
                        const auto share = boundary - previous;
                        const auto fill = context.child_parent_data(i)->get(row ? row_child_weight_fill : column_child_weight_fill);
                        (row ? range.max_width : range.max_height) = Some(Scalar(share));
                        (row ? range.min_width : range.min_height) = !fill || *fill ? share : 0;
                        if constexpr (requires { context.report_weight(i, w, share, true); })
                            context.report_weight(i, w, share, !fill || *fill);
                        previous = boundary;
                    }
                    auto size = measure_item(i, range, false);
                    if (!size)
                        return Err(size.unwrap_err());
                    const auto length = row ? size->width : size->height;
                    line.cross = rstd::cmp::max(line.cross, row ? size->height : size->width);
                    if (intrinsic) {
                        const auto share = w / largest;
                        unit = rstd::cmp::max(unit, share > 0 ? length / share : length / w * largest);
                    } else
                        line.main += length;
                }
                if (intrinsic)
                    line.main += unit * total;
            }
            longest = rstd::cmp::max(longest, line.main);
            extent = line.offset + line.cross;
            if (flow && output)
                output->lines.push(FlowLine(line));
            return Ok(empty {});
        };
        for (usize i {}; i < count; ++i) {
            const auto w = weight(i);
            if (!finite(w) || w < 0 || (grid && w))
                return Err(UiError::InvalidValue);
            auto range = available;
            if (grid) {
                range.min_width = tracks.at(Scalar((i % usize(cap)).to_primitive()));
                range.max_width = Some(range.min_width);
            } else if (!flow && upper && !w)
                (row ? range.max_width : range.max_height) = Some(rstd::cmp::max(Scalar(0), *upper - line.main));
            Size child {};
            if (!w) {
                auto size = measure_item(i, range, !grid && (flow || largest > 0 || i + usize(1) < count));
                if (!size)
                    return Err(size.unwrap_err());
                child = *size;
            } else if (flow && upper) {
                auto probe = context.probe_child(i, available);
                if (!probe)
                    return Err(probe.unwrap_err());
                child = *probe;
            }
            const auto length = row ? child.width : child.height;
            if (flow) {
                const auto next = basis + gap + length;
                const bool full = cap && i - line.first >= usize(cap);
                if (output && upper && !grid && !full && i != line.first) {
                    if (next <= *upper)
                        output->lower = rstd::cmp::max(output->lower, next);
                    else if (!output->upper || next < output->upper)
                        output->upper = next;
                }
                if (i != line.first && (full || (!grid && upper && next > *upper))) {
                    auto done = finish(i);
                    if (!done)
                        return Err(done.unwrap_err());
                    line = { line.number + usize(1), i, i, extent + flow->line_gap };
                    largest = 0;
                }
                basis = i == line.first ? length : next;
                if (i != line.first)
                    line.main += gap;
            }
            if (w)
                largest = rstd::cmp::max(largest, w);
            else {
                line.main += length;
                line.cross = rstd::cmp::max(line.cross, row ? child.height : child.width);
            }
        }
        if (count != usize()) {
            auto done = finish(count);
            if (!done)
                return Err(done.unwrap_err());
        }
        if (pending)
            return Err(UiError::LayoutPending);
        if (grid && upper)
            longest = *upper;
        return Ok(constrain(row ? Size { longest, extent } : Size { extent, longest }, limits));
    }

    template <class Context>
    auto arrange_children(Context &context, Size size, const FlowMeasurement *measured = nullptr) const -> Result<empty, UiError> {
        if (!linear.flow)
            return arrange_range(context, size, {}, context.child_count(), 0, false);
        if (!measured || (measured->lines.is_empty() ? usize() : measured->lines[measured->lines.len() - usize(1)].end) != context.child_count())
            return Err(UiError::InvalidValue);
        const bool row = kind == LayoutKind::Row;
        const bool mirror = rtl || linear.flow->right_to_left;
        Scalar extent {};
        for (const auto &line : measured->lines) {
            if constexpr (requires { context.report_line(line, measured->columns); })
                context.report_line(line, measured->columns);
            const auto inner = row ? Size { size.width, line.cross } : Size { line.cross, size.height };
            extent = line.offset + line.cross;
            const auto offset = !row && mirror ? size.width - extent : line.offset;
            auto result = arrange_range(context, inner, line.first, line.end - line.first, offset, linear.flow->reverse_items);
            if (!result)
                return result;
        }
        if constexpr (requires { context.set_clip({ true, { 0, 0, size.width, size.height }, 0 }); }) {
            if (extent > (row ? size.height : size.width))
                return context.set_clip({ true, { 0, 0, size.width, size.height }, 0 });
        }
        return Ok(empty {});
    }

  private:
    template <class Context>
    auto arrange_range(Context &context, Size size, usize first, usize count, Scalar line_offset, bool reverse) const -> Result<empty, UiError> {
        if (count == usize())
            return Ok(empty {});
        const bool mirror = rtl || (linear.flow && linear.flow->right_to_left);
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
                auto child = context.desired_child(first + i);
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
            const auto index = first + (reverse ? count - usize(1) - i : i);
            auto child = context.desired_child(index);
            if (!child)
                return Err(child.unwrap_err());
            auto x = stack_alignment.horizontal;
            auto y = stack_alignment.vertical;
            if (stack) {
                if (auto override = context.child_parent_data(index, stack_child_alignment)) {
                    if (override->horizontal)
                        x = *override->horizontal;
                    if (override->vertical)
                        y = *override->vertical;
                }
            } else {
                const auto alignment = context.child_parent_data(index, row ? row_child_alignment : column_child_alignment);
                (row ? y : x) = alignment ? *alignment : linear.cross_axis_alignment ? *linear.cross_axis_alignment
                                                                                     : Alignment::Start;
            }
            const auto start = row ? cursor : offset(x, size.width - child->width);
            const auto top = !row && !stack ? cursor : offset(y, size.height - child->height);
            const auto left = mirror ? size.width - start - child->width : start;
            auto result = context.arrange_child(index, { left + (row ? 0 : line_offset), top + (row ? line_offset : 0), child->width, child->height });
            if (!result)
                return result;
            cursor += (row ? child->width : child->height) + spacing;
        }
        return Ok(empty {});
    }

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
