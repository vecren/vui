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
    auto valid() const -> bool;
    auto insets() const -> Insets;
};
struct SurfacePresentation {
    PixelSize extent;
    Index content_x {}, content_y {};
    Insets insets;
    Option<SurfaceShadow> shadow;
    friend auto operator==(const SurfacePresentation &, const SurfacePresentation &) -> bool = default;
    auto valid(PixelSize content) const -> bool;
};
struct SurfaceInfo {
    Size logical_size;
    Scalar scale { 1 };
    Serial generation { 1 };
    Option<PixelSize> pixel_size;
    CornerRadii corners;
    Option<SurfacePresentation> presentation;
    friend auto operator==(const SurfaceInfo &, const SurfaceInfo &) -> bool = default;
    auto raster_size() const -> Size;
    auto valid() const -> bool;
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
    auto empty() const -> bool { return left >= right || top >= bottom; }
    auto intersect(FrameClipBounds other) const -> FrameClipBounds {
        return { rstd::cmp::max(left, other.left), rstd::cmp::max(top, other.top),
                 rstd::cmp::min(right, other.right), rstd::cmp::min(bottom, other.bottom) };
    }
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

    auto map_transform(Transform local) const -> Transform;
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
                           LayerColorSpace mask_space{LayerColorSpace::Srgb}; Transform source_to_parent{};)),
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
        Index scene_pass {};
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
             FramePlanningStats stats);
    };
    rstd::sync::Arc<Data> data_;
    FramePlan(FrameIdentity id, SurfaceInfo target, rstd::sync::Arc<Recording> body, Edits changes,
              FramePlanningStats stats);
    friend class FramePlanner;
    static auto draw_is_concurrent(const FrameDraw &draw) -> bool;

  public:
    FramePlan(const FramePlan &other);
    auto operator=(const FramePlan &other) -> FramePlan &;
    FramePlan(FramePlan &&) = default;
    auto operator=(FramePlan &&) -> FramePlan & = default;
    // Only immutable draws are consumed remotely. The producer retains this plan until release.
    auto concurrent_rendering() const -> bool { return data_->recording->concurrent; }
    auto identity() const -> FrameIdentity { return data_->identity; }
    auto surface() const -> SurfaceInfo { return data_->surface; }
    // The clip on the final surface composite, when present.
    auto surface_clip() const -> Index { return data_->recording->surface_clip; }
    // Backends applying the surface clip during presentation start at this pass.
    auto scene_pass() const -> Index { return data_->recording->scene_pass; }
    auto clips() const -> slice<ClipInstance> { return data_->recording->all_clips(); }
    auto pass_count() const -> usize { return data_->recording->passes.len(); }
    auto retained_layer(Index pass) const -> Option<RetainedLayerSource>;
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
    auto content(RenderId node, Serial source_id) const -> Result<Option<FrameContent>, FrameError>;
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
    using SaveStack = rstd::vec::SmallVec<Saved, 4, rstd::alloc::SharedAllocator>;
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

    auto layer_raster_transform(const RenderScene &, RenderScene::NodeView, Index depth, bool animated) const
        -> Option<Transform>;
    auto push_pass() -> Index;

    auto select(const ContentSource &source) -> const ContentSelection &;
    auto resolve_effect_inputs(slice<EffectTexture> inputs) -> Option<Vec<ResolvedEffectTexture>>;

    auto clip(Shape value, Transform transform, Index parent) -> Index;
    auto clip(const PathClip &value, Transform transform, Index parent) -> Index;
    auto clip(Clip value, Transform transform, Index parent, FrameClipCoverage &scope) -> Index;
    auto append(const RenderScene &scene, RenderScene::NodeView read, Placement parent, Index inherited_clip,
                FrameClipCoverage scope, Index destination, Index depth) -> Option<FrameError>;
    auto append_node(SaveStack &stack, const RenderScene &scene, RenderScene::NodeView read, Placement parent,
                     Index inherited_clip, FrameClipCoverage scope, Index destination, Index depth, bool retain)
        -> Option<FrameError>;

    friend class UiSession;
    auto build_with_overlays(const RenderScene &, SurfaceInfo, Serial, FrameClipPolicy, mut_ref<FrameDraw[]>,
                             mut_ref<FrameDraw[]>) -> Result<FramePlan, FrameError>;

  public:
    explicit FramePlanner(Option<Index> depth_limit = {}, bool retain_local_subtrees = false,
                          FrameContentCapture capture = FrameContentCapture::None);
    explicit FramePlanner(Index depth_limit, bool retain_local_subtrees = false,
                          FrameContentCapture capture = FrameContentCapture::None);
    void enable_timings() { measure_ = true; }
    void clear_retained();
    auto build(const RenderScene &scene, SurfaceInfo surface, Serial frame_id, FrameClipPolicy clip_policy = {},
               Vec<FrameDraw> overlay = {})
        -> Result<FramePlan, FrameError>;
};
} // namespace vui
