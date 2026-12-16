module vui.compose;
import :modifier.value;
import :modifier.node;
import :types;

using namespace rstd::prelude;
using rstd::cmp::max;
using rstd::cmp::min;
using vui::compose::detail::make_composition_rc;

namespace vui::compose {
namespace {
struct PreferredSize {
    using Node = PreferredSize;
    Option<Scalar> width, height;

    auto eq(const PreferredSize &other) const noexcept -> bool { return width == other.width && height == other.height; }
    auto ne(const PreferredSize &other) const noexcept -> bool { return !eq(other); }
    auto create() const -> ComposeResult<Node> { return Ok(*this); }
    auto update(Node &node, BehaviorContext &) const -> ComposeResult<empty> {
        node = *this;
        return Ok(empty {});
    }

    auto measure(ModifierMeasureContext &context, LayoutConstraints limits) -> Result<Size, UiError> {
        return context.measure_sized_content(limits, width, height);
    }

    auto arrange(ModifierArrangeContext &context, Size size) -> Result<empty, UiError> {
        return context.place_content({ { 0, 0, size.width, size.height }, size, {} });
    }
};

struct Padding {
    using Node = Padding;
    PaddingValues values;
    Insets insets;

    auto extent() const -> Size { return { insets.left + insets.right, insets.top + insets.bottom }; }
    auto eq(const Padding &other) const noexcept -> bool { return values == other.values; }
    auto ne(const Padding &other) const noexcept -> bool { return !eq(other); }
    auto create() const -> ComposeResult<Node> { return Ok(*this); }
    auto update(Node &node, BehaviorContext &) const -> ComposeResult<empty> {
        node.values = values;
        return Ok(empty {});
    }

    auto measure(ModifierMeasureContext &context, LayoutConstraints limits) -> Result<Size, UiError> {
        auto resolved = context.resolve_padding(values);
        if (resolved.is_err())
            return Err(resolved.unwrap_err());
        const auto total = Size { resolved->left + resolved->right, resolved->top + resolved->bottom };
        auto width = [total](Scalar length) {
            return max(Scalar(0), length - total.width);
        };
        auto height = [total](Scalar length) {
            return max(Scalar(0), length - total.height);
        };
        auto inner = context.measure_content({ limits.max_width.map(width), limits.max_height.map(height), width(limits.min_width), height(limits.min_height) });
        if (inner.is_err())
            return inner;
        if (!context.measuring_intrinsics())
            insets = *resolved;
        auto fit = [](Scalar outer, Scalar minimum, Option<Scalar> maximum) {
            outer = max(outer, minimum);
            return min(outer, maximum.unwrap_or(outer));
        };
        return Ok(Size { fit(inner->width + total.width, limits.min_width, limits.max_width),
                         fit(inner->height + total.height, limits.min_height, limits.max_height) });
    }

    auto arrange(ModifierArrangeContext &context, Size size) -> Result<empty, UiError> {
        const auto total = extent();
        auto offset = [](Scalar start, Scalar sum, Scalar available) {
            return sum > available ? (start / sum) * available : start;
        };
        const auto x = offset(insets.left, total.width, size.width);
        const auto y = offset(insets.top, total.height, size.height);
        const Size content { max(Scalar(0), size.width - total.width), max(Scalar(0), size.height - total.height) };
        return context.place_content({ { x, y, content.width, content.height }, content, {} });
    }
};

struct ConsumeInsets {
    using Node = ConsumeInsets;
    PaddingValues values;
    bool window;

    auto eq(const ConsumeInsets &other) const noexcept -> bool { return window == other.window && values == other.values; }
    auto ne(const ConsumeInsets &other) const noexcept -> bool { return !eq(other); }
    auto create() const -> ComposeResult<Node> { return Ok(*this); }
    auto update(Node &node, BehaviorContext &) const -> ComposeResult<empty> {
        node = *this;
        return Ok(empty {});
    }

    auto measure(ModifierMeasureContext &context, LayoutConstraints limits) -> Result<Size, UiError> {
        auto resolved = context.resolve_padding(values);
        if (resolved.is_err())
            return Err(resolved.unwrap_err());
        const auto padding = window ? resolved->exclude(context.consumed_window_insets()) : *resolved;
        return context.measure_content_consuming(limits, padding);
    }

    auto arrange(ModifierArrangeContext &context, Size size) -> Result<empty, UiError> {
        return context.place_content({ { 0, 0, size.width, size.height }, size, {} });
    }
};

struct Background {
    using Node = Background;
    Color color;
    Scalar radius;

    auto eq(const Background &other) const noexcept -> bool { return color == other.color && radius == other.radius; }
    auto ne(const Background &other) const noexcept -> bool { return !eq(other); }
    auto create() const -> ComposeResult<Node> { return Ok(*this); }
    auto update(Node &node, BehaviorContext &) const -> ComposeResult<empty> {
        node = *this;
        return Ok(empty {});
    }

    auto draw(ModifierDrawContext &context) -> Result<empty, UiError> {
        auto &paint = context.paint();
        const auto size = paint.size();
        paint.canvas().rect({ 0, 0, size.width, size.height }, color, radius);
        return context.draw_content();
    }
};

struct ClipShape {
    using Node = ClipShape;
    static constexpr bool auto_invalidate = false;
    Shape shape;
    bool fill_bounds {};

    auto eq(const ClipShape &other) const noexcept -> bool {
        return fill_bounds == other.fill_bounds && shape == other.shape;
    }
    auto ne(const ClipShape &other) const noexcept -> bool { return !eq(other); }
    auto create() const -> ComposeResult<Node> { return Ok(*this); }
    auto update(Node &node, BehaviorContext &context) const -> ComposeResult<empty> {
        node = *this;
        context.invalidate_placement();
        return Ok(empty {});
    }

    auto measure(ModifierMeasureContext &context, LayoutConstraints limits) -> Result<Size, UiError> {
        return context.measure_content(limits);
    }

    auto arrange(ModifierArrangeContext &context, Size size) -> Result<empty, UiError> {
        const Rect bounds { 0, 0, size.width, size.height };
        auto clip = shape;
        if (fill_bounds)
            clip.bounds = bounds;
        auto clipped = context.clip_content({ true, clip });
        if (clipped.is_err())
            return clipped;
        return context.place_content({ bounds, size, {} });
    }
};
}

auto Modifier::writable() -> MemoryVector<BehaviorDeclaration> & {
    if (!declarations_)
        declarations_ = make_composition_rc<MemoryVector<BehaviorDeclaration>>(detail::composition_allocator());
    else if (!declarations_.is_unique())
        declarations_ = make_composition_rc<MemoryVector<BehaviorDeclaration>>(declarations_->clone());
    return *declarations_.get();
}

auto Modifier::eq(const Modifier &other) const noexcept -> bool {
    if (declarations_.get() == other.declarations_.get())
        return true;
    const auto left = elements(), right = other.elements();
    if (left.len() != right.len())
        return false;
    for (usize i {}; i < left.len(); ++i) {
        auto &before = left[i].element;
        auto &after = right[i].element;
        if (before.get() != after.get() && !before->equivalent(*after))
            return false;
    }
    return true;
}

auto Modifier::then(const Modifier &other) const & -> Modifier { return clone().then(other); }
auto Modifier::then(const Modifier &other) && -> Modifier {
    if (is_empty())
        return other;
    if (!other.is_empty())
        writable().extend_from_slice(other.elements());
    return rstd::move(*this);
}

auto Modifier::then(BehaviorDeclaration value) const & -> Modifier { return clone().then(rstd::move(value)); }
auto Modifier::then(BehaviorDeclaration value) && -> Modifier {
    writable().push(rstd::move(value));
    return rstd::move(*this);
}

auto Modifier::width(Scalar value) const & -> Modifier { return clone().width(value); }
auto Modifier::width(Scalar value) && -> Modifier {
    if (!finite(value) || value < 0)
        fail(ComposeError(ComposeStage::Evaluation, Some(UiError::InvalidValue)));
    return rstd::move(*this).then(PreferredSize { Some(value), {} });
}

auto Modifier::height(Scalar value) const & -> Modifier { return clone().height(value); }
auto Modifier::height(Scalar value) && -> Modifier {
    if (!finite(value) || value < 0)
        fail(ComposeError(ComposeStage::Evaluation, Some(UiError::InvalidValue)));
    return rstd::move(*this).then(PreferredSize { {}, Some(value) });
}

auto Modifier::size(Size value) const & -> Modifier { return clone().size(value); }
auto Modifier::size(Size value) && -> Modifier {
    if (!value.valid())
        fail(ComposeError(ComposeStage::Evaluation, Some(UiError::InvalidValue)));
    return rstd::move(*this).then(PreferredSize { Some(value.width), Some(value.height) });
}

auto Modifier::padding(Scalar amount) const & -> Modifier { return clone().padding(amount); }
auto Modifier::padding(Scalar amount) && -> Modifier {
    return rstd::move(*this).padding(Insets { amount, amount, amount, amount });
}

auto Modifier::padding(Insets insets) const & -> Modifier { return clone().padding(insets); }
auto Modifier::padding(Insets insets) && -> Modifier {
    if (!insets.valid_padding())
        fail(ComposeError(ComposeStage::Evaluation, Some(UiError::InvalidValue)));
    return rstd::move(*this).padding(PaddingValues(insets));
}

auto Modifier::padding(PaddingValues values) const & -> Modifier { return clone().padding(rstd::move(values)); }
auto Modifier::padding(PaddingValues values) && -> Modifier {
    return rstd::move(*this).then(Padding { rstd::move(values), {} });
}

auto Modifier::consume_window_insets(Insets insets) const & -> Modifier { return clone().consume_window_insets(insets); }
auto Modifier::consume_window_insets(Insets insets) && -> Modifier {
    if (!insets.valid_padding())
        fail(ComposeError(ComposeStage::Evaluation, Some(UiError::InvalidValue)));
    return rstd::move(*this).then(ConsumeInsets { PaddingValues(insets), true });
}

auto Modifier::consume_window_insets(PaddingValues padding) const & -> Modifier {
    return clone().consume_window_insets(rstd::move(padding));
}
auto Modifier::consume_window_insets(PaddingValues padding) && -> Modifier {
    return rstd::move(*this).then(ConsumeInsets { rstd::move(padding), false });
}

auto Modifier::background(Color color, Scalar radius) const & -> Modifier { return clone().background(color, radius); }
auto Modifier::background(Color color, Scalar radius) && -> Modifier {
    if (!color.valid() || !finite(radius) || radius < 0)
        fail(ComposeError(ComposeStage::Evaluation, Some(UiError::InvalidValue)));
    return rstd::move(*this).then(Background { color, radius });
}

auto Modifier::clip(Scalar radius) const & -> Modifier { return clone().clip(radius); }
auto Modifier::clip(Scalar radius) && -> Modifier {
    if (!finite(radius) || radius < 0)
        fail(ComposeError(ComposeStage::Evaluation, Some(UiError::InvalidValue)));
    return rstd::move(*this).then(ClipShape { Shape::rounded_rect({}, radius), true });
}

auto Modifier::clip(Shape shape) const & -> Modifier { return clone().clip(shape); }
auto Modifier::clip(Shape shape) && -> Modifier {
    if (!shape.valid())
        fail(ComposeError(ComposeStage::Evaluation, Some(UiError::InvalidValue)));
    return rstd::move(*this).then(ClipShape { shape });
}
} // namespace vui::compose
