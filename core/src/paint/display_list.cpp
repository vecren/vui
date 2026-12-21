module vui;
import :paint.display_list;

using namespace rstd::prelude;

namespace vui {
auto LinearWaveStroke::valid() const -> bool {
    if (!bounds().valid() || !finite(wavelength) || !finite(phase) || length <= 0 || radius <= 0 || amplitude < 0 ||
        wavelength <= 0 || phase < 0 || phase >= 1)
        return false;
    // The shader projects onto a shallow centerline with bounded curvature.
    const auto height = amplitude / wavelength;
    return height <= .125 && (radius / wavelength) * height <= .015625 && length / wavelength <= 128;
}

struct DisplayList::Data {
    MemoryVector<DrawOp> operations;
    bool children {}, frame_queries {}, local_replay { true };
    Option<Rect> bounds;
    Data(MemoryVector<DrawOp> ops, bool has_children, bool has_frame_queries, bool replay_local, Option<Rect> extent)
        : operations(rstd::move(ops)), children(has_children), frame_queries(has_frame_queries),
          local_replay(replay_local), bounds(extent) {}
};

DisplayList::DisplayList(DisplayList &&) noexcept = default;
auto DisplayList::operator=(DisplayList &&) noexcept -> DisplayList & = default;
DisplayList::~DisplayList() = default;

DisplayList::DisplayList(MemoryVector<DrawOp> ops, bool children, bool frame_queries, bool local_replay, Option<Rect> bounds)
    : data_(rstd::sync::Arc<Data>::make_in(memory_allocator(MemoryKind::DisplayList), rstd::move(ops), children,
                                           frame_queries, local_replay, bounds)) {}

DisplayList::DisplayList() : DisplayList(MemoryVector<DrawOp>(memory_allocator(MemoryKind::DisplayList)), false, false, true) {}

DisplayList::DisplayList(const DisplayList &other) : data_(other.data_.clone()) {}

auto DisplayList::operator=(const DisplayList &other) -> DisplayList & {
    if (this != &other)
        data_ = other.data_.clone();
    return *this;
}

auto DisplayList::operations() const -> slice<DrawOp> { return data_->operations.as_slice(); }

auto DisplayList::has_children() const -> bool { return data_->children; }

auto DisplayList::has_frame_queries() const -> bool { return data_->frame_queries; }

auto DisplayList::local_replay() const -> bool { return data_->local_replay; }

auto DisplayList::bounds() const -> Option<Rect> { return data_->bounds; }

auto DisplayList::same_content(const DisplayList &other) const -> bool {
    return rstd::sync::Arc<Data>::ptr_eq(data_, other.data_);
}

Canvas::Canvas() = default;
Canvas::~Canvas() = default;

void Canvas::include(Rect rect, Transform coordinates) {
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

void Canvas::include(Rect rect) { include(rect, coordinates_); }

void Canvas::reject(RecordingError error) {
    if (error_.is_none())
        error_ = Some(error);
}

auto Canvas::active() -> bool {
    if (closed_)
        reject(RecordingError::Closed);
    return error_.is_none();
}

auto Canvas::save_scope(MaskMode mask) -> bool {
    if (!active())
        return false;
    ++depth_;
    coordinates_stack_.push({ coordinates_, mask });
    return true;
}

void Canvas::draw_shape(Shape shape, Color color, Scalar width, DrawColorSource color_source, bool border,
                        Option<GradientPaint> gradient) {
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

void Canvas::draw_path(Path path, Color color, PathFillRule rule, DrawColorSource color_source, Option<PathStroke> stroke,
                       Option<GradientPaint> gradient) {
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

auto Canvas::local_transform() const -> Transform { return coordinates_; }

void Canvas::save() {
    if (save_scope())
        operations_.push(DrawOp::Save());
}

void Canvas::save_layer(const LayerPaint &paint) {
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

void Canvas::save_graphics_layer(Index slot) {
    if (save_scope()) {
        local_replay_ = false;
        operations_.push(DrawOp::SaveGraphicsLayer(slot));
    }
}

void Canvas::clip_layer_content() {
    if (active())
        operations_.push(DrawOp::ClipLayerContent());
}

void Canvas::begin_layer_mask() {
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

void Canvas::restore() {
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

void Canvas::transform(Transform value) {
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

void Canvas::clip(Shape value) {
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

void Canvas::clip_path(Path path, PathFillRule rule) {
    if (!active())
        return;
    auto clip = PathClip::path(rstd::move(path), rule);
    if (clip.is_err()) {
        reject(RecordingError::InvalidValue);
        return;
    }
    clip_path(clip.unwrap());
}

void Canvas::clip_path(PathClip value) {
    if (!active())
        return;
    if (depth_ == usize())
        base_modified_ = true;
    operations_.push(DrawOp::PathClip(rstd::move(value)));
}

void Canvas::fill(Shape shape, Color color, DrawColorSource color_source) {
    draw_shape(shape, color, 0, color_source, false);
}

void Canvas::fill(Shape shape, GradientPaint gradient) {
    draw_shape(shape, { 1, 1, 1, 1 }, 0, DrawColorSource::Fixed, false, Some(rstd::move(gradient)));
}

void Canvas::stroke_linear_wave(LinearWaveStroke stroke, Color color) {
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

void Canvas::fill_path(Path path, Color color, PathFillRule rule,
                       DrawColorSource color_source) {
    draw_path(rstd::move(path), color, rule, color_source, None());
}

void Canvas::fill_path(Path path, GradientPaint gradient, PathFillRule rule) {
    draw_path(rstd::move(path), { 1, 1, 1, 1 }, rule, DrawColorSource::Fixed, None(), Some(rstd::move(gradient)));
}

void Canvas::stroke_path(Path path, Color color, const PathStroke &stroke,
                         DrawColorSource color_source) {
    draw_path(rstd::move(path), color, PathFillRule::NonZero, color_source, Some(stroke.clone()));
}

void Canvas::stroke_path(Path path, GradientPaint gradient, const PathStroke &stroke) {
    draw_path(rstd::move(path), { 1, 1, 1, 1 }, PathFillRule::NonZero, DrawColorSource::Fixed, Some(stroke.clone()), Some(rstd::move(gradient)));
}

void Canvas::border(Shape shape, Scalar width, Color color, DrawColorSource color_source) {
    draw_shape(shape, color, width, color_source, true);
}

void Canvas::rect(Rect bounds, Color color, Scalar radius, DrawColorSource color_source) {
    fill(Shape::rounded_rect(bounds, radius), color, color_source);
}

void Canvas::shadow(Shape shape, ShapeShadow shadow) {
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

void Canvas::backdrop_blur(Shape mask, Scalar sigma, BackdropBlurOptions options) {
    if (!active())
        return;
    if (!mask.valid() || !finite(sigma) || sigma < 0 || !finite(options.opacity) || options.opacity < 0 || options.opacity > 1 ||
        unsigned(options.color_space) > unsigned(LayerColorSpace::Srgb)) {
        reject(RecordingError::InvalidValue);
        return;
    }
    if (sigma == 0 || options.opacity == 0 || mask.empty())
        return;
    include(mask.bounds);
    local_replay_ = false;
    operations_.push(DrawOp::BackdropBlur(mask.normalized(), sigma, options));
}

void Canvas::text(TextLayout layout, Point origin, Color color, TextEffects effects, TextColors colors,
                  TextDecorations decorations, TextInlineImages inline_images) {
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

void Canvas::image(ImageData data, Rect destination, Rect source, ImageSampling sampling,
                   Color tint, ImageEdges edges, bool clamp_source,
                   ImageBlend blend, ImageRadialFill radial,
                   DrawColorSource color_source, bool snap_to_pixel) {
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

void Canvas::resident_image(ImageResidentRequest request, Rect destination, Rect source,
                            ImageSampling sampling, Color tint,
                            ImageEdges edges, bool clamp_source,
                            ImageBlend blend, ImageRadialFill radial,
                            DrawColorSource color_source, bool snap_to_pixel) {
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

void Canvas::nine_patch(const ImageRegion &region, const NinePatchSpec &spec, Rect destination, Color tint,
                        ImageSampling sampling, ImageBlend blend,
                        DrawColorSource color_source) {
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

void Canvas::external(ContentSource source, Rect destination, ImageFit fit,
                      ImageSampling sampling, Color placeholder,
                      ImageBlend blend) {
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

void DisplayListRecorder::children() {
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

void DisplayListRecorder::children(Transform parent_coordinates) {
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
    operations_.push(DrawOp::Children(parent_coordinates, coordinates_ * parent_coordinates));
}

void DisplayListRecorder::suppress_children() {
    if (active())
        children_ = true;
}

auto DisplayListRecorder::finish() && -> Result<DisplayList, RecordingError> {
    if (!active())
        return Err(*error_);
    closed_ = true;
    if (depth_ != usize())
        return Err(RecordingError::Unbalanced);
    return Ok(DisplayList(rstd::move(operations_), children_, frame_queries_, local_replay_, bounds_));
}
} // namespace vui
