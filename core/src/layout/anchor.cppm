export module vui:layout.anchor;
import :layout.parameters;
using namespace rstd::prelude;

export namespace vui {
struct AnchorSpec {
    Point anchor_min, anchor_max, offset_min, offset_max, pivot;
    Option<Scalar> width, height;
    auto valid() const -> bool {
        auto axis = [](Scalar min, Scalar max, Scalar offset_min, Scalar offset_max, Scalar pivot, Option<Scalar> size) {
            return finite(min) && finite(max) && min >= 0 && max <= 1 && min <= max && finite(offset_min) &&
                   finite(offset_max) && finite(pivot) && pivot >= 0 && pivot <= 1 &&
                   (min == max ? offset_max == 0 && (size.is_none() || (finite(*size) && *size >= 0)) : size.is_none());
        };
        return axis(anchor_min.x, anchor_max.x, offset_min.x, offset_max.x, pivot.x, width) &&
               axis(anchor_min.y, anchor_max.y, offset_min.y, offset_max.y, pivot.y, height);
    }
};
class AnchorLayout {
    LayoutParameters<AnchorSpec> parameters_;
    static auto axis(Scalar min, Scalar max, Scalar first, Scalar last, Scalar pivot, Option<Scalar> explicit_size,
                     Scalar parent, Scalar desired) -> Point {
        if (min == max) {
            auto size = explicit_size.unwrap_or(desired);
            return { parent * min + first - pivot * size, size };
        }
        auto start = parent * min + first;
        return { start, parent * max + last - start };
    }
    static auto placement(AnchorSpec spec, Size parent, Size desired) -> Result<Rect, UiError> {
        if (!spec.valid())
            return Err(UiError::InvalidValue);
        auto x = axis(spec.anchor_min.x, spec.anchor_max.x, spec.offset_min.x, spec.offset_max.x, spec.pivot.x, spec.width, parent.width, desired.width);
        auto y = axis(spec.anchor_min.y, spec.anchor_max.y, spec.offset_min.y, spec.offset_max.y, spec.pivot.y, spec.height, parent.height, desired.height);
        Rect rect { x.x, y.x, x.y, y.y };
        return rect.valid() ? Result<Rect, UiError>(Ok(rect)) : Result<Rect, UiError>(Err(UiError::InvalidValue));
    }

  public:
    auto set(UiRelation relation, AnchorSpec spec) -> Result<empty, UiError> {
        if (!spec.valid())
            return Err(UiError::InvalidValue);
        parameters_.set(relation, spec);
        return Ok(empty {});
    }
    auto measure(LayoutMeasureContext &context, LayoutConstraints constraints) -> Result<Size, UiError> {
        if (!context.measuring_intrinsics())
            parameters_.retain(context);
        auto spec_at = [&](usize index) {
            auto stored = parameters_.get(context.child_relation(index).unwrap());
            return stored ? *stored : AnchorSpec {};
        };
        auto allocation = [](AnchorSpec spec, LayoutConstraints bounds) {
            auto width = spec.width, height = spec.height;
            if (spec.anchor_min.x != spec.anchor_max.x && bounds.max_width)
                width = Some(axis(spec.anchor_min.x, spec.anchor_max.x, spec.offset_min.x, spec.offset_max.x, spec.pivot.x, {}, *bounds.max_width, 0).y);
            if (spec.anchor_min.y != spec.anchor_max.y && bounds.max_height)
                height = Some(axis(spec.anchor_min.y, spec.anchor_max.y, spec.offset_min.y, spec.offset_max.y, spec.pivot.y, {}, *bounds.max_height, 0).y);
            return LayoutConstraints { width, height, width.unwrap_or(0), height.unwrap_or(0) };
        };
        bool resolve_width {}, resolve_height {};
        if (!constraints.max_width || !constraints.max_height)
            for (usize i {}; i < context.child_count(); ++i) {
                const auto spec = spec_at(i);
                resolve_width |= !constraints.max_width && spec.anchor_min.x != spec.anchor_max.x;
                resolve_height |= !constraints.max_height && spec.anchor_min.y != spec.anchor_max.y;
            }
        if (resolve_width || resolve_height) {
            // Resolve the reference extent before assigning fractions of an unbounded axis.
            Size natural { constraints.min_width, constraints.min_height };
            for (usize i {}; i < context.child_count(); ++i) {
                auto probe = context.probe_child(i, allocation(spec_at(i), constraints));
                if (!probe)
                    return Err(probe.unwrap_err());
                natural.width = rstd::cmp::max(natural.width, probe->width);
                natural.height = rstd::cmp::max(natural.height, probe->height);
            }
            if (resolve_width)
                constraints.max_width = Some(natural.width);
            if (resolve_height)
                constraints.max_height = Some(natural.height);
        }
        Size desired { constraints.min_width, constraints.min_height };
        for (usize i {}; i < context.child_count(); ++i) {
            auto allocated = allocation(spec_at(i), constraints);
            if (!allocated.valid())
                return Err(UiError::InvalidValue);
            auto child = context.measure_child(i, allocated);
            if (!child)
                return Err(child.unwrap_err());
            desired.width = rstd::cmp::max(desired.width, child->width);
            desired.height = rstd::cmp::max(desired.height, child->height);
        }
        return Ok(Size { constraints.max_width.unwrap_or(desired.width), constraints.max_height.unwrap_or(desired.height) });
    }
    auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
        for (usize i {}; i < context.child_count(); ++i) {
            auto desired = context.desired_child(i);
            if (desired.is_err())
                return Err(desired.unwrap_err());
            auto spec = parameters_.get(context.child_relation(i).unwrap());
            auto rect = placement(spec ? *spec : AnchorSpec {}, size, desired.unwrap());
            if (rect.is_err())
                return Err(rect.unwrap_err());
            auto slot = rect.unwrap();
            auto arranged = context.arrange_child(i, slot);
            if (arranged.is_err())
                return arranged;
        }
        return Ok(empty {});
    }
};
} // namespace vui
