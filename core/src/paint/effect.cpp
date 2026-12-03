module vui;
import :paint.effect;
import :paint.display_list;

using namespace rstd::prelude;
using rstd::bytes::Bytes;

namespace vui {
struct EffectProgram::Data {
    EffectLayout layout;
    Vec<rstd::uint32_t> words;
    String entry;
    const Serial id{new_session()};
};

EffectProgram::EffectProgram(EffectLayout layout, Vec<rstd::uint32_t> words, String entry)
    : data_(rstd::sync::Arc<Data>::make(Data{layout, rstd::move(words), rstd::move(entry)})) {}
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
auto EffectProgram::words() const -> slice<rstd::uint32_t> { return data_->words.as_slice(); }
auto EffectProgram::entry_point() const -> ref<str> { return data_->entry.as_str(); }
auto EffectProgram::id() const -> Serial { return data_ ? data_->id : Serial{}; }

auto detail::EffectProgramAccess::from_validated(EffectLayout layout, Vec<rstd::uint32_t> words, String entry)
    -> EffectProgram {
    return EffectProgram(layout, rstd::move(words), rstd::move(entry));
}

auto effect_params(const EffectProgram &program, Bytes uniforms) -> Result<EffectParams, EffectError> {
    if (!program.valid())
        return Err(EffectError::InvalidProgram);
    if (uniforms.len() != usize(program.layout().params_bytes))
        return Err(EffectError::InvalidBindings);
    return Ok(EffectParams(program.id(), rstd::move(uniforms)));
}

auto EffectTexture::pixels_in(Size extent) const -> Option<Rect> {
    const auto rect = source_pixels ? *source_pixels : Rect{0, 0, extent.width, extent.height};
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
            if (!image.valid() || !input.pixels_in({Scalar(image.width()), Scalar(image.height())})) {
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
} // namespace vui
