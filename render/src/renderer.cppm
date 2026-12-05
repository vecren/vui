export module vui.render:renderer;
import vui;
import vrento;
import :content;
import rstd;
using namespace rstd::prelude;

export namespace vui::gpu {
enum class Stage {
    State,
    Instance,
    Device,
    Allocation,
    Shader,
    Pipeline,
    Graph,
    Record,
    Submit,
    Timeout,
    Lost,
    Readback,
    Unsupported,
    Surface,
    Acquire,
    Present,
    TextRaster,
    TextCacheLimit,
    DrawLimit,
    ImageCacheLimit,
    ExternalContent,
    FrameResourceLimit,
    Pending
};
struct Error {
    Stage stage;
    VkResult result { VK_SUCCESS };
    Option<TextError> text {};
    Option<vrento::texture::ErrorSnapshot> content {};
    Option<vrento::vulkan::GraphExecutionErrorSnapshot> graph_error {};
    Option<vrento::ErrorDiagnostic> backend;
    Option<String> draw_limit;
    Option<String> limit_name;
    Option<String> resource_limit;
    Error(Stage value, VkResult native = VK_SUCCESS, Option<TextError> text_error = {},
          Option<vrento::texture::ErrorSnapshot> texture_error = {})
        : stage(value), result(native), text(rstd::move(text_error)), content(rstd::move(texture_error)) {}
    Error(const Error &other)
        : stage(other.stage), result(other.result), text(other.text.clone()), content(other.content.clone()),
          graph_error(other.graph_error.clone()), backend(other.backend.clone()), draw_limit(other.draw_limit.clone()),
          limit_name(other.limit_name.clone()), resource_limit(other.resource_limit.clone()) {}
    Error(Error &&) = default;
    auto operator=(Error &&) -> Error & = default;
    auto operator=(const Error &other) -> Error & {
        if (this != &other)
            *this = Error(other);
        return *this;
    }
    static auto session(vrento::vulkan::DeviceSessionError cause) -> Error;
    static auto graph(vrento::vulkan::GraphExecutionError cause) -> Error;
    static auto graph(vrento::fg::Error cause) -> Error;
    static auto resource(Stage stage, vrento::resource::ResourceError cause) -> Error;
    auto is_frame_limit() const -> bool {
        return result == VK_SUCCESS && (stage == Stage::DrawLimit || stage == Stage::TextCacheLimit ||
                                        stage == Stage::ImageCacheLimit || stage == Stage::FrameResourceLimit);
    }
    auto limit_message() const -> Option<ref<str>> {
        if (draw_limit)
            return Some(draw_limit->as_str());
        if (resource_limit)
            return Some(resource_limit->as_str());
        return None();
    }
    static auto limit_exceeded(Stage stage, ref<str> limit, auto actual, auto maximum) -> Error {
        Error error { stage };
        error.limit_name = Some(String::make(limit));
        if (stage == Stage::DrawLimit)
            error.draw_limit = Some(rstd::format("draw_limit={} actual={} max={}", limit, actual, maximum));
        else
            error.resource_limit = Some(rstd::format("limit={} actual={} max={}", limit, actual, maximum));
        return error;
    }
    static auto limit_exceeded(ref<str> limit, auto actual, auto maximum) -> Error {
        return limit_exceeded(Stage::DrawLimit, limit, actual, maximum);
    }
    static auto texture(Stage stage, vrento::texture::Error cause) -> Error {
        return { stage, VkResult(cause.native), {}, Some(vrento::texture::ErrorSnapshot::capture(cause)) };
    }
};
struct Completion {
    Serial submission;
    FrameIdentity frame;
};
struct Pixels {
    Index width {}, height {};
    Vec<unsigned char> rgba;
};
using SurfaceLifetime = vrento::vulkan::SurfaceLifetime;
using NativeSurface = vrento::vulkan::SessionSurface;
struct SurfacePreparation {
    Option<Box<dyn<rstd::FnMut<void(SurfaceInfo)>>>> before_present;
    Option<Box<dyn<rstd::FnMut<void(VkCompositeAlphaFlagBitsKHR)>>>> alpha_changed;
    Option<Box<dyn<rstd::FnMut<void(SurfaceInfo)>>>> present_rejected;
};
class SurfaceHost {
  public:
    virtual ~SurfaceHost() = default;
    virtual auto instance_extensions() -> Result<Vec<vrento::vulkan::Extension>, Error> = 0;
    virtual auto create_surface(const vvk::Instance &) -> Result<NativeSurface, Error> = 0;
    virtual auto pixel_extent() const -> VkExtent2D = 0;
    virtual auto preferred_composite_alpha() const -> VkCompositeAlphaFlagBitsKHR {
        return VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    }
    virtual auto presentation_timing_enabled() const -> bool { return false; }
    virtual auto prepare_presentation(VkCompositeAlphaFlagBitsKHR) -> SurfacePreparation { return {}; }
};
enum class PresentStatus { Queued,
                           Suboptimal,
                           OutOfDate,
                           Rejected };
enum class PresentationPath { Maintenance,
                              Basic };
enum class PresentationRetirement { PresentFence,
                                    CompatibilityIdle };
struct PresentationCapabilities {
    PresentationPath path;
    PresentationRetirement retirement;
};
using PresentMode = vrento::vulkan::PresentationMode;
struct PresentDamage {
    FrameDamageKind kind;
    FrameDamageReason reason;
    VkRect2D pixels {};
    VkExtent2D extent {};
    bool hinted {};
};
struct PresentResult {
    FrameIdentity frame;
    PresentStatus status {};
    bool timing_pending {};
    Option<PresentDamage> damage;
};
struct PresentationSample {
    FrameIdentity frame;
    bool presented {};
    // Set only when the presentation timestamp shares the platform monotonic clock.
    Option<Serial> presented_ns;
};
struct TextCacheLimits {
    Index page_extent { 1024 }, max_pages { 16 }, max_entries { 65536 };
    Serial max_bytes { 64 * 1024 * 1024 };
};
struct TextCacheStats {
    Serial hits {}, misses {}, rasterizations {}, uploaded_bytes {}, uploads {}, clears {};
    Index pages {}, entries {};
    Serial cpu_bytes {}, gpu_bytes {}, retained_gpu_bytes {}, staging_bytes {};
};
struct ImageCacheLimits {
    Index max_entries { 1024 };
    Serial max_bytes { 64 * bytes_per(ByteUnit::MiB) };
    bool evict_unused {};
};
inline constexpr Serial max_retained_image_cache_bytes = 256 * bytes_per(ByteUnit::MiB);
struct ImageCacheStats {
    Serial hits {}, misses {}, uploads {}, uploaded_bytes {}, clears {};
    Index entries {};
    // Decoded backing owned by this index, excluding frame plans, producers and staging.
    Serial cpu_bytes {}, gpu_bytes {}, retained_gpu_bytes {}, staging_bytes {};
    Serial evictions {};
    Serial sampler_preparations {};
    // Logical mip bytes charged to the index, even when a culled entry has no texture yet.
    Serial indexed_bytes {};
    // Indexed textures are either last displayed, still held by work, or idle. Bytes are logical mip sizes.
    Index indexed_active_entries {}, indexed_pending_entries {}, indexed_idle_entries {};
    Serial indexed_active_gpu_bytes {}, indexed_pending_gpu_bytes {}, indexed_idle_gpu_bytes {};
    // Only an explicit hard limit shares its remaining capacity with the active set after opting into retention.
    Option<Serial> requested_idle_limit_bytes;
    Serial effective_idle_limit_bytes {};
    Index effective_idle_limit_entries {};
    bool independent_idle_budget {};
    ImageCacheLimits limits;
};
struct DrawOptions {
    bool batching { true }, culling { true }, timings { false };
    bool scissor { true }, clip_elision {};
    bool measure_damage {}, present_damage_hint {};
    bool retain_draw_blocks { true };
    friend auto operator==(const DrawOptions &, const DrawOptions &) -> bool = default;
};
auto frame_clip_culling(const SurfaceInfo &surface) -> FrameClipCulling;
struct DrawStats {
    FrameIdentity frame;
    Serial items {}, batches {}, merged_items {}, instance_bytes {};
    Serial resolved_items {}, surface_culled {}, clip_culled {}, used_external_frames {};
    Serial pass_starts {}, pipeline_breaks {}, texture_breaks {}, sampler_breaks {}, disabled_breaks {};
    Serial scissored_batches {}, scissor_updates {};
    Serial clip_elided_items {};
    Serial backdrop_captures {}, backdrop_capture_pixels {}, backdrop_filter_pixels {};
    Serial backdrop_filter_passes {}, backdrop_downsampled {}, backdrop_unavailable {}, backdrop_budget_skips {};
    Serial effect_passes {}, effect_capture_pixels {}, effect_filter_pixels {}, effect_pending {}, effect_unavailable {},
        effect_budget_skips {};
    Serial path_edge_builds {}, path_edge_hits {}, path_scratch_edges {}; // Painted paths only, after culling.
    Serial path_tile_builds {}, path_tile_hits {}, path_tile_cache_bytes {};
    Serial image_prepare_visits {}, image_bindings {}; // Items scanned and distinct image bindings in this frame.
    Serial retained_resolve_hits {}, retained_cull_hits {};
    Serial retained_resolve_items {}, retained_cull_items {};
    Serial retained_batches {}, retained_batch_items {};
    Serial sampled_views_resolved {};
    // UI pass commands, excluding scope setup and presentation. Populated during recording.
    Serial pipeline_bind_attempts {}, pipeline_binds_issued {}, pipeline_binds_redundant {};
    Serial descriptor_bind_attempts {}, descriptor_binds_issued {}, descriptor_binds_redundant {};
    Serial scissor_set_attempts {}, scissor_sets_issued {}, scissor_sets_redundant {};
    // Successful descriptor work during preparation, including presentation.
    Serial descriptor_pool_creates {}, descriptor_set_allocations {}, descriptor_update_calls {}, descriptor_writes {};
    Serial descriptor_cache_hits {};
};
using CpuTiming = vui::CpuTiming;
enum class GpuTimingStatus { Unsupported,
                             Prepared,
                             Pending,
                             Available,
                             Failed,
                             Ambiguous };
struct FrameTimings {
    FrameIdentity frame;
    Serial submission {};
    CpuTiming prepare, resolve, visibility, record, acquire, present_reuse, queue_submit, poll, wait, present;
    CpuTiming graph_shape, graph_compile, graph_bind, graph_instantiate;
    CpuTiming path_prepare, instance_data, path_upload, draw_prepare, descriptor_prepare;
    Serial acquire_unavailable {}, poll_pending {}, wait_timeouts {};
    GpuTimingStatus gpu_status { GpuTimingStatus::Unsupported };
    Index timestamp_valid_bits {};
    double timestamp_period_nanoseconds {};
    Option<double> gpu_nanoseconds {};
    VkResult query_result { VK_SUCCESS };
};
struct FrameResourceLimits {
    Serial max_target_bytes { 512 * 1024 * 1024 }, max_buffer_bytes { 256 * 1024 * 1024 };
    Serial max_cached_bytes { 64 * 1024 * 1024 };
    Index max_cached_entries { 128 };
};
struct FrameResourceStats {
    Serial target_allocations {}, target_hits {}, buffer_allocations {}, buffer_hits {};
    Serial evictions {}, budget_failures {}, allocation_failures {};
    Serial target_bytes {}, buffer_bytes {}, cached_target_bytes {}, cached_buffer_bytes {};
    Serial peak_target_bytes {}, peak_buffer_bytes {};
    Index cached_entries {};
};
struct SurfaceResizeStats {
    Serial recreations {}, last_wait_nanoseconds {}, last_create_nanoseconds {};
    Index image_count {};
};
class Renderer {
    struct Impl;
    Box<Impl> impl_;
    auto initialize_impl(SurfaceHost *, bool validation, bool readback) -> Result<empty, Error>;
    auto clear_frame_resource_cache_impl() -> Result<empty, Error>;
    auto set_frame_resource_limits_impl(FrameResourceLimits limits) -> Result<empty, Error>;
    auto clear_image_cache_impl() -> Result<empty, Error>;
    auto set_image_cache_limits_impl(ImageCacheLimits limits) -> Result<empty, Error>;
    auto clear_text_cache_impl() -> Result<empty, Error>;
    auto set_text_cache_limits_impl(TextCacheLimits limits) -> Result<empty, Error>;
    auto finish_initialize() -> Result<empty, Error>;
    auto initialize_session_impl(vrento::vulkan::DeviceSession, bool) -> Result<empty, Error>;
    auto prepare_impl(FramePlan plan, DrawOptions options, Option<vrento::texture::TextureViewRef> target = None(),
                      vrento::vulkan::AttachmentLoad load = vrento::vulkan::AttachmentLoad::Clear,
                      vrento::texture::Submission *external_work = nullptr) -> Result<empty, Error>;
    auto submit_impl() -> Result<Serial, Error>;
    auto poll_impl() -> Result<Option<Completion>, Error>;
    auto wait_impl(Serial timeout_nanoseconds) -> Result<Completion, Error>;
    auto readback_impl() -> Result<Pixels, Error>;
    auto present_impl(Option<Serial>) -> Result<PresentResult, Error>;
    auto discard_prepared_impl(Serial timeout_nanoseconds) -> Result<empty, Error>;
    auto resize_impl(VkExtent2D extent, Serial timeout_nanoseconds, Option<PresentMode> mode = {},
                     bool reuse_existing = false) -> Result<empty, Error>;
    auto detach_surface_impl(Serial timeout_nanoseconds) -> Result<empty, Error>;
    auto attach_surface_impl(SurfaceHost &, Serial timeout_nanoseconds) -> Result<empty, Error>;
    auto shutdown_impl(Serial timeout_nanoseconds) -> Result<empty, Error>;
    auto release_completed_frame_impl() -> Result<empty, Error>;

  public:
    Renderer();
    ~Renderer();
    Renderer(const Renderer &) = delete;
    auto operator=(const Renderer &) -> Renderer & = delete;
    auto initialize(bool validation = false) -> Result<empty, Error>;
    auto initialize(SurfaceHost &, bool validation = false, bool readback = false) -> Result<empty, Error>;
    auto initialize(vrento::vulkan::DeviceSession, bool readback = true) -> Result<empty, Error>;
    auto set_pipeline_preparation_mode(vrento::vulkan::PipelinePreparationMode) -> Result<empty, Error>;
    auto device_lost() const -> bool;
    auto device_epoch() const -> Serial;
    auto device_session() const -> Result<vrento::vulkan::DeviceSession, Error>;
    auto prepare_effect(const EffectProgram &) -> Result<empty, Error>;
    auto prepare(FramePlan plan, DrawOptions options = {}) -> Result<empty, Error>;
    auto record(vrento::texture::Submission &, FramePlan, vrento::texture::TextureViewRef,
                vrento::vulkan::AttachmentLoad load = vrento::vulkan::AttachmentLoad::Load, DrawOptions options = {})
        -> Result<empty, Error>;
    auto renderer_statistics() const -> vrento::vulkan::RendererStatistics;
    auto draw_stats() const -> Option<DrawStats>;
    auto frame_timings() const -> Option<FrameTimings>;
    auto frame_resource_stats() const -> FrameResourceStats;
    auto surface_resize_stats() const -> SurfaceResizeStats;
    auto pipeline_cache_stats() const -> vrento::resource_registry::PipelineCacheStats;
    auto set_frame_resource_limits(FrameResourceLimits) -> Result<empty, Error>;
    auto clear_frame_resource_cache() -> Result<empty, Error>;
    auto release_completed_frame() -> Result<empty, Error>;
    // Window submission waits for an available swapchain image.
    auto submit() -> Result<Serial, Error>;
    auto poll() -> Result<Option<Completion>, Error>;
    auto wait(Serial timeout_nanoseconds = 1'000'000'000) -> Result<Completion, Error>;
    // Moves the completed frame's attempted resident bindings out once; rejected presentations are excluded.
    auto take_resident_image_results() -> Vec<ImageResidentResult>;
    auto readback() -> Result<Pixels, Error>;
    auto present(Option<Serial> target_present_ns = {}) -> Result<PresentResult, Error>;
    auto poll_presentations() -> Vec<PresentationSample>;
    auto presentation_timing_available() const -> bool;
    auto discard_prepared(Serial timeout_nanoseconds = 0) -> Result<empty, Error>;
    // Resolves the physical surface extent and reuses a compatible swapchain.
    auto configure_surface(VkExtent2D, PresentMode, Serial timeout_nanoseconds = 1'000'000'000) -> Result<empty, Error>;
    // Swapchain recreation may wait for device idle beyond the frame timeout.
    auto resize(VkExtent2D, Serial timeout_nanoseconds = 1'000'000'000) -> Result<empty, Error>;
    auto resize(VkExtent2D, PresentMode, Serial timeout_nanoseconds = 1'000'000'000) -> Result<empty, Error>;
    // Surface changes retire presentation work and may wait for device idle.
    auto detach_surface(Serial timeout_nanoseconds = 1'000'000'000) -> Result<empty, Error>;
    auto attach_surface(SurfaceHost &, Serial timeout_nanoseconds = 1'000'000'000) -> Result<empty, Error>;
    auto present_mode() const -> Option<PresentMode>;
    auto presentation_capabilities() const -> Option<PresentationCapabilities>;
    // Window shutdown may wait for device idle beyond the frame timeout.
    auto shutdown(Serial timeout_nanoseconds = 1'000'000'000) -> Result<empty, Error>;
    auto pixel_extent() const -> VkExtent2D;
    auto validation_errors() const -> unsigned;
    auto image_cache_stats() const -> ImageCacheStats;
    auto clear_image_cache() -> Result<empty, Error>;
    // An explicit hard limit still covers the entire index, including any retained textures.
    auto set_image_cache_limits(ImageCacheLimits) -> Result<empty, Error>;
    // Opts into a 0–256 MiB idle cache. Without explicit hard limits, the default limits protect each frame.
    auto set_retained_image_cache_bytes(Serial bytes) -> Result<empty, Error>;
    auto text_cache_stats() const -> TextCacheStats;
    auto clear_text_cache() -> Result<empty, Error>;
    auto set_text_cache_limits(TextCacheLimits) -> Result<empty, Error>;
};
} // namespace vui::gpu

namespace vui::gpu::detail {
inline constexpr auto format = VK_FORMAT_R8G8B8A8_SRGB;
inline constexpr float native_glyph_quad = 3;
struct DrawData {
    float rect[4], color[4], row0[4], row1[4], params[4], surface[3];
    float image_edges;
    float uv[4];
    // The shape pipelines use this slot for corner radii.
    float radial[4] { 0, 0, 0, 1 };
};
static_assert(sizeof(DrawData) == 128);
struct GpuClip {
    float rect[4], row0[4], row1[4], params[4];
    float radii[4];
};
static_assert(sizeof(GpuClip) == 80);
inline constexpr float path_clip_extension = 3;
} // namespace vui::gpu::detail
