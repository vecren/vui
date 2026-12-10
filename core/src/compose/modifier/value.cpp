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
struct Padding {
    using Node = Padding;
    Scalar amount;

    auto eq(const Padding &other) const noexcept -> bool { return amount == other.amount; }
    auto ne(const Padding &other) const noexcept -> bool { return !eq(other); }
    auto create() const -> ComposeResult<Node> { return Ok(*this); }
    auto update(Node &node, BehaviorContext &) const -> ComposeResult<empty> {
        node.amount = amount;
        return Ok(empty {});
    }

    auto measure(ModifierMeasureContext &context, LayoutConstraints limits) -> Result<Size, UiError> {
        const auto total = 2 * amount;
        auto subtract = [total](Scalar length) { return max(Scalar(0), length - total); };
        auto inner = context.measure_content({ limits.max_width.map(subtract), limits.max_height.map(subtract),
                                               subtract(limits.min_width), subtract(limits.min_height) });
        if (inner.is_err())
            return inner;
        auto fit = [total](Scalar content, Scalar minimum, Option<Scalar> maximum) {
            const auto outer = max(content + total, minimum);
            return min(outer, maximum.unwrap_or(outer));
        };
        return Ok(Size { fit(inner->width, limits.min_width, limits.max_width),
                         fit(inner->height, limits.min_height, limits.max_height) });
    }

    auto arrange(ModifierArrangeContext &context, Size size) -> Result<empty, UiError> {
        const auto x = min(amount, size.width / 2);
        const auto y = min(amount, size.height / 2);
        const Size content { size.width - 2 * x, size.height - 2 * y };
        return context.place_content({ { x, y, content.width, content.height }, content, {} });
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
    Scalar radius;

    auto eq(const ClipShape &other) const noexcept -> bool { return radius == other.radius; }
    auto ne(const ClipShape &other) const noexcept -> bool { return !eq(other); }
    auto create() const -> ComposeResult<Node> { return Ok(*this); }
    auto update(Node &node, BehaviorContext &context) const -> ComposeResult<empty> {
        node.radius = radius;
        context.invalidate_placement();
        return Ok(empty {});
    }

    auto measure(ModifierMeasureContext &context, LayoutConstraints limits) -> Result<Size, UiError> {
        return context.measure_content(limits);
    }

    auto arrange(ModifierArrangeContext &context, Size size) -> Result<empty, UiError> {
        const Rect bounds { 0, 0, size.width, size.height };
        auto clipped = context.clip_content({ true, bounds, radius });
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

auto Modifier::padding(Scalar amount) const & -> Modifier { return clone().padding(amount); }
auto Modifier::padding(Scalar amount) && -> Modifier {
    if (!finite(2 * amount) || amount < 0)
        fail(ComposeError(ComposeStage::Evaluation, Some(UiError::InvalidValue)));
    return rstd::move(*this).then(Padding { amount });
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
    return rstd::move(*this).then(ClipShape { radius });
}
} // namespace vui::compose
