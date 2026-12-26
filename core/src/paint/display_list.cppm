export module vui:paint.display_list;
import :types;
import :memory;
import :content.source;

using namespace rstd::prelude;

export namespace vui {
[[pmacro::invoke(
    "rstd::Enum",
    enum EffectTextureSource {
        Image(data : ImageData),
        Content(source : ContentSource),
    })]];

struct EffectTexture {
    EffectTextureSource source;
    Option<Rect> source_pixels;
    ImageSampling sampling { ImageSampling::Linear };

    static auto image(ImageData data, Option<Rect> source_pixels = None(),
                      ImageSampling sampling = ImageSampling::Linear) -> EffectTexture {
        return { EffectTextureSource::Image(rstd::move(data)), source_pixels, sampling };
    }
    static auto content(ContentSource source, Option<Rect> source_pixels = None(),
                        ImageSampling sampling = ImageSampling::Linear) -> EffectTexture {
        return { EffectTextureSource::Content(rstd::move(source)), source_pixels, sampling };
    }
};

class DisplayList {
    friend class Canvas;
    friend class DisplayListRecorder;
    using Sources = MemoryVector<ContentSource>;
    vecdraw::Recording recording_;
    Option<rstd::sync::Arc<Sources>> sources_;
    DisplayList(vecdraw::Recording recording, Sources sources);

  public:
    DisplayList() = default;
    DisplayList(const vecdraw::DisplayList &list) : recording_(list.recording()) {}
    DisplayList(const DisplayList &);
    auto operator=(const DisplayList &) -> DisplayList &;
    DisplayList(DisplayList &&) noexcept = default;
    auto operator=(DisplayList &&) noexcept -> DisplayList & = default;

    auto recording() const [[clang::lifetimebound]] -> const vecdraw::Recording & { return recording_; }
    auto operations() const [[clang::lifetimebound]] -> slice<DrawOp> { return recording_.operations(); }
    auto has_children() const -> bool { return recording_.has_children(); }
    auto has_frame_queries() const -> bool { return recording_.has_frame_queries(); }
    auto local_replay() const -> bool { return recording_.local_replay(); }
    auto bounds() const -> Option<Rect> { return recording_.bounds(); }
    auto source(vecdraw::TextureSlot slot) const [[clang::lifetimebound]] -> const ContentSource & {
        return (**sources_)[usize(slot.index)];
    }
    template <class F>
    void for_each_content_source(F &&visit) const {
        if (sources_)
            for (const auto &source : **sources_)
                visit(source);
    }
    auto same_content(const DisplayList &other) const -> bool { return recording_.same_content(other.recording_); }
};

class Canvas : public vecdraw::RecordingCanvas {
    friend class DisplayListRecorder;
    Canvas() = default;
    using RecordingCanvas::insert;
    using RecordingCanvas::suppress;
    using RecordingCanvas::open_scope;
    using RecordingCanvas::clip_slot;
    using RecordingCanvas::finish_recording;
    DisplayList::Sources sources_ { memory_allocator(MemoryKind::DisplayList) };
    auto bind(const ContentSource &) -> vecdraw::TextureSlot;
    auto bind(slice<EffectTexture> inputs) -> ::alloc::vec::SmallVec<vecdraw::EffectTexture, max_effect_inputs>;

  public:
    void save_graphics_layer(Index slot) { open_scope({ slot }); }
    void clip_layer_content() { clip_slot({}); }
    void external(ContentSource source, Rect destination, ImageFit fit = ImageFit::Contain,
                  ImageSampling sampling = ImageSampling::Linear, Color placeholder = { .15f, .15f, .15f, 1 },
                  ImageBlend blend = ImageBlend::SourceOver);
    void texture_effect(Rect dst, const EffectProgram &, const EffectParams &, slice<EffectTexture> inputs);
    void backdrop_effect(Shape mask, const EffectProgram &, const EffectParams &, BackdropSampling input,
                         slice<EffectTexture> extra = {});
    void backdrop_effect(Shape mask, const BackdropEffect &effect) { vecdraw::Canvas::backdrop_effect(mask, effect); }
};

class DisplayListRecorder final : public Canvas {
  public:
    void children() { insert({}); }
    void children(Transform parent_coordinates) { insert({}, parent_coordinates); }
    void suppress_children() { suppress(); }
    auto has_children() const -> bool { return has_insertion(); }
    auto finish() && -> Result<DisplayList, RecordingError>;
};
}
