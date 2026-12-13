module;
#include <rstd/macro.hpp>
module vui.render;
import rstd;
import licolor;
import vrento;
import :atlas;
import :images;
import :frame_resources;
import :gradient;
import :memory;
import :path_mesh;
import :path_clip_mesh;
import :presentation_timing;
import :timestamps;
import :visibility;
import :effects.backdrop_blur;
import :shaders;

using namespace rstd::prelude;
using namespace rstd::literals;
using namespace vui::gpu::detail;
using rstd::sync::Arc;
using rstd::sync::Mutex;

namespace vui::gpu {
namespace rg = ::vrento::vulkan;
namespace vk = ::vrento::vulkan;
namespace tex = ::vrento::texture;

auto Error::session(vrento::vulkan::DeviceSessionError cause) -> Error {
    Stage stage { Stage::State };
    switch (cause.stage) {
    case vrento::vulkan::DeviceSessionStage::Invalid:
        stage = Stage::State;
        break;
    case vrento::vulkan::DeviceSessionStage::Instance:
        stage = Stage::Instance;
        break;
    case vrento::vulkan::DeviceSessionStage::Surface:
        stage = Stage::Surface;
        break;
    case vrento::vulkan::DeviceSessionStage::Device:
        stage = Stage::Device;
        break;
    case vrento::vulkan::DeviceSessionStage::Lost:
        stage = Stage::Lost;
        break;
    }
    Error result { stage, cause.result };
    if (cause.cause)
        result.backend = Some(vrento::ErrorDiagnostic::capture(*cause.cause));
    return result;
}

auto Error::graph(vrento::vulkan::GraphExecutionError cause) -> Error {
    Error result { Stage::Graph, cause.native_result() };
    auto texture = cause.texture_error();
    if (texture)
        result.content = Some(vrento::texture::ErrorSnapshot::capture(**texture));
    result.graph_error = Some(vrento::vulkan::GraphExecutionErrorSnapshot::capture(cause));
    return result;
}

auto Error::graph(vrento::fg::Error cause) -> Error {
    return graph(vrento::vulkan::GraphExecutionError { vrento::vulkan::GraphExecutionStage::Graph, cause.pass, cause.resource, vrento::vulkan::GraphExecutionCause::Graph(cause) });
}

auto Error::resource(Stage stage, vrento::resource::ResourceError cause) -> Error {
    auto result =
        graph(vrento::vulkan::GraphExecutionError { vrento::vulkan::GraphExecutionStage::Prepare,
                                                    {},
                                                    {},
                                                    vrento::vulkan::GraphExecutionCause::Resource(rstd::move(cause)) });
    result.stage = stage;
    return result;
}
namespace {
using CpuSample = vui::CpuTimer;
using GraphScratchArena = ::alloc::BumpArena<rstd::alloc::SharedHeap::SpanAllocator>;
using GraphScratchAllocator = ::alloc::ArenaAllocator<rstd::alloc::SharedHeap::SpanAllocator>;
template <class T>
using GraphScratchVector = Vec<T, GraphScratchAllocator>;

enum class DrawKind {
    Shape,
    Composite,
    Glyph,
    ColorGlyph,
    Image,
    External,
    Path,
    BackdropFilter,
    BackdropComposite,
    Effect,
    EffectOver,
    EffectReplace,
    LayerMask,
    LayerBlend,
    LayerFilter
};
static_assert(unsigned(LayerBlend::Normal) == 0 && unsigned(LayerBlend::PlusLighter) == 16);
static_assert(unsigned(MaskMode::Alpha) == 1 && unsigned(MaskMode::Luminance) == 2);
static_assert(unsigned(FilterKind::Blur) == 0 && unsigned(FilterKind::Merge) == 6);
static_assert(unsigned(FilterComposite::Over) == 0 && unsigned(FilterComposite::Arithmetic) == 5);
auto pipeline_kind(DrawKind kind) -> DrawKind { return kind == DrawKind::External ? DrawKind::Image : kind; }
auto is_glyph(DrawKind kind) -> bool { return kind == DrawKind::Glyph || kind == DrawKind::ColorGlyph; }
auto paints_geometry(DrawKind kind) -> bool { return kind == DrawKind::Shape || kind == DrawKind::Path; }
constexpr float linear_wave_shape = 3;
auto samples_texture(DrawKind kind) -> bool { return !paints_geometry(kind); }
auto layer_composite(DrawKind kind) -> bool { return kind == DrawKind::LayerMask || kind == DrawKind::LayerBlend; }
auto effect_composite(DrawKind kind) -> bool { return kind == DrawKind::EffectOver || kind == DrawKind::EffectReplace; }
auto uses_pass_texture(DrawKind kind) -> bool {
    return kind == DrawKind::Composite || kind == DrawKind::BackdropFilter || kind == DrawKind::BackdropComposite ||
           layer_composite(kind) || kind == DrawKind::LayerFilter || effect_composite(kind);
}
struct MeshSpan {
    Index first {}, count {}, instance {};
};
enum class MeshMode { Direct,
                      NonZero,
                      EvenOdd };
struct PaintItem {
    DrawData data {};
    DrawKind kind { DrawKind::Shape };
    Index clip { no_clip }, source_target {}, resource_index {};
    Serial image_id {};
    Index source_version {}, original_target { no_clip }, original_version { 1 }, mask_target { no_clip }, mask_version {};
    Index batch_count { 1 };
    Scalar sigma {};
    ImageSampling sampling { ImageSampling::Linear };
    ImageBlend blend { ImageBlend::SourceOver };
    bool gradient {}, resident_only {}, retain_image {};
    VkSampler sampler {};
    MeshSpan mesh {};
    MeshMode mesh_mode {};
    Index path_clip { no_clip };
};
struct DrawSegment {
    Index target {}, version {};
    rg::AttachmentLoad load { rg::AttachmentLoad::Clear };
    bool effects {};
    bool layers {};
    Option<VkRect2D> damage;
    usize list {};
    Index first {};
};
struct DrawSources {
    static constexpr Index none = vrento::fg::invalid_index;
    Index primary { none }, original { none }, mask { none };
};
struct alignas(16) EffectMapping {
    float row0[4] {}, row1[4] {};
};
struct alignas(16) EffectGeometry {
    float output[4] {};
    struct Input {
        EffectMapping uv;
        float bounds[4] {}, extent[4] {};
    } inputs[max_effect_inputs];
    static auto size(EffectLayout layout) -> Index { return sizeof(output) + sizeof(Input) * layout.input_capacity(); }
};
static_assert(sizeof(EffectMapping) == 32 && sizeof(EffectGeometry::Input) == 64 && sizeof(EffectGeometry) == 528);
struct EffectInput {
    DrawKind kind { DrawKind::Image };
    Index index {}, version {};
    ImageSampling sampling { ImageSampling::Linear };
    Serial image_id {};
    bool retain_image {};
};
struct EffectPacket {
    EffectMapping roi;
    EffectInput inputs[max_effect_inputs];
    Index count {};
    Serial geometry_offset {}, params_offset {};
    Index geometry_size {}, params_size {};
    rstd::sync::Arc<vrento::resource_registry::PipelineResourceEntry> pipeline, composite;
};
struct PassDrawSources {
    Index sampled_count {};
    MemoryVector<DrawSources> draws = frame_vector<DrawSources>();
    Index effect[max_effect_inputs] {};
};
struct SampledSlot {
    vrento::fg::ResourceVersion version;
    vk::GraphBindingSlot binding;
};
struct FrameSamples {
    using Layout = rstd::sync::Arc<MemoryVector<SampledSlot>>;
    Option<Layout> slots;
    Option<MemoryVector<VkImageView>> views;

    auto resolve(rg::PassId pass, const vk::GraphBindings &bindings, DrawStats &stats)
        -> Result<empty, vk::GraphExecutionError> {
        if (views)
            return Ok(empty {});
        if (!slots)
            return Err(vk::GraphExecutionError { vk::GraphExecutionStage::Prepare, pass });
        auto native = frame_vector<VkImageView>();
        native.reserve((*slots)->len());
        for (const auto &slot : **slots) {
            auto bound = bindings.resolve(slot.binding);
            auto texture = bound ? (*bound)->Texture() : None<tex::TextureViewRef>();
            if (!texture)
                return Err(vk::GraphExecutionError { vk::GraphExecutionStage::Prepare, pass, slot.version.resource });
            auto view = rstd_try(vk::native_view(*texture),
                                 Err(vk::GraphExecutionError { vk::GraphExecutionStage::Prepare, pass, slot.version.resource, vk::GraphExecutionCause::Texture(rstd::move(_e)) }));
            native.push(VkImageView(view));
        }
        stats.sampled_views_resolved += native.len().to_primitive();
        views = Some(rstd::move(native));
        return Ok(empty {});
    }
};
struct SampleUse {
    rg::PassId pass;
    Index ordinal {};
};
template <class A>
class SampleMask {
    static constexpr Index word_bits = 64;
    Vec<rstd::uint64_t, A> words_;

  public:
    SampleMask(usize count, A allocator) : words_(rstd::move(allocator)) {
        words_.resize(usize((count.to_primitive() + word_bits - 1) / word_bits), 0);
    }
    void clear() {
        for (auto &word : words_)
            word = 0;
    }
    void set(Index index) { words_[usize(index / word_bits)] |= rstd::uint64_t { 1 } << (index % word_bits); }
    auto visit(auto visit_slot) const -> Result<empty, Error> {
        Index base {};
        for (auto word : words_) {
            for (; word; word &= word - 1)
                rstd_try(visit_slot(base + rstd::u64(word).trailing_zeros().to_primitive()));
            base += word_bits;
        }
        return Ok(empty {});
    }
};
struct SampleBinding {
    DrawKind kind;
    Index cache_index;
    rstd::sync::Arc<SampledImage> gpu;
    ImageVector<tex::TextureUpload> uploads;
    rg::ResourceId texture;
    Index ordinal {};
    Serial image_id {};
    bool retain_image {};
};
struct ExternalBinding {
    TextureFrame frame;
    tex::TextureViewRef view;
    rg::ResourceId texture;
    Index ordinal {};
};
struct OwnedFrame;
struct UiFrameData;
struct FrameGpuPreparation;
struct ClipScissors {
    VkRect2D full;
    MemoryVector<VkRect2D> rects = frame_vector<VkRect2D>();
};
struct RasterViewport {
    float x {}, y {}, width {}, height {};
};
constexpr auto raster_stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
struct PrepareContext {
    const UiFrameData &frame;
    const vk::Device &device;
    FrameGpuPreparation &preparation;
    DrawStats &stats;
    vvk::DescriptorSetKey layout;
    VkSampler sampler, glyph_sampler;
    const ClipScissors *scissors {};
    vvk::DescriptorSetKey effect_layout {};
};
struct RecordContext {
    const vvk::DeviceDispatch &dispatch;
    VkPipelineLayout layout;
    VkPipeline shape, composite, glyph, image, additive, additive_rgb, plus, path;
    VkPipeline backdrop_filter {}, backdrop_composite {};
    VkPipelineLayout effect_layout {};
    VkPipeline layer_mask {}, layer_blend {}, layer_filter {};
    Option<VkRect2D> scissor_area;
    VkRect2D render_area {};
    RasterViewport viewport {};
    Option<VkRect2D> damage;
    VkPipeline color_glyph {};
    VkPipeline stencil_clip {}, stencil_nonzero {}, stencil_evenodd {}, stencil_cover {};
};
struct PreparedDraw {
    VkDescriptorSet descriptor {};
    DrawKind kind;
    Index first {}, count { 1 };
    ImageBlend blend { ImageBlend::SourceOver };
    VkRect2D scissor {};
    Index effect { no_clip };
    MeshSpan mesh {};
    MeshMode mesh_mode {};
    Index path_clip { no_clip };
};
struct DrawDescriptorKey {
    VkDescriptorSetLayout layout {};
    VkImageView source {}, original {}, mask {};
    VkSampler sampler {}, original_sampler {};
    bool gradient {};

    auto hash() const noexcept -> u64 {
        rstd::uint64_t value = 14695981039346656037ULL;
        const auto mix = [&](auto handle) {
            rstd::uint64_t bits;
            if constexpr (rstd::mtp::is_ptr<decltype(handle)>)
                bits = reinterpret_cast<rstd::uintptr_t>(handle);
            else
                bits = static_cast<rstd::uint64_t>(handle);
            value = (value ^ bits) * 1099511628211ULL;
        };
        mix(layout);
        mix(source);
        mix(original);
        mix(mask);
        mix(sampler);
        mix(original_sampler);
        mix(gradient);
        return u64(value ^ (value >> 32));
    }
    friend auto operator==(const DrawDescriptorKey &, const DrawDescriptorKey &) -> bool = default;
};
struct CachedDrawDescriptor {
    DrawDescriptorKey key;
    u64 hash;
    VkDescriptorSet set;
};
struct FrameGpuPreparation {
    FrameSamples samples;
    Option<vk::TransientDescriptorBatch> descriptor_batch;
    vvk::DescriptorAllocationCounts descriptor_allocations {};
    RenderTable<CachedDrawDescriptor> descriptors { memory_allocator(MemoryKind::RenderFrame) };
    CpuTiming draw_prepare, descriptor_prepare;
    Option<tex::SubmissionReceipt> receipt;
};
struct FrameGpu {
    vk::DeviceSession session;
    Arc<Mutex<FrameResources>> resources;
    rstd::sync::atomic::Atomic<bool> recyclable { true };
    MemoryVector<Target> targets = frame_vector<Target>();
    MemoryVector<Option<MeshSpan>> clip_meshes = frame_vector<Option<MeshSpan>>();
    ImageVector<tex::SamplerRef> image_samplers { image_allocator(ImageMemoryKind::Control) };
    FrameBuffer clips, instances, path_data, gradient_data, effect_uniforms, readback;
    MemoryVector<EffectPacket> effects = frame_vector<EffectPacket>();
    Mutex<FrameGpuPreparation> preparation;
    FrameGpu(vk::DeviceSession owner, Arc<Mutex<FrameResources>> cache)
        : session(rstd::move(owner)), resources(rstd::move(cache)) {}
    ~FrameGpu() {
        auto reuse = recyclable.load(rstd::sync::atomic::Ordering::Relaxed) && !session.lost();
        {
            auto state = preparation.lock().unwrap();
            reuse &= !state->receipt || !state->receipt->uncertain();
        }
        auto pool = resources->lock().unwrap();
        for (auto &target : targets)
            pool->release(rstd::move(target), reuse);
        pool->release(rstd::move(clips), reuse);
        pool->release(rstd::move(instances), reuse);
        pool->release(rstd::move(path_data), reuse);
        pool->release(rstd::move(gradient_data), reuse);
        pool->release(rstd::move(effect_uniforms), reuse);
        pool->release(rstd::move(readback), reuse);
    }
};
struct FrameFence {
    vk::DeviceSession session;
    vvk::Fence value;
    explicit FrameFence(vk::DeviceSession owner) : session(rstd::move(owner)) {}
};
struct UiExecutor {
    MemoryVector<PreparedDraw> draws = frame_vector<PreparedDraw>();
    auto prepare(rg::PassId, slice<Index>, const vk::GraphBindings &, PrepareContext &)
        -> Result<empty, vk::GraphExecutionError>;
    auto record(VkCommandBuffer, const RecordContext &, const FrameGpu &, DrawStats &) const
        -> Result<empty, vk::GraphExecutionError>;
};
struct FrameOutput {
    rstd::sync::Arc<FrameFence> fence;
    vvk::Fence acquire_fence;
    vvk::Semaphore acquire_semaphore;
    Option<vrento::resource_registry::PipelineResourceResult> presentation_pipeline;
    VkDescriptorSet presentation_descriptor {};
    Index presentation_instance {};
    VkOffset2D content_offset {};
    bool window_shadow {};
    Index image_index {};
    bool acquired {}, presented {}, suboptimal {}, presentation_accepted {};
    explicit FrameOutput(vk::DeviceSession session)
        : fence(rstd::sync::Arc<FrameFence>::make_in(memory_allocator(MemoryKind::RenderFrame), rstd::move(session))) {}
};
struct FramePath {
    Path path;
    Option<PathStroke> stroke;
};
struct FrameGradient {
    Gradient gradient;
    Transform to_world;
};
struct RetainedClipKey {
    Shape shape;
    Transform transform;
    Option<FrameClipCoverage> coverage;

    auto matches(const ClipInstance &clip) const -> bool {
        if (clip.path || clip.shape != shape || clip.transform != transform ||
            clip.coverage.is_some() != coverage.is_some())
            return false;
        if (!coverage)
            return true;
        const auto &a = coverage->bounds, &b = clip.coverage->bounds;
        return coverage->empty == clip.coverage->empty && a.left == b.left && a.top == b.top && a.right == b.right &&
               a.bottom == b.bottom;
    }
};
struct RetainedCull {
    struct Batch {
        Index first, count;
    };
    MemoryVector<RetainedClipKey> ancestors = cache_vector<RetainedClipKey>();
    MemoryVector<Index> visible = cache_vector<Index>();
    MemoryVector<Batch> batches = cache_vector<Batch>();
    Point translation;
    Serial surface_culled {}, clip_culled {};
    bool all_visible {}, clip_elision {};

    void capture_batches(slice<PaintItem> items) {
        for (usize first {}; first < visible.len();) {
            const auto &head = items[usize(visible[first])];
            const bool sampled = is_glyph(head.kind) || head.kind == DrawKind::Image;
            // Paths can be dropped later during tessellation.
            auto last = first + usize(1);
            if (head.kind == DrawKind::Shape || sampled)
                while (last < visible.len()) {
                    const auto &tail = items[usize(visible[last])];
                    if (head.kind != tail.kind || head.clip != tail.clip || head.blend != tail.blend ||
                        head.sampling != tail.sampling || head.sampler != tail.sampler ||
                        (is_glyph(head.kind) && head.resource_index != tail.resource_index) ||
                        (head.kind == DrawKind::Image &&
                         (head.image_id != tail.image_id || head.retain_image != tail.retain_image)))
                        break;
                    ++last;
                }
            const auto count = last - first;
            if (count > usize(1))
                batches.push({ Index(first.to_primitive()), Index(count.to_primitive()) });
            first = last;
        }
    }

    auto matches(slice<ClipInstance> clips, const FrameDrawPlacement &placement, bool elision) const -> bool {
        if (translation != placement.translation || elision != clip_elision)
            return false;
        auto inherited = placement.inherited_clip;
        for (const auto &key : ancestors) {
            if (inherited == no_clip || !key.matches(clips[usize(inherited)]))
                return false;
            inherited = clips[usize(inherited)].parent;
        }
        return inherited == no_clip;
    }

    static auto capture(slice<ClipInstance> clips, const FrameDrawPlacement &placement, bool elision)
        -> Option<RetainedCull> {
        RetainedCull result;
        result.translation = placement.translation;
        result.clip_elision = elision;
        auto inherited = placement.inherited_clip;
        while (inherited != no_clip) {
            if (usize(inherited) >= clips.len())
                return None();
            const auto &clip = clips[usize(inherited)];
            if (clip.path || (clip.parent != no_clip && clip.parent >= inherited))
                return None();
            result.ancestors.push({ clip.shape, clip.transform, clip.coverage });
            inherited = clip.parent;
        }
        return Some(rstd::move(result));
    }
};
struct RetainedDrawBlock {
    struct PlacementRun {
        usize end;
        Point origin;
    };
    struct SnappedImage {
        usize index;
        Rect destination;
        Transform transform;
    };
    struct LocalGradient {
        Gradient gradient;
        Transform draw, paint;
    };
    MemoryVector<PaintItem> items = cache_vector<PaintItem>();
    MemoryVector<PlacementRun> placements = cache_vector<PlacementRun>();
    MemoryVector<SnappedImage> snapped_images = cache_vector<SnappedImage>();
    MemoryVector<FramePath> paths = cache_vector<FramePath>();
    MemoryVector<LocalGradient> gradients = cache_vector<LocalGradient>();
    Option<RetainedCull> cull;
    Point text_placement;
    Serial used {};
    bool shape_clips {}, device_text {}, local_text_raster {};
};
struct DrawBlockUse {
    usize begin, end;
    Serial retained_id;
    FrameDrawPlacement placement;
    bool culled;
};
struct FrameLayer {
    LayerFilter filter;
    Option<Rect> region;
    Transform effect_transform;
};
struct PassSample {
    Index target { no_clip };
    Index version { 1 };
};
struct DrawLists {
    using List = MemoryVector<PaintItem>;
    MemoryVector<List> logical = frame_vector<List>();
    MemoryVector<List> split = frame_vector<List>();

    auto operator[](usize slot) -> List & {
        return slot < logical.len() ? logical[slot] : split[slot - logical.len()];
    }
    auto operator[](usize slot) const -> const List & {
        return slot < logical.len() ? logical[slot] : split[slot - logical.len()];
    }
};
struct DrawScratch {
    MemoryVector<FrameLayer> layers = frame_vector<FrameLayer>();
    MemoryVector<Option<BackdropBlur>> backdrops = frame_vector<Option<BackdropBlur>>();
    MemoryVector<FrameDraw> custom_effects = frame_vector<FrameDraw>();
    MemoryVector<PassSample> filter_inputs = frame_vector<PassSample>();
    MemoryVector<MemoryVector<DrawBlockUse>> retained_draws = frame_vector<MemoryVector<DrawBlockUse>>();
    MemoryVector<FramePath> paths = frame_vector<FramePath>();
    MemoryVector<FrameGradient> gradients = frame_vector<FrameGradient>();
    MemoryVector<DrawSegment> segments = frame_vector<DrawSegment>();
    MemoryVector<Index> final_versions = frame_vector<Index>();
    MemoryVector<usize> effects = frame_vector<usize>();
    MemoryVector<unsigned char> effect_uniforms = frame_vector<unsigned char>();
};
struct DrawPreparation {
    DrawLists &lists;
    DrawScratch &scratch;
    usize used {};

    DrawPreparation(DrawLists &lists, DrawScratch &scratch, usize passes)
        : lists(lists), scratch(scratch) {
        lists.logical.resize_with(passes, [] { return frame_vector<PaintItem>(); });
        scratch.retained_draws.resize_with(passes, [] { return frame_vector<DrawBlockUse>(); });
        for (auto &items : lists.logical)
            items.clear();
        for (auto &runs : scratch.retained_draws)
            runs.clear();
        scratch.segments.clear();
        scratch.effect_uniforms.clear();
    }
    DrawPreparation(const DrawPreparation &) = delete;
    ~DrawPreparation() {
        scratch.paths.clear();
        scratch.gradients.clear();
        scratch.layers.clear();
        scratch.backdrops.clear();
        scratch.custom_effects.clear();
    }

    void reserve_backdrop(usize targets) {
        // Keep the prefix, one draw per target and the continuation.
        scratch.segments.reserve(targets + usize(2));
        const auto available = lists.split.len() - used;
        lists.split.reserve((targets + usize(1)).saturating_sub(available));
    }

    // Logical passes stay stable while effect chains append more lists.
    auto next_list() -> usize {
        if (used == lists.split.len())
            lists.split.push(frame_vector<PaintItem>());
        else
            lists.split[used].clear();
        return lists.logical.len() + used++;
    }
};
struct UiFrameData {
    rstd::sync::Arc<FrameGpu> gpu;
    Arc<DrawLists> lists;
    usize list;
    PassDrawSources sources;
    Index first {};
    DrawOptions options;
    Arc<Mutex<DrawStats>> stats;
    Option<rstd::sync::Arc<ClipScissors>> scissors;
    RasterViewport viewport {};
    Option<VkRect2D> damage;
};
} // namespace
} // namespace vui::gpu

namespace rstd {
template <>
struct Impl<Copy, vui::gpu::PaintItem> {};
template <>
struct Impl<Copy, vui::gpu::PreparedDraw> {};
template <>
struct Impl<Copy, vui::gpu::DrawBlockUse> {};
} // namespace rstd

namespace vui::gpu {
namespace {
static_assert(Impled<PaintItem, Copy> && Impled<PreparedDraw, Copy> && Impled<DrawBlockUse, Copy>);

class DrawBlockCache {
    struct Context {
        SurfaceInfo surface;
        PixelSize raster;
        Serial glyphs, color_glyphs;
        GlyphCoverageMode glyph_coverage;
        auto operator==(const Context &) const -> bool = default;
    };
    RenderMap<Serial, RetainedDrawBlock> blocks_ =
        RenderMap<Serial, RetainedDrawBlock>::make_in(memory_allocator(MemoryKind::RenderCache));
    Option<Context> context_;
    Serial epoch_ {};

  public:
    void clear() {
        blocks_.clear();
        context_ = None();
        epoch_ = {};
    }

    void begin(const SurfaceInfo &surface, VkExtent2D extent, Serial glyphs, Serial color_glyphs,
               DrawOptions options) {
        const Context key { surface, { extent.width, extent.height }, glyphs, color_glyphs, options.glyph_coverage };
        const bool enabled = options.retain_draw_blocks;
        if (!enabled || context_ != Some(Context(key)) || epoch_ == ~Serial {}) {
            clear();
            if (!enabled)
                return;
            context_ = Some(Context(key));
        }
        if (++epoch_ % 8 != 0)
            return;
        blocks_.retain([&](const Serial &, const RetainedDrawBlock &block) {
            return epoch_ - block.used <= 8;
        });
    }

    auto get(Serial id) -> RetainedDrawBlock * {
        const auto found = blocks_.get_mut(id);
        return found ? (*found).as_raw_ptr() : nullptr;
    }

    auto touched(const RetainedDrawBlock &block) const -> bool { return block.used == epoch_; }
    void touch(RetainedDrawBlock &block) const { block.used = epoch_; }

    void insert(Serial id, RetainedDrawBlock block) {
        touch(block);
        blocks_.insert(id, rstd::move(block));
    }
};
struct ResidentImageRequest {
    ImageResidentRef image;
    Serial ticket;
};
struct RetainedLayerTarget {
    Arc<Mutex<FrameResources>> resources;
    Target target;

    RetainedLayerTarget(Arc<Mutex<FrameResources>> resources, Target target)
        : resources(rstd::move(resources)), target(rstd::move(target)) {}
    ~RetainedLayerTarget() { resources->lock().unwrap()->release(rstd::move(target), false); }

    auto borrow() const -> Target {
        Target result { target.image, target.view, target.extent, false };
        result.use = target.use;
        result.origin = target.origin;
        result.surface_coordinates = target.surface_coordinates;
        if (target.binding)
            result.binding = Some(target.binding->clone());
        return result;
    }
};
struct LayerRaster {
    SurfaceInfo surface;
    PixelSize extent;
    GlyphCoverageMode glyph_coverage;
    friend auto operator==(const LayerRaster &, const LayerRaster &) -> bool = default;
};
struct LayerShape {
    DrawData data;
    VkRect2D area;
};
using LayerShapes = MemoryVector<LayerShape>;
struct RetainedLayer {
    RetainedLayerSource source;
    LayerRaster raster;
    rstd::sync::Arc<RetainedLayerTarget> color;
    Option<rstd::sync::Arc<LayerShapes>> shapes;
};
struct LayerUse {
    Option<RetainedLayer> entry;
    bool hit {};
    Option<VkRect2D> damage;
};
struct OwnedFrame {
    bool recyclable { true };
    VkResult uncertain_submission { VK_SUCCESS };
    FramePlan plan;
    rstd::sync::Arc<FrameGpu> gpu;
    struct Execution {
        Option<tex::Submission> owned_submission;
        Option<vk::PreparedGraphProgram> program;
    } execution;
    MemoryVector<LayerUse> retained_layers = frame_vector<LayerUse>();
    bool retain_layer_pixels {};
    struct PathAttachments {
        Index stencil { no_clip }, multisample { no_clip };
    };
    MemoryVector<PathAttachments> path_attachments = frame_vector<PathAttachments>();
    DrawOptions options;
    DrawStats stats;
    Option<Arc<Mutex<DrawStats>>> pass_stats;
    FrameTimings timings;
    vvk::QueryPool queries;
    Option<rstd::time::Instant> submitted_at;
    auto metric(CpuTiming FrameTimings::*member) -> CpuTiming * {
        return options.timings ? &(timings.*member) : nullptr;
    }
    void fail_timestamps(VkResult result) {
        if (queries && timings.gpu_status != GpuTimingStatus::Available) {
            timings.gpu_status = GpuTimingStatus::Failed;
            timings.query_result = result;
        }
    }
    void collect_timestamps() {
        if (timings.gpu_status != GpuTimingStatus::Pending)
            return;
        rstd::uint64_t ticks[2] {};
        timings.query_result =
            queries.Results(0, 2, usize(sizeof(ticks)), ticks, sizeof(ticks[0]), VK_QUERY_RESULT_64_BIT);
        if (timings.query_result != VK_SUCCESS) {
            timings.gpu_status = GpuTimingStatus::Failed;
            return;
        }
        timings.gpu_nanoseconds = timestamp_duration(timings.timestamp_valid_bits, timings.timestamp_period_nanoseconds, elapsed_nanoseconds(*submitted_at), ticks[0], ticks[1]);
        if (timings.gpu_nanoseconds.is_none()) {
            timings.gpu_status = GpuTimingStatus::Ambiguous;
            return;
        }
        timings.gpu_status = GpuTimingStatus::Available;
    }
    MemoryVector<SampleBinding> samples = frame_vector<SampleBinding>();
    MemoryVector<ExternalBinding> externals = frame_vector<ExternalBinding>();
    ImageVector<ResidentImageRequest> resident_requests { image_allocator(ImageMemoryKind::Control) };
    ImageVector<ImageResidentResult> resident_results { image_allocator(ImageMemoryKind::Control) };
    MemoryVector<rg::ResourceId> textures = frame_vector<rg::ResourceId>();
    bool has_images {};
    FrameOutput output;
    VkExtent2D extent {};
    explicit OwnedFrame(vk::DeviceSession session, Arc<Mutex<FrameResources>> resources, FramePlan plan)
        : plan(rstd::move(plan)),
          gpu(rstd::sync::Arc<FrameGpu>::make_in(memory_allocator(MemoryKind::RenderFrame), session, rstd::move(resources))),
          output(rstd::move(session)) {}
    void release_uploads() {
        for (auto &page : samples)
            page.uploads.clear();
    }
    auto gpu_mut() -> FrameGpu & { return *gpu.get_mut().unwrap(); }
    void reserve_targets(usize count) {
        gpu_mut().targets.reserve(count);
        textures.reserve(count);
    }
    auto statistics() const -> DrawStats { return pass_stats ? *(*pass_stats)->lock().unwrap() : stats; }
    ~OwnedFrame() { gpu->recyclable.store(recyclable, rstd::sync::atomic::Ordering::Relaxed); }
};
void rectangle_values(float *output, Rect rect) {
    output[0] = static_cast<float>(rect.x);
    output[1] = static_cast<float>(rect.y);
    output[2] = static_cast<float>(rect.width);
    output[3] = static_cast<float>(rect.height);
}
void transform_values(DrawData &output, Transform transform) {
    output.row0[0] = static_cast<float>(transform.a);
    output.row0[1] = static_cast<float>(transform.c);
    output.row0[2] = static_cast<float>(transform.tx);
    output.row1[0] = static_cast<float>(transform.b);
    output.row1[1] = static_cast<float>(transform.d);
    output.row1[2] = static_cast<float>(transform.ty);
}
void radii_values(float (&values)[4], CornerRadii radii) {
    values[0] = static_cast<float>(radii.top_left);
    values[1] = static_cast<float>(radii.top_right);
    values[2] = static_cast<float>(radii.bottom_right);
    values[3] = static_cast<float>(radii.bottom_left);
}
void shape_values(float (&rect)[4], float (&radii)[4], float &kind, const Shape &shape) {
    static_assert(static_cast<unsigned>(ShapeKind::Rectangle) == 0 &&
                  static_cast<unsigned>(ShapeKind::RoundedRectangle) == 1 &&
                  static_cast<unsigned>(ShapeKind::Ellipse) == 2);
    rectangle_values(rect, shape.bounds);
    radii_values(radii, shape.radii);
    kind = static_cast<float>(shape.kind);
}
auto present_damage(FrameDamage damage, Size logical_size, VkExtent2D extent) -> PresentDamage {
    PresentDamage result { damage.kind, damage.reason, {}, extent };
    if (damage.kind == FrameDamageKind::Full) {
        result.pixels.extent = extent;
        return result;
    }
    if (damage.kind != FrameDamageKind::Partial)
        return result;
    const auto x_scale = Scalar(extent.width) / logical_size.width;
    const auto y_scale = Scalar(extent.height) / logical_size.height;
    const auto clamp = [](Scalar v, Index limit) -> Index {
        return Index(rstd::cmp::min(Scalar(limit), rstd::cmp::max(Scalar(0), v)));
    };
    const auto &bounds = damage.bounds;
    // Keep fractional edge coverage when translating logical bounds to swapchain pixels.
    const auto left = clamp(f64(bounds.x * x_scale).floor().to_primitive() - 1, extent.width);
    const auto top = clamp(f64(bounds.y * y_scale).floor().to_primitive() - 1, extent.height);
    const auto right = clamp(f64((bounds.x + bounds.width) * x_scale).ceil().to_primitive() + 1, extent.width);
    const auto bottom = clamp(f64((bounds.y + bounds.height) * y_scale).ceil().to_primitive() + 1, extent.height);
    if (left >= right || top >= bottom) {
        result.kind = FrameDamageKind::Full;
        result.reason = FrameDamageReason::UncertainBounds;
        result.pixels.extent = extent;
    } else if (right - left == extent.width && bottom - top == extent.height) {
        result.kind = FrameDamageKind::Full;
        result.reason = FrameDamageReason::SurfaceCovered;
        result.pixels.extent = extent;
    } else {
        result.pixels = { { rstd::int32_t(left), rstd::int32_t(top) }, { right - left, bottom - top } };
    }
    return result;
}
auto gpu_clip(const ClipInstance &source) -> Option<GpuClip> {
    GpuClip clip {};
    clip.params[1] = source.parent == no_clip ? -1 : static_cast<float>(source.parent);
    if (source.path) {
        clip.params[0] = path_clip_extension;
        clip.params[2] = source.path->kind() != PathClipKind::Empty ? 1 : 0;
        return Some(GpuClip(clip));
    }
    shape_values(clip.rect, clip.radii, clip.params[0], source.shape);
    auto inverse = source.transform.inverse();
    if (inverse) {
        clip.row0[0] = static_cast<float>(inverse->a);
        clip.row0[1] = static_cast<float>(inverse->c);
        clip.row0[2] = static_cast<float>(inverse->tx);
        clip.row1[0] = static_cast<float>(inverse->b);
        clip.row1[1] = static_cast<float>(inverse->d);
        clip.row1[2] = static_cast<float>(inverse->ty);
    }
    clip.params[2] = inverse && !source.shape.empty() ? 1 : 0;
    float values[sizeof(GpuClip) / sizeof(float)];
    rstd::mem::memcpy(values, &clip, usize(sizeof(GpuClip)));
    for (auto value : values)
        if (!finite(value))
            return None();
    return Some(GpuClip(clip));
}
auto same_rect(VkRect2D a, VkRect2D b) -> bool {
    return a.offset.x == b.offset.x && a.offset.y == b.offset.y && a.extent.width == b.extent.width &&
           a.extent.height == b.extent.height;
}
auto local_scissor(VkRect2D scissor, const RasterViewport &viewport) -> VkRect2D {
    if (!viewport.width)
        return scissor;
    const auto x = static_cast<int>(viewport.x), y = static_cast<int>(viewport.y);
    const auto width = static_cast<int>(viewport.width), height = static_cast<int>(viewport.height);
    const auto clamp = [](int value, int first, int last) {
        return rstd::cmp::min(rstd::cmp::max(value, first), last);
    };
    const auto left = clamp(scissor.offset.x - x, 0, width);
    const auto top = clamp(scissor.offset.y - y, 0, height);
    const auto right = clamp(scissor.offset.x + int(scissor.extent.width) - x, left, width);
    const auto bottom = clamp(scissor.offset.y + int(scissor.extent.height) - y, top, height);
    return { { left, top }, { unsigned(right - left), unsigned(bottom - top) } };
}
auto enclosing_rect(VkRect2D a, VkRect2D b) -> VkRect2D {
    const auto x = rstd::min(a.offset.x, b.offset.x);
    const auto y = rstd::min(a.offset.y, b.offset.y);
    const auto right = rstd::cmp::max(Index(a.offset.x) + a.extent.width, Index(b.offset.x) + b.extent.width);
    const auto bottom = rstd::cmp::max(Index(a.offset.y) + a.extent.height, Index(b.offset.y) + b.extent.height);
    return { { x, y }, { right - Index(x), bottom - Index(y) } };
}
auto intersecting_rect(VkRect2D a, VkRect2D b) -> VkRect2D {
    const auto x = rstd::cmp::max(a.offset.x, b.offset.x);
    const auto y = rstd::cmp::max(a.offset.y, b.offset.y);
    const auto right = rstd::cmp::min(a.offset.x + int(a.extent.width), b.offset.x + int(b.extent.width));
    const auto bottom = rstd::cmp::min(a.offset.y + int(a.extent.height), b.offset.y + int(b.extent.height));
    return { { x, y }, { unsigned(rstd::cmp::max(0, right - x)), unsigned(rstd::cmp::max(0, bottom - y)) } };
}
auto build_clip_scissors(slice<visibility::ClipCoverage> coverage, VkExtent2D extent) -> ClipScissors {
    ClipScissors scissors { { {}, extent } };
    scissors.rects.reserve(coverage.len());
    for (const auto &clip : coverage) {
        auto scissor = scissors.full;
        if (!clip.empty) {
            // The outer bound already includes the shader's antialiasing footprint.
            const auto x = f64(clip.outer.left).floor().to_primitive();
            const auto y = f64(clip.outer.top).floor().to_primitive();
            const auto right = f64(clip.outer.right).ceil().to_primitive();
            const auto bottom = f64(clip.outer.bottom).ceil().to_primitive();
            if (x >= 0 && y >= 0 && right <= extent.width && bottom <= extent.height && right > x && bottom > y)
                scissor = { { static_cast<int>(x), static_cast<int>(y) }, { Index(right - x), Index(bottom - y) } };
        }
        scissors.rects.push(VkRect2D(scissor));
    }
    return scissors;
}
auto write_draw_set(const vk::Device &owner, vk::TransientDescriptorBatch &batch, vvk::DescriptorSetKey layout,
                    VkDescriptorSet &set, vvk::DescriptorAllocationCounts &allocations,
                    VkWriteDescriptorSet *writes, unsigned count) -> VkResult {
    // A recycled set may still contain bindings the new draw never writes.
    for (unsigned i = 0; i < count; ++i)
        layout.write_mask |= rstd::uint64_t(1) << writes[i].dstBinding;
    const auto result = batch.allocate(layout, set, allocations);
    if (result != VK_SUCCESS)
        return result;
    for (unsigned i = 0; i < count; ++i)
        writes[i].dstSet = set;
    const auto &device = owner.handle();
    device.Dispatch().vkUpdateDescriptorSets(*device, count, writes, 0, nullptr);
    return VK_SUCCESS;
}

auto draw_descriptor(const vk::Device &owner, const FrameGpu &gpu, FrameGpuPreparation &preparation,
                     DrawStats &stats,
                     bool timed, vvk::DescriptorSetKey layout, DrawDescriptorKey key, VkDescriptorSet &descriptor)
    -> VkResult {
    CpuSample timer(timed ? &preparation.descriptor_prepare : nullptr);
    key.layout = layout.layout;
    if (!key.source && !key.mask)
        key.sampler = {};
    if (!key.original)
        key.original_sampler = {};
    const auto hash = key.hash();
    auto entry = preparation.descriptors.entry(hash, [&](const auto &stored) {
        return stored.key == key;
    },
                                               [](const auto &stored) {
                                                   return stored.hash;
                                               });
    if (entry.is_Occupied()) {
        descriptor = entry.as_Occupied().value.get().set;
        ++stats.descriptor_cache_hits;
        return VK_SUCCESS;
    }
    VkDescriptorBufferInfo clips { gpu.clips.handle(), 0, VK_WHOLE_SIZE };
    VkDescriptorBufferInfo instances { gpu.instances.handle(), 0, VK_WHOLE_SIZE };
    VkDescriptorBufferInfo path_data { gpu.path_data.capacity ? gpu.path_data.handle() : gpu.instances.handle(), 0, VK_WHOLE_SIZE };
    VkDescriptorBufferInfo gradients { gpu.gradient_data.capacity ? gpu.gradient_data.handle() : gpu.instances.handle(),
                                       0,
                                       VK_WHOLE_SIZE };
    VkDescriptorImageInfo images[] { { key.sampler, key.source, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
                                     { key.original_sampler, key.original, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
                                     { key.sampler, key.mask, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } };
    VkWriteDescriptorSet writes[7];
    unsigned count {};
    auto write = [&](unsigned binding, VkDescriptorType type, const VkDescriptorBufferInfo *buffer, const VkDescriptorImageInfo *image) {
        writes[count++] = {
            VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            nullptr,
            {},
            binding,
            0,
            1,
            type,
            image,
            buffer
        };
    };
    write(1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &clips, nullptr);
    write(2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &instances, nullptr);
    if (key.source)
        write(0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, nullptr, &images[0]);
    if (key.original)
        write(3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, nullptr, &images[1]);
    write(4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &path_data, nullptr);
    if (key.gradient)
        write(5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &gradients, nullptr);
    if (key.mask)
        write(6, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, nullptr, &images[2]);
    const auto result = write_draw_set(owner, *preparation.descriptor_batch, layout, descriptor, preparation.descriptor_allocations, writes, count);
    if (result != VK_SUCCESS)
        return result;
    ++stats.descriptor_update_calls;
    stats.descriptor_writes += count;
    rstd::move(entry.as_Vacant().value).insert({ key, hash, descriptor });
    return VK_SUCCESS;
}
auto UiExecutor::prepare(rg::PassId pass, slice<Index> sampled_slots, const vk::GraphBindings &bindings,
                         PrepareContext &context)
    -> Result<empty, vk::GraphExecutionError> {
    const auto &frame = context.frame;
    auto &preparation = context.preparation;
    auto &stats = context.stats;
    CpuSample prepare(frame.options.timings ? &preparation.draw_prepare : nullptr);
    draws.clear();
    VkImageView previous_view {};
    VkImageView previous_original {};
    VkImageView previous_mask {};
    VkSampler previous_sampler {};
    Index instance = frame.first;
    usize paint_index {};
    Serial merged_items {};
    if (sampled_slots.len() != usize(frame.sources.sampled_count))
        return Err(vk::GraphExecutionError { vk::GraphExecutionStage::Prepare, pass });
    rstd_try(preparation.samples.resolve(pass, bindings, stats));
    draws.reserve_exact(frame.sources.draws.len());
    const auto views = preparation.samples.views->as_slice();
    const auto view = [&](Index index) -> VkImageView {
        return index == DrawSources::none ? VK_NULL_HANDLE : views[usize(sampled_slots[usize(index)])];
    };
    const auto &items = (*frame.lists)[frame.list];
    for (usize index {}; index < items.len();) {
        const auto &paint = items[index];
        PreparedDraw item { {}, paint.kind, instance, paint.batch_count, paint.blend };
        item.mesh = paint.mesh;
        item.mesh_mode = paint.mesh_mode;
        item.path_clip = paint.path_clip;
        instance += paint.batch_count;
        index += usize(paint.batch_count);
        merged_items += paint.batch_count - 1;
        if (context.scissors)
            item.scissor = local_scissor(
                paint.clip == no_clip ? context.scissors->full : context.scissors->rects[usize(paint.clip)],
                frame.viewport);
        const auto &sources = frame.sources.draws[paint_index++];
        if (paint.kind == DrawKind::Effect) {
            CpuSample descriptor(frame.options.timings ? &preparation.descriptor_prepare : nullptr);
            const auto &effect = frame.gpu->effects[usize(paint.resource_index)];
            VkDescriptorBufferInfo buffers[] {
                { frame.gpu->effect_uniforms.handle(), effect.geometry_offset, effect.geometry_size },
                { frame.gpu->effect_uniforms.handle(), effect.params_offset, effect.params_size }
            };
            VkDescriptorImageInfo images[max_effect_inputs] {};
            VkWriteDescriptorSet writes[2 + max_effect_inputs] {};
            unsigned count {};
            for (unsigned binding = 0; binding < 1u + unsigned(effect.params_size != 0); ++binding)
                writes[count++] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, {}, binding, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &buffers[binding] };
            for (Index i {}; i < effect.count; ++i) {
                images[i] = { effect.inputs[i].sampling == ImageSampling::Linear ? context.glyph_sampler
                                                                                 : context.sampler,
                              view(frame.sources.effect[i]),
                              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                if (!images[i].imageView)
                    return Err(vk::GraphExecutionError { vk::GraphExecutionStage::Prepare, pass });
                writes[count++] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, {}, i + 2, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &images[i] };
            }
            const auto result = write_draw_set(context.device, *preparation.descriptor_batch, context.effect_layout, item.descriptor, preparation.descriptor_allocations, writes, count);
            if (result != VK_SUCCESS)
                return Err(vk::GraphExecutionError { vk::GraphExecutionStage::Prepare, pass, {}, vk::GraphExecutionCause::Native(result) });
            ++stats.descriptor_update_calls;
            stats.descriptor_writes += count;
            ++stats.batches;
            ++stats.pass_starts;
            item.effect = paint.resource_index;
            draws.push(rstd::move(item));
            continue;
        }
        auto source_view = view(sources.primary), original_view = view(sources.original),
             mask_view = view(sources.mask);
        // A shader with a conditional sample still needs every declared image bound.
        if (layer_composite(item.kind) || item.kind == DrawKind::LayerFilter)
            original_view = original_view ? original_view : source_view;
        if (layer_composite(item.kind))
            mask_view = mask_view ? mask_view : source_view;
        if (effect_composite(item.kind) && !original_view)
            original_view = source_view;
        if (effect_composite(item.kind))
            item.effect = paint.resource_index;
        auto sampler = (paint.kind == DrawKind::Composite && paint.data.color[2] != 0) ||
                               paint.kind == DrawKind::BackdropFilter || paint.kind == DrawKind::BackdropComposite ||
                               effect_composite(paint.kind) || paint.kind == DrawKind::LayerFilter ||
                               ((is_glyph(paint.kind) || paint.kind == DrawKind::Image ||
                                 paint.kind == DrawKind::External) &&
                                paint.sampling == ImageSampling::Linear)
                           ? context.glyph_sampler
                           : context.sampler;
        if (paint.sampler)
            sampler = paint.sampler;
        if (draws.is_empty())
            ++stats.pass_starts;
        else {
            auto &previous = draws[draws.len() - usize(1)];
            if (!frame.options.batching)
                ++stats.disabled_breaks;
            else if (pipeline_kind(previous.kind) != pipeline_kind(item.kind) || previous.blend != item.blend ||
                     item.kind == DrawKind::Path || previous.path_clip != item.path_clip)
                ++stats.pipeline_breaks;
            else if (previous_view != source_view || previous_original != original_view || previous_mask != mask_view)
                ++stats.texture_breaks;
            else if (previous_sampler != sampler)
                ++stats.sampler_breaks;
            else {
                if (context.scissors)
                    previous.scissor = enclosing_rect(previous.scissor, item.scissor);
                previous.count += item.count;
                ++merged_items;
                continue;
            }
        }
        previous_view = source_view;
        previous_original = original_view;
        previous_mask = mask_view;
        previous_sampler = sampler;
        ++stats.batches;
        auto allocation_result = draw_descriptor(
            context.device,
            *frame.gpu,
            preparation,
            stats,
            frame.options.timings,
            context.layout,
            { .source = source_view,
              .original = original_view,
              .mask = mask_view,
              .sampler = sampler,
              .original_sampler = context.sampler,
              .gradient = paints_geometry(item.kind) || item.kind == DrawKind::LayerFilter },
            item.descriptor);
        if (allocation_result != VK_SUCCESS)
            return Err(vk::GraphExecutionError { vk::GraphExecutionStage::Prepare,
                                                 {},
                                                 {},
                                                 vrento::vulkan::GraphExecutionCause::Native(allocation_result) });
        draws.push(rstd::move(item));
    }
    stats.merged_items += merged_items;
    if (context.scissors) {
        const auto full = local_scissor(context.scissors->full, frame.viewport);
        auto current = full;
        for (const auto &draw : draws) {
            stats.scissored_batches += !same_rect(draw.scissor, full);
            stats.scissor_updates += !same_rect(draw.scissor, current);
            current = draw.scissor;
        }
    }
    return Ok(empty {});
}
auto UiExecutor::record(VkCommandBuffer command, const RecordContext &context, const FrameGpu &gpu,
                        DrawStats &stats) const -> Result<empty, vk::GraphExecutionError> {
    const auto &d = context.dispatch;
    d.vkCmdPushConstants(command, context.layout, raster_stages, 0, sizeof(context.viewport), &context.viewport);
    // Vrento sets the initial scissor before each pass. Do not inherit any other bindings.
    const bool set_scissor = context.scissor_area.is_some();
    auto scissor = context.render_area;
    if (context.damage) {
        const VkClearAttachment attachment { VK_IMAGE_ASPECT_COLOR_BIT, 0, {} };
        const VkClearRect area { *context.damage, 0, 1 };
        d.vkCmdClearAttachments(command, 1, &attachment, 1, &area);
    }
    VkPipeline bound_pipeline {};
    VkDescriptorSet bound_descriptor {};
    Serial pipeline_requests {}, pipeline_binds {}, descriptor_binds {}, scissor_requests {}, scissor_sets {};
    const auto bind_pipeline = [&](VkPipeline pipeline) {
        ++pipeline_requests;
        if (pipeline == bound_pipeline)
            return;
        d.vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        bound_pipeline = pipeline;
        ++pipeline_binds;
    };
    const auto set_area = [&](VkRect2D area) {
        ++scissor_requests;
        if (same_rect(scissor, area))
            return;
        scissor = area;
        d.vkCmdSetScissor(command, 0, 1, &scissor);
        ++scissor_sets;
    };
    Index stamped_clip { no_clip };
    unsigned stencil_mask = ~0u, stencil_reference = ~0u;
    const auto stencil_compare = [&](unsigned mask, unsigned reference) {
        if (stencil_mask != mask) {
            d.vkCmdSetStencilCompareMask(command, VK_STENCIL_FACE_FRONT_AND_BACK, mask);
            stencil_mask = mask;
        }
        if (stencil_reference != reference) {
            d.vkCmdSetStencilReference(command, VK_STENCIL_FACE_FRONT_AND_BACK, reference);
            stencil_reference = reference;
        }
    };
    for (const auto &draw : draws) {
        auto draw_area = set_scissor ? draw.scissor : context.render_area;
        if (context.damage) {
            draw_area = intersecting_rect(draw_area, *context.damage);
            if (!draw_area.extent.width || !draw_area.extent.height)
                continue;
        }
        const auto *effect = draw.effect == no_clip ? nullptr : &gpu.effects[usize(draw.effect)];
        const bool user_shader = draw.kind == DrawKind::Effect;
        const auto pipeline = effect ? *(user_shader ? effect->pipeline : effect->composite)->pipeline.handle
                              : draw.kind == DrawKind::Image || draw.kind == DrawKind::External
                                  ? (draw.blend == ImageBlend::Plus          ? context.plus
                                     : draw.blend == ImageBlend::AdditiveRgb ? context.additive_rgb
                                     : draw.blend == ImageBlend::Additive    ? context.additive
                                                                             : context.image)
                              : draw.kind == DrawKind::Glyph             ? context.glyph
                              : draw.kind == DrawKind::ColorGlyph        ? context.color_glyph
                              : draw.kind == DrawKind::Path              ? context.path
                              : draw.kind == DrawKind::Composite         ? context.composite
                              : draw.kind == DrawKind::BackdropFilter    ? context.backdrop_filter
                              : draw.kind == DrawKind::BackdropComposite ? context.backdrop_composite
                              : draw.kind == DrawKind::LayerMask         ? context.layer_mask
                              : draw.kind == DrawKind::LayerBlend        ? context.layer_blend
                              : draw.kind == DrawKind::LayerFilter       ? context.layer_filter
                                                                         : context.shape;
        const auto layout = user_shader ? context.effect_layout : context.layout;
        if (draw.descriptor != bound_descriptor) {
            d.vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &draw.descriptor, 0, nullptr);
            bound_descriptor = draw.descriptor;
            ++descriptor_binds;
        }
        if (draw.path_clip != no_clip && draw.path_clip != stamped_clip) {
            if (stamped_clip != no_clip) {
                const VkClearAttachment attachment { VK_IMAGE_ASPECT_STENCIL_BIT, 0, {} };
                const VkClearRect rect { context.render_area, 0, 1 };
                d.vkCmdClearAttachments(command, 1, &attachment, 1, &rect);
            }
            const auto mesh = *gpu.clip_meshes[usize(draw.path_clip)];
            if (mesh.count) {
                set_area(context.render_area);
                bind_pipeline(context.stencil_clip);
                stencil_compare(0, 0x80);
                d.vkCmdDraw(command, mesh.count, 1, mesh.first, mesh.instance);
            }
            stamped_clip = draw.path_clip;
        }
        if (set_scissor || context.damage)
            set_area(draw_area);
        if (context.stencil_clip)
            stencil_compare(draw.path_clip == no_clip ? 0 : 0x80, draw.path_clip == no_clip ? 0 : 0x80);
        if (draw.kind == DrawKind::Path) {
            if (draw.mesh_mode == MeshMode::Direct) {
                bind_pipeline(pipeline);
                d.vkCmdDraw(command, draw.mesh.count, 1, draw.mesh.first, draw.first);
            } else {
                bind_pipeline(draw.mesh_mode == MeshMode::EvenOdd ? context.stencil_evenodd : context.stencil_nonzero);
                d.vkCmdDraw(command, draw.mesh.count, 1, draw.mesh.first, draw.first);
                bind_pipeline(context.stencil_cover);
                stencil_compare(0x7f, 0);
                d.vkCmdDraw(command, 6, 1, 0, draw.first);
            }
            continue;
        }
        bind_pipeline(pipeline);
        if (user_shader)
            d.vkCmdPushConstants(command, layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(effect->roi), &effect->roi);
        d.vkCmdDraw(command, 6, draw.count, 0, user_shader ? 0 : draw.first);
        if (user_shader)
            d.vkCmdPushConstants(command, context.layout, raster_stages, 0, sizeof(context.viewport), &context.viewport);
    }
    const auto batches = draws.len().to_primitive();
    stats.pipeline_bind_attempts += pipeline_requests;
    stats.pipeline_binds_issued += pipeline_binds;
    stats.pipeline_binds_redundant += pipeline_requests - pipeline_binds;
    stats.descriptor_bind_attempts += batches;
    stats.descriptor_binds_issued += descriptor_binds;
    stats.descriptor_binds_redundant += batches - descriptor_binds;
    stats.scissor_set_attempts += scissor_requests;
    stats.scissor_sets_issued += scissor_sets;
    stats.scissor_sets_redundant += scissor_requests - scissor_sets;
    return Ok(empty {});
}
constexpr rg::GraphSerial ui_kind = 0x5655494452415701ull;
constexpr rg::GraphSerial ui_effect_kind = 0x5655494452415702ull;
constexpr rg::GraphSerial ui_layer_kind = 0x5655494452415703ull;
constexpr rg::GraphSerial ui_color_glyph = 0x80;
constexpr usize ui_pipeline_count { 8 };
constexpr usize ui_backdrop_pipeline_count { 10 };
constexpr usize ui_layer_pipeline_count { 13 };
struct UiAssets {
    vk::DeviceSession session;
    vrento::resource_registry::DescriptorLayoutRegistry &descriptors;
    vrento::resource_registry::PipelineLayoutRegistry &layouts;
    vrento::resource_registry::RenderPassRegistry &passes;
    vrento::resource_registry::PipelineRegistry &pipelines;
    Option<vrento::resource_registry::PipelineLayoutResult> layout;
    Option<vrento::resource_registry::PipelineLayoutResult> effect_layout;
    vvk::DescriptorSetKey descriptor_layout {}, effect_descriptor_layout {};
    vvk::Sampler sampler, glyph_sampler;
    using Recipes = MemoryVector<vrento::resource::PipelineRecipeHandle>;
    Recipes recipes = cache_vector<vrento::resource::PipelineRecipeHandle>();
    Option<vrento::resource::PipelineRecipeHandle> presentation_recipe;
    struct EffectRecipe {
        Serial program;
        vrento::resource::PipelineRecipeHandle recipe;
        Option<rstd::sync::Arc<vrento::resource_registry::PipelineResourceEntry>> pipeline;
        bool failed {};
    };
    MemoryVector<EffectRecipe> effect_recipes = cache_vector<EffectRecipe>();
    Option<vrento::resource::PipelineRecipeHandle> effect_composite_recipes[4][2];
    Option<vrento::resource::PipelineRecipeHandle> color_glyph_recipes[4];
    Recipes stencil_recipes[3] { cache_vector<vrento::resource::PipelineRecipeHandle>(),
                                 cache_vector<vrento::resource::PipelineRecipeHandle>(),
                                 cache_vector<vrento::resource::PipelineRecipeHandle>() };
    Recipes mask_recipes[3] { cache_vector<vrento::resource::PipelineRecipeHandle>(),
                              cache_vector<vrento::resource::PipelineRecipeHandle>(),
                              cache_vector<vrento::resource::PipelineRecipeHandle>() };
    struct CoverageTarget {
        vrento::TextureFormat color, stencil;
        VkExtent2D extent;
        bool load;
        Index samples;
    };
    MemoryVector<CoverageTarget> coverage_targets = cache_vector<CoverageTarget>();
    struct WarmTarget {
        vk::PipelinePassSignature signature;
        using Pin = Option<rstd::sync::Arc<vrento::resource_registry::PipelineResourceEntry>>;
        MemoryVector<Pin> pins = cache_vector<Pin>();
        usize ready {};
    };
    MemoryVector<WarmTarget> warm_targets = cache_vector<WarmTarget>();
    u64 warm_generation {};
    Option<vk::PipelinePreparationQueue> preparation;
    explicit UiAssets(vk::DeviceSession owner)
        : session(rstd::move(owner)), descriptors(session.graphics_resources().descriptors),
          layouts(session.graphics_resources().layouts), passes(session.graphics_resources().passes),
          pipelines(session.graphics_resources().pipelines) {}
    ~UiAssets() {
        for (const auto &recipe : recipes)
            pipelines.ReleaseRecipe(recipe);
        if (presentation_recipe)
            pipelines.ReleaseRecipe(*presentation_recipe);
        for (const auto &entry : effect_recipes)
            pipelines.ReleaseRecipe(entry.recipe);
        for (const auto &group : effect_composite_recipes)
            for (const auto &recipe : group)
                if (recipe)
                    pipelines.ReleaseRecipe(*recipe);
        for (const auto &recipe : color_glyph_recipes)
            if (recipe)
                pipelines.ReleaseRecipe(*recipe);
        for (const auto &group : stencil_recipes)
            for (const auto &recipe : group)
                pipelines.ReleaseRecipe(recipe);
        for (const auto &group : mask_recipes)
            for (const auto &recipe : group)
                pipelines.ReleaseRecipe(recipe);
    }
    auto descriptor() const -> vvk::DescriptorSetKey { return descriptor_layout; }
    auto initialize(vk::PipelinePreparationMode) -> Result<empty, Error>;
    auto custom_layout() -> Result<empty, Error>;
    auto custom_pipeline(const EffectProgram &)
        -> Result<rstd::sync::Arc<vrento::resource_registry::PipelineResourceEntry>, Error>;
    auto custom_composite(const vk::RenderPassResourceDesc &, bool replace)
        -> Result<vrento::resource_registry::PipelineResourceResult, Error>;
    auto warm(const vk::RenderPassResourceDesc &, usize first = {}) -> Result<bool, Error>;
    auto register_backdrop() -> Result<empty, Error>;
    auto register_layers() -> Result<empty, Error>;
    auto register_stencil(VkSampleCountFlagBits, usize count) -> Result<empty, Error>;
    auto color_glyph_recipe(const vk::RenderPassResourceDesc &) -> Result<vrento::resource::PipelineRecipeHandle, Error>;
    auto coverage_target(const vk::TextureContext &, vrento::TextureFormat, VkExtent2D, bool load)
        -> Result<CoverageTarget, Error>;
    auto prepare_presentation(const vk::RenderPassResourceDesc &)
        -> Result<vrento::resource_registry::PipelineResourceResult, Error>;
    template <class Shader>
    auto register_pipeline(const Shader &, ImageBlend, bool replace, bool eager = true, bool mesh = false) -> Result<empty, Error>;
};
using PassPipelines = MemoryVector<vrento::resource_registry::PipelineResourceResult>;
struct UiPrepared {
    rstd::sync::Arc<FrameGpu> gpu;
    Arc<Mutex<UiAssets>> assets;
    rstd::sync::Arc<PassPipelines> pipelines;
    Arc<Mutex<DrawStats>> stats;
    UiExecutor executor;
    RecordContext native;
    auto Record(vk::GraphRecordContext &context) const -> Result<empty, vk::GraphExecutionError> {
        auto command = vk::native_recording(context.submission, context.session);
        if (command.is_err())
            return Err(vk::GraphExecutionError { vk::GraphExecutionStage::Record,
                                                 {},
                                                 {},
                                                 vrento::vulkan::GraphExecutionCause::Texture(command.unwrap_err()) });
        auto values = stats->lock().unwrap();
        return executor.record(command.unwrap(), native, *gpu, *values);
    }
};
struct UiDrawPassDesc {
    using PassDescriptor = UiDrawPassDesc;
    vk::VulkanPassIO io;
    vk::RenderPassResourceDesc signature;
    MemoryVector<Index> sampled = cache_vector<Index>();
};
struct UiDrawPass {
    using FrameData = UiFrameData;
    Arc<Mutex<UiAssets>> assets;
    rg::PassId id;
    MemoryVector<Index> sampled;
    rstd::sync::Arc<PassPipelines> pipelines;
    RecordContext native;
    auto Instantiate(const vk::GraphPrepareContext &inputs, rstd::sync::Arc<FrameData> frame) const
        -> Result<vrento::Preparation<rstd::sync::Arc<dyn<vk::VulkanPass>>>, vk::GraphExecutionError>;
};
struct UiPassFactory {
    using Pass = UiDrawPass;
    Arc<Mutex<UiAssets>> assets;
    auto Compile(const UiDrawPassDesc &desc, const vk::PassExecutionInfo &description, const vk::PassCompileContext &)
        -> Result<vrento::Preparation<rstd::sync::Arc<dyn<vk::VulkanPass>>>, vk::GraphExecutionError> {
        auto state = assets->lock().unwrap();
        auto pipelines = cache_vector<vrento::resource_registry::PipelineResourceResult>();
        const auto &signature = desc.signature;
        const auto kind = description.kind & ~ui_color_glyph;
        const auto count = kind == ui_layer_kind    ? ui_layer_pipeline_count
                           : kind == ui_effect_kind ? ui_backdrop_pipeline_count
                                                    : ui_pipeline_count;
        const auto layout = *state->layout->physical->layout;
        const auto samples = signature.samples == VK_SAMPLE_COUNT_4_BIT ? 2u : signature.samples == VK_SAMPLE_COUNT_2_BIT ? 1u
                                                                                                                          : 0u;
        const auto color_index = count + usize(signature.has_depth_attachment ? 4 : 0);
        const bool colored = (description.kind & ui_color_glyph) != 0;
        const auto total = color_index + usize(colored);
        bool pending = false;
        for (usize i {}; i < total; ++i) {
            const auto recipe = i == color_index
                                    ? rstd_try(state->color_glyph_recipe(signature),
                                               Err(vk::GraphExecutionError { vk::GraphExecutionStage::Prepare, description.id }))
                                : !signature.has_depth_attachment ? state->recipes[i]
                                : i < count                       ? state->stencil_recipes[samples][i]
                                                                  : state->mask_recipes[samples][i - count];
            auto prepared = rstd_try(state->preparation->prepare(recipe, signature),
                                     Err(vk::GraphExecutionError { vk::GraphExecutionStage::Prepare,
                                                                   description.id,
                                                                   {},
                                                                   vk::GraphExecutionCause::Resource(rstd::move(_e)) }));
            if (prepared.status == vk::PipelineReadiness::Pending) {
                pending = true;
                continue;
            }
            if (prepared.error)
                return Err(vk::GraphExecutionError { vk::GraphExecutionStage::Prepare,
                                                     description.id,
                                                     {},
                                                     vk::GraphExecutionCause::Resource(prepared.error.take().unwrap()) });
            if (!prepared.pipeline || prepared.pipeline->pipeline->pipeline.layout != layout)
                return Err(vk::GraphExecutionError { vk::GraphExecutionStage::Prepare, description.id });
            pipelines.push(prepared.pipeline.take().unwrap());
        }
        if (pending)
            return Ok(vrento::PendingPreparation {});
        auto sampled = frame_vector<vrento::fg::ResourceVersion>();
        for (const auto &use : description.uses)
            if (use.access == rg::GraphAccess::Read && use.usage == rg::PassUsage::Sampled)
                sampled.push({ use.resource, use.version });
        usize ordinal {};
        for (const auto &input : desc.io.inputs) {
            if (input.usage != rg::PassUsage::Sampled)
                continue;
            const auto version = input.content.version();
            if (ordinal >= sampled.len() || sampled[ordinal] != version)
                return Err(vk::GraphExecutionError { vk::GraphExecutionStage::Schema, description.id, version.resource });
            ++ordinal;
        }
        if (ordinal != sampled.len() || ordinal != desc.sampled.len())
            return Err(vk::GraphExecutionError { vk::GraphExecutionStage::Schema, description.id });
        const auto pipeline = [&](usize index) {
            return *pipelines[index].pipeline->pipeline.handle;
        };
        RecordContext native {
            state->session.device().handle().Dispatch(),
            layout,
            pipeline(usize()),
            pipeline(usize(1)),
            pipeline(usize(2)),
            pipeline(usize(3)),
            pipeline(usize(4)),
            pipeline(usize(5)),
            pipeline(usize(6)),
            pipeline(usize(7))
        };
        if (colored)
            native.color_glyph = pipeline(color_index);
        if (signature.has_depth_attachment) {
            native.stencil_clip = pipeline(count);
            native.stencil_nonzero = pipeline(count + usize(1));
            native.stencil_evenodd = pipeline(count + usize(2));
            native.stencil_cover = pipeline(count + usize(3));
        }
        if (count >= ui_backdrop_pipeline_count) {
            native.backdrop_filter = pipeline(ui_pipeline_count);
            native.backdrop_composite = pipeline(ui_pipeline_count + usize(1));
        }
        if (count >= ui_layer_pipeline_count) {
            native.layer_mask = pipeline(ui_backdrop_pipeline_count);
            native.layer_blend = pipeline(ui_backdrop_pipeline_count + usize(1));
            native.layer_filter = pipeline(ui_backdrop_pipeline_count + usize(2));
        }
        return Ok(rstd::sync::Arc<dyn<vk::VulkanPass>>::make_in(memory_allocator(MemoryKind::RenderCache), UiDrawPass { assets.clone(), description.id, desc.sampled.clone(), rstd::sync::Arc<PassPipelines>::make_in(memory_allocator(MemoryKind::RenderCache), rstd::move(pipelines)), native }));
    }
};
struct ScopeBackend {
    vk::GraphicsScopeCache &cache;
    auto Prepare(const rg::GraphicsDescription &description, const vk::GraphPrepareContext &context)
        -> Result<vrento::vulkan::Preparation<rstd::sync::Arc<dyn<vk::PreparedGraphicsScope>>>,
                  vk::GraphExecutionError> {
        return cache.Prepare(description, context);
    }
};
auto copy_frame_path(const FramePath &path) -> FramePath {
    return { Path(path.path), path.stroke ? Some(path.stroke->clone()) : None<PathStroke>() };
}

void replay_resolved_block(OwnedFrame &frame, DrawScratch &scratch, MemoryVector<PaintItem> &items, const RetainedDrawBlock &block,
                           const FrameDrawPlacement &placement, Scalar scale_x, Scalar scale_y, bool culled) {
    const auto first = items.len();
    auto path_base = Index(scratch.paths.len().to_primitive());
    auto gradient_base = float(scratch.gradients.len().to_primitive());
    if (!block.paths.is_empty())
        scratch.paths.reserve(block.paths.len());
    if (!block.gradients.is_empty())
        scratch.gradients.reserve(block.gradients.len());
    for (const auto &path : block.paths)
        scratch.paths.push(copy_frame_path(path));
    for (const auto &gradient : block.gradients)
        scratch.gradients.push({ Gradient(gradient.gradient), placement.map_transform(gradient.draw) * gradient.paint });
    const bool translated = placement.translation != Point {};
    usize run {}, placed_until {}, snap {};
    float tx {}, ty {};
    auto place = [&](PaintItem &item, usize index) {
        if (translated) {
            if (index >= placed_until) {
                while (index >= block.placements[run].end)
                    ++run;
                const auto origin = block.placements[run].origin;
                const auto transform = placement.map_transform({ .tx = origin.x, .ty = origin.y });
                placed_until = block.placements[run].end;
                tx = float(transform.tx);
                ty = float(transform.ty);
            }
            item.data.row0[2] = tx;
            item.data.row1[2] = ty;
        }
        while (snap < block.snapped_images.len()) {
            const auto &image = block.snapped_images[snap];
            if (image.index > index)
                break;
            ++snap;
            if (image.index == index) {
                rectangle_values(item.data.rect, image_raster_destination(image.destination, placement.map_transform(image.transform), scale_x, scale_y));
                break;
            }
        }
        item.clip = placement.map_clip(item.clip);
        if (item.kind == DrawKind::Path)
            item.resource_index += path_base;
        if (item.gradient)
            item.data.uv[3] += gradient_base;
        frame.has_images |= item.kind == DrawKind::Image;
    };
    if (culled && !block.cull->all_visible) {
        items.reserve(block.cull->visible.len());
        for (auto i : block.cull->visible) {
            auto item = block.items[usize(i)];
            place(item, usize(i));
            items.push(rstd::move(item));
        }
    } else {
        items.extend_from_slice(block.items.as_slice());
        usize index {};
        for (auto &item : items.deref_mut().subslice(first, block.items.len()))
            place(item, index++);
    }
    if (culled && frame.options.batching) {
        for (const auto &batch : block.cull->batches) {
            items[first + usize(batch.first)].batch_count = batch.count;
            ++frame.stats.retained_batches;
            frame.stats.retained_batch_items += batch.count;
        }
    }
}

struct DrawTrace {
    struct Block {
        usize pass {};
        Serial id {}, draws {}, items {}, texts {}, glyphs {};
    };
    struct Replay {
        Serial visits {}, items {};
    };
    struct Text {
        usize pass {};
        Serial id {}, draw {}, glyphs {};
    };

    Serial blocks {}, retained_blocks {}, draws {}, texts {}, glyphs {}, repeated_visits {}, repeated_items {};
    Block largest[3] {};
    Text largest_text;
    Serial replay_id {};
    Replay most_replayed;
    RenderMap<Serial, Replay> replays = RenderMap<Serial, Replay>::make_in(memory_allocator(MemoryKind::RenderFrame));

    void record(usize pass, Serial id, slice<FrameDraw> source, Serial expanded) {
        Block block { pass, id, source.len().to_primitive(), expanded };
        ++blocks;
        draws += block.draws;
        if (id) {
            ++retained_blocks;
            if (auto found = replays.get_mut(id)) {
                auto &replay = **found;
                ++replay.visits;
                replay.items += expanded;
                ++repeated_visits;
                repeated_items += expanded;
                if (replay.visits > most_replayed.visits ||
                    (replay.visits == most_replayed.visits && replay.items > most_replayed.items)) {
                    most_replayed = replay;
                    replay_id = id;
                }
            } else {
                replays.insert(id, { 1, expanded });
            }
        }
        Serial draw_index {};
        for (const auto &draw : source) {
            if (draw.is_Text()) {
                const auto count = draw.as_Text().layout.glyphs().len().to_primitive();
                ++block.texts;
                block.glyphs += count;
                if (count > largest_text.glyphs)
                    largest_text = { pass, id, draw_index, count };
            }
            ++draw_index;
        }
        texts += block.texts;
        glyphs += block.glyphs;
        for (auto &rank : largest)
            if (block.items > rank.items)
                rstd::swap(rank, block);
    }

    void log(const OwnedFrame &frame, usize passes) const {
        const auto &stats = frame.stats;
        const auto id = stats.frame.id;
        const auto kept = stats.resolved_items - stats.surface_culled - stats.clip_culled;
        rstd::io::eprintln("Vui draw trace frame={} ui_revision={} extent={}x{} passes={} blocks={} retained_blocks={} "
                           "draws={} text_draws={} layout_glyphs={} items_before_cull={} items_after_cull={} "
                           "surface_culled={} clip_culled={} resolve_cache_hits={} cull_cache_hits={} "
                           "repeated_visits={} repeated_items={}",
                           id,
                           stats.frame.ui_revision,
                           frame.extent.width,
                           frame.extent.height,
                           passes,
                           blocks,
                           retained_blocks,
                           draws,
                           texts,
                           glyphs,
                           stats.resolved_items,
                           kept,
                           stats.surface_culled,
                           stats.clip_culled,
                           stats.retained_resolve_hits,
                           stats.retained_cull_hits,
                           repeated_visits,
                           repeated_items);
        if (largest_text.glyphs)
            rstd::io::eprintln("Vui draw trace frame={} largest_text pass={} block_id={} draw_index={} layout_glyphs={}",
                               id,
                               largest_text.pass,
                               largest_text.id,
                               largest_text.draw,
                               largest_text.glyphs);
        for (const auto &block : largest) {
            if (!block.items)
                break;
            rstd::io::eprintln("Vui draw trace frame={} top_block pass={} block_id={} draws={} text_draws={} "
                               "layout_glyphs={} items_before_cull={}",
                               id,
                               block.pass,
                               block.id,
                               block.draws,
                               block.texts,
                               block.glyphs,
                               block.items);
        }
        if (replay_id)
            rstd::io::eprintln("Vui draw trace frame={} most_replayed block_id={} visits={} items_before_cull={}",
                               id,
                               replay_id,
                               most_replayed.visits,
                               most_replayed.items);
    }
};

void set_luminance_coverage(DrawData &data, Color ink) {
    const auto rgb = licolor::to_encoded(licolor::LinearSrgb {
        f64(ink.r) / f64(ink.a),
        f64(ink.g) / f64(ink.a),
        f64(ink.b) / f64(ink.a) });
    const auto luma = rgb.r * f64(0.2126) + rgb.g * f64(0.7152) + rgb.b * f64(0.0722);
    const auto backdrop = licolor::to_linear(licolor::Srgb { f64(1) - luma }).r;
    const auto foreground = licolor::to_linear(licolor::Srgb { luma }).r;
    // Glyph draws use the radial slots for coverage; params.z carries the clip index.
    data.radial[0] = static_cast<float>(luma.to_primitive());
    data.radial[1] = static_cast<float>(backdrop.to_primitive());
    data.radial[2] = static_cast<float>((foreground - backdrop).to_primitive());
}

auto resolve_items(OwnedFrame &frame, DrawPreparation &prep, DrawBlockCache &retained, GlyphCache &cache, GlyphCache &color_cache,
                   Index max_extent,
                   const vk::DeviceSession &session, float raster_x, float raster_y, Index first_pass, DrawTrace *trace)
    -> Result<empty, Error> {
    auto surface = frame.plan.surface();
    const auto scale_x = frame.extent.width / surface.logical_size.width;
    const auto scale_y = frame.extent.height / surface.logical_size.height;
    auto raster_scale = rstd::cmp::max(scale_x, scale_y);
    if (!finite(raster_scale) || raster_scale <= 0)
        return Err(Error { Stage::State });
    auto coverage_scale = rstd::cmp::min(scale_x, scale_y);
    const bool luminance_adaptive = frame.options.glyph_coverage == GlyphCoverageMode::LuminanceAdaptive;
    for (auto pass = usize(first_pass); pass < frame.plan.pass_count(); ++pass) {
        const auto index = pass - usize(first_pass);
        if (frame.retained_layers[index].hit)
            continue;
        auto &items = prep.lists.logical[index];
        auto &runs = prep.scratch.retained_draws[index];
        struct LocalDraw {
            RetainedDrawBlock &block;
            Transform transform;
        };
        auto resolve_draw = [&](const FrameDraw &draw, const FrameDrawPlacement &placement, LocalDraw *local = nullptr) -> Result<empty, Error> {
            auto &output = local ? local->block.items : items;
            PaintItem item;
            item.data.surface[0] = static_cast<float>(surface.logical_size.width);
            item.data.surface[1] = static_cast<float>(surface.logical_size.height);
            item.data.surface[2] = static_cast<float>(coverage_scale);
            item.data.row0[3] = raster_x;
            item.data.row1[3] = raster_y;
            auto color = [&](Color c) {
                item.data.color[0] = c.r;
                item.data.color[1] = c.g;
                item.data.color[2] = c.b;
                item.data.color[3] = c.a;
            };
            auto gradient = [&](const GradientPaint &paint, Transform to_world) {
                item.gradient = true;
                if (local) {
                    auto &gradients = local->block.gradients;
                    item.data.uv[3] = float(gradients.len().to_primitive() + 1);
                    gradients.push({ Gradient(paint.gradient), to_world, paint.transform });
                } else {
                    item.data.uv[3] = float(prep.scratch.gradients.len().to_primitive() + 1);
                    prep.scratch.gradients.push({ Gradient(paint.gradient), to_world * paint.transform });
                }
                color(paint.modulation);
            };
            auto map_transform = [&](Transform transform) {
                if (!local)
                    return placement.map_transform(transform);
                local->transform = transform;
                return transform;
            };
            auto image_geometry = [&](const auto &value, Index width, Index height, Transform transform) {
                item.kind = DrawKind::Image;
                frame.has_images |= !local;
                item.blend = value.blend;
                item.sampling = value.sampling;
                item.data.image_edges = static_cast<unsigned>(value.edges);
                item.data.params[3] = value.clamp_source ? 1 : 0;
                color(value.tint);
                item.clip = placement.map_clip(value.clip);
                transform_values(item.data, transform);
                if (local && value.snap_to_pixel)
                    local->block.snapped_images.push({ output.len(), value.destination, transform });
                const auto destination = value.snap_to_pixel && !local
                                             ? image_raster_destination(value.destination, transform, scale_x, scale_y)
                                             : value.destination;
                rectangle_values(item.data.rect, destination);
                item.data.uv[0] = value.source.x / width;
                item.data.uv[1] = value.source.y / height;
                item.data.uv[2] = value.source.width / width;
                item.data.uv[3] = value.source.height / height;
                const f64 angle(value.radial.start_angle);
                item.data.radial[0] = angle.cos().to_primitive();
                item.data.radial[1] = angle.sin().to_primitive();
                item.data.radial[2] = (value.radial.clockwise ? 1 : -1) * value.radial.amount * 6.283185307179586;
                item.data.radial[3] = value.radial.amount;
            };
            if (draw.is_Shape()) {
                const auto &value = draw.as_Shape();
                const auto transform = map_transform(value.transform);
                shape_values(item.data.rect, item.data.radial, item.data.params[0], value.shape);
                color(value.color);
                transform_values(item.data, transform);
                item.data.params[1] = -1;
                if (value.border_width > 0) {
                    auto inner = value.shape.inset(value.border_width);
                    if (!inner.empty()) {
                        item.data.params[1] = static_cast<float>(value.border_width);
                        radii_values(item.data.uv, inner.radii);
                    }
                }
                item.clip = placement.map_clip(value.clip);
                if (value.gradient)
                    gradient(*value.gradient, transform);
            } else if (draw.is_LinearWave()) {
                const auto &value = draw.as_LinearWave();
                const auto &wave = value.stroke;
                rectangle_values(item.data.rect, wave.bounds());
                transform_values(item.data, map_transform(value.transform));
                color(value.color);
                item.clip = placement.map_clip(value.clip);
                item.data.params[0] = linear_wave_shape;
                item.data.params[1] = -1;
                item.data.uv[0] = static_cast<float>(wave.start.x);
                item.data.uv[1] = static_cast<float>(wave.start.y);
                item.data.uv[2] = static_cast<float>(wave.phase);
                item.data.radial[0] = static_cast<float>(wave.length);
                item.data.radial[1] = static_cast<float>(wave.radius);
                item.data.radial[2] = static_cast<float>(wave.amplitude);
                item.data.radial[3] = static_cast<float>(wave.wavelength);
            } else if (draw.is_Path()) {
                const auto &value = draw.as_Path();
                const auto transform = map_transform(value.transform);
                const auto bounds =
                    value.stroke ? value.stroke->bounds(value.path.bounds(), transform) : value.path.bounds();
                if (!bounds.valid() || bounds.width == 0 || bounds.height == 0 || transform.inverse().is_none())
                    return Ok(empty {});
                item.kind = DrawKind::Path;
                auto &paths = local ? local->block.paths : prep.scratch.paths;
                item.resource_index = static_cast<Index>(paths.len().to_primitive());
                paths.push(
                    FramePath { Path(value.path), value.stroke ? Some(value.stroke->clone()) : Option<PathStroke> {} });
                rectangle_values(item.data.rect, bounds);
                transform_values(item.data, transform);
                color(value.color);
                item.data.image_edges = value.rule == PathFillRule::EvenOdd ? 1 : 0;
                item.clip = placement.map_clip(value.clip);
                if (value.gradient)
                    gradient(*value.gradient, transform);
            } else if (draw.is_ShapeShadow()) {
                const auto &value = draw.as_ShapeShadow();
                shape_values(item.data.uv, item.data.radial, item.data.params[0], value.shape);
                rectangle_values(item.data.rect, value.bounds);
                // Fill is -1; a shadow encodes sigma below the fill and stroke range.
                item.data.params[1] = -2 - static_cast<float>(value.sigma);
                item.data.image_edges = value.outer ? 1 : 0;
                color(value.color);
                transform_values(item.data, map_transform(value.transform));
                item.clip = placement.map_clip(value.clip);
            } else if (draw.is_BackdropBlur()) {
                const auto &value = draw.as_BackdropBlur();
                if (value.transform.inverse().is_none())
                    return Ok(empty {});
                item.kind = DrawKind::BackdropComposite;
                item.sigma = value.sigma;
                shape_values(item.data.rect, item.data.radial, item.data.params[0], value.mask);
                transform_values(item.data, value.transform);
                item.clip = value.clip;
            } else if (draw.is_BackdropEffect()) {
                const auto &value = draw.as_BackdropEffect();
                const auto transform = placement.map_transform(value.transform);
                if (value.mask.empty() || !transform.is_invertible())
                    return Ok(empty {});
                item.kind = DrawKind::Effect;
                item.resource_index = Index(prep.scratch.custom_effects.len().to_primitive());
                shape_values(item.data.rect, item.data.radial, item.data.params[0], value.mask);
                transform_values(item.data, transform);
                item.clip = placement.map_clip(value.clip);
                prep.scratch.custom_effects.push(
                    FrameDraw::BackdropEffect(value.mask, value.effect, transform, item.clip, value.node));
            } else if (draw.is_Effect()) {
                const auto &value = draw.as_Effect();
                const auto transform = placement.map_transform(value.transform);
                if (value.shape.empty() || !transform.is_invertible())
                    return Ok(empty {});
                item.kind = DrawKind::Effect;
                item.resource_index = Index(prep.scratch.custom_effects.len().to_primitive());
                shape_values(item.data.rect, item.data.radial, item.data.params[0], value.shape);
                transform_values(item.data, transform);
                item.clip = placement.map_clip(value.clip);
                auto inputs = Vec<ResolvedEffectTexture>::with_capacity(value.inputs.len());
                for (const auto &input : value.inputs)
                    inputs.push(ResolvedEffectTexture(input));
                prep.scratch.custom_effects.push(FrameDraw::Effect(value.program, value.params, value.shape, transform, item.clip, value.node, value.backdrop, rstd::move(inputs)));
            } else if (draw.is_Composite()) {
                const auto &value = draw.as_Composite();
                item.kind = value.blend != LayerBlend::Normal ? DrawKind::LayerBlend
                            : value.mask != MaskMode::None    ? DrawKind::LayerMask
                                                              : DrawKind::Composite;
                item.source_target = value.source_pass - first_pass;
                if (value.mask_pass != no_clip)
                    item.mask_target = value.mask_pass - first_pass;
                if (value.filter) {
                    item.resource_index = static_cast<Index>(prep.scratch.layers.len().to_primitive() + 1);
                    prep.scratch.layers.push({ LayerFilter(*value.filter), value.region, value.effect_transform });
                }
                item.data.params[3] = 1;
                item.data.params[1] = static_cast<float>(value.opacity);
                item.data.params[0] = static_cast<float>(value.blend);
                item.data.uv[0] = static_cast<float>(value.mask);
                item.data.uv[1] = value.mask_space == LayerColorSpace::Srgb;
                item.data.uv[2] = value.blend_space == LayerColorSpace::Srgb;
                rectangle_values(item.data.rect, { 0, 0, surface.logical_size.width, surface.logical_size.height });
                item.data.color[2] = value.source_to_parent != Transform {};
                transform_values(item.data, value.source_to_parent);
                item.clip = value.clip;
            } else if (draw.is_Image()) {
                const auto &value = draw.as_Image();
                const auto transform = map_transform(value.transform);
                if (!value.destination.width || !value.destination.height || transform.inverse().is_none())
                    return Ok(empty {});
                item.image_id = value.data.id();
                item.retain_image = value.data.retain_on_gpu();
                image_geometry(value, value.data.width(), value.data.height(), transform);
            } else if (draw.is_ResidentImage()) {
                const auto &value = draw.as_ResidentImage();
                const auto transform = placement.map_transform(value.transform);
                if (!value.destination.width || !value.destination.height || transform.inverse().is_none() ||
                    !value.image.valid())
                    return Ok(empty {});
                item.resident_only = true;
                item.image_id = value.image.id();
                item.resource_index = Index(frame.resident_requests.len().to_primitive());
                frame.resident_requests.push({ value.image, value.ticket });
                image_geometry(value, value.image.width(), value.image.height(), transform);
            } else if (draw.is_External()) {
                const auto &value = draw.as_External();
                if (!value.destination.width || !value.destination.height || value.transform.inverse().is_none())
                    return Ok(empty {});
                auto native = NativeTextureFrame::get(value.frame);
                if (!native)
                    return Err(Error { Stage::ExternalContent });
                auto info = value.frame.info();
                bool hardware_srgb = info.format == ContentFormat::Rgba8Srgb || info.format == ContentFormat::Bgra8Srgb;
                bool decode = info.color_space == ContentColorSpace::Srgb && !hardware_srgb;
                if (value.sampling == ImageSampling::Linear && (decode || info.alpha == ContentAlpha::Straight))
                    return Err(Error { Stage::Unsupported });
                auto prepared = vrento::vulkan::validate_sampled_texture(session, native->native(), vrento::texture::Stages::Fragment, value.sampling == ImageSampling::Linear);
                if (prepared.is_err()) {
                    Error error { Stage::ExternalContent };
                    error.content = Some(tex::ErrorSnapshot::capture(prepared.unwrap_err()));
                    return Err(error);
                }
                Index index = static_cast<Index>(frame.externals.len().to_primitive());
                for (usize i {}; i < frame.externals.len(); ++i)
                    if (NativeTextureFrame::get(frame.externals[i].frame) == native) {
                        index = static_cast<Index>(i.to_primitive());
                        break;
                    }
                if (usize(index) == frame.externals.len())
                    frame.externals.push(ExternalBinding { value.frame, native->native(), {} });
                item.kind = DrawKind::External;
                item.blend = value.blend;
                item.data.image_edges = 15;
                color(value.tint);
                item.resource_index = index;
                item.sampling = value.sampling;
                item.clip = value.clip;
                transform_values(item.data, value.transform);
                rectangle_values(item.data.rect, value.destination);
                item.data.params[0] = decode ? 1 : 0;
                item.data.params[1] = info.alpha == ContentAlpha::Straight ? 1
                                      : info.alpha == ContentAlpha::Opaque ? 2
                                                                           : 0;
                item.data.uv[0] = value.source.x / info.width;
                item.data.uv[1] = value.source.y / info.height;
                item.data.uv[2] = value.source.width / info.width;
                item.data.uv[3] = value.source.height / info.height;
                if (info.origin == ContentOrigin::BottomLeft) {
                    item.data.uv[1] = 1 - item.data.uv[1];
                    item.data.uv[3] = -item.data.uv[3];
                }
            } else if (draw.is_Text()) {
                const auto &value = draw.as_Text();
                const auto transform = map_transform(value.transform);
                if (!value.effects.valid())
                    return Err(Error { Stage::Unsupported });
                const auto inverse = transform.inverse();
                if (!inverse)
                    return Ok(empty {});
                Option<Scalar> legacy_scale;
                auto device_scale = transform.a * raster_scale;
                const bool axis_aligned = transform.b == 0 && transform.c == 0 &&
                                          transform.a == transform.d && device_scale > 0 && device_scale <= 64;
                const bool local_raster = value.local_raster || placement.local_text_raster ||
                                          (local && local->block.local_text_raster);
                if (axis_aligned && !local_raster) {
                    // Only the glyph bitmap is quantized. Anchors and phases use the exact device transform.
                    constexpr Scalar steps = 1024;
                    device_scale = rstd::cmp::max(1.0, rstd::f64(device_scale * steps).round().to_primitive()) / steps;
                }
                item.kind = DrawKind::Glyph;
                item.clip = placement.map_clip(value.clip);
                transform_values(item.data, transform);
                struct Pass {
                    Color color;
                    Point offset;
                    Scalar outline;
                };
                const auto &effect = value.effects;
                Pass passes[] { { effect.shadow_color, effect.shadow_offset, effect.outline_width },
                                { effect.outline_width > 0 ? effect.outline_color : Color {}, {}, effect.outline_width },
                                { value.color, {}, 0 } };
                for (unsigned pass {}; pass < 3; ++pass) {
                    const auto &paint = passes[pass];
                    if ((pass < 2 && !paint.color.a) || (pass == 1 && !effect.outline_width))
                        continue;
                    for (const auto &glyph : value.layout.glyphs()) {
                        if (!glyph.drawable)
                            continue;
                        auto fill = pass == 2 ? value.colors.color(glyph.byte_start, paint.color) : paint.color;
                        if (!fill.a)
                            continue;
                        const auto ink = fill.modulate(value.tint);
                        color(ink);
                        const auto &font = value.layout.fonts()[usize(glyph.font)];
                        const auto native = font.supports_raster_options();
                        const auto glyph_color = font.glyph_color(glyph.glyph);
                        const bool device_capable = native && axis_aligned && glyph_color == vectext::GlyphColor::Monochrome;
                        const bool device = device_capable && !local_raster;
                        if (local && device_capable)
                            local->block.device_text = true;
                        const Point pen { value.origin.x + glyph.position.x + paint.offset.x,
                                          value.origin.y + glyph.position.y + paint.offset.y };
                        Point origin;
                        auto bitmap_scale = device ? device_scale : surface.scale;
                        Point raster_basis { bitmap_scale, bitmap_scale };
                        vectext::GlyphRasterOptions raster_options;
                        if (native) {
                            raster_options = font.native_raster_options(value.layout.hinting(), surface.scale);
                            const auto translation = local && device ? local->block.text_placement : Point {};
                            const auto position = device ? transform.map(pen) : pen;
                            const auto x = (position.x + translation.x) * (device ? scale_x : bitmap_scale);
                            const auto y = (position.y + translation.y) * (device ? scale_y : bitmap_scale);
                            const auto quarter = rstd::f64(x * 4 + .5).floor().to_primitive();
                            if (!finite(quarter) || !finite(y))
                                return Err(Error { Stage::Unsupported });
                            auto anchor_x = rstd::f64(x + .5).floor().to_primitive();
                            if (raster_options.supports_x_phase()) {
                                anchor_x = rstd::f64(quarter / 4).floor().to_primitive();
                                raster_options.x_phase = static_cast<unsigned>(quarter - anchor_x * 4);
                            }
                            const auto anchor_y = rstd::f64(y + .5).floor().to_primitive();
                            if (device) {
                                origin = inverse->map({ anchor_x / scale_x - translation.x,
                                                        anchor_y / scale_y - translation.y });
                                raster_basis = { scale_x * transform.a, scale_y * transform.d };
                            } else {
                                origin = { anchor_x / bitmap_scale, anchor_y / bitmap_scale };
                            }
                        } else {
                            if (!legacy_scale)
                                legacy_scale = Some(rstd_try(glyph_scale(transform, raster_scale)));
                            bitmap_scale = *legacy_scale;
                            raster_basis = { bitmap_scale, bitmap_scale };
                            origin = pen;
                        }
                        Option<GlyphEntry> colored;
                        if (pass == 2 && glyph_color == vectext::GlyphColor::Color)
                            colored = rstd_try(color_cache.resolve_color(font, glyph.glyph, bitmap_scale, max_extent, raster_options, ink));
                        item.kind = colored ? DrawKind::ColorGlyph : DrawKind::Glyph;
                        const auto entry = colored ? colored.unwrap()
                                                   : rstd_try(cache.resolve(font, glyph.glyph, bitmap_scale, max_extent, paint.outline * bitmap_scale, raster_options));
                        if (!entry.width || !entry.height)
                            continue;
                        item.data.radial[0] = -1.0f;
                        if (luminance_adaptive && !colored && ink.a > 0)
                            set_luminance_coverage(item.data, ink);
                        item.data.params[3] = 2;
                        item.sampling = ImageSampling::Linear;
                        item.resource_index = entry.page;
                        const auto &page = (item.kind == DrawKind::ColorGlyph ? color_cache : cache).pages[usize(entry.page)];
                        rectangle_values(item.data.rect,
                                         { origin.x + (entry.bearing.x - 1) / raster_basis.x,
                                           origin.y + (entry.bearing.y - 1) / raster_basis.y,
                                           (entry.width + 2) / raster_basis.x,
                                           (entry.height + 2) / raster_basis.y });
                        item.data.uv[0] = float(entry.x - 1) / page.width;
                        item.data.uv[1] = float(entry.y - 1) / page.height;
                        item.data.uv[2] = float(entry.width + 2) / page.width;
                        item.data.uv[3] = float(entry.height + 2) / page.height;
                        output.push(PaintItem(item));
                    }
                }
                return Ok(empty {});
            } else
                return Err(Error { Stage::Unsupported });
            output.push(rstd::move(item));
            return Ok(empty {});
        };
        auto resolve_block = [&](slice<FrameDraw> draws, const FrameDrawPlacement &placement, Serial id, slice<ClipInstance> local_clips) -> Result<empty, Error> {
            auto resolve = [&](const FrameDrawPlacement &world) -> Result<empty, Error> {
                items.reserve(draws.len());
                for (const auto &draw : draws)
                    rstd_try(resolve_draw(draw, world));
                return Ok(empty {});
            };
            const auto bounded = [](Scalar value) {
                return value >= -0x1p60 && value <= 0x1p60;
            };
            if (!id || !frame.options.retain_draw_blocks ||
                !bounded(placement.translation.x) || !bounded(placement.translation.y))
                return resolve(placement);
            const auto begin = items.len();
            auto *block = retained.get(id);
            if (block) {
                const auto whole_pixel = [](Scalar before, Scalar after, Scalar scale) {
                    const auto delta = (after - before) * scale;
                    // A snapped translation can lose precision on conversion back to logical coordinates.
                    const auto value = rstd::f64(delta);
                    return (value - value.round()).abs().to_primitive() <= 0x1p-28;
                };
                if (block->device_text) {
                    const bool same_raster = block->local_text_raster == placement.local_text_raster;
                    const bool same_phase = placement.local_text_raster ||
                                            (whole_pixel(block->text_placement.x, placement.translation.x, scale_x) &&
                                             whole_pixel(block->text_placement.y, placement.translation.y, scale_y));
                    if (!same_raster || !same_phase)
                        return resolve(placement);
                }
                const bool first_use = !retained.touched(*block);
                const auto count = block->items.len().to_primitive();
                const bool cull_hit =
                    frame.options.culling && block->cull &&
                    block->cull->matches(frame.plan.clips(), placement, frame.options.clip_elision);
                ++frame.stats.retained_resolve_hits;
                frame.stats.retained_resolve_items += count;
                if (cull_hit) {
                    ++frame.stats.retained_cull_hits;
                    frame.stats.retained_cull_items += count;
                    frame.stats.resolved_items += count;
                    frame.stats.surface_culled += block->cull->surface_culled;
                    frame.stats.clip_culled += block->cull->clip_culled;
                }
                replay_resolved_block(frame, prep.scratch, items, *block, placement, scale_x, scale_y, cull_hit);
                retained.touch(*block);
                // A second placement can replay the items but cannot replace the first cull snapshot.
                if (first_use || cull_hit)
                    runs.push({ begin, items.len(), id, placement, cull_hit });
                return Ok(empty {});
            }
            // Effects, external textures, and resident binding requests are resolved per frame.
            for (const auto &draw : draws)
                if (draw.is_Composite() || draw.is_BackdropBlur() || draw.is_BackdropEffect() || draw.is_Effect() ||
                    draw.is_External() || draw.is_ResidentImage())
                    return resolve(placement);
            RetainedDrawBlock prepared;
            prepared.items.reserve(draws.len());
            prepared.text_placement = placement.translation;
            prepared.local_text_raster = placement.local_text_raster;
            prepared.shape_clips = true;
            for (const auto &clip : local_clips)
                prepared.shape_clips &= !clip.path;
            for (const auto &draw : draws) {
                const auto start = prepared.items.len();
                LocalDraw local { prepared, {} };
                auto result = resolve_draw(draw, {}, &local);
                const auto &t = local.transform;
                const auto det = t.a * t.d - t.b * t.c;
                // An extreme transform can make inversion depend on translation overflow.
                if (!bounded(t.a) || !bounded(t.b) || !bounded(t.c) || !bounded(t.d) ||
                    !bounded(t.tx) || !bounded(t.ty) || (det != 0 && rstd::f64(det).abs().to_primitive() < 0x1p-60))
                    return resolve(placement);
                rstd_try(rstd::move(result));
                const auto end = prepared.items.len();
                if (start == end)
                    continue;
                const Point origin { t.tx, t.ty };
                if (!prepared.placements.is_empty() &&
                    prepared.placements[prepared.placements.len() - usize(1)].origin == origin)
                    prepared.placements[prepared.placements.len() - usize(1)].end = end;
                else
                    prepared.placements.push({ end, origin });
            }
            replay_resolved_block(frame, prep.scratch, items, prepared, placement, scale_x, scale_y, false);
            retained.insert(id, rstd::move(prepared));
            runs.push({ begin, items.len(), id, placement, false });
            return Ok(empty {});
        };
        rstd_try(frame.plan.for_each_draw_block(static_cast<Index>(pass.to_primitive()),
                                                [&](slice<FrameDraw> draws, const FrameDrawPlacement &placement, Serial id, slice<ClipInstance> local_clips)
                                                    -> Result<empty, Error> {
                                                    if (!trace)
                                                        return resolve_block(draws, placement, id, local_clips);
                                                    const auto begin = items.len();
                                                    const auto culled = frame.stats.surface_culled + frame.stats.clip_culled;
                                                    rstd_try(resolve_block(draws, placement, id, local_clips));
                                                    const auto skipped = frame.stats.surface_culled + frame.stats.clip_culled - culled;
                                                    trace->record(pass, id, draws, (items.len() - begin).to_primitive() + skipped);
                                                    return Ok(empty {});
                                                }));
    }
    return Ok(empty {});
}
auto cull_items(OwnedFrame &frame, DrawPreparation &prep, DrawBlockCache &retained, slice<GpuClip> clips,
                slice<visibility::ClipCoverage> coverage, float raster_x, float raster_y) -> Result<empty, Error> {
    RasterBounds surface { 0, 0, double(frame.extent.width), double(frame.extent.height) };
    for (usize pass {}; pass < prep.lists.logical.len(); ++pass) {
        auto &items = prep.lists.logical[pass];
        Option<visibility::QuadMapping> mapping;
        usize kept {};
        auto keep_item = [&](const PaintItem &item) -> Result<bool, Error> {
            float values[sizeof(DrawData) / sizeof(float)];
            rstd::mem::memcpy(values, &item.data, usize(sizeof(DrawData)));
            for (auto value : values)
                if (!finite(value))
                    return Err(Error { Stage::Unsupported });
            ++frame.stats.resolved_items;
            if (frame.options.culling) {
                const auto *clip = item.clip == no_clip ? nullptr : &coverage[usize(item.clip)];
                const auto keep = clip ? clip->keep && visibility::center_in(item.data, *clip->keep)
                                       : visibility::center_on_surface(item.data);
                if (keep)
                    return Ok(true);
                if (mapping.is_none() || !mapping->matches(item.data))
                    mapping = Some(visibility::QuadMapping(item.data));
                auto bounds = mapping->quad(item.data, frame.extent);
                if (bounds.is_some() && visibility::outside(*bounds, surface)) {
                    ++frame.stats.surface_culled;
                    return Ok(false);
                }
                const auto pixels = bounds ? visibility::intersect(surface, *bounds) : surface;
                if (clip && (clip->empty || visibility::outside(pixels, clip->outer))) {
                    ++frame.stats.clip_culled;
                    return Ok(false);
                }
                for (auto index = item.clip; index != no_clip; index = coverage[usize(index)].parent) {
                    if (visibility::clipped(pixels, clips[usize(index)], coverage[usize(index)].tolerance, raster_x, raster_y)) {
                        ++frame.stats.clip_culled;
                        return Ok(false);
                    }
                }
            }
            return Ok(true);
        };
        auto scan = [&](usize begin, usize end, RetainedCull *result) -> Result<empty, Error> {
            for (auto i = begin; i < end; ++i)
                if (rstd_try(keep_item(items[i]))) {
                    if (result)
                        result->visible.push(Index((i - begin).to_primitive()));
                    if (kept != i)
                        items[kept] = rstd::move(items[i]);
                    ++kept;
                }
            return Ok(empty {});
        };
        usize cursor {};
        for (const auto &run : prep.scratch.retained_draws[pass]) {
            rstd_try(scan(cursor, run.begin, nullptr));
            cursor = run.end;
            if (run.culled) {
                const auto count = run.end - run.begin;
                if (kept != run.begin && count != usize())
                    rstd::ptr_::copy(ptr<PaintItem>::from_raw_parts(items.data() + run.begin.to_primitive()),
                                     mut_ptr<PaintItem>::from_raw_parts(items.data() + kept.to_primitive()),
                                     count);
                kept += count;
                continue;
            }
            auto *block = retained.get(run.retained_id);
            if (!block || !block->shape_clips || !frame.options.culling) {
                rstd_try(scan(run.begin, run.end, nullptr));
                continue;
            }
            auto result = RetainedCull::capture(frame.plan.clips(), run.placement, frame.options.clip_elision);
            const auto surface_culled = frame.stats.surface_culled;
            const auto clip_culled = frame.stats.clip_culled;
            rstd_try(scan(run.begin, run.end, result ? &*result : nullptr));
            if (result) {
                result->surface_culled = frame.stats.surface_culled - surface_culled;
                result->clip_culled = frame.stats.clip_culled - clip_culled;
                result->capture_batches(block->items.as_slice());
                result->all_visible = result->visible.len() == run.end - run.begin;
                if (result->all_visible)
                    result->visible = cache_vector<Index>();
            }
            block->cull = rstd::move(result);
        }
        rstd_try(scan(cursor, items.len(), nullptr));
        items.truncate(kept);
    }
    return Ok(empty {});
}

auto append_mesh(MemoryVector<PathVertex> &vertices, const PathMesh &mesh, usize limit) -> Result<MeshSpan, Error> {
    const auto size = vertices.len() + mesh.vertices.len();
    if (size > limit)
        return Err(Error::limit_exceeded("path_mesh_vertices"_str, size, limit));
    MeshSpan span { Index(vertices.len().to_primitive()), Index(mesh.vertices.len().to_primitive()) };
    vertices.extend_from_slice(mesh.vertices.as_slice());
    return Ok(span);
}

auto prepare_path_clips(OwnedFrame &frame, DrawLists &lists, MemoryVector<GpuClip> &clips, MemoryVector<PathVertex> &vertices,
                        float scale_x, float scale_y, usize limit) -> Result<empty, Error> {
    const auto sources = frame.plan.clips();
    bool has_paths = false;
    for (usize i {}; i < sources.len(); ++i) {
        if (!sources[i].path)
            continue;
        has_paths = true;
        clips[i].rect[2] = float(frame.extent.width);
        clips[i].rect[3] = float(frame.extent.height);
    }
    if (!has_paths)
        return Ok(empty {});
    auto &meshes = frame.gpu_mut().clip_meshes;
    meshes.resize_with(sources.len(), [] {
        return None<MeshSpan>();
    });
    auto used = frame_vector<bool>();
    used.resize(sources.len(), false);
    for (auto &items : lists.logical)
        for (auto &item : items)
            for (auto clip = item.clip; clip != no_clip; clip = sources[usize(clip)].parent)
                if (sources[usize(clip)].path) {
                    item.path_clip = clip;
                    used[usize(clip)] = true;
                    break;
                }
    for (usize i {}; i < sources.len(); ++i) {
        if (!used[i])
            continue;
        auto mesh = rstd_try(make_path_clip_mesh(sources, Index(i.to_primitive()), scale_x, scale_y, limit - vertices.len()));
        if (!mesh)
            continue;
        meshes[i] = Some(rstd_try(append_mesh(vertices, *mesh, limit)));
        auto &clip = clips[i];
        clip.params[2] = mesh->vertices.is_empty() ? 0 : 1;
        clip.rect[0] = float(mesh->bounds.left - 1);
        clip.rect[1] = float(mesh->bounds.top - 1);
        clip.rect[2] = float(mesh->bounds.right + 1);
        clip.rect[3] = float(mesh->bounds.bottom + 1);
    }
    return Ok(empty {});
}

struct PathMeshCache {
    struct Entry {
        Path path;
        Option<PathStroke> stroke;
        Transform linear;
        float scale_x, scale_y;
        PathMesh mesh;
        Option<MeshSpan> span;
        bool used;
    };
    RenderMap<const PathCommand *, Entry> entries =
        RenderMap<const PathCommand *, Entry>::make_in(memory_allocator(MemoryKind::RenderCache));
    usize bytes {};
    static auto same_stroke(const Option<PathStroke> &a, const Option<PathStroke> &b) -> bool {
        if (!a || !b)
            return a.is_some() == b.is_some();
        const auto dash_id = [](const Option<StrokeDash> &dash) {
            return dash ? dash->intervals().as_raw_ptr() : nullptr;
        };
        return a->width == b->width && a->cap == b->cap && a->join == b->join && a->miter_limit == b->miter_limit &&
               a->path_length == b->path_length && a->non_scaling == b->non_scaling &&
               dash_id(a->dashes) == dash_id(b->dashes);
    }
    void clear() {
        entries.clear();
        bytes = usize();
    }
    void begin_frame() {
        entries.retain([&](const auto &, auto &entry) {
            entry.span = None();
            if (entry.used) {
                entry.used = false;
                return true;
            }
            bytes -= entry.mesh.vertices.len() * usize(sizeof(PathVertex));
            return false;
        });
    }
};

auto prepare_paths(OwnedFrame &frame, DrawPreparation &prep, PathMeshCache &cache, MemoryVector<PathVertex> &vertices,
                   float scale_x, float scale_y, usize limit) -> Result<empty, Error> {
    cache.begin_frame();
    if (prep.scratch.paths.is_empty())
        return Ok(empty {});
    for (auto &items : prep.lists.logical) {
        usize kept {};
        auto keep = [&](usize index) {
            if (kept != index)
                items[kept] = rstd::move(items[index]);
            ++kept;
        };
        for (usize index {}; index < items.len(); ++index) {
            auto &item = items[index];
            if (item.kind != DrawKind::Path) {
                keep(index);
                continue;
            }
            auto &data = item.data;
            const Transform linear { Scalar(data.row0[0]) * scale_x, Scalar(data.row1[0]) * scale_y, Scalar(data.row0[1]) * scale_x, Scalar(data.row1[1]) * scale_y };
            const auto &path = prep.scratch.paths[usize(item.resource_index)];
            const auto key = path.path.commands().as_raw_ptr();
            Option<PathMesh> scratch;
            auto existing = cache.entries.get_mut(key);
            if (existing && ((**existing).linear != linear || (**existing).scale_x != scale_x ||
                             (**existing).scale_y != scale_y || !PathMeshCache::same_stroke((**existing).stroke, path.stroke))) {
                existing = None();
                cache.bytes -= cache.entries.remove(key)->mesh.vertices.len() * usize(sizeof(PathVertex));
            }
            if (existing) {
                ++frame.stats.path_mesh_hits;
            } else {
                ++frame.stats.path_mesh_builds;
                auto mesh = rstd_try(make_path_mesh(path.path, linear, path.stroke, scale_x, scale_y));
                const auto bytes = mesh.vertices.len() * usize(sizeof(PathVertex));
                if (!cache.entries.get(key) && cache.entries.len() < usize(128) &&
                    cache.bytes + bytes <= usize(2 * 1024 * 1024)) {
                    cache.bytes += bytes;
                    (void)cache.entries.insert(key, { path.path, path.stroke ? Some(path.stroke->clone()) : None<PathStroke>(), linear, scale_x, scale_y, rstd::move(mesh), None(), true });
                    existing = cache.entries.get_mut(key);
                } else {
                    scratch = Some(rstd::move(mesh));
                }
            }
            const auto &mesh = existing ? (**existing).mesh : *scratch;
            if (mesh.vertices.is_empty())
                continue;
            if (existing) {
                auto &entry = **existing;
                if (!entry.span)
                    entry.span = Some(rstd_try(append_mesh(vertices, mesh, limit)));
                item.mesh = *entry.span;
                entry.used = true;
            } else
                item.mesh = rstd_try(append_mesh(vertices, mesh, limit));
            item.mesh_mode = mesh.convex                        ? MeshMode::Direct
                             : data.image_edges && !path.stroke ? MeshMode::EvenOdd
                                                                : MeshMode::NonZero;
            const auto area = mesh.bounds;
            rectangle_values(data.rect, { (area.left - 1) / scale_x, (area.top - 1) / scale_y, (area.right - area.left + 2) / scale_x, (area.bottom - area.top + 2) / scale_y });
            transform_values(data, { 1, 0, 0, 1, data.row0[2], data.row1[2] });
            data.params[3] = 1;
            keep(index);
        }
        items.truncate(kept);
    }
    return Ok(empty {});
}

auto prepare_gradients(DrawPreparation &prep, MemoryVector<GradientWord> &words, usize max_words) -> Result<empty, Error> {
    words.clear();
    if (prep.scratch.gradients.is_empty())
        return Ok(empty {});
    for (auto &items : prep.lists.logical)
        for (auto &item : items) {
            if (!paints_geometry(item.kind) || item.data.uv[3] == 0 ||
                (item.kind == DrawKind::Shape && item.data.params[1] != -1))
                continue;
            const auto &paint = prep.scratch.gradients[usize(static_cast<unsigned>(item.data.uv[3]) - 1)];
            item.data.uv[3] = rstd_try(append_gradient(words, paint.gradient, paint.to_world, max_words));
            if (item.data.uv[3] == 0)
                for (auto &component : item.data.color)
                    component = 0;
        }
    return Ok(empty {});
}

void append_segment(DrawPreparation &prep, DrawSegment segment, usize list) {
    const auto &items = prep.lists[list];
    segment.list = list;
    for (usize draw {}; draw < items.len();) {
        const auto &paint = items[draw];
        draw += usize(paint.batch_count);
        segment.effects |= paint.kind == DrawKind::BackdropFilter || paint.kind == DrawKind::BackdropComposite;
        segment.layers |= layer_composite(paint.kind) || paint.kind == DrawKind::LayerFilter;
    }
    prep.scratch.segments.push(rstd::move(segment));
}

void append_single(DrawPreparation &prep, Index target, PaintItem paint) {
    const auto list = prep.next_list();
    prep.lists[list].push(rstd::move(paint));
    append_segment(prep, { target, 1, rg::AttachmentLoad::Clear }, list);
}


auto add_effect_target(OwnedFrame &, Target) -> Index;
auto effect_roi(RasterBounds, VkExtent2D) -> Rect;
auto raster_bounds(VkRect2D) -> RasterBounds;
auto raster_area(Rect) -> VkRect2D;

void append_effect(DrawPreparation &prep, DrawKind kind, DrawData data, Index target, PassSample source,
                   PassSample second = {}) {
    PaintItem paint;
    paint.data = data;
    paint.kind = kind;
    paint.source_target = source.target;
    paint.source_version = source.version;
    paint.original_target = second.target;
    paint.original_version = second.version;
    append_single(prep, target, rstd::move(paint));
}

auto effect_quad(const OwnedFrame &frame, const Option<Rect> &region = {}, Transform transform = {}) -> DrawData {
    const auto size = frame.plan.surface().logical_size;
    DrawData data {};
    data.surface[0] = static_cast<float>(size.width);
    data.surface[1] = static_cast<float>(size.height);
    data.row0[3] = frame.extent.width / data.surface[0];
    data.row1[3] = frame.extent.height / data.surface[1];
    data.surface[2] = rstd::cmp::min(data.row0[3], data.row1[3]);
    rectangle_values(data.rect, region ? *region : Rect { 0, 0, size.width, size.height });
    transform_values(data, region ? transform : Transform {});
    data.params[3] = 1;
    return data;
}

auto layer_filter(OwnedFrame &frame, DrawPreparation &prep, vk::TextureContext &textures, const FrameLayer &layer, PassSample source,
                  MemoryVector<GradientWord> &constants, usize max_words) -> Result<PassSample, Error> {
    const auto steps = layer.filter.steps();
    auto &inputs = prep.scratch.filter_inputs;
    inputs.clear();
    inputs.reserve(steps.len() + usize(2));
    inputs.push(PassSample(source));
    inputs.push(PassSample {});
    auto prepare = [&](DrawData data, PassSample a, PassSample b = {}, bool generates_pixels = false)
        -> Result<PassSample, Error> {
        const auto &first = frame.gpu->targets[usize(a.target)];
        data.uv[2] = float(first.origin.x);
        data.uv[3] = float(first.origin.y);
        auto bounds = raster_bounds({ first.origin, first.extent });
        if (b.target != no_clip) {
            const auto &second = frame.gpu->targets[usize(b.target)];
            data.radial[0] = float(second.origin.x);
            data.radial[1] = float(second.origin.y);
            bounds = raster_bounds(enclosing_rect({ first.origin, first.extent }, { second.origin, second.extent }));
        }
        const auto surface = raster_bounds({ {}, frame.extent });
        const auto region = visibility::QuadMapping(data).quad(data, frame.extent).unwrap_or(surface);
        switch (unsigned(data.params[0])) {
        case unsigned(FilterKind::Blur): {
            const auto x = f32(data.color[0]).abs().to_primitive() * double(data.color[3]) + 1;
            const auto y = f32(data.color[1]).abs().to_primitive() * double(data.color[3]) + 1;
            bounds = { bounds.left - x, bounds.top - y, bounds.right + x, bounds.bottom + y };
            break;
        }
        case unsigned(FilterKind::Offset):
            bounds = { bounds.left + data.uv[0] - 1, bounds.top + data.uv[1] - 1, bounds.right + data.uv[0] + 1, bounds.bottom + data.uv[1] + 1 };
            break;
        default:
            break;
        }
        auto area = raster_area(effect_roi(generates_pixels ? region : visibility::intersect(bounds, region), frame.extent));
        if (!area.extent.width || !area.extent.height)
            area = { {}, { 1, 1 } };
        const bool local = !same_rect(area, { {}, frame.extent });
        auto target = rstd_try(frame.gpu->resources->lock().unwrap()->target(textures, area.extent, vrento::TextureFormat::RGBA8_SRGB, TargetUse::Layer));
        target.origin = area.offset;
        target.surface_coordinates = local;
        const auto destination = add_effect_target(frame, rstd::move(target));
        append_effect(prep, DrawKind::LayerFilter, data, destination, a, b);
        return Ok(PassSample { destination, 1 });
    };
    auto input = [&](Index index) -> Result<PassSample, Error> {
        if (usize(index) >= inputs.len())
            return Err(Error { Stage::State });
        if (index == 1 && inputs[usize(1)].target == no_clip) {
            auto data = effect_quad(frame);
            data.params[0] = 7; // SourceAlpha
            data.radial[3] = 0;
            inputs[usize(1)] = rstd_try(prepare(data, source));
        }
        return Ok(PassSample(inputs[usize(index)]));
    };
    for (const auto &step : steps) {
        const auto first = step.kind == FilterKind::Flood ? source : rstd_try(input(step.input));
        const auto region = step.region ? step.region : layer.region;
        auto data = effect_quad(frame, region, layer.effect_transform);
        data.params[0] = static_cast<float>(step.kind);
        data.radial[3] = step.srgb;
        const auto pixel_vector = [&](Scalar x, Scalar y) -> Point {
            const auto &t = layer.effect_transform;
            return { (t.a * x + t.c * y) * data.row0[3], (t.b * x + t.d * y) * data.row1[3] };
        };
        auto output = first;
        switch (step.kind) {
        case FilterKind::Blur: {
            const Point deviation[] { pixel_vector(step.x, 0), pixel_vector(0, step.y) };
            const auto x = f64(deviation[0].x).hypot(f64(deviation[0].y)).to_primitive();
            const auto y = f64(deviation[1].x).hypot(f64(deviation[1].y)).to_primitive();
            const auto radius_x = f64(3 * x).ceil().to_primitive();
            const auto radius_y = f64(3 * y).ceil().to_primitive();
            if (!finite(radius_x) || !finite(radius_y) || radius_x > 0x1p24 || radius_y > 0x1p24)
                return Err(Error { Stage::Unsupported });
            const Scalar sigma[] { x, y };
            const Scalar radius[] { radius_x, radius_y };
            Option<Rect> horizontal_region;
            if (x > 0 && y > 0 && region) {
                const auto pixels = Transform { data.row0[3], 0, 0, data.row1[3] } * layer.effect_transform;
                if (auto local = pixels.inverse()) {
                    const auto dx = f64(local->a).abs().to_primitive() + f64(local->c).abs().to_primitive();
                    const auto dy = f64(local->b).abs().to_primitive() + f64(local->d).abs().to_primitive() +
                                    radius_y / y * step.y;
                    const Rect expanded { region->x - dx, region->y - dy, region->width + 2 * dx, region->height + 2 * dy };
                    if (expanded.valid())
                        horizontal_region = Some(Rect(expanded));
                }
            }
            for (unsigned axis = 0; axis < 2; ++axis) {
                if (sigma[axis] == 0)
                    continue;
                auto stage = axis == 0 && y > 0 ? effect_quad(frame, horizontal_region, layer.effect_transform) : data;
                stage.radial[3] = step.srgb;
                stage.color[0] = static_cast<float>(deviation[axis].x / sigma[axis]);
                stage.color[1] = static_cast<float>(deviation[axis].y / sigma[axis]);
                stage.color[2] = static_cast<float>(sigma[axis]);
                stage.color[3] = static_cast<float>(radius[axis]);
                output = rstd_try(prepare(stage, output));
            }
            if (x == 0 && y == 0 && region) {
                data.params[0] = static_cast<float>(FilterKind::Offset);
                output = rstd_try(prepare(data, first));
            }
            break;
        }
        case FilterKind::Offset: {
            const auto offset = pixel_vector(step.x, step.y);
            data.uv[0] = static_cast<float>(offset.x);
            data.uv[1] = static_cast<float>(offset.y);
            if (!finite(data.uv[0]))
                return Err(Error::limit_exceeded("layer_offset_x_pixel_magnitude"_str, f64(offset.x).abs(), f32::MAX));
            if (!finite(data.uv[1]))
                return Err(Error::limit_exceeded("layer_offset_y_pixel_magnitude"_str, f64(offset.y).abs(), f32::MAX));
            output = rstd_try(prepare(data, first));
            break;
        }
        case FilterKind::ColorMatrix: {
            const auto words = constants.len() + usize(5);
            if (words > max_words)
                return Err(Error::limit_exceeded("layer_color_matrix_buffer_words"_str, words, max_words));
            data.uv[0] = static_cast<float>(constants.len().to_primitive());
            for (unsigned i = 0; i < 20; i += 5)
                constants.push({ { step.matrix[i], step.matrix[i + 1], step.matrix[i + 2], step.matrix[i + 3] } });
            constants.push({ { step.matrix[4], step.matrix[9], step.matrix[14], step.matrix[19] } });
            output = rstd_try(prepare(data, first, {}, step.matrix[19] > 0));
            break;
        }
        case FilterKind::Flood:
            data.color[0] = step.color.r;
            data.color[1] = step.color.g;
            data.color[2] = step.color.b;
            data.color[3] = step.color.a;
            output = rstd_try(prepare(data, first, {}, step.color.a > 0));
            break;
        case FilterKind::Composite:
        case FilterKind::Merge:
        case FilterKind::Blend: {
            const auto second = rstd_try(input(step.input2));
            data.params[1] = step.kind == FilterKind::Blend   ? static_cast<float>(step.blend)
                             : step.kind == FilterKind::Merge ? static_cast<float>(FilterComposite::Over)
                                                              : static_cast<float>(step.composite);
            for (unsigned i = 0; i < 4; ++i)
                data.color[i] = step.arithmetic[i];
            output = rstd_try(prepare(data, first, second, step.kind == FilterKind::Composite && step.composite == FilterComposite::Arithmetic && step.arithmetic[3] > 0));
            break;
        }
        }
        inputs.push(rstd::move(output));
    }
    return Ok(steps.is_empty() ? PassSample(source) : inputs.pop().unwrap());
}

auto effect_texture(OwnedFrame &frame, const vk::DeviceSession &session,
                    const ResolvedEffectTexture &input, EffectGeometry::Input &gpu) -> Result<EffectInput, Error> {
    Index width {}, height {};
    bool flip {};
    EffectInput result { .sampling = input.sampling };
    if (input.source.is_Image()) {
        const auto &image = input.source.as_Image().data;
        width = image.width();
        height = image.height();
        result.image_id = image.id();
        result.retain_image = image.retain_on_gpu();
    } else {
        const auto &value = input.source.as_Frame().frame;
        const auto info = value.info();
        const auto *native = NativeTextureFrame::get(value);
        const auto srgb = info.format == ContentFormat::Rgba8Srgb || info.format == ContentFormat::Bgra8Srgb;
        if (!native || (info.color_space == ContentColorSpace::Srgb && !srgb) ||
            (info.alpha != ContentAlpha::Premultiplied && info.format != ContentFormat::R11G11B10Float))
            return Err(Error { Stage::ExternalContent });
        for (const auto &target : frame.gpu->targets)
            if (target.image.identity() == native->native().texture().identity())
                return Err(Error { Stage::ExternalContent });
        auto valid = vk::validate_sampled_texture(session, native->native(), tex::Stages::Fragment, input.sampling == ImageSampling::Linear);
        if (valid.is_err())
            return Err(Error::texture(Stage::ExternalContent, valid.unwrap_err()));
        result.kind = DrawKind::External;
        for (; usize(result.index) < frame.externals.len(); ++result.index)
            if (NativeTextureFrame::get(frame.externals[usize(result.index)].frame) == native)
                break;
        if (usize(result.index) == frame.externals.len())
            frame.externals.push({ value, native->native(), {}, {} });
        width = info.width;
        height = info.height;
        flip = info.origin == ContentOrigin::BottomLeft;
    }
    const auto rect = input.source_pixels;
    gpu.uv.row0[0] = rect.width / width;
    gpu.uv.row0[2] = rect.x / width;
    gpu.uv.row1[1] = (flip ? -rect.height : rect.height) / height;
    gpu.uv.row1[2] = flip ? 1 - rect.y / height : rect.y / height;
    gpu.bounds[0] = rect.x / width;
    gpu.bounds[2] = (rect.x + rect.width) / width;
    gpu.bounds[1] = flip ? 1 - (rect.y + rect.height) / height : rect.y / height;
    gpu.bounds[3] = flip ? 1 - rect.y / height : (rect.y + rect.height) / height;
    gpu.extent[0] = float(width);
    gpu.extent[1] = float(height);
    gpu.extent[2] = 1.f / width;
    gpu.extent[3] = 1.f / height;
    return Ok(result);
}

auto effect_sampleable(const Target &target) -> bool {
    const auto desc = target.view.description();
    return tex::has(target.image.description().usage, tex::Usage::Sampled) && desc.dimension == tex::Dimension::D2 &&
           desc.range.mip_count == 1 && desc.range.layer_count == 1;
}

auto effect_roi(RasterBounds b, VkExtent2D extent) -> Rect {
    b = visibility::intersect(b, { 0, 0, double(extent.width), double(extent.height) });
    if (b.left >= b.right || b.top >= b.bottom)
        return {};
    const auto x = f64(b.left).floor().to_primitive(), y = f64(b.top).floor().to_primitive();
    return { x, y, f64(b.right).ceil().to_primitive() - x, f64(b.bottom).ceil().to_primitive() - y };
}

auto raster_bounds(VkRect2D area) -> RasterBounds {
    return { double(area.offset.x), double(area.offset.y), double(area.offset.x) + area.extent.width, double(area.offset.y) + area.extent.height };
}

auto raster_area(Rect rect) -> VkRect2D {
    return { { int(rect.x), int(rect.y) }, { unsigned(rect.width), unsigned(rect.height) } };
}

using RetainedLayers = MemoryVector<RetainedLayer>;

auto layer_raster(const OwnedFrame &frame) -> LayerRaster {
    return { frame.plan.surface(), { frame.extent.width, frame.extent.height }, frame.options.glyph_coverage };
}

auto find_layer(slice<RetainedLayer> layers, const RetainedLayerSource &source) -> const RetainedLayer * {
    for (const auto &candidate : layers)
        if (candidate.source.scene == source.scene && candidate.source.node == source.node)
            return &candidate;
    return nullptr;
}

void select_layer_hits(OwnedFrame &frame, slice<RetainedLayer> cache, Index first_pass) {
    frame.retained_layers.resize_with(frame.plan.pass_count() - usize(first_pass), [] {
        return LayerUse {};
    });
    if (!frame.retain_layer_pixels)
        return;
    const auto raster = layer_raster(frame);
    for (usize pass = usize(first_pass); pass < frame.plan.pass_count(); ++pass) {
        const auto source = frame.plan.retained_layer(Index(pass.to_primitive()));
        if (!source)
            continue;
        const auto *entry = find_layer(cache, *source);
        if (!entry || entry->source != *source || entry->raster != raster || !entry->color->target.image.check().is_ok())
            continue;
        auto &use = frame.retained_layers[pass - usize(first_pass)];
        use.entry = Some(RetainedLayer { entry->source, entry->raster, entry->color.clone(), {} });
        if (entry->shapes)
            use.entry->shapes = Some(entry->shapes->clone());
        use.hit = true;
        ++frame.stats.retained_layer_hits;
    }
}

auto layer_shapes(slice<PaintItem> items, VkExtent2D extent)
    -> Option<rstd::sync::Arc<LayerShapes>> {
    if (items.len() > usize(4096))
        return None();
    auto shapes = cache_vector<LayerShape>();
    shapes.reserve(items.len());
    for (const auto &paint : items) {
        if (paint.kind != DrawKind::Shape || paint.gradient || paint.clip != no_clip)
            return None();
        const auto bounds = visibility::QuadMapping(paint.data).quad(paint.data, extent);
        if (!bounds)
            return None();
        shapes.push({ paint.data, raster_area(effect_roi(*bounds, extent)) });
    }
    return Some(rstd::sync::Arc<LayerShapes>::make_in(memory_allocator(MemoryKind::RenderCache), rstd::move(shapes)));
}

auto layer_damage(slice<LayerShape> before, slice<LayerShape> after, VkRect2D area) -> Option<VkRect2D> {
    VkRect2D changed {};
    const auto add = [&](VkRect2D item) {
        if (item.extent.width && item.extent.height)
            changed = changed.extent.width ? enclosing_rect(changed, item) : item;
    };
    const auto common = rstd::cmp::min(before.len(), after.len());
    for (usize i {}; i < common; ++i) {
        if (!rstd::mem::memcmp(&before[i].data, &after[i].data, usize(sizeof(DrawData))))
            continue;
        add(before[i].area);
        add(after[i].area);
    }
    for (usize i = common; i < before.len(); ++i)
        add(before[i].area);
    for (usize i = common; i < after.len(); ++i)
        add(after[i].area);
    changed = intersecting_rect(changed, area);
    if (!changed.extent.width || !changed.extent.height || same_rect(changed, area))
        return None();
    changed.offset.x -= area.offset.x;
    changed.offset.y -= area.offset.y;
    return Some(VkRect2D(changed));
}

auto prepare_retained_layer(OwnedFrame &frame, slice<PaintItem> items, usize index, Index first_pass, VkRect2D area,
                            slice<RetainedLayer> cache, vk::TextureContext &textures, Serial &budget)
    -> Result<empty, Error> {
    auto &use = frame.retained_layers[index];
    if (use.hit || !frame.retain_layer_pixels)
        return Ok(empty {});
    const auto source = frame.plan.retained_layer(first_pass + Index(index.to_primitive()));
    if (!source || items.is_empty())
        return Ok(empty {});
    for (const auto &paint : items)
        if (!paints_geometry(paint.kind) && !is_glyph(paint.kind))
            return Ok(empty {});
    const auto bytes = target_bytes(area.extent, vrento::TextureFormat::RGBA8_SRGB, 1);
    if (bytes > budget)
        return Ok(empty {});
    const auto *old = find_layer(cache, *source);
    const auto raster = layer_raster(frame);
    const bool local = !same_rect(area, { {}, frame.extent });
    auto shapes = layer_shapes(items, frame.extent);
    auto backing = None<rstd::sync::Arc<RetainedLayerTarget>>();
    if (old && old->color->target.image.check().is_ok()) {
        const auto &target = old->color->target;
        if (target.extent.width == area.extent.width && target.extent.height == area.extent.height &&
            target.origin.x == area.offset.x && target.origin.y == area.offset.y && target.surface_coordinates == local) {
            backing = Some(old->color.clone());
            if (old->raster == raster && old->shapes && shapes)
                use.damage = layer_damage((*old->shapes)->as_slice(), (**shapes).as_slice(), area);
        }
    }
    if (!backing) {
        auto target = rstd_try(frame.gpu->resources->lock().unwrap()->target(textures, area.extent, vrento::TextureFormat::RGBA8_SRGB, TargetUse::Layer));
        target.origin = area.offset;
        target.surface_coordinates = local;
        backing = Some(rstd::sync::Arc<RetainedLayerTarget>::make_in(memory_allocator(MemoryKind::RenderCache),
                                                                     frame.gpu->resources.clone(),
                                                                     rstd::move(target)));
    }
    budget -= bytes;
    use.entry = Some(RetainedLayer { *source, raster, backing.take().unwrap(), rstd::move(shapes) });
    ++frame.stats.retained_layer_updates;
    if (use.damage)
        ++frame.stats.retained_layer_partial_updates;
    const auto dirty = use.damage ? use.damage->extent : area.extent;
    frame.stats.retained_layer_dirty_pixels += Serial(dirty.width) * dirty.height;
    return Ok(empty {});
}

auto layer_areas(OwnedFrame &frame, DrawPreparation &prep, usize scene_target, slice<GpuClip> clips,
                 slice<visibility::ClipCoverage> coverage) -> MemoryVector<VkRect2D> {
    const VkRect2D full { {}, frame.extent };
    const auto surface = raster_bounds(full);
    auto result = frame_vector<VkRect2D>();
    result.resize(prep.lists.logical.len(), full);
    for (auto &items : prep.lists.logical)
        for (auto &paint : items)
            if (paint.kind == DrawKind::BackdropComposite) {
                paint.resource_index = Index(prep.scratch.backdrops.len().to_primitive());
                prep.scratch.backdrops.push(BackdropBlur::plan(paint.data, paint.sigma, frame.plan.surface().logical_size, frame.extent, clips, coverage, paint.clip));
            }
    for (auto i = prep.lists.logical.len(); i > usize(1); --i) {
        const auto index = i - usize(1);
        if (index == scene_target)
            continue;
        const auto &retained = frame.retained_layers[index];
        if (retained.hit) {
            const auto &target = retained.entry->color->target;
            result[index] = { target.origin, target.extent };
            continue;
        }
        VkRect2D area {};
        for (const auto &paint : prep.lists.logical[index]) {
            if (paint.kind == DrawKind::Effect) {
                area = full;
                break;
            }
            auto bounds = visibility::QuadMapping(paint.data).quad(paint.data, frame.extent).unwrap_or(surface);
            if (paint.kind == DrawKind::Composite || layer_composite(paint.kind)) {
                bounds = paint.resource_index ? surface : raster_bounds(result[usize(paint.source_target)]);
                if (paint.kind == DrawKind::Composite && paint.data.color[2] != 0) {
                    auto mapped = paint.data;
                    rectangle_values(mapped.rect, { bounds.left / mapped.row0[3], bounds.top / mapped.row1[3],
                                                    (bounds.right - bounds.left) / mapped.row0[3],
                                                    (bounds.bottom - bounds.top) / mapped.row1[3] });
                    bounds = visibility::QuadMapping(mapped).quad(mapped, frame.extent).unwrap_or(surface);
                }
                if (paint.mask_target != no_clip)
                    bounds = visibility::intersect(bounds, raster_bounds(result[usize(paint.mask_target)]));
            }
            if (paint.clip != no_clip && !coverage.is_empty()) {
                const auto &clip = coverage[usize(paint.clip)];
                if (clip.empty)
                    continue;
                bounds = visibility::intersect(bounds, clip.outer);
            }
            if (paint.kind == DrawKind::BackdropComposite) {
                const auto &capture = prep.scratch.backdrops[usize(paint.resource_index)];
                if (!capture)
                    continue;
                bounds = raster_bounds({ { int(capture->x), int(capture->y) }, capture->capture });
            }
            const auto rect = raster_area(effect_roi(bounds, frame.extent));
            if (!rect.extent.width || !rect.extent.height)
                continue;
            area = area.extent.width ? enclosing_rect(area, rect) : rect;
        }
        result[index] = area.extent.width ? area : VkRect2D { {}, { 1, 1 } };
    }
    return result;
}

void composite_area(OwnedFrame &frame, PaintItem &paint) {
    const auto &source = frame.gpu->targets[usize(paint.source_target)];
    auto bounds = raster_bounds({ source.origin, source.extent });
    if (paint.mask_target != no_clip) {
        const auto &mask = frame.gpu->targets[usize(paint.mask_target)];
        bounds = visibility::intersect(bounds, raster_bounds({ mask.origin, mask.extent }));
        paint.data.radial[2] = float(mask.origin.x);
        paint.data.radial[3] = float(mask.origin.y);
    }
    const auto &data = paint.data;
    rectangle_values(paint.data.rect, { bounds.left / data.row0[3], bounds.top / data.row1[3], rstd::cmp::max(0.0, bounds.right - bounds.left) / data.row0[3], rstd::cmp::max(0.0, bounds.bottom - bounds.top) / data.row1[3] });
    if (paint.kind == DrawKind::Composite) {
        paint.data.color[0] = float(source.origin.x);
        paint.data.color[1] = float(source.origin.y);
    } else {
        paint.data.radial[0] = float(source.origin.x);
        paint.data.radial[1] = float(source.origin.y);
    }
}

auto effect_output(const OwnedFrame &frame, const PaintItem &paint, slice<visibility::ClipCoverage> clips) -> Rect {
    auto bounds = visibility::QuadMapping(paint.data).quad(paint.data, frame.extent);
    if (!bounds)
        return {};
    return effect_roi(paint.clip != no_clip && !clips.is_empty()
                          ? visibility::intersect(*bounds, clips[usize(paint.clip)].outer)
                          : *bounds,
                      frame.extent);
}

auto effect_mapping(EffectMapping &out, Transform value) -> bool {
    out.row0[0] = float(value.a);
    out.row0[1] = float(value.c);
    out.row0[2] = float(value.tx);
    out.row1[0] = float(value.b);
    out.row1[1] = float(value.d);
    out.row1[2] = float(value.ty);
    return finite(out.row0[0]) && finite(out.row0[1]) && finite(out.row0[2]) && finite(out.row1[0]) &&
           finite(out.row1[1]) && finite(out.row1[2]);
}

auto add_effect_target(OwnedFrame &frame, Target target) -> Index {
    const auto index = Index(frame.gpu->targets.len().to_primitive());
    frame.gpu_mut().targets.push(rstd::move(target));
    frame.textures.push({});
    return index;
}
auto target_signature(const OwnedFrame &frame, Index target) -> vk::RenderPassResourceDesc {
    vk::RenderPassResourceDesc signature;
    signature.color_format = vk::ToVkType(frame.gpu->targets[usize(target)].image.description().format);
    if (usize(target) < frame.path_attachments.len()) {
        const auto paths = frame.path_attachments[usize(target)];
        if (paths.stencil != no_clip) {
            const auto &stencil = frame.gpu->targets[usize(paths.stencil)].image.description();
            signature.has_depth_attachment = true;
            signature.depth_format = vk::ToVkType(stencil.format);
            signature.samples = VkSampleCountFlagBits(stencil.samples);
            signature.has_resolve_attachment = paths.multisample != no_clip;
        }
    }
    return signature;
}

auto append_custom_pass(OwnedFrame &frame, DrawPreparation &prep, UiAssets &assets, Index target, EffectPacket packet,
                        const EffectGeometry &geometry, const EffectProgram &program, const EffectParams &params)
    -> Index {
    const auto alignment =
        rstd::cmp::max(Serial(16), Serial(assets.session.device().limits().minUniformBufferOffsetAlignment));
    const auto aligned = [alignment](Serial offset) { return (offset + alignment - 1) / alignment * alignment; };
    auto &uniforms = prep.scratch.effect_uniforms;
    packet.geometry_size = EffectGeometry::size(program.layout());
    packet.geometry_offset = aligned(uniforms.len().to_primitive());
    const auto bytes = params.bytes();
    packet.params_size = Index(bytes.len().to_primitive());
    auto end = packet.geometry_offset + packet.geometry_size;
    if (packet.params_size) {
        packet.params_offset = aligned(end);
        end = packet.params_offset + packet.params_size;
    }
    uniforms.resize(usize(end), 0);
    auto *data = uniforms.as_mut_slice().as_raw_ptr();
    rstd::mem::memcpy(data + packet.geometry_offset, &geometry, usize(packet.geometry_size));
    if (packet.params_size)
        rstd::mem::memcpy(data + packet.params_offset, bytes.as_raw_ptr(), bytes.len());
    PaintItem filter;
    filter.kind = DrawKind::Effect;
    const auto index = filter.resource_index = Index(frame.gpu->effects.len().to_primitive());
    frame.gpu_mut().effects.push(rstd::move(packet));
    append_single(prep, target, rstd::move(filter));
    return index;
}

auto append_custom_effect(OwnedFrame &frame, DrawPreparation &prep, vk::TextureContext &textures, UiAssets &assets,
                          DrawSegment &segment, usize &list, PaintItem paint,
                          slice<visibility::ClipCoverage> clips) -> Result<empty, Error> {
    const auto &effect = prep.scratch.custom_effects[usize(paint.resource_index)].as_Effect();
    const bool backdrop = bool(effect.backdrop);
    const auto &data = paint.data;
    if (backdrop && !effect_sampleable(frame.gpu->targets[usize(segment.target)])) {
        ++frame.stats.effect_unavailable;
        return Ok(empty {});
    }
    const auto output = effect_output(frame, paint, clips);
    if (!output.width || !output.height)
        return Ok(empty {});
    Rect capture = output;
    if (backdrop) {
        const auto px = effect.backdrop->padding_x * data.row0[3] + 2;
        const auto py = effect.backdrop->padding_y * data.row1[3] + 2;
        capture = effect_roi(
            { output.x - px, output.y - py, output.x + output.width + px, output.y + output.height + py },
            frame.extent);
    }
    const auto half = backdrop && effect.backdrop->scale == EffectScale::Half;
    const auto extent = [](Rect rect) -> VkExtent2D {
        return { Index(rect.width), Index(rect.height) };
    };
    auto filtered = extent(output);
    if (half)
        filtered = { (filtered.width + 1) / 2, (filtered.height + 1) / 2 };
    const auto capture_pixels = backdrop ? Serial(capture.width) * Serial(capture.height) : 0;
    const auto filter_pixels = Serial(filtered.width) * filtered.height;
    const auto &rect = effect.shape.bounds;
    const auto effect_to_px = Transform { data.row0[3], 0, 0, data.row1[3] } * effect.transform *
                              Transform { rect.width, 0, 0, rect.height, rect.x, rect.y };
    const auto px_to_effect = effect_to_px.inverse();
    if (!px_to_effect)
        return Ok(empty {});
    auto pipeline = assets.custom_pipeline(effect.program);
    if (pipeline.is_err()) {
        auto error = pipeline.unwrap_err();
        if (assets.session.lost())
            return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
        if (error.stage == Stage::Pending)
            ++frame.stats.effect_pending;
        else
            ++frame.stats.effect_unavailable;
        return Ok(empty {});
    }
    const auto signature = target_signature(frame, segment.target);
    auto composite = assets.custom_composite(signature, backdrop);
    if (composite.is_err()) {
        auto error = composite.unwrap_err();
        if (assets.session.lost())
            return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
        if (error.stage == Stage::Pending)
            ++frame.stats.effect_pending;
        else
            ++frame.stats.effect_unavailable;
        return Ok(empty {});
    }
    EffectGeometry geometry {};
    geometry.output[0] = rect.width;
    geometry.output[1] = rect.height;
    EffectPacket packet { .count = effect.program.layout().sampler_count,
                          .pipeline = pipeline.unwrap(),
                          .composite = composite.unwrap().pipeline };
    if (!effect_mapping(packet.roi, *px_to_effect * Transform { output.width, 0, 0, output.height, output.x, output.y }))
        return Ok(empty {});
    if (backdrop) {
        auto &info = geometry.inputs[0];
        if (!effect_mapping(info.uv, Transform { 1 / capture.width, 0, 0, 1 / capture.height, -capture.x / capture.width, -capture.y / capture.height } * effect_to_px))
            return Ok(empty {});
        info.bounds[2] = info.bounds[3] = 1;
        info.extent[0] = capture.width;
        info.extent[1] = capture.height;
        info.extent[2] = 1 / capture.width;
        info.extent[3] = 1 / capture.height;
    }
    Index slot = backdrop;
    for (const auto &input : effect.inputs) {
        auto resolved = effect_texture(frame, assets.session, input, geometry.inputs[slot]);
        if (resolved.is_err()) {
            if (assets.session.lost())
                return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
            ++frame.stats.effect_unavailable;
            return Ok(empty {});
        }
        packet.inputs[slot++] = resolved.unwrap();
    }
    Option<Target> snapshot;
    if (backdrop) {
        auto target = frame.gpu->resources->lock().unwrap()->target(
            textures,
            extent(capture),
            frame.gpu->targets[usize(segment.target)].image.description().format);
        if (target.is_err()) {
            auto error = target.unwrap_err();
            if (error.stage != Stage::FrameResourceLimit)
                return Err(error);
            ++frame.stats.effect_budget_skips;
            return Ok(empty {});
        }
        snapshot = Some(target.unwrap());
    }
    auto result = frame.gpu->resources->lock().unwrap()->target(textures, filtered);
    if (result.is_err()) {
        if (snapshot)
            frame.gpu->resources->lock().unwrap()->release(snapshot.take().unwrap(), true);
        auto error = result.unwrap_err();
        if (error.stage != Stage::FrameResourceLimit)
            return Err(error);
        ++frame.stats.effect_budget_skips;
        return Ok(empty {});
    }
    if (snapshot) {
        frame.reserve_targets(usize(2));
        prep.reserve_backdrop(usize(2));
    }
    const auto filtered_target = add_effect_target(frame, result.unwrap());
    Index original = no_clip;
    if (snapshot) {
        original = add_effect_target(frame, snapshot.take().unwrap());
        append_segment(prep, segment, list);
        list = prep.next_list();
        auto copy = backdrop_snapshot(extent(capture), Index(capture.x), Index(capture.y));
        append_effect(prep, DrawKind::BackdropFilter, copy, original, { segment.target, segment.version });
        ++segment.version;
        segment.load = rg::AttachmentLoad::Load;
        packet.inputs[0] = { DrawKind::BackdropFilter, original, 1, ImageSampling::Linear };
    }
    paint.resource_index =
        append_custom_pass(frame, prep, assets, filtered_target, rstd::move(packet), geometry, effect.program, effect.params);
    paint.kind = backdrop ? DrawKind::EffectReplace : DrawKind::EffectOver;
    paint.data.params[1] = backdrop;
    rectangle_values(paint.data.uv, output);
    paint.data.color[0] = capture.x;
    paint.data.color[1] = capture.y;
    paint.source_target = filtered_target;
    paint.source_version = 1;
    paint.original_target = original;
    prep.lists[list].push(rstd::move(paint));
    frame.stats.effect_capture_pixels += capture_pixels;
    frame.stats.effect_filter_pixels += filter_pixels;
    ++frame.stats.effect_passes;
    return Ok(empty {});
}

auto append_backdrop_chain(OwnedFrame &frame, DrawPreparation &prep, vk::TextureContext &textures, UiAssets &assets, DrawSegment &segment,
                           usize &list, PaintItem paint, slice<visibility::ClipCoverage> clips) -> Result<empty, Error> {
    const auto &draw = prep.scratch.custom_effects[usize(paint.resource_index)].as_BackdropEffect();
    const auto &attachment = frame.gpu->targets[usize(segment.target)];
    if (!effect_sampleable(attachment)) {
        ++frame.stats.effect_unavailable;
        return Ok(empty {});
    }
    const auto output = effect_output(frame, paint, clips);
    if (output.width <= 0 || output.height <= 0)
        return Ok(empty {});
    const auto capture = draw.effect.capture();
    const auto passes = draw.effect.passes();
    const auto dx = Scalar(paint.data.row0[3]), dy = Scalar(paint.data.row1[3]);
    const auto to_px = Transform { dx, 0, 0, dy } * draw.transform;
    const auto bounds = draw.mask.bounds;
    const auto origin = to_px.map({ bounds.x - capture.padding_x, bounds.y - capture.padding_y });
    const auto width = bounds.width + 2 * capture.padding_x, height = bounds.height + 2 * capture.padding_y;
    const auto xx = to_px.a * width, xy = to_px.b * width;
    const auto yx = to_px.c * height, yy = to_px.d * height;
    const Rect domain { origin.x + rstd::cmp::min(xx, Scalar(0)) + rstd::cmp::min(yx, Scalar(0)),
                        origin.y + rstd::cmp::min(xy, Scalar(0)) + rstd::cmp::min(yy, Scalar(0)),
                        rstd::f64(xx).abs().to_primitive() + rstd::f64(yx).abs().to_primitive(),
                        rstd::f64(xy).abs().to_primitive() + rstd::f64(yy).abs().to_primitive() };
    if (!domain.valid() || !finite(float(domain.x)) || !finite(float(domain.y)) || !finite(float(domain.width)) ||
        !finite(float(domain.height)) || domain.width <= 0 || domain.height <= 0)
        return Ok(empty {});
    const auto max_extent = assets.session.device().limits().maxImageDimension2D;
    const auto capture_limit = rstd::cmp::min(max_extent, capture.max_extent);
    const auto scale = rstd::cmp::min(capture.scale == EffectScale::Half ? 0.5 : 1.0,
                                      Scalar(capture_limit) / rstd::cmp::max(domain.width, domain.height));
    const auto capture_extent = [&](Scalar size) -> Index {
        return rstd::cmp::min(capture_limit, Index(rstd::cmp::max(1.0, rstd::f64(size * scale).ceil().to_primitive())));
    };
    const auto round_extent = [](Scalar size) -> Index {
        return Index(rstd::cmp::max(1.0, rstd::f64(size).round().to_primitive()));
    };
    const VkExtent2D visible { Index(output.width), Index(output.height) };
    VkExtent2D extents[1 + max_backdrop_passes] { { capture_extent(domain.width), capture_extent(domain.height) } };
    const auto pixels = [](VkExtent2D size) -> Serial {
        return Serial(size.width) * size.height;
    };
    const auto capture_pixels = pixels(extents[0]);
    Serial filtered_pixels {};
    for (usize i {}; i < passes.len(); ++i) {
        auto &size = extents[i.to_primitive() + 1];
        if (i + usize(1) == passes.len()) {
            size = visible;
        } else {
            const auto resolution = passes[i].resolution;
            if (resolution.width * dx > max_extent || resolution.height * dy > max_extent) {
                ++frame.stats.effect_budget_skips;
                return Ok(empty {});
            }
            size = { round_extent(resolution.width * dx), round_extent(resolution.height * dy) };
        }
        filtered_pixels += pixels(size);
    }
    auto unavailable = [&](Error error) -> Result<empty, Error> {
        if (assets.session.lost())
            return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
        if (error.stage == Stage::Pending)
            ++frame.stats.effect_pending;
        else
            ++frame.stats.effect_unavailable;
        return Ok(empty {});
    };
    const auto format = attachment.image.description().format;
    const auto signature = target_signature(frame, segment.target);
    auto composite = assets.custom_composite(signature, true);
    if (composite.is_err())
        return unavailable(composite.unwrap_err());
    const auto replace = composite.unwrap().pipeline;
    const Transform final_roi {
        output.width / domain.width,
        0,
        0,
        output.height / domain.height,
        (output.x - domain.x) / domain.width,
        (output.y - domain.y) / domain.height
    };
    rstd::vec::SmallVec<EffectPacket, max_backdrop_passes> packets;
    for (usize i {}; i < passes.len(); ++i) {
        const auto &pass = passes[i];
        auto pipeline = assets.custom_pipeline(pass.program);
        if (pipeline.is_err())
            return unavailable(pipeline.unwrap_err());
        EffectPacket packet {
            .count = pass.program.layout().sampler_count,
            .pipeline = pipeline.unwrap(),
            .composite = replace.clone()
        };
        if (!effect_mapping(packet.roi, i + usize(1) == passes.len() ? final_roi : Transform {}))
            return Ok(empty {});
        packets.push(rstd::move(packet));
    }

    // Acquire the whole chain before modifying the attachment or emitting any passes.
    rstd::vec::SmallVec<Target, max_backdrop_passes + 2> targets;
    for (usize i {}; i < passes.len() + usize(2); ++i) {
        auto target = i == usize() ? frame.gpu->resources->lock().unwrap()->target(textures, visible, format)
                                   : frame.gpu->resources->lock().unwrap()->target(textures, extents[(i - usize(1)).to_primitive()]);
        if (target.is_err()) {
            while (!targets.is_empty())
                frame.gpu->resources->lock().unwrap()->release(targets.pop().unwrap(), true);
            auto error = target.unwrap_err();
            if (error.stage != Stage::FrameResourceLimit)
                return Err(error);
            ++frame.stats.effect_budget_skips;
            return Ok(empty {});
        }
        targets.push(target.unwrap());
    }
    const auto original = Index(frame.gpu->targets.len().to_primitive());
    frame.gpu_mut().effects.reserve(passes.len());
    frame.reserve_targets(targets.len());
    prep.reserve_backdrop(targets.len());
    for (auto &target : targets)
        add_effect_target(frame, rstd::move(target));
    const auto captured = original + 1;
    const PassSample prefix { segment.target, segment.version };
    append_segment(prep, segment, list);
    list = prep.next_list();
    ++segment.version;
    segment.load = rg::AttachmentLoad::Load;
    append_effect(prep, DrawKind::BackdropFilter, backdrop_snapshot(visible, Index(output.x), Index(output.y)), original, prefix);
    auto sample = backdrop_snapshot(extents[0]);
    sample.params[1] = 2;
    sample.uv[0] = float(domain.x);
    sample.uv[1] = float(domain.y);
    sample.uv[2] = float(domain.width / extents[0].width);
    sample.uv[3] = float(domain.height / extents[0].height);
    append_effect(prep, DrawKind::BackdropFilter, sample, captured, prefix);

    for (usize i {}; i < passes.len(); ++i) {
        const auto &pass = passes[i];
        auto &packet = packets[i];
        const auto final = i + usize(1) == passes.len();
        const auto logical = final ? Size { domain.width / dx, domain.height / dy } : pass.resolution;
        EffectGeometry geometry {};
        geometry.output[0] = float(logical.width);
        geometry.output[1] = float(logical.height);
        for (Index j {}; j < packet.count; ++j) {
            const auto input = pass.inputs[j];
            packet.inputs[j] = { DrawKind::BackdropFilter, captured + input, 1, ImageSampling::Linear };
            auto &metadata = geometry.inputs[j];
            metadata.uv.row0[0] = metadata.uv.row1[1] = metadata.bounds[2] = metadata.bounds[3] = 1;
            const auto extent = extents[input];
            metadata.extent[0] = float(extent.width);
            metadata.extent[1] = float(extent.height);
            metadata.extent[2] = 1.f / extent.width;
            metadata.extent[3] = 1.f / extent.height;
        }
        const auto destination = captured + Index(i.to_primitive()) + 1;
        const auto index =
            append_custom_pass(frame, prep, assets, destination, rstd::move(packet), geometry, pass.program, pass.params);
        if (final) {
            paint.resource_index = index;
            paint.source_target = destination;
        }
    }
    paint.kind = DrawKind::EffectReplace;
    paint.data.params[1] = 1;
    rectangle_values(paint.data.uv, output);
    paint.data.color[0] = float(output.x);
    paint.data.color[1] = float(output.y);
    paint.source_version = 1;
    paint.original_target = original;
    prep.lists[list].push(rstd::move(paint));
    frame.stats.effect_capture_pixels += capture_pixels;
    frame.stats.effect_filter_pixels += filtered_pixels;
    frame.stats.effect_passes += passes.len().to_primitive();
    return Ok(empty {});
}

auto segment_draws(OwnedFrame &frame, DrawPreparation &prep, vk::TextureContext &textures, UiAssets &assets,
                   slice<visibility::ClipCoverage> coverage, rg::AttachmentLoad root_load,
                   MemoryVector<GradientWord> &constants, usize max_words) -> Result<empty, Error> {
    auto &logical_items = prep.lists.logical;
    auto &final_versions = prep.scratch.final_versions;
    final_versions.clear();
    final_versions.resize(logical_items.len(), 0u);
    prep.scratch.segments.reserve(logical_items.len());
    auto emit_filter = [&](DrawData data, Index target, Index source, Index version) {
        append_effect(prep, DrawKind::BackdropFilter, data, target, { source, version });
    };
    for (auto i = logical_items.len(); i > usize(); --i) {
        auto index = i - usize(1);
        const auto &retained = frame.retained_layers[index];
        if (retained.hit)
            continue;
        auto target = static_cast<Index>(index.to_primitive());
        const auto &attachment = frame.gpu->targets[index];
        const auto desc = attachment.image.description();
        const auto view = attachment.view.description();
        const auto origin = attachment.origin;
        const auto extent = attachment.extent;
        const bool sampled = tex::has(desc.usage, tex::Usage::Sampled) && view.dimension == tex::Dimension::D2 &&
                             view.range.mip_count == 1 && view.range.layer_count == 1;
        DrawSegment segment { target, 1, target ? rg::AttachmentLoad::Clear : root_load };
        if (retained.damage) {
            segment.load = rg::AttachmentLoad::Load;
            segment.damage = retained.damage;
        }
        auto &commands = logical_items[index];
        auto &effects = prep.scratch.effects;
        effects.clear();
        for (usize draw {}; draw < commands.len();) {
            auto &paint = commands[draw];
            const auto composite = paint.kind == DrawKind::Composite || layer_composite(paint.kind);
            if (composite) {
                paint.source_version = final_versions[usize(paint.source_target)];
                if (paint.mask_target != no_clip)
                    paint.mask_version = final_versions[usize(paint.mask_target)];
                if (!paint.resource_index)
                    composite_area(frame, paint);
            }
            if ((composite && paint.resource_index) || paint.kind == DrawKind::LayerBlend ||
                paint.kind == DrawKind::BackdropComposite || paint.kind == DrawKind::Effect)
                effects.push(usize(draw));
            draw += usize(paint.batch_count);
        }
        if (effects.is_empty()) {
            final_versions[index] = segment.version;
            append_segment(prep, segment, index);
            continue;
        }
        auto list = prep.next_list();
        usize first {};
        for (auto effect : effects) {
            prep.lists[list].extend_from_slice(commands.as_slice().subslice(first, effect - first));
            first = effect + usize(1);
            auto &paint = commands[effect];
            if (paint.kind == DrawKind::Effect) {
                if (prep.scratch.custom_effects[usize(paint.resource_index)].is_BackdropEffect()) {
                    rstd_try(append_backdrop_chain(frame, prep, textures, assets, segment, list, rstd::move(paint), coverage));
                } else {
                    rstd_try(append_custom_effect(frame, prep, textures, assets, segment, list, rstd::move(paint), coverage));
                }
                continue;
            }
            if ((paint.kind == DrawKind::Composite || layer_composite(paint.kind)) && paint.resource_index) {
                const auto &layer = prep.scratch.layers[usize(paint.resource_index - 1)];
                const auto source =
                    rstd_try(layer_filter(frame, prep, textures, layer, { paint.source_target, paint.source_version }, constants, max_words));
                paint.source_target = source.target;
                paint.source_version = source.version;
                composite_area(frame, paint);
            }
            if (paint.kind == DrawKind::LayerBlend) {
                if (!sampled)
                    return Err(Error { Stage::Unsupported });
                const auto output = effect_output(frame, paint, coverage);
                const auto destination = raster_bounds({ origin, extent });
                const auto visible = raster_area(effect_roi(visibility::intersect(
                                                                raster_bounds(raster_area(output)),
                                                                destination),
                                                            frame.extent));
                if (!visible.extent.width || !visible.extent.height)
                    continue;
                const auto backdrop = add_effect_target(
                    frame,
                    rstd_try(frame.gpu->resources->lock().unwrap()->target(textures, visible.extent, desc.format, TargetUse::Layer)));
                append_segment(prep, segment, list);
                list = prep.next_list();
                const auto snapshot = backdrop_snapshot(visible.extent, Index(visible.offset.x - origin.x), Index(visible.offset.y - origin.y));
                emit_filter(snapshot, backdrop, target, segment.version);
                ++segment.version;
                segment.load = rg::AttachmentLoad::Load;
                paint.original_target = backdrop;
                paint.data.color[0] = float(visible.offset.x);
                paint.data.color[1] = float(visible.offset.y);
            }
            if (paint.kind != DrawKind::BackdropComposite) {
                prep.lists[list].push(rstd::move(paint));
                continue;
            }
            if (!sampled) {
                ++frame.stats.backdrop_unavailable;
                continue;
            }
            const auto &blur = prep.scratch.backdrops[usize(paint.resource_index)];
            if (!blur)
                continue;
            rstd::vec::SmallVec<Target, 3> allocated;
            VkExtent2D extents[] { blur->capture, blur->filtered, blur->filtered };
            for (auto extent : extents) {
                auto scratch = frame.gpu->resources->lock().unwrap()->target(textures, extent, desc.format);
                if (scratch.is_err()) {
                    auto error = scratch.unwrap_err();
                    for (auto &entry : allocated)
                        frame.gpu->resources->lock().unwrap()->release(rstd::move(entry), true);
                    allocated.clear();
                    if (error.stage != Stage::FrameResourceLimit)
                        return Err(error);
                    ++frame.stats.backdrop_budget_skips;
                    break;
                }
                allocated.push(scratch.unwrap());
            }
            if (allocated.is_empty())
                continue;
            auto original = static_cast<Index>(frame.gpu->targets.len().to_primitive());
            frame.reserve_targets(allocated.len());
            prep.reserve_backdrop(allocated.len());
            for (auto &entry : allocated)
                add_effect_target(frame, rstd::move(entry));
            append_segment(prep, segment, list);
            list = prep.next_list();
            auto snapshot = backdrop_snapshot(blur->capture, blur->x - Index(origin.x), blur->y - Index(origin.y));
            DrawData horizontal {}, vertical {};
            blur->filter(horizontal, false);
            blur->filter(vertical, true);
            emit_filter(snapshot, original, target, segment.version);
            emit_filter(horizontal, original + 1, original, 1);
            emit_filter(vertical, original + 2, original + 1, 1);
            ++segment.version;
            segment.load = rg::AttachmentLoad::Load;
            blur->composite(paint.data);
            paint.original_target = original;
            paint.source_target = original + 2;
            paint.source_version = 1;
            prep.lists[list].push(rstd::move(paint));
            ++frame.stats.backdrop_captures;
            frame.stats.backdrop_capture_pixels += Serial(blur->capture.width) * blur->capture.height;
            frame.stats.backdrop_filter_pixels += Serial(blur->filtered.width) * blur->filtered.height * 2;
            frame.stats.backdrop_filter_passes += 2;
            if (blur->filtered.width != blur->capture.width || blur->filtered.height != blur->capture.height)
                ++frame.stats.backdrop_downsampled;
        }
        prep.lists[list].extend_from_slice(commands.as_slice().subslice(first, commands.len() - first));
        final_versions[index] = segment.version;
        append_segment(prep, segment, list);
    }
    prep.lists.split.truncate(prep.used);
    return Ok(empty {});
}
auto glyph_retention_budget(VkExtent2D extent) -> Serial {
    constexpr Serial mib = 1024 * 1024;
    const auto area = Serial(extent.width) * extent.height;
    Serial page = mib;
    while (page < area && page < 8 * mib)
        page *= 2;
    return 4 * page;
}

auto prepare_atlases(OwnedFrame &frame, const DrawLists &lists, GlyphCache &coverage, GlyphCache &color, vk::TextureContext &textures)
    -> Result<empty, Error> {
    if (coverage.pages.is_empty() && color.pages.is_empty())
        return Ok(empty {});
    using AtlasSampleMask = SampleMask<rstd::alloc::SharedAllocator>;
    AtlasSampleMask used_coverage(coverage.pages.len(), memory_allocator(MemoryKind::RenderFrame));
    Option<AtlasSampleMask> used_color;
    for (const auto &items : lists.logical) {
        for (usize draw {}; draw < items.len();) {
            const auto &item = items[draw];
            draw += usize(item.batch_count);
            if (item.kind == DrawKind::Glyph) {
                used_coverage.set(item.resource_index);
            } else if (item.kind == DrawKind::ColorGlyph) {
                if (!used_color)
                    used_color = Some(AtlasSampleMask(color.pages.len(), memory_allocator(MemoryKind::RenderFrame)));
                used_color->set(item.resource_index);
            }
        }
    }
    auto prepare = [&](GlyphCache &cache, const AtlasSampleMask &used, DrawKind kind) -> Result<empty, Error> {
        return used.visit([&](Index index) -> Result<empty, Error> {
            // Retained draw blocks can sample a page without resolving its glyphs again.
            cache.touch(index);
            auto &page = cache.pages[usize(index)];
            if (!page.gpu) {
                page.gpu = Some(rstd_try(make_sampled(textures, { page.width, page.height }, page.texture_format(), tex::TextureMemoryPurpose::GlyphAtlas)));
                page.gpu->get_mut().unwrap()->bytes = page.byte_size();
                cache.stats.gpu_bytes += page.byte_size();
            }
            SampleBinding binding { kind, index, page.gpu->clone(), frame_vector<tex::TextureUpload>(), {} };
            if (!page.resident)
                binding.uploads.push(rstd_try(page.prepare_upload(frame.options.glyph_coverage)));
            frame.samples.push(rstd::move(binding));
            return Ok(empty {});
        });
    };
    rstd_try(prepare(coverage, used_coverage, DrawKind::Glyph));
    if (used_color)
        rstd_try(prepare(color, *used_color, DrawKind::ColorGlyph));
    return Ok(empty {});
}
auto prepare_images(OwnedFrame &frame, DrawPreparation &prep, ImageRegistry &images, vk::TextureContext &textures) -> Result<empty, Error> {
    if (!frame.has_images && frame.gpu->effects.is_empty())
        return Ok(empty {});
    auto allocator = image_allocator(ImageMemoryKind::Control);
    auto bound = ImageMap<Serial, Index>::make_in(allocator.clone());
    auto tickets = ImageMap<Serial, Index>::make_in(rstd::move(allocator));
    Option<ImageUploadSources> sources;
    auto matches = [](const SampledImage &image, const ImageResidentRef *resident) {
        return !resident || (image.image.ready().valid() && image.bytes == resident->byte_size() &&
                             image.extent.width == resident->width() && image.extent.height == resident->height());
    };
    auto prepare = [&](Serial id, bool retain, const ImageResidentRef *resident = nullptr)
        -> Result<Option<Index>, Error> {
        if (auto found = bound.get(id)) {
            const Index index = **found;
            auto &sample = frame.samples[usize(index)];
            if (!matches(*sample.gpu, resident))
                return Ok(None());
            sample.retain_image |= retain;
            return Ok(Some(Index(index)));
        }
        auto ready = images.reuse(id);
        if (resident && (!ready || !matches(**ready, resident)))
            return Ok(None());
        if (!ready && !sources)
            sources = Some(image_upload_sources(frame.plan));
        auto make = [&]() -> Result<PreparedImage, Error> {
            if (ready)
                return Ok(PreparedImage { ready.take().unwrap() });
            if (auto found = sources->get(id))
                return images.upload(textures, ***found);
            return Err(Error { Stage::State });
        };
        auto image = rstd_try(make());
        if (image.gpu->nearest)
            frame.gpu_mut().image_samplers.push(tex::SamplerRef(image.gpu->nearest->lease));
        if (image.gpu->linear)
            frame.gpu_mut().image_samplers.push(tex::SamplerRef(image.gpu->linear->lease));
        const auto index = Index(frame.samples.len().to_primitive());
        frame.samples.push({ DrawKind::Image, index, rstd::move(image.gpu), rstd::move(image.uploads), {}, {}, id, retain });
        bound.insert(id, index);
        ++frame.stats.image_bindings;
        return Ok(Some(Index(index)));
    };
    for (auto &effect : frame.gpu_mut().effects)
        for (Index i {}; i < effect.count; ++i) {
            auto &input = effect.inputs[i];
            if (input.kind == DrawKind::Image)
                input.index = rstd_try(prepare(input.image_id, input.retain_image)).unwrap();
        }
    Serial visits {};
    for (const auto &segment : prep.scratch.segments) {
        auto &items = prep.lists[segment.list];
        usize count {};
        for (usize draw {}; draw < items.len();) {
            auto &item = items[draw];
            const auto batch = usize(item.batch_count);
            ++visits;
            if (item.kind == DrawKind::Image) {
                const auto *request = item.resident_only ? &frame.resident_requests[usize(item.resource_index)] : nullptr;
                auto resolved = rstd_try(prepare(item.image_id, item.retain_image, request ? &request->image : nullptr));
                if (request && request->ticket) {
                    if (auto found = tickets.get(request->ticket)) {
                        auto &previous = frame.resident_results[usize(**found)];
                        previous.bound &= resolved.is_some() && previous.image_id == item.image_id;
                    } else {
                        tickets.insert(request->ticket, Index(frame.resident_results.len().to_primitive()));
                        frame.resident_results.push({ request->ticket, item.image_id, resolved.is_some() });
                    }
                }
                if (!resolved) {
                    draw += batch;
                    continue;
                }
                item.resource_index = *resolved;
                const auto &image = *frame.samples[usize(*resolved)].gpu;
                const auto &sampler = item.sampling == ImageSampling::Linear ? image.linear : image.nearest;
                if (sampler)
                    item.sampler = sampler->handle;
            }
            if (count != draw)
                for (usize i {}; i < batch; ++i)
                    items[count + i] = rstd::move(items[draw + i]);
            count += batch;
            draw += batch;
        }
        items.truncate(count);
    }
    frame.resident_requests.clear();
    frame.stats.image_prepare_visits += visits;
    return Ok(empty {});
}
} // namespace

auto frame_clip_culling(const SurfaceInfo &surface) -> FrameClipCulling {
    const auto size = surface.raster_size();
    if (!surface.valid() || size.width < 1 || size.height < 1 || size.width > Scalar(~Index {}) ||
        size.height > Scalar(~Index {}))
        return {};
    const auto scale_x = Index(size.width) / static_cast<float>(surface.logical_size.width);
    const auto scale_y = Index(size.height) / static_cast<float>(surface.logical_size.height);
    if (!finite(scale_x) || !finite(scale_y) || scale_x <= 0 || scale_y <= 0)
        return {};
    return { { { 0, 0, size.width, size.height } },
             scale_x,
             scale_y,
             [](FrameClipBounds bounds, const ClipInstance &source, float sx, float sy) -> FrameClipCoverage {
                 auto clip = gpu_clip(source);
                 if (!clip)
                     return { bounds };
                 visibility::ClipCoverage coverage { bounds };
                 visibility::prepare_clip(coverage, *clip, sx, sy, true);
                 return { coverage.outer, coverage.empty };
             } };
}

} // namespace vui::gpu
namespace rstd {
template <>
struct Impl<vrento::vulkan::GraphicsScopeBackend, vui::gpu::ScopeBackend> : ImplBase<vui::gpu::ScopeBackend> {
    auto Prepare(const vrento::vulkan::GraphicsDescription &description,
                 const vrento::vulkan::GraphPrepareContext &context)
        -> Result<vrento::vulkan::Preparation<sync::Arc<dyn<vrento::vulkan::PreparedGraphicsScope>>>,
                  vrento::vulkan::GraphExecutionError> {
        return self().Prepare(description, context);
    }
};
} // namespace rstd
namespace vui::gpu {
namespace {
auto UiDrawPass::Instantiate(const vk::GraphPrepareContext &inputs, rstd::sync::Arc<FrameData> frame) const
    -> Result<vrento::Preparation<rstd::sync::Arc<dyn<vk::VulkanPass>>>, vk::GraphExecutionError> {
    if (!inputs.scope)
        return Err(vk::GraphExecutionError { vk::GraphExecutionStage::Schema });
    const auto area = (*inputs.scope)->Info().area;
    const auto *scissors = frame->scissors ? &**frame->scissors : nullptr;
    auto state = assets->lock().unwrap();
    auto preparation = frame->gpu->preparation.lock().unwrap();
    auto stats = frame->stats->lock().unwrap();
    PrepareContext context { *frame, inputs.session.device(), *preparation, *stats, state->descriptor(), *state->sampler, *state->glyph_sampler, scissors, state->effect_descriptor_layout };
    UiExecutor executor;
    rstd_try(executor.prepare(id, sampled.as_slice(), inputs.bindings, context));
    auto record = native;
    record.render_area = area;
    record.viewport = frame->viewport;
    record.damage = frame->damage;
    if (scissors)
        record.scissor_area = Some(VkRect2D(area));
    if (state->effect_layout)
        record.effect_layout = *state->effect_layout->physical->layout;
    return Ok(rstd::sync::Arc<dyn<vk::VulkanPass>>::make_in(memory_allocator(MemoryKind::RenderFrame), UiPrepared { frame->gpu.clone(), assets.clone(), pipelines.clone(), frame->stats.clone(), rstd::move(executor), record }));
}
} // namespace

namespace {
template <rstd::size_t N>
auto ui_shader(const unsigned (&words)[N], vrento::ShaderType type) -> vk::Uni_ShaderSpv {
    auto result = Box<vk::ShaderSpv>::make();
    result->stage = type;
    result->spirv = vrento::ShaderCode::from_in(slice<rstd::uint32_t>::from_raw_parts(words, usize(N)),
                                                memory_allocator(MemoryKind::RenderCache));
    return result;
}
auto UiAssets::initialize(vk::PipelinePreparationMode mode) -> Result<empty, Error> {
    preparation = Some(rstd_try(vk::PipelinePreparationQueue::create(session, mode),
                                Err(Error::resource(Stage::Pipeline, rstd::move(_e)))));
    vrento::resource_registry::PipelineLayoutRequest request;
    vk::DescriptorSetInfo set;
    set.bindings.push({ 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr });
    set.bindings.push({ 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr });
    set.bindings.push(
        { 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr });
    set.bindings.push({ 3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr });
    set.bindings.push({ 4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr });
    set.bindings.push({ 5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr });
    set.bindings.push({ 6, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr });
    request.descriptor_sets.push(rstd::move(set));
    request.push_constants.push({ raster_stages, 0, sizeof(RasterViewport) });
    layout = Some(rstd_try(layouts.Ensure(session.device(), request, descriptors),
                           Err(Error::resource(Stage::Pipeline, rstd::move(_e)))));
    descriptor_layout = vk::transient_descriptor_layout(**descriptors.Resolve(layout->physical->descriptor_layouts[usize()]));
    VkSamplerCreateInfo sample { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    sample.magFilter = sample.minFilter = VK_FILTER_NEAREST;
    sample.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sample.addressModeU = sample.addressModeV = sample.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    auto result = session.device().handle().CreateSampler(sample, sampler);
    if (result != VK_SUCCESS)
        return Err(Error { Stage::Pipeline, result });
    sample.magFilter = sample.minFilter = VK_FILTER_LINEAR;
    result = session.device().handle().CreateSampler(sample, glyph_sampler);
    if (result != VK_SUCCESS)
        return Err(Error { Stage::Pipeline, result });
    auto add = [&](const auto &fragment, ImageBlend blend = ImageBlend::SourceOver) {
        return register_pipeline(fragment, blend, false);
    };
    rstd_try(add(shaders::shape));
    rstd_try(add(shaders::composite));
    rstd_try(add(shaders::glyph));
    rstd_try(add(shaders::image));
    rstd_try(add(shaders::image, ImageBlend::Additive));
    rstd_try(add(shaders::image, ImageBlend::AdditiveRgb));
    rstd_try(add(shaders::image, ImageBlend::Plus));
    return register_pipeline(shaders::path, ImageBlend::SourceOver, false, false, true);
}

template <class Shader>
auto pipeline_description(vrento::resource::PipelineLayoutHandle layout, const Shader &fragment, ImageBlend blend,
                          bool replace, bool mesh = false) -> vk::PipelineResourceRequest {
    vk::GraphicsPipeline defaults;
    vk::PipelineResourceRequest description;
    description.pipeline_layout = layout;
    description.dynamic_states.clear();
    description.dynamic_states.push(VK_DYNAMIC_STATE_VIEWPORT);
    description.dynamic_states.push(VK_DYNAMIC_STATE_SCISSOR);
    description.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    description.depth = defaults.depth;
    description.raster = defaults.raster;
    description.multisample = defaults.multisample;
    description.color_format = format;
    description.color_load_op = VK_ATTACHMENT_LOAD_OP_CLEAR;
    description.color_initial_layout = description.color_final_layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    description.color_blend.blendEnable = replace ? VK_FALSE : VK_TRUE;
    description.color_blend.srcColorBlendFactor = description.color_blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    description.color_blend.dstColorBlendFactor = description.color_blend.dstAlphaBlendFactor =
        VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    if (blend == ImageBlend::Additive || blend == ImageBlend::AdditiveRgb || blend == ImageBlend::Plus) {
        description.color_blend.dstColorBlendFactor = description.color_blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        if (blend != ImageBlend::Plus)
            description.color_blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    }
    description.color_blend.colorBlendOp = description.color_blend.alphaBlendOp = VK_BLEND_OP_ADD;
    description.color_blend.colorWriteMask = 15;
    if (blend == ImageBlend::AdditiveRgb)
        description.color_blend.colorWriteMask = 7;
    description.shader_stages.push(mesh ? ui_shader(shaders::path_mesh.words, vrento::ShaderType::VERTEX)
                                        : ui_shader(shaders::quad.words, vrento::ShaderType::VERTEX));
    description.shader_stages.push(ui_shader(fragment.words, vrento::ShaderType::FRAGMENT));
    return description;
}
template <class Shader>
auto UiAssets::register_pipeline(const Shader &fragment, ImageBlend blend, bool replace, bool eager, bool mesh)
    -> Result<empty, Error> {
    auto description = pipeline_description(layout->handle, fragment, blend, replace, mesh);
    const auto signature = vk::MakeRenderPassResourceDesc(description);
    auto recipe = pipelines.RegisterRecipe(rstd::move(description), layouts);
    if (recipe.is_none())
        return Err(Error { Stage::Pipeline });
    recipes.push(recipe.unwrap());
    if (!replace && eager)
        (void)rstd_try(warm(signature, recipes.len() - usize(1)));
    return Ok(empty {});
}

enum class StencilMode { Test,
                         Clip,
                         NonZero,
                         EvenOdd,
                         Cover };
auto stencil_state(vk::PipelineResourceRequest &desc, VkSampleCountFlagBits samples, StencilMode mode) -> void {
    desc.multisample.rasterizationSamples = samples;
    desc.raster.cullMode = VK_CULL_MODE_NONE;
    desc.depth.depthTestEnable = VK_FALSE;
    desc.depth.stencilTestEnable = VK_TRUE;
    desc.dynamic_states.push(VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK);
    desc.dynamic_states.push(VK_DYNAMIC_STATE_STENCIL_REFERENCE);
    auto &face = desc.depth.front;
    face.failOp = face.depthFailOp = face.passOp = VK_STENCIL_OP_KEEP;
    face.compareOp = VK_COMPARE_OP_EQUAL;
    face.writeMask = 0;
    if (mode == StencilMode::Clip) {
        face.compareOp = VK_COMPARE_OP_ALWAYS;
        face.passOp = VK_STENCIL_OP_REPLACE;
        face.writeMask = 0x80;
    } else if (mode == StencilMode::NonZero) {
        face.passOp = VK_STENCIL_OP_INCREMENT_AND_WRAP;
        face.writeMask = 0x7f;
    } else if (mode == StencilMode::EvenOdd) {
        face.passOp = VK_STENCIL_OP_INVERT;
        face.writeMask = 1;
    } else if (mode == StencilMode::Cover) {
        face.compareOp = VK_COMPARE_OP_NOT_EQUAL;
        face.passOp = VK_STENCIL_OP_ZERO;
        face.writeMask = 0x7f;
    }
    desc.depth.back = face;
    if (mode == StencilMode::NonZero)
        desc.depth.back.passOp = VK_STENCIL_OP_DECREMENT_AND_WRAP;
    if (mode == StencilMode::Clip || mode == StencilMode::NonZero || mode == StencilMode::EvenOdd)
        desc.color_blend.colorWriteMask = 0;
}
auto UiAssets::register_stencil(VkSampleCountFlagBits samples, usize count) -> Result<empty, Error> {
    const auto index = samples == VK_SAMPLE_COUNT_4_BIT ? 2u : samples == VK_SAMPLE_COUNT_2_BIT ? 1u
                                                                                                : 0u;
    auto &draw = stencil_recipes[index];
    auto &mask = mask_recipes[index];
    auto add = [&](auto &out, const auto &shader, ImageBlend blend, bool replace, bool mesh, StencilMode mode)
        -> Result<empty, Error> {
        auto desc = pipeline_description(layout->handle, shader, blend, replace, mesh);
        stencil_state(desc, samples, mode);
        auto recipe = pipelines.RegisterRecipe(rstd::move(desc), layouts);
        if (!recipe)
            return Err(Error { Stage::Pipeline });
        out.push(recipe.unwrap());
        return Ok(empty {});
    };
    auto normal = [&](const auto &shader, ImageBlend blend = ImageBlend::SourceOver, bool replace = false, bool mesh = false) {
        return add(draw, shader, blend, replace, mesh, StencilMode::Test);
    };
    if (draw.is_empty()) {
        rstd_try(normal(shaders::shape));
        rstd_try(normal(shaders::composite));
        rstd_try(normal(shaders::glyph));
        rstd_try(normal(shaders::image));
        rstd_try(normal(shaders::image, ImageBlend::Additive));
        rstd_try(normal(shaders::image, ImageBlend::AdditiveRgb));
        rstd_try(normal(shaders::image, ImageBlend::Plus));
        rstd_try(normal(shaders::path, ImageBlend::SourceOver, false, true));
    }
    if (draw.len() < ui_backdrop_pipeline_count && count >= ui_backdrop_pipeline_count) {
        rstd_try(normal(shaders::backdrop_filter, ImageBlend::SourceOver, true));
        rstd_try(normal(shaders::backdrop_composite, ImageBlend::SourceOver, true));
    }
    if (draw.len() < ui_layer_pipeline_count && count >= ui_layer_pipeline_count) {
        rstd_try(normal(shaders::layer_composite));
        rstd_try(normal(shaders::layer_composite, ImageBlend::SourceOver, true));
        rstd_try(normal(shaders::layer_filter, ImageBlend::SourceOver, true));
    }
    if (mask.is_empty()) {
        rstd_try(add(mask, shaders::stencil, ImageBlend::SourceOver, true, true, StencilMode::Clip));
        rstd_try(add(mask, shaders::stencil, ImageBlend::SourceOver, true, true, StencilMode::NonZero));
        rstd_try(add(mask, shaders::stencil, ImageBlend::SourceOver, true, true, StencilMode::EvenOdd));
        rstd_try(add(mask, shaders::path, ImageBlend::SourceOver, false, false, StencilMode::Cover));
    }
    return Ok(empty {});
}

auto UiAssets::color_glyph_recipe(const vk::RenderPassResourceDesc &signature)
    -> Result<vrento::resource::PipelineRecipeHandle, Error> {
    const auto samples = signature.samples == VK_SAMPLE_COUNT_4_BIT ? 3u : signature.samples == VK_SAMPLE_COUNT_2_BIT ? 2u
                                                                                                                      : 1u;
    auto &recipe = color_glyph_recipes[signature.has_depth_attachment ? samples : 0];
    if (!recipe) {
        auto description = pipeline_description(layout->handle, shaders::glyph_color, ImageBlend::SourceOver, false);
        if (signature.has_depth_attachment)
            stencil_state(description, signature.samples, StencilMode::Test);
        recipe = pipelines.RegisterRecipe(rstd::move(description), layouts);
        if (!recipe)
            return Err(Error { Stage::Pipeline });
    }
    return Ok(*recipe);
}

auto UiAssets::coverage_target(const vk::TextureContext &textures, vrento::TextureFormat color, VkExtent2D extent, bool load)
    -> Result<CoverageTarget, Error> {
    for (const auto &selected : coverage_targets)
        if (selected.color == color && selected.extent.width == extent.width && selected.extent.height == extent.height &&
            selected.load == load)
            return Ok(selected);
    using Format = vrento::TextureFormat;
    constexpr Format formats[] { Format::S8_UINT, Format::D24S8, Format::D32FS8 };
    auto supports = [&](Format format, tex::Usage usage, Index samples) {
        tex::TextureDesc desc;
        desc.extent = { extent.width, extent.height, 1 };
        desc.format = format;
        desc.usage = usage;
        desc.samples = samples;
        return textures.QuerySupport(desc).is_ok();
    };
    for (Index samples = load ? 1 : 4; samples; samples /= 2) {
        if (samples != 1 && !supports(color, tex::Usage::ColorAttachment, samples))
            continue;
        for (auto format : formats) {
            if (!supports(format, tex::Usage::DepthAttachment, samples))
                continue;
            const CoverageTarget selected { color, format, extent, load, samples };
            if (coverage_targets.len() >= usize(8))
                coverage_targets.clear();
            coverage_targets.push(CoverageTarget(selected));
            return Ok(selected);
        }
    }
    return Err(Error { session.lost() ? Stage::Lost : Stage::Unsupported });
}

auto UiAssets::custom_layout() -> Result<empty, Error> {
    if (effect_layout)
        return Ok(empty {});
    vrento::resource_registry::PipelineLayoutRequest request;
    vk::DescriptorSetInfo set;
    for (Index binding {}; binding < 2 + max_effect_inputs; ++binding)
        set.bindings.push({ binding,
                            binding < 2 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                            1,
                            VK_SHADER_STAGE_FRAGMENT_BIT,
                            nullptr });
    request.descriptor_sets.push(rstd::move(set));
    request.push_constants.push({ VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(EffectMapping) });
    effect_layout = Some(rstd_try(layouts.Ensure(session.device(), request, descriptors),
                                  Err(Error::resource(Stage::Pipeline, rstd::move(_e)))));
    effect_descriptor_layout =
        vk::transient_descriptor_layout(**descriptors.Resolve(effect_layout->physical->descriptor_layouts[usize()]));
    return Ok(empty {});
}

auto UiAssets::custom_pipeline(const EffectProgram &program)
    -> Result<rstd::sync::Arc<vrento::resource_registry::PipelineResourceEntry>, Error> {
    rstd_try(custom_layout());
    const auto id = program.id();
    usize index {};
    while (index < effect_recipes.len() && effect_recipes[index].program != id)
        ++index;
    if (index == effect_recipes.len()) {
        auto description =
            pipeline_description(effect_layout->handle, shaders::effect_composite, ImageBlend::SourceOver, true);
        description.shader_stages.clear();
        description.shader_stages.push(ui_shader(shaders::effect_quad.words, vrento::ShaderType::VERTEX));
        auto fragment = Box<vk::ShaderSpv>::make();
        fragment->stage = vrento::ShaderType::FRAGMENT;
        fragment->entry_point = String::make(program.entry_point());
        fragment->spirv = vrento::ShaderCode::from_shared(vui::detail::EffectProgramAccess::share_words(program));
        description.shader_stages.push(rstd::move(fragment));
        auto recipe = pipelines.RegisterRecipe(rstd::move(description), layouts);
        if (!recipe)
            return Err(Error { Stage::Pipeline });
        effect_recipes.push({ id, recipe.unwrap() });
    }
    auto &entry = effect_recipes[index];
    if (entry.pipeline)
        return Ok(entry.pipeline->clone());
    if (entry.failed)
        return Err(Error { Stage::Pipeline });
    vk::RenderPassResourceDesc signature;
    signature.color_format = format;
    auto result = pipelines.TryEnsureRecipe(session.device(), entry.recipe, signature, passes, layouts);
    if (result.is_err()) {
        entry.failed = !session.lost();
        return Err(Error::resource(Stage::Pipeline, result.unwrap_err()));
    }
    if (!result->ready())
        return Err(Error { Stage::Pending, VK_NOT_READY });
    entry.pipeline = Some(result->take_ready().pipeline);
    return Ok(entry.pipeline->clone());
}

auto UiAssets::custom_composite(const vk::RenderPassResourceDesc &signature, bool replace)
    -> Result<vrento::resource_registry::PipelineResourceResult, Error> {
    const auto samples = signature.samples == VK_SAMPLE_COUNT_4_BIT ? 3u : signature.samples == VK_SAMPLE_COUNT_2_BIT ? 2u
                                                                                                                      : 1u;
    auto &recipe = effect_composite_recipes[signature.has_depth_attachment ? samples : 0][replace];
    if (!recipe) {
        auto desc = pipeline_description(layout->handle, shaders::effect_composite, ImageBlend::SourceOver, replace);
        if (signature.has_depth_attachment)
            stencil_state(desc, signature.samples, StencilMode::Test);
        recipe = pipelines.RegisterRecipe(rstd::move(desc), layouts);
        if (!recipe)
            return Err(Error { Stage::Pipeline });
    }
    auto result = rstd_try(pipelines.TryEnsureRecipe(session.device(), *recipe, signature, passes, layouts),
                           Err(Error::resource(Stage::Pipeline, rstd::move(_e))));
    if (!result.ready())
        return Err(Error { Stage::Pending, VK_NOT_READY });
    return Ok(result.take_ready());
}

auto UiAssets::warm(const vk::RenderPassResourceDesc &signature, usize first) -> Result<bool, Error> {
    if (session.lost())
        return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
    if (warm_generation != pipelines.generation()) {
        warm_targets.clear();
        warm_generation = pipelines.generation();
    }
    auto compatible = vk::MakePipelinePassSignature(signature);
    usize index {};
    while (index < warm_targets.len() && warm_targets[index].signature != compatible)
        ++index;
    if (index == warm_targets.len())
        warm_targets.push(WarmTarget { compatible });
    auto &target = warm_targets[index];
    if (target.ready == recipes.len())
        return Ok(true);
    while (target.pins.len() < recipes.len())
        target.pins.push({});
    for (usize i = first; i < recipes.len(); ++i) {
        if (target.pins[i])
            continue;
        auto value = rstd_try(preparation->prepare(recipes[i], signature),
                              Err(Error::resource(Stage::Pipeline, rstd::move(_e))));
        if (value.error)
            return Err(Error::resource(Stage::Pipeline, value.error.take().unwrap()));
        if (value.status == vk::PipelineReadiness::Pending)
            continue;
        if (value.status != vk::PipelineReadiness::Ready || !value.pipeline)
            return Err(Error { Stage::Pipeline });
        target.pins[i] = Some(rstd::move(value.pipeline->pipeline));
        ++target.ready;
    }
    return Ok(target.ready == recipes.len());
}

auto UiAssets::register_backdrop() -> Result<empty, Error> {
    if (recipes.len() != ui_pipeline_count)
        return Ok(empty {});
    rstd_try(register_pipeline(shaders::backdrop_filter, ImageBlend::SourceOver, true));
    auto composite = register_pipeline(shaders::backdrop_composite, ImageBlend::SourceOver, true);
    if (composite.is_err())
        pipelines.ReleaseRecipe(recipes.pop().unwrap());
    return composite;
}

auto UiAssets::register_layers() -> Result<empty, Error> {
    rstd_try(register_backdrop());
    if (recipes.len() == ui_layer_pipeline_count)
        return Ok(empty {});
    auto result = register_pipeline(shaders::layer_composite, ImageBlend::SourceOver, false, false);
    if (result.is_ok())
        result = register_pipeline(shaders::layer_composite, ImageBlend::SourceOver, true);
    if (result.is_ok())
        result = register_pipeline(shaders::layer_filter, ImageBlend::SourceOver, true);
    if (result.is_err())
        while (recipes.len() > ui_backdrop_pipeline_count)
            pipelines.ReleaseRecipe(recipes.pop().unwrap());
    return result;
}

auto presentation_signature(VkFormat format) -> vk::RenderPassResourceDesc {
    vk::RenderPassResourceDesc signature;
    signature.color_format = format;
    signature.color_initial_layout = signature.color_final_layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    return signature;
}

auto UiAssets::prepare_presentation(const vk::RenderPassResourceDesc &signature)
    -> Result<vrento::resource_registry::PipelineResourceResult, Error> {
    if (!presentation_recipe) {
        auto description = pipeline_description(layout->handle, shaders::present, ImageBlend::SourceOver, true);
        presentation_recipe = pipelines.RegisterRecipe(rstd::move(description), layouts);
        if (!presentation_recipe)
            return Err(Error { Stage::Pipeline });
    }
    auto value = rstd_try(preparation->prepare(*presentation_recipe, signature),
                          Err(Error::resource(Stage::Pipeline, rstd::move(_e))));
    if (value.error)
        return Err(Error::resource(Stage::Pipeline, value.error.take().unwrap()));
    if (value.status == vk::PipelineReadiness::Pending)
        return Err(Error { Stage::Pending, VK_NOT_READY });
    if (!value.pipeline)
        return Err(Error { Stage::Pipeline });
    return Ok(value.pipeline.take().unwrap());
}
} // namespace

struct Renderer::Impl {
    vk::PipelinePreparationMode pipeline_mode { vk::PipelinePreparationMode::Synchronous };
    Option<vk::DeviceSession> session;
    Option<vk::TextureContext> textures;
    Option<vk::Renderer> compiler;
    struct GraphShape {
        struct Resource {
            rg::ResourceId id;
            rg::GraphResourceKind kind;
            Serial bytes {};
            Index mips { 1 }, layers { 1 };
            bool imported {};
            VkFormat format { VK_FORMAT_UNDEFINED };
            Index width {}, height {};
            Index samples { 1 }, aspects { 1 };
            friend bool operator==(const Resource &, const Resource &) = default;
        };
        MemoryVector<Resource> resources = cache_vector<Resource>();
        MemoryVector<vk::PassExecutionInfo> passes = cache_vector<vk::PassExecutionInfo>();
        friend bool operator==(const GraphShape &, const GraphShape &) = default;
    };
    Option<GraphShape> graph_shape;
    MemoryVector<vrento::fg::ResourceVersion> pending_sampled = cache_vector<vrento::fg::ResourceVersion>();
    Option<FrameSamples::Layout> sampled_layout;
    vk::GraphPhysicalSlots physical_slots;
    vk::GraphicsScopeCache scopes;
    auto device() const -> const vk::Device & { return session->device(); }
    Option<Arc<Mutex<UiAssets>>> assets;
    mutable GlyphCache glyph_cache;
    mutable GlyphCache color_glyph_cache { AtlasFormat::Color };
    Option<FrameIdentity> glyph_preparation;
    mutable ImageRegistry images;
    mutable ImageRetention image_retention;
    ImageVector<rstd::sync::Arc<SampledImage>> presented_images { image_allocator(ImageMemoryKind::Control) };
    struct RecordedImageFrame {
        struct Sample {
            Serial id;
            rstd::sync::Weak<SampledImage> image;
            Option<rstd::sync::Arc<SampledImage>> candidate;
            bool retain;
        };
        tex::SubmissionReceipt receipt;
        ImageVector<Sample> samples { image_allocator(ImageMemoryKind::Control) };
    };
    mutable ImageVector<RecordedImageFrame> recorded_image_frames { image_allocator(ImageMemoryKind::Control) };
    PathMeshCache path_cache;
    DrawBlockCache draw_blocks;
    RetainedLayers retained_layers = cache_vector<RetainedLayer>();
    void publish_layers(const OwnedFrame &frame) {
        if (!frame.retain_layer_pixels)
            return;
        retained_layers.clear();
        for (const auto &use : frame.retained_layers) {
            if (!use.entry)
                continue;
            const auto &entry = *use.entry;
            RetainedLayer kept { entry.source, entry.raster, entry.color.clone(), {} };
            if (entry.shapes)
                kept.shapes = Some(entry.shapes->clone());
            retained_layers.push(rstd::move(kept));
        }
    }
    struct Scratch {
        // A completed frame can still own its pass inputs until the next prepare succeeds.
        Option<Arc<DrawLists>> draws, previous;
        DrawScratch draw_buffers;

        auto acquire_draws() -> Arc<DrawLists> {
            if (draws && Arc<DrawLists>::is_unique(*draws))
                return draws.take().unwrap();
            if (previous && Arc<DrawLists>::is_unique(*previous))
                return previous.take().unwrap();
            return Arc<DrawLists>::make_in(memory_allocator(MemoryKind::RenderFrame));
        }
        void retain_draws(Arc<DrawLists> lists) {
            previous = draws.take();
            draws = Some(rstd::move(lists));
        }

        MemoryVector<GpuClip> clips = frame_vector<GpuClip>();
        MemoryVector<PathVertex> paths = frame_vector<PathVertex>();
        MemoryVector<visibility::ClipCoverage> coverage = frame_vector<visibility::ClipCoverage>();
        MemoryVector<GradientWord> gradients = frame_vector<GradientWord>();
        MemoryVector<DrawData> instances = frame_vector<DrawData>();
    } scratch;
    Option<rstd::time::Instant> last_draw_trace;
    bool sample_draw_trace() {
        static const bool enabled = [] {
            const auto flag = rstd::env::var("VUI_DRAW_TRACE"_str);
            return flag.is_ok() && flag->as_str() == "1"_str;
        }();
        if (!enabled)
            return false;
        auto now = rstd::time::Instant::now();
        if (last_draw_trace && now.duration_since(*last_draw_trace) < rstd::time::Duration::from_secs(u64(1)))
            return false;
        last_draw_trace = Some(now);
        return true;
    }
    void track_recorded_images(OwnedFrame &frame) {
        RecordedImageFrame recorded { *frame.gpu->preparation.lock().unwrap()->receipt };
        for (const auto &sample : frame.samples)
            if (sample.kind == DrawKind::Image) {
                Option<rstd::sync::Arc<SampledImage>> candidate;
                if (sample.retain_image && image_retention.eligible(sample.gpu->bytes))
                    candidate = Some(sample.gpu.clone());
                recorded.samples.push({ sample.image_id, sample.gpu.downgrade(), rstd::move(candidate), sample.retain_image });
            }
        if (!recorded.samples.is_empty())
            recorded_image_frames.push(rstd::move(recorded));
    }
    void acknowledge_recorded_images() const {
        if (recorded_image_frames.is_empty())
            return;
        struct Accepted {
            usize index;
            Serial submission;
        };
        ImageVector<Accepted> accepted { image_allocator(ImageMemoryKind::Control) };
        Option<tex::Identity> timeline;
        bool comparable { true };
        for (usize i {}; i < recorded_image_frames.len(); ++i) {
            const auto &receipt = recorded_image_frames[i].receipt;
            if (!receipt.submitted())
                continue;
            auto token = receipt.token();
            if (token && !timeline)
                timeline = Some(token->identity());
            if (!token || token->identity() != *timeline)
                comparable = false;
            accepted.push({ i, token ? token->value() : 0 });
        }
        // Only tokens from the same timeline have a comparable submission order.
        if (comparable && accepted.len() > usize(1))
            rstd::slice_::sort_unstable_by(accepted.as_mut_slice().as_mut_ref(), [](const Accepted &a, const Accepted &b) {
                return a.submission < b.submission || (a.submission == b.submission && a.index < b.index);
            });
        for (const auto &use : accepted) {
            for (const auto &sample : recorded_image_frames[use.index].samples)
                if (auto image = sample.image.upgrade(); image && image->image.ready().valid()) {
                    images.submitted(sample.id, image);
                    image_retention.sampled(sample.id, image, sample.retain);
                }
        }
        recorded_image_frames.retain([](const RecordedImageFrame &recorded) {
            return recorded.receipt.status() == tex::SubmissionStatus::Recording;
        });
    }
    void acknowledge_uploads() const {
        acknowledge_recorded_images();
        GlyphCache *caches[] { &glyph_cache, &color_glyph_cache };
        for (auto *cache : caches)
            for (auto &page : cache->pages)
                if (!page.resident && page.gpu && (*page.gpu)->image.ready().valid()) {
                    page.resident = true;
                    ++cache->stats.uploads;
                    cache->stats.uploaded_bytes += page.byte_size();
                }
    }
    Arc<Mutex<FrameResources>> frame_resources {
        Arc<Mutex<FrameResources>>::make_in(memory_allocator(MemoryKind::RenderCache))
    };
    Option<Arc<Mutex<OwnedFrame>>> frame;
    auto lock_frame() const -> rstd::sync::MutexGuard<OwnedFrame> { return (*frame)->lock().unwrap(); }
    Option<DrawStats> recorded_stats;
    struct PresentSync {
        vvk::Semaphore semaphore;
        vvk::Fence fence;
        vvk::Framebuffer framebuffer;
        bool pending {};
    };
    Option<vrento::resource_registry::RenderPassResourceResult> presentation_pass;
    MemoryVector<PresentSync> presents = cache_vector<PresentSync>();
    SurfaceResizeStats surface_resize;
    struct DamageBaseline {
        Option<FramePlan> plan;
        VkExtent2D extent;
        DrawOptions options;
    };
    Option<DamageBaseline> last_presented_damage;
    PFN_vkReleaseSwapchainImagesEXT release_images {};
    PFN_vkCmdWriteTimestamp write_timestamp {};
    bool windowed {}, initialized {}, readback_enabled { true };
    bool presentation_timing_enabled {};
    PresentationTiming presentation_timing;
    VkCompositeAlphaFlagBitsKHR preferred_composite_alpha { VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR };
    SurfacePreparation surface_preparation;
    auto maintenance() const -> bool { return session.is_some() && device().capabilities().swapchain_maintenance1; }
    PresentMode presentation { PresentMode::Fifo };
    auto swapchain_options() const -> vk::SwapchainOptions {
        vk::SwapchainOptions options { true,
                                       VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                           (readback_enabled ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0u),
                                       presentation };
        options.preferred_composite_alpha = preferred_composite_alpha;
        options.enable_present_timing = presentation_timing_enabled;
#if __is_target_environment(android)
        // Vui draws in window coordinates. The compositor applies the display rotation.
        options.pre_transform = Some(VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR);
#endif
        return options;
    }
    auto presentation_sync() -> Result<empty, Error> {
        const auto &chain = device().swapchain();
        Option<vrento::resource_registry::RenderPassResourceResult> pass;
        if (preferred_composite_alpha != VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR &&
            chain.composite_alpha() == preferred_composite_alpha)
            pass = Some(rstd_try(
                session->graphics_resources().passes.TryEnsure(device(), presentation_signature(chain.format())),
                Err(Error::resource(Stage::Pipeline, rstd::move(_e)))));
        auto next = cache_vector<PresentSync>();
        for (const auto &image : chain.images()) {
            PresentSync sync;
            auto result = device().handle().CreateSemaphore({ VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO }, sync.semaphore);
            if (result == VK_SUCCESS && maintenance())
                result = device().handle().CreateFence({ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO }, sync.fence);
            if (result == VK_SUCCESS && pass) {
                VkFramebufferCreateInfo create { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
                create.renderPass = **pass->render_pass;
                create.attachmentCount = 1;
                create.pAttachments = &image.view;
                create.width = chain.extent().width;
                create.height = chain.extent().height;
                create.layers = 1;
                result = device().handle().CreateFramebuffer(create, sync.framebuffer);
            }
            if (result != VK_SUCCESS)
                return Err(Error { Stage::Allocation, result });
            next.push(rstd::move(sync));
        }
        presents = rstd::move(next);
        presentation_pass = rstd::move(pass);
        presentation_timing.configure(device(), presentation_timing_enabled);
        return Ok(empty {});
    }
    void record_presentation(VkCommandBuffer command, const OwnedFrame &frame) const {
        const auto &d = device().handle().Dispatch();
        VkRenderPassBeginInfo begin { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
        begin.renderPass = **presentation_pass->render_pass;
        begin.framebuffer = *presents[usize(frame.output.image_index)].framebuffer;
        begin.renderArea = { {}, device().swapchain().extent() };
        const VkRect2D content { frame.output.content_offset, frame.extent };
        const auto &draw = frame.output.window_shadow ? begin.renderArea : content;
        d.vkCmdBeginRenderPass(command, &begin, VK_SUBPASS_CONTENTS_INLINE);
        if (!same_rect(draw, begin.renderArea)) {
            const VkClearAttachment transparent { VK_IMAGE_ASPECT_COLOR_BIT, 0, {} };
            const VkClearRect area { begin.renderArea, 0, 1 };
            d.vkCmdClearAttachments(command, 1, &transparent, 1, &area);
        }
        const VkViewport viewport { float(draw.offset.x), float(draw.offset.y), float(draw.extent.width), float(draw.extent.height), 0, 1 };
        d.vkCmdSetViewport(command, 0, 1, &viewport);
        d.vkCmdSetScissor(command, 0, 1, &draw);
        d.vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, *frame.output.presentation_pipeline->pipeline->pipeline.handle);
        const auto layout = *(*assets)->lock().unwrap()->layout->physical->layout;
        const RasterViewport viewport_mapping {
            -float(content.offset.x),
            -float(content.offset.y),
            frame.output.window_shadow ? float(draw.extent.width) : 0.f,
            frame.output.window_shadow ? float(draw.extent.height) : 0.f,
        };
        d.vkCmdPushConstants(command, layout, raster_stages, 0, sizeof(viewport_mapping), &viewport_mapping);
        d.vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &frame.output.presentation_descriptor, 0, nullptr);
        d.vkCmdDraw(command, 6, 1, 0, frame.output.presentation_instance);
        d.vkCmdEndRenderPass(command);
    }
    auto release_acquired(Serial timeout) -> Result<empty, Error> {
        if (frame.is_some()) {
            auto owned = lock_frame();
            auto &active = *owned;
            if (!active.output.acquired || active.output.presented)
                return Ok(empty {});
            auto result = session->observe_result(active.output.acquire_fence.Wait(timeout));
            if (result != VK_SUCCESS)
                return Err(Error { result == VK_TIMEOUT ? Stage::Timeout : Stage::Acquire, result });
            if (!maintenance())
                return Ok(empty {});
            VkReleaseSwapchainImagesInfoEXT release { VK_STRUCTURE_TYPE_RELEASE_SWAPCHAIN_IMAGES_INFO_EXT };
            release.swapchain = *device().swapchain().handle();
            release.imageIndexCount = 1;
            release.pImageIndices = &active.output.image_index;
            result = release_images(*device().handle(), &release);
            if (result != VK_SUCCESS)
                return Err(Error { Stage::Surface, result });
            active.output.acquired = false;
        }
        return Ok(empty {});
    }
    void mark_lost() {
        last_presented_damage = None();
        path_cache.clear();
        draw_blocks.clear();
        retained_layers.clear();
        scratch = {};
        if (session.is_some())
            session->observe_result(VK_ERROR_DEVICE_LOST);
        state = State::Lost;
        if (frame.is_some()) {
            auto active = lock_frame();
            active->recyclable = false;
            active->fail_timestamps(VK_ERROR_DEVICE_LOST);
        }
    }
    auto is_lost() -> bool {
        if (state == State::Closed)
            return false;
        if (state == State::Lost || (session.is_some() && session->lost())) {
            mark_lost();
            return true;
        }
        return false;
    }
    template <class T>
    auto observe_result(Result<T, Error> result) -> Result<T, Error> {
        if (result.is_err()) {
            auto error = result.unwrap_err();
            if (error.result == VK_ERROR_DEVICE_LOST && session.is_some())
                mark_lost();
            return Err(error);
        }
        return result;
    }
    auto retire(Serial timeout) -> Result<empty, Error> {
        if (state == State::Closed)
            return Ok(empty {});
        if (is_lost()) {
            auto result = session->wait_idle();
            if (result != VK_SUCCESS && result != VK_ERROR_DEVICE_LOST)
                return Err(Error { Stage::Lost, result });
            if (frame.is_some()) {
                auto active = lock_frame();
                if (active->output.acquired) {
                    result = session->observe_result(active->output.acquire_fence.Wait(timeout));
                    if (result != VK_SUCCESS && result != VK_ERROR_DEVICE_LOST)
                        return Err(Error { result == VK_TIMEOUT ? Stage::Timeout : Stage::Acquire, result });
                }
            }
            for (auto &sync : presents) {
                if (!sync.pending || !maintenance())
                    continue;
                result = session->observe_result(sync.fence.Wait(timeout));
                if (result != VK_SUCCESS && result != VK_ERROR_DEVICE_LOST)
                    return Err(Error { result == VK_TIMEOUT ? Stage::Timeout : Stage::Lost, result });
                sync.pending = false;
            }
            return Ok(empty {});
        }
        const auto uncertain = frame.is_some() ? lock_frame()->uncertain_submission : VK_SUCCESS;
        if (uncertain != VK_SUCCESS) {
            if (!timeout)
                return Err(Error { Stage::Submit, uncertain });
            auto result = session->wait_idle();
            if (result != VK_SUCCESS && result != VK_ERROR_DEVICE_LOST)
                return Err(Error { Stage::Submit, result });
            if (result == VK_ERROR_DEVICE_LOST)
                return retire(timeout);
            lock_frame()->uncertain_submission = VK_SUCCESS;
        }
        if (state == State::Submitted) {
            auto active = lock_frame();
            auto result = session->observe_result(active->output.fence->value.Wait(timeout));
            if (result != VK_SUCCESS) {
                if (result != VK_TIMEOUT)
                    active->fail_timestamps(result);
                return Err(Error { result == VK_TIMEOUT ? Stage::Timeout : Stage::Lost, result });
            }
            auto retired = textures->Poll();
            if (retired.is_err())
                return Err(Error { Stage::Submit, VkResult(retired.unwrap_err().native) });
            active->collect_timestamps();
            if (session->observe_result(active->timings.query_result) == VK_ERROR_DEVICE_LOST)
                return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
            active->recyclable = true;
            state = State::Complete;
        }
        if (frame.is_some()) {
            auto active = lock_frame();
            if (active->output.acquired && active->output.presented) {
                auto result = session->observe_result(active->output.acquire_fence.Wait(timeout));
                if (result != VK_SUCCESS)
                    return Err(Error { Stage::Acquire, result });
            }
        }
        auto released = release_acquired(timeout);
        if (released.is_err())
            return released;
        for (auto &sync : presents) {
            if (!sync.pending || !maintenance())
                continue;
            auto result = session->observe_result(sync.fence.Wait(timeout));
            if (result != VK_SUCCESS)
                return Err(Error { result == VK_TIMEOUT ? Stage::Timeout : Stage::Lost, result });
            sync.pending = false;
        }
        return Ok(empty {});
    }
    enum class State { Empty,
                       Ready,
                       Prepared,
                       Submitted,
                       Complete,
                       Unavailable,
                       Closed,
                       Lost } state { State::Empty };
    void accept_visible_images(const OwnedFrame &visible) {
        acknowledge_recorded_images();
        // The worker can release the submitted frame while its content is still on screen.
        if (windowed)
            presented_images.clear();
        for (const auto &sample : visible.samples) {
            if (sample.kind == DrawKind::Image) {
                image_retention.sampled(sample.image_id, sample.gpu, sample.retain_image);
                if (windowed)
                    presented_images.push(sample.gpu.clone());
            }
        }
    }
    void trim_retained_images() const {
        acknowledge_recorded_images();
        image_retention.trim();
        images.prune();
    }
    Serial submission {};
    bool reported {};
    ~Impl() {
        if (session.is_some()) {
            auto retired = retire(~Serial {});
            if (retired.is_err()) {
                auto result = session->wait_idle();
                if ((result != VK_SUCCESS && result != VK_ERROR_DEVICE_LOST) || retire(~Serial {}).is_err())
                    rstd::panic("cannot retire renderer device resources");
            }
        }
        if (windowed && session.is_some() && state != State::Closed) {
            auto result = session->wait_idle();
            if (result != VK_SUCCESS && result != VK_ERROR_DEVICE_LOST)
                rstd::panic("cannot retire renderer device resources");
        }
        clear_resources();
        if (windowed && session.is_some())
            session->release_surface();
    }
    void clear_resources() {
        textures = None();
        frame = None();
        recorded_stats = None();
        scopes = vk::GraphicsScopeCache {};
        retained_layers.clear();
        frame_resources->lock().unwrap()->clear();
        presents.clear();
        presentation_timing.reset();
        presentation_pass = None();
        glyph_cache.clear();
        color_glyph_cache.clear();
        recorded_image_frames.clear();
        presented_images.clear();
        image_retention.clear();
        images.clear();
        path_cache.clear();
        draw_blocks.clear();
        scratch = {};
        compiler = None();
        graph_shape = None();
        pending_sampled.clear();
        sampled_layout = None();
        assets = None();
    }
};

Renderer::Renderer() : impl_(RenderStorage::make_in(memory_allocator(MemoryKind::RenderCache))) {}
Renderer::~Renderer() = default;
auto Renderer::set_pipeline_preparation_mode(vk::PipelinePreparationMode mode) -> Result<empty, Error> {
    if (impl_->initialized)
        return Err(Error { Stage::State });
    impl_->pipeline_mode = mode;
    return Ok(empty {});
}
auto Renderer::pipeline_cache_stats() const -> vrento::resource_registry::PipelineCacheStats {
    return impl_->assets ? (*impl_->assets)->lock().unwrap()->pipelines.stats() : vrento::resource_registry::PipelineCacheStats {};
}
auto Renderer::initialize(bool validation) -> Result<empty, Error> {
    if (impl_->state == Impl::State::Closed)
        impl_ = RenderStorage::make_in(memory_allocator(MemoryKind::RenderCache));
    return impl_->observe_result(initialize_impl(nullptr, validation, true));
}
auto Renderer::initialize(SurfaceHost &host, bool validation, bool readback) -> Result<empty, Error> {
    if (impl_->state == Impl::State::Closed)
        impl_ = RenderStorage::make_in(memory_allocator(MemoryKind::RenderCache));
    return impl_->observe_result(initialize_impl(&host, validation, readback));
}
namespace {
struct SurfaceAdapter {
    SurfaceHost &host;
    Option<Error> error;
    explicit SurfaceAdapter(SurfaceHost &host) : host(host) {}
    auto create(const vvk::Instance &instance) -> Result<vk::SessionSurface, vk::DeviceSessionError> {
        auto result = host.create_surface(instance);
        if (result.is_err()) {
            error = Some(result.unwrap_err());
            return Err(vk::DeviceSessionError { vk::DeviceSessionStage::Surface, error->result });
        }
        return Ok(result.unwrap());
    }
};
} // namespace
auto Renderer::initialize_impl(SurfaceHost *host, bool validation, bool readback) -> Result<empty, Error> {
    auto &self = *impl_;
    if (self.state != Impl::State::Empty)
        return Err(Error { Stage::State });
    self.state = Impl::State::Unavailable;
    self.windowed = host != nullptr;
    self.readback_enabled = readback;
    if (host) {
        self.preferred_composite_alpha = host->preferred_composite_alpha();
        self.presentation_timing_enabled = host->presentation_timing_enabled();
    }
    Vec<vk::Extension> instance_extensions;
    if (host) {
        auto extensions = host->instance_extensions();
        if (extensions.is_err())
            return Err(extensions.unwrap_err());
        instance_extensions = extensions.unwrap();
        instance_extensions.push({ false, "VK_KHR_get_surface_capabilities2"_str });
        instance_extensions.push({ false, "VK_EXT_surface_maintenance1"_str });
    }
    vk::Extension required[] { { true, "VK_KHR_swapchain"_str }, { false, "VK_EXT_swapchain_maintenance1"_str } };
    vk::DeviceSessionOptions options;
    options.instance_extensions = instance_extensions.as_slice();
    options.device_extensions = slice<vk::Extension>::from_raw_parts(required, usize(host ? 2 : 0));
    options.extent = host ? host->pixel_extent() : VkExtent2D { 1, 1 };
    options.swapchain = host ? self.swapchain_options() : vk::SwapchainOptions {};
    options.validation = validation;
    Option<SurfaceAdapter> adapter;
    if (host)
        adapter = Some(SurfaceAdapter(*host));
    Option<mut_ref<dyn<vk::SessionSurfaceFactory>>> surface;
    if (adapter.is_some())
        surface = Some(dyn<vk::SessionSurfaceFactory>::from_ref(*adapter).as_mut_ref());
    auto created = vk::DeviceSession::create(options, surface, Some(memory_allocator(MemoryKind::VulkanHost)), memory_allocator(MemoryKind::RenderCache));
    if (created.is_err()) {
        if (adapter.is_some() && adapter->error.is_some())
            return Err(*adapter->error);
        return Err(Error::session(created.unwrap_err()));
    }
    self.session = Some(created.unwrap());
    rstd_try(finish_initialize());
    if (host)
        return prepare_surface_presentation(*host, options.extent, 1'000'000'000);
    return Ok(empty {});
}
auto Renderer::prepare_surface_presentation(SurfaceHost &host, VkExtent2D requested, Serial timeout_nanoseconds)
    -> Result<empty, Error> {
    auto &self = *impl_;
    self.surface_preparation = host.prepare_presentation(self.device().swapchain().composite_alpha());
    const auto extent = host.pixel_extent();
    if (extent.width != requested.width || extent.height != requested.height)
        return resize_impl(extent, timeout_nanoseconds, {}, true);
    return Ok(empty {});
}
auto Renderer::initialize(vk::DeviceSession session, bool readback) -> Result<empty, Error> {
    if (impl_->state == Impl::State::Closed)
        impl_ = RenderStorage::make_in(memory_allocator(MemoryKind::RenderCache));
    return impl_->observe_result(initialize_session_impl(rstd::move(session), readback));
}
auto Renderer::initialize_session_impl(vk::DeviceSession session, bool readback) -> Result<empty, Error> {
    auto &self = *impl_;
    if (self.state != Impl::State::Empty || !session.valid())
        return Err(Error { Stage::State });
    if (session.lost())
        return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
    self.state = Impl::State::Unavailable;
    self.readback_enabled = readback;
    self.session = Some(rstd::move(session));
    return finish_initialize();
}
auto Renderer::device_epoch() const -> Serial { return impl_->session.is_some() ? impl_->session->epoch() : 0; }
auto Renderer::device_lost() const -> bool {
    return impl_->state == Impl::State::Lost || (impl_->session.is_some() && impl_->session->lost());
}
auto Renderer::device_session() const -> Result<vk::DeviceSession, Error> {
    if (device_lost())
        return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
    if (!impl_->initialized || impl_->state == Impl::State::Closed || impl_->state == Impl::State::Lost)
        return Err(Error { Stage::State });
    return Ok(vk::DeviceSession(*impl_->session));
}
auto Renderer::prepare_effect(const EffectProgram &program) -> Result<empty, Error> {
    (void)rstd_try(device_session());
    if (!program.valid() || !impl_->assets)
        return Err(Error { Stage::Shader });
    auto assets = (*impl_->assets)->lock().unwrap();
    (void)rstd_try(assets->custom_pipeline(program));
    vk::RenderPassResourceDesc signature;
    signature.color_format = format;
    (void)rstd_try(assets->custom_composite(signature, false));
    (void)rstd_try(assets->custom_composite(signature, true));
    return Ok(empty {});
}
auto Renderer::finish_initialize() -> Result<empty, Error> {
    auto &self = *impl_;
    self.textures = Some(
        rstd_try(vk::TextureContext::create(*self.session), Err(Error::texture(Stage::Allocation, rstd::move(_e)))));
    const auto &device = self.device().handle();
    self.write_timestamp = reinterpret_cast<PFN_vkCmdWriteTimestamp>(
        device.Dispatch().vkGetDeviceProcAddr(*device, "vkCmdWriteTimestamp"));
    auto features = self.device().gpu().GetFormatProperties(format).optimalTilingFeatures;
    if ((features & (VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) !=
        (VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT))
        return Err(Error { Stage::Unsupported });
    if (self.windowed) {
        if (self.maintenance())
            self.release_images =
                reinterpret_cast<PFN_vkReleaseSwapchainImagesEXT>(self.device().handle().Dispatch().vkGetDeviceProcAddr(
                    *self.device().handle(),
                    "vkReleaseSwapchainImagesEXT"));
        if (self.maintenance() && !self.release_images)
            return Err(Error::session(vk::DeviceSessionError::from(
                vk::DeviceSessionStage::Device,
                { "load swapchain maintenance"_Str, vk::BackendCause::Unsupported("vkReleaseSwapchainImagesEXT"_Str) })));
        auto destination =
            self.device().gpu().GetFormatProperties(self.device().swapchain().format()).optimalTilingFeatures;
        if (!(features & VK_FORMAT_FEATURE_BLIT_SRC_BIT) || !(destination & VK_FORMAT_FEATURE_BLIT_DST_BIT))
            return Err(Error { Stage::Unsupported });
        rstd_try(self.presentation_sync());
        self.frame_resources->lock().unwrap()->set_window_extent(self.device().swapchain().extent());
    }
    auto assets = Arc<Mutex<UiAssets>>::make_in(memory_allocator(MemoryKind::RenderCache), *self.session);
    rstd_try(assets->lock().unwrap()->initialize(self.pipeline_mode));
    self.assets = Some(rstd::move(assets));
    self.initialized = true;
    self.state = Impl::State::Ready;
    return Ok(empty {});
}

auto Renderer::prepare(FramePlan plan, DrawOptions options) -> Result<empty, Error> {
    if (impl_->is_lost())
        return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
    auto prepared = impl_->observe_result(prepare_impl(rstd::move(plan), options));
    if (prepared.is_err())
        impl_->trim_retained_images();
    return prepared;
}
auto Renderer::record(tex::Submission &work, FramePlan plan, tex::TextureViewRef target, rg::AttachmentLoad load,
                      DrawOptions options) -> Result<empty, Error> {
    auto &self = *impl_;
    if (self.is_lost())
        return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
    if (self.windowed)
        return Err(Error { Stage::Unsupported });
    auto prepared = prepare_impl(rstd::move(plan), options, Some(rstd::move(target)), load, &work);
    if (prepared.is_err()) {
        auto failed = self.observe_result(rstd::move(prepared));
        self.trim_retained_images();
        return failed;
    }
    auto owner = self.frame->clone();
    auto frame = owner->lock().unwrap();
    frame->gpu->preparation.lock().unwrap()->receipt = Some(work.receipt());
    work.retain(owner.clone());
    auto recorded = frame->execution.program->record(work);
    if (recorded.is_ok())
        self.track_recorded_images(*frame);
    self.frame = None();
    self.state = Impl::State::Ready;
    self.trim_retained_images();
    if (recorded.is_err()) {
        auto error = recorded.unwrap_err();
        auto result = Error::graph(rstd::move(error));
        result.stage = Stage::Record;
        Result<empty, Error> failed = Err(result);
        return self.observe_result(rstd::move(failed));
    }
    self.recorded_stats = Some(frame->statistics());
    return Ok(empty {});
}
auto Renderer::prepare_impl(FramePlan plan, DrawOptions options, Option<tex::TextureViewRef> target_override,
                            rg::AttachmentLoad load, tex::Submission *external_work) -> Result<empty, Error> {
    auto &self = *impl_;
    if (self.state != Impl::State::Ready && self.state != Impl::State::Complete)
        return Err(Error { Stage::State });
    if (self.frame)
        self.lock_frame()->resident_results.clear();
    auto surface = plan.surface();
    auto [width, height] = surface.raster_size();
    if (self.windowed) {
        const auto extent = self.device().swapchain().extent();
        if (surface.presentation) {
            const auto expected = surface.presentation->extent;
            if (expected.width != extent.width || expected.height != extent.height || !self.presentation_pass)
                return Err(Error { Stage::Surface, VK_ERROR_OUT_OF_DATE_KHR });
        } else {
#if __is_target_environment(android)
            // SurfaceView can report the new size before WSI updates the buffer extent.
            if (width != extent.width || height != extent.height)
                return Err(Error { Stage::Surface, VK_ERROR_OUT_OF_DATE_KHR });
#endif
            width = extent.width;
            height = extent.height;
        }
    }
    if (!(surface.logical_size.width > 0 && surface.logical_size.height > 0) || width < 1 || height < 1)
        return Err(Error { Stage::Unsupported });
    const auto max_extent = self.device().limits().maxImageDimension2D;
    if (auto extent = rstd::cmp::max(width, height); extent > max_extent)
        return Err(Error::limit_exceeded("frame_extent"_str, extent, max_extent));
    const VkExtent2D raster_extent { static_cast<unsigned>(width), static_cast<unsigned>(height) };
    if (plan.pass_count() >= usize(no_clip))
        return Err(Error::limit_exceeded("frame_pass_index"_str, plan.pass_count(), no_clip - 1));
    const auto max_storage_bytes = self.device().limits().maxStorageBufferRange;
    const auto max_clips = rstd::cmp::min(usize(max_storage_bytes / sizeof(GpuClip)), usize((1u << 24) + 1));
    if (plan.clips().len() > max_clips)
        return Err(Error::limit_exceeded("frame_clips"_str, plan.clips().len(), max_clips));
    {
        auto assets = (*self.assets)->lock().unwrap();
        auto ready = rstd_try(assets->warm({ .color_format = format }));
        auto target_format = target_override ? vk::ToVkType(target_override->texture().description().format) : format;
        if (target_format != format)
            ready &= rstd_try(assets->warm({ .color_format = target_format }));
        if (!ready)
            return Err(Error { Stage::Pending, VK_NOT_READY });
    }
    self.trim_retained_images();
    self.acknowledge_uploads();
    {
        auto resources = self.frame_resources->lock().unwrap();
        if (self.windowed)
            resources->set_window_extent(raster_extent);
        resources->begin_layer_frame();
    }
    self.scopes.collect();
    if (self.assets)
        (*self.assets)->lock().unwrap()->pipelines.PruneExpired();
    if (self.frame.is_some()) {
        auto active = self.lock_frame();
        if (active->output.acquired) {
            if (!active->output.presented)
                return Err(Error { Stage::State });
            auto result = active->output.acquire_fence.Wait(0);
            if (result != VK_SUCCESS)
                return Err(Error { Stage::Timeout, result });
        }
    }
    Option<rstd::time::Instant> prepare_start;
    if (options.timings)
        prepare_start = Some(rstd::time::Instant::now());
    auto candidate = Arc<Mutex<OwnedFrame>>::make_in(memory_allocator(MemoryKind::RenderFrame),
                                                     *self.session,
                                                     self.frame_resources.clone(),
                                                     rstd::move(plan));
    auto owned = candidate->lock().unwrap();
    auto &frame = *owned;
    frame.options = options;
    frame.stats.frame = frame.plan.identity();
    frame.timings.frame = frame.plan.identity();
    frame.extent = raster_extent;
    if (self.windowed && surface.presentation)
        frame.output.content_offset = { rstd::int32_t(surface.presentation->content_x),
                                        rstd::int32_t(surface.presentation->content_y) };
    const auto presentation_clip = frame.plan.surface_clip();
    if (self.presentation_pass)
        frame.output.presentation_pipeline = Some(
            rstd_try((*self.assets)->lock().unwrap()->prepare_presentation(presentation_signature(self.device().swapchain().format()))));
    // The window output applies the surface mask after the scene has been blended.
    const Index scene_pass = presentation_clip != no_clip ? 1 : 0;
    const Index first_pass = frame.output.presentation_pipeline ? scene_pass : 0;
    const auto &device = self.device().handle();
    const auto &d = device.Dispatch();
    auto fail = [&](Stage stage, VkResult result) -> Result<empty, Error> {
        return Err(Error { stage, result });
    };
    auto &clip_data = self.scratch.clips;
    clip_data.clear();
    clip_data.reserve(frame.plan.clips().len());
    for (const auto &source : frame.plan.clips()) {
        auto clip = gpu_clip(source);
        if (!clip)
            return Err(Error { Stage::Unsupported });
        clip_data.push(clip.unwrap());
    }
    CpuSample resolve(frame.metric(&FrameTimings::resolve));
    const auto raster_x = frame.extent.width / static_cast<float>(surface.logical_size.width);
    const auto raster_y = frame.extent.height / static_cast<float>(surface.logical_size.height);
    // Reclaim before validating cached UVs. A pending prepare may retry this same frame.
    if (!self.glyph_preparation || *self.glyph_preparation != frame.stats.frame) {
        const auto budget = glyph_retention_budget(frame.extent);
        self.glyph_cache.begin_frame(budget);
        self.color_glyph_cache.begin_frame(budget);
        self.glyph_preparation = Some(frame.plan.identity());
    }
    self.glyph_cache.set_coverage_mode(options.glyph_coverage);
    self.draw_blocks.begin(surface, frame.extent, self.glyph_cache.index_epoch(), self.color_glyph_cache.index_epoch(), options);
    Option<DrawTrace> trace;
    if (self.sample_draw_trace())
        trace = Some(DrawTrace {});
    frame.retain_layer_pixels = !target_override && !external_work && !trace;
    select_layer_hits(frame, self.retained_layers.as_slice(), first_pass);
    auto draw_lists = self.scratch.acquire_draws();
    DrawPreparation prep(*draw_lists.get_mut().unwrap(), self.scratch.draw_buffers, frame.plan.pass_count() - usize(first_pass));
    rstd_try(resolve_items(frame, prep, self.draw_blocks, self.glyph_cache, self.color_glyph_cache,
                           self.device().limits().maxImageDimension2D, *self.session, raster_x, raster_y, first_pass, trace ? &*trace : nullptr));
    auto &path_vertices = self.scratch.paths;
    path_vertices.clear();
    const auto max_path_vertices = usize(max_storage_bytes / sizeof(PathVertex));
    rstd_try(prepare_path_clips(frame, prep.lists, clip_data, path_vertices, raster_x, raster_y, max_path_vertices));
    resolve.pause();
    CpuSample visibility(frame.metric(&FrameTimings::visibility));
    const RasterBounds raster { 0, 0, double(frame.extent.width), double(frame.extent.height) };
    auto &coverage = self.scratch.coverage;
    coverage.clear();
    if (options.culling || options.scissor || options.clip_elision)
        visibility::prepare_clips(coverage, clip_data.as_slice(), frame.plan.clips(), raster, raster_x, raster_y, options.clip_elision);
    auto culled = cull_items(frame, prep, self.draw_blocks, clip_data.as_slice(), coverage.as_slice(), raster_x, raster_y);
    visibility.pause();
    rstd_try(culled);
    if (trace)
        trace->log(frame, prep.lists.logical.len());
    resolve.resume();
    CpuSample path_prepare(frame.metric(&FrameTimings::path_prepare));
    rstd_try(prepare_paths(frame, prep, self.path_cache, path_vertices, raster_x, raster_y, max_path_vertices));
    path_prepare.pause();
    frame.stats.path_mesh_vertices = path_vertices.len().to_primitive();
    frame.stats.path_mesh_cache_bytes = self.path_cache.bytes.to_primitive();
    // Instance references are exact integers stored in a float slot.
    const auto max_words =
        rstd::cmp::min(usize(max_storage_bytes / sizeof(GradientWord)), usize(1 << 24));
    auto &gradients = self.scratch.gradients;
    rstd_try(prepare_gradients(prep, gradients, max_words));
    resolve.pause();
    rstd_try(prepare_atlases(frame, prep.lists, self.glyph_cache, self.color_glyph_cache, *self.textures));
    if (target_override) {
        const auto &view = *target_override;
        if (!view.valid())
            return Err(Error { Stage::State });
        const auto &desc = view.texture().description();
        auto extent = tex::mip_extent(desc, view.description().range.first_mip);
        if (extent.width != frame.extent.width || extent.height != frame.extent.height ||
            (desc.format != vrento::TextureFormat::RGBA8 && desc.format != vrento::TextureFormat::RGBA8_SRGB) ||
            desc.samples != 1)
            return Err(Error { Stage::Unsupported });
    }
    const auto logical_passes = prep.lists.logical.len();
    frame.reserve_targets(logical_passes);
    const auto scene_target = usize(scene_pass - first_pass);
    const auto areas = layer_areas(frame, prep, scene_target, clip_data.as_slice(), coverage.as_slice());
    const auto target_use = self.windowed ? TargetUse::WindowSized : TargetUse::Independent;
    const auto target_purpose = [scene_target](usize target) {
        return target == usize() || target == scene_target ? tex::TextureMemoryPurpose::MainRenderTarget
                                                           : tex::TextureMemoryPurpose::RenderTarget;
    };
    const auto cache_limits = self.frame_resources->lock().unwrap()->limits;
    Serial layer_budget = rstd::cmp::min(Serial(32 * 1024 * 1024), cache_limits.max_cached_bytes);
    Index layer_slots = rstd::cmp::min(Index(64), cache_limits.max_cached_entries);
    for (const auto &use : frame.retained_layers)
        if (use.hit) {
            const auto bytes = use.entry->color->target.bytes();
            layer_budget -= rstd::cmp::min(layer_budget, bytes);
            --layer_slots;
        }
    for (usize i {}; i < logical_passes; ++i) {
        if (i == usize() && target_override) {
            frame.gpu_mut().targets.push(Target { target_override->texture(), *target_override, frame.extent, false });
            frame.textures.push(rg::ResourceId {});
            continue;
        }
        const auto area = areas[i];
        if (i != usize() && i != scene_target) {
            auto &retained = frame.retained_layers[i];
            if (layer_slots && !retained.hit) {
                rstd_try(prepare_retained_layer(frame, prep.lists.logical[i].as_slice(), i, first_pass, area,
                                                self.retained_layers.as_slice(), *self.textures, layer_budget));
                if (retained.entry)
                    --layer_slots;
            }
            if (retained.entry) {
                frame.gpu_mut().targets.push(retained.entry->color->borrow());
                frame.textures.push(rg::ResourceId {});
                continue;
            }
        }
        const bool local = !same_rect(area, { {}, frame.extent });
        const auto use = i == usize() || i == scene_target ? target_use : TargetUse::Layer;
        auto target = rstd_try(self.frame_resources->lock().unwrap()->target(*self.textures, area.extent, vrento::TextureFormat::RGBA8_SRGB, use, 1, target_purpose(i)));
        target.origin = area.offset;
        target.surface_coordinates = local;
        frame.gpu_mut().targets.push(rstd::move(target));
        frame.textures.push(rg::ResourceId {});
    }
    if (!path_vertices.is_empty() || !frame.gpu->clip_meshes.is_empty()) {
        frame.path_attachments.resize_with(logical_passes, [] {
            return OwnedFrame::PathAttachments {};
        });
        for (usize i {}; i < logical_passes; ++i) {
            bool needed = false;
            for (const auto &item : prep.lists.logical[i])
                needed |= item.kind == DrawKind::Path || item.path_clip != no_clip;
            if (!needed)
                continue;
            const auto &target = frame.gpu->targets[i];
            const auto color = target.image.description().format;
            const auto extent = target.extent;
            const auto use = target.use;
            const auto coverage = rstd_try((*self.assets)->lock().unwrap()->coverage_target(*self.textures, color, extent, i == usize() && target_override && load == rg::AttachmentLoad::Load));
            auto &attachments = frame.path_attachments[i];
            attachments.stencil = add_effect_target(frame, rstd_try(self.frame_resources->lock().unwrap()->target(*self.textures, extent, coverage.stencil, use, coverage.samples, target_purpose(i))));
            if (coverage.samples != 1) {
                attachments.multisample = add_effect_target(frame, rstd_try(self.frame_resources->lock().unwrap()->target(*self.textures, extent, color, use, coverage.samples, target_purpose(i))));
            }
        }
    }
    rstd_try(segment_draws(frame, prep, *self.textures, *(*self.assets)->lock().unwrap(), coverage.as_slice(),
                           target_override ? load : rg::AttachmentLoad::Clear, gradients, max_words));
    rstd_try(prepare_images(frame, prep, self.images, *self.textures));
    auto &segments = prep.scratch.segments;
    bool backdrop {}, layers {};
    usize item_count {};
    for (const auto &segment : segments) {
        item_count += prep.lists[segment.list].len();
        backdrop |= segment.effects;
        layers |= segment.layers;
    }
    if (layers)
        rstd_try((*self.assets)->lock().unwrap()->register_layers());
    else if (backdrop)
        rstd_try((*self.assets)->lock().unwrap()->register_backdrop());
    const auto pipeline_count = layers ? ui_layer_pipeline_count : backdrop ? ui_backdrop_pipeline_count
                                                                            : ui_pipeline_count;
    for (const auto &paths : frame.path_attachments)
        if (paths.stencil != no_clip) {
            const auto samples = frame.gpu->targets[usize(paths.stencil)].image.description().samples;
            rstd_try((*self.assets)->lock().unwrap()->register_stencil(VkSampleCountFlagBits(samples), pipeline_count));
        }
    if (clip_data.is_empty())
        clip_data.push(GpuClip {});
    auto buffer_bytes = clip_data.len().to_primitive() * sizeof(GpuClip);
    frame.gpu_mut().clips = rstd_try(self.frame_resources->lock().unwrap()->buffer(self.device(), buffer_bytes, FrameBufferKind::Storage));
    {
        auto memory = frame.gpu->clips.allocation();
        auto mapping = rstd_try(memory.map(), Err(Error { Stage::Allocation, _e.api_result }));
        rstd::mem::memcpy(mapping.data(), clip_data.as_slice().as_raw_ptr(), usize(buffer_bytes));
        rstd_try(memory.flush(), Err(Error { Stage::Allocation, _e.api_result }));
    }
    CpuSample pack_instances(frame.metric(&FrameTimings::instance_data));
    auto &instance_data = self.scratch.instances;
    instance_data.clear();
    instance_data.reserve(item_count);
    for (auto &segment : segments) {
        segment.first = static_cast<Index>(instance_data.len().to_primitive());
        const auto elide = options.clip_elision && usize(segment.target) < logical_passes;
        for (const auto &paint : prep.lists[segment.list]) {
            auto data = paint.data;
            auto shader_clip = paint.clip;
            if (elide && shader_clip != no_clip) {
                const auto &inner = coverage[usize(shader_clip)].inner;
                if (inner && visibility::quad_inside(data, frame.extent, *inner)) {
                    shader_clip = no_clip;
                    ++frame.stats.clip_elided_items;
                }
            }
            data.params[2] = shader_clip == no_clip ? -1 : static_cast<float>(shader_clip);
            instance_data.push(rstd::move(data));
        }
    }
    frame.stats.items = instance_data.len().to_primitive();
    for (auto &mesh : frame.gpu_mut().clip_meshes) {
        if (!mesh || !mesh->count)
            continue;
        DrawData data {};
        data.surface[0] = float(surface.logical_size.width);
        data.surface[1] = float(surface.logical_size.height);
        data.row0[3] = raster_x;
        data.row1[3] = raster_y;
        mesh->instance = Index(instance_data.len().to_primitive());
        instance_data.push(rstd::move(data));
    }
    if (frame.output.presentation_pipeline) {
        DrawData data {};
        rectangle_values(data.rect, { 0, 0, surface.logical_size.width, surface.logical_size.height });
        transform_values(data, {});
        data.surface[0] = data.rect[2];
        data.surface[1] = data.rect[3];
        data.row0[3] = raster_x;
        data.row1[3] = raster_y;
        data.params[2] = presentation_clip == no_clip ? -1.f : static_cast<float>(presentation_clip);
        data.params[3] = 1;
        if (surface.presentation && surface.presentation->shadow) {
            const auto &presentation = *surface.presentation;
            const auto &shadow = *presentation.shadow;
            rectangle_values(data.rect, { -float(presentation.content_x) / raster_x, -float(presentation.content_y) / raster_y, float(presentation.extent.width) / raster_x, float(presentation.extent.height) / raster_y });
            radii_values(data.radial, surface.corners);
            data.uv[0] = float(shadow.offset_y);
            data.uv[1] = float(shadow.sigma);
            data.uv[2] = float(shadow.spread);
            data.params[0] = float(shadow.opacity);
            frame.output.window_shadow = true;
        }
        frame.output.presentation_instance = static_cast<Index>(instance_data.len().to_primitive());
        instance_data.push(rstd::move(data));
    }
    if (instance_data.is_empty())
        instance_data.push(DrawData {});
    buffer_bytes = instance_data.len().to_primitive() * sizeof(DrawData);
    if (buffer_bytes > max_storage_bytes)
        return Err(Error::limit_exceeded("instance_storage_bytes"_str, buffer_bytes, max_storage_bytes));
    frame.stats.instance_bytes = buffer_bytes;
    frame.gpu_mut().instances =
        rstd_try(self.frame_resources->lock().unwrap()->buffer(self.device(), buffer_bytes, FrameBufferKind::Storage));
    {
        auto memory = frame.gpu->instances.allocation();
        auto mapping = rstd_try(memory.map(), Err(Error { Stage::Allocation, _e.api_result }));
        rstd::mem::memcpy(mapping.data(), instance_data.as_slice().as_raw_ptr(), usize(buffer_bytes));
        rstd_try(memory.flush(), Err(Error { Stage::Allocation, _e.api_result }));
    }
    pack_instances.pause();
    if (!path_vertices.is_empty()) {
        CpuSample path_upload(frame.metric(&FrameTimings::path_upload));
        buffer_bytes = path_vertices.len().to_primitive() * sizeof(PathVertex);
        frame.gpu_mut().path_data =
            rstd_try(self.frame_resources->lock().unwrap()->buffer(self.device(), buffer_bytes, FrameBufferKind::Storage));
        auto memory = frame.gpu->path_data.allocation();
        auto mapping = rstd_try(memory.map(), Err(Error { Stage::Allocation, _e.api_result }));
        rstd::mem::memcpy(mapping.data(), path_vertices.as_slice().as_raw_ptr(), usize(buffer_bytes));
        rstd_try(memory.flush(), Err(Error { Stage::Allocation, _e.api_result }));
    }
    if (!gradients.is_empty()) {
        buffer_bytes = gradients.len().to_primitive() * sizeof(GradientWord);
        frame.gpu_mut().gradient_data =
            rstd_try(self.frame_resources->lock().unwrap()->buffer(self.device(), buffer_bytes, FrameBufferKind::Storage));
        auto memory = frame.gpu->gradient_data.allocation();
        auto mapping = rstd_try(memory.map(), Err(Error { Stage::Allocation, _e.api_result }));
        rstd::mem::memcpy(mapping.data(), gradients.as_slice().as_raw_ptr(), usize(buffer_bytes));
        rstd_try(memory.flush(), Err(Error { Stage::Allocation, _e.api_result }));
    }
    const auto &uniforms = prep.scratch.effect_uniforms;
    if (!uniforms.is_empty()) {
        buffer_bytes = uniforms.len().to_primitive();
        frame.gpu_mut().effect_uniforms =
            rstd_try(self.frame_resources->lock().unwrap()->buffer(self.device(), buffer_bytes, FrameBufferKind::Uniform));
        auto memory = frame.gpu->effect_uniforms.allocation();
        auto mapping = rstd_try(memory.map(), Err(Error { Stage::Allocation, _e.api_result }));
        rstd::mem::memcpy(mapping.data(), uniforms.as_slice().as_raw_ptr(), usize(buffer_bytes));
        rstd_try(memory.flush(), Err(Error { Stage::Allocation, _e.api_result }));
    }
    if (self.readback_enabled) {
        buffer_bytes = VkDeviceSize(frame.extent.width) * frame.extent.height * 4;
        frame.gpu_mut().readback =
            rstd_try(self.frame_resources->lock().unwrap()->buffer(self.device(), buffer_bytes, FrameBufferKind::Readback));
    }
    auto count = static_cast<unsigned>(item_count.to_primitive());
    count += bool(frame.output.presentation_pipeline);
    if (!count)
        count = 1;
    const auto effects = Index(frame.gpu->effects.len().to_primitive());
    const VkDescriptorPoolSize descriptor_sizes[] {
        { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, count * 4 },
        { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, count * 3 + effects * (max_effect_inputs - 3) },
        { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, effects * 2 }
    };
    frame.gpu->preparation.lock().unwrap()->descriptor_batch = Some(vk::acquire_transient_descriptors(
        *self.session,
        { count, slice<VkDescriptorPoolSize>::from_raw_parts(descriptor_sizes, usize(effects ? 3 : 2)) }));
    if (frame.output.presentation_pipeline) {
        auto assets = (*self.assets)->lock().unwrap();
        auto source = rstd_try(vk::native_view(frame.gpu->targets[usize()].view),
                               Err(Error::texture(Stage::Allocation, rstd::move(_e))));
        auto preparation = frame.gpu->preparation.lock().unwrap();
        auto result = draw_descriptor(self.device(), *frame.gpu, *preparation, frame.stats, options.timings, assets->descriptor(), { .source = source, .sampler = *assets->sampler }, frame.output.presentation_descriptor);
        if (result != VK_SUCCESS)
            return fail(Stage::Allocation, result);
    }
    auto result = device.CreateFence({ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO }, frame.output.fence.get_mut().unwrap()->value);
    if (result != VK_SUCCESS)
        return fail(Stage::Allocation, result);
    if (self.windowed) {
        result = device.CreateSemaphore({ VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO }, frame.output.acquire_semaphore);
        if (result == VK_SUCCESS)
            result = device.CreateFence({ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO }, frame.output.acquire_fence);
        if (result != VK_SUCCESS)
            return fail(Stage::Allocation, result);
    }
    CpuSample graph_assembly(frame.metric(&FrameTimings::graph_shape));
    const auto heap = rstd_try(try_memory_heap(), Err(Error { Stage::Allocation, VK_ERROR_OUT_OF_HOST_MEMORY }));
    // Bindings keep their own references. Only the vectors and lookup tables borrow this arena.
    GraphScratchArena graph_scratch(heap.page_size(), heap.allocator());
    const auto scratch = graph_scratch.allocator();
    Impl::GraphShape graph;
    constexpr Serial graph_scope = 1;
    using BindingSource = rstd::sync::Arc<dyn<vk::GraphBinding>>;
    GraphScratchVector<BindingSource> binding_sources(scratch);
    auto add_resource = [&](Impl::GraphShape::Resource resource, BindingSource binding) -> rg::ResourceId {
        const rg::ResourceId id { binding_sources.len().to_primitive() + 1, 1 };
        resource.id = id;
        graph.resources.push(rstd::move(resource));
        binding_sources.push(rstd::move(binding));
        return id;
    };
    auto texture = [&](const tex::TextureViewRef &view, bool imported, const BindingSource *source = nullptr)
        -> rg::ResourceId {
        const auto &range = view.description().range;
        const auto &desc = view.texture().description();
        auto extent = tex::mip_extent(desc, range.first_mip);
        const Impl::GraphShape::Resource resource { {},
                                                    rg::GraphResourceKind::Texture,
                                                    0,
                                                    range.mip_count,
                                                    range.layer_count,
                                                    imported,
                                                    vk::ToVkType(desc.format),
                                                    extent.width,
                                                    extent.height,
                                                    desc.samples,
                                                    tex::aspect_mask(range.aspect) };
        return add_resource(resource, source ? source->clone() : BindingSource::make_in(memory_allocator(MemoryKind::RenderFrame), vk::GraphTextureBinding(view)));
    };
    auto host_buffer = [&](FrameBuffer &buffer) -> rg::ResourceId {
        return add_resource({ {}, rg::GraphResourceKind::Buffer, buffer.capacity, 1, 1, true },
                            buffer.graph_binding(*self.session));
    };
    auto buffer_read = [&](rg::ResourceId id, Serial bytes, rg::PassUsage usage, rg::PassStages stages) {
        rg::PassResourceUse use { id, 0, rg::GraphAccess::Read, usage, stages };
        use.range.size = bytes;
        return use;
    };
    for (usize i {}; i < frame.gpu->targets.len(); ++i) {
        const auto &target = frame.gpu->targets[i];
        const bool retained = i < logical_passes && (frame.retained_layers[i].hit || frame.retained_layers[i].damage);
        frame.textures[i] = texture(target.view, retained || (i == usize() && target_override && load == rg::AttachmentLoad::Load), target.binding ? &*target.binding : nullptr);
    }
    auto clips = host_buffer(frame.gpu_mut().clips);
    auto instances = host_buffer(frame.gpu_mut().instances);
    const auto path_data = frame.gpu->path_data.capacity ? host_buffer(frame.gpu_mut().path_data) : rg::ResourceId {};
    const auto gradient_data =
        frame.gpu->gradient_data.capacity ? host_buffer(frame.gpu_mut().gradient_data) : rg::ResourceId {};
    const auto effect_uniforms =
        frame.gpu->effect_uniforms.capacity ? host_buffer(frame.gpu_mut().effect_uniforms) : rg::ResourceId {};
    GraphScratchVector<Index> glyph_samples(scratch), color_glyph_samples(scratch), image_samples(scratch);
    auto indices_for = [&](DrawKind kind) -> GraphScratchVector<Index> & {
        return kind == DrawKind::Glyph ? glyph_samples : kind == DrawKind::ColorGlyph ? color_glyph_samples
                                                                                      : image_samples;
    };
    for (usize i {}; i < frame.samples.len(); ++i) {
        auto &page = frame.samples[i];
        page.texture = texture(page.gpu->view, true, &page.gpu->binding);
        auto &indices = indices_for(page.kind);
        const auto cache = usize(page.cache_index);
        if (indices.len() <= cache)
            indices.resize(cache + usize(1), DrawSources::none);
        indices[cache] = Index(i.to_primitive());
    }
    auto cached_sample_index = [&](const PaintItem &paint) -> Index {
        const auto &indices = indices_for(paint.kind);
        const auto cache = usize(paint.resource_index);
        return cache < indices.len() ? indices[cache] : DrawSources::none;
    };
    GraphScratchVector<PassDrawSources> draw_sources(scratch);
    draw_sources.reserve(segments.len());
    SampleMask sampled_pages(frame.samples.len(), scratch), sampled_externals(frame.externals.len(), scratch);
    GraphScratchVector<GraphScratchVector<SampleUse>> target_reads(scratch);
    target_reads.resize_with(frame.textures.len(), [&] {
        return GraphScratchVector<SampleUse>(scratch);
    });
    for (usize index {}; index < segments.len(); ++index) {
        const auto &segment = segments[index];
        auto target = frame.textures[usize(segment.target)];
        const auto attachments = usize(segment.target) < frame.path_attachments.len()
                                     ? frame.path_attachments[usize(segment.target)]
                                     : OwnedFrame::PathAttachments {};
        const auto color = attachments.multisample == no_clip ? target : frame.textures[usize(attachments.multisample)];
        rg::GraphicsDescription graphics;
        graphics.color = Some(rg::GraphAttachment { color, segment.version, segment.load });
        rg::PassExecutionInfo pass;
        pass.id = { index.to_primitive() + 2 };
        pass.kind = segment.layers ? ui_layer_kind : segment.effects ? ui_effect_kind
                                                                     : ui_kind;
        if (segment.load == rg::AttachmentLoad::Load)
            pass.uses.push({ color, segment.version - 1, rg::GraphAccess::Read, rg::PassUsage::ColorAttachment, rg::PassStages::Color });
        pass.uses.push(
            { color, segment.version, rg::GraphAccess::Write, rg::PassUsage::ColorAttachment, rg::PassStages::Color });
        if (attachments.multisample != no_clip) {
            graphics.resolve = Some(rg::GraphAttachment { target, segment.version, rg::AttachmentLoad::Discard });
            pass.uses.push({ target, segment.version, rg::GraphAccess::Write, rg::PassUsage::ColorAttachment, rg::PassStages::Color });
        }
        if (attachments.stencil != no_clip) {
            const auto stencil = frame.textures[usize(attachments.stencil)];
            graphics.depth = Some(rg::GraphAttachment { stencil, segment.version, rg::AttachmentLoad::Clear, rg::AttachmentStore::Discard });
            rg::PassResourceUse use { stencil, segment.version, rg::GraphAccess::Write, rg::PassUsage::DepthAttachment, rg::PassStages::Depth };
            use.range.aspect = graph.resources[usize(stencil.value - 1)].aspects;
            pass.uses.push(rstd::move(use));
        }
        pass.uses.push(buffer_read(clips, frame.gpu->clips.capacity, rg::PassUsage::Storage, rg::PassStages::Fragment));
        pass.uses.push(buffer_read(instances, frame.gpu->instances.capacity, rg::PassUsage::Storage, rg::PassStages::Vertex | rg::PassStages::Fragment));
        if (path_data.valid() && attachments.stencil != no_clip) {
            pass.uses.push(buffer_read(path_data, frame.gpu->path_data.capacity, rg::PassUsage::Storage, rg::PassStages::Vertex));
        }
        sampled_pages.clear();
        sampled_externals.clear();
        bool needs_gradient = false, needs_effect_uniforms = false;
        const bool has_gradients = gradient_data.valid();
        auto items = prep.lists[segment.list].as_slice();
        for (usize draw {}; draw < items.len();) {
            const auto &item = items[draw];
            draw += usize(item.batch_count);
            if (item.kind == DrawKind::ColorGlyph)
                pass.kind |= ui_color_glyph;
            if (has_gradients && !needs_gradient)
                needs_gradient = paints_geometry(item.kind) || item.kind == DrawKind::LayerFilter;
            if (is_glyph(item.kind) || item.kind == DrawKind::Image) {
                const auto slot = cached_sample_index(item);
                if (slot == DrawSources::none)
                    return Err(Error::graph(vk::GraphExecutionError { vk::GraphExecutionStage::Prepare, pass.id }));
                sampled_pages.set(slot);
            } else if (item.kind == DrawKind::External) {
                sampled_externals.set(item.resource_index);
            } else if (item.kind == DrawKind::Effect) {
                needs_effect_uniforms = true;
                const auto &packet = frame.gpu->effects[usize(item.resource_index)];
                for (Index i {}; i < packet.count; ++i) {
                    const auto &input = packet.inputs[i];
                    if (input.kind == DrawKind::Image)
                        sampled_pages.set(image_samples[usize(input.index)]);
                    else if (input.kind == DrawKind::External)
                        sampled_externals.set(input.index);
                }
            }
        }
        if (needs_gradient)
            pass.uses.push(buffer_read(gradient_data, frame.gpu->gradient_data.capacity, rg::PassUsage::Storage, rg::PassStages::Fragment));
        if (needs_effect_uniforms)
            pass.uses.push(buffer_read(effect_uniforms, frame.gpu->effect_uniforms.capacity, rg::PassUsage::Uniform, rg::PassStages::Fragment));
        PassDrawSources sources;
        auto sample = [&](rg::ResourceId id, rg::GraphIndex version) -> Result<Index, Error> {
            if (!id.valid() || id.value > graph.resources.len().to_primitive() ||
                graph.resources[usize(id.value - 1)].id != id)
                return Err(Error::graph(vk::GraphExecutionError { vk::GraphExecutionStage::Prepare, pass.id, id }));
            rg::PassResourceUse use { id, version, rg::GraphAccess::Read, rg::PassUsage::Sampled, rg::PassStages::Fragment };
            const auto &resource = graph.resources[usize(id.value - 1)];
            use.range.mip_count = resource.mips;
            use.range.layer_count = resource.layers;
            pass.uses.push(rstd::move(use));
            return Ok(Index(sources.sampled_count++));
        };
        auto target_sample = [&](Index target, Index version) -> Result<Index, Error> {
            auto &reads = target_reads[usize(target)];
            if (reads.len() <= usize(version))
                reads.resize(usize(version) + usize(1), SampleUse {});
            auto &use = reads[usize(version)];
            if (use.pass != pass.id)
                use = { pass.id, rstd_try(sample(frame.textures[usize(target)], version)) };
            return Ok(Index(use.ordinal));
        };
        // Keep graph declarations in resource-table order, independent of item order within a pass.
        rstd_try(sampled_pages.visit([&](Index slot) -> Result<empty, Error> {
            auto &page = frame.samples[usize(slot)];
            page.ordinal = rstd_try(sample(page.texture, 0));
            return Ok(empty {});
        }));
        rstd_try(sampled_externals.visit([&](Index slot) -> Result<empty, Error> {
            auto &external = frame.externals[usize(slot)];
            if (!external.texture.valid()) {
                external.texture = texture(external.view, true);
                ++frame.stats.used_external_frames;
            }
            external.ordinal = rstd_try(sample(external.texture, 0));
            return Ok(empty {});
        }));
        sources.draws.reserve(items.len());
        for (usize draw_index {}; draw_index < items.len();) {
            const auto &item = items[draw_index];
            draw_index += usize(item.batch_count);
            DrawSources draw;
            if (uses_pass_texture(item.kind))
                draw.primary = rstd_try(target_sample(item.source_target, item.source_version));
            else if (item.kind == DrawKind::External)
                draw.primary = frame.externals[usize(item.resource_index)].ordinal;
            else if (is_glyph(item.kind) || item.kind == DrawKind::Image)
                draw.primary = frame.samples[usize(cached_sample_index(item))].ordinal;
            else if (item.kind == DrawKind::Effect) {
                const auto &packet = frame.gpu->effects[usize(item.resource_index)];
                for (Index i {}; i < packet.count; ++i) {
                    const auto &input = packet.inputs[i];
                    if (input.kind == DrawKind::Image)
                        sources.effect[i] = frame.samples[usize(image_samples[usize(input.index)])].ordinal;
                    else if (input.kind == DrawKind::External)
                        sources.effect[i] = frame.externals[usize(input.index)].ordinal;
                    else
                        sources.effect[i] = rstd_try(target_sample(input.index, input.version));
                }
            } else if (samples_texture(item.kind))
                return Err(Error::graph(vk::GraphExecutionError { vk::GraphExecutionStage::Prepare, pass.id }));
            if (item.original_target != no_clip)
                draw.original = rstd_try(target_sample(item.original_target, item.original_version));
            if (item.mask_target != no_clip)
                draw.mask = rstd_try(target_sample(item.mask_target, item.mask_version));
            sources.draws.push(rstd::move(draw));
        }
        draw_sources.push(rstd::move(sources));
        pass.graphics = Some(graphics);
        graph.passes.push(rstd::move(pass));
    }
    if (!self.compiler) {
        self.compiler = Some(vk::Renderer(*self.session));
        self.compiler
            ->bind(rstd::sync::Arc<dyn<vk::PassFactory>>::make_in(memory_allocator(MemoryKind::RenderCache),
                                                                  vk::TypedPassFactory<UiDrawPassDesc, UiPassFactory> { UiPassFactory { self.assets->clone() } }))
            .unwrap();
    }
    graph_assembly.pause();
    if (!self.graph_shape || *self.graph_shape != graph) {
        CpuSample compile(frame.metric(&FrameTimings::graph_compile));
        vrento::fg::FrameGraphBuilder builder(graph_scope);
        for (const auto &resource : graph.resources) {
            vrento::fg::ResourceDescription desc { .id = resource.id,
                                                   .kind = resource.kind,
                                                   .bytes = resource.bytes,
                                                   .mip_levels = resource.mips,
                                                   .layers = resource.layers,
                                                   .aspects = resource.aspects };
            rstd_try(resource.imported ? builder.import_resource(rstd::move(desc))
                                       : builder.create_resource(rstd::move(desc)),
                     Err(Error::graph(rstd::move(_e))));
        }
        for (const auto &pass : graph.passes) {
            rstd_try(builder.add_pass(pass.id), Err(Error::graph(rstd::move(_e))));
            for (const auto &use : pass.uses)
                if (use.access == rg::GraphAccess::Write) {
                    bool inherits =
                        pass.graphics && pass.graphics->color && pass.graphics->color->resource == use.resource &&
                        pass.graphics->color->load == rg::AttachmentLoad::Load;
                    rstd_try(builder.reserve_write(pass.id, { use.resource, use.version - 1 }, inherits, inherits),
                             Err(Error::graph(rstd::move(_e))));
                }
        }
        Vec<vk::PassInput> descriptions;
        auto sample_indices = RenderMap<vrento::fg::ResourceVersion, Index, GraphScratchAllocator>::make_in(scratch);
        auto sampled = cache_vector<vrento::fg::ResourceVersion>();
        for (const auto &pass : graph.passes) {
            UiDrawPassDesc desc;
            auto target_id = pass.graphics->color->resource;
            const auto &target = graph.resources[usize(target_id.value - 1)];
            desc.signature.color_format = target.format;
            desc.signature.samples = VkSampleCountFlagBits(target.samples);
            desc.signature.has_resolve_attachment = pass.graphics->resolve.is_some();
            desc.signature.has_depth_attachment = pass.graphics->depth.is_some();
            if (pass.graphics->depth)
                desc.signature.depth_format = graph.resources[usize(pass.graphics->depth->resource.value - 1)].format;
            desc.io.kind = pass.kind;
            desc.io.graphics = pass.graphics;
            for (const auto &use : pass.uses) {
                auto content = rstd_try(vrento::pass::ContentRef::bind(builder, { use.resource, use.version }),
                                        Err(Error::graph(rstd::move(_e))));
                vk::VulkanResourceUse value { rstd::move(content), use.usage, use.stages, use.range };
                if (use.access == rg::GraphAccess::Read) {
                    if (use.usage == rg::PassUsage::Sampled) {
                        const vrento::fg::ResourceVersion version { use.resource, use.version };
                        const auto existing = sample_indices.get(version);
                        const auto index = existing ? **existing : Index(sampled.len().to_primitive());
                        if (!existing) {
                            sampled.push(vrento::fg::ResourceVersion(version));
                            (void)sample_indices.insert(version, index);
                        }
                        desc.sampled.push(Index(index));
                    }
                    desc.io.inputs.push(rstd::move(value));
                } else
                    desc.io.outputs.push(rstd::move(value));
            }
            if (pass.graphics->color->load == rg::AttachmentLoad::Load) {
                auto version = pass.graphics->color->version;
                auto previous = vrento::pass::ContentRef::bind(builder, { target_id, version - 1 }).unwrap();
                auto output = vrento::pass::ContentRef::bind(builder, { target_id, version }).unwrap();
                desc.io.storage.push({ rstd::move(output), rstd::move(previous) });
            }
            descriptions.push(
                rstd_try(vk::declare_input(builder, pass.id, rstd::move(desc)), Err(Error::graph(rstd::move(_e)))));
        }
        auto graph_description = rstd_try(rstd::move(builder).finish(), Err(Error::graph(rstd::move(_e))));
        rstd_try(self.compiler->compile(rstd::move(graph_description), rstd::move(descriptions)),
                 Err(Error::graph(rstd::move(_e))));
        self.graph_shape = Some(rstd::move(graph));
        self.pending_sampled = rstd::move(sampled);
        self.sampled_layout = None();
    }
    if (self.compiler->pending()) {
        auto advanced =
            rstd_try(self.compiler->continue_compile(self.compiler->status().id), Err(Error::graph(rstd::move(_e))));
        if (advanced == vk::CompileProgress::Pending)
            return Err(Error { Stage::Pending, VK_NOT_READY });
    }
    CpuSample binding_build(frame.metric(&FrameTimings::graph_bind));
    auto compiled = self.compiler->compiled().unwrap();
    if (!self.sampled_layout) {
        const auto &description = compiled.description().frame_graph();
        auto slots = cache_vector<SampledSlot>();
        slots.reserve(self.pending_sampled.len());
        for (const auto &version : self.pending_sampled)
            slots.push({ version, { description.version_index(version) } });
        self.sampled_layout = Some(
            FrameSamples::Layout::make_in(memory_allocator(MemoryKind::RenderCache), rstd::move(slots)));
        self.pending_sampled.clear();
    }
    frame.gpu->preparation.lock().unwrap()->samples.slots = Some(self.sampled_layout->clone());
    auto bindings = compiled.make_bindings();
    const auto versions = compiled.description().binding_layout().versions();
    for (usize index {}; index < versions.len(); ++index) {
        const auto &version = versions[index];
        if (!version.used)
            continue;
        const auto id = version.version.resource;
        if (!id.valid() || id.value > binding_sources.len().to_primitive())
            return Err(Error::graph(vk::GraphExecutionError { vk::GraphExecutionStage::Binding, version.first_pass, id }));
        rstd_try(bindings.bind({ rg::GraphIndex(index.to_primitive()) }, binding_sources[usize(id.value - 1)].clone()),
                 Err(Error::graph(rstd::move(_e))));
    }
    GraphScratchVector<vk::PassFrameBinding> inputs(scratch);
    inputs.reserve(segments.len());
    Option<rstd::sync::Arc<ClipScissors>> scissors;
    if (options.scissor && !coverage.is_empty())
        scissors = Some(rstd::sync::Arc<ClipScissors>::make_in(memory_allocator(MemoryKind::RenderFrame),
                                                               build_clip_scissors(coverage.as_slice(), frame.extent)));
    frame.pass_stats = Some(Arc<Mutex<DrawStats>>::make_in(memory_allocator(MemoryKind::RenderFrame), frame.stats));
    for (usize index {}; index < segments.len(); ++index) {
        const auto &segment = segments[index];
        UiFrameData data { frame.gpu.clone(),
                           draw_lists.clone(),
                           segment.list,
                           rstd::move(draw_sources[index]),
                           segment.first,
                           frame.options,
                           frame.pass_stats->clone() };
        if (usize(segment.target) < logical_passes)
            data.scissors = scissors.clone();
        const auto &target = frame.gpu->targets[usize(segment.target)];
        if (target.surface_coordinates)
            data.viewport = { float(target.origin.x), float(target.origin.y), float(target.extent.width), float(target.extent.height) };
        data.damage = segment.damage;
        inputs.push(rstd_try(compiled.frame<UiDrawPass>({ index.to_primitive() + 2 }, 1, rstd::move(data)),
                             Err(Error::graph(rstd::move(_e)))));
    }
    binding_build.pause();
    if (options.timings && !external_work) {
        const auto families = self.device().gpu().GetQueueFamilyProperties();
        frame.timings.timestamp_valid_bits =
            families[usize(self.device().graphics_queue().family_index)].timestampValidBits;
        frame.timings.timestamp_period_nanoseconds = self.device().limits().timestampPeriod;
        if (frame.timings.timestamp_valid_bits && self.write_timestamp) {
            VkQueryPoolCreateInfo query { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
            query.queryType = VK_QUERY_TYPE_TIMESTAMP;
            query.queryCount = 2;
            frame.timings.query_result = device.CreateQueryPool(query, frame.queries);
            if (self.session->observe_result(frame.timings.query_result) == VK_ERROR_DEVICE_LOST)
                return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
            frame.timings.gpu_status =
                frame.timings.query_result == VK_SUCCESS ? GpuTimingStatus::Prepared : GpuTimingStatus::Failed;
        }
    }
    if (!external_work)
        frame.execution.owned_submission =
            Some(rstd_try(self.textures->Begin(), Err(Error::texture(Stage::Record, rstd::move(_e)))));
    auto &work = external_work ? *external_work : *frame.execution.owned_submission;
    frame.gpu->preparation.lock().unwrap()->receipt = Some(work.receipt());
    if (frame.queries) {
        auto native =
            rstd_try(vk::native_recording(work, *self.session), Err(Error::texture(Stage::Record, rstd::move(_e))));
        vvk::CommandBuffer(native, d).ResetQueryPool(*frame.queries, 0, 2);
        self.write_timestamp(native, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, *frame.queries, 0);
    }
    for (const auto &sample : frame.samples)
        for (const auto &upload : sample.uploads)
            rstd_try(work.commands()->Upload(upload.clone()), Err(Error::texture(Stage::Record, rstd::move(_e))));
    CpuSample instantiate(frame.metric(&FrameTimings::graph_instantiate));
    auto program =
        rstd_try(compiled.instantiate(rstd::move(bindings), inputs.as_slice(), Box<dyn<vk::GraphicsScopeBackend>>::make(ScopeBackend { self.scopes }), true, &work, &self.physical_slots),
                 Err(Error::graph(rstd::move(_e))));
    instantiate.pause();
    if (!program.ready())
        return fail(Stage::Pending, VK_NOT_READY);
    {
        auto preparation = frame.gpu->preparation.lock().unwrap();
        vk::retain_transient_descriptors(work, preparation->descriptor_batch.take().unwrap());
        auto stats = (*frame.pass_stats)->lock().unwrap();
        stats->descriptor_pool_creates += preparation->descriptor_allocations.pools;
        stats->descriptor_set_allocations += preparation->descriptor_allocations.sets;
        const auto scratch_stats = graph_scratch.stats();
        stats->graph_scratch_used_bytes = scratch_stats.used_bytes.to_primitive();
        stats->graph_scratch_reserved_bytes = scratch_stats.reserved_bytes.to_primitive();
        frame.timings.draw_prepare = preparation->draw_prepare;
        frame.timings.descriptor_prepare = preparation->descriptor_prepare;
    }
    frame.execution.program = Some(program.take_ready());
    self.scratch.retain_draws(rstd::move(draw_lists));
    self.frame = Some(rstd::move(candidate));
    self.recorded_stats = None();
    if (prepare_start.is_some())
        frame.timings.prepare = { 1, elapsed_nanoseconds(*prepare_start) };
    self.state = Impl::State::Prepared;
    self.glyph_preparation = None();
    self.reported = false;
    return Ok(empty {});
}

auto Renderer::submit() -> Result<Serial, Error> {
    if (impl_->is_lost())
        return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
    return impl_->observe_result(submit_impl());
}
auto Renderer::submit_impl() -> Result<Serial, Error> {
    auto &self = *impl_;
    if (self.state != Impl::State::Prepared || self.submission == ~Serial {})
        return Err(Error { Stage::State });
    auto owned = self.lock_frame();
    auto &frame = *owned;
    if (frame.uncertain_submission != VK_SUCCESS)
        return Err(Error { Stage::Submit, frame.uncertain_submission });
    const auto &d = self.device().handle().Dispatch();
    VkResult result = VK_SUCCESS;
    if (self.windowed) {
        if (!frame.output.acquired) {
            CpuSample acquire(frame.metric(&FrameTimings::acquire));
            result = d.vkAcquireNextImageKHR(*self.device().handle(), *self.device().swapchain().handle(), ~Serial {}, *frame.output.acquire_semaphore, *frame.output.acquire_fence, &frame.output.image_index);
            if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) {
                if (frame.options.timings && (result == VK_NOT_READY || result == VK_TIMEOUT))
                    ++frame.timings.acquire_unavailable;
                return Err(Error { Stage::Acquire, result });
            }
            frame.output.acquired = true;
            frame.output.suboptimal = result == VK_SUBOPTIMAL_KHR;
        }
        auto &sync = self.presents[usize(frame.output.image_index)];
        if (sync.pending && self.maintenance()) {
            CpuSample reuse(frame.metric(&FrameTimings::present_reuse));
            result = sync.fence.Wait(0);
            if (result != VK_SUCCESS)
                return Err(Error { Stage::Timeout, result });
            sync.pending = false;
        }
    }
    CpuSample record(frame.metric(&FrameTimings::record));
    if (!frame.execution.owned_submission)
        return Err(Error { Stage::State });
    auto work = frame.execution.owned_submission.take().unwrap();
    work.retain(self.frame->clone());
    auto native = vk::native_recording(work, *self.session);
    if (native.is_err())
        return Err(Error { Stage::Record, VkResult(native.unwrap_err().native) });
    auto command = native.unwrap();
    auto recorded = frame.execution.program->record(work);
    if (recorded.is_err())
        return Err(Error::graph(recorded.unwrap_err()));
    auto source = vk::native_texture(frame.gpu->targets[usize()].image);
    if (source.is_err())
        return Err(Error { Stage::Record, VkResult(source.unwrap_err().native) });
    const bool draw_presentation = bool(frame.output.presentation_pipeline);
    auto used = work.commands()->UseTexture({ frame.gpu->targets[usize()].view,
                                              draw_presentation ? tex::Access::Sampled : tex::Access::TransferSource,
                                              draw_presentation ? tex::Stages::Fragment : tex::Stages::Transfer });
    if (used.is_err())
        return Err(Error { Stage::Record, VkResult(used.unwrap_err().native) });
    auto capture_image = [&](VkImage source, VkOffset2D offset = {}) {
        VkBufferImageCopy copy {};
        copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        copy.imageOffset = { offset.x, offset.y, 0 };
        copy.imageExtent = { frame.extent.width, frame.extent.height, 1 };
        d.vkCmdCopyImageToBuffer(command, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, frame.gpu->readback.handle(), 1, &copy);
        VkBufferMemoryBarrier memory { VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER };
        memory.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        memory.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        memory.srcQueueFamilyIndex = memory.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        memory.buffer = frame.gpu->readback.handle();
        memory.size = VK_WHOLE_SIZE;
        d.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1, &memory, 0, nullptr);
    };
    if (self.readback_enabled && !self.windowed)
        capture_image(source.unwrap());
    if (self.windowed) {
        vrento::FrameSurfaceLease surface;
        surface.identity = { u64(self.session->epoch()), u32(frame.output.image_index), u64(self.submission + 1) };
        surface.reuse = { vrento::FrameSurfaceReuseKind::PresentationAcquired, u64(0) };
        surface.image = self.device().swapchain().images()[usize(frame.output.image_index)];
        surface.format = self.device().swapchain().format();
        surface.acquire = { vrento::FrameSurfaceAcquireKind::BinarySemaphore, *frame.output.acquire_semaphore };
        surface.initial_queue_family = surface.final_queue_family = self.device().graphics_queue().family_index;
        surface.final_layout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        auto destination =
            vk::native_access({ draw_presentation ? tex::Access::ColorAttachment : tex::Access::TransferDestination,
                                draw_presentation ? tex::Stages::Color : tex::Stages::Transfer });
        destination.queue_family = surface.initial_queue_family;
        auto frame_owner = rstd::sync::Arc<dyn<rstd::any::Any>>::make_in(memory_allocator(MemoryKind::RenderFrame),
                                                                         self.frame->clone());
        auto acquired = vk::recordAcquire(work, *self.session, surface, rstd::move(frame_owner), destination);
        if (acquired.is_err())
            return Err(Error { Stage::Record, VkResult(acquired.unwrap_err().native) });
        if (draw_presentation) {
            self.record_presentation(command, frame);
        } else {
            VkImageBlit blit {};
            blit.srcSubresource = blit.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
            blit.srcOffsets[1] =
                blit.dstOffsets[1] = { static_cast<int>(frame.extent.width), static_cast<int>(frame.extent.height), 1 };
            d.vkCmdBlitImage(command, source.unwrap(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, surface.image.handle, destination.layout, 1, &blit, VK_FILTER_NEAREST);
        }
        if (self.readback_enabled) {
            VkImageMemoryBarrier readback { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
            readback.srcAccessMask = destination.access;
            readback.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            readback.oldLayout = destination.layout;
            readback.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            readback.srcQueueFamilyIndex = readback.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            readback.image = surface.image.handle;
            readback.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            d.vkCmdPipelineBarrier(command, destination.stages, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &readback);
            capture_image(surface.image.handle, frame.output.content_offset);
            auto final = vk::recordSurfaceFinalState(work, *self.session, surface, { VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, self.device().graphics_queue().family_index });
            if (final.is_err())
                return Err(Error { Stage::Record, VkResult(final.unwrap_err().native) });
        }
        auto released = vk::recordRelease(work, *self.session, surface);
        if (released.is_err())
            return Err(Error { Stage::Record, VkResult(released.unwrap_err().native) });
    }
    if (frame.queries)
        self.write_timestamp(command, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, *frame.queries, 1);
    record.pause();
    auto fence =
        self.textures->AttachFence(work, { *self.device().handle(), *frame.output.fence->value, rstd::sync::Arc<dyn<rstd::any::Any>>::make_in(memory_allocator(MemoryKind::RenderFrame), frame.output.fence.clone()) });
    if (fence.is_err())
        return Err(Error { Stage::Submit, VkResult(fence.unwrap_err().native) });
    if (self.windowed) {
        auto signal = self.textures->AttachSignal(
            work,
            { *self.device().handle(), *self.presents[usize(frame.output.image_index)].semaphore, vk::NativeSemaphoreKind::Binary, 0, rstd::sync::Arc<dyn<rstd::any::Any>>::make_in(memory_allocator(MemoryKind::RenderFrame), self.frame->clone()) });
        if (signal.is_err())
            return Err(Error { Stage::Submit, VkResult(signal.unwrap_err().native) });
    }
    auto receipt = work.receipt();
    frame.recyclable = false;
    if (frame.queries)
        frame.submitted_at = Some(rstd::time::Instant::now());
    auto submitted = [&] {
        CpuSample submit(frame.metric(&FrameTimings::queue_submit));
        return self.textures->Submit(rstd::move(work));
    }();
    if (submitted.is_err()) {
        result = VkResult(submitted.unwrap_err().native);
        if (receipt.status() == tex::SubmissionStatus::Uncertain) {
            frame.uncertain_submission = result;
            self.retained_layers.clear();
        } else
            frame.recyclable = true;
        if (result == VK_ERROR_DEVICE_LOST)
            frame.fail_timestamps(result);
        return Err(Error { result == VK_ERROR_DEVICE_LOST ? Stage::Lost : Stage::Submit, result });
    }
    self.publish_layers(frame);
    for (const auto &page : frame.samples) {
        if (!page.uploads.is_empty() && is_glyph(page.kind)) {
            auto &cache = page.kind == DrawKind::ColorGlyph ? self.color_glyph_cache : self.glyph_cache;
            auto &entry = cache.pages[usize(page.cache_index)];
            entry.resident = true;
            ++cache.stats.uploads;
            cache.stats.uploaded_bytes += entry.byte_size();
        } else if (!page.uploads.is_empty() && page.kind == DrawKind::Image) {
            self.images.submitted(page.image_id, page.gpu);
        }
    }
    if (!self.windowed)
        self.accept_visible_images(frame);
    ++self.submission;
    frame.timings.submission = self.submission;
    if (frame.queries)
        frame.timings.gpu_status = GpuTimingStatus::Pending;
    self.state = Impl::State::Submitted;
    return Ok(self.submission);
}
auto Renderer::poll() -> Result<Option<Completion>, Error> {
    if (impl_->is_lost())
        return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
    return impl_->observe_result(poll_impl());
}
auto Renderer::poll_impl() -> Result<Option<Completion>, Error> {
    auto &self = *impl_;
    if (self.state == Impl::State::Submitted) {
        const auto &device = self.device().handle();
        auto owned = self.lock_frame();
        auto &frame = *owned;
        VkResult result;
        {
            CpuSample poll(frame.metric(&FrameTimings::poll));
            result = device.Dispatch().vkGetFenceStatus(*device, *frame.output.fence->value);
        }
        if (result == VK_NOT_READY) {
            if (frame.options.timings)
                ++frame.timings.poll_pending;
            return Ok(None<Completion>());
        }
        if (result != VK_SUCCESS) {
            if (result == VK_ERROR_DEVICE_LOST)
                self.state = Impl::State::Lost;
            frame.fail_timestamps(result);
            return Err(Error { Stage::Lost, result });
        }
        auto retired = self.textures->Poll();
        if (retired.is_err())
            return Err(Error { Stage::Submit, VkResult(retired.unwrap_err().native) });
        frame.collect_timestamps();
        if (self.session->observe_result(frame.timings.query_result) == VK_ERROR_DEVICE_LOST)
            return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
        frame.release_uploads();
        frame.recyclable = true;
        self.state = Impl::State::Complete;
        self.trim_retained_images();
    }
    if (self.state == Impl::State::Lost)
        return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
    if (self.state != Impl::State::Complete || self.reported)
        return Ok(None<Completion>());
    self.reported = true;
    return Ok(Some(Completion { self.submission, self.lock_frame()->plan.identity() }));
}
auto Renderer::wait(Serial timeout_nanoseconds) -> Result<Completion, Error> {
    if (impl_->is_lost())
        return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
    return impl_->observe_result(wait_impl(timeout_nanoseconds));
}
auto Renderer::wait_impl(Serial timeout_nanoseconds) -> Result<Completion, Error> {
    auto &self = *impl_;
    if (self.state != Impl::State::Submitted && self.state != Impl::State::Complete)
        return Err(Error { Stage::State });
    if (self.state == Impl::State::Submitted) {
        auto owned = self.lock_frame();
        auto &frame = *owned;
        VkResult result;
        {
            CpuSample wait(frame.metric(&FrameTimings::wait));
            result = frame.output.fence->value.Wait(timeout_nanoseconds);
        }
        if (result == VK_TIMEOUT) {
            if (frame.options.timings)
                ++frame.timings.wait_timeouts;
            return Err(Error { Stage::Timeout, result });
        }
        if (result != VK_SUCCESS) {
            if (result == VK_ERROR_DEVICE_LOST)
                self.state = Impl::State::Lost;
            frame.fail_timestamps(result);
            return Err(Error { Stage::Lost, result });
        }
        auto retired = self.textures->Poll();
        if (retired.is_err())
            return Err(Error { Stage::Submit, VkResult(retired.unwrap_err().native) });
        frame.collect_timestamps();
        if (self.session->observe_result(frame.timings.query_result) == VK_ERROR_DEVICE_LOST)
            return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
        frame.release_uploads();
        frame.recyclable = true;
        self.state = Impl::State::Complete;
        self.trim_retained_images();
    }
    self.reported = true;
    return Ok(Completion { self.submission, self.lock_frame()->plan.identity() });
}
auto Renderer::take_resident_image_results() -> MemoryVector<ImageResidentResult> {
    auto &self = *impl_;
    if (self.is_lost() || self.state != Impl::State::Complete || !self.frame)
        return {};
    auto frame = self.lock_frame();
    if (self.windowed && !frame->output.presentation_accepted)
        return {};
    if (frame->resident_results.is_empty())
        return {};
    return rstd::exchange(frame->resident_results,
                          ImageVector<ImageResidentResult> { image_allocator(ImageMemoryKind::Control) });
}
auto Renderer::readback() -> Result<Pixels, Error> {
    if (impl_->is_lost())
        return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
    return impl_->observe_result(readback_impl());
}
auto Renderer::readback_impl() -> Result<Pixels, Error> {
    auto &self = *impl_;
    if (!self.readback_enabled)
        return Err(Error { Stage::Unsupported });
    if (self.state != Impl::State::Complete)
        return Err(Error { Stage::State });
    auto owned = self.lock_frame();
    auto &frame = *owned;
    auto memory = frame.gpu->readback.allocation();
    auto mapped = memory.map();
    if (mapped.is_err())
        return Err(Error { Stage::Readback, mapped.unwrap_err().api_result });
    auto mapping = mapped.unwrap();
    auto invalidated = memory.invalidate();
    if (invalidated.is_err())
        return Err(Error { Stage::Readback, invalidated.unwrap_err().api_result });
    Pixels pixels { frame.extent.width, frame.extent.height };
    auto count = usize(frame.extent.width) * usize(frame.extent.height) * usize(4);
    pixels.rgba.reserve(count);
    const auto *bytes = static_cast<const unsigned char *>(mapping.data());
    for (usize i {}; i < count; ++i)
        pixels.rgba.push(static_cast<unsigned char>(bytes[i.to_primitive()]));
    if (self.windowed && self.device().swapchain().format() == VK_FORMAT_B8G8R8A8_SRGB)
        for (usize i {}; i < count; i += usize(4))
            rstd::swap(pixels.rgba[i], pixels.rgba[i + usize(2)]);
    return Ok(rstd::move(pixels));
}
auto Renderer::present(Option<Serial> target_present_ns) -> Result<PresentResult, Error> {
    if (impl_->is_lost())
        return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
    return impl_->observe_result(present_impl(target_present_ns));
}
auto Renderer::present_impl(Option<Serial> target_present_ns) -> Result<PresentResult, Error> {
    auto &self = *impl_;
    if (!self.windowed || (self.state != Impl::State::Submitted && self.state != Impl::State::Complete))
        return Err(Error { Stage::State });
    auto owned = self.lock_frame();
    auto &frame = *owned;
    if (!frame.output.acquired || frame.output.presented)
        return Err(Error { Stage::State });
    auto &sync = self.presents[usize(frame.output.image_index)];
    const auto &device = self.device().handle();
    VkFence fence = self.maintenance() ? *sync.fence : VK_NULL_HANDLE;
    VkResult result = VK_SUCCESS;
    if (self.maintenance()) {
        result = device.Dispatch().vkResetFences(*device, 1, &fence);
        if (result != VK_SUCCESS)
            return Err(Error { Stage::Present, result });
    }
    VkSwapchainPresentFenceInfoEXT finish { VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_EXT };
    finish.swapchainCount = 1;
    finish.pFences = &fence;
    VkSemaphore semaphore = *sync.semaphore;
    VkSwapchainKHR swapchain = *self.device().swapchain().handle();
    VkPresentInfoKHR info { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
    info.pNext = self.maintenance() ? &finish : nullptr;
    info.waitSemaphoreCount = 1;
    info.pWaitSemaphores = &semaphore;
    info.swapchainCount = 1;
    info.pSwapchains = &swapchain;
    info.pImageIndices = &frame.output.image_index;
    if (target_present_ns && self.presentation_timing.available()) {
        const auto now = rstd::time::Instant::now().duration_since_epoch().as_nanos().to_primitive();
        if (*target_present_ns <= now)
            target_present_ns = None();
    }
    PresentationRequest request;
    self.presentation_timing.prepare(info, request, target_present_ns);
    const bool measure_damage = frame.options.measure_damage || frame.options.present_damage_hint;
    Option<PresentDamage> damage;
    bool measure_matches_extent = false;
    const auto &chain = self.device().swapchain();
    if (measure_damage) {
        FrameDamage change { FrameDamageKind::Full, FrameDamageReason::NoBaseline, {} };
        const auto [width, height] = frame.plan.surface().raster_size();
        measure_matches_extent = width == frame.extent.width && height == frame.extent.height &&
                                 same_rect({ frame.output.content_offset, frame.extent }, { {}, chain.extent() });
        if (!measure_matches_extent || frame.output.suboptimal) {
            change.reason = FrameDamageReason::SurfaceChanged;
        } else if (self.last_presented_damage) {
            const auto &last = *self.last_presented_damage;
            if (last.extent.width != frame.extent.width || last.extent.height != frame.extent.height ||
                last.options != frame.options)
                change.reason = FrameDamageReason::SurfaceChanged;
            else if (!last.plan)
                change.reason = FrameDamageReason::External;
            else
                change = frame.plan.damage_from(*last.plan);
        }
        damage = Some(present_damage(change, frame.plan.surface().logical_size, chain.extent()));
    }
    VkRectLayerKHR rect {};
    VkPresentRegionKHR region { 1, &rect };
    VkPresentRegionsKHR regions { VK_STRUCTURE_TYPE_PRESENT_REGIONS_KHR };
    if (frame.options.present_damage_hint && damage && damage->kind == FrameDamageKind::Partial &&
        chain.presentMode() == VK_PRESENT_MODE_FIFO_KHR && chain.supports_incremental_present()) {
        rect = { damage->pixels.offset, damage->pixels.extent, 0 };
        regions.pNext = info.pNext;
        regions.swapchainCount = 1;
        regions.pRegions = &region;
        info.pNext = &regions;
        damage->hinted = true;
    }
    {
        CpuSample present(frame.metric(&FrameTimings::present));
        auto access = self.session->queue_access();
        if (self.surface_preparation.before_present)
            (**self.surface_preparation.before_present)(frame.plan.surface());
        result = device.Dispatch().vkQueuePresentKHR(*self.device().present_queue().handle, &info);
    }
    if ((result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) && self.surface_preparation.present_accepted)
        (**self.surface_preparation.present_accepted)(frame.plan.surface());
    if (measure_matches_extent && result == VK_SUCCESS && !frame.output.suboptimal) {
        bool has_lease = false;
        for (const auto &source : frame.plan.sources())
            has_lease |= source.frame.is_some();
        // An external frame is not proof of unchanged pixels, and must not keep a producer lease alive for damage.
        self.last_presented_damage = Some(Impl::DamageBaseline {
            has_lease ? None<FramePlan>() : Some(FramePlan(frame.plan)),
            frame.extent,
            frame.options });
    } else {
        self.last_presented_damage = None();
    }
    const bool timing_queue_full = result == VK_ERROR_PRESENT_TIMING_QUEUE_FULL_EXT;
    const bool rejected = result == VK_ERROR_OUT_OF_DATE_KHR || timing_queue_full;
    if (timing_queue_full)
        self.presentation_timing.stop_requests();
    if (rejected && self.surface_preparation.present_rejected)
        (**self.surface_preparation.present_rejected)(frame.plan.surface());
    if (result == VK_ERROR_OUT_OF_HOST_MEMORY || result == VK_ERROR_OUT_OF_DEVICE_MEMORY)
        return Err(Error { Stage::Present, result });
    frame.output.presented = true;
    sync.pending = true;
    if (result == VK_ERROR_DEVICE_LOST) {
        self.state = Impl::State::Lost;
        frame.fail_timestamps(result);
    }
    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR && !rejected)
        return Err(Error { Stage::Present, result });
    auto status =
        frame.output.suboptimal || result == VK_SUBOPTIMAL_KHR ? PresentStatus::Suboptimal : PresentStatus::Queued;
    if (rejected)
        status = timing_queue_full ? PresentStatus::Rejected : PresentStatus::OutOfDate;
    else {
        frame.output.presentation_accepted = true;
        self.accept_visible_images(frame);
    }
    self.trim_retained_images();
    const auto identity = frame.plan.identity();
    const bool timing_pending = request.id && !rejected;
    if (timing_pending)
        self.presentation_timing.queued(request.id, identity);
    if (status != PresentStatus::Queued)
        damage = None();
    return Ok(PresentResult { identity, status, timing_pending, rstd::move(damage) });
}
auto Renderer::presentation_timing_available() const -> bool {
    return impl_->windowed && impl_->session && impl_->state != Impl::State::Unavailable &&
           impl_->state != Impl::State::Closed && !device_lost() && impl_->presentation_timing.available();
}
auto Renderer::poll_presentations() -> Vec<PresentationSample> {
    if (!impl_->windowed || !impl_->session || impl_->state == Impl::State::Unavailable ||
        impl_->state == Impl::State::Closed || impl_->is_lost())
        return {};
    return impl_->presentation_timing.poll(impl_->device());
}
auto Renderer::discard_prepared(Serial timeout_nanoseconds) -> Result<empty, Error> {
    if (impl_->is_lost())
        return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
    return impl_->observe_result(discard_prepared_impl(timeout_nanoseconds));
}
auto Renderer::discard_prepared_impl(Serial timeout_nanoseconds) -> Result<empty, Error> {
    auto &self = *impl_;
    if (self.state != Impl::State::Prepared || !self.lock_frame()->recyclable)
        return Err(Error { Stage::State });
    if (self.windowed && !self.maintenance() && self.lock_frame()->output.acquired)
        return resize_impl(self.device().swapchain().extent(), timeout_nanoseconds);
    auto released = self.release_acquired(timeout_nanoseconds);
    if (released.is_err())
        return released;
    self.frame = None();
    self.state = Impl::State::Ready;
    self.trim_retained_images();
    return Ok(empty {});
}
auto Renderer::resize(VkExtent2D extent, Serial timeout_nanoseconds) -> Result<empty, Error> {
    if (impl_->is_lost())
        return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
    return impl_->observe_result(resize_impl(extent, timeout_nanoseconds));
}
auto Renderer::resize(VkExtent2D extent, PresentMode mode, Serial timeout_nanoseconds) -> Result<empty, Error> {
    if (impl_->is_lost())
        return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
    if (unsigned(mode) > unsigned(PresentMode::FifoRelaxed))
        return Err(Error { Stage::State });
    return impl_->observe_result(resize_impl(extent, timeout_nanoseconds, Some(mode)));
}
auto Renderer::configure_surface(VkExtent2D extent, PresentMode mode, Serial timeout_nanoseconds)
    -> Result<empty, Error> {
    if (impl_->is_lost())
        return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
    if (unsigned(mode) > unsigned(PresentMode::FifoRelaxed))
        return Err(Error { Stage::State });
    return impl_->observe_result(resize_impl(extent, timeout_nanoseconds, Some(mode), true));
}
auto Renderer::resize_impl(VkExtent2D extent, Serial timeout_nanoseconds, Option<PresentMode> mode, bool reuse_existing)
    -> Result<empty, Error> {
    auto &self = *impl_;
    if (!self.windowed || !self.initialized || self.state == Impl::State::Lost || self.state == Impl::State::Closed)
        return Err(Error { Stage::State });
    VkExtent2D effective {};
    if (extent.width && extent.height) {
        auto resolved = self.session->surface_extent(extent);
        if (resolved.is_err())
            return Err(Error::session(resolved.unwrap_err()));
        effective = resolved.unwrap();
        if (!effective.width || !effective.height)
            return Err(Error { Stage::Pending, VK_NOT_READY });
        const auto &chain = self.device().swapchain();
        if (reuse_existing && self.state != Impl::State::Unavailable && chain.extent().width == effective.width &&
            chain.extent().height == effective.height && mode.unwrap_or(self.presentation) == self.presentation)
            return Ok(empty {});
    }
    const auto wait_start = rstd::time::Instant::now();
    auto retired = self.retire(timeout_nanoseconds);
    if (retired.is_err())
        return retired;
    self.last_presented_damage = None();
    self.path_cache.clear();
    if (mode.is_some())
        self.presentation = *mode;
    if (!extent.width || !extent.height) {
        self.frame = None();
        self.presented_images.clear();
        self.frame_resources->lock().unwrap()->set_window_extent({});
        self.presentation_timing.reset();
        self.state = Impl::State::Unavailable;
        self.trim_retained_images();
        return Ok(empty {});
    }
    auto idle = self.session->wait_idle();
    if (idle != VK_SUCCESS)
        return Err(Error { idle == VK_ERROR_DEVICE_LOST ? Stage::Lost : Stage::Device, idle });
    self.surface_resize.last_wait_nanoseconds = elapsed_nanoseconds(wait_start);
    self.frame = None();
    self.presented_images.clear();
    self.frame_resources->lock().unwrap()->set_window_extent(effective);
    self.presents.clear();
    self.presentation_timing.reset();
    self.state = Impl::State::Unavailable;
    self.trim_retained_images();
    const auto previous_alpha = self.device().swapchain().composite_alpha();
    const auto create_start = rstd::time::Instant::now();
    auto resized = self.session->resize_surface(extent, self.swapchain_options());
    self.surface_resize.last_create_nanoseconds = elapsed_nanoseconds(create_start);
    if (resized.is_err())
        return Err(Error::session(resized.unwrap_err()));
    auto features = self.device().gpu().GetFormatProperties(self.device().swapchain().format()).optimalTilingFeatures;
    if (!(features & VK_FORMAT_FEATURE_BLIT_DST_BIT))
        return Err(Error { Stage::Unsupported });
    auto sync = self.presentation_sync();
    if (sync.is_err())
        return sync;
    const auto alpha = self.device().swapchain().composite_alpha();
    if (alpha != previous_alpha && self.surface_preparation.alpha_changed)
        (**self.surface_preparation.alpha_changed)(alpha);
    self.frame_resources->lock().unwrap()->set_window_extent(self.device().swapchain().extent());
    ++self.surface_resize.recreations;
    self.state = Impl::State::Ready;
    return Ok(empty {});
}
auto Renderer::detach_surface(Serial timeout_nanoseconds) -> Result<empty, Error> {
    return impl_->observe_result(detach_surface_impl(timeout_nanoseconds));
}
auto Renderer::detach_surface_impl(Serial timeout_nanoseconds) -> Result<empty, Error> {
    auto &self = *impl_;
    if (!self.windowed || !self.initialized || self.state == Impl::State::Closed)
        return Err(Error { Stage::State });
    auto retired = self.retire(timeout_nanoseconds);
    if (retired.is_err())
        return retired;
    self.last_presented_damage = None();
    self.path_cache.clear();
    auto idle = self.session->wait_idle();
    if (idle != VK_SUCCESS && idle != VK_ERROR_DEVICE_LOST)
        return Err(Error { Stage::Device, idle });
    self.frame = None();
    self.presented_images.clear();
    self.frame_resources->lock().unwrap()->set_window_extent({});
    self.presents.clear();
    self.presentation_timing.reset();
    self.scopes = vk::GraphicsScopeCache {};
    self.graph_shape = None();
    self.pending_sampled.clear();
    self.sampled_layout = None();
    self.session->detach_surface();
    self.surface_preparation = {};
    self.state = self.is_lost() ? Impl::State::Lost : Impl::State::Unavailable;
    self.trim_retained_images();
    return Ok(empty {});
}
auto Renderer::attach_surface(SurfaceHost &host, Serial timeout_nanoseconds) -> Result<empty, Error> {
    if (impl_->is_lost())
        return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
    return impl_->observe_result(attach_surface_impl(host, timeout_nanoseconds));
}
auto Renderer::attach_surface_impl(SurfaceHost &host, Serial timeout_nanoseconds) -> Result<empty, Error> {
    auto &self = *impl_;
    if (!self.windowed || !self.initialized || self.state == Impl::State::Closed)
        return Err(Error { Stage::State });
    auto extent = host.pixel_extent();
    if (!extent.width || !extent.height)
        return Err(Error { Stage::State });
    auto extensions = host.instance_extensions();
    if (extensions.is_err())
        return Err(extensions.unwrap_err());
    for (const auto &extension : extensions.unwrap()) {
        if (!extension.required)
            continue;
        bool enabled {};
        for (const auto &name : self.session->instance_owner().enabled_extensions())
            enabled |= name.as_ref().to_bytes() == extension.name->as_bytes();
        if (!enabled)
            return Err(Error { Stage::Unsupported });
    }
    auto detached = detach_surface_impl(timeout_nanoseconds);
    if (detached.is_err())
        return detached;
    SurfaceAdapter adapter(host);
    self.preferred_composite_alpha = host.preferred_composite_alpha();
    self.presentation_timing_enabled = host.presentation_timing_enabled();
    auto attached = self.session->attach_surface(dyn<vk::SessionSurfaceFactory>::from_ref(adapter).as_mut_ref(), extent, self.swapchain_options());
    if (attached.is_err()) {
        if (adapter.error.is_some())
            return Err(adapter.error.unwrap());
        return Err(Error::session(attached.unwrap_err()));
    }
    auto features = self.device().gpu().GetFormatProperties(self.device().swapchain().format()).optimalTilingFeatures;
    if (!(features & VK_FORMAT_FEATURE_BLIT_DST_BIT)) {
        self.session->detach_surface();
        return Err(Error { Stage::Unsupported });
    }
    auto sync = self.presentation_sync();
    if (sync.is_err()) {
        self.session->detach_surface();
        return sync;
    }
    self.frame_resources->lock().unwrap()->set_window_extent(self.device().swapchain().extent());
    self.state = Impl::State::Ready;
    auto prepared = prepare_surface_presentation(host, extent, timeout_nanoseconds);
    if (prepared.is_err())
        (void)detach_surface_impl(timeout_nanoseconds);
    return prepared;
}
auto Renderer::shutdown(Serial timeout_nanoseconds) -> Result<empty, Error> {
    return impl_->observe_result(shutdown_impl(timeout_nanoseconds));
}
auto Renderer::shutdown_impl(Serial timeout_nanoseconds) -> Result<empty, Error> {
    auto &self = *impl_;
    if (self.state == Impl::State::Closed)
        return Ok(empty {});
    auto retired = self.retire(timeout_nanoseconds);
    if (retired.is_err())
        return retired;
    if (self.windowed && self.session.is_some()) {
        auto result = self.session->wait_idle();
        if (result != VK_SUCCESS && result != VK_ERROR_DEVICE_LOST)
            return Err(Error { Stage::Device, result });
    }
    self.clear_resources();
    self.last_presented_damage = None();
    self.surface_preparation = {};
    if (self.windowed && self.session.is_some())
        self.session->release_surface();
    self.state = Impl::State::Closed;
    return Ok(empty {});
}
auto Renderer::pixel_extent() const -> VkExtent2D {
    return impl_->windowed && impl_->state != Impl::State::Unavailable && impl_->state != Impl::State::Closed
               ? impl_->device().swapchain().extent()
               : VkExtent2D {};
}
auto Renderer::present_mode() const -> Option<PresentMode> {
    if (!impl_->windowed || !impl_->initialized || impl_->state == Impl::State::Unavailable ||
        impl_->state == Impl::State::Closed || device_lost())
        return None();
    switch (impl_->device().swapchain().presentMode()) {
    case VK_PRESENT_MODE_FIFO_KHR:
        return Some(PresentMode::Fifo);
    case VK_PRESENT_MODE_IMMEDIATE_KHR:
        return Some(PresentMode::Immediate);
    case VK_PRESENT_MODE_MAILBOX_KHR:
        return Some(PresentMode::Mailbox);
    case VK_PRESENT_MODE_FIFO_RELAXED_KHR:
        return Some(PresentMode::FifoRelaxed);
    default:
        return None();
    }
}
auto Renderer::presentation_capabilities() const -> Option<PresentationCapabilities> {
    if (!impl_->windowed || !impl_->initialized)
        return None();
    const bool maintenance = impl_->device().capabilities().swapchain_maintenance1;
    return Some(PresentationCapabilities { maintenance ? PresentationPath::Maintenance : PresentationPath::Basic,
                                           maintenance ? PresentationRetirement::PresentFence
                                                       : PresentationRetirement::CompatibilityIdle });
}
auto Renderer::frame_resource_stats() const -> FrameResourceStats { return impl_->frame_resources->lock().unwrap()->stats; }
auto Renderer::surface_resize_stats() const -> SurfaceResizeStats {
    auto stats = impl_->surface_resize;
    if (const auto extent = pixel_extent(); extent.width && extent.height)
        stats.image_count = Index(impl_->device().swapchain().images().len().to_primitive());
    return stats;
}
auto Renderer::clear_frame_resource_cache() -> Result<empty, Error> {
    if (impl_->is_lost())
        return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
    return impl_->observe_result(clear_frame_resource_cache_impl());
}
auto Renderer::clear_frame_resource_cache_impl() -> Result<empty, Error> {
    auto &self = *impl_;
    if (self.state != Impl::State::Ready && self.state != Impl::State::Complete)
        return Err(Error { Stage::State });
    self.frame_resources->lock().unwrap()->clear();
    self.retained_layers.clear();
    self.scratch = {};
    vk::clear_transient_descriptors(*self.session);
    return Ok(empty {});
}
auto Renderer::set_frame_resource_limits(FrameResourceLimits limits) -> Result<empty, Error> {
    if (impl_->is_lost())
        return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
    return impl_->observe_result(set_frame_resource_limits_impl(limits));
}
auto Renderer::set_frame_resource_limits_impl(FrameResourceLimits limits) -> Result<empty, Error> {
    auto &self = *impl_;
    if (self.state != Impl::State::Ready && self.state != Impl::State::Complete)
        return Err(Error { Stage::State });
    if (!limits.max_target_bytes || !limits.max_buffer_bytes)
        return Err(Error { Stage::Unsupported });
    {
        auto pool = self.frame_resources->lock().unwrap();
        if (auto current = pool->stats.target_bytes - pool->stats.cached_target_bytes; current > limits.max_target_bytes)
            return Err(pool->budget_failure("frame_target_bytes"_str, current, limits.max_target_bytes));
        if (auto current = pool->stats.buffer_bytes - pool->stats.cached_buffer_bytes; current > limits.max_buffer_bytes)
            return Err(pool->budget_failure("frame_buffer_bytes"_str, current, limits.max_buffer_bytes));
        pool->clear();
        pool->limits = limits;
    }
    self.retained_layers.clear();
    return Ok(empty {});
}
auto Renderer::release_completed_frame() -> Result<empty, Error> {
    if (impl_->is_lost())
        return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
    return impl_->observe_result(release_completed_frame_impl());
}
auto Renderer::release_completed_frame_impl() -> Result<empty, Error> {
    auto &self = *impl_;
    if (self.state != Impl::State::Ready && self.state != Impl::State::Complete)
        return Err(Error { Stage::State });
    if (self.frame.is_some()) {
        auto active = self.lock_frame();
        if (active->output.acquired) {
            if (!active->output.presented)
                return Err(Error { Stage::State });
            auto result = active->output.acquire_fence.Wait(0);
            if (result != VK_SUCCESS)
                return Err(Error { Stage::Timeout, result });
        }
    }
    self.frame = None();
    self.state = Impl::State::Ready;
    self.trim_retained_images();
    return Ok(empty {});
}
auto Renderer::frame_timings() const -> Option<FrameTimings> {
    if (impl_->frame.is_none())
        return None();
    auto active = impl_->lock_frame();
    return active->options.timings ? Some(FrameTimings(active->timings)) : None();
}
auto Renderer::renderer_statistics() const -> vk::RendererStatistics {
    return impl_->compiler ? impl_->compiler->statistics() : vk::RendererStatistics {};
}
auto Renderer::draw_stats() const -> Option<DrawStats> {
    if (impl_->frame.is_none())
        return impl_->recorded_stats;
    return Some(impl_->lock_frame()->statistics());
}
auto Renderer::image_cache_stats() const -> ImageCacheStats {
    impl_->trim_retained_images();
    auto stats = impl_->images.diagnostics();
    impl_->image_retention.diagnose(stats);
    if (impl_->frame.is_some()) {
        auto active = impl_->lock_frame();
        for (const auto &binding : active->samples) {
            if (binding.kind != DrawKind::Image)
                continue;
            if (!binding.uploads.is_empty())
                stats.staging_bytes += binding.gpu->bytes;
        }
    }
    return stats;
}
auto Renderer::clear_image_cache() -> Result<empty, Error> {
    if (impl_->is_lost())
        return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
    return impl_->observe_result(clear_image_cache_impl());
}
auto Renderer::clear_image_cache_impl() -> Result<empty, Error> {
    auto &self = *impl_;
    if (self.state != Impl::State::Ready && self.state != Impl::State::Complete)
        return Err(Error { Stage::State });
    self.acknowledge_recorded_images();
    for (auto &recorded : self.recorded_image_frames)
        for (auto &sample : recorded.samples) {
            sample.candidate = None();
            sample.retain = false;
        }
    self.image_retention.clear();
    self.images.prune();
    ++self.images.stats.clears;
    return Ok(empty {});
}
auto Renderer::set_image_retention_bytes(Serial bytes) -> Result<empty, Error> {
    auto &self = *impl_;
    if (self.is_lost())
        return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
    if (!self.initialized || self.state == Impl::State::Closed)
        return Err(Error { Stage::State });
    self.image_retention.set_limit(bytes);
    for (auto &recorded : self.recorded_image_frames)
        for (auto &sample : recorded.samples)
            if (sample.candidate && !self.image_retention.eligible((*sample.candidate)->bytes))
                sample.candidate = None();
    self.trim_retained_images();
    return Ok(empty {});
}
auto Renderer::text_cache_stats() const -> TextCacheStats {
    impl_->acknowledge_uploads();
    auto stats = impl_->glyph_cache.stats;
    const auto &color = impl_->color_glyph_cache.stats;
    stats.hits += color.hits;
    stats.misses += color.misses;
    stats.rasterizations += color.rasterizations;
    stats.evictions += color.evictions;
    stats.evicted_pages += color.evicted_pages;
    stats.uploaded_bytes += color.uploaded_bytes;
    stats.uploads += color.uploads;
    stats.pages += color.pages;
    stats.entries += color.entries;
    stats.cpu_bytes += color.cpu_bytes;
    stats.gpu_bytes += color.gpu_bytes;
    stats.color_pages = color.pages;
    if (impl_->frame.is_some()) {
        auto active = impl_->lock_frame();
        for (const auto &binding : active->samples) {
            if (!is_glyph(binding.kind))
                continue;
            auto bytes = binding.gpu->bytes;
            if (!binding.uploads.is_empty())
                stats.staging_bytes += bytes;
            bool cached {};
            const auto &cache = binding.kind == DrawKind::ColorGlyph ? impl_->color_glyph_cache : impl_->glyph_cache;
            for (const auto &page : cache.pages)
                if (page.gpu.is_some() && rstd::sync::Arc<SampledImage>::ptr_eq(*page.gpu, binding.gpu))
                    cached = true;
            if (!cached)
                stats.retained_gpu_bytes += bytes;
        }
    }
    return stats;
}
auto Renderer::clear_text_cache() -> Result<empty, Error> {
    if (impl_->is_lost())
        return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
    return impl_->observe_result(clear_text_cache_impl());
}
auto Renderer::clear_text_cache_impl() -> Result<empty, Error> {
    auto &self = *impl_;
    if (self.state != Impl::State::Ready && self.state != Impl::State::Complete)
        return Err(Error { Stage::State });
    self.glyph_cache.clear();
    self.color_glyph_cache.clear();
    self.glyph_preparation = None();
    return Ok(empty {});
}
auto Renderer::set_text_cache_limits(TextCacheLimits limits) -> Result<empty, Error> {
    if (impl_->is_lost())
        return Err(Error { Stage::Lost, VK_ERROR_DEVICE_LOST });
    return impl_->observe_result(set_text_cache_limits_impl(limits));
}
auto Renderer::set_text_cache_limits_impl(TextCacheLimits limits) -> Result<empty, Error> {
    if (limits.page_extent < 4 || !limits.max_pages || !limits.max_entries || !limits.max_bytes)
        return Err(Error { Stage::Unsupported });
    auto cleared = clear_text_cache();
    if (cleared.is_err())
        return cleared;
    impl_->glyph_cache.limits = limits;
    impl_->color_glyph_cache.limits = limits;
    return Ok(empty {});
}
auto Renderer::validation_errors() const -> unsigned {
    return impl_->session.is_some() ? impl_->session->validation_errors() : 0;
}
} // namespace vui::gpu
