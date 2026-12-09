module;
#include <rstd/enum.hpp>
export module vui:frame.types;
import :diagnostics;
import :image.nine_patch;
import :memory;
import :paint.effect;
import :paint.gradient;
import :paint.layer;
import :paint.path;
import :paint.path_clip;
import :persistent_index;
import :scene.composition;
using namespace rstd::prelude;

namespace vui::detail {
template <class T>
using FrameVector = Vec<T, rstd::alloc::SharedAllocator>;

template <class T>
auto frame_vector(MemoryKind kind = MemoryKind::FramePlan) -> FrameVector<T> {
    return FrameVector<T>(memory_allocator(kind));
}

template <class T>
using PlannerMap = rstd::collections::HashMap<Index, T, rstd::hash::RandomState,
                                              ::alloc::collections::DefaultHashEqual<Index>,
                                              rstd::alloc::SharedAllocator>;
}

export namespace vui {
constexpr Index no_clip = ~Index {};
struct FrameIdentity {
    Serial id {}, scene_session {}, scene_revision {}, ui_revision {}, surface_generation {};
    friend auto operator==(const FrameIdentity &, const FrameIdentity &) -> bool = default;
};
struct PixelSize {
    Index width {}, height {};
    friend auto operator==(const PixelSize &, const PixelSize &) -> bool = default;
};
struct SurfaceShadow {
    Scalar offset_y {}, sigma {}, spread {}, opacity {};
    friend auto operator==(const SurfaceShadow &, const SurfaceShadow &) -> bool = default;
    auto valid() const -> bool {
        return finite(offset_y) && finite(sigma) && sigma > 0 && finite(spread) && spread >= 0 &&
               finite(opacity) && opacity >= 0 && opacity <= 1;
    }
    auto insets() const -> Insets {
        const auto reach = spread + 3 * sigma;
        const auto edge = [](Scalar distance) { return __builtin_ceil(rstd::cmp::max(Scalar(1), distance)); };
        return { edge(reach), edge(reach - offset_y), edge(reach), edge(reach + offset_y) };
    }
};
struct SurfacePresentation {
    PixelSize extent;
    Index content_x {}, content_y {};
    Insets insets;
    Option<SurfaceShadow> shadow;
    friend auto operator==(const SurfacePresentation &, const SurfacePresentation &) -> bool = default;
    auto valid(PixelSize content) const -> bool {
        return insets.valid() && (!shadow || shadow->valid()) && content.width && content.height &&
               content_x <= extent.width &&
               content_y <= extent.height && content.width <= extent.width - content_x &&
               content.height <= extent.height - content_y;
    }
};
struct SurfaceInfo {
    Size logical_size;
    Scalar scale { 1 };
    Serial generation { 1 };
    Option<PixelSize> pixel_size;
    CornerRadii corners;
    Option<SurfacePresentation> presentation;
    friend auto operator==(const SurfaceInfo &, const SurfaceInfo &) -> bool = default;
    auto raster_size() const -> Size {
        if (pixel_size)
            return { Scalar(pixel_size->width), Scalar(pixel_size->height) };
        return { __builtin_ceil(logical_size.width * scale), __builtin_ceil(logical_size.height * scale) };
    }
    auto valid() const -> bool {
        return logical_size.valid() && corners.valid() && finite(scale) && scale > 0 && generation != 0 &&
               finite(logical_size.width * scale) && finite(logical_size.height * scale) &&
               (!presentation || (pixel_size && presentation->valid(*pixel_size)));
    }
};
enum class FrameDamageKind { Empty,
                             Partial,
                             Full };
enum class FrameDamageReason {
    None,
    NoBaseline,
    SurfaceChanged,
    Complex,
    External,
    UncertainBounds,
    SurfaceCovered,
    TextChanged,
    Layer,
    Backdrop
};
struct FrameDamage {
    FrameDamageKind kind { FrameDamageKind::Empty };
    FrameDamageReason reason { FrameDamageReason::None };
    Rect bounds;
};
auto damage_reason_label(FrameDamageReason reason) -> ref<str>;
struct FrameClipBounds {
    Scalar left {}, top {}, right {}, bottom {};
    friend auto operator==(const FrameClipBounds &, const FrameClipBounds &) -> bool = default;
};
struct FrameClipCoverage {
    FrameClipBounds bounds;
    bool empty {};
    friend auto operator==(const FrameClipCoverage &, const FrameClipCoverage &) -> bool = default;
};
struct ClipInstance {
    Shape shape;
    Transform transform;
    Index parent { no_clip };
    Option<FrameClipCoverage> coverage;
    Option<PathClip> path;
};
// Only a proven zero coverage region can be excluded from replay. Bounds are in target pixels.
struct FrameClipCulling {
    FrameClipCoverage surface;
    float scale_x {}, scale_y {};
    FrameClipCoverage (*restrict_bounds)(FrameClipBounds, const ClipInstance &, float, float) {};
    friend auto operator==(const FrameClipCulling &, const FrameClipCulling &) -> bool = default;
};
// A policy and its restriction function derive coverage only from their arguments.
using FrameClipPolicy = FrameClipCulling (*)(const SurfaceInfo &);
struct FrameDrawPlacement {
    Point translation;
    Index inherited_clip { no_clip }, clip_base {};
    bool local_text_raster {};

    auto map_transform(Transform local) const -> Transform {
        if (translation.x != 0)
            local.tx += translation.x;
        if (translation.y != 0)
            local.ty += translation.y;
        return local;
    }
    auto map_clip(Index local) const -> Index { return local == no_clip ? inherited_clip : clip_base + local; }
};

struct FramePlanningStats {
    Serial replayed_ops {}, retained_hits {}, retained_builds {}, retained_draws {};
    // Node expansions include cold local replay construction. Retained visits count probes, including fallbacks.
    Serial appended_nodes {}, retained_visits {}, retained_fallbacks {};
    // Counts retained clip entries materialized or shared, not direct clips.
    Serial retained_clip_maps {}, retained_clip_reuses {};
    CpuTiming total, maintenance, walk, clips;
    bool incremental {};
    Serial patched_blocks {};
};
class ResolvedEffectTextureSource {
    RSTD_ENUM(ResolvedEffectTextureSource, (Image, (ImageData data;)), (Frame, (TextureFrame frame;)))
};
struct ResolvedEffectTexture {
    ResolvedEffectTextureSource source;
    Rect source_pixels;
    ImageSampling sampling { ImageSampling::Linear };
    Serial source_id {};
};
class FrameDraw {
    RSTD_ENUM(FrameDraw,
              (Shape, (vui::Shape shape; Color color; Scalar border_width; Transform transform;
                       Index clip; RenderId node; Option<GradientPaint> gradient{};)),
              (ShapeShadow, (vui::Shape shape; Rect bounds; Scalar sigma; Color color;
                             Transform transform; Index clip; RenderId node; bool outer{};)),
              (BackdropBlur, (vui::Shape mask; Scalar sigma; Transform transform; Index clip; RenderId node;)),
              (BackdropEffect, (vui::Shape mask; vui::BackdropEffect effect; Transform transform; Index clip; RenderId node;)),
              (Effect, (EffectProgram program; EffectParams params; vui::Shape shape; Transform transform;
                        Index clip; RenderId node; Option<BackdropSampling> backdrop;
                        Vec<ResolvedEffectTexture> inputs;)),
              (Text, (TextLayout layout; Point origin; Color color; Transform transform; Index clip;
                      RenderId node; TextEffects effects{}; TextColors colors{}; Color tint{1, 1, 1, 1};
                      bool local_raster{};)),
              (Image, (ImageData data; Rect destination; Rect source; ImageSampling sampling;
                       Color tint; ImageEdges edges; bool clamp_source; Transform transform;
                       Index clip; RenderId node; ImageBlend blend{ImageBlend::SourceOver};
                       ImageRadialFill radial{}; Transform node_to_surface{}; bool snap_to_pixel{};)),
              (ResidentImage, (ImageResidentRef image; Serial ticket; Rect destination; Rect source;
                               ImageSampling sampling; Color tint; ImageEdges edges; bool clamp_source;
                               Transform transform; Index clip; RenderId node;
                               ImageBlend blend{ImageBlend::SourceOver}; ImageRadialFill radial{};
                               Transform node_to_surface{}; bool snap_to_pixel{};)),
              (External, (TextureFrame frame; Serial source_id; Rect destination; Rect source;
                          ImageSampling sampling; Transform transform; Index clip; RenderId node; Color tint{1, 1, 1, 1};
                          ImageBlend blend{ImageBlend::SourceOver};)),
              (Composite, (Index source_pass; Scalar opacity; Index clip; RenderId node;
                           LayerBlend blend{LayerBlend::Normal}; MaskMode mask{MaskMode::None};
                           Index mask_pass{no_clip}; Option<LayerFilter> filter{};
                           Option<Rect> region{}; Transform effect_transform{};
                           LayerColorSpace blend_space{LayerColorSpace::LinearRgb};
                           LayerColorSpace mask_space{LayerColorSpace::Srgb};)),
              (Path, (vui::Path path; Color color; PathFillRule rule; Transform transform;
                      Index clip; RenderId node; Option<PathStroke> stroke{}; Option<GradientPaint> gradient{};)),
              (LinearWave, (LinearWaveStroke stroke; Color color; Transform transform; Index clip; RenderId node;)))
};
auto image_raster_destination(Rect destination, Transform transform, Scalar scale_x, Scalar scale_y) -> Rect;
struct FramePass {
    Vec<FrameDraw> draws;
};
enum class FrameError { InvalidSurface,
                        InvalidTransform,
                        MissingNode,
                        Limit,
                        InvalidContent,
                        Busy,
                        ThreadUnsafe };
struct ContentSelection {
    Serial source_id {}, source_revision {};
    Option<TextureFrame> frame;
};

struct FrameContent {
    FrameIdentity frame;
    Serial source_id {};
    TextureFrame image;
    ScenePlacement placement;
    Transform local_to_surface;
    auto content_position(Point surface, ContentBounds bounds = ContentBounds::RequireInside) const -> Option<Point> {
        auto inverse = local_to_surface.inverse();
        return inverse ? placement.content_position(inverse->map(surface), bounds) : None<Point>();
    }
};

struct FrameImage {
    FrameIdentity frame;
    ImageData image;
    ImagePlacement placement;
    Transform local_to_surface;
    Transform node_to_surface;
    auto content_position(Point surface, ContentBounds bounds = ContentBounds::RequireInside) const -> Option<Point>;
};

enum class FrameContentCapture { None,
                                 Original };

struct RetainedLayerSource {
    RenderId node;
    Serial scene {}, revision {};
    Transform world;
    Point inherited_scroll;
    bool local_text_raster {};
    friend auto operator==(const RetainedLayerSource &, const RetainedLayerSource &) -> bool = default;
};

class FramePlanner;
class FramePlan {
    using Draws = detail::FrameVector<FrameDraw>;
    using Clips = detail::FrameVector<ClipInstance>;
    using Contents = detail::FrameVector<DisplayList>;

    struct LocalReplay {
        const Serial id;
        Draws draws;
        Clips clips;
        Contents contents;
        bool concurrent;
    };
    struct Instance {
        usize before;
        rstd::sync::Arc<LocalReplay> replay;
        FrameDrawPlacement placement;
    };
    struct Pass {
        Draws draws = detail::frame_vector<FrameDraw>();
        detail::FrameVector<Instance> instances = detail::frame_vector<Instance>();
        Option<RetainedLayerSource> retained_layer;
    };
    struct ContentInstance {
        usize before;
        Index pass;
        usize instance;
    };
    struct ContentSnapshot {
        Contents direct = detail::frame_vector<DisplayList>();
        detail::FrameVector<ContentInstance> instances = detail::frame_vector<ContentInstance>();
        rstd::sync::OnceLock<Contents> flattened;
    };
    using ContentBox = Box<ContentSnapshot, rstd::alloc::SharedAllocator>;
    struct Recording {
        Index surface_clip { no_clip };
        Clips clips = detail::frame_vector<ClipInstance>();
        Option<rstd::sync::Arc<Clips>> shared_clips;
        detail::FrameVector<Pass> passes = detail::frame_vector<Pass>();
        detail::FrameVector<ContentSelection> sources = detail::frame_vector<ContentSelection>();
        Option<ContentBox> content_snapshot;
        bool concurrent { true };

        auto all_clips() const -> slice<ClipInstance> {
            return shared_clips ? (*shared_clips)->as_slice() : clips.as_slice();
        }
    };
    struct Replacement {
        usize begin, end, preceding_instances;
        Draws draws;
    };
    using PassEdits = detail::PersistentIndex<Replacement, MemoryKind::FramePlan>;
    using Edits = detail::PersistentIndex<PassEdits, MemoryKind::FramePlan>;
    struct Data {
        FrameIdentity identity;
        SurfaceInfo surface;
        rstd::sync::Arc<Recording> recording;
        Edits edits;
        rstd::sync::OnceLock<detail::FrameVector<Draws>> absolute_draws;
        FramePlanningStats planning;

        Data(FrameIdentity id, SurfaceInfo target, rstd::sync::Arc<Recording> body, Edits changes,
             FramePlanningStats stats)
            : identity(id), surface(target), recording(rstd::move(body)), edits(rstd::move(changes)), planning(stats) {}
    };
    rstd::sync::Arc<Data> data_;
    FramePlan(FrameIdentity id, SurfaceInfo target, rstd::sync::Arc<Recording> body, Edits changes,
              FramePlanningStats stats)
        : data_(rstd::sync::Arc<Data>::make_in(memory_allocator(MemoryKind::FramePlan),
                                              id, target, rstd::move(body), rstd::move(changes), stats)) {}
    friend class FramePlanner;
    static auto draw_is_concurrent(const FrameDraw &draw) -> bool;

  public:
    FramePlan(const FramePlan &other) : data_(other.data_.clone()) {}
    auto operator=(const FramePlan &other) -> FramePlan & {
        if (this != &other)
            data_ = other.data_.clone();
        return *this;
    }
    FramePlan(FramePlan &&) = default;
    auto operator=(FramePlan &&) -> FramePlan & = default;
    // Only immutable draws are consumed remotely. The producer retains this plan until release.
    auto concurrent_rendering() const -> bool { return data_->recording->concurrent; }
    auto identity() const -> FrameIdentity { return data_->identity; }
    auto surface() const -> SurfaceInfo { return data_->surface; }
    // The clip on the final surface composite, when present.
    auto surface_clip() const -> Index { return data_->recording->surface_clip; }
    auto clips() const -> slice<ClipInstance> { return data_->recording->all_clips(); }
    auto pass_count() const -> usize { return data_->recording->passes.len(); }
    auto retained_layer(Index pass) const -> Option<RetainedLayerSource> {
        const auto &passes = data_->recording->passes;
        return usize(pass) < passes.len() ? passes[usize(pass)].retained_layer : None<RetainedLayerSource>();
    }
    // Visits borrowed non-empty draw blocks in paint order. Direct blocks have ID zero and no local clips.
    // Retained IDs identify immutable replays whose draws and clips are local to the supplied placement.
    template <class F>
    auto for_each_draw_block(Index pass, F &&visit) const {
        const auto &items = data_->recording->passes[usize(pass)];
        const auto draws = items.draws.as_slice();
        const FrameDrawPlacement direct {};
        using VisitResult = decltype(visit(slice<FrameDraw> {}, direct, Serial {}, slice<ClipInstance> {}));
        usize first {}, instance_index {};
        const auto emit_draws = [&](usize end) -> VisitResult {
            if (first == end)
                return Ok(empty {});
            auto block = draws.subslice(first, end - first);
            first = end;
            return visit(block, direct, Serial {}, slice<ClipInstance> {});
        };
        const auto emit_until = [&](usize end, usize instances) -> VisitResult {
            for (; instance_index < instances; ++instance_index) {
                const auto &instance = items.instances[instance_index];
                const auto &replay = *instance.replay;
                if (replay.draws.is_empty())
                    continue;
                if (auto result = emit_draws(instance.before); result.is_err())
                    return result;
                if (auto result = visit(replay.draws.as_slice(), instance.placement, Serial(replay.id), replay.clips.as_slice()); result.is_err())
                    return result;
            }
            return emit_draws(end);
        };
        if (const auto *edits = data_->edits.get(pass)) {
            auto result = edits->for_each([&](const Replacement &edit) -> VisitResult {
                if (auto unchanged = emit_until(edit.begin, edit.preceding_instances); unchanged.is_err())
                    return unchanged;
                first = edit.end;
                return edit.draws.is_empty() ? VisitResult(Ok(empty {}))
                                             : visit(edit.draws.as_slice(), direct, Serial {}, slice<ClipInstance> {});
            });
            if (result.is_err())
                return result;
        }
        return emit_until(draws.len(), items.instances.len());
    }
    // Visits borrowed draws in paint order, with the placement needed to consume each one.
    template <class F>
    auto for_each_draw(Index pass, F &&visit) const {
        return for_each_draw_block(pass, [&](slice<FrameDraw> draws, const FrameDrawPlacement &placement, Serial, slice<ClipInstance>) {
            using VisitResult = decltype(visit(draws[usize()], placement));
            for (const auto &draw : draws) {
                auto result = visit(draw, placement);
                if (result.is_err())
                    return result;
            }
            return VisitResult(Ok(empty {}));
        });
    }
    auto draws(Index pass) const -> slice<FrameDraw>;
    // None means capture was disabled; an enabled snapshot may be empty.
    auto contents() const -> Option<slice<DisplayList>>;
    auto planning_stats() const -> FramePlanningStats { return data_->planning; }
    auto sources() const -> slice<ContentSelection> { return data_->recording->sources.as_slice(); }
    // Logical top-left bounds for scene damage. The caller supplies the actual baseline and an unchanged raster target.
    auto damage_from(const FramePlan &previous) const -> FrameDamage;
    auto image(RenderId node, Serial image_id) const -> Result<Option<FrameImage>, FrameError>;
    auto content(RenderId node, Serial source_id) const -> Result<Option<FrameContent>, FrameError> {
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
};

class FramePlanner {
    struct Placement {
        Transform transform;
        Point scroll;
        bool animated {};
    };
    struct State {
        Transform transform;
        Index clip;
        bool masking {};
    };
    struct Saved {
        State state;
        FrameClipCoverage coverage;
        Index target;
        Option<LayerPaint> paint;
        Index source { no_clip };
        Index mask { no_clip };
        Option<Index> layer_clip;
    };
    struct Output : FramePlan::Recording {
        SurfaceInfo surface;
        FramePlanningStats planning;
    };
    Output output_;
    Option<Index> depth_limit_;
    bool retain_local_subtrees_ {};
    FrameContentCapture capture_;
    bool measure_ {};
    FrameClipCulling culling_;
    Point pixel_scale_;
    struct Retained {
        Serial generation, revision, used;
        Option<rstd::sync::Arc<FramePlan::LocalReplay>> replay;
    };
    detail::PlannerMap<Retained> retained_ = detail::PlannerMap<Retained>::make_in(memory_allocator(MemoryKind::FramePlanner));
    Serial retained_scene_ {}, retained_session_ {}, epoch_ {};
    struct ClipRunKey {
        Serial replay;
        Point translation;
        Index inherited, base;
        friend auto operator==(const ClipRunKey &, const ClipRunKey &) -> bool = default;
    };
    struct ClipRun {
        ClipRunKey key;
        slice<ClipInstance> clips;
    };
    struct CachedClips {
        SurfaceInfo surface;
        detail::FrameVector<ClipRunKey> runs;
        rstd::sync::Arc<FramePlan::Clips> clips;
    };
    detail::FrameVector<ClipRun> clip_runs_ = detail::frame_vector<ClipRun>(MemoryKind::FramePlanner);
    usize retained_clip_count_ {};
    Option<CachedClips> cached_clips_;

    struct PatchSite {
        RenderId node;
        Placement parent;
        FrameClipCoverage coverage;
        Index inherited_clip, depth, pass;
        usize begin, end, preceding_instances, clip_begin, clip_end;
    };
    struct Incremental {
        rstd::sync::Arc<FramePlan::Recording> recording;
        FramePlan::Edits edits;
        Serial scene, session, revision;
        SurfaceInfo surface;
        FrameClipPolicy policy;
        FrameClipCulling culling;
    };
    detail::PlannerMap<PatchSite> patch_sites_ = detail::PlannerMap<PatchSite>::make_in(memory_allocator(MemoryKind::FramePlanner));
    Option<Incremental> incremental_;
    bool record_patch_sites_ {};
    usize clip_offset_ {};

    void begin_replay(const RenderScene &scene);
    static auto valid_overlay(slice<FrameDraw>) -> bool;
    static auto can_modulate_opacity(slice<DrawOp>) -> bool;
    auto try_retain(const RenderScene &scene, RenderScene::NodeView read, Placement placement, Index inherited_clip,
                    FrameClipCoverage scope, Index destination, Index depth) -> bool;
    auto try_incremental(const RenderScene &, FrameIdentity, const SurfaceInfo &, FrameClipPolicy, FrameClipCulling)
        -> Option<FramePlan>;
    auto clip_count() const -> usize { return clip_offset_ + output_.clips.len() + retained_clip_count_; }
    auto clips_match(const CachedClips &cached) const -> bool;
    void finish_clips();
    auto place_children(Placement parent, const RenderProperties &properties) const -> Placement;

    auto push_pass() -> Index {
        const auto id = static_cast<Index>(output_.passes.len().to_primitive());
        output_.passes.push(FramePlan::Pass {});
        return id;
    }

    auto select(const ContentSource &source) -> const ContentSelection & {
        for (const auto &selected : output_.sources)
            if (selected.source_id == source.id())
                return selected;
        output_.sources.push(ContentSelection { source.id(), source.revision(), source.latest() });
        return output_.sources[output_.sources.len() - usize(1)];
    }
    auto resolve_effect_inputs(slice<EffectTexture> inputs) -> Option<Vec<ResolvedEffectTexture>>;

    auto clip(Shape value, Transform transform, Index parent) -> Index {
        const auto id = Index(clip_count().to_primitive());
        output_.clips.push({ value, transform, parent });
        return id;
    }
    auto clip(const PathClip &value, Transform transform, Index parent) -> Index {
        const auto id = Index(clip_count().to_primitive());
        output_.clips.push({ Shape::rectangle(value.bounds()), transform, parent, None(), Some(PathClip(value)) });
        return id;
    }
    auto clip(Clip value, Transform transform, Index parent, FrameClipCoverage &scope) -> Index {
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
    auto append(const RenderScene &scene, RenderScene::NodeView read, Placement parent, Index inherited_clip,
                FrameClipCoverage scope, Index destination, Index depth, bool retain = false) -> Option<FrameError> {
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
        if (isolated)
            target = push_pass();
        // An isolated group applies its inherited mask once at composition.
        auto base_clip = isolated ? no_clip : node_clip;
        if (isolated)
            scope = culling_.surface;
        const bool patchable = record_patch_sites_ && patch_sites_.len() < usize(4096) &&
                               node->children.values().is_empty() && read.replay().local;
        const auto draw_begin = patchable ? output_.passes[usize(target)].draws.len() : usize();
        State state { world, base_clip };
        auto stack = detail::frame_vector<Saved>(MemoryKind::FramePlanner);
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
                for (auto child : node->children.values()) {
                    auto error = append(scene, scene.read_node(child), child_space, state.clip, scope, target, depth + 1, retain || (retain_local_subtrees_ && node->properties.retain_children));
                    if (error.is_some())
                        return error;
                }
            }
        }
        if (isolated) {
            output_.passes[usize(destination)].draws.push(
                FrameDraw::Composite(target, opacity, node_clip, id));
            if (!read.has_frame_queries() && usize(target) + usize(1) == output_.passes.len())
                output_.passes[usize(target)].retained_layer =
                    Some(RetainedLayerSource { id, scene.replay_identity(), read.layer_revision(), world,
                                               parent.scroll, animated });
        }
        if (patchable) {
            const auto &pass = output_.passes[usize(target)];
            if (draw_begin < pass.draws.len() && draw_begin < usize(~Index {}))
                (void)patch_sites_.insert(id.slot, PatchSite { id, parent, inherited_coverage,
                    inherited_clip, depth, target, draw_begin, pass.draws.len(), pass.instances.len(),
                    clip_offset_ + clips_begin + retained_clip_count_, clip_count() });
        }
        return None();
    }

  public:
    explicit FramePlanner(Option<Index> depth_limit = {}, bool retain_local_subtrees = false,
                          FrameContentCapture capture = FrameContentCapture::None)
        : depth_limit_(depth_limit), retain_local_subtrees_(retain_local_subtrees), capture_(capture) {}
    explicit FramePlanner(Index depth_limit, bool retain_local_subtrees = false,
                          FrameContentCapture capture = FrameContentCapture::None)
        : FramePlanner(Some(Index(depth_limit)), retain_local_subtrees, capture) {}
    void enable_timings() { measure_ = true; }
    void clear_retained() {
        retained_.clear();
        cached_clips_ = None();
        incremental_ = None();
        patch_sites_.clear();
    }
    auto build(const RenderScene &scene, SurfaceInfo surface, Serial frame_id, FrameClipPolicy clip_policy = {},
               Vec<FrameDraw> overlay = {})
        -> Result<FramePlan, FrameError> {
        if (!surface.valid())
            return Err(FrameError::InvalidSurface);
        if (!overlay.is_empty() && !valid_overlay(overlay.as_slice()))
            return Err(FrameError::InvalidContent);
        const FrameIdentity identity { frame_id, scene.session(), scene.revision(), scene.ui_revision(), surface.generation };
        const auto culling = clip_policy ? clip_policy(surface) : FrameClipCulling {};
        if (overlay.is_empty())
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
        record_patch_sites_ = retain_local_subtrees_ && capture_ == FrameContentCapture::None && overlay.is_empty();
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
        for (auto &draw : overlay)
            output_.passes[usize(destination)].draws.push(rstd::move(draw));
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
            memory_allocator(MemoryKind::FramePlan), rstd::move(static_cast<FramePlan::Recording &>(output_)));
        if (record_patch_sites_ && !patch_sites_.is_empty() && recording->sources.is_empty() && recording->concurrent)
            incremental_ = Some(Incremental { recording.clone(), {}, scene.replay_identity(), identity.scene_session,
                                              identity.scene_revision, surface, clip_policy, culling });
        else
            patch_sites_.clear();
        total.pause();
        return Ok(FramePlan(identity, surface, rstd::move(recording), {}, output_.planning));
    }
};
} // namespace vui
