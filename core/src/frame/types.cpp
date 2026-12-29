module;
#include <rstd/macro.hpp>

module vui;
import :frame.types;
import :memory;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui {

auto FramePlanner::select(const ContentSource &source) -> const ContentSelection & {
    return select_texture(source.id(), [&] {
        return source.snapshot();
    });
}

FramePlanner::FramePlanner(Option<Index> depth_limit, bool retain_local_subtrees,
                           FrameContentCapture capture)
    : depth_limit_(depth_limit), retain_local_subtrees_(retain_local_subtrees), capture_(capture) {}

FramePlanner::FramePlanner(Index depth_limit, bool retain_local_subtrees,
                           FrameContentCapture capture)
    : FramePlanner(Some(Index(depth_limit)), retain_local_subtrees, capture) {}

FramePlanner::~FramePlanner() = default;

void FramePlanner::clear_retained() {
    retained_.clear();
    cached_clips_ = None();
    incremental_ = None();
    patch_sites_.clear();
}

auto FramePlanner::can_modulate_opacity(slice<DrawOp> operations) -> bool {
    bool seen_draw = false;
    for (const auto &op : operations) {
        if (op.is_Save() || op.is_Restore() || op.is_Transform() || op.is_Clip() || op.is_ClipSlot() ||
            op.is_Inline())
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
    const auto valid_glyphs = [](const auto &draw) {
        return !draw.node.valid() && draw.clip == no_clip && draw.color.valid() && draw.tint.valid() &&
               draw.transform.valid() && finite(draw.origin.x) && finite(draw.origin.y) && draw.effects.valid();
    };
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
                !finite(shadow.sigma) || shadow.sigma < 0 || !finite(shadow.dither) ||
                shadow.dither < 0 || shadow.dither > 1)
                return false;
        } else if (draw.is_Path()) {
            const auto &path = draw.as_Path();
            if (path.node.valid() || path.clip != no_clip || !path.color.valid() || !path.transform.valid() ||
                (path.rule != PathFillRule::NonZero && path.rule != PathFillRule::EvenOdd) ||
                (path.stroke && !path.stroke->valid()) || (path.gradient && !path.gradient->valid()))
                return false;
        } else if (draw.is_Text()) {
            const auto &text = draw.as_Text();
            if (!valid_glyphs(text) || !text.colors.matches(text.layout.text()))
                return false;
        } else if (draw.is_Glyphs()) {
            if (!valid_glyphs(draw.as_Glyphs()))
                return false;
        } else {
            return false;
        }
    }
    return true;
}

auto FramePlan::contents() const -> Option<slice<DisplayList>> {
    if (!snapshot_)
        return None();
    const auto &snapshot = **snapshot_;
    if (snapshot.instances.is_empty())
        return Some(snapshot.direct.as_slice());
    const auto &contents = *snapshot.flattened.get_or_init([&] {
        auto result = detail::frame_vector<DisplayList>();
        usize i {};
        for (const auto &instance : snapshot.instances) {
            for (; i < instance.before; ++i)
                result.push(DisplayList(snapshot.direct[i]));
            for (const auto &content : *instance.contents)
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
        if (snapshot_)
            local.snapshot_ = Some(FramePlan::ContentBox::make_in(memory_allocator(MemoryKind::FramePlan)));
        auto error = local.append(scene, read, {}, no_clip, {}, 0, 0);
        output_.planning.replayed_ops += local.output_.planning.replayed_ops;
        output_.planning.appended_nodes += local.output_.planning.appended_nodes;
        Option<rstd::sync::Arc<FramePlan::LocalReplay>> value;
        Option<rstd::sync::Arc<FramePlan::Contents>> contents;
        if (!error && local.output_.passes.len() == usize(1) && local.output_.sources.is_empty()) {
            auto &pass = local.output_.passes[usize()];
            bool concurrent = true;
            for (const auto &draw : pass.draws)
                concurrent &= FramePlan::draw_is_concurrent(draw);
            if (local.snapshot_)
                contents = Some(rstd::sync::Arc<FramePlan::Contents>::make_in(memory_allocator(MemoryKind::FramePlan),
                                                                              rstd::move(local.snapshot().direct)));
            value = Some(rstd::sync::Arc<FramePlan::LocalReplay>::make_in(memory_allocator(MemoryKind::FramePlan),
                                                                          FramePlan::LocalReplay { new_session(), rstd::move(pass.draws), rstd::move(local.output_.clips), concurrent }));
        }
        if (value)
            ++output_.planning.retained_builds;
        retained_.insert(id.slot, Retained { id.generation, metadata.revision, epoch_, rstd::move(value), rstd::move(contents) });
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
    if (snapshot_) {
        auto &capture = snapshot();
        capture.instances.push({ capture.direct.len(), stored.contents->clone() });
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
using vecdraw::coverage::RasterEnvelope;
using vecdraw::coverage::enclose;
using vecdraw::coverage::axis_aligned;
using rstd::cmp::max;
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
                clip = Some(clip ? clip->intersect(*outer) : Bounds(*outer));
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
            bounds = enclose(bounds, clip ? ink->intersect(*clip) : *ink);
        }
        const auto &summary = node.content.recording().summary();
        if (!node.children.values().is_empty() && summary.insertion == vecdraw::Insertion::Inserted) {
            const auto &op = node.content.operations()[usize(summary.insertion_index)];
            at.transform = at.transform * op.as_Inline().local_to_node;
            const auto child_space = place_children(at, node.properties);
            for (auto child : node.children.values())
                if (!self(self, scene.read_node(child), child_space, level + 1, clip))
                    return false;
        }
        return true;
    };
    if (!visit(visit, root, { {}, {}, animated }, depth, {}) || bounds.empty())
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
    if (snapshot_)
        snapshot().direct.push(DisplayList(node->content));
    auto content_tint = node->properties.content_tint;
    if (modulate_opacity) {
        const auto alpha = static_cast<float>(opacity);
        content_tint = content_tint.modulate({ alpha, alpha, alpha, alpha });
    }
    const Replay at { world, base_clip, scope, target, id, node->properties.paint_color, content_tint, world, animated };
    if (node->content.recording().summary().dynamic) {
        const auto expand = [&](vecdraw::InlineSite site) -> Option<FrameError> {
            const auto child_space = place_children({ site.transform, parent.scroll, animated }, node->properties);
            const bool patch_children = record_patch_sites_ && source_to_parent == Transform {};
            for (auto child : node->children.values()) {
                const auto previous = record_patch_sites_;
                record_patch_sites_ = patch_children;
                auto error = append_node(stack, scene, scene.read_node(child), child_space, site.clip, site.coverage, site.pass, depth + 1, retain || (retain_local_subtrees_ && node->properties.retain_children));
                record_patch_sites_ = previous;
                if (error)
                    return error;
            }
            return None();
        };
        struct Host final {
            FramePlanner &planner;
            const RenderNode &node;
            decltype(expand) &children;
            Host(FramePlanner &owner, const RenderNode &value, decltype(expand) &visit)
                : planner(owner), node(value), children(visit) {}
            auto scope(vecdraw::ScopeSlot slot) const -> const GraphicsLayerProperties * {
                return node.properties.graphics_layers.get(slot.index);
            }
            auto clips(vecdraw::ClipSlot) const -> Option<vecdraw::ClipPair> {
                return Some(vecdraw::ClipPair { node.properties.layer_viewport_clip, node.properties.layer_layout_clip });
            }
            auto texture(vecdraw::TextureSlot slot) -> const ContentSelection * {
                return &planner.select(node.content.source(slot));
            }
            auto insert(vecdraw::InlineSite site) -> Option<FrameError> { return children(site); }
        } host(*this, *node, expand);
        if (auto error = replay(stack, read.operations(), at, Some(rstd::dyn<vecdraw::ReplayHost>::from_ref(host))))
            return error;
    } else if (auto error = replay(stack, read.operations(), at)) {
        return error;
    }
    if (isolated) {
        output_.passes[usize(destination)].draws.push(
            FrameDraw::Composite(target, opacity, node_clip, id, LayerBlend::Normal, MaskMode::None, no_clip, None<LayerFilter>(), None<Rect>(), Transform {}, LayerColorSpace::LinearRgb, LayerColorSpace::Srgb, source_to_parent));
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
        snapshot_ = Some(FramePlan::ContentBox::make_in(memory_allocator(MemoryKind::FramePlan)));
    if (retain_local_subtrees_) {
        CpuTimer timer(measure_ ? &output_.planning.maintenance : nullptr);
        begin_replay(scene);
    }
    culling_ = culling;
    record_patch_sites_ = retain_local_subtrees_ && capture_ == FrameContentCapture::None && !has_overlay;
    const auto root = scene.root();
    const Index destination = begin_surface(surface, root.is_some());
    const auto pixels = surface.raster_size();
    pixel_scale_ = surface.logical_size.width > 0 && surface.logical_size.height > 0
                       ? Point { pixels.width / surface.logical_size.width, pixels.height / surface.logical_size.height }
                       : Point {};
    if (root.is_some()) {
        CpuTimer walk(measure_ ? &output_.planning.walk : nullptr);
        auto error = append(scene, scene.read_node(*root), {}, no_clip, culling_.surface, destination, 0);
        if (error.is_some()) {
            clip_runs_.clear();
            retained_clip_count_ = {};
            output_ = Output {};
            snapshot_ = None();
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
    if (root)
        end_surface(*root);
    if (retain_local_subtrees_) {
        CpuTimer timer(measure_ ? &output_.planning.clips : nullptr);
        finish_clips();
    }
    auto recording = freeze();
    if (record_patch_sites_ && !patch_sites_.is_empty() && recording->sources.is_empty() && recording->concurrent)
        incremental_ = Some(Incremental { recording.clone(), {}, scene.replay_identity(), identity.scene_session, identity.scene_revision, surface, clip_policy, culling });
    else
        patch_sites_.clear();
    total.pause();
    return Ok(FramePlan(identity, surface, rstd::move(recording), {}, output_.planning, snapshot_.take()));
}
} // namespace vui
