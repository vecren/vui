module vui;
import :paint.effect;
import :paint.display_list;
import :memory;

using namespace rstd::prelude;
using rstd::bytes::Bytes;

namespace vui {
struct EffectProgram::Data {
    EffectLayout layout;
#if LITO_FEAT_WEBGPU
    rstd::string::SmallStr source;
#else
    rstd::sync::Arc<detail::EffectProgramAccess::Words> words;
#endif
    rstd::string::SmallStr entry;
    const Serial id { new_session() };
};

EffectProgram::EffectProgram(rstd::sync::Arc<Data> data) : data_(rstd::move(data)) {}
EffectProgram::EffectProgram(const EffectProgram &other) : data_(other.data_.clone()) {}
auto EffectProgram::operator=(const EffectProgram &other) -> EffectProgram & {
    if (this != &other)
        data_ = other.data_.clone();
    return *this;
}
EffectProgram::EffectProgram(EffectProgram &&) noexcept = default;
auto EffectProgram::operator=(EffectProgram &&) noexcept -> EffectProgram & = default;
EffectProgram::~EffectProgram() = default;

auto EffectProgram::valid() const -> bool { return bool(data_); }
auto EffectProgram::layout() const -> EffectLayout { return data_->layout; }
auto EffectProgram::entry_point() const -> ref<str> { return data_->entry.as_str(); }
auto EffectProgram::id() const -> Serial { return data_ ? data_->id : Serial {}; }

#if LITO_FEAT_WEBGPU
auto EffectProgram::wgsl() const -> ref<str> { return data_->source.as_str(); }
#else
auto EffectProgram::words() const -> slice<rstd::uint32_t> { return data_->words->as_slice(); }

auto detail::EffectProgramAccess::share_words(const EffectProgram &program) -> rstd::sync::Arc<Words> {
    return program.data_->words.clone();
}
#endif

auto detail::EffectProgramAccess::from_validated(EffectLayout layout, Source source, ref<str> entry) -> EffectProgram {
    auto allocator = memory_allocator(MemoryKind::RenderCache);
#if LITO_FEAT_WEBGPU
    auto stored = rstd::string::SmallStr::make_in(source, allocator.clone());
#else
    auto words = MemoryVector<rstd::uint32_t>::with_capacity_in(source.len(), allocator.clone());
    words.extend_from_slice(source);
    auto stored = rstd::move(words).into_arc();
#endif
    auto entry_point = rstd::string::SmallStr::make_in(entry, allocator.clone());
    return EffectProgram(rstd::sync::Arc<EffectProgram::Data>::make_in(
        rstd::move(allocator),
        EffectProgram::Data { layout, rstd::move(stored), rstd::move(entry_point) }));
}

auto effect_params(const EffectProgram &program, Bytes uniforms) -> Result<EffectParams, EffectError> {
    if (!program.valid())
        return Err(EffectError::InvalidProgram);
    if (uniforms.len() != usize(program.layout().params_bytes))
        return Err(EffectError::InvalidBindings);
    return Ok(EffectParams(program.id(), rstd::move(uniforms)));
}

struct BackdropEffect::Data {
    BackdropCapture capture;
    Vec<BackdropPass> passes;
};

BackdropEffect::BackdropEffect(BackdropCapture capture, Vec<BackdropPass> passes)
    : data_(rstd::sync::Arc<Data>::make(Data { capture, rstd::move(passes) })) {}
BackdropEffect::BackdropEffect(const BackdropEffect &other) : data_(other.data_.clone()) {}
auto BackdropEffect::operator=(const BackdropEffect &other) -> BackdropEffect & {
    if (this != &other)
        data_ = other.data_.clone();
    return *this;
}
BackdropEffect::BackdropEffect(BackdropEffect &&) noexcept = default;
auto BackdropEffect::operator=(BackdropEffect &&) noexcept -> BackdropEffect & = default;
BackdropEffect::~BackdropEffect() = default;
auto BackdropEffect::valid() const -> bool { return bool(data_); }
auto BackdropEffect::capture() const -> BackdropCapture { return data_->capture; }
auto BackdropEffect::passes() const -> slice<BackdropPass> { return data_->passes.as_slice(); }

auto BackdropEffect::make(BackdropCapture capture, slice<BackdropPass> passes) -> Result<BackdropEffect, EffectError> {
    if (passes.len() > usize(max_backdrop_passes))
        return Err(EffectError::Limit);
    if (passes.is_empty() || !BackdropSampling { capture.padding_x, capture.padding_y, capture.scale }.valid() ||
        !capture.max_extent)
        return Err(EffectError::InvalidBindings);
    auto owned = Vec<BackdropPass>::with_capacity(passes.len());
    for (usize i {}; i < passes.len(); ++i) {
        const auto &pass = passes[i];
        if (!pass.program.valid() || !pass.program.layout().valid())
            return Err(EffectError::InvalidProgram);
        const auto size = pass.resolution;
        const bool final = i + usize(1) == passes.len();
        if (!pass.params.matches(pass.program) || pass.inputs.count() != pass.program.layout().sampler_count ||
            (final ? size != Size {} : !size.valid() || size.width <= 0 || size.height <= 0))
            return Err(EffectError::InvalidBindings);
        for (Index j {}; j < pass.inputs.count(); ++j)
            if (usize(pass.inputs[j]) > i)
                return Err(EffectError::InvalidBindings);
        owned.push(BackdropPass(pass));
    }
    return Ok(BackdropEffect(capture, rstd::move(owned)));
}

auto EffectTexture::pixels_in(Size extent) const -> Option<Rect> {
    const auto rect = source_pixels ? *source_pixels : Rect { 0, 0, extent.width, extent.height };
    if (!extent.valid() || !rect.valid() || rect.x < 0 || rect.y < 0 || rect.width <= 0 || rect.height <= 0 ||
        rect.x + rect.width > extent.width || rect.y + rect.height > extent.height)
        return None();
    return Some(Rect(rect));
}

void Canvas::draw_effect(Shape shape, const EffectProgram &program, const EffectParams &params,
                         Option<BackdropSampling> backdrop, slice<EffectTexture> inputs) {
    if (!active())
        return;
    if (!shape.valid() || (backdrop && !backdrop->valid())) {
        reject(RecordingError::InvalidValue);
        return;
    }
    if (!program.valid() || !program.layout().valid()) {
        reject(RecordingError::InvalidProgram);
        return;
    }
    if (!params.matches(program) || inputs.len() + usize(backdrop ? 1 : 0) != usize(program.layout().sampler_count)) {
        reject(RecordingError::InvalidBindings);
        return;
    }
    bool has_live_source = false;
    for (const auto &input : inputs) {
        if (input.sampling != ImageSampling::Nearest && input.sampling != ImageSampling::Linear) {
            reject(RecordingError::InvalidBindings);
            return;
        }
        if (input.source.is_Image()) {
            const auto &image = input.source.as_Image().data;
            if (!image.valid() || !input.pixels_in({ Scalar(image.width()), Scalar(image.height()) })) {
                reject(RecordingError::InvalidBindings);
                return;
            }
        } else {
            const auto &rect = input.source_pixels;
            if (!input.source.as_Content().source.valid() ||
                (rect && (!rect->valid() || rect->x < 0 || rect->y < 0 || rect->width <= 0 || rect->height <= 0))) {
                reject(RecordingError::InvalidBindings);
                return;
            }
            has_live_source = true;
        }
    }
    if (shape.empty())
        return;
    include(shape.bounds);
    if (!active())
        return;
    frame_queries_ |= has_live_source;
    local_replay_ = false;
    operations_.push(DrawOp::Effect(program, params, shape.normalized(), backdrop, Vec<EffectTexture>::from(inputs)));
}

void Canvas::texture_effect(Rect dst, const EffectProgram &program, const EffectParams &params,
                            slice<EffectTexture> inputs) {
    draw_effect(Shape::rectangle(dst), program, params, None(), inputs);
}

void Canvas::backdrop_effect(Shape mask, const EffectProgram &program, const EffectParams &params,
                             BackdropSampling input, slice<EffectTexture> extra) {
    draw_effect(mask, program, params, Some(input), extra);
}

void Canvas::backdrop_effect(Shape mask, const BackdropEffect &effect) {
    if (!active())
        return;
    if (!mask.valid() || !effect.valid()) {
        reject(RecordingError::InvalidValue);
        return;
    }
    if (mask.empty())
        return;
    include(mask.bounds);
    if (!active())
        return;
    local_replay_ = false;
    operations_.push(DrawOp::BackdropEffect(mask.normalized(), effect));
}
} // namespace vui
