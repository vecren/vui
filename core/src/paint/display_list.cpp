module vui;
import :paint.display_list;

using namespace rstd::prelude;

namespace vui {
DisplayList::DisplayList(vecdraw::Recording recording, Sources sources)
    : recording_(rstd::move(recording)) {
    if (!sources.is_empty())
        sources_ = Some(rstd::sync::Arc<Sources>::make_in(memory_allocator(MemoryKind::DisplayList), rstd::move(sources)));
}

DisplayList::DisplayList(const DisplayList &other) : recording_(other.recording_) {
    if (other.sources_)
        sources_ = Some(other.sources_->clone());
}

auto DisplayList::operator=(const DisplayList &other) -> DisplayList & {
    if (this != &other)
        *this = DisplayList(other);
    return *this;
}

auto Canvas::bind(const ContentSource &source) -> vecdraw::TextureSlot {
    if (!source.valid())
        return {};
    Index index {};
    for (const auto &entry : sources_) {
        if (source.id() == entry.id())
            return { index };
        ++index;
    }
    sources_.push(ContentSource(source));
    return { index };
}

auto Canvas::bind(slice<EffectTexture> inputs) -> ::alloc::vec::SmallVec<vecdraw::EffectTexture, max_effect_inputs> {
    ::alloc::vec::SmallVec<vecdraw::EffectTexture, max_effect_inputs> slots;
    for (const auto &input : inputs) {
        if (input.source.is_Image())
            slots.push(vecdraw::EffectTexture::image(input.source.as_Image().data, input.source_pixels, input.sampling));
        else
            slots.push(vecdraw::EffectTexture::slot(bind(input.source.as_Content().source), input.source_pixels, input.sampling));
    }
    return slots;
}

void Canvas::external(ContentSource source, Rect destination, ImageFit fit, ImageSampling sampling,
                      Color placeholder, ImageBlend blend) {
    RecordingCanvas::external(bind(source), destination, fit, sampling, placeholder, blend);
}

void Canvas::texture_effect(Rect dst, const EffectProgram &program, const EffectParams &params, slice<EffectTexture> inputs) {
    const auto slots = bind(inputs);
    vecdraw::Canvas::texture_effect(dst, program, params, slots.as_slice());
}

void Canvas::backdrop_effect(Shape mask, const EffectProgram &program, const EffectParams &params,
                             BackdropSampling input, slice<EffectTexture> extra) {
    const auto slots = bind(extra);
    vecdraw::Canvas::backdrop_effect(mask, program, params, input, slots.as_slice());
}

auto DisplayListRecorder::finish() && -> Result<DisplayList, RecordingError> {
    auto content = rstd::move(*this).finish_recording();
    if (!content)
        return Err(content.unwrap_err());
    if (usize(content->summary().texture_slots) > sources_.len())
        return Err(RecordingError::InvalidBindings);
    return Ok(DisplayList(content.unwrap(), rstd::move(sources_)));
}
}
