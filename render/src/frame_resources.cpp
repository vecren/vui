module;
#include <rstd/macro.hpp>
module vui.render;
import :frame_resources;
using namespace rstd::prelude;

namespace vui::gpu::detail {
FrameDescriptorArena::Pool::Pool(const vvk::Device &owner, VkDescriptorPool value)
    : device(*owner), handle(value), destroy(owner.Dispatch().vkDestroyDescriptorPool) {}

FrameDescriptorArena::Pool::Pool(Pool &&other) noexcept
    : device(other.device), handle(other.handle), destroy(other.destroy), layouts(rstd::move(other.layouts)),
      allocated(other.allocated) {
    other.handle = {};
}

FrameDescriptorArena::Pool::~Pool() {
    if (handle)
        destroy(device, handle, nullptr);
}

auto FrameDescriptorArena::Pool::find(VkDescriptorSetLayout layout) -> LayoutSets * {
    for (auto &entry : layouts)
        if (entry.layout == layout)
            return &entry;
    return nullptr;
}

auto FrameDescriptorArena::Pool::allocate(const vk::Device &owner, VkDescriptorSetLayout layout,
                                          VkDescriptorSet &output, DrawStats &stats) -> VkResult {
    VkDescriptorSetAllocateInfo info { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    info.descriptorPool = handle;
    info.descriptorSetCount = 1;
    info.pSetLayouts = &layout;
    VkDescriptorSet set {};
    const auto result = owner.observe_result(owner.handle().Dispatch().vkAllocateDescriptorSets(device, &info, &set));
    if (result != VK_SUCCESS)
        return result;
    ++stats.descriptor_set_allocations;
    ++allocated;
    auto *entry = find(layout);
    if (!entry) {
        layouts.push(LayoutSets { layout });
        entry = &layouts[layouts.len() - usize(1)];
    }
    entry->sets.push(VkDescriptorSet(set));
    ++entry->cursor;
    output = set;
    return VK_SUCCESS;
}

auto FrameDescriptorArena::allocate(const vk::Device &device, VkDescriptorSetLayout layout,
                                    VkDescriptorSet &output, DrawStats &stats) -> VkResult {
    if (!capacity_.sets || !layout)
        return VK_ERROR_INITIALIZATION_FAILED;
    for (auto &pool : pools_) {
        auto *entry = pool.find(layout);
        if (entry && entry->cursor < entry->sets.len()) {
            output = entry->sets[entry->cursor++];
            return VK_SUCCESS;
        }
    }

    if (!pools_.is_empty()) {
        auto &pool = pools_[pools_.len() - usize(1)];
        if (pool.allocated < capacity_.sets) {
            const auto result = pool.allocate(device, layout, output, stats);
            if (result != VK_ERROR_OUT_OF_POOL_MEMORY && result != VK_ERROR_FRAGMENTED_POOL)
                return result;
        }
    }

    VkDescriptorPoolSize sizes[3];
    unsigned count {};
    if (capacity_.storage)
        sizes[count++] = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, capacity_.storage };
    if (capacity_.images)
        sizes[count++] = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, capacity_.images };
    if (capacity_.uniforms)
        sizes[count++] = { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, capacity_.uniforms };
    VkDescriptorPoolCreateInfo info { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    info.maxSets = capacity_.sets;
    info.poolSizeCount = count;
    info.pPoolSizes = count ? sizes : nullptr;
    VkDescriptorPool handle {};
    const auto &owner = device.handle();
    const auto created = device.observe_result(owner.Dispatch().vkCreateDescriptorPool(*owner, &info, nullptr, &handle));
    if (created != VK_SUCCESS)
        return created;
    ++stats.descriptor_pool_creates;
    Pool pool(owner, handle);
    const auto result = pool.allocate(device, layout, output, stats);
    if (result == VK_SUCCESS)
        pools_.push(rstd::move(pool));
    return result;
}

auto FrameDescriptorArena::covers(DescriptorDemand demand) const -> bool {
    return capacity_.sets >= demand.sets && capacity_.storage >= demand.storage && capacity_.images >= demand.images &&
           capacity_.uniforms >= demand.uniforms;
}

void FrameDescriptorArena::retire() {
    constexpr auto retained_pools = usize(2);
    if (pools_.len() > retained_pools) {
        auto discard = pools_.len() - retained_pools;
        pools_.retain([&](const Pool &) {
            if (discard == usize {})
                return true;
            --discard;
            return false;
        });
    }
    for (auto &pool : pools_)
        for (auto &entry : pool.layouts)
            entry.cursor = {};
}

auto FrameResources::descriptor_arena(DescriptorDemand demand) -> FrameDescriptorArena {
    auto best = descriptor_arenas_.len();
    if (demand.sets) {
        for (usize i {}; i < descriptor_arenas_.len(); ++i) {
            const auto &arena = descriptor_arenas_[i];
            if (arena.covers(demand) &&
                (best == descriptor_arenas_.len() || arena.capacity_.sets <= descriptor_arenas_[best].capacity_.sets))
                best = i;
        }
    }
    if (best != descriptor_arenas_.len())
        return descriptor_arenas_.remove(best);
    return FrameDescriptorArena(demand, descriptor_generation_);
}

void FrameResources::release(FrameDescriptorArena arena, bool reusable) {
    if (!reusable || arena.generation_ != descriptor_generation_ || arena.pools_.is_empty())
        return;
    constexpr auto idle_arenas = usize(3);
    if (descriptor_arenas_.len() == idle_arenas)
        (void)descriptor_arenas_.remove(usize {});
    arena.retire();
    descriptor_arenas_.push(rstd::move(arena));
}

void FrameResources::clear_descriptor_arenas() {
    ++descriptor_generation_;
    descriptor_arenas_.clear();
}

auto FrameResources::can_cache(Serial bytes) const -> bool {
    return stats.cached_entries < limits.max_cached_entries &&
           fits(bytes, stats.cached_target_bytes + stats.cached_buffer_bytes, limits.max_cached_bytes);
}

auto FrameResources::can_cache_target(const Target &target) const -> bool {
    return target.use == TargetUse::Independent ||
           (target.extent.width == window_extent.width && target.extent.height == window_extent.height);
}

void FrameResources::evict_cached_target(const Target &target) {
    stats.target_bytes -= target.bytes();
    stats.cached_target_bytes -= target.bytes();
    --stats.cached_entries;
    ++stats.evictions;
}

void FrameResources::clear_targets() {
    for (const auto &target : targets)
        evict_cached_target(target);
    targets.clear();
}

void FrameResources::set_window_extent(VkExtent2D extent) {
    if (window_extent.width == extent.width && window_extent.height == extent.height)
        return;
    window_extent = extent;
    targets.retain([&](const Target &target) {
        if (can_cache_target(target))
            return true;
        evict_cached_target(target);
        return false;
    });
}

void FrameResources::clear_buffers() {
    for (const auto &buffer : buffers) {
        stats.buffer_bytes -= buffer.capacity;
        stats.cached_buffer_bytes -= buffer.capacity;
        --stats.cached_entries;
        ++stats.evictions;
    }
    buffers.clear();
}

void FrameResources::release(Target target, bool reusable) {
    if (!target.managed)
        return;
    reusable &= target.image.check().is_ok();
    if (reusable && can_cache_target(target) && can_cache(target.bytes())) {
        stats.cached_target_bytes += target.bytes();
        ++stats.cached_entries;
        targets.push(rstd::move(target));
    } else {
        stats.target_bytes -= target.bytes();
        ++stats.evictions;
    }
}

void FrameResources::release(FrameBuffer buffer, bool reusable) {
    if (!buffer.capacity)
        return;
    if (reusable && can_cache(buffer.capacity)) {
        stats.cached_buffer_bytes += buffer.capacity;
        ++stats.cached_entries;
        buffers.push(rstd::move(buffer));
    } else {
        stats.buffer_bytes -= buffer.capacity;
        ++stats.evictions;
    }
}

auto FrameResources::target(vk::TextureContext &textures, VkExtent2D extent, vrento::TextureFormat format,
                            TargetUse use) -> Result<Target, Error> {
    for (usize i {}; i < targets.len(); ++i) {
        if (targets[i].extent.width != extent.width || targets[i].extent.height != extent.height ||
            targets[i].use != use || targets[i].image.description().format != format)
            continue;
        auto result = take(targets, i);
        stats.cached_target_bytes -= result.bytes();
        --stats.cached_entries;
        ++stats.target_hits;
        return Ok(rstd::move(result));
    }
    auto bytes = Serial(extent.width) * extent.height * 4;
    if (!fits(bytes, stats.target_bytes, limits.max_target_bytes))
        clear_targets();
    if (!fits(bytes, stats.target_bytes, limits.max_target_bytes))
        return Err(budget_failure());
    Target result;
    result.extent = extent;
    result.use = use;
    vrento::texture::TextureDesc image;
    image.extent = { extent.width, extent.height, 1 };
    image.format = format;
    image.usage = vrento::texture::Usage::ColorAttachment | vrento::texture::Usage::Sampled |
                  vrento::texture::Usage::TransferSource;
    result.image = rstd_try(textures.CreateTexture(image), Err(allocation_failure(VkResult(_e.native))));
    result.view = rstd_try(textures.CreateView(result.image, {}), Err(allocation_failure(VkResult(_e.native))));
    ++stats.target_allocations;
    stats.target_bytes += bytes;
    if (stats.target_bytes > stats.peak_target_bytes)
        stats.peak_target_bytes = stats.target_bytes;
    return Ok(rstd::move(result));
}

auto FrameResources::buffer(const vk::Device &device, Serial bytes, FrameBufferKind kind)
    -> Result<FrameBuffer, Error> {
    auto best = buffers.len();
    for (usize i {}; i < buffers.len(); ++i)
        if (buffers[i].kind == kind && buffers[i].capacity >= bytes &&
            (best == buffers.len() || buffers[i].capacity < buffers[best].capacity))
            best = i;
    if (best != buffers.len()) {
        auto result = take(buffers, best);
        stats.cached_buffer_bytes -= result.capacity;
        --stats.cached_entries;
        ++stats.buffer_hits;
        return Ok(rstd::move(result));
    }
    Serial capacity = 256;
    while (capacity < bytes)
        capacity *= 2;
    if (kind == FrameBufferKind::Storage && capacity > device.limits().maxStorageBufferRange)
        capacity = bytes;
    if (!fits(capacity, stats.buffer_bytes, limits.max_buffer_bytes))
        clear_buffers();
    if (!fits(capacity, stats.buffer_bytes, limits.max_buffer_bytes))
        return Err(budget_failure());
    VkBufferCreateInfo info { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    info.size = capacity;
    info.usage = kind == FrameBufferKind::Storage   ? VK_BUFFER_USAGE_STORAGE_BUFFER_BIT
                 : kind == FrameBufferKind::Uniform ? VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT
                                                    : VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    auto request = kind == FrameBufferKind::Readback ? vvk::MemoryRequest::Readback() : vvk::MemoryRequest::Upload();
    auto allocation =
        rstd_try(device.memory_allocator().create_buffer(info, request), Err(allocation_failure(_e.api_result)));
    FrameBuffer result { rstd::move(allocation), capacity, kind };
    ++stats.buffer_allocations;
    stats.buffer_bytes += capacity;
    if (stats.buffer_bytes > stats.peak_buffer_bytes)
        stats.peak_buffer_bytes = stats.buffer_bytes;
    return Ok(rstd::move(result));
}
} // namespace vui::gpu::detail
