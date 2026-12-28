export module vui:frame.types;
import :diagnostics;
import :types;
import :memory;
import :content.source;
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
using vecdraw::no_clip;
using vecdraw::FrameIdentity;
using vecdraw::SurfaceShadow;
using vecdraw::SurfacePresentation;
using vecdraw::SurfaceInfo;
using vecdraw::FrameDamageKind;
using vecdraw::FrameDamageReason;
using vecdraw::FrameDamage;
using vecdraw::damage_reason_label;
using vecdraw::FrameClipCoverage;
using vecdraw::ClipInstance;
using vecdraw::FrameClipCulling;
using vecdraw::FrameClipPolicy;
using vecdraw::FrameDrawPlacement;
using vecdraw::FramePlanningStats;
using vecdraw::ResolvedEffectTextureSource;
using vecdraw::ResolvedEffectTexture;
using vecdraw::FrameDraw;
using vecdraw::image_raster_destination;
using vecdraw::FramePass;
using vecdraw::FrameError;
using vecdraw::RetainedLayerSource;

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

class FramePlanner;
class FramePlan : public vecdraw::Frame {
    friend class FramePlanner;
    using Contents = detail::FrameVector<DisplayList>;
    struct ContentInstance {
        usize before;
        rstd::sync::Arc<Contents> contents;
    };
    struct ContentSnapshot {
        Contents direct = detail::frame_vector<DisplayList>();
        detail::FrameVector<ContentInstance> instances = detail::frame_vector<ContentInstance>();
        rstd::sync::OnceLock<Contents> flattened;
    };
    using ContentBox = rstd::sync::Arc<ContentSnapshot>;
    Option<ContentBox> snapshot_;

    FramePlan(FrameIdentity id, SurfaceInfo target, rstd::sync::Arc<Blocks> body, Edits changes,
              FramePlanningStats stats, Option<ContentBox> snapshot = None())
        : Frame(id, target, rstd::move(body), rstd::move(changes), stats), snapshot_(rstd::move(snapshot)) {}

  public:
    explicit FramePlan(vecdraw::Frame frame) : Frame(rstd::move(frame)) {}
    FramePlan(const FramePlan &other) : Frame(other) {
        if (other.snapshot_)
            snapshot_ = Some(other.snapshot_->clone());
    }
    auto operator=(const FramePlan &other) -> FramePlan & {
        if (this != &other)
            *this = FramePlan(other);
        return *this;
    }
    FramePlan(FramePlan &&) = default;
    auto operator=(FramePlan &&) -> FramePlan & = default;
    auto contents() const -> Option<slice<DisplayList>>;
    auto image(RenderId node, Serial image_id) const -> Result<Option<FrameImage>, FrameError>;
    auto content(RenderId node, Serial source_id) const -> Result<Option<FrameContent>, FrameError>;
};

class FramePlanner : private vecdraw::FrameBuilder {
    struct Placement {
        Transform transform;
        Point scroll;
        bool animated {};
    };
    Option<FramePlan::ContentBox> snapshot_;
    auto snapshot() -> FramePlan::ContentSnapshot & { return **snapshot_->get_mut(); }
    Option<Index> depth_limit_;
    bool retain_local_subtrees_ {};
    FrameContentCapture capture_;
    bool measure_ {};
    Point pixel_scale_;
    struct Retained {
        Serial generation, revision, used;
        Option<rstd::sync::Arc<FramePlan::LocalReplay>> replay;
        Option<rstd::sync::Arc<FramePlan::Contents>> contents;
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
    Option<CachedClips> cached_clips_;

    struct PatchSite {
        RenderId node;
        Placement parent;
        FrameClipCoverage coverage;
        Index inherited_clip, depth, pass;
        usize begin, end, preceding_instances, clip_begin, clip_end;
    };
    struct Incremental {
        rstd::sync::Arc<FramePlan::Blocks> recording;
        FramePlan::Edits edits;
        Serial scene, session, revision;
        SurfaceInfo surface;
        FrameClipPolicy policy;
        FrameClipCulling culling;
    };
    detail::PlannerMap<PatchSite> patch_sites_ = detail::PlannerMap<PatchSite>::make_in(memory_allocator(MemoryKind::FramePlanner));
    Option<Incremental> incremental_;
    bool record_patch_sites_ {};

    void begin_replay(const RenderScene &scene);
    static auto valid_overlay(slice<FrameDraw>) -> bool;
    static auto can_modulate_opacity(slice<DrawOp>) -> bool;
    auto try_retain(const RenderScene &scene, RenderScene::NodeView read, Placement placement, Index inherited_clip,
                    FrameClipCoverage scope, Index destination, Index depth) -> bool;
    auto try_incremental(const RenderScene &, FrameIdentity, const SurfaceInfo &, FrameClipPolicy, FrameClipCulling)
        -> Option<FramePlan>;
    auto clips_match(const CachedClips &cached) const -> bool;
    void finish_clips();
    auto place_children(Placement parent, const RenderProperties &properties) const -> Placement;

    auto layer_raster_transform(const RenderScene &, RenderScene::NodeView, Index depth, bool animated) const
        -> Option<Transform>;

    auto select(const ContentSource &source) -> const ContentSelection &;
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
    FramePlanner(FramePlanner &&) = default;
    auto operator=(FramePlanner &&) -> FramePlanner & = default;
    ~FramePlanner();
    void enable_timings() { measure_ = true; }
    void clear_retained();
    auto build(const RenderScene &scene, SurfaceInfo surface, Serial frame_id, FrameClipPolicy clip_policy = {},
               Vec<FrameDraw> overlay = {})
        -> Result<FramePlan, FrameError>;
};
} // namespace vui
