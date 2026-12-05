module vui.render:frame_resources;
import :renderer;
using namespace rstd::prelude;
namespace vui::gpu::detail {
namespace vk = ::vrento::vulkan;
enum class TargetUse { Independent,
                       WindowSized };
struct Target {
    vrento::texture::TextureRef image;
    vrento::texture::TextureViewRef view;
    VkExtent2D extent {};
    bool managed { true };
    TargetUse use { TargetUse::Independent };
    auto bytes() const -> Serial { return Serial(extent.width) * extent.height * 4; }
};
enum class FrameBufferKind { Storage,
                             Uniform,
                             Readback };
struct FrameBuffer {
    vvk::AllocatedBuffer buffer;
    Serial capacity {};
    FrameBufferKind kind { FrameBufferKind::Storage };
    auto handle() const { return buffer.handle(); }
    auto allocation() const { return buffer.allocation(); }
};
struct DescriptorDemand {
    unsigned sets {}, storage {}, images {}, uniforms {};
};
class FrameDescriptorArena {
  public:
    FrameDescriptorArena() = default;
    FrameDescriptorArena(FrameDescriptorArena &&) = default;
    auto operator=(FrameDescriptorArena &&) -> FrameDescriptorArena & = default;

    // Reused sets still require current-frame descriptor writes.
    auto allocate(const vk::Device &, VkDescriptorSetLayout, VkDescriptorSet &, DrawStats &) -> VkResult;

  private:
    friend struct FrameResources;

    struct LayoutSets {
        VkDescriptorSetLayout layout;
        Vec<VkDescriptorSet> sets;
        usize cursor {};
    };
    struct Pool {
        VkDevice device;
        VkDescriptorPool handle;
        PFN_vkDestroyDescriptorPool destroy;
        Vec<LayoutSets> layouts;
        unsigned allocated {};

        Pool(const vvk::Device &, VkDescriptorPool);
        Pool(Pool &&) noexcept;
        ~Pool();
        auto find(VkDescriptorSetLayout) -> LayoutSets *;
        auto allocate(const vk::Device &, VkDescriptorSetLayout, VkDescriptorSet &, DrawStats &) -> VkResult;
    };

    FrameDescriptorArena(DescriptorDemand capacity, Serial generation) : capacity_(capacity), generation_(generation) {}
    auto covers(DescriptorDemand) const -> bool;
    void retire();

    DescriptorDemand capacity_;
    Serial generation_ {};
    Vec<Pool> pools_;
};
struct FrameResources {
    FrameResourceLimits limits;
    FrameResourceStats stats;
    Vec<Target> targets;
    Vec<FrameBuffer> buffers;
    VkExtent2D window_extent {};

    template <class T>
    static auto take(Vec<T> &values, usize index) -> T {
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
    // Invalidate idle and checked-out arenas before replacing their layout handles.
    void clear_descriptor_arenas();
    void set_window_extent(VkExtent2D);
    void clear() {
        clear_targets();
        clear_buffers();
        clear_descriptor_arenas();
    }
    void release(Target target, bool reusable);
    void release(FrameBuffer buffer, bool reusable);
    // The caller must no longer have pending GPU use of the arena.
    void release(FrameDescriptorArena arena, bool reusable);
    auto descriptor_arena(DescriptorDemand) -> FrameDescriptorArena;
    auto budget_failure() -> Error {
        ++stats.budget_failures;
        return Error { Stage::FrameResourceLimit };
    }
    auto allocation_failure(VkResult result) -> Error {
        ++stats.allocation_failures;
        return Error { Stage::Allocation, result };
    }
    auto target(vk::TextureContext &textures, VkExtent2D extent,
                vrento::TextureFormat format = vrento::TextureFormat::RGBA8_SRGB,
                TargetUse use = TargetUse::Independent) -> Result<Target, Error>;
    auto buffer(const vk::Device &device, Serial bytes, FrameBufferKind kind) -> Result<FrameBuffer, Error>;

  private:
    Serial descriptor_generation_ {};
    Vec<FrameDescriptorArena> descriptor_arenas_;
};

} // namespace vui::gpu::detail
