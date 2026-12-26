export module vui.render:vulkan.renderer;
import vui;
export import vecdraw.render;
import vrento;

using namespace rstd::prelude;

export namespace vui::gpu {
using vecdraw::gpu::Stage;
using vecdraw::gpu::Error;
using vecdraw::gpu::Completion;
using vecdraw::gpu::Pixels;
using vecdraw::gpu::NativeTextureFrame;
using vecdraw::gpu::PresentationSample;
using vecdraw::gpu::SurfacePreparation;
using vecdraw::gpu::PresentStatus;
using vecdraw::gpu::PresentDamage;
using vecdraw::gpu::PresentResult;
using vecdraw::gpu::TextCacheLimits;
using vecdraw::gpu::TextCacheStats;
using vecdraw::gpu::ImageCacheStats;
using vecdraw::gpu::GlyphCoverageMode;
using vecdraw::gpu::DrawOptions;
using vecdraw::gpu::frame_clip_culling;
using vecdraw::gpu::CpuTiming;
using vecdraw::gpu::GpuTimingStatus;
using vecdraw::gpu::FrameTimings;
using vecdraw::gpu::FrameResourceLimits;
using vecdraw::gpu::FrameResourceStats;
using vecdraw::gpu::DrawStats;
using SurfaceLifetime = vrento::vulkan::SurfaceLifetime;
using NativeSurface = vrento::vulkan::SessionSurface;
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
enum class PresentationPath { Maintenance,
                              Basic };
enum class PresentationRetirement { PresentFence,
                                    CompatibilityIdle };
struct PresentationCapabilities {
    PresentationPath path;
    PresentationRetirement retirement;
};
using PresentMode = vrento::vulkan::PresentationMode;
struct SurfaceResizeStats {
    Serial recreations {}, last_wait_nanoseconds {}, last_create_nanoseconds {};
    Index image_count {};
};
class Renderer final : public vecdraw::gpu::Renderer {
    using Backend = vecdraw::gpu::Renderer;
    struct External;
    Option<Box<External>> external_;
    vrento::vulkan::SwapchainOptions options_;
    SurfaceResizeStats resize_stats_;
    auto prepare_surface_presentation(SurfaceHost &, VkExtent2D, Serial timeout_nanoseconds) -> Result<empty, Error>;
    auto resize_impl(VkExtent2D extent, Serial timeout_nanoseconds, Option<PresentMode> mode = {},
                     bool reuse_existing = false) -> Result<empty, Error>;

  public:
    Renderer();
    ~Renderer();
    auto set_output(Option<vrento::ExSwapchainOwner> output) -> Result<empty, Error>;
    auto prepare(vecdraw::Frame plan, DrawOptions options = {}) -> Result<empty, Error>;
    auto submit() -> Result<Serial, Error>;
    auto poll() -> Result<Option<Completion>, Error>;
    auto wait(Serial timeout_nanoseconds = 1'000'000'000) -> Result<Completion, Error>;
    auto shutdown(Serial timeout_nanoseconds = 1'000'000'000) -> Result<empty, Error>;
    auto readback() -> Result<Pixels, Error>;
    using Backend::initialize;
    using Backend::present;
    using Backend::poll_presentations;
    using Backend::presentation_timing_available;
    using Backend::pixel_extent;
    auto initialize(SurfaceHost &, bool validation = false, bool readback = false) -> Result<empty, Error>;
    auto surface_resize_stats() const -> SurfaceResizeStats;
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
    auto discard_prepared(Serial timeout_nanoseconds = 0) -> Result<empty, Error>;
};
}
