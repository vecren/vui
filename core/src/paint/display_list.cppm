module;
#include <rstd/enum.hpp>
export module vui:paint.display_list;
import :memory;
import :paint.effect;
import :paint.gradient;
import :paint.layer;
import :paint.path;
import :paint.path_clip;
import :text.types;
import :text.images;
import :image.types;
import :image.nine_patch;
import :content.source;

using namespace rstd::prelude;

export namespace vui {
enum class DrawColorSource { Fixed,
                             Current };
inline auto valid(DrawColorSource source) -> bool {
    return source == DrawColorSource::Fixed || source == DrawColorSource::Current;
}
struct ShapeShadow {
    Color color;
    Point offset;
    Scalar sigma {};
    // Exclude the original, unshifted shape from the shadow.
    bool outer {};
};
struct LinearWaveStroke {
    Point start;
    Scalar length {}, radius {}, amplitude {}, wavelength {}, phase {};

    auto bounds() const -> Rect {
        return { start.x - radius, start.y - amplitude - radius, length + 2 * radius, 2 * (amplitude + radius) };
    }
    auto valid() const -> bool;
    friend auto operator==(const LinearWaveStroke &, const LinearWaveStroke &) -> bool = default;
};
class DrawOp {
    RSTD_ENUM(DrawOp, (Save), (SaveLayer, (LayerPaint paint;)), (SaveGraphicsLayer, (Index slot;)), (BeginMask), (Restore),
              (Transform, (vui::Transform value;)),
              (Clip, (vui::Shape value;)), (PathClip, (vui::PathClip value;)), (ClipLayerContent),
              (Shape, (vui::Shape shape; Color color; Scalar border_width; DrawColorSource color_source;
                       Option<GradientPaint> gradient{};)),
              (ShapeShadow, (vui::Shape shape; Rect bounds; Scalar sigma; Color color; bool outer{};)),
              (BackdropBlur, (vui::Shape mask; Scalar sigma; BackdropBlurOptions options {};)),
              (BackdropEffect, (vui::Shape mask; vui::BackdropEffect effect;)),
              (Effect, (EffectProgram program; EffectParams params; vui::Shape shape;
                        Option<BackdropSampling> backdrop; Vec<EffectTexture> inputs;)),
              (Text, (TextLayout layout; Point origin; Color color; TextEffects effects{}; TextColors colors{};)),
              (Image, (ImageData data; Rect destination; Rect source; ImageSampling sampling;
                       Color tint; ImageEdges edges; bool clamp_source;
                       ImageBlend blend{ImageBlend::SourceOver}; ImageRadialFill radial{};
                       DrawColorSource color_source{DrawColorSource::Fixed}; bool snap_to_pixel{};)),
              (ResidentImage, (ImageResidentRequest request; Rect destination; Rect source; ImageSampling sampling;
                               Color tint; ImageEdges edges; bool clamp_source;
                               ImageBlend blend{ImageBlend::SourceOver}; ImageRadialFill radial{};
                               DrawColorSource color_source{DrawColorSource::Fixed}; bool snap_to_pixel{};)),
              (External, (ContentSource source; Rect destination; ImageFit fit;
                          ImageSampling sampling; Color placeholder;
                          ImageBlend blend{ImageBlend::SourceOver};)),
              (Children, (Transform parent_coordinates{}; Transform local_to_node{};)),
              (Path, (vui::Path path; Color color; PathFillRule rule; DrawColorSource color_source;
                      Option<PathStroke> stroke{}; Option<GradientPaint> gradient{};)),
              (LinearWave, (LinearWaveStroke stroke; Color color;)))
};

enum class RecordingError {
    Unbalanced,
    InvalidValue,
    ChildrenScope,
    DuplicateChildren,
    Closed,
    Limit,
    InvalidProgram,
    InvalidBindings
};

class DisplayListRecorder;
class DisplayList {
    struct Data;
    rstd::sync::Arc<Data> data_;
    DisplayList(MemoryVector<DrawOp> ops, bool children, bool frame_queries, bool local_replay, Option<Rect> bounds = None());
    friend class DisplayListRecorder;

  public:
    DisplayList();
    DisplayList(const DisplayList &other);
    auto operator=(const DisplayList &other) -> DisplayList &;
    DisplayList(DisplayList &&) noexcept;
    auto operator=(DisplayList &&) noexcept -> DisplayList &;
    ~DisplayList();
    auto operations() const -> slice<DrawOp>;
    auto has_children() const -> bool;
    auto has_frame_queries() const -> bool;
    auto local_replay() const -> bool;
    auto bounds() const -> Option<Rect>;
    template <class F>
    void for_each_content_source(F &&visit) const {
        for (const auto &op : operations()) {
            if (op.is_External()) {
                visit(op.as_External().source);
            } else if (op.is_Effect()) {
                for (const auto &input : op.as_Effect().inputs)
                    if (input.source.is_Content())
                        visit(input.source.as_Content().source);
            }
        }
    }
    auto same_content(const DisplayList &other) const -> bool;
};

class Canvas {
    friend class DisplayListRecorder;
    Canvas();
    Canvas(Canvas &&) = default;
    auto operator=(Canvas &&) -> Canvas & = default;
    ~Canvas();

    MemoryVector<DrawOp> operations_ { memory_allocator(MemoryKind::DisplayList) };
    usize depth_ {};
    bool children_ {}, frame_queries_ {}, local_replay_ { true }, base_modified_ {}, closed_ {};
    Option<RecordingError> error_;
    Transform coordinates_;
    struct Saved {
        Transform coordinates;
        MaskMode mask { MaskMode::None };
        bool mask_started {};
    };
    MemoryVector<Saved> coordinates_stack_ { memory_allocator(MemoryKind::DisplayList) };
    Option<Rect> bounds_;
    void include(Rect rect, Transform coordinates);
    void include(Rect rect);

    void reject(RecordingError error);
    auto active() -> bool;
    auto save_scope(MaskMode mask = MaskMode::None) -> bool;
    void draw_shape(Shape shape, Color color, Scalar width, DrawColorSource color_source, bool border,
                    Option<GradientPaint> gradient = None());
    void draw_path(Path path, Color color, PathFillRule rule, DrawColorSource color_source, Option<PathStroke> stroke,
                   Option<GradientPaint> gradient = None());
    void draw_effect(Shape shape, const EffectProgram &program, const EffectParams &params,
                     Option<BackdropSampling> backdrop, slice<EffectTexture> inputs);

  public:
    auto local_transform() const -> Transform;
    void save();
    void save_layer(const LayerPaint &paint = {});
    void save_graphics_layer(Index slot);
    void clip_layer_content();
    void begin_layer_mask();
    void restore();
    void transform(Transform value);
    void clip(Shape value);
    void clip_path(Path path, PathFillRule rule = PathFillRule::NonZero);
    void clip_path(PathClip value);
    void fill(Shape shape, Color color, DrawColorSource color_source = DrawColorSource::Fixed);
    void fill(Shape shape, GradientPaint gradient);
    void stroke_linear_wave(LinearWaveStroke stroke, Color color);
    void fill_path(Path path, Color color, PathFillRule rule = PathFillRule::NonZero,
                   DrawColorSource color_source = DrawColorSource::Fixed);
    void fill_path(Path path, GradientPaint gradient, PathFillRule rule = PathFillRule::NonZero);
    void stroke_path(Path path, Color color, const PathStroke &stroke = {},
                     DrawColorSource color_source = DrawColorSource::Fixed);
    void stroke_path(Path path, GradientPaint gradient, const PathStroke &stroke = {});
    void border(Shape shape, Scalar width, Color color, DrawColorSource color_source = DrawColorSource::Fixed);
    void rect(Rect bounds, Color color, Scalar radius = 0, DrawColorSource color_source = DrawColorSource::Fixed);
    void shadow(Shape shape, ShapeShadow shadow);
    void backdrop_blur(Shape mask, Scalar sigma, BackdropBlurOptions options = {});
    void texture_effect(Rect dst, const EffectProgram &, const EffectParams &, slice<EffectTexture> inputs);
    void backdrop_effect(Shape mask, const EffectProgram &, const EffectParams &, BackdropSampling input,
                         slice<EffectTexture> extra = {});
    void backdrop_effect(Shape mask, const BackdropEffect &);
    void text(TextLayout layout, Point origin, Color color, TextEffects effects = {}, TextColors colors = {},
              TextDecorations decorations = {}, TextInlineImages inline_images = {});
    void image(ImageData data, Rect destination, Rect source, ImageSampling sampling = ImageSampling::Linear,
               Color tint = { 1, 1, 1, 1 }, ImageEdges edges = ImageEdges::All, bool clamp_source = false,
               ImageBlend blend = ImageBlend::SourceOver, ImageRadialFill radial = {},
               DrawColorSource color_source = DrawColorSource::Fixed, bool snap_to_pixel = false);
    // A missing texture contributes no pixels; the renderer reports the attempted binding by ticket.
    void resident_image(ImageResidentRequest request, Rect destination, Rect source,
                        ImageSampling sampling = ImageSampling::Linear, Color tint = { 1, 1, 1, 1 },
                        ImageEdges edges = ImageEdges::All, bool clamp_source = false,
                        ImageBlend blend = ImageBlend::SourceOver, ImageRadialFill radial = {},
                        DrawColorSource color_source = DrawColorSource::Fixed, bool snap_to_pixel = false);
    void nine_patch(const ImageRegion &region, const NinePatchSpec &spec, Rect destination, Color tint = { 1, 1, 1, 1 },
                    ImageSampling sampling = ImageSampling::Linear, ImageBlend blend = ImageBlend::SourceOver,
                    DrawColorSource color_source = DrawColorSource::Fixed);
    void external(ContentSource source, Rect destination, ImageFit fit = ImageFit::Contain,
                  ImageSampling sampling = ImageSampling::Linear, Color placeholder = { 0.15, 0.15, 0.15, 1 },
                  ImageBlend blend = ImageBlend::SourceOver);
};

class DisplayListRecorder : public Canvas {
  public:
    void children();
    void children(Transform parent_coordinates);
    void suppress_children();
    auto has_children() const -> bool { return children_; }
    auto finish() && -> Result<DisplayList, RecordingError>;
};
} // namespace vui
