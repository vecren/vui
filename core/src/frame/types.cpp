module;
#include <rstd/macro.hpp>

module vui;
import :frame.types;
import :memory;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui {

auto SurfaceShadow::valid() const -> bool {
    return finite(offset_y) && finite(sigma) && sigma > 0 && finite(spread) && spread >= 0 &&
           finite(opacity) && opacity >= 0 && opacity <= 1;
}

auto SurfaceShadow::insets() const -> Insets {
    const auto reach = spread + 3 * sigma;
    const auto edge = [](Scalar distance) {
        return rstd::f64(rstd::cmp::max(Scalar(1), distance)).ceil().to_primitive();
    };
    return { edge(reach), edge(reach - offset_y), edge(reach), edge(reach + offset_y) };
}

auto SurfacePresentation::valid(PixelSize content) const -> bool {
    return insets.valid() && (!shadow || shadow->valid()) && content.width && content.height &&
           content_x <= extent.width &&
           content_y <= extent.height && content.width <= extent.width - content_x &&
           content.height <= extent.height - content_y;
}

auto SurfaceInfo::raster_size() const -> Size {
    if (pixel_size)
        return { Scalar(pixel_size->width), Scalar(pixel_size->height) };
    return { rstd::f64(logical_size.width * scale).ceil().to_primitive(), rstd::f64(logical_size.height * scale).ceil().to_primitive() };
}

auto SurfaceInfo::valid() const -> bool {
    return logical_size.valid() && corners.valid() && finite(scale) && scale > 0 && generation != 0 &&
           finite(logical_size.width * scale) && finite(logical_size.height * scale) &&
           (!presentation || (pixel_size && presentation->valid(*pixel_size)));
}

auto FrameDrawPlacement::map_transform(Transform local) const -> Transform {
    if (translation.x != 0)
        local.tx += translation.x;
    if (translation.y != 0)
        local.ty += translation.y;
    return local;
}

FramePlan::Data::Data(FrameIdentity id, SurfaceInfo target, rstd::sync::Arc<Recording> body, Edits changes,
                      FramePlanningStats stats)
    : identity(id), surface(target), recording(rstd::move(body)), edits(rstd::move(changes)), planning(stats) {}

FramePlan::FramePlan(FrameIdentity id, SurfaceInfo target, rstd::sync::Arc<Recording> body, Edits changes,
                     FramePlanningStats stats)
    : data_(rstd::sync::Arc<Data>::make_in(memory_allocator(MemoryKind::FramePlan),
                                           id, target, rstd::move(body), rstd::move(changes), stats)) {}

FramePlan::FramePlan(const FramePlan &other) : data_(other.data_.clone()) {}

auto FramePlan::operator=(const FramePlan &other) -> FramePlan & {
    if (this != &other)
        data_ = other.data_.clone();
    return *this;
}

auto FramePlan::retained_layer(Index pass) const -> Option<RetainedLayerSource> {
    const auto &passes = data_->recording->passes;
    return usize(pass) < passes.len() ? passes[usize(pass)].retained_layer : None<RetainedLayerSource>();
}

auto FramePlanner::push_pass() -> Index {
    const auto id = static_cast<Index>(output_.passes.len().to_primitive());
    output_.passes.push(FramePlan::Pass {});
    return id;
}

auto FramePlanner::select(const ContentSource &source) -> const ContentSelection & {
    for (const auto &selected : output_.sources)
        if (selected.source_id == source.id())
            return selected;
    output_.sources.push(ContentSelection { source.id(), source.revision(), source.latest() });
    return output_.sources[output_.sources.len() - usize(1)];
}

auto FramePlanner::clip(Shape value, Transform transform, Index parent) -> Index {
    const auto id = Index(clip_count().to_primitive());
    output_.clips.push({ value, transform, parent });
    return id;
}

auto FramePlanner::clip(const PathClip &value, Transform transform, Index parent) -> Index {
    const auto id = Index(clip_count().to_primitive());
    output_.clips.push({ Shape::rectangle(value.bounds()), transform, parent, None(), Some(PathClip(value)) });
    return id;
}

auto FramePlanner::clip(Clip value, Transform transform, Index parent, FrameClipCoverage &scope) -> Index {
    if (!value.enabled)
        return parent;
    ClipInstance instance { value.shape.normalized(), transform, parent };
    if (culling_.restrict_bounds) {
        if (!scope.empty)
            scope = culling_.restrict_bounds(scope.bounds, instance, culling_.scale_x, culling_.scale_y);
        instance.coverage = Some(FrameClipCoverage(scope));
    }
    const auto id = Index(clip_count().to_primitive());
    output_.clips.push(rstd::move(instance));
    return id;
}

FramePlanner::FramePlanner(Option<Index> depth_limit, bool retain_local_subtrees,
                           FrameContentCapture capture)
    : depth_limit_(depth_limit), retain_local_subtrees_(retain_local_subtrees), capture_(capture) {}

FramePlanner::FramePlanner(Index depth_limit, bool retain_local_subtrees,
                           FrameContentCapture capture)
    : FramePlanner(Some(Index(depth_limit)), retain_local_subtrees, capture) {}

void FramePlanner::clear_retained() {
    retained_.clear();
    cached_clips_ = None();
    incremental_ = None();
    patch_sites_.clear();
}

auto image_raster_destination(Rect destination, Transform transform, Scalar scale_x, Scalar scale_y) -> Rect {
    if (transform.b != 0 || transform.c != 0 || transform.a <= 0 || transform.d <= 0 ||
        !transform.valid() || !finite(scale_x) || !finite(scale_y) || scale_x <= 0 || scale_y <= 0)
        return destination;

    // On an exact half-pixel, keep the edge on the side of the pixel the image already covers.
    const auto snap = [](Scalar value, Scalar scale) {
        return rstd::f64(value * scale - 0.5).ceil().to_primitive() / scale;
    };
    const auto first = transform.map({ destination.x, destination.y });
    const auto last = transform.map({ destination.x + destination.width, destination.y + destination.height });
    const auto left = snap(first.x, scale_x), right = snap(last.x, scale_x);
    const auto top = snap(first.y, scale_y), bottom = snap(last.y, scale_y);
    const Rect aligned { (left - transform.tx) / transform.a, (top - transform.ty) / transform.d, (right - left) / transform.a, (bottom - top) / transform.d };
    return aligned.valid() && aligned.width > 0 && aligned.height > 0 ? aligned : destination;
}

namespace {
auto placed_draw(const FrameDraw &draw, const FrameDrawPlacement &at) -> FrameDraw {
    auto gradient = [](const Option<GradientPaint> &paint) -> Option<GradientPaint> {
        if (!paint)
            return None();
        return Some(GradientPaint { Gradient(paint->gradient), paint->transform, paint->modulation });
    };
    if (draw.is_Shape()) {
        const auto &v = draw.as_Shape();
        return FrameDraw::Shape(v.shape, v.color, v.border_width, at.map_transform(v.transform), at.map_clip(v.clip), v.node, gradient(v.gradient));
    }
    if (draw.is_ShapeShadow()) {
        const auto &v = draw.as_ShapeShadow();
        return FrameDraw::ShapeShadow(v.shape, v.bounds, v.sigma, v.color, at.map_transform(v.transform), at.map_clip(v.clip), v.node, v.outer);
    }
    if (draw.is_Path()) {
        const auto &v = draw.as_Path();
        return FrameDraw::Path(Path(v.path), v.color, v.rule, at.map_transform(v.transform), at.map_clip(v.clip), v.node, v.stroke ? Some(v.stroke->clone()) : None<PathStroke>(), gradient(v.gradient));
    }
    if (draw.is_LinearWave()) {
        const auto &v = draw.as_LinearWave();
        return FrameDraw::LinearWave(v.stroke, v.color, at.map_transform(v.transform), at.map_clip(v.clip), v.node);
    }
    if (draw.is_Text()) {
        const auto &v = draw.as_Text();
        return FrameDraw::Text(TextLayout(v.layout), v.origin, v.color, at.map_transform(v.transform), at.map_clip(v.clip), v.node, v.effects, TextColors(v.colors), v.tint, v.local_raster || at.local_text_raster);
    }
    if (draw.is_Image()) {
        const auto &v = draw.as_Image();
        return FrameDraw::Image(ImageData(v.data), v.destination, v.source, v.sampling, v.tint, v.edges, v.clamp_source, at.map_transform(v.transform), at.map_clip(v.clip), v.node, v.blend, v.radial, at.map_transform(v.node_to_surface), v.snap_to_pixel);
    }
    if (draw.is_ResidentImage()) {
        const auto &v = draw.as_ResidentImage();
        return FrameDraw::ResidentImage(v.image, v.ticket, v.destination, v.source, v.sampling, v.tint, v.edges, v.clamp_source, at.map_transform(v.transform), at.map_clip(v.clip), v.node, v.blend, v.radial, at.map_transform(v.node_to_surface), v.snap_to_pixel);
    }
    if (draw.is_BackdropBlur()) {
        const auto &v = draw.as_BackdropBlur();
        return FrameDraw::BackdropBlur(v.mask, v.sigma, v.transform, v.clip, v.node);
    }
    if (draw.is_BackdropEffect()) {
        const auto &v = draw.as_BackdropEffect();
        return FrameDraw::BackdropEffect(v.mask, v.effect, at.map_transform(v.transform), at.map_clip(v.clip), v.node);
    }
    if (draw.is_Effect()) {
        const auto &v = draw.as_Effect();
        return FrameDraw::Effect(v.program, v.params, v.shape, at.map_transform(v.transform), at.map_clip(v.clip), v.node, v.backdrop, v.inputs.clone());
    }
    if (draw.is_External()) {
        const auto &v = draw.as_External();
        return FrameDraw::External(TextureFrame(v.frame), v.source_id, v.destination, v.source, v.sampling, v.transform, v.clip, v.node, v.tint, v.blend);
    }
    const auto &v = draw.as_Composite();
    return FrameDraw::Composite(v.source_pass, v.opacity, v.clip, v.node, v.blend, v.mask, v.mask_pass, v.filter ? Some(LayerFilter(*v.filter)) : None<LayerFilter>(), v.region, v.effect_transform, v.blend_space, v.mask_space, v.source_to_parent);
}
} // namespace

auto FramePlan::draw_is_concurrent(const FrameDraw &draw) -> bool {
    if (draw.is_Text())
        for (const auto &font : draw.as_Text().layout.fonts())
            if (!font.concurrent_rasterization())
                return false;
    if (draw.is_External())
        return draw.as_External().frame.concurrent_read();
    if (draw.is_Image())
        return draw.as_Image().data.concurrent_read();
    if (draw.is_Effect()) {
        for (const auto &input : draw.as_Effect().inputs) {
            const auto &source = input.source;
            if (!(source.is_Image() ? source.as_Image().data.concurrent_read()
                                    : source.as_Frame().frame.concurrent_read()))
                return false;
        }
    }
    return true;
}

auto FramePlanner::can_modulate_opacity(slice<DrawOp> operations) -> bool {
    bool seen_draw = false;
    for (const auto &op : operations) {
        if (op.is_Save() || op.is_Restore() || op.is_Transform() || op.is_Clip() || op.is_ClipLayerContent() ||
            op.is_Children())
            continue;
        const bool source_over = op.is_Shape() || (op.is_Image() && op.as_Image().blend == ImageBlend::SourceOver) ||
                                 (op.is_ResidentImage() && op.as_ResidentImage().blend == ImageBlend::SourceOver);
        if (!source_over || seen_draw)
            return false;
        seen_draw = true;
    }
    return seen_draw;
}

auto FramePlanner::valid_overlay(slice<FrameDraw> draws) -> bool {
    for (const auto &draw : draws) {
        if (draw.is_Shape()) {
            const auto &shape = draw.as_Shape();
            if (shape.node.valid() || shape.clip != no_clip || !shape.shape.valid() || !shape.color.valid() ||
                !shape.transform.valid() || !finite(shape.border_width) || shape.border_width < 0 ||
                (shape.gradient && !shape.gradient->valid()))
                return false;
        } else if (draw.is_ShapeShadow()) {
            const auto &shadow = draw.as_ShapeShadow();
            if (shadow.node.valid() || shadow.clip != no_clip || !shadow.shape.valid() ||
                !shadow.bounds.valid() || !shadow.color.valid() || !shadow.transform.valid() ||
                !finite(shadow.sigma) || shadow.sigma < 0)
                return false;
        } else if (draw.is_Path()) {
            const auto &path = draw.as_Path();
            if (path.node.valid() || path.clip != no_clip || !path.color.valid() || !path.transform.valid() ||
                (path.rule != PathFillRule::NonZero && path.rule != PathFillRule::EvenOdd) ||
                (path.stroke && !path.stroke->valid()) || (path.gradient && !path.gradient->valid()))
                return false;
        } else if (draw.is_Text()) {
            const auto &text = draw.as_Text();
            if (text.node.valid() || text.clip != no_clip || !text.color.valid() || !text.tint.valid() ||
                !text.transform.valid() || !finite(text.origin.x) || !finite(text.origin.y) || !text.effects.valid() ||
                !text.colors.matches(text.layout.text()))
                return false;
        } else {
            return false;
        }
    }
    return true;
}

auto FramePlan::draws(Index pass) const -> slice<FrameDraw> {
    const auto index = usize(pass);
    const auto &recording = *data_->recording;
    const auto needs_expansion = [&](Index target) {
        return !recording.passes[usize(target)].instances.is_empty() || data_->edits.get(target);
    };
    if (!needs_expansion(pass))
        return recording.passes[index].draws.as_slice();
    const auto &passes = *data_->absolute_draws.get_or_init([&] {
        auto result = detail::frame_vector<Draws>();
        result.resize_with(pass_count(), [] {
            return detail::frame_vector<FrameDraw>();
        });
        for (usize i {}; i < result.len(); ++i) {
            if (!needs_expansion(Index(i.to_primitive())))
                continue;
            for_each_draw(Index(i.to_primitive()),
                          [&](const FrameDraw &draw, const FrameDrawPlacement &at) -> Result<empty, FrameError> {
                              result[i].push(placed_draw(draw, at));
                              return Ok(empty {});
                          })
                .unwrap();
        }
        return result;
    });
    return passes[index].as_slice();
}

auto FramePlan::contents() const -> Option<slice<DisplayList>> {
    const auto &recording = *data_->recording;
    if (!recording.content_snapshot)
        return None();
    const auto &snapshot = **recording.content_snapshot;
    if (snapshot.instances.is_empty())
        return Some(snapshot.direct.as_slice());
    const auto &contents = *snapshot.flattened.get_or_init([&] {
        auto result = detail::frame_vector<DisplayList>();
        usize i {};
        for (const auto &instance : snapshot.instances) {
            for (; i < instance.before; ++i)
                result.push(DisplayList(snapshot.direct[i]));
            const auto &replay = *recording.passes[usize(instance.pass)].instances[instance.instance].replay;
            for (const auto &content : replay.contents)
                result.push(DisplayList(content));
        }
        for (; i < snapshot.direct.len(); ++i)
            result.push(DisplayList(snapshot.direct[i]));
        return result;
    });
    return Some(contents.as_slice());
}

auto FrameImage::content_position(Point surface, ContentBounds bounds) const -> Option<Point> {
    auto inverse = local_to_surface.inverse();
    return inverse ? placement.content_position(inverse->map(surface), bounds) : None<Point>();
}

auto FramePlanner::resolve_effect_inputs(slice<EffectTexture> inputs) -> Option<Vec<ResolvedEffectTexture>> {
    auto resolved = Vec<ResolvedEffectTexture>::with_capacity(inputs.len());
    for (const auto &input : inputs) {
        if (input.source.is_Image()) {
            const auto &image = input.source.as_Image().data;
            auto pixels = input.pixels_in({ Scalar(image.width()), Scalar(image.height()) });
            if (pixels)
                resolved.push({ ResolvedEffectTextureSource::Image(image), *pixels, input.sampling });
        } else {
            const auto &selected = select(input.source.as_Content().source);
            if (!selected.frame)
                continue;
            const auto info = selected.frame->info();
            auto pixels = input.pixels_in({ Scalar(info.width), Scalar(info.height) });
            if (pixels)
                resolved.push({ ResolvedEffectTextureSource::Frame(*selected.frame), *pixels, input.sampling, selected.source_id });
        }
    }
    if (resolved.len() != inputs.len())
        return None();
    return Some(rstd::move(resolved));
}

auto FramePlan::image(RenderId node, Serial image_id) const -> Result<Option<FrameImage>, FrameError> {
    Option<FrameImage> result;
    for (usize pass {}; pass < pass_count(); ++pass)
        rstd_try(for_each_draw(Index(pass.to_primitive()),
                               [&](const FrameDraw &draw, const FrameDrawPlacement &at) -> Result<empty, FrameError> {
                                   if (!draw.is_Image())
                                       return Ok(empty {});
                                   const auto &image = draw.as_Image();
                                   if (image.node != node || image.data.id() != image_id)
                                       return Ok(empty {});
                                   if (result)
                                       return Err(FrameError::InvalidContent);
                                   result = Some(FrameImage { identity(),
                                                              ImageData(image.data),
                                                              { image.destination, image.source, image.edges },
                                                              at.map_transform(image.transform),
                                                              at.map_transform(image.node_to_surface) });
                                   return Ok(empty {});
                               }));
    return Ok(rstd::move(result));
}

namespace {
constexpr Serial cache_age = 24;

auto replay_translation(Transform transform) -> bool {
    return transform.a == 1 && transform.d == 1 && transform.b == 0 && transform.c == 0 &&
           rstd::f64(transform.tx).abs().to_primitive() < 0x1p20 && rstd::f64(transform.ty).abs().to_primitive() < 0x1p20;
}

auto same_planned_clip(const ClipInstance &a, const ClipInstance &b) -> bool {
    if (a.shape != b.shape || a.transform != b.transform || a.parent != b.parent ||
        a.path.is_some() != b.path.is_some() || (a.path && !a.path->same_content(*b.path)) ||
        a.coverage.is_some() != b.coverage.is_some())
        return false;
    if (!a.coverage)
        return true;
    const auto &x = a.coverage->bounds, &y = b.coverage->bounds;
    return a.coverage->empty == b.coverage->empty && x.left == y.left && x.top == y.top && x.right == y.right &&
           x.bottom == y.bottom;
}
} // namespace

auto FramePlanner::place_children(Placement parent, const RenderProperties &properties) const -> Placement {
    const auto &local = properties.child_transform;
    const auto &basis = parent.transform;
    const auto transform = basis * local;
    if (!properties.scroll_children || parent.animated || basis.b != 0 || basis.c != 0 ||
        basis.a <= 0 || basis.d <= 0 || local.a != 1 || local.d != 1 || local.b != 0 || local.c != 0 ||
        pixel_scale_.x <= 0 || pixel_scale_.y <= 0 || !finite(pixel_scale_.x) || !finite(pixel_scale_.y))
        return { transform, parent.scroll, parent.animated };

    const Point accumulated { parent.scroll.x + basis.a * local.tx, parent.scroll.y + basis.d * local.ty };
    const auto snap = [](Scalar offset, Scalar scale) {
        const auto pixel = offset * scale;
        if (!finite(pixel) || rstd::f64(pixel).abs().to_primitive() > 0x1p40)
            return offset;
        // Stabilize the half-pixel tie against noise from composing scroll transforms.
        const auto quantized = rstd::f64(pixel * 128).round() / rstd::f64(128);
        return quantized.round().to_primitive() / scale;
    };
    auto placed = basis;
    placed.tx += snap(accumulated.x, pixel_scale_.x) - snap(parent.scroll.x, pixel_scale_.x);
    placed.ty += snap(accumulated.y, pixel_scale_.y) - snap(parent.scroll.y, pixel_scale_.y);
    return { placed, accumulated, parent.animated };
}

auto FramePlanner::try_incremental(const RenderScene &scene, FrameIdentity identity, const SurfaceInfo &surface,
                                   FrameClipPolicy policy, FrameClipCulling culling) -> Option<FramePlan> {
    if (!incremental_ || incremental_->scene != scene.replay_identity() || incremental_->session != identity.scene_session ||
        incremental_->surface != surface || incremental_->policy != policy || incremental_->culling != culling)
        return None();
    auto &cached = *incremental_;
    auto changes = scene.content_changes_since(cached.revision);
    if (!changes)
        return None();

    FramePlanningStats stats;
    stats.incremental = true;
    CpuTimer total(measure_ ? &stats.total : nullptr);
    CpuTimer walk(measure_ ? &stats.walk : nullptr);
    auto edits = cached.edits;
    const auto clips = cached.recording->all_clips();
    for (auto id : *changes) {
        auto found = patch_sites_.get(id.slot);
        if (!found || (**found).node != id)
            return None();
        const auto &site = **found;
        if (cached.recording->passes[usize(site.pass)].retained_layer)
            return None();
        auto read = scene.read_node(id);
        if (!read || !read.replay().local)
            return None();

        FramePlanner leaf(depth_limit_);
        leaf.clip_offset_ = site.clip_begin;
        leaf.culling_ = culling;
        leaf.output_.passes.push(FramePlan::Pass {});
        if (leaf.append(scene, read, site.parent, site.inherited_clip, site.coverage, 0, site.depth))
            return None();
        if (leaf.clip_count() != site.clip_end)
            return None();
        for (usize i {}; i < leaf.output_.clips.len(); ++i)
            if (!same_planned_clip(leaf.output_.clips[i], clips[site.clip_begin + i]))
                return None();

        auto &draws = leaf.output_.passes[usize()].draws;
        for (const auto &draw : draws)
            if (!FramePlan::draw_is_concurrent(draw))
                return None();

        FramePlan::PassEdits pass;
        if (const auto *previous = edits.get(site.pass))
            pass = *previous;
        pass.set(Index(site.begin.to_primitive()), { site.begin, site.end, site.preceding_instances, rstd::move(draws) });
        edits.set(site.pass, rstd::move(pass));
        stats.appended_nodes += leaf.output_.planning.appended_nodes;
        stats.replayed_ops += leaf.output_.planning.replayed_ops;
        ++stats.patched_blocks;
    }
    walk.pause();
    cached.revision = identity.scene_revision;
    cached.edits = edits;
    total.pause();
    return Some(FramePlan(identity, surface, cached.recording.clone(), rstd::move(edits), stats));
}

void FramePlanner::begin_replay(const RenderScene &scene) {
    if (retained_scene_ != scene.replay_identity() || retained_session_ != scene.session() || epoch_ == ~Serial {}) {
        clear_retained();
        retained_scene_ = scene.replay_identity();
        retained_session_ = scene.session();
        epoch_ = 0;
    }
    if (++epoch_ % 8 != 0)
        return;
    retained_.retain([&](const Index &slot, const Retained &entry) {
        const auto current = scene.replay_subtree(RenderId { scene.session(), slot, entry.generation });
        return epoch_ - entry.used <= cache_age && current && current->revision == entry.revision;
    });
}

auto FramePlanner::try_retain(const RenderScene &scene, RenderScene::NodeView read, Placement inherited,
                              Index inherited_clip, FrameClipCoverage scope, Index destination, Index depth) -> bool {
    const auto &parent = inherited.transform;
    if (!replay_translation(parent))
        return false;
    const auto metadata = read.replay();
    if (!metadata.local || (depth_limit_ && metadata.depth > *depth_limit_ - depth))
        return false;
    const auto &root = read.node();
    if (!root.properties.visible || root.properties.opacity == 0)
        return true;
    if (culling_.restrict_bounds && !read.has_frame_queries()) {
        const auto &p = root.properties;
        const auto world = parent * p.transform;
        if (!world.valid())
            return false;
        const auto restrict = [&](const Clip &clip, Transform transform) {
            if (!scope.empty && clip.enabled)
                scope = culling_.restrict_bounds(scope.bounds, ClipInstance { clip.shape.normalized(), world * transform }, culling_.scale_x, culling_.scale_y);
        };
        restrict(p.clip, p.clip_transform);
        restrict(p.layout_clip, p.layout_clip_transform);
        if (scope.empty)
            return true;
    }
    const auto id = root.id;
    auto entry = retained_.get_mut(id.slot);
    const bool hit = entry && (**entry).generation == id.generation && (**entry).revision == metadata.revision;
    if (!hit) {
        FramePlanner local(depth_limit_ ? Some(Index(*depth_limit_ - depth)) : None<Index>());
        local.output_.passes.push(FramePlan::Pass {});
        if (output_.content_snapshot)
            local.output_.content_snapshot = Some(FramePlan::ContentBox::make_in(memory_allocator(MemoryKind::FramePlan)));
        auto error = local.append(scene, read, {}, no_clip, {}, 0, 0);
        output_.planning.replayed_ops += local.output_.planning.replayed_ops;
        output_.planning.appended_nodes += local.output_.planning.appended_nodes;
        Option<rstd::sync::Arc<FramePlan::LocalReplay>> value;
        if (!error && local.output_.passes.len() == usize(1) && local.output_.sources.is_empty()) {
            auto &pass = local.output_.passes[usize()];
            bool concurrent = true;
            for (const auto &draw : pass.draws)
                concurrent &= FramePlan::draw_is_concurrent(draw);
            auto contents = detail::frame_vector<DisplayList>();
            if (local.output_.content_snapshot)
                contents = rstd::move((*local.output_.content_snapshot)->direct);
            value = Some(rstd::sync::Arc<FramePlan::LocalReplay>::make_in(memory_allocator(MemoryKind::FramePlan),
                                                                          FramePlan::LocalReplay { new_session(), rstd::move(pass.draws), rstd::move(local.output_.clips), rstd::move(contents), concurrent }));
        }
        if (value)
            ++output_.planning.retained_builds;
        retained_.insert(id.slot, Retained { id.generation, metadata.revision, epoch_, rstd::move(value) });
        entry = retained_.get_mut(id.slot);
    }
    auto &stored = **entry;
    stored.used = epoch_;
    if (!stored.replay)
        return false;
    const auto &replay = **stored.replay;
    if (replay.clips.len() >= usize(no_clip) - clip_count())
        return false;
    if (hit)
        ++output_.planning.retained_hits;
    output_.planning.retained_draws += replay.draws.len().to_primitive();
    const FrameDrawPlacement placement { { parent.tx, parent.ty }, inherited_clip, Index(clip_count().to_primitive()), inherited.animated };
    auto &pass = output_.passes[usize(destination)];
    if (output_.content_snapshot) {
        auto &snapshot = **output_.content_snapshot;
        snapshot.instances.push({ snapshot.direct.len(), destination, pass.instances.len() });
    }
    pass.instances.push({ pass.draws.len(), stored.replay->clone(), placement });
    if (!replay.clips.is_empty()) {
        // The pass instance keeps the borrowed local clips alive through clip assembly.
        clip_runs_.push({ { replay.id, placement.translation, inherited_clip, placement.clip_base },
                          replay.clips.as_slice() });
        retained_clip_count_ += replay.clips.len();
    }
    return true;
}

auto FramePlanner::clips_match(const CachedClips &cached) const -> bool {
    if (cached.surface != output_.surface || cached.runs.len() != clip_runs_.len() ||
        cached.clips->len() != clip_count())
        return false;
    usize absolute {}, direct {};
    const auto matches_direct = [&](usize end) {
        for (; absolute < end; ++absolute, ++direct)
            if (!same_planned_clip(output_.clips[direct], (*cached.clips)[absolute]))
                return false;
        return true;
    };
    for (usize i {}; i < clip_runs_.len(); ++i) {
        const auto &run = clip_runs_[i];
        const auto base = usize(run.key.base);
        if (run.key != cached.runs[i] || !matches_direct(base))
            return false;
        absolute = base + run.clips.len();
    }
    return matches_direct(clip_count());
}

void FramePlanner::finish_clips() {
    if (clip_runs_.is_empty()) {
        cached_clips_ = None();
        return;
    }
    if (cached_clips_ && clips_match(*cached_clips_)) {
        output_.shared_clips = Some(cached_clips_->clips.clone());
        output_.planning.retained_clip_reuses = retained_clip_count_.to_primitive();
    } else {
        auto clips = detail::frame_vector<ClipInstance>();
        const auto count = clip_count();
        clips.reserve(count);
        usize direct {};
        for (const auto &run : clip_runs_) {
            const auto &key = run.key;
            const FrameDrawPlacement at { key.translation, key.inherited, key.base };
            for (; clips.len() < usize(key.base); ++direct)
                clips.push(rstd::move(output_.clips[direct]));
            for (const auto &clip : run.clips) {
                clips.push({ clip.shape, at.map_transform(clip.transform), at.map_clip(clip.parent), None(), clip.path ? Some(PathClip(*clip.path)) : None<PathClip>() });
            }
        }
        for (; direct < output_.clips.len(); ++direct)
            clips.push(rstd::move(output_.clips[direct]));
        output_.planning.retained_clip_maps = retained_clip_count_.to_primitive();
        auto keys = detail::frame_vector<ClipRunKey>(MemoryKind::FramePlanner);
        keys.reserve(clip_runs_.len());
        for (const auto &run : clip_runs_)
            keys.push(ClipRunKey(run.key));
        auto shared = rstd::sync::Arc<FramePlan::Clips>::make_in(memory_allocator(MemoryKind::FramePlan), rstd::move(clips));
        cached_clips_ = Some(CachedClips { output_.surface, rstd::move(keys), shared.clone() });
        output_.shared_clips = Some(rstd::move(shared));
    }
    if (output_.shared_clips)
        output_.clips = detail::frame_vector<ClipInstance>();
    clip_runs_.clear();
    retained_clip_count_ = {};
}

namespace {
using Bounds = FrameClipBounds;
using Reason = FrameDamageReason;
using rstd::cmp::max;
using rstd::cmp::min;

auto intersect(Bounds a, Bounds b) -> Bounds {
    return { max(a.left, b.left), max(a.top, b.top), min(a.right, b.right), min(a.bottom, b.bottom) };
}
auto empty_bounds(Bounds b) -> bool { return b.left >= b.right || b.top >= b.bottom; }
auto enclose(Bounds a, Bounds b) -> Bounds {
    if (empty_bounds(b))
        return a;
    if (empty_bounds(a))
        return b;
    return { min(a.left, b.left), min(a.top, b.top), max(a.right, b.right), max(a.bottom, b.bottom) };
}

auto surface_mask_wrapper(const FramePlan &plan) -> bool {
    const auto clip = plan.surface_clip();
    if (clip == no_clip || plan.pass_count() < usize(2))
        return false;
    const auto draws = plan.draws(0);
    if (draws.len() != usize(1) || !draws[usize()].is_Composite())
        return false;
    const auto &draw = draws[usize()].as_Composite();
    const auto &mask = plan.clips()[usize(clip)];
    const auto surface = plan.surface();
    const auto [w, h] = surface.logical_size;
    return draw.source_pass == 1 && draw.opacity == 1 && draw.clip == clip && draw.blend == LayerBlend::Normal &&
           draw.mask == MaskMode::None && draw.mask_pass == no_clip && !draw.filter && !draw.region &&
           draw.effect_transform == Transform {} && draw.source_to_parent == Transform {} &&
           draw.blend_space == LayerColorSpace::LinearRgb &&
           draw.mask_space == LayerColorSpace::Srgb && !mask.path && mask.parent == no_clip &&
           mask.transform == Transform {} && mask.shape == Shape::rounded_rect({ 0, 0, w, h }, surface.corners).normalized();
}

auto unsupported_content(const FramePlan &plan, Index first_pass) -> Reason {
    bool layer = plan.pass_count() != usize(first_pass + 1);
    bool backdrop {}, complex {};
    for (usize pass(first_pass); pass < plan.pass_count(); ++pass) {
        auto inspected = plan.for_each_draw(Index(pass.to_primitive()),
                                            [&](const FrameDraw &draw, const FrameDrawPlacement &) -> Result<empty, Reason> {
                                                if (draw.is_External())
                                                    return Err(Reason::External);
                                                if (draw.is_BackdropBlur() || draw.is_BackdropEffect() || (draw.is_Effect() && draw.as_Effect().backdrop))
                                                    backdrop = true;
                                                else if (draw.is_Composite())
                                                    layer = true;
                                                else if (draw.is_Shape())
                                                    complex |= draw.as_Shape().gradient.is_some();
                                                else if (draw.is_ResidentImage())
                                                    complex = true;
                                                else if (draw.is_Image())
                                                    complex |= draw.as_Image().blend != ImageBlend::SourceOver;
                                                else if (!draw.is_Text())
                                                    complex = true;
                                                return Ok(empty {});
                                            });
        if (inspected.is_err())
            return inspected.unwrap_err();
    }
    return backdrop ? Reason::Backdrop : layer ? Reason::Layer
                                     : complex ? Reason::Complex
                                               : Reason::None;
}

auto axis_aligned(Transform t) -> bool { return t.b == 0 && t.c == 0 && t.a > 0 && t.d > 0; }
auto magnitude(Scalar value) -> Scalar { return rstd::f64(value).abs().to_primitive(); }

struct RasterEnvelope {
    Bounds surface;
    Scalar pixel;

    auto project(Rect rect, Transform t, bool clamp = true) const -> Result<Bounds, Reason> {
        if (!rect.valid() || !t.valid())
            return Err(Reason::UncertainBounds);
        if (!axis_aligned(t))
            return Err(Reason::Complex);
        const auto local = magnitude(rect.x) + magnitude(rect.y) + rect.width + rect.height;
        const auto translation = magnitude(t.tx) + magnitude(t.ty);
        const auto scale = max(t.a, t.d);
        if (min(t.a, t.d) < 0x1p-4 || scale > 0x1p4 || local > 0x1p20 || translation > 0x1p24)
            return Err(Reason::UncertainBounds);
        if (rect.width == 0 || rect.height == 0)
            return Ok(Bounds {});

        // Bound the axis-aligned AA quad and rect clip AA (including the local derivative floor).
        // Extra pixels cover rasterization and final sampling; the magnitude term budgets float conversion and math.
        const auto slop = (surface.right + surface.bottom + local * scale + translation + pixel) * 0x1p-16;
        const auto pad = 4 * pixel + 0.0001 * scale + slop;
        const Bounds result { t.a * rect.x + t.tx - pad, t.d * rect.y + t.ty - pad,
                              t.a * (rect.x + rect.width) + t.tx + pad, t.d * (rect.y + rect.height) + t.ty + pad };
        return Ok(clamp ? intersect(surface, result) : Bounds(result));
    }
};

struct DamageClip {
    Bounds bounds;
    Reason reason {};
};

auto clip_envelopes(slice<ClipInstance> clips, RasterEnvelope raster) -> detail::FrameVector<DamageClip> {
    auto masks = detail::frame_vector<DamageClip>(MemoryKind::FramePlanner);
    masks.reserve(clips.len());
    for (const auto &clip : clips) {
        const auto parent = clip.parent == no_clip ? DamageClip { raster.surface } : masks[usize(clip.parent)];
        if (parent.reason != Reason::None) {
            masks.push(DamageClip(parent));
        } else if (clip.path || clip.shape.kind != ShapeKind::Rectangle || clip.transform.a != clip.transform.d) {
            masks.push({ {}, Reason::Complex });
        } else {
            // Use the actual clip, not the optional planner culling bounds.
            auto bounds = raster.project(clip.shape.bounds, clip.transform);
            masks.push(bounds ? DamageClip { intersect(parent.bounds, *bounds) } : DamageClip { {}, bounds.unwrap_err() });
        }
    }
    return masks;
}

auto same_clips(slice<ClipInstance> a, Index ai, slice<ClipInstance> b, Index bi) -> bool {
    while (ai != no_clip && bi != no_clip) {
        const auto &x = a[usize(ai)], &y = b[usize(bi)];
        if (x.shape != y.shape || x.transform != y.transform || x.path.is_some() != y.path.is_some() ||
            (x.path && !x.path->same_content(*y.path)))
            return false;
        ai = x.parent;
        bi = y.parent;
    }
    return ai == bi;
}

struct DamageReplay {
    slice<FrameDraw> draws;
    slice<ClipInstance> clips;
    RasterEnvelope raster;
    Size pixels_per_logical;
    detail::FrameVector<DamageClip> masks;

    auto coverage(usize i) -> Result<Bounds, Reason> {
        const auto &draw = draws[i];
        const auto bounded = [&](Rect rect, Transform transform, Index clip) -> Result<Bounds, Reason> {
            const auto bounds = rstd_try(raster.project(rect, transform));
            if (clip == no_clip)
                return Ok(Bounds(bounds));
            if (masks.is_empty())
                masks = clip_envelopes(clips, raster);
            const auto &mask = masks[usize(clip)];
            if (mask.reason != Reason::None)
                return Err(mask.reason);
            return Ok(intersect(bounds, mask.bounds));
        };
        if (draw.is_Shape()) {
            const auto &shape = draw.as_Shape();
            return bounded(shape.shape.bounds, shape.transform, shape.clip);
        }
        const auto &image = draw.as_Image();
        const auto destination = image.snap_to_pixel
                                     ? image_raster_destination(image.destination, image.transform, pixels_per_logical.width, pixels_per_logical.height)
                                     : image.destination;
        return bounded(destination, image.transform, image.clip);
    }

    auto next_text(usize i) const -> usize {
        while (i < draws.len() && !draws[i].is_Text())
            ++i;
        return i;
    }
};

auto same_draw(const DamageReplay &old, usize i, const DamageReplay &now, usize j) -> bool {
    const auto &before = old.draws[i], &after = now.draws[j];
    const auto same_placement = [&](const auto &a, const auto &b) {
        return a.transform == b.transform && same_clips(old.clips, a.clip, now.clips, b.clip);
    };
    if (before.is_Shape() && after.is_Shape()) {
        const auto &a = before.as_Shape(), &b = after.as_Shape();
        return a.shape == b.shape && a.color == b.color && a.border_width == b.border_width && same_placement(a, b);
    }
    if (before.is_Image() && after.is_Image()) {
        const auto &a = before.as_Image(), &b = after.as_Image();
        return a.data.id() == b.data.id() && a.destination == b.destination && a.source == b.source &&
               a.sampling == b.sampling && a.tint == b.tint && a.edges == b.edges && a.clamp_source == b.clamp_source &&
               a.radial == b.radial && a.snap_to_pixel == b.snap_to_pixel && same_placement(a, b);
    }
    if (before.is_Text() && after.is_Text()) {
        const auto &a = before.as_Text(), &b = after.as_Text();
        return a.layout.id() == b.layout.id() && a.origin == b.origin && a.color == b.color && a.effects == b.effects &&
               a.colors == b.colors && a.tint == b.tint && a.local_raster == b.local_raster && same_placement(a, b);
    }
    return false;
}

auto accumulate(Bounds &damage, DamageReplay &old, usize i, usize old_end, DamageReplay &now, usize j, usize new_end)
    -> Result<empty, Reason> {
    while (i < old_end && j < new_end && same_draw(old, i, now, j)) {
        ++i;
        ++j;
    }
    while (i < old_end && j < new_end && same_draw(old, old_end - usize(1), now, new_end - usize(1))) {
        --old_end;
        --new_end;
    }
    // Match in order, and keep both sides of any change. Do not subtract occlusion.
    while (i < old_end || j < new_end) {
        const auto has_old = i < old_end, has_new = j < new_end;
        if (!has_old || !has_new || !same_draw(old, i, now, j)) {
            if (has_old)
                damage = enclose(damage, rstd_try(old.coverage(i)));
            if (has_new)
                damage = enclose(damage, rstd_try(now.coverage(j)));
        }
        i += usize(has_old ? 1 : 0);
        j += usize(has_new ? 1 : 0);
    }
    return Ok(empty {});
}
} // namespace

auto damage_reason_label(FrameDamageReason reason) -> ref<str> {
    switch (reason) {
    case Reason::None:
        return "none"_str;
    case Reason::NoBaseline:
        return "no_baseline"_str;
    case Reason::SurfaceChanged:
        return "surface_changed"_str;
    case Reason::Complex:
        return "complex"_str;
    case Reason::External:
        return "external"_str;
    case Reason::UncertainBounds:
        return "uncertain_bounds"_str;
    case Reason::SurfaceCovered:
        return "surface_covered"_str;
    case Reason::TextChanged:
        return "text_changed"_str;
    case Reason::Layer:
        return "layer"_str;
    case Reason::Backdrop:
        return "backdrop"_str;
    }
}

auto FramePlan::damage_from(const FramePlan &previous) const -> FrameDamage {
    const auto &surface = data_->surface;
    const auto [width, height] = surface.logical_size;
    const auto full = [&](Reason reason) -> FrameDamage {
        return { FrameDamageKind::Full, reason, { 0, 0, width, height } };
    };
    if (surface != previous.data_->surface)
        return full(Reason::SurfaceChanged);
    if (identity().scene_session != previous.identity().scene_session)
        return full(Reason::NoBaseline);
    // The same synthetic surface mask can only reduce scene damage. Do not use it to tighten the bound.
    const Index old_pass = surface_mask_wrapper(previous) ? 1 : 0;
    const Index new_pass = surface_mask_wrapper(*this) ? 1 : 0;
    const auto before_reason = unsupported_content(previous, old_pass), after_reason = unsupported_content(*this, new_pass);
    if (before_reason == Reason::External || after_reason == Reason::External)
        return full(Reason::External);
    if (before_reason == Reason::Backdrop || after_reason == Reason::Backdrop)
        return full(Reason::Backdrop);
    if (before_reason == Reason::Layer || after_reason == Reason::Layer || old_pass != new_pass)
        return full(Reason::Layer);
    if (before_reason != Reason::None || after_reason != Reason::None)
        return full(Reason::Complex);

    const auto pw = surface.pixel_size ? Scalar(surface.pixel_size->width) : rstd::f64(width * surface.scale).ceil().to_primitive();
    const auto ph = surface.pixel_size ? Scalar(surface.pixel_size->height) : rstd::f64(height * surface.scale).ceil().to_primitive();
    if (min(width, height) < 0x1p-8 || max(width, height) > 0x1p20 || min(pw, ph) < 1 || max(pw, ph) > 65535)
        return full(Reason::UncertainBounds);
    const RasterEnvelope raster { { 0, 0, width, height }, max(width / pw, height / ph) };
    const Size pixels_per_logical { pw / width, ph / height };
    DamageReplay old { previous.draws(old_pass), previous.clips(), raster, pixels_per_logical },
        now { draws(new_pass), clips(), raster, pixels_per_logical };
    Bounds damage;
    usize i {}, j {};
    while (true) {
        // Unchanged text is a draw-order anchor, not a source of ink bounds for changed glyphs.
        const auto old_text = old.next_text(i), new_text = now.next_text(j);
        const auto old_done = old_text == old.draws.len(), new_done = new_text == now.draws.len();
        if (old_done != new_done || (!old_done && !same_draw(old, old_text, now, new_text)))
            return full(Reason::TextChanged);
        auto changed = accumulate(damage, old, i, old_text, now, j, new_text);
        if (!changed)
            return full(changed.unwrap_err());
        if (old_done)
            break;
        i = old_text + usize(1);
        j = new_text + usize(1);
    }
    if (empty_bounds(damage))
        return {};
    if (damage.left == 0 && damage.top == 0 && damage.right == width && damage.bottom == height)
        return full(Reason::SurfaceCovered);
    return { FrameDamageKind::Partial, Reason::None, { damage.left, damage.top, damage.right - damage.left, damage.bottom - damage.top } };
}

auto FramePlan::content(RenderId node, Serial source_id) const -> Result<Option<FrameContent>, FrameError> {
    Option<FrameContent> result;
    // Incremental recordings never contain frame-selected external content.
    for (const auto &pass : data_->recording->passes)
        for (const auto &draw : pass.draws)
            if (draw.is_External()) {
                const auto &external = draw.as_External();
                if (external.node != node || external.source_id != source_id)
                    continue;
                if (result)
                    return Err(FrameError::InvalidContent);
                result = Some(FrameContent { identity(),
                                             source_id,
                                             TextureFrame(external.frame),
                                             { external.frame.info(), { external.destination, external.source } },
                                             external.transform });
            }
    return Ok(rstd::move(result));
}

auto FramePlanner::layer_raster_transform(const RenderScene &scene, RenderScene::NodeView root, Index depth,
                                          bool animated) const -> Option<Transform> {
    if (root.has_frame_queries() || pixel_scale_.x <= 0 || pixel_scale_.y <= 0)
        return None();
    const auto size = output_.surface.logical_size;
    const RasterEnvelope raster { { 0, 0, size.width, size.height }, max(1 / pixel_scale_.x, 1 / pixel_scale_.y) };
    Bounds bounds {};
    // The root clip is applied at composition. Keep all ink, including child shadows outside layout bounds.
    const auto visit = [&](auto &self, RenderScene::NodeView view, Placement at, Index level, Option<Bounds> clip) -> bool {
        if (!view || (depth_limit_ && level >= *depth_limit_))
            return false;
        const auto &node = view.node();
        if (!node.properties.visible || !node.properties.opacity)
            return true;
        if (!node.content.local_replay())
            return false;
        if (level != depth) {
            at.transform = at.transform * node.properties.transform;
            at.animated |= node.properties.animated_transform;
            const auto restrict = [&](const Clip &mask, Transform transform) {
                if (!mask.enabled)
                    return true;
                auto outer = raster.project(mask.shape.bounds, at.transform * transform, false);
                if (outer.is_err())
                    return false;
                clip = Some(clip ? intersect(*clip, *outer) : Bounds(*outer));
                return true;
            };
            if (!restrict(node.properties.clip, node.properties.clip_transform) ||
                !restrict(node.properties.layout_clip, node.properties.layout_clip_transform))
                return false;
        }
        if (const auto extent = node.content.bounds()) {
            auto ink = raster.project(*extent, at.transform, false);
            if (ink.is_err())
                return false;
            bounds = enclose(bounds, clip ? intersect(*ink, *clip) : *ink);
        }
        if (!node.children.values().is_empty())
            for (const auto &op : view.operations()) {
                if (!op.is_Children())
                    continue;
                at.transform = at.transform * op.as_Children().local_to_node;
                const auto child_space = place_children(at, node.properties);
                for (auto child : node.children.values())
                    if (!self(self, scene.read_node(child), child_space, level + 1, clip))
                        return false;
                break;
            }
        return true;
    };
    if (!visit(visit, root, { {}, {}, animated }, depth, {}) || empty_bounds(bounds))
        return None();
    // Layer targets share the surface raster envelope. Shift by whole pixels, or fall back to world space.
    const auto offset = [](Scalar start, Scalar scale) {
        return rstd::f64(-start * scale).ceil().to_primitive() / scale;
    };
    const auto x = bounds.left >= 0 && bounds.right <= size.width ? 0 : offset(bounds.left, pixel_scale_.x);
    const auto y = bounds.top >= 0 && bounds.bottom <= size.height ? 0 : offset(bounds.top, pixel_scale_.y);
    if (bounds.right + x > size.width || bounds.bottom + y > size.height)
        return None();
    return Some(Transform { 1, 0, 0, 1, x, y });
}

auto FramePlanner::append(const RenderScene &scene, RenderScene::NodeView read, Placement parent, Index inherited_clip,
                          FrameClipCoverage scope, Index destination, Index depth) -> Option<FrameError> {
    auto stack = SaveStack::make_in(memory_allocator(MemoryKind::FramePlanner));
    return append_node(stack, scene, read, parent, inherited_clip, scope, destination, depth, false);
}

auto FramePlanner::append_node(SaveStack &stack, const RenderScene &scene, RenderScene::NodeView read, Placement parent,
                               Index inherited_clip, FrameClipCoverage scope, Index destination, Index depth, bool retain)
    -> Option<FrameError> {
    if (depth_limit_ && depth >= *depth_limit_)
        return Some(FrameError::Limit);
    if (!read)
        return Some(FrameError::MissingNode);
    const bool animated = parent.animated || read.node().properties.animated_transform;
    if (retain) {
        ++output_.planning.retained_visits;
        if (try_retain(scene, read, parent, inherited_clip, scope, destination, depth))
            return None();
        ++output_.planning.retained_fallbacks;
    }
    ++output_.planning.appended_nodes;
    const auto *node = &read.node();
    const auto id = node->id;
    const auto inherited_coverage = scope;
    if (!node->properties.visible || node->properties.opacity == 0)
        return None();
    auto world = parent.transform * node->properties.transform;
    if (!world.valid())
        return Some(FrameError::InvalidTransform);
    const auto clips_begin = output_.clips.len();
    auto node_clip = clip(node->properties.clip, world * node->properties.clip_transform, inherited_clip, scope);
    node_clip =
        clip(node->properties.layout_clip, world * node->properties.layout_clip_transform, node_clip, scope);
    if (scope.empty && !read.has_frame_queries()) {
        output_.clips.truncate(clips_begin);
        return None();
    }
    auto target = destination;
    const auto opacity = node->properties.opacity;
    const bool modulate_opacity = opacity < 1 && inherited_clip == no_clip &&
                                  node->children.values().is_empty() && can_modulate_opacity(read.operations());
    const bool isolated = opacity < 1 && !modulate_opacity;
    Transform source_to_parent;
    if (isolated) {
        target = push_pass();
        if (axis_aligned(world) && (world.a != 1 || world.d != 1)) {
            if (auto local = layer_raster_transform(scene, read, depth, animated)) {
                source_to_parent = world * local->inverse().unwrap();
                world = *local;
                parent.scroll = {};
            }
        }
    }
    // An isolated group applies its inherited mask once at composition.
    auto base_clip = isolated ? no_clip : node_clip;
    if (isolated)
        scope = culling_.surface;
    const bool patchable = record_patch_sites_ && patch_sites_.len() < usize(4096) &&
                           node->children.values().is_empty() && read.replay().local;
    const auto draw_begin = patchable ? output_.passes[usize(target)].draws.len() : usize();
    State state { world, base_clip };
    auto tint_gradient = [](const Option<GradientPaint> &paint, Color tint)
        -> Option<GradientPaint> {
        if (!paint)
            return None();
        return Some(GradientPaint(paint->gradient, paint->transform, paint->modulation.modulate(tint)));
    };
    if (output_.content_snapshot)
        (*output_.content_snapshot)->direct.push(DisplayList(node->content));
    auto content_tint = node->properties.content_tint;
    if (modulate_opacity) {
        const auto alpha = static_cast<float>(opacity);
        content_tint = content_tint.modulate({ alpha, alpha, alpha, alpha });
    }
    usize hidden_layer_depth {};
    for (const auto &op : read.operations()) {
        ++output_.planning.replayed_ops;
        if (hidden_layer_depth != usize()) {
            if (op.is_Save() || op.is_SaveLayer() || op.is_SaveGraphicsLayer())
                ++hidden_layer_depth;
            else if (op.is_Restore())
                --hidden_layer_depth;
            continue;
        }
        const auto tint = state.masking ? Color { 1, 1, 1, 1 } : content_tint;
        if (op.is_Save()) {
            stack.push({ state, scope, target });
        } else if (op.is_SaveGraphicsLayer()) {
            const auto *layer = node->properties.graphics_layers.get(op.as_SaveGraphicsLayer().slot);
            if (!layer)
                return Some(FrameError::InvalidContent);
            if (layer->opacity == 0) {
                hidden_layer_depth = usize(1);
                continue;
            }
            stack.push({ state, scope, target });
            state.transform = state.transform * layer->transform;
            if (!state.transform.valid())
                return Some(FrameError::InvalidTransform);
            if (layer->opacity < 1) {
                if (output_.passes.len() >= usize(4096))
                    return Some(FrameError::Limit);
                const auto region_clip = clip(layer->clip, state.transform, state.clip, scope);
                auto &saved = stack[stack.len() - usize(1)];
                saved.layer_clip = Some(Index(region_clip));
                saved.paint = Some(LayerPaint { .opacity = layer->opacity });
                target = push_pass();
                saved.source = target;
                state.clip = no_clip;
                scope = culling_.surface;
            } else {
                state.clip = clip(layer->clip, state.transform, state.clip, scope);
            }
        } else if (op.is_SaveLayer()) {
            if (output_.passes.len() >= usize(4096))
                return Some(FrameError::Limit);
            const auto source = push_pass();
            stack.push({ state, scope, target, Some(op.as_SaveLayer().paint.clone()), source });
            target = source;
            state.clip = no_clip;
            scope = culling_.surface;
        } else if (op.is_BeginMask()) {
            if (output_.passes.len() >= usize(4096))
                return Some(FrameError::Limit);
            auto &layer = stack[stack.len() - usize(1)];
            layer.mask = push_pass();
            target = layer.mask;
            state = { layer.state.transform, no_clip, true };
            scope = culling_.surface;
        } else if (op.is_Restore()) {
            auto saved = stack.pop().unwrap();
            state = saved.state;
            scope = saved.coverage;
            target = saved.target;
            if (auto paint = rstd::move(saved.paint)) {
                const auto transform = state.transform * paint->effect_transform;
                if (!transform.valid())
                    return Some(FrameError::InvalidTransform);
                const auto inherited = saved.layer_clip.unwrap_or(state.clip);
                const auto limit = paint->region ? clip(Shape::rectangle(*paint->region), transform, inherited)
                                                 : inherited;
                output_.passes[usize(target)].draws.push(FrameDraw::Composite(
                    saved.source,
                    paint->opacity,
                    limit,
                    id,
                    paint->blend,
                    paint->mask,
                    saved.mask,
                    rstd::move(paint->filter),
                    paint->region,
                    transform,
                    paint->blend_space,
                    paint->mask_space));
            }
        } else if (op.is_Transform()) {
            state.transform = state.transform * op.as_Transform().value;
            if (!state.transform.valid())
                return Some(FrameError::InvalidTransform);
        } else if (op.is_Clip()) {
            state.clip = clip(op.as_Clip().value, state.transform, state.clip);
        } else if (op.is_PathClip()) {
            state.clip = clip(op.as_PathClip().value, state.transform, state.clip);
        } else if (op.is_ClipLayerContent()) {
            state.clip = clip(node->properties.layer_viewport_clip, state.transform, state.clip, scope);
            state.clip = clip(node->properties.layer_layout_clip, state.transform, state.clip, scope);
        } else if (op.is_Shape()) {
            const auto &value = op.as_Shape();
            auto color =
                value.color_source == DrawColorSource::Current ? node->properties.paint_color : value.color;
            output_.passes[usize(target)].draws.push(
                FrameDraw::Shape(value.shape, color.modulate(tint), value.border_width, state.transform, state.clip, id, tint_gradient(value.gradient, tint)));
        } else if (op.is_Path()) {
            const auto &value = op.as_Path();
            auto color =
                value.color_source == DrawColorSource::Current ? node->properties.paint_color : value.color;
            output_.passes[usize(target)].draws.push(
                FrameDraw::Path(Path(value.path), color.modulate(tint), value.rule, state.transform, state.clip, id, value.stroke ? Some(value.stroke->clone()) : Option<PathStroke> {}, tint_gradient(value.gradient, tint)));
        } else if (op.is_LinearWave()) {
            const auto &value = op.as_LinearWave();
            output_.passes[usize(target)].draws.push(
                FrameDraw::LinearWave(value.stroke, value.color.modulate(tint), state.transform, state.clip, id));
        } else if (op.is_ShapeShadow()) {
            const auto &value = op.as_ShapeShadow();
            output_.passes[usize(target)].draws.push(FrameDraw::ShapeShadow(
                value.shape,
                value.bounds,
                value.sigma,
                value.color.modulate(tint),
                state.transform,
                state.clip,
                id,
                value.outer));
        } else if (op.is_BackdropBlur()) {
            const auto &value = op.as_BackdropBlur();
            output_.passes[usize(target)].draws.push(
                FrameDraw::BackdropBlur(value.mask, value.sigma, state.transform, state.clip, id));
        } else if (op.is_BackdropEffect()) {
            const auto &value = op.as_BackdropEffect();
            output_.passes[usize(target)].draws.push(
                FrameDraw::BackdropEffect(value.mask, value.effect, state.transform, state.clip, id));
        } else if (op.is_Effect()) {
            const auto &value = op.as_Effect();
            if (auto inputs = resolve_effect_inputs(value.inputs.as_slice())) {
                output_.passes[usize(target)].draws.push(FrameDraw::Effect(
                    value.program,
                    value.params,
                    value.shape,
                    state.transform,
                    state.clip,
                    id,
                    value.backdrop,
                    rstd::move(*inputs)));
            }
        } else if (op.is_Text()) {
            const auto &value = op.as_Text();
            output_.passes[usize(target)].draws.push(
                FrameDraw::Text(TextLayout(value.layout), value.origin, value.color, state.transform, state.clip, id, value.effects, TextColors(value.colors), tint, animated));
        } else if (op.is_Image()) {
            const auto &value = op.as_Image();
            output_.passes[usize(target)].draws.push(FrameDraw::Image(
                ImageData(value.data),
                value.destination,
                value.source,
                value.sampling,
                (value.color_source == DrawColorSource::Current ? node->properties.paint_color : value.tint)
                    .modulate(tint),
                value.edges,
                value.clamp_source,
                state.transform,
                state.clip,
                id,
                value.blend,
                value.radial,
                world,
                value.snap_to_pixel));
        } else if (op.is_ResidentImage()) {
            const auto &value = op.as_ResidentImage();
            output_.passes[usize(target)].draws.push(FrameDraw::ResidentImage(
                value.request.image,
                value.request.ticket,
                value.destination,
                value.source,
                value.sampling,
                (value.color_source == DrawColorSource::Current ? node->properties.paint_color : value.tint)
                    .modulate(tint),
                value.edges,
                value.clamp_source,
                state.transform,
                state.clip,
                id,
                value.blend,
                value.radial,
                world,
                value.snap_to_pixel));
        } else if (op.is_External()) {
            const auto &value = op.as_External();
            const auto &selected = select(value.source);
            if (selected.frame.is_some()) {
                auto info = selected.frame->info();
                auto placed =
                    place_image(Size { Scalar(info.width), Scalar(info.height) }, value.destination, value.fit);
                if (placed.is_err())
                    return Some(FrameError::InvalidContent);
                auto placement = placed.unwrap();
                output_.passes[usize(target)].draws.push(FrameDraw::External(
                    TextureFrame(*selected.frame),
                    selected.source_id,
                    placement.destination,
                    placement.source,
                    value.sampling,
                    state.transform,
                    state.clip,
                    id,
                    tint,
                    value.blend));
            } else {
                output_.passes[usize(target)].draws.push(FrameDraw::Shape(
                    Shape::rectangle(value.destination),
                    value.placeholder.modulate(tint),
                    0,
                    state.transform,
                    state.clip,
                    id));
            }
        } else if (op.is_Children()) {
            const auto child_space = place_children(
                { state.transform * op.as_Children().parent_coordinates, parent.scroll, animated },
                node->properties);
            // Editing a leaf can move the origin of a scaled group's entire raster.
            const bool patch_children = record_patch_sites_ && source_to_parent == Transform {};
            for (auto child : node->children.values()) {
                const auto previous = record_patch_sites_;
                record_patch_sites_ = patch_children;
                auto error = append_node(stack, scene, scene.read_node(child), child_space, state.clip, scope, target,
                                         depth + 1, retain || (retain_local_subtrees_ && node->properties.retain_children));
                record_patch_sites_ = previous;
                if (error.is_some())
                    return error;
            }
        }
    }
    if (isolated) {
        output_.passes[usize(destination)].draws.push(
            FrameDraw::Composite(target, opacity, node_clip, id, LayerBlend::Normal, MaskMode::None, no_clip,
                                 None<LayerFilter>(), None<Rect>(), Transform {}, LayerColorSpace::LinearRgb,
                                 LayerColorSpace::Srgb, source_to_parent));
        if (!read.has_frame_queries() && usize(target) + usize(1) == output_.passes.len())
            output_.passes[usize(target)].retained_layer =
                Some(RetainedLayerSource { id, scene.replay_identity(), read.layer_revision(), world, parent.scroll, animated });
    }
    if (patchable) {
        const auto &pass = output_.passes[usize(target)];
        if (draw_begin < pass.draws.len() && draw_begin < usize(~Index {}))
            (void)patch_sites_.insert(id.slot, PatchSite { id, parent, inherited_coverage, inherited_clip, depth, target, draw_begin, pass.draws.len(), pass.instances.len(), clip_offset_ + clips_begin + retained_clip_count_, clip_count() });
    }
    return None();
}

auto FramePlanner::build(const RenderScene &scene, SurfaceInfo surface, Serial frame_id, FrameClipPolicy clip_policy,
                         Vec<FrameDraw> overlay)
    -> Result<FramePlan, FrameError> {
    return build_with_overlays(scene, surface, frame_id, clip_policy, {}, overlay.deref_mut());
}

auto FramePlanner::build_with_overlays(const RenderScene &scene, SurfaceInfo surface, Serial frame_id,
                                       FrameClipPolicy clip_policy, mut_ref<FrameDraw[]> driver_overlay,
                                       mut_ref<FrameDraw[]> overlay) -> Result<FramePlan, FrameError> {
    if (!surface.valid())
        return Err(FrameError::InvalidSurface);
    const bool has_overlay = !driver_overlay.is_empty() || !overlay.is_empty();
    if (has_overlay && (!valid_overlay(driver_overlay.as_ref()) || !valid_overlay(overlay.as_ref())))
        return Err(FrameError::InvalidContent);
    const FrameIdentity identity { frame_id, scene.session(), scene.revision(), scene.ui_revision(), surface.generation };
    const auto culling = clip_policy ? clip_policy(surface) : FrameClipCulling {};
    if (!has_overlay)
        if (auto patched = try_incremental(scene, identity, surface, clip_policy, culling))
            return Ok(patched.take().unwrap());

    incremental_ = None();
    patch_sites_.clear();
    output_ = Output {};
    CpuTimer total(measure_ ? &output_.planning.total : nullptr);
    if (capture_ == FrameContentCapture::Original)
        output_.content_snapshot = Some(FramePlan::ContentBox::make_in(memory_allocator(MemoryKind::FramePlan)));
    if (retain_local_subtrees_) {
        CpuTimer timer(measure_ ? &output_.planning.maintenance : nullptr);
        begin_replay(scene);
    }
    culling_ = culling;
    record_patch_sites_ = retain_local_subtrees_ && capture_ == FrameContentCapture::None && !has_overlay;
    output_.surface = surface;
    const auto pixels = surface.raster_size();
    pixel_scale_ = surface.logical_size.width > 0 && surface.logical_size.height > 0
                       ? Point { pixels.width / surface.logical_size.width, pixels.height / surface.logical_size.height }
                       : Point {};
    output_.passes.push(FramePlan::Pass {});
    const auto root = scene.root();
    const bool round = root.is_some() && surface.corners != CornerRadii {};
    const Index destination = round ? 1 : 0;
    if (round)
        output_.passes.push(FramePlan::Pass {});
    if (root.is_some()) {
        CpuTimer walk(measure_ ? &output_.planning.walk : nullptr);
        auto error = append(scene, scene.read_node(*root), {}, no_clip, culling_.surface, destination, 0);
        if (error.is_some()) {
            clip_runs_.clear();
            retained_clip_count_ = {};
            output_ = Output {};
            patch_sites_.clear();
            return Err(*error);
        }
    }
    // Screen-space draws follow any retained replays and share the surface composite.
    auto &draws = output_.passes[usize(destination)].draws;
    for (auto &draw : driver_overlay)
        draws.push(rstd::move(draw));
    for (auto &draw : overlay)
        draws.push(rstd::move(draw));
    if (round) {
        const auto size = surface.logical_size;
        const auto mask = clip(Shape::rounded_rect({ 0, 0, size.width, size.height }, surface.corners).normalized(),
                               {},
                               no_clip);
        output_.surface_clip = mask;
        output_.passes[usize(0)].draws.push(FrameDraw::Composite(destination, 1, mask, *root));
    }
    if (retain_local_subtrees_) {
        CpuTimer timer(measure_ ? &output_.planning.clips : nullptr);
        finish_clips();
    }
    for (const auto &pass : output_.passes) {
        for (const auto &instance : pass.instances)
            output_.concurrent &= instance.replay->concurrent;
        for (const auto &draw : pass.draws)
            output_.concurrent &= FramePlan::draw_is_concurrent(draw);
        if (!output_.concurrent)
            break;
    }
    auto recording = rstd::sync::Arc<FramePlan::Recording>::make_in(
        memory_allocator(MemoryKind::FramePlan),
        rstd::move(static_cast<FramePlan::Recording &>(output_)));
    if (record_patch_sites_ && !patch_sites_.is_empty() && recording->sources.is_empty() && recording->concurrent)
        incremental_ = Some(Incremental { recording.clone(), {}, scene.replay_identity(), identity.scene_session, identity.scene_revision, surface, clip_policy, culling });
    else
        patch_sites_.clear();
    total.pause();
    return Ok(FramePlan(identity, surface, rstd::move(recording), {}, output_.planning));
}
} // namespace vui
