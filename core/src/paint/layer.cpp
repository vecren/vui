module vui;
import :paint.layer;
import :memory;

using namespace rstd::prelude;

namespace vui {
namespace {
auto valid_blend(LayerBlend value) -> bool { return unsigned(value) <= unsigned(LayerBlend::PlusLighter); }
}

FilterShaderBinding::FilterShaderBinding(FilterShader shader)
    : data_(Some(rstd::sync::Arc<FilterShader>::make_in(memory_allocator(MemoryKind::DisplayList), rstd::move(shader)))) {}

FilterShaderBinding::FilterShaderBinding(Option<FilterShader> shader) {
    if (shader)
        *this = FilterShaderBinding(shader.unwrap());
}

FilterShaderBinding::FilterShaderBinding(const FilterShaderBinding &other) {
    if (other)
        data_ = Some(other.data_->clone());
}

auto FilterShaderBinding::operator=(const FilterShaderBinding &other) -> FilterShaderBinding & {
    if (this != &other)
        *this = FilterShaderBinding(other);
    return *this;
}

auto LayerFilter::create(slice<FilterStep> steps, FilterPrecision precision) -> Result<LayerFilter, UiError> {
    if (steps.len() > usize(~Index {} - 2))
        return Err(UiError::Limit);
    if (steps.is_empty() || (precision != FilterPrecision::Default && precision != FilterPrecision::Float16))
        return Err(UiError::InvalidValue);
    bool has_shader {};
    rstd::vec::SmallVec<bool, 32> unconsumed_half;
    auto half_output = [&](Index input) {
        if (input < 2)
            return false;
        const auto &shader = steps[usize(input - 2)].shader;
        return shader && shader->scale == EffectScale::Half;
    };
    Index first_unavailable = 2;
    for (const auto &step : steps) {
        if (unsigned(step.kind) > unsigned(FilterKind::Shader) || step.input >= first_unavailable ||
            step.input2 >= first_unavailable || !finite(step.x) || !finite(step.y) || !step.color.valid() ||
            !valid_blend(step.blend) || unsigned(step.composite) > unsigned(FilterComposite::Arithmetic) ||
            (step.region && !step.region->valid()))
            return Err(UiError::InvalidValue);
        if (step.kind == FilterKind::Blur && (step.x < 0 || step.y < 0))
            return Err(UiError::InvalidValue);
        if ((step.kind == FilterKind::Shader) != bool(step.shader))
            return Err(UiError::InvalidValue);
        if (step.shader) {
            const auto &shader = *step.shader;
            if (step.input || step.input2 || step.srgb || step.region || !shader.program.valid() ||
                !shader.program.layout().valid() || !shader.params.matches(shader.program) ||
                shader.inputs.count() != shader.program.layout().sampler_count ||
                (shader.scale != EffectScale::Full && shader.scale != EffectScale::Half))
                return Err(UiError::InvalidValue);
            for (Index i {}; i < shader.inputs.count(); ++i) {
                const auto input = shader.inputs[i];
                if (input >= first_unavailable)
                    return Err(UiError::InvalidValue);
                if (half_output(input))
                    unconsumed_half[usize(input - 2)] = false;
            }
            if (shader.scale == EffectScale::Half) {
                while (unconsumed_half.len() < usize(first_unavailable - 2))
                    unconsumed_half.push(false);
                unconsumed_half.push(true);
            }
            has_shader = true;
        } else if (half_output(step.input) || half_output(step.input2))
            return Err(UiError::InvalidValue);
        for (const auto value : step.matrix)
            if (!finite(value))
                return Err(UiError::InvalidValue);
        for (const auto value : step.arithmetic)
            if (!finite(value))
                return Err(UiError::InvalidValue);
        ++first_unavailable;
    }
    for (const auto pending : unconsumed_half.as_slice())
        if (pending)
            return Err(UiError::InvalidValue);
    auto allocator = memory_allocator(MemoryKind::DisplayList);
    auto values = MemoryVector<FilterStep>::with_capacity_in(steps.len(), allocator.clone());
    for (const auto &step : steps)
        values.push(FilterStep(step));
    return Ok(LayerFilter(rstd::sync::Arc<Data>::make_in(rstd::move(allocator), Data { rstd::move(values), precision, has_shader })));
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
