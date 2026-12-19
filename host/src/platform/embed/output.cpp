module vui.host;
import :platform.embed.output;
import :platform.embed.ffi;
import :platform.linux.ffi;
import :embed_protocol;
import vvk;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::host::detail {
EmbedLink::~EmbedLink() { ffi::close(fd_); }

auto EmbedLink::send_bytes(const void *data, usize size, slice<int> fds) const -> bool {
    if (closed())
        return false;
    auto guard = sending_.lock().unwrap();
    auto sent = embed_ffi::send_packet(fd_, data, size.to_primitive(), fds.as_raw_ptr(), unsigned(fds.len().to_primitive()));
    return sent == long(size.to_primitive());
}

void EmbedLink::close() const { state_.lock().unwrap()->closed = true; }

void EmbedLink::reset(rstd::uint32_t generation, rstd::uint32_t count) const {
    auto state = state_.lock().unwrap();
    state->generation = generation;
    state->count = count;
    state->held = 0;
}

auto EmbedLink::free_slot() const -> Option<rstd::uint32_t> {
    auto state = state_.lock().unwrap();
    for (rstd::uint32_t slot {}; slot < state->count; ++slot)
        if (!(state->held & (1u << slot)))
            return Some(slot);
    return None();
}

void EmbedLink::hold(rstd::uint32_t slot) const { state_.lock().unwrap()->held |= 1u << slot; }

void EmbedLink::release(rstd::uint32_t generation, rstd::uint32_t slot) const {
    auto state = state_.lock().unwrap();
    if (generation == state->generation && slot < state->count)
        state->held &= ~(1u << slot);
}

namespace {
constexpr VkFormat output_format = VK_FORMAT_R8G8B8A8_UNORM;
// DRM_FORMAT_ABGR8888: R, G, B, A bytes in memory order.
constexpr rstd::uint32_t output_fourcc = rstd::uint32_t('A') | (rstd::uint32_t('B') << 8) |
                                         (rstd::uint32_t('2') << 16) | (rstd::uint32_t('4') << 24);
constexpr rstd::uint32_t output_slots = 3;

struct OutputSlot {
    vvk::DeviceMemory memory;
    vvk::Image image;
    int fd { -1 };
    rstd::uint32_t offset {}, stride {};
    rstd::uint64_t size {};
    OutputSlot() = default;
    OutputSlot(const OutputSlot &) = delete;
    OutputSlot(OutputSlot &&other) noexcept
        : memory(rstd::move(other.memory)), image(rstd::move(other.image)),
          fd(rstd::exchange(other.fd, -1)), offset(other.offset), stride(other.stride), size(other.size) {}
    ~OutputSlot() {
        if (fd >= 0)
            ffi::close(fd);
    }
};

// Linear DMA-BUF images that the embedder imports once per generation and reads after each Frame.
// The renderer only copies into them, so they need no view.
class EmbedOutput final : public vrento::ExSwapchain {
    vrento::vulkan::DeviceSession session_;
    rstd::sync::Arc<EmbedLink> link_;
    Vec<OutputSlot> slots_;
    VkExtent2D extent_ {};
    rstd::uint32_t generation_ {};
    rstd::uint64_t next_serial_ { 1 };
    Option<vrento::FrameSurfaceIdentity> pending_;

    auto allocate(VkExtent2D extent) -> bool;

  public:
    EmbedOutput(vrento::vulkan::DeviceSession session, rstd::sync::Arc<EmbedLink> link)
        : session_(rstd::move(session)), link_(rstd::move(link)) {}
    ~EmbedOutput() override { (void)session_.wait_idle(); }
    auto acquireRenderTarget() -> vrento::FrameSurfaceAcquireResult override;
    unsigned width() const override { return extent_.width; }
    unsigned height() const override { return extent_.height; }
    VkFormat format() const override { return output_format; }
    bool ready() const override { return !session_.lost() && !link_->closed(); }
    void setOnReadyChanged(Option<vrento::ExSwapchainReadyCallback>) override {}

  private:
    auto CompleteRendered(vrento::FrameSurfaceIdentity identity, int producer_sync_fd)
        -> vrento::FrameSurfaceCompletionResult override;
    auto AbortRenderTarget(vrento::FrameSurfaceIdentity identity) -> vrento::FrameSurfaceCompletionResult override;
};

auto EmbedOutput::allocate(VkExtent2D extent) -> bool {
    const auto &device = session_.device();
    const auto &native = device.handle();
    if (!device.supportExt("VK_EXT_external_memory_dma_buf"_str) || !native.Dispatch().vkGetMemoryFdKHR)
        return false;
    // Retire the previous generation; the embedder keeps its imported memory alive.
    (void)session_.wait_idle();
    slots_.clear();
    extent_ = {};
    constexpr VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    const bool modifier_tiling = device.supportExt("VK_EXT_image_drm_format_modifier"_str);
    const auto memory = device.gpu().GetMemoryProperties().memoryProperties;
    Vec<OutputSlot> slots;
    for (rstd::uint32_t index {}; index < output_slots; ++index) {
        OutputSlot slot;
        // RADV rejects dma-buf export of a linear transfer-only image, so ask for the linear
        // modifier explicitly when the extension is there; plain linear tiling is the fallback.
        constexpr rstd::uint64_t linear_modifier = 0;
        VkImageDrmFormatModifierListCreateInfoEXT modifiers {
            VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_LIST_CREATE_INFO_EXT,
            nullptr,
            1,
            &linear_modifier
        };
        VkExternalMemoryImageCreateInfo external { VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
                                                   modifier_tiling ? &modifiers : nullptr,
                                                   VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT };
        VkImageCreateInfo info { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
        info.pNext = &external;
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = output_format;
        info.extent = { extent.width, extent.height, 1 };
        info.mipLevels = 1;
        info.arrayLayers = 1;
        info.samples = VK_SAMPLE_COUNT_1_BIT;
        // Linear planes import everywhere; modifier negotiation can replace this later.
        info.tiling = modifier_tiling ? VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT : VK_IMAGE_TILING_LINEAR;
        info.usage = usage;
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (native.CreateImage(info, slot.image) != VK_SUCCESS)
            return false;
        const auto requirements = native.GetImageMemoryRequirements(*slot.image);
        // Prefer memory the embedder can also map: a consumer without a GPU import path (or a
        // driver that refuses mmap of CPU-inaccessible buffers, like amdgpu) still gets frames.
        rstd::uint32_t type = VK_MAX_MEMORY_TYPES;
        int best = -1;
        for (rstd::uint32_t candidate {}; candidate < memory.memoryTypeCount; ++candidate) {
            if (!(requirements.memoryTypeBits & (1u << candidate)))
                continue;
            const auto flags = memory.memoryTypes[candidate].propertyFlags;
            const int score = (flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT ? 2 : 0) +
                              (flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT ? 1 : 0);
            if (score > best) {
                best = score;
                type = candidate;
            }
        }
        if (type == VK_MAX_MEMORY_TYPES)
            return false;
        VkMemoryDedicatedAllocateInfo dedicated { VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, nullptr, *slot.image, VK_NULL_HANDLE };
        VkExportMemoryAllocateInfo exported { VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, &dedicated, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT };
        VkMemoryAllocateInfo allocation { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &exported, requirements.size, type };
        if (native.AllocateMemory(allocation, slot.memory) != VK_SUCCESS ||
            slot.image.BindMemory(*slot.memory, 0) != VK_SUCCESS)
            return false;
        VkMemoryGetFdInfoKHR request { VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, nullptr, *slot.memory, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT };
        if (native.Dispatch().vkGetMemoryFdKHR(*native, &request, &slot.fd) != VK_SUCCESS || slot.fd < 0)
            return false;
        const VkImageAspectFlags plane = modifier_tiling ? VK_IMAGE_ASPECT_MEMORY_PLANE_0_BIT_EXT : VK_IMAGE_ASPECT_COLOR_BIT;
        const auto layout = native.GetImageSubresourceLayout(*slot.image, { plane, 0, 0 });
        if (layout.rowPitch > ~rstd::uint32_t {} || layout.offset > ~rstd::uint32_t {})
            return false;
        slot.offset = rstd::uint32_t(layout.offset);
        slot.stride = rstd::uint32_t(layout.rowPitch);
        slot.size = requirements.size;
        slots.push(rstd::move(slot));
    }
    slots_ = rstd::move(slots);
    extent_ = extent;
    ++generation_;
    link_->reset(generation_, output_slots);
    embed::Buffers message { .generation = generation_,
                             .count = output_slots,
                             .width = extent.width,
                             .height = extent.height,
                             .fourcc = output_fourcc,
                             .modifier = 0 };
    int fds[embed::max_buffers] {};
    for (rstd::uint32_t index {}; index < output_slots; ++index) {
        const auto &slot = slots_[usize(index)];
        message.offset[index] = slot.offset;
        message.stride[index] = slot.stride;
        message.size[index] = slot.size;
        fds[index] = slot.fd;
    }
    (void)link_->send(message, slice<int>::from_raw_parts(fds, usize(output_slots)));
    return true;
}

auto EmbedOutput::acquireRenderTarget() -> vrento::FrameSurfaceAcquireResult {
    using Status = vrento::FrameSurfaceAcquireStatus;
    if (session_.lost())
        return { .status = Status::SessionLost };
    if (pending_)
        return { .status = Status::Busy };
    if (link_->closed())
        return { .status = Status::NotReady };
    const auto wanted = link_->extent();
    if (!wanted.width || !wanted.height)
        return { .status = Status::NotReady };
    if ((wanted.width != extent_.width || wanted.height != extent_.height) && !allocate(wanted))
        return { .status = Status::ProtocolError,
                 .error = Some(vrento::FrameSurfaceError { vrento::FrameSurfaceErrorKind::ProtocolFailure }) };
    auto slot = link_->free_slot();
    if (!slot)
        return { .status = Status::NotReady };
    const auto &target = slots_[usize(*slot)];
    vrento::FrameSurfaceLease lease;
    lease.identity = { u64(generation_), u32(*slot), u64(next_serial_++) };
    lease.reuse = { vrento::FrameSurfaceReuseKind::QueueOrdered };
    lease.image.handle = *target.image;
    lease.image.extent = { extent_.width, extent_.height, 1 };
    lease.image.generation = u64(generation_);
    lease.format = output_format;
    lease.initial_layout = VK_IMAGE_LAYOUT_GENERAL;
    lease.initial_queue_family = lease.final_queue_family = session_.device().graphics_queue().family_index;
    lease.acquire = { vrento::FrameSurfaceAcquireKind::QueueOrdered };
    lease.final_layout = VK_IMAGE_LAYOUT_GENERAL;
    auto completion = MakeCompletionCapability(lease.identity);
    if (!lease.valid() || !completion.valid())
        return { .status = Status::ProtocolError,
                 .error = Some(vrento::FrameSurfaceError { vrento::FrameSurfaceErrorKind::InvalidLease }) };
    pending_ = Some(lease.identity);
    return { .status = Status::Acquired, .lease = lease, .completion = rstd::move(completion) };
}

auto EmbedOutput::CompleteRendered(vrento::FrameSurfaceIdentity identity, int producer_sync_fd)
    -> vrento::FrameSurfaceCompletionResult {
    using Status = vrento::FrameSurfaceCompletionStatus;
    // The renderer completes the lease after its fence signals, so no fence travels with the frame.
    if (producer_sync_fd >= 0)
        ffi::close(producer_sync_fd);
    if (!pending_)
        return { .status = Status::NotPending, .identity = identity };
    if (identity != *pending_)
        return { .status = Status::StaleIdentity, .identity = identity };
    pending_ = None();
    if (session_.lost())
        return { .status = Status::SessionLost, .identity = identity };
    if (identity.owner_generation == u64(generation_)) {
        const auto slot = identity.image_index.to_primitive();
        link_->hold(slot);
        embed::Frame message { .generation = generation_, .slot = slot, .serial = identity.acquire_serial.to_primitive() };
        if (!link_->send(message))
            link_->release(generation_, slot);
    }
    return { .status = Status::Submitted, .identity = identity };
}

auto EmbedOutput::AbortRenderTarget(vrento::FrameSurfaceIdentity identity) -> vrento::FrameSurfaceCompletionResult {
    using Status = vrento::FrameSurfaceCompletionStatus;
    if (!pending_)
        return { .status = Status::NotPending, .identity = identity };
    if (identity != *pending_)
        return { .status = Status::StaleIdentity, .identity = identity };
    pending_ = None();
    return { .status = Status::Aborted, .identity = identity };
}
} // namespace

auto make_embed_output(vrento::vulkan::DeviceSession session, rstd::sync::Arc<EmbedLink> link)
    -> vrento::ExSwapchainOwner {
    return vrento::ExSwapchain::Make<EmbedOutput>(rstd::move(session), rstd::move(link));
}
} // namespace vui::host::detail
