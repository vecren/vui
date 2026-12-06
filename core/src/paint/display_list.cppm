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
    auto valid() const -> bool {
        if (!bounds().valid() || !finite(wavelength) || !finite(phase) || length <= 0 || radius <= 0 || amplitude < 0 ||
            wavelength <= 0 || phase < 0 || phase >= 1)
            return false;
        // The shader projects onto a shallow centerline with bounded curvature.
        const auto height = amplitude / wavelength;
        return height <= .125 && (radius / wavelength) * height <= .015625 && length / wavelength <= 128;
    }
    friend auto operator==(const LinearWaveStroke &, const LinearWaveStroke &) -> bool = default;
};
class DrawOp {
    RSTD_ENUM(DrawOp, (Save), (SaveLayer, (LayerPaint paint;)), (SaveGraphicsLayer, (Index slot;)), (BeginMask), (Restore),
              (Transform, (vui::Transform value;)),
              (Clip, (vui::Shape value;)), (PathClip, (vui::PathClip value;)), (ClipLayerContent),
              (Shape, (vui::Shape shape; Color color; Scalar border_width; DrawColorSource color_source;
                       Option<GradientPaint> gradient{};)),
              (ShapeShadow, (vui::Shape shape; Rect bounds; Scalar sigma; Color color; bool outer{};)),
              (BackdropBlur, (vui::Shape mask; Scalar sigma;)),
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
              (Children, (Transform parent_coordinates{};)),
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
    struct Data {
        MemoryVector<DrawOp> operations;
        bool children {}, frame_queries {}, local_replay { true };
        Option<Rect> bounds;
        Data(MemoryVector<DrawOp> ops, bool has_children, bool has_frame_queries, bool replay_local, Option<Rect> extent)
            : operations(rstd::move(ops)), children(has_children), frame_queries(has_frame_queries),
              local_replay(replay_local), bounds(extent) {}
    };
    rstd::sync::Arc<Data> data_;
    DisplayList(MemoryVector<DrawOp> ops, bool children, bool frame_queries, bool local_replay, Option<Rect> bounds = None())
        : data_(rstd::sync::Arc<Data>::make_in(memory_allocator(MemoryKind::DisplayList), rstd::move(ops), children,
                                              frame_queries, local_replay, bounds)) {}
    friend class DisplayListRecorder;

  public:
    DisplayList() : DisplayList(MemoryVector<DrawOp>(memory_allocator(MemoryKind::DisplayList)), false, false, true) {}
    DisplayList(const DisplayList &other) : data_(other.data_.clone()) {}
    auto operator=(const DisplayList &other) -> DisplayList & {
        if (this != &other)
            data_ = other.data_.clone();
        return *this;
    }
    DisplayList(DisplayList &&) = default;
    auto operator=(DisplayList &&) -> DisplayList & = default;
    auto operations() const -> slice<DrawOp> { return data_->operations.as_slice(); }
    auto has_children() const -> bool { return data_->children; }
    auto has_frame_queries() const -> bool { return data_->frame_queries; }
    auto local_replay() const -> bool { return data_->local_replay; }
    auto bounds() const -> Option<Rect> { return data_->bounds; }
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
    auto same_content(const DisplayList &other) const -> bool {
        return rstd::sync::Arc<Data>::ptr_eq(data_, other.data_);
    }
};

class Canvas {
    friend class DisplayListRecorder;
    Canvas() = default;
    Canvas(Canvas &&) = default;
    auto operator=(Canvas &&) -> Canvas & = default;
    ~Canvas() = default;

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
    void include(Rect rect, Transform coordinates) {
        Point points[] = { coordinates.map({ rect.x, rect.y }), coordinates.map({ rect.x + rect.width, rect.y }), coordinates.map({ rect.x, rect.y + rect.height }), coordinates.map({ rect.x + rect.width, rect.y + rect.height }) };
        auto left = points[0].x, right = left, top = points[0].y, bottom = top;
        for (auto point : points) {
            if (!finite(point.x) || !finite(point.y)) {
                reject(RecordingError::InvalidValue);
                return;
            }
            left = rstd::cmp::min(left, point.x);
            right = rstd::cmp::max(right, point.x);
            top = rstd::cmp::min(top, point.y);
            bottom = rstd::cmp::max(bottom, point.y);
        }
        if (bounds_.is_some()) {
            left = rstd::cmp::min(left, bounds_->x);
            top = rstd::cmp::min(top, bounds_->y);
            right = rstd::cmp::max(right, bounds_->x + bounds_->width);
            bottom = rstd::cmp::max(bottom, bounds_->y + bounds_->height);
        }
        Rect bounds { left, top, right - left, bottom - top };
        if (!bounds.valid()) {
            reject(RecordingError::InvalidValue);
            return;
        }
        bounds_ = Some(bounds);
    }
    void include(Rect rect) { include(rect, coordinates_); }

    void reject(RecordingError error) {
        if (error_.is_none())
            error_ = Some(error);
    }
    auto active() -> bool {
        if (closed_)
            reject(RecordingError::Closed);
        return error_.is_none();
    }
    auto save_scope(MaskMode mask = MaskMode::None) -> bool {
        if (!active())
            return false;
        ++depth_;
        coordinates_stack_.push({ coordinates_, mask });
        return true;
    }
    void draw_shape(Shape shape, Color color, Scalar width, DrawColorSource color_source, bool border,
                    Option<GradientPaint> gradient = None()) {
        if (!active())
            return;
        if (!shape.valid() || !color.valid() || !valid(color_source) || !finite(width) || width < 0 ||
            (gradient && !gradient->valid())) {
            reject(RecordingError::InvalidValue);
            return;
        }
        if (shape.empty() || (border && width == 0))
            return;
        include(shape.bounds);
        operations_.push(DrawOp::Shape(shape.normalized(), color, width, color_source, rstd::move(gradient)));
    }
    void draw_path(Path path, Color color, PathFillRule rule, DrawColorSource color_source, Option<PathStroke> stroke,
                   Option<GradientPaint> gradient = None()) {
        if (!active())
            return;
        const auto bounds = stroke ? stroke->bounds(path.bounds(), coordinates_) : path.bounds();
        if (!color.valid() || !valid(color_source) ||
            (rule != PathFillRule::NonZero && rule != PathFillRule::EvenOdd) || (stroke && !stroke->valid()) ||
            !bounds.valid() || (gradient && !gradient->valid())) {
            reject(RecordingError::InvalidValue);
            return;
        }
        if (stroke ? stroke->width == 0 || path.commands().is_empty() : bounds.width == 0 || bounds.height == 0)
            return;
        include(bounds);
        operations_.push(DrawOp::Path(rstd::move(path), color, rule, color_source, rstd::move(stroke), rstd::move(gradient)));
    }
    void draw_effect(Shape shape, const EffectProgram &program, const EffectParams &params,
                     Option<BackdropSampling> backdrop, slice<EffectTexture> inputs);

  public:
    auto local_transform() const -> Transform { return coordinates_; }
    void save() {
        if (save_scope())
            operations_.push(DrawOp::Save());
    }
    void save_layer(const LayerPaint &paint = {}) {
        if (!paint.valid()) {
            reject(RecordingError::InvalidValue);
            return;
        }
        if (save_scope(paint.mask)) {
            if (paint.region)
                include(*paint.region, coordinates_ * paint.effect_transform);
            local_replay_ = false;
            operations_.push(DrawOp::SaveLayer(paint.clone()));
        }
    }
    void save_graphics_layer(Index slot) {
        if (save_scope()) {
            local_replay_ = false;
            operations_.push(DrawOp::SaveGraphicsLayer(slot));
        }
    }
    void clip_layer_content() {
        if (active())
            operations_.push(DrawOp::ClipLayerContent());
    }
    void begin_layer_mask() {
        if (!active())
            return;
        if (depth_ == usize()) {
            reject(RecordingError::Unbalanced);
            return;
        }
        auto &scope = coordinates_stack_[depth_ - usize(1)];
        if (scope.mask == MaskMode::None || scope.mask_started) {
            reject(RecordingError::Unbalanced);
            return;
        }
        scope.mask_started = true;
        coordinates_ = scope.coordinates;
        operations_.push(DrawOp::BeginMask());
    }
    void restore() {
        if (!active())
            return;
        if (depth_ == usize()) {
            reject(RecordingError::Unbalanced);
            return;
        }
        --depth_;
        auto scope = coordinates_stack_.pop().unwrap();
        if (scope.mask != MaskMode::None && !scope.mask_started) {
            reject(RecordingError::Unbalanced);
            return;
        }
        coordinates_ = scope.coordinates;
        operations_.push(DrawOp::Restore());
    }
    void transform(Transform value) {
        if (!active())
            return;
        auto coordinates = coordinates_ * value;
        if (!value.valid() || !coordinates.valid()) {
            reject(RecordingError::InvalidValue);
            return;
        }
        if (depth_ == usize())
            base_modified_ = true;
        coordinates_ = coordinates;
        operations_.push(DrawOp::Transform(value));
    }
    void clip(Shape value) {
        if (!active())
            return;
        if (!value.valid()) {
            reject(RecordingError::InvalidValue);
            return;
        }
        if (depth_ == usize())
            base_modified_ = true;
        operations_.push(DrawOp::Clip(value.normalized()));
    }
    void clip_path(Path path, PathFillRule rule = PathFillRule::NonZero) {
        if (!active())
            return;
        auto clip = PathClip::path(rstd::move(path), rule);
        if (clip.is_err()) {
            reject(RecordingError::InvalidValue);
            return;
        }
        clip_path(clip.unwrap());
    }
    void clip_path(PathClip value) {
        if (!active())
            return;
        if (depth_ == usize())
            base_modified_ = true;
        operations_.push(DrawOp::PathClip(rstd::move(value)));
    }
    void fill(Shape shape, Color color, DrawColorSource color_source = DrawColorSource::Fixed) {
        draw_shape(shape, color, 0, color_source, false);
    }
    void fill(Shape shape, GradientPaint gradient) {
        draw_shape(shape, { 1, 1, 1, 1 }, 0, DrawColorSource::Fixed, false, Some(rstd::move(gradient)));
    }
    void stroke_linear_wave(LinearWaveStroke stroke, Color color) {
        if (!active())
            return;
        if (!stroke.valid() || !color.valid()) {
            reject(RecordingError::InvalidValue);
            return;
        }
        if (color.a == 0)
            return;
        include(stroke.bounds());
        operations_.push(DrawOp::LinearWave(stroke, color));
    }
    void fill_path(Path path, Color color, PathFillRule rule = PathFillRule::NonZero,
                   DrawColorSource color_source = DrawColorSource::Fixed) {
        draw_path(rstd::move(path), color, rule, color_source, None());
    }
    void fill_path(Path path, GradientPaint gradient, PathFillRule rule = PathFillRule::NonZero) {
        draw_path(rstd::move(path), { 1, 1, 1, 1 }, rule, DrawColorSource::Fixed, None(), Some(rstd::move(gradient)));
    }
    void stroke_path(Path path, Color color, const PathStroke &stroke = {},
                     DrawColorSource color_source = DrawColorSource::Fixed) {
        draw_path(rstd::move(path), color, PathFillRule::NonZero, color_source, Some(stroke.clone()));
    }
    void stroke_path(Path path, GradientPaint gradient, const PathStroke &stroke = {}) {
        draw_path(rstd::move(path), { 1, 1, 1, 1 }, PathFillRule::NonZero, DrawColorSource::Fixed, Some(stroke.clone()), Some(rstd::move(gradient)));
    }
    void border(Shape shape, Scalar width, Color color, DrawColorSource color_source = DrawColorSource::Fixed) {
        draw_shape(shape, color, width, color_source, true);
    }
    void rect(Rect bounds, Color color, Scalar radius = 0, DrawColorSource color_source = DrawColorSource::Fixed) {
        fill(Shape::rounded_rect(bounds, radius), color, color_source);
    }
    void shadow(Shape shape, ShapeShadow shadow) {
        if (!active())
            return;
        if (!shape.valid() || !shadow.color.valid() || !finite(shadow.offset.x) || !finite(shadow.offset.y) ||
            !finite(shadow.sigma) || shadow.sigma < 0) {
            reject(RecordingError::InvalidValue);
            return;
        }
        if (shape.empty() || shadow.color.a == 0)
            return;
        shape = shape.normalized();
        auto caster = shape;
        caster.bounds.x += shadow.offset.x;
        caster.bounds.y += shadow.offset.y;
        const auto spread = 3 * shadow.sigma;
        const auto &box = caster.bounds;
        const Rect bounds { box.x - spread, box.y - spread, box.width + 2 * spread, box.height + 2 * spread };
        if (!box.valid() || !bounds.valid()) {
            reject(RecordingError::InvalidValue);
            return;
        }
        include(bounds);
        operations_.push(DrawOp::ShapeShadow(shadow.outer ? shape : caster, bounds, shadow.sigma, shadow.color, shadow.outer));
    }
    void backdrop_blur(Shape mask, Scalar sigma) {
        if (!active())
            return;
        if (!mask.valid() || !finite(sigma) || sigma < 0) {
            reject(RecordingError::InvalidValue);
            return;
        }
        if (sigma == 0 || mask.empty())
            return;
        include(mask.bounds);
        local_replay_ = false;
        operations_.push(DrawOp::BackdropBlur(mask.normalized(), sigma));
    }
    void texture_effect(Rect dst, const EffectProgram &, const EffectParams &, slice<EffectTexture> inputs);
    void backdrop_effect(Shape mask, const EffectProgram &, const EffectParams &, BackdropSampling input,
                         slice<EffectTexture> extra = {});
    void backdrop_effect(Shape mask, const BackdropEffect &);
    void text(TextLayout layout, Point origin, Color color, TextEffects effects = {}, TextColors colors = {},
              TextDecorations decorations = {}, TextInlineImages inline_images = {}) {
        if (!active())
            return;
        if (!finite(origin.x) || !finite(origin.y) || !color.valid() || !effects.valid() ||
            !colors.matches(layout.text())) {
            reject(RecordingError::InvalidValue);
            return;
        }
        auto decoration_rects = decorations.rects(layout, origin);
        if (decoration_rects.is_err()) {
            reject(RecordingError::InvalidValue);
            return;
        }
        auto geometry = rstd::move(decoration_rects).unwrap();
        auto image_placements = inline_images.placements(layout, origin);
        if (image_placements.is_err()) {
            reject(RecordingError::InvalidValue);
            return;
        }
        auto placed_images = rstd::move(image_placements).unwrap();
        for (const auto &decoration : geometry)
            if (!decoration.foreground)
                rect(decoration.bounds, decoration.color);
        auto ink = layout.ink_bounds();
        auto border = effects.outline_width > 0 ? effects.outline_width + 1 : 0;
        Rect bounds { ink.x + origin.x - border, ink.y + origin.y - border, ink.width + border * 2, ink.height + border * 2 };
        include(bounds);
        if (effects.shadow_color.a > 0)
            include(
                { bounds.x + effects.shadow_offset.x, bounds.y + effects.shadow_offset.y, bounds.width, bounds.height });
        operations_.push(DrawOp::Text(rstd::move(layout), origin, color, effects, rstd::move(colors)));
        for (const auto &placed : placed_images) {
            const auto &source = inline_images.images()[usize(placed.image)];
            image(ImageData(source.image), placed.destination, source.source, source.sampling, source.tint, ImageEdges::All, true, source.blend, {}, DrawColorSource::Fixed, source.snap_to_pixel);
        }
        for (const auto &decoration : geometry)
            if (decoration.foreground)
                rect(decoration.bounds, decoration.color);
    }
    void image(ImageData data, Rect destination, Rect source, ImageSampling sampling = ImageSampling::Linear,
               Color tint = { 1, 1, 1, 1 }, ImageEdges edges = ImageEdges::All, bool clamp_source = false,
               ImageBlend blend = ImageBlend::SourceOver, ImageRadialFill radial = {},
               DrawColorSource color_source = DrawColorSource::Fixed, bool snap_to_pixel = false) {
        if (!active())
            return;
        if (!radial.valid() || !valid(blend) || !valid(color_source) || static_cast<unsigned>(edges) > 15 ||
            !tint.valid() || !destination.valid() || !data.valid_source(source) ||
            (sampling != ImageSampling::Nearest && sampling != ImageSampling::Linear)) {
            reject(RecordingError::InvalidValue);
            return;
        }
        if (radial.amount == 0)
            return;
        include(destination);
        frame_queries_ = true;
        operations_.push(DrawOp::Image(rstd::move(data), destination, source, sampling, tint, edges, clamp_source, blend, radial, color_source, snap_to_pixel));
    }
    // A missing texture contributes no pixels; the renderer reports the attempted binding by ticket.
    void resident_image(ImageResidentRequest request, Rect destination, Rect source,
                        ImageSampling sampling = ImageSampling::Linear, Color tint = { 1, 1, 1, 1 },
                        ImageEdges edges = ImageEdges::All, bool clamp_source = false,
                        ImageBlend blend = ImageBlend::SourceOver, ImageRadialFill radial = {},
                        DrawColorSource color_source = DrawColorSource::Fixed, bool snap_to_pixel = false) {
        if (!active())
            return;
        if (!request.valid() || !radial.valid() || !valid(blend) || !valid(color_source) ||
            static_cast<unsigned>(edges) > 15 || !tint.valid() || !destination.valid() ||
            !request.image.valid_source(source) ||
            (sampling != ImageSampling::Nearest && sampling != ImageSampling::Linear)) {
            reject(RecordingError::InvalidValue);
            return;
        }
        if (radial.amount == 0)
            return;
        include(destination);
        frame_queries_ = true;
        operations_.push(DrawOp::ResidentImage(request, destination, source, sampling, tint, edges, clamp_source, blend, radial, color_source, snap_to_pixel));
    }
    void nine_patch(const ImageRegion &region, const NinePatchSpec &spec, Rect destination, Color tint = { 1, 1, 1, 1 },
                    ImageSampling sampling = ImageSampling::Linear, ImageBlend blend = ImageBlend::SourceOver,
                    DrawColorSource color_source = DrawColorSource::Fixed) {
        if (!active())
            return;
        if (!valid(blend) || !valid(color_source)) {
            reject(RecordingError::InvalidValue);
            return;
        }
        auto pieces = compute_nine_patch(region, spec, destination);
        if (pieces.is_err()) {
            reject(RecordingError::InvalidValue);
            return;
        }
        for (const auto &piece : pieces.unwrap())
            image(ImageData(region.image), piece.destination, piece.source, sampling, tint, piece.edges, true, blend, {}, color_source);
    }
    void external(ContentSource source, Rect destination, ImageFit fit = ImageFit::Contain,
                  ImageSampling sampling = ImageSampling::Linear, Color placeholder = { 0.15, 0.15, 0.15, 1 },
                  ImageBlend blend = ImageBlend::SourceOver) {
        if (!active())
            return;
        if (!source.valid() || !destination.valid() || !placeholder.valid() || !valid(blend) ||
            (fit != ImageFit::Fill && fit != ImageFit::Contain && fit != ImageFit::Cover) ||
            (sampling != ImageSampling::Nearest && sampling != ImageSampling::Linear)) {
            reject(RecordingError::InvalidValue);
            return;
        }
        include(destination);
        frame_queries_ = true;
        local_replay_ = false;
        operations_.push(DrawOp::External(rstd::move(source), destination, fit, sampling, placeholder, blend));
    }
};

class DisplayListRecorder : public Canvas {
  public:
    void children() {
        if (!active())
            return;
        if (children_) {
            reject(RecordingError::DuplicateChildren);
            return;
        }
        if (depth_ != usize() || base_modified_) {
            reject(RecordingError::ChildrenScope);
            return;
        }
        children_ = true;
        operations_.push(DrawOp::Children());
    }
    void children(Transform parent_coordinates) {
        if (!active())
            return;
        if (children_) {
            reject(RecordingError::DuplicateChildren);
            return;
        }
        if (!parent_coordinates.valid()) {
            reject(RecordingError::InvalidValue);
            return;
        }
        children_ = true;
        operations_.push(DrawOp::Children(parent_coordinates));
    }
    void suppress_children() {
        if (active())
            children_ = true;
    }
    auto has_children() const -> bool { return children_; }
    auto finish() && -> Result<DisplayList, RecordingError> {
        if (!active())
            return Err(*error_);
        closed_ = true;
        if (depth_ != usize())
            return Err(RecordingError::Unbalanced);
        return Ok(DisplayList(rstd::move(operations_), children_, frame_queries_, local_replay_, bounds_));
    }
};
} // namespace vui
