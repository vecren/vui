module vui;
import :paint.layer;
import :memory;

using namespace rstd::prelude;

namespace vui {
namespace {
auto valid_blend(LayerBlend value) -> bool { return unsigned(value) <= unsigned(LayerBlend::PlusLighter); }
}

auto LayerFilter::create(slice<FilterStep> steps) -> Result<LayerFilter, UiError> {
    if (steps.len() > usize(~Index {} - 2))
        return Err(UiError::Limit);
    if (steps.is_empty())
        return Err(UiError::InvalidValue);
    Index first_unavailable = 2;
    for (const auto &step : steps) {
        if (unsigned(step.kind) > unsigned(FilterKind::Merge) || step.input >= first_unavailable ||
            step.input2 >= first_unavailable || !finite(step.x) || !finite(step.y) || !step.color.valid() ||
            !valid_blend(step.blend) || unsigned(step.composite) > unsigned(FilterComposite::Arithmetic) ||
            (step.region && !step.region->valid()))
            return Err(UiError::InvalidValue);
        if (step.kind == FilterKind::Blur && (step.x < 0 || step.y < 0))
            return Err(UiError::InvalidValue);
        for (const auto value : step.matrix)
            if (!finite(value))
                return Err(UiError::InvalidValue);
        for (const auto value : step.arithmetic)
            if (!finite(value))
                return Err(UiError::InvalidValue);
        ++first_unavailable;
    }
    auto allocator = memory_allocator(MemoryKind::DisplayList);
    auto values = Steps::with_capacity_in(steps.len(), allocator.clone());
    values.extend_from_slice(steps);
    return Ok(LayerFilter(rstd::sync::Arc<Steps>::make_in(rstd::move(allocator), rstd::move(values))));
}

auto LayerPaint::valid() const -> bool {
    return finite(opacity) && opacity >= 0 && opacity <= 1 && valid_blend(blend) &&
           unsigned(mask) <= unsigned(MaskMode::Luminance) && (!region || region->valid()) &&
           effect_transform.valid() && unsigned(blend_space) <= unsigned(LayerColorSpace::Srgb) &&
           unsigned(mask_space) <= unsigned(LayerColorSpace::Srgb);
}

auto LayerPaint::clone() const -> LayerPaint {
    return {
        opacity,
        blend,
        mask,
        filter ? Some(LayerFilter(*filter)) : Option<LayerFilter> {},
        region,
        effect_transform,
        blend_space,
        mask_space
    };
}
} // namespace vui
