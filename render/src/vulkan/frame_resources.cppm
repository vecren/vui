module vui.render:vulkan.frame_resources;
import :vulkan.renderer;
import :vulkan.memory;
using namespace rstd::prelude;
namespace vui::gpu::detail {
namespace vk = ::vrento::vulkan;
enum class TargetUse { Independent,
                       WindowSized,
                       Transient };
inline auto target_bytes(VkExtent2D extent, vrento::TextureFormat format, Index samples) -> Serial {
    const auto pixel_bytes = format == vrento::TextureFormat::D32FS8 ? 8u : vrento::texture::format_layout(format).block_bytes;
    return Serial(extent.width) * extent.height * samples * pixel_bytes;
}
struct Target {
    vrento::texture::TextureRef image;
    vrento::texture::TextureViewRef view;
    VkExtent2D extent {};
    bool managed { true };
    TargetUse use { TargetUse::Independent };
    Option<rstd::sync::Arc<dyn<vk::GraphBinding>>> binding {};
    vrento::texture::TextureMemoryPurpose memory_purpose { vrento::texture::TextureMemoryPurpose::RenderTarget };
    VkOffset2D origin {};
    bool surface_coordinates {};
    Serial last_used_frame {};
    auto bytes() const -> Serial {
        const auto &desc = image.description();
        return target_bytes(extent, desc.format, desc.samples);
    }
};
enum class FrameBufferKind { Storage,
                             Uniform,
                             Readback };
struct FrameBuffer {
    vvk::AllocatedBuffer buffer;
    Serial capacity {};
    FrameBufferKind kind { FrameBufferKind::Storage };
    Option<rstd::sync::Arc<dyn<vk::GraphBinding>>> binding {};
    auto handle() const { return buffer.handle(); }
    auto allocation() const { return buffer.allocation(); }
    auto graph_binding(const vk::DeviceSession &) -> rstd::sync::Arc<dyn<vk::GraphBinding>>;
};
struct FrameResources {
    FrameResourceLimits limits;
    FrameResourceStats stats;
    MemoryVector<Target> targets = cache_vector<Target>();
    MemoryVector<FrameBuffer> buffers = cache_vector<FrameBuffer>();
    VkExtent2D window_extent {};
    Serial frame_index {};

    template <class T>
    static auto take(MemoryVector<T> &values, usize index) -> T {
        auto result = rstd::move(values[index]);
        auto last = values.pop().unwrap();
        if (index < values.len())
            values[index] = rstd::move(last);
        return result;
    }
    static auto fits(Serial bytes, Serial used, Serial limit) -> bool {
        return bytes <= limit && used <= limit - bytes;
    }
    auto can_cache(Serial bytes) const -> bool;
    auto can_cache_target(const Target &) const -> bool;
    void evict_cached_target(const Target &);
    void clear_targets();
    void clear_buffers();
    void set_window_extent(VkExtent2D);
    void begin_frame();
    void clear() {
        clear_targets();
        clear_buffers();
    }
    void release(Target target, bool reusable);
    void release(FrameBuffer buffer, bool reusable);
    auto budget_failure(ref<str> limit, Serial actual, Serial maximum) -> Error {
        ++stats.budget_failures;
        return Error::limit_exceeded(Stage::FrameResourceLimit, limit, actual, maximum);
    }
    auto allocation_failure(VkResult result) -> Error {
        ++stats.allocation_failures;
        return Error { Stage::Allocation, result };
    }
    auto target(vk::TextureContext &textures, VkExtent2D extent, vrento::TextureFormat format,
                TargetUse use, Index samples = 1,
                vrento::texture::TextureMemoryPurpose purpose = vrento::texture::TextureMemoryPurpose::RenderTarget)
        -> Result<Target, Error>;
    auto transient_target(vk::TextureContext &textures, VkExtent2D extent,
                          vrento::TextureFormat format = vrento::TextureFormat::RGBA8_SRGB) -> Result<Target, Error> {
        return target(textures, extent, format, TargetUse::Transient);
    }
    auto buffer(const vk::Device &device, Serial bytes, FrameBufferKind kind) -> Result<FrameBuffer, Error>;
};

} // namespace vui::gpu::detail
